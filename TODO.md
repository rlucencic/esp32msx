# esp32msx roadmap

Proposed work in priority order. See [Development](README.md#development) for the current project.

1. **Exercise real MegaROM and SCC workloads.** Host mapper & SCC test done
   (2026-12-20): added `components/msx/host/cart_vdp_test.c` verifying ASCII 8
   and Konami SCC auto-detection, 8 KB bank switching across all four windows,
   and SCC register mapping at `$9800-$98FF` on bank `0x3F`. Left: check
   joystick response and speaker sound on both boards.

2. **Verify V9938 commands in a scrolling workload.** Host V9938 test done
   (2026-12-20): `components/msx/host/cart_vdp_test.c` verifies SCREEN 5
   `R#23` vertical scroll, `HMMV` fill, `HMMM` VRAM copy, and `LMMM` XOR
   logical blit. Left: profile frame-time tails on the MaTouch before
   changing VDP kernels.

3. **Test the RP5C01 around network time sync.** Done (2026-12-20, host):
   clamped pre-1980 host time to 1980-01-01, added 12/24-hour BCD formatting
   and guest-set mode immune to NTP jumps and backward corrections in
   `components/msx/rtc.c`, verified with `components/msx/host/rtc_test.c`
   (18/18 checks). Left: repeat on a board boot.
