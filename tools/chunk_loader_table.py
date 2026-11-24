#!/usr/bin/env python3
"""Recover bWare's chunk-ID -> Loader*() dispatch table from the UG1 GameCube Speed.elf
(TASKS.md #14). The PowerPC counterpart of NFSHP2-3DS's tools/chunk_loader_table.py.

`LoadChunks__FP6bChunkiPCc` (0x80047EEC) calls
    TraverseChunks(chunk, size, LoaderTable, n)
and `LoaderTable` (0x802B6684, 188 bytes) is an array of 47 `int (*)(bChunk *)`.
Each loader opens with its own type guard (`if (chunk->ID == 0x...)`), so reading
the table and following the constants each loader compares `chunk->ID` with gives
the complete chunk-ID -> loader map.

Guard decoding: track the register holding `lwz rX, 0(r3)` (bChunk::ID is at +0,
docs/gc_symbols/structs.txt), track `lis`/`ori`/`addi` constants, and record a
constant wherever a `cmpw`/`cmplw` compares the two. Single-instruction thunks
(`b Loader__...`) are followed. A loader that accepts several IDs lists them all.

usage: chunk_loader_table.py [--elf PATH] [--md OUT.md]
"""
import argparse
import os
import struct

from capstone import Cs, CS_ARCH_PPC, CS_MODE_32, CS_MODE_BIG_ENDIAN

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TABLE_SYM = "LoaderTable"
UNLOADER_SYM = "UnloaderTable"


class Elf:
    def __init__(self, path):
        b = self.b = open(path, "rb").read()
        shoff, = struct.unpack_from(">I", b, 0x20)
        shentsize, shnum, _ = struct.unpack_from(">HHH", b, 0x2E)
        secs = [struct.unpack_from(">IIIIIIIIII", b, shoff + i * shentsize) for i in range(shnum)]
        self.secs = [(s[3], s[4], s[5]) for s in secs if s[3] and s[1] == 1]  # PROGBITS with address
        self.sym, self.addr = {}, {}
        for s in secs:
            if s[1] != 2:
                continue
            stroff = secs[s[6]][4]
            for o in range(s[4], s[4] + s[5], 16):
                nm, val, size, info, _, shndx = struct.unpack_from(">IIIBBH", b, o)
                if not val:
                    continue
                e = b.index(b"\0", stroff + nm)
                name = b[stroff + nm:e].decode("latin-1")
                if (info & 0xF) in (1, 2) or val not in self.sym:
                    self.sym[val] = name
                self.addr.setdefault(name, (val, size))

    def read(self, va, n):
        for base, off, size in self.secs:
            if base <= va < base + size:
                return self.b[off + va - base: off + va - base + n]
        raise KeyError(hex(va))


