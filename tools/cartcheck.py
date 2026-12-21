#!/usr/bin/env python3
"""Cartridge fixtures for the MSX and their checks against msx_host.

  cartcheck.py make <dir>                  write the fixtures
  cartcheck.py test <msx_host> <roms dir>  make them in a temporary folder
                                           and check the host build

The cartridges are made here, not taken from software:

- mega.rom (128 KB): its INIT copies a routine into RAM at $E000 and
  calls it: LD (6000h),3, then the byte at $4100 into $E100. Read as
  ASCII 16 the write puts 16 KB bank 3 at $4000 (its marker $A3); as
  Konami $4000-$5FFF stays bank 0 ($A0). The code writes only $6000, so
  the guess (fMSX's count) says ASCII 16.
- plain2.rom (16 KB, "AB" at $4000): its INIT puts $5A at $E101. In slot
  2 the BIOS finds it after slot 1's.

No disk ROM in these runs (MSX_NODISK): its work area would be at $E1xx.
"""
import os
import subprocess
import sys
import tempfile

ROUTINE = bytes([
    0x3E, 0x03,             # E000 LD A,3
    0x32, 0x00, 0x60,       # E002 LD (6000h),A
    0x3A, 0x00, 0x41,       # E005 LD A,(4100h)
    0x32, 0x00, 0xE1,       # E008 LD (E100h),A
    0xAF,                   # E00B XOR A
    0x32, 0x00, 0x60,       # E00C LD (6000h),A
    0xC9,                   # E00F RET
])

MEGA_INIT = bytes([
    0x21, 0x20, 0x40,       # 4010 LD HL,4020h
    0x11, 0x00, 0xE0,       # 4013 LD DE,E000h
    0x01, len(ROUTINE), 0,  # 4016 LD BC,16
    0xED, 0xB0,             # 4019 LDIR
    0xCD, 0x00, 0xE0,       # 401B CALL E000h
    0xC9,                   # 401E RET
])

PLAIN_INIT = bytes([
    0x3E, 0x5A,             # 4010 LD A,5Ah
    0x32, 0x01, 0xE1,       # 4012 LD (E101h),A
    0xC9,                   # 4015 RET
])


def header(init):
    return b"AB" + init.to_bytes(2, "little") + bytes(12)


def mega():
    rom = bytearray(b"\xFF" * 131072)
    for bank in range(8):                          # 16 KB banks: $A0 + n at $0100
        rom[bank * 0x4000 + 0x100] = 0xA0 + bank
    rom[0:16] = header(0x4010)
    rom[0x10:0x10 + len(MEGA_INIT)] = MEGA_INIT
    rom[0x20:0x20 + len(ROUTINE)] = ROUTINE
    return bytes(rom)


def plain2():
    rom = bytearray(b"\xFF" * 16384)
    rom[0:16] = header(0x4010)
    rom[0x10:0x10 + len(PLAIN_INIT)] = PLAIN_INIT
    return bytes(rom)


def make(out):
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, "mega.rom"), "wb") as f:
        f.write(mega())
    with open(os.path.join(out, "plain2.rom"), "wb") as f:
        f.write(plain2())


def run(host, roms, tmp, name, env_extra, frames=400):
    script = os.path.join(tmp, name + ".txt")
    with open(script, "w") as f:
        f.write(f"{frames - 10} peek E100\n{frames - 10} peek E101\n")
    env = {k: v for k, v in os.environ.items() if not k.startswith("MSX_")}
    env.update(MSX_ROMS=roms, MSX_NODISK="1", MSX_SCRIPT=script, **env_extra)
    p = subprocess.run([host, str(frames), os.path.join(tmp, name + ".ppm")],
                       env=env, capture_output=True, text=True, timeout=300)
    out = p.stdout + p.stderr
    peeks = {}
    for line in out.splitlines():
        if line.startswith("host: frame") and "=" in line:
            addr = int(line.split("$")[1].split()[0], 16)
            peeks[addr] = int(line.split("$")[2], 16)
    return out, peeks


def test(host, roms):
    bad = 0

    def check(label, ok, detail=""):
        nonlocal bad
        print(("OK   " if ok else "BAD  ") + label + (f" ({detail})" if detail else ""))
        bad += not ok

    with tempfile.TemporaryDirectory() as tmp:
        make(tmp)
        m, p2 = os.path.join(tmp, "mega.rom"), os.path.join(tmp, "plain2.rom")

        out, p = run(host, roms, tmp, "guess", {"MSX_CART": m})
        check("guessed ASCII 16 from the code", "cartridge 1 ASCII 16 (guessed)" in out)
        check("ASCII 16: bank 3 at $4000 ($A3)", p.get(0xE100) == 0xA3, hex(p.get(0xE100, 0)))

        out, p = run(host, roms, tmp, "konami", {"MSX_CART": m, "MSX_MAPPER": "3"})
        check("Konami chosen", "cartridge 1 Konami (chosen)" in out)
        check("Konami: $4000 stays bank 0 ($A0)", p.get(0xE100) == 0xA0, hex(p.get(0xE100, 0)))

        out, p = run(host, roms, tmp, "ascii16", {"MSX_CART": m, "MSX_MAPPER": "2"})
        check("ASCII 16 chosen: $A3", "(chosen)" in out and p.get(0xE100) == 0xA3, hex(p.get(0xE100, 0)))

        out, p = run(host, roms, tmp, "two", {"MSX_CART": m, "MSX_CART2": p2})
        check("two cartridges: slot 1's INIT ran", p.get(0xE100) == 0xA3, hex(p.get(0xE100, 0)))
        check("two cartridges: slot 2's INIT ran", p.get(0xE101) == 0x5A, hex(p.get(0xE101, 0)))

        out, p = run(host, roms, tmp, "slot2", {"MSX_CART2": p2})
        check("slot 2 alone", p.get(0xE101) == 0x5A and p.get(0xE100) != 0xA3, hex(p.get(0xE101, 0)))

        hd = os.path.join(tmp, "hd.dsk")
        out, p = run(host, roms, tmp, "hd", {"MSX_CART2": p2, "MSX_NEWHD": hd, "MSX_HD": hd})
        check("a hard disk takes slot 2 (the IDE): no second cartridge", p.get(0xE101) != 0x5A,
              hex(p.get(0xE101, 0)))

    print(f"{bad} BAD")
    return bad == 0


def main(argv):
    if len(argv) == 3 and argv[1] == "make":
        make(argv[2])
        return 0
    if len(argv) == 4 and argv[1] == "test":
        return 0 if test(argv[2], argv[3]) else 1
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
