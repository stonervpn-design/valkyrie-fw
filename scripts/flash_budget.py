#!/usr/bin/env python3
"""Valkyrie flash budget: what's eating the firmware, and how close is it to the
Core1 / radio-stack boundary.

The fork lives or dies by one number — firmware.bin must end below the radio
stack, or the on-device updater silently rolls an oversized radioless flash
back to the old firmware. This tool answers, from a plain build artifact and
with no toolchain or pip deps (it parses the ELF and the linker map itself):

  * how big the flash image is and how much headroom is left vs the boundary,
  * which object files eat the most flash (where to cut), and
  * what grew between two builds (--diff), so a regression is obvious.

The shipped firmware.elf is stripped (-Wl,-s), so per-file sizes come from the
linker map (firmware.elf.map), which the firmware link already emits
(firmwareopts.scons: -Map=${TARGET}.map) and which records sizes before the
strip. Point the tool at the .elf and it finds the sibling .map automatically.

Usage:
  flash_budget.py build/f7-firmware-C/firmware.elf        # full report
  flash_budget.py build/f7-firmware-C/firmware.elf.map    # same, from the map
  flash_budget.py flashable/valkyrie-v2.1-auto.dfu        # fit check only
  flash_budget.py firmware.bin --boundary 0x080CE000      # fit check only
  flash_budget.py new.elf --diff old.elf                  # what grew (uses maps)
  flash_budget.py fw.elf --boundary legacy --top 25 --mine

Boundary presets (--boundary): fullble = 0x080CE000 (Full BLE stack, current),
legacy = 0x080D7000 (older default radio stack). Or pass a raw 0x… address.
Default: fullble.  --mine restricts the ranking to your code (applications/ +
lib/subghz), hiding vendored libraries.
"""
from __future__ import annotations

import argparse
import os
import struct
import sys

FLASH_BASE = 0x08000000
FLASH_TOP = FLASH_BASE + 0x00200000
BOUNDARIES = {"fullble": 0x080CE000, "legacy": 0x080D7000}
PAGE = 2048  # STM32WB55 flash page

PT_LOAD = 1
SHF_ALLOC = 0x2


def _in_flash(addr: int) -> bool:
    return FLASH_BASE <= addr < FLASH_TOP


# --------------------------------------------------------------------------- #
# ELF: byte-exact flash extent (from PT_LOAD LMAs, which include .data's flash
# copy) plus the authoritative output-section sizes.
# --------------------------------------------------------------------------- #
class Elf:
    def __init__(self, blob: bytes):
        if blob[:4] != b"\x7fELF" or blob[4] != 1 or blob[5] != 1:
            raise ValueError("not a 32-bit little-endian ELF")
        self.blob = blob
        (_, _, _, _entry, self.phoff, self.shoff, _, _,
         self.phentsize, self.phnum, self.shentsize, self.shnum,
         self.shstrndx) = struct.unpack_from("<HHIIIIIHHHHHH", blob, 16)

    def flash_end(self) -> int:
        end = FLASH_BASE
        for i in range(self.phnum):
            ptype, _off, _vaddr, paddr, filesz, _memsz, _fl, _al = \
                struct.unpack_from("<8I", self.blob, self.phoff + i * self.phentsize)
            if ptype == PT_LOAD and filesz and _in_flash(paddr):
                end = max(end, paddr + filesz)
        return end

    def section_sizes(self) -> dict[str, int]:
        secs, names_off = [], None
        for i in range(self.shnum):
            (name_off, stype, flags, addr, _o, size, *_rest) = \
                struct.unpack_from("<10I", self.blob, self.shoff + i * self.shentsize)
            secs.append((name_off, flags, addr, size))
        shstr = struct.unpack_from("<10I", self.blob,
                                   self.shoff + self.shstrndx * self.shentsize)[4]
        out: dict[str, int] = {}
        for name_off, flags, _addr, size in secs:
            if flags & SHF_ALLOC:
                end = self.blob.index(b"\x00", shstr + name_off)
                out[self.blob[shstr + name_off:end].decode("ascii", "replace")] = size
        return out