def guards(elf, md, va, depth=0, limit=48, chunkregs=("r3",)):
    """Chunk IDs a loader compares chunk->ID against."""
    code = elf.read(va, limit * 4)
    const, idreg, found = {}, set(), []
    chunkreg = set(chunkregs)
    for ins in md.disasm(code, va):
        m, ops = ins.mnemonic, [o.strip() for o in ins.op_str.split(",")]
        if m in ("b", "bl") and depth < 2 and not found and not idreg:
            # A thunk / wrapper (`b Loader__X` or `bl X::Loader(bChunk *)`) that has not
            # looked at chunk->ID itself: the guard is in the callee. A member function
            # gets `this` in r3 and the chunk in r4, so both are candidates there.
            sub = guards(elf, md, int(ops[0], 0), depth + 1, chunkregs=("r3", "r4"))
            if sub or m == "b":
                return sub
            continue
        if m in ("b", "blr") and found:
            break
        if m in ("mr",) and ops[1] in chunkreg:
            chunkreg.add(ops[0]); continue
        if m == "lwz" and len(ops) == 2 and ops[1] in ("0(%s)" % r for r in chunkreg):
            idreg.add(ops[0]); const.pop(ops[0], None); continue
        if m == "lis":
            const[ops[0]] = (int(ops[1], 0) & 0xFFFF) << 16; idreg.discard(ops[0]); continue
        if m in ("ori",) and ops[1] in const:
            const[ops[0]] = const[ops[1]] | (int(ops[2], 0) & 0xFFFF); continue
        if m in ("addi",) and ops[1] in const:
            const[ops[0]] = (const[ops[1]] + struct.unpack(">h", struct.pack(">H", int(ops[2], 0) & 0xFFFF))[0]) & 0xFFFFFFFF
            continue
        if m in ("addis",) and ops[1] in idreg:
            # cmp idiom: addis rT, rID, -hi ; cmplwi rT, lo  => ID == (hi<<16)+lo
            const["sub:" + ops[0]] = (-struct.unpack(">h", struct.pack(">H", int(ops[2], 0) & 0xFFFF))[0] << 16) & 0xFFFFFFFF
            continue
        if m in ("cmplwi", "cmpwi"):
            r = ops[-2]
            if ("sub:" + r) in const:
                v = (const["sub:" + r] + (int(ops[-1], 0) & 0xFFFF)) & 0xFFFFFFFF
                if v not in found:
                    found.append(v)
            continue
        if m == "xor":
            # `return chunk->ID == K` compiled branch-free: xor rT, rID, rK ; subfic ; adde
            # (LoaderNisInfo).
            a, b = ops[1], ops[2]
            for x, y in ((a, b), (b, a)):
                if x in idreg and y in const and const[y] not in found:
                    found.append(const[y])
            continue
        if m in ("cmpw", "cmplw"):
            a, b = ops[-2], ops[-1]
            for x, y in ((a, b), (b, a)):
                if x in idreg and y in const and const[y] not in found:
                    found.append(const[y])
            continue
        if m in ("blr",) and found:
            break
    return found


def table(elf, sym):
    if sym not in elf.addr:
        return []
    va, size = elf.addr[sym]
    n = size // 4
    return [struct.unpack(">I", elf.read(va + 4 * i, 4))[0] for i in range(n)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--elf", default=os.path.join(ROOT, "Gamecube Files", "Speed.elf"))
    ap.add_argument("--md", default=os.path.join(ROOT, "docs", "formats", "chunk_ids.md"))
    args = ap.parse_args()
    elf = Elf(args.elf)
    md = Cs(CS_ARCH_PPC, CS_MODE_32 | CS_MODE_BIG_ENDIAN)
    loaders = table(elf, TABLE_SYM)
    unloaders = table(elf, UNLOADER_SYM)
    rows = []
    for i, fp in enumerate(loaders):
        ids = guards(elf, md, fp) if fp else []
        un = elf.sym.get(unloaders[i], "") if i < len(unloaders) and unloaders[i] else ""
        rows.append((i, fp, elf.sym.get(fp, "?"), ids, un))
    va, size = elf.addr[TABLE_SYM]
    out = []
    out.append("# Chunk IDs and their loaders (UG1 GameCube `Speed.elf`)\n")
    out.append("Generated by `tools/chunk_loader_table.py` from `%s` (0x%08X, %d entries) -- do not edit.\n"
               % (TABLE_SYM, va, len(loaders)))
    out.append("This table is authoritative for chunk IDs; it supersedes the IDs in the Gemini PDF.\n"
               "IDs are as stored in the file (the GameCube data is big-endian, PC little-endian;\n"
               "the numeric value is the same). `-` = no guard constant decoded (check by hand).\n")
    out.append("| # | Loader | Address | Chunk ID(s) | Unloader |")
    out.append("|---|---|---|---|---|")
    for i, fp, nm, ids, un in rows:
        out.append("| %d | `%s` | 0x%08X | %s | %s |" % (
            i, nm, fp, ", ".join("`0x%08X`" % x for x in ids) if ids else "-", ("`%s`" % un) if un else ""))
    os.makedirs(os.path.dirname(args.md), exist_ok=True)
    open(args.md, "w", encoding="utf-8", newline="\n").write("\n".join(out) + "\n")
    for i, fp, nm, ids, un in rows:
        print("%2d %08X %-55s %s" % (i, fp, nm[:55], " ".join("%08X" % x for x in ids)))


if __name__ == "__main__":
    main()
