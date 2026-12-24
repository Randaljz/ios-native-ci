#!/usr/bin/env python3
"""Synthetic Mach-O guests for loader format coverage.

Each guest is built byte-by-byte from the public Mach-O format
description (no Apple binaries): dyld-info opcode streams (incl.
DO_*_ADD_ADDR_ULEB, text32 types, weak binds), chained fixups
(imports formats 2/3, pointer format 12, multi-start pages, zlib
symbol pool), fat wrapping, trace caps beyond the old 64/8192, and
malformed-stream diagnostics instead of SIGSEGV.

Usage: loader_formats_test.py [path-to-ina-loader]
"""
import json, os, struct, subprocess, sys, tempfile, zlib

LOADER = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "./ina-loader")
TEXT_VM = 0x100000000
DATA_VM = 0x100004000
DATA_FILEOFF = 0x4000
LINKEDIT_FILEOFF = 0x8000


def uleb(n):
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def seg_cmd(name, vmaddr, vmsize, fileoff, filesize, prot):
    return struct.pack("<II16sQQQQiiII", 0x19, 72, name.encode(),
                       vmaddr, vmsize, fileoff, filesize, prot, prot, 0, 0)


def dylib_cmd(path):
    raw = path.encode() + b"\0"
    size = (24 + len(raw) + 7) & ~7
    return struct.pack("<IIIIII", 0xC, size, 24, 0, 0, 0) + raw.ljust(size - 24, b"\0")


def build(linkedit, fixup_cmd, data_slots=None, n_dylibs=1, data_vmsize=0x8000):
    """fixup_cmd: callable(linkedit_fileoff) -> load command bytes."""
    cmds = [seg_cmd("__PAGEZERO", 0, 0x100000000, 0, 0, 0),
            seg_cmd("__TEXT", TEXT_VM, 0x4000, 0, 0x4000, 5),
            seg_cmd("__DATA", DATA_VM, data_vmsize, DATA_FILEOFF, 0x4000, 3),
            seg_cmd("__LINKEDIT", DATA_VM + data_vmsize, 0x4000,
                    LINKEDIT_FILEOFF, len(linkedit), 1),
            struct.pack("<IIQQ", 0x80000028, 24, 0x100, 0),  # LC_MAIN
            fixup_cmd(LINKEDIT_FILEOFF)]
    cmds += [dylib_cmd(f"/System/Library/Frameworks/F{i}.framework/F{i}")
             for i in range(n_dylibs)]
    sizeofcmds = sum(len(c) for c in cmds)
    hdr = struct.pack("<IIIIIIII", 0xFEEDFACF, 0x0100000C, 0, 2,
                      len(cmds), sizeofcmds, 0x200085, 0)
    img = bytearray(LINKEDIT_FILEOFF + len(linkedit))
    img[:32] = hdr
    pos = 32
    for c in cmds:
        img[pos:pos + len(c)] = c
        pos += len(c)
    for off, val in (data_slots or {}).items():
        struct.pack_into("<Q", img, DATA_FILEOFF + off, val)
    img[LINKEDIT_FILEOFF:] = linkedit
    return bytes(img)


def dyld_info_guest(rebase=b"", bind=b"", weak=b"", lazy=b"", cmd=0x22,
                    data_slots=None, n_dylibs=1, data_vmsize=0x8000):
    streams = [rebase, bind, weak, lazy]
    offs, pos = [], LINKEDIT_FILEOFF
    for st in streams:
        offs.append((pos if st else 0, len(st)))
        pos += len(st)
    linkedit = b"".join(streams)
    def fixup_cmd(_):
        flat = [x for pair in offs for x in pair] + [0, 0]  # export trie
        return struct.pack("<12I", cmd, 48, *flat)
    return build(linkedit, fixup_cmd, data_slots, n_dylibs, data_vmsize)


