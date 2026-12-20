# esp32msx roadmap

Proposed work in priority order. See [Development](README.md#development) for the current project.

1. **Exercise real MegaROM and SCC workloads.** Use a banked non-SCC title and
   a Konami SCC title with `components/msx/cart.c` as the mapper reference. Log
   selected mapper and bank transitions, capture a repeatable gameplay point
   and check joystick response and speaker sound on both boards.

2. **Verify V9938 commands in a scrolling workload.** Replay an MSX2 title or
   diagnostic that combines bitmap scrolling, sprite overflow and logical
   blits. Compare pictures and command completion points with the host. Profile
   frame-time tails on the MaTouch before changing VDP kernels.

3. **Test the RP5C01 around network time sync.** Done (2026-12-20, host):
   clamped pre-1980 host time to 1980-01-01, added 12/24-hour BCD formatting
   and guest-set mode immune to NTP jumps and backward corrections in
   `components/msx/rtc.c`, verified with `components/msx/host/rtc_test.c`
   (18/18 checks). Left: repeat on a board boot.
