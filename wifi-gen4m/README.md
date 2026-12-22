# Gen4m Wi-Fi connection work

This directory separates the Wi-Fi implementation snapshot from `shim/` so
it can be compared and developed independently. `current/` is a copy of the
Wi-Fi-related source and firmware headers present in `shim/` at the time this
catalog was created; it is not an upstream vendor driver import.

## Status

- Chip family: MediaTek Gen4m / CONNAC; this project's device Wi-Fi path is
  currently a low-level firmware/HIF test harness.
- `current/wifi_connect.inc` is the existing experimental open-network
  association harness. It builds management frames and has firmware command
  hooks, but the STA/BSS payload format and actual association are not yet
  validated. It does not implement WPA/RSN or EAPOL.
- Latest hardware result recorded in `../NOTES.md`: AUTH appears to succeed,
  but association times out without an ASSOC response (`-30`). It is not a
  working connection yet.
- No vendor Gen4m source checkout was found in the repository or adjacent
  project directories during catalog creation. Do not describe this snapshot
  as vendor code or infer correctness from its names.

## To complete the vendor-based handshake

1. Supply the matching vendor `drivers/misc/mediatek/connectivity/common/wlan`
   source tree (handoff reference: `droidian-mt6765/kernel-xiaomi-mt6765`,
   branch `halium-10.0`). Record the exact revision and license/source origin.
2. Compare command/event definitions, STA/BSS structures, TXD construction,
   management frame TX routing, RX event/frame delivery, and state transitions
   against that tree. Preserve differences as documented adaptations rather
   than presenting copied files as a complete Linux driver port.
3. Keep the open-network path explicit: AUTH, ASSOC, firmware STA/BSS setup,
   association confirmation, then data/DHCP. WPA/RSN remains out of scope.
4. Syntax-check locally, then test on hardware. A successful handshake requires
   an observed association response and a firmware/host connected state; a
   source comparison alone is not hardware validation.

`current/` is a snapshot, not a replacement for `shim/` and is not wired into
the build. No device operation was performed while creating it.