def chained_guest(imports, slots, imports_format=2, pointer_format=6,
                  page_start=0, extras=(), compress_pool=False):
    """imports: [(name, weak, addend)]; slots: {data_off: raw_u64}."""
    pool = b"\0"
    name_offs = []
    for name, _, _ in imports:
        name_offs.append(len(pool))
        pool += name.encode() + b"\0"
    entries = b""
    for (name, weak, addend), noff in zip(imports, name_offs):
        if imports_format == 1:
            entries += struct.pack("<I", 1 | (weak << 8) | (noff << 9))
        elif imports_format == 2:
            entries += struct.pack("<Ii", 1 | (weak << 8) | (noff << 9), addend)
        else:
            entries += struct.pack("<QQ", 1 | (weak << 16) | (noff << 32),
                                   addend & 0xFFFFFFFFFFFFFFFF)
    # starts: seg_count=3, only __DATA (index 2) has chains
    seg_info = struct.pack("<IHHQIH", 22 + 2 + 2 * len(extras), 0x4000,
                           pointer_format, DATA_FILEOFF, 0, 1)
    seg_info += struct.pack("<H", page_start)
    for e in extras:
        seg_info += struct.pack("<H", e)
    starts = struct.pack("<IIII", 3, 0, 0, 16) + seg_info
    header_len = 28
    imports_off = header_len + len(starts)
    symbols_off = imports_off + len(entries)
    pool_blob = zlib.compress(pool) if compress_pool else pool
    header = struct.pack("<7I", 0, header_len, imports_off, symbols_off,
                         len(imports), imports_format,
                         1 if compress_pool else 0)
    blob = header + starts + entries + pool_blob
    def fixup_cmd(off):
        return struct.pack("<IIII", 0x80000034, 16, off, len(blob))
    return build(blob, fixup_cmd, slots)


def run(img, tmp, name):
    path = os.path.join(tmp, name)
    open(path, "wb").write(img)
    trace = os.path.join(tmp, name + ".trace.json")
    env = dict(os.environ, INA_TRACE_PATH=trace)
    p = subprocess.run([LOADER, "--dry-run", path], capture_output=True,
                       text=True, timeout=60, env=env)
    data = json.load(open(trace)) if os.path.isfile(trace) else None
    return p, data


def check(cond, msg):
    if not cond:
        print("FAIL:", msg)
        sys.exit(1)
    print("ok:", msg)