# --------------------------------------------------------------------------- #
# Linker map: per-object flash bytes, straight from the placement lines
#   [.section] 0xADDR 0xSIZE <object>
# where <object> is build/.../foo.o or path/libBar.a(member.o).
# --------------------------------------------------------------------------- #
def _norm_obj(obj: str) -> str:
    if obj.endswith(")") and "(" in obj:                 # libsubghz.a(kia_v3_v4.o)
        lib, mem = obj.split("(", 1)
        return f"{lib.rsplit('/', 1)[-1]}({mem[:-1]})"
    s = obj
    for pre in ("build/f7-firmware-C/", "build/f7-firmware-D/", "build/f7-firmware/"):
        if s.startswith(pre):
            s = s[len(pre):]
            break
    return s[:-2] + ".c" if s.endswith(".o") else s


def parse_map(text: str):
    """Return (flash_end, {object: flash_bytes}, {section: bytes})."""
    by_obj: dict[str, int] = {}
    sections: dict[str, int] = {}
    end = FLASH_BASE
    for line in text.splitlines():
        toks = line.split()
        if len(toks) == 3 and toks[0][:1] == "." \
                and toks[1][:2] == "0x" and toks[2][:2] == "0x":
            try:                                         # output-section total
                sections[toks[0]] = sections.get(toks[0], 0) + int(toks[2], 16)
            except ValueError:
                pass
            continue
        if len(toks) >= 3:
            obj = toks[-1]
            if (obj.endswith(".o") or obj.endswith(".o)")) \
                    and toks[-2][:2] == "0x" and toks[-3][:2] == "0x":
                try:
                    addr, size = int(toks[-3], 16), int(toks[-2], 16)
                except ValueError:
                    continue
                if size and _in_flash(addr):
                    by_obj[_norm_obj(obj)] = by_obj.get(_norm_obj(obj), 0) + size
                    end = max(end, addr + size)
    return end, by_obj, sections


def _is_mine(obj: str) -> bool:
    return obj.startswith("applications/") or "libsubghz.a(" in obj \
        or obj.startswith("lib/subghz")


def _sibling_map(path: str) -> str | None:
    for cand in (path + ".map", path.rsplit(".", 1)[0] + ".map"):
        if os.path.isfile(cand):
            return cand
    return None


# --------------------------------------------------------------------------- #
# DfuSe fit (addr+size over flash elements)
# --------------------------------------------------------------------------- #
def _dfu_flash_end(blob: bytes) -> int:
    if blob[:5] != b"DfuSe":
        raise ValueError("not a DfuSe .dfu")
    pos, end = 11, FLASH_BASE
    for _ in range(blob[10]):
        if blob[pos:pos + 6] != b"Target":
            break
        nelem = struct.unpack_from("<I", blob, pos + 270)[0]
        pos += 274
        for _e in range(nelem):
            addr, size = struct.unpack_from("<II", blob, pos)
            pos += 8 + size
            if _in_flash(addr):
                end = max(end, addr + size)
    return end


# --------------------------------------------------------------------------- #
# Reporting
# --------------------------------------------------------------------------- #
def _f(n: int) -> str:
    return f"{n:,}"


def _fit_line(end: int, boundary: int, label: str) -> str:
    head = boundary - end
    verdict = "OK" if head >= 0 else "OVERFLOW"
    sign = "" if head >= 0 else "-"
    return (f"Flash image: {FLASH_BASE:#010x} .. {end:#010x}  ({_f(end - FLASH_BASE)} B)\n"
            f"Boundary:    {boundary:#010x}  ({label})\n"
            f"Headroom:    {sign}{_f(abs(head))} B  ({abs(head) / PAGE:.1f} pages)   [{verdict}]")


def _read(path: str) -> bytes:
    with open(path, "rb") as f:
        return f.read()


def _kind(path: str, blob: bytes) -> str:
    if blob[:4] == b"\x7fELF":
        return "elf"
    if blob[:5] == b"DfuSe":
        return "dfu"
    if path.lower().endswith(".map") or b"Linker script and memory map" in blob[:4096]:
        return "map"
    return "bin"


def _ranking(by_obj: dict[str, int], top: int, mine: bool, sections: dict) -> None:
    code = sections.get(".text", 0)
    rodata = sections.get(".rodata", 0)
    data = sections.get(".data", 0)
    bss = sections.get(".bss", 0)
    if code or rodata:
        print(f"\nSections:  .text {_f(code)}  .rodata {_f(rodata)}  "
              f".data {_f(data)}   (RAM: .bss {_f(bss)})")
    items = [(o, s) for o, s in by_obj.items() if (not mine or _is_mine(o))]
    items.sort(key=lambda kv: -kv[1])
    scope = "your code (applications/ + subghz)" if mine else "all objects"
    print(f"\nTop {top} objects by flash bytes - {scope}:")
    for obj, size in items[:top]:
        print(f"  {size:8,}  {obj}")
    if not items:
        print("  (none — no linker map found; pass the .elf beside its .map)")


