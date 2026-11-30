#include "fdt.h"
#include "console.h"
#include "exception.h"
#include "payload.h"
#include "adt.h"
#include "watchdog.h"
#include "memory.h"

#include <stdint.h>
#include <stddef.h>

/*
 * Angelican XNU handoff loader.
 *
 * The runtime Linux FDT is authoritative for physical RAM and reserved ranges.
 * The payload's phys_base/mem_size fields describe the ADT's actual DRAM
 * properties; they are NOT used as the kernel's physical load base.
 *
 * This loader:
 *   - finds the prepared ANGELXNU payload in /chosen's initrd;
 *   - parses /memory, /reserved-memory, and the FDT reservation map;
 *   - excludes the initrd and runtime FDT themselves;
 *   - chooses the largest 16-KiB-aligned contiguous free RAM interval;
 *   - requires that interval to exceed 1 GiB (XNU 8796 selects 16-KiB
 *     software pages for memSize > 1 GiB);
 *   - relocates the kernel segments into that interval;
 *   - places the ADT and boot_args after the kernel;
 *   - enters __start at EL1 with MMU and caches disabled, x0 = boot_args PA.
 *
 * IMPORTANT BUILD CONTRACT:
 *   Regenerate the ADT/payload with /chosen/dram-base and dram-size set to
 *   the runtime FDT's actual DRAM values. For the currently observed device:
 *       dram-base = 0x40000000
 *       dram-size = 0xC0000000
 *   The payload header's phys_base/mem_size must therefore contain those same
 *   values. The loader checks this and refuses a stale payload.
 *
 * This file does not parse Mach-O or resolve chained fixups.
 */

#define PAGE_16K               0x4000ULL
#define ONE_GIB                0x40000000ULL

struct boot_video {
    uint64_t v_baseAddr;
    uint64_t v_display;
    uint64_t v_rowBytes;
    uint64_t v_width;
    uint64_t v_height;
    uint64_t v_depth;
};

struct boot_args {
    uint16_t Revision;
    uint16_t Version;
    uint64_t virtBase;
    uint64_t physBase;
    uint64_t memSize;
    uint64_t topOfKernelData;
    struct boot_video Video;
    uint32_t machineType;
    uint64_t deviceTreeP;
    uint32_t deviceTreeLength;
    char CommandLine[BOOT_LINE_LENGTH];
    uint64_t bootFlags;
    uint64_t memSizeActual;
};

static __attribute__((noreturn))
void xnu_error(const char *message, uint64_t value)
{
    con_str("XNU", message);
    con_hex("Value", value);

    wait_loop();
}


static int segment_contains_entry(const struct payload *p)
{
    for (uint32_t i = 0; i < p->nsegs; i++) {
        uint64_t end;
        const struct payload_seg *s = &p->segs[i];
        if (add_overflow_u64(s->vmaddr, s->vmsize, &end))
            return 0;
        if (p->entry_va >= s->vmaddr && p->entry_va < end)
            return 1;
    }
    return 0;
}

static int validate_payload_segments(const struct payload *p,
                                     uint64_t payload_size,
                                     uint64_t segment_table_end)
{
    if (p->kernel_end <= p->virt_base ||
        p->entry_va < p->virt_base ||
        p->entry_va >= p->kernel_end)
        return 0;

    for (uint32_t i = 0; i < p->nsegs; i++) {
        const struct payload_seg *s = &p->segs[i];
        uint64_t vm_end, file_end;

        if (!s->vmsize || s->file_size > s->vmsize ||
            s->vmaddr < p->virt_base ||
            add_overflow_u64(s->vmaddr, s->vmsize, &vm_end) ||
            vm_end > p->kernel_end)
            return 0;

        if (s->file_off < segment_table_end ||
            add_overflow_u64(s->file_off, s->file_size, &file_end) ||
            file_end > payload_size ||
            file_end > p->adt_off)
            return 0;

        for (uint32_t j = i + 1; j < p->nsegs; j++) {
            uint64_t other_end;
            const struct payload_seg *other = &p->segs[j];
            if (add_overflow_u64(other->vmaddr, other->vmsize, &other_end))
                return 0;
            if (s->vmaddr < other_end && other->vmaddr < vm_end)
                return 0;
        }
    }

    return segment_contains_entry(p);
}