def main():
    tmp = tempfile.mkdtemp(prefix="ina-loader-formats-")

    # 1. dyld-info (LC_DYLD_INFO, not _ONLY): DO_REBASE_ADD_ADDR_ULEB,
    #    imm/uleb-times-skipping, text32 types, DO_BIND_ADD_ADDR_ULEB,
    #    DO_BIND_ULEB_TIMES_SKIPPING, imm-scaled, weak missing = null.
    rebase = bytes([0x11, 0x22]) + uleb(0) + bytes([0x70]) + uleb(16) \
        + bytes([0x52, 0x80]) + uleb(2) + uleb(8) \
        + bytes([0x12, 0x22]) + uleb(0x100) + bytes([0x51]) \
        + bytes([0x13, 0x22]) + uleb(0x108) + bytes([0x51, 0x00])
    bind = bytes([0x11, 0x40]) + b"_malloc\0" + bytes([0x51, 0x72]) \
        + uleb(0x200) + bytes([0xA0]) + uleb(16) + bytes([0x90]) \
        + bytes([0x40]) + b"_free\0" + bytes([0xC0]) + uleb(2) + uleb(8) \
        + bytes([0xB1]) \
        + bytes([0x41]) + b"_ina_no_such_weak\0" + bytes([0x90, 0x00])
    weak = bytes([0x11, 0x40]) + b"_ina_no_such_weak2\0" \
        + bytes([0x51, 0x72]) + uleb(0x300) + bytes([0x90, 0x00])
    slots = {o: DATA_VM + o for o in (0, 24, 32, 40, 56)}
    p, tr = run(dyld_info_guest(rebase, bind, weak, data_slots=slots),
                tmp, "dyld-info")
    check(p.returncode == 0, f"dyld-info opcodes+weak dry-run rc={p.returncode} {p.stderr[-300:]}")
    names = {s["name"] for s in tr["symbols"]}
    check({"_malloc", "_free"} <= names, "dyld-info trace symbols")

    # 2. chained imports format 2 (addend) + multi-start page + weak.
    bind0 = (1 << 63) | (0 << 51) | (1 << 24) | 0          # ordinal 0, +1
    rebase1 = (2 << 51) | 0x4000                           # offset, next 8B
    bind1 = (1 << 63) | (2 << 51) | 1                      # ordinal 1, next 8B
    bind2 = (1 << 63) | 2                                  # weak missing
    img = chained_guest(
        [("_malloc", 0, 16), ("_free", 0, -8), ("_ina_missing_chained", 1, 0)],
        {0x00: bind0, 0x40: rebase1, 0x48: bind1, 0x50: bind2},
        imports_format=2, pointer_format=6,
        page_start=0x8000, extras=[0x0000, 0x8040])
    p, tr = run(img, tmp, "chained-fmt2")
    check(p.returncode == 0, f"chained imports fmt2+multi-start rc={p.returncode} {p.stderr[-300:]}")
    names = {s["name"] for s in tr["symbols"]}
    check(names == {"_malloc", "_free", "_ina_missing_chained"},
          f"chained fmt2 trace names {names}")

    # 3. chained imports format 3 (addend64) + zlib pool + pointer
    #    format 12 (auth bind, plain bind, auth rebase, plain rebase).
    def arm64e(next_, bind_, auth_, low):
        return (auth_ << 63) | (bind_ << 62) | (next_ << 51) | low
    slots = {
        0x00: arm64e(1, 1, 1, 0),                          # auth bind _malloc
        0x08: arm64e(1, 1, 0, ((-4 & 0xFF) << 24) | 1),   # bind _free -4
        0x10: arm64e(1, 0, 1, 0x4010),                     # auth rebase offset
        0x18: arm64e(0, 0, 0, DATA_VM + 0x20),             # rebase vmaddr
    }
    img = chained_guest([("_malloc", 0, 0x100000000), ("_free", 0, 0)],
                        slots, imports_format=3, pointer_format=12,
                        compress_pool=True)
    p, tr = run(img, tmp, "chained-fmt3")
    check(p.returncode == 0, f"chained imports fmt3+zlib+ptr12 rc={p.returncode} {p.stderr[-300:]}")
    names = {s["name"] for s in tr["symbols"]}
    check(names == {"_malloc", "_free"}, f"chained fmt3 trace names {names}")

    # 4. fat wrapper: arm64 slice selected by the loader itself.
    thin = dyld_info_guest(bind=bytes([0x11, 0x40]) + b"_malloc\0"
                           + bytes([0x51, 0x72]) + uleb(0) + bytes([0x90, 0]))
    fat = struct.pack(">II", 0xCAFEBABE, 2)
    fat += struct.pack(">IIIII", 0xC, 9, 0x1000, 16, 12)          # armv7 dummy
    fat += struct.pack(">IIIII", 0x0100000C, 0, 0x4000, len(thin), 14)
    fat = fat.ljust(0x4000, b"\0") + thin
    p, _ = run(fat, tmp, "fat")
    check(p.returncode == 0, f"fat arm64 slice rc={p.returncode} {p.stderr[-200:]}")

    # 5. trace caps: 9000 missing symbols + 70 frameworks (old caps
    #    8192/64 truncated Provenance).
    bind = bytearray([0x11, 0x51, 0x72]) + uleb(0)
    for i in range(9000):
        bind += bytes([0x40]) + f"_ina_missing_{i}\0".encode() + bytes([0x90])
    bind += bytes([0x00])
    img = dyld_info_guest(bind=bytes(bind), n_dylibs=70, data_vmsize=0x20000)
    p, tr = run(img, tmp, "trace-cap")
    check(p.returncode == 65, f"trace-cap guest refused rc={p.returncode}")
    t = tr["totals"]
    check(t["frameworks"] >= 70 and t["symbols"] >= 9000 and t["missing"] >= 9000,
          f"trace totals beyond old caps: {t}")

    # 6. malformed rebase (bad segment index): clean die, no SIGSEGV.
    bad = bytes([0x11, 0x29]) + uleb(0) + bytes([0x51, 0x00])
    p, _ = run(dyld_info_guest(rebase=bad), tmp, "malformed")
    check(p.returncode == 65 and "segment index 9" in p.stderr,
          f"malformed stream diagnostic rc={p.returncode} {p.stderr[-200:]}")

    print("loader formats test PASS")


if __name__ == "__main__":
    main()