def report(path: str, boundary: int, blabel: str, top: int, mine: bool) -> int:
    blob = _read(path)
    kind = _kind(path, blob)
    print(f"== Valkyrie flash budget :: {path} ==")

    if kind == "dfu":
        end = _dfu_flash_end(blob)
        print(_fit_line(end, boundary, blabel))
        return 0 if end <= boundary else 1
    if kind == "bin":
        end = FLASH_BASE + len(blob)
        print(_fit_line(end, boundary, blabel))
        return 0 if end <= boundary else 1

    if kind == "map":
        end, by_obj, sections = parse_map(blob.decode("utf-8", "replace"))
        print(_fit_line(end, boundary, blabel))
        print("(fit from the map; for the byte-exact end pass firmware.elf/.bin)")
        _ranking(by_obj, top, mine, sections)
        return 0 if end <= boundary else 1

    # ELF: byte-exact fit from the ELF, ranking from the sibling map.
    elf = Elf(blob)
    end = elf.flash_end()
    print(_fit_line(end, boundary, blabel))
    mp = _sibling_map(path)
    if mp:
        _, by_obj, _ = parse_map(_read(mp).decode("utf-8", "replace"))
        _ranking(by_obj, top, mine, elf.section_sizes())
        print(f"\n(objects from {mp})")
    else:
        _ranking({}, top, mine, elf.section_sizes())
        print("\n(no sibling .map — build emits firmware.elf.map; "
              "per-object ranking needs it)")
    return 0 if end <= boundary else 1


def _objs_for(path: str) -> dict[str, int]:
    blob = _read(path)
    if _kind(path, blob) == "map":
        return parse_map(blob.decode("utf-8", "replace"))[1]
    mp = _sibling_map(path)
    if not mp:
        raise SystemExit(f"no linker map for {path} (need {path}.map)")
    return parse_map(_read(mp).decode("utf-8", "replace"))[1]


def diff(new_path: str, old_path: str, top: int, mine: bool) -> int:
    nf, of = _objs_for(new_path), _objs_for(old_path)
    ntot, otot = sum(nf.values()), sum(of.values())
    print(f"== Valkyrie flash diff :: {old_path} -> {new_path} ==")
    print(f"Total object bytes: {_f(otot)} -> {_f(ntot)}   delta {ntot - otot:+,} B")
    deltas = {o: nf.get(o, 0) - of.get(o, 0)
              for o in set(nf) | set(of) if (not mine or _is_mine(o))}
    grew = sorted(((o, d) for o, d in deltas.items() if d), key=lambda kv: -kv[1])
    print(f"\nTop {top} changes by object (+ grew/added, - shrank/gone):")
    for obj, d in grew[:top]:
        print(f"  {d:+8,}  {obj}")
    if not grew:
        print("  (no per-object change)")
    return 0


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(prog="flash_budget",
                                 description="Valkyrie firmware flash budget / headroom analyzer")
    ap.add_argument("artifact", help="firmware.elf, firmware.elf.map, firmware.bin, or a .dfu")
    ap.add_argument("--diff", metavar="OLD", help="compare against an older build (elf or map)")
    ap.add_argument("--boundary", default="fullble",
                    help="fullble | legacy | 0xADDR (default fullble = 0x080CE000)")
    ap.add_argument("--top", type=int, default=20, help="rows to show (default 20)")
    ap.add_argument("--mine", action="store_true",
                    help="rank only your code (applications/ + subghz), hide vendored libs")
    a = ap.parse_args(argv)
    if a.diff:
        return diff(a.artifact, a.diff, a.top, a.mine)
    try:
        boundary = BOUNDARIES.get(a.boundary) or int(a.boundary, 0)
    except ValueError:
        print(f"bad --boundary {a.boundary!r}: use fullble, legacy, or 0xADDR")
        return 2
    return report(a.artifact, boundary, a.boundary, a.top, a.mine)


if __name__ == "__main__":
    sys.exit(main())