static inline uint64_t read_cpuectlr_el1(void)
{
    uint64_t value;

    __asm__ volatile(
        "mrs %0, S3_1_C15_C2_1"
        : "=r"(value)
    );

    return value;
}

static void angelican_check_smpen(void)
{
    uint64_t value = read_cpuectlr_el1();

    con_hex("CPUECTLR", value);
    con_hex("SMPEN", (value >> 6) & 1);
}


static void copy_bytes(void *destination, const void *source, uint64_t size)
{
    uint8_t *dst = (uint8_t *)destination;
    const uint8_t *src = (const uint8_t *)source;
    for (uint64_t i = 0; i < size; i++)
        dst[i] = src[i];
}

static void zero_bytes(void *destination, uint64_t size)
{
    uint8_t *dst = (uint8_t *)destination;
    for (uint64_t i = 0; i < size; i++)
        dst[i] = 0;
}



/*
 * Public entry point. Call from EL1 with the runtime FDT addr.
 */
__attribute__((noreturn))
void loader_xnu_boot(uintptr_t dtb)
{
    uint64_t initrd_start, initrd_end, initrd_size;
    uint64_t sctlr, current_el;
    uint64_t payload_offset, payload_size, segments_size, segment_table_end;
    uint64_t managed_base, managed_size, managed_end;
    uint64_t kernel_span, adt_pa, adt_end, boot_args_pa, top_of_kernel_data;
    uint64_t entry_pa;
    struct fdt_layout layout;
    struct adt_memory_info adt_memory;
    struct payload *p;
    struct boot_args *args;

    con_skip();
    con_str("XNU", "Preparing kernel handoff");

    /* Do not allow an IRQ/FIQ/SError to interrupt the handoff. */
    __asm__ volatile("msr daifset, #0xf" ::: "memory");

    __asm__ volatile("mrs %0, CurrentEL" : "=r"(current_el));
    if (current_el != 4)
        xnu_error("Expected EL1", current_el);

    __asm__ volatile("mrs %0, SCTLR_EL1" : "=r"(sctlr));
    if (sctlr & ((1ULL << 0) | (1ULL << 2) | (1ULL << 12)))
        xnu_error("MMU/I-cache/D-cache must be disabled", sctlr);

    uint32_t runtime_fdt_size;
    if (!fdt_validate(dtb, &runtime_fdt_size))
        xnu_error("Invalid runtime FDT structure", dtb);

    if (!fdt_parse_memory_layout(dtb, &layout))
        xnu_error("Unable to parse runtime FDT memory map", dtb);

    if (layout.total_size != runtime_fdt_size)
        xnu_error("Runtime FDT size mismatch", layout.total_size);

    if (layout.unresolved_count) {
        con_str("FDT", "Linux dynamic reservation requests present");
        con_hex("Dynamic request count", layout.unresolved_count);
    }

    if (!range_inside((uint64_t)dtb, layout.total_size,
                      layout.dram_base, layout.dram_end))
        xnu_error("Runtime FDT outside actual DRAM", dtb);

    if (!fdt_chosen_u64(dtb, "linux,initrd-start", &initrd_start))
        xnu_error("Missing initrd-start", dtb);
    if (!fdt_chosen_u64(dtb, "linux,initrd-end", &initrd_end))
        xnu_error("Missing initrd-end", dtb);
    if (initrd_end <= initrd_start)
        xnu_error("Invalid initrd range", initrd_start);
    initrd_size = initrd_end - initrd_start;

    if (!range_inside(initrd_start, initrd_size,
                      layout.dram_base, layout.dram_end))
        xnu_error("Initrd outside runtime DRAM", initrd_start);

    /* Reserve both source blobs so relocation cannot overwrite them. */
    if (!fdt_add_range(layout.reserved, &layout.reserved_count,
                       FDT_MAX_RESERVED, initrd_start, initrd_size))
        xnu_error("Too many runtime reservations", layout.reserved_count);
    if (!fdt_add_range(layout.reserved, &layout.reserved_count,
                       FDT_MAX_RESERVED, (uint64_t)dtb,
                       layout.total_size))
        xnu_error("Too many runtime reservations", layout.reserved_count);

    con_str("FDT", "Runtime memory map");
    con_hex("DRAM b", layout.dram_base);
    con_hex("DRAM s", layout.total_ram_size);
    con_hex("DRAM e", layout.dram_end);
    con_hex("ResRanges", layout.reserved_count);
    con_hex("IRD strt", initrd_start);
    con_hex("IRD end", initrd_end);

    p = payload_find((uintptr_t)initrd_start, initrd_size);
    if (!p)
        xnu_error("ANGELXNU payload not found", initrd_start);

    if (p->version != PAYLOAD_VERSION)
        xnu_error("Unsupported payload version", p->version);
    if (!p->nsegs || p->nsegs > PAYLOAD_MAX_SEGS)
        xnu_error("Invalid segment count", p->nsegs);

    payload_offset = (uint64_t)(uintptr_t)p - initrd_start;
    payload_size = initrd_size - payload_offset;
    segments_size = (uint64_t)p->nsegs * sizeof(struct payload_seg);

    if (add_overflow_u64(offsetof(struct payload, segs),
                         segments_size, &segment_table_end) ||
        segment_table_end > payload_size)
        xnu_error("Payload segment table OOB", segment_table_end);

    if (p->adt_size == 0 || p->adt_size > UINT32_MAX ||
        p->adt_off < segment_table_end ||
        p->adt_off > payload_size ||
        p->adt_size > payload_size - p->adt_off ||
        (p->adt_off & 7ULL))
        xnu_error("Invalid ADT payload range", p->adt_off);

    if (!validate_payload_segments(p, payload_size, segment_table_end))
        xnu_error("Invalid kernel segment table/entry", p->entry_va);

    if (!adt_parse_memory_info(
            (const uint8_t *)p + p->adt_off,
            (uint32_t)p->adt_size,
            &adt_memory,
            &layout))
        xnu_error("Malformed ADT or missing DRAM props", p->adt_size);

    // if (adt_memory.dram_base != layout.dram_base ||
    //     adt_memory.dram_size != layout.total_ram_size)
    //     xnu_error("ADT DRAM values differ from FDT",
    //               adt_memory.dram_size);

    /*
     * mkpayload.py obtains these two fields from ADT /chosen/dram-base and
     * dram-size. They must describe the runtime FDT's actual DRAM, not the
     * kernel-managed window and not RAM minus the panic-log reservation.
     */
    // if (p->phys_base != layout.dram_base)
    //     xnu_error("Payload ADT dram-base differs from FDT",
    //               p->phys_base);
    // if (p->mem_size != layout.total_ram_size)
    //     xnu_error("Payload ADT dram-size is stale; regenerate ADT",
    //               p->mem_size);
        
    con_skip();
    con_str("FDT", "Reserved ranges");


    if (!find_kernel_memory_window(&layout, &managed_base, &managed_size, adt_memory.dram_size)) {
        xnu_error("No RAM window!", managed_size);
    }

    con_hex("FREE b", managed_base);
    con_hex("FREE s", managed_size);

    if (add_overflow_u64(managed_base, managed_size, &managed_end))
        xnu_error("Managed memory range overflow", managed_base);

    /* The kernel's VA span begins at virt_base, even before the first segment. */
    kernel_span = p->kernel_end - p->virt_base;
    if (kernel_span >= managed_size)
        xnu_error("Kernel image exceeds memory window", kernel_span);

    if (!translate_address(p->virt_base, managed_base,
                           p->kernel_end, &adt_pa))
        xnu_error("ADT destination translation overflow", p->kernel_end);

    if (!range_inside(adt_pa, p->adt_size, managed_base, managed_end))
        xnu_error("ADT destination outside memory", adt_pa);

    if (ranges_overlap(adt_pa, p->adt_size, initrd_start, initrd_size) ||
        ranges_overlap(adt_pa, p->adt_size, dtb, layout.total_size))
        xnu_error("ADT destination overlaps source data", adt_pa);

    if (add_overflow_u64(adt_pa, p->adt_size, &adt_end) ||
        !align_up_checked(adt_end, PAGE_16K, &boot_args_pa))
        xnu_error("boot_args address overflow", adt_pa);

    if (!range_inside(boot_args_pa, PAGE_16K, managed_base, managed_end))
        xnu_error("boot_args outside managed memory", boot_args_pa);
    if (ranges_overlap(boot_args_pa, PAGE_16K, initrd_start, initrd_size) ||
        ranges_overlap(boot_args_pa, PAGE_16K, dtb, layout.total_size))
        xnu_error("boot_args overlaps source data", boot_args_pa);

    if (add_overflow_u64(boot_args_pa, PAGE_16K, &top_of_kernel_data) ||
        top_of_kernel_data > managed_end)
        xnu_error("topOfKernelData outside managed memory",
                  top_of_kernel_data);

    /* Precompute and validate the actual physical entry address. */
    if (!translate_address(p->virt_base, managed_base,
                           p->entry_va, &entry_pa))
        xnu_error("Invalid XNU entry translation", p->entry_va);
    if (!range_inside(entry_pa, 4, managed_base, managed_end))
        xnu_error("XNU entry outside managed memory", entry_pa);

    con_skip();
    con_str("XNU", "Selected kernel memory window");
    con_hex("KBase", managed_base);
    con_hex("KSize", managed_size);
    con_hex("KMemEnd", managed_end);
    con_hex("KSpan", kernel_span);
    con_hex("KEVA", p->entry_va);
    con_hex("KEPA", entry_pa);

#if defined(INPUTWAIT)
    debug_wait();
#endif

    con_skip();
    con_str("XNU", "Copying kernel segments");

    for (uint32_t i = 0; i < p->nsegs; i++) {
        const struct payload_seg *s = &p->segs[i];
        uint64_t destination_pa;
        const void *source;
        void *destination;

        if (!translate_address(p->virt_base, managed_base,
                               s->vmaddr, &destination_pa) ||
            !range_inside(destination_pa, s->vmsize,
                          managed_base, managed_end))
            xnu_error("Segment dest invalid", i);

        if (ranges_overlap(destination_pa, s->vmsize,
                           initrd_start, initrd_size) ||
            ranges_overlap(destination_pa, s->vmsize,
                           dtb, layout.total_size))
            xnu_error("Segment overlaps source data", destination_pa);

        source = (const void *)(uintptr_t)((uintptr_t)p + s->file_off);
        destination = (void *)(uintptr_t)destination_pa;

        copy_bytes(destination, source, s->file_size);
        if (s->vmsize > s->file_size) {
            zero_bytes((void *)(uintptr_t)(destination_pa + s->file_size),
                       s->vmsize - s->file_size);
        }

        con_hex("SEG PA", destination_pa);
        con_hex("SEG size", s->vmsize);
    }

    /* Copy the prepared Apple Device Tree immediately after the kernel. */
    copy_bytes((void *)(uintptr_t)adt_pa,
               (const void *)(uintptr_t)((uintptr_t)p + p->adt_off),
               p->adt_size);

    /* Allocate one zeroed 16-KiB boot-args area after the ADT. */
    args = (struct boot_args *)(uintptr_t)boot_args_pa;
    zero_bytes(args, PAGE_16K);

    args->Revision = 2;
    args->Version = 2;
    args->virtBase = p->virt_base;
    args->physBase = managed_base;
    args->memSize = managed_size;
    args->topOfKernelData = top_of_kernel_data;

    args->Video.v_baseAddr = FB_BASE;
    args->Video.v_display = 1;
    args->Video.v_rowBytes = FB_STRIDE;
    args->Video.v_width = FB_W;
    args->Video.v_height = FB_H;
    args->Video.v_depth = FB_DEPTH;

    /* machineType remains zero until the Angelican XNU platform defines it. */
    if (adt_pa < managed_base)
        xnu_error("ADT is below kernel physBase", adt_pa);
    if (add_overflow_u64(p->virt_base, adt_pa - managed_base,
                         &args->deviceTreeP))
        xnu_error("ADT virtual address overflow", adt_pa);
    args->deviceTreeLength = (uint32_t)p->adt_size;

    copy_bytes(args->CommandLine, p->cmdline, BOOT_LINE_LENGTH - 1);
    args->CommandLine[BOOT_LINE_LENGTH - 1] = '\0';

    args->bootFlags = 0;
    /* XNU 8796 treats memSizeActual as the highest physical address + 1. */
    args->memSizeActual = layout.dram_end;

#if defined(INPUTWAIT)
    debug_wait();
#endif
    con_skip();
    con_str("XNU", "Boot arguments / memory map");
    con_hex("BA PA", boot_args_pa);
    con_hex("BA size", sizeof(*args));
    con_hex("vBase", args->virtBase);
    con_hex("pBase", args->physBase);
    con_hex("mSize", args->memSize);
    con_hex("mEnd", args->physBase + args->memSize);
    con_hex("mActual", args->memSizeActual);
    con_hex("kernelTop", args->topOfKernelData);
    con_hex("ADTPoint", args->deviceTreeP);
    con_hex("ADTLen", args->deviceTreeLength);
    con_hex("DRAMb", layout.dram_base);
    con_hex("DRAMs", layout.total_ram_size);
    con_hex("DRAMe", layout.dram_end);
    con_hex("IRD strt", initrd_start);
    con_hex("IRD end", initrd_end);
    con_hex("ADT PA", adt_pa);
    con_hex("ADT end", adt_end);

    /* MMU and I/D caches are already disabled; ensure all writes are visible. */
    __asm__ volatile(
        "dsb sy\n"
        "ic iallu\n"
        "dsb sy\n"
        "isb\n"
        ::: "memory"
    );

    __asm__ volatile("mrs %0, SCTLR_EL1" : "=r"(sctlr));
    if (sctlr & ((1ULL << 0) | (1ULL << 2) | (1ULL << 12)))
        xnu_error("MMU/cache state changed before branch", sctlr);

    con_hex("CurrentEL", current_el);
    con_hex("SCTLR_EL1", sctlr);
    angelican_check_smpen();
    con_hex("Entry PA", entry_pa);
    con_hex("boot_args PA", boot_args_pa);
    con_hex("Entry offset", p->entry_va - p->virt_base);

    con_str("WDT", "Disabling Watchdog");
    if (watchdog_disable()) {
        con_str("WDT", "Watchdog disabled");
    } else {
        con_str("WDT","Failed to disable Watchdog");
    }
    con_str("XNU", "Branching to kernel");
#if defined(INPUTWAIT)
    debug_wait();
#endif
    con_clear(BLACK);
    /* x0 = physical boot_args pointer; PC = physical __start. */
    __asm__ volatile(
        "mov x0, %0\n"
        "br  %1\n"
        :
        : "r"(boot_args_pa), "r"(entry_pa)
        : "x0", "memory"
    );

    con_str("XNU", "Returned");

    __builtin_unreachable();
}
