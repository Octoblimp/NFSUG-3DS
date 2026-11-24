"""Dump the DWARF v1 debug info of `Gamecube Files/Speed.elf` (TASKS.md #13).

The UG1 GameCube build was compiled with SN Systems' GCC 2.95.3 ("SN BUILD v1.76
for Nintendo Gamecube") and keeps full DWARF v1 in `.debug`: every translation
unit, every struct/class/union/enum layout, every function with its address
range, parameters and return type, and every global variable with its address.
NFSU2-3DS read symbols only; this is what UG1 adds.

usage: dwarf1_dump.py [--elf PATH] [--out DIR]
writes  DIR/tus.txt        translation units (source file, pc range)
        DIR/structs.txt    struct/class/union layouts (+ enums, typedefs), by name
        DIR/functions.txt  functions: address, size, prototype, translation unit
        DIR/globals.txt    global/static variables: address, type, name, TU
default DIR is docs/gc_symbols.  The .txt dumps are regenerated, never edited.

DWARF v1 (Unix International, 1992): .debug is a flat list of entries,
  u32 length (< 8 = padding), u16 tag, then attributes (u16 name; form = name & 0xF).
Children follow their parent up to the parent's AT_sibling.  References are
offsets into .debug.  Big-endian here (PowerPC).
"""
import argparse
import os
import struct
import sys
from collections import defaultdict

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# ---------------------------------------------------------------- constants
TAG = {
    0x01: "array_type", 0x02: "class_type", 0x03: "entry_point", 0x04: "enumeration_type",
    0x05: "formal_parameter", 0x06: "global_subroutine", 0x07: "global_variable",
    0x0A: "label", 0x0B: "lexical_block", 0x0C: "local_variable", 0x0D: "member",
    0x0F: "pointer_type", 0x10: "reference_type", 0x11: "compile_unit", 0x12: "string_type",
    0x13: "structure_type", 0x14: "subroutine", 0x15: "subroutine_type", 0x16: "typedef",
    0x17: "union_type", 0x18: "unspecified_parameters", 0x19: "variant", 0x1A: "common_block",
    0x1B: "common_inclusion", 0x1C: "inheritance", 0x1D: "inlined_subroutine", 0x1E: "module",
    0x1F: "ptr_to_member_type", 0x20: "set_type", 0x21: "subrange_type", 0x22: "with_stmt",
}
# attribute numbers (name >> 4)
AT_SIBLING, AT_LOCATION, AT_NAME = 0x001, 0x002, 0x003
AT_FUND_TYPE, AT_MOD_FUND_TYPE, AT_USER_DEF_TYPE, AT_MOD_U_D_TYPE = 0x005, 0x006, 0x007, 0x008
AT_SUBSCR_DATA, AT_BYTE_SIZE, AT_BIT_OFFSET, AT_BIT_SIZE = 0x00A, 0x00B, 0x00C, 0x00D
AT_ELEMENT_LIST, AT_LOW_PC, AT_HIGH_PC, AT_CONST_VALUE = 0x010, 0x011, 0x012, 0x01C
AT_MEMBER, AT_VIRTUAL, AT_PRIVATE, AT_PROTECTED = 0x014, 0x030, 0x024, 0x026
AT_MANGLED = 0x020  # GCC: the mangled (link) name of a function/variable

FUND = {
    0x0001: "char", 0x0002: "signed char", 0x0003: "unsigned char", 0x0004: "short",
    0x0005: "signed short", 0x0006: "unsigned short", 0x0007: "int", 0x0008: "signed int",
    0x0009: "unsigned int", 0x000A: "long", 0x000B: "signed long", 0x000C: "unsigned long",
    0x000D: "void *", 0x000E: "float", 0x000F: "double", 0x0010: "long double",
    0x0011: "complex", 0x0012: "double complex", 0x0014: "void", 0x0015: "bool",
    0x0016: "short complex", 0x0017: "long double complex",
    0x8008: "long long", 0x8208: "unsigned long long",  # GNU extensions
}
MOD = {0x01: "*", 0x02: "&", 0x03: "const", 0x04: "volatile"}
OP_REG, OP_BASEREG, OP_ADDR, OP_CONST, OP_DEREF2, OP_DEREF4, OP_ADD = 1, 2, 3, 4, 5, 6, 7


# ---------------------------------------------------------------- parsing
class Die:
    __slots__ = ("off", "end", "tag", "a", "children", "parent")

    def __init__(self, off, end, tag, a):
        self.off, self.end, self.tag, self.a = off, end, tag, a
        self.children, self.parent = [], None

    def name(self):
        return self.a.get(AT_NAME)


def read_section(path, name):
    with open(path, "rb") as f:
        d = f.read()
    shoff, = struct.unpack_from(">I", d, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from(">HHH", d, 0x2E)
    sh = [struct.unpack_from(">IIIIII", d, shoff + i * shentsize) for i in range(shnum)]
    stroff = sh[shstrndx][4]
    for nm, typ, flags, addr, off, size in sh:
        q = d.index(b"\0", stroff + nm)
        if d[stroff + nm:q].decode() == name:
            return d[off:off + size]
    raise SystemExit("no %s section in %s" % (name, path))


def parse(dbg):
    dies = {}
    order = []
    o, n = 0, len(dbg)
    while o + 4 <= n:
        ln, = struct.unpack_from(">I", dbg, o)
        if ln < 8:
            o += 4 if ln < 4 else ln
            continue
        tag, = struct.unpack_from(">H", dbg, o + 4)
        p, end, a = o + 6, o + ln, {}
        while p < end:
            at, = struct.unpack_from(">H", dbg, p)
            p += 2
            form, num = at & 0xF, at >> 4
            if form in (1, 2, 6):
                v, = struct.unpack_from(">I", dbg, p); p += 4
            elif form == 5:
                v, = struct.unpack_from(">H", dbg, p); p += 2
            elif form == 7:
                v, = struct.unpack_from(">Q", dbg, p); p += 8
            elif form == 3:
                k, = struct.unpack_from(">H", dbg, p); v = bytes(dbg[p + 2:p + 2 + k]); p += 2 + k
            elif form == 4:
                k, = struct.unpack_from(">I", dbg, p); v = bytes(dbg[p + 4:p + 4 + k]); p += 4 + k
            elif form == 8:
                q = dbg.index(b"\0", p); v = dbg[p:q].decode("latin-1"); p = q + 1
            else:
                break  # unknown form: stop reading this entry's attributes
            a[num] = v
        d = Die(o, end, tag, a)
        dies[o] = d
        order.append(d)
        o = end
    # tree: an entry's children run from its end to its sibling
    stack = []
    for d in order:
        while stack and d.off >= stack[-1].a.get(AT_SIBLING, stack[-1].end):
            stack.pop()
        if stack:
            d.parent = stack[-1]
            stack[-1].children.append(d)
        sib = d.a.get(AT_SIBLING)
        if sib is not None and sib > d.end:
            stack.append(d)
    return dies, order


# ---------------------------------------------------------------- types
class Types:
    def __init__(self, dies):
        self.dies = dies

    def ref(self, off, depth=0):
        d = self.dies.get(off)
        if d is None:
            return "<ref 0x%x>" % off
        nm = d.name()
        t = TAG.get(d.tag, "tag_%x" % d.tag)
        if t in ("structure_type", "class_type", "union_type", "enumeration_type", "typedef"):
            kw = {"structure_type": "struct ", "class_type": "class ", "union_type": "union ",
                  "enumeration_type": "enum ", "typedef": ""}[t]
            return kw + (nm or "<anon@0x%x>" % off)
        if t == "array_type" and depth < 8:
            return self.array(d, depth)
        if t == "subroutine_type":
            return "%s (*)()" % self.of(d, depth + 1)
        if t == "pointer_type" and depth < 8:
            return self.of(d, depth + 1) + " *"
        if t == "ptr_to_member_type":
            return "<ptr-to-member>"
        return nm or "<%s@0x%x>" % (t, off)

    def modded(self, blk, base_is_fund, depth):
        mods = []
        if base_is_fund:
            base = FUND.get(struct.unpack_from(">H", blk, len(blk) - 2)[0], "fund?")
            mods = blk[:-2]
        else:
            base = self.ref(struct.unpack_from(">I", blk, len(blk) - 4)[0], depth + 1)
            mods = blk[:-4]
        s = base
        for m in reversed(mods):  # first modifier binds outermost
            mm = MOD.get(m, "?")
            s = "%s %s" % (mm, s) if mm in ("const", "volatile") else s + " " + mm
        return s

    def of(self, d, depth=0):
        a = d.a
        if AT_FUND_TYPE in a:
            return FUND.get(a[AT_FUND_TYPE], "fund_0x%x" % a[AT_FUND_TYPE])
        if AT_USER_DEF_TYPE in a:
            return self.ref(a[AT_USER_DEF_TYPE], depth)
        if AT_MOD_FUND_TYPE in a:
            return self.modded(a[AT_MOD_FUND_TYPE], True, depth)
        if AT_MOD_U_D_TYPE in a:
            return self.modded(a[AT_MOD_U_D_TYPE], False, depth)
        return "void"

    def array(self, d, depth=0):
        blk = d.a.get(AT_SUBSCR_DATA, b"")
        dims, elem, p = [], "?", 0
        while p < len(blk):
            fmt = blk[p]; p += 1
            if fmt == 8:  # FMT_ET: element type follows as an attribute
                at, = struct.unpack_from(">H", blk, p); p += 2
                num, form = at >> 4, at & 0xF
                fake = Die(0, 0, 0, {})
                if form == 5:
                    fake.a[num] = struct.unpack_from(">H", blk, p)[0]
                elif form == 2:
                    fake.a[num] = struct.unpack_from(">I", blk, p)[0]
                elif form == 3:
                    k, = struct.unpack_from(">H", blk, p); fake.a[num] = blk[p + 2:p + 2 + k]
                elem = self.of(fake, depth + 1)
                break
            # index type: fund (2) or user (4); bounds: const (4) or location block (2+k)
            p += 2 if fmt in (0, 1, 2, 3) else 4
            bounds = []
            for kind in ((fmt >> 1) & 1, fmt & 1):
                if kind == 0:
                    bounds.append(struct.unpack_from(">i", blk, p)[0]); p += 4
                else:
                    k, = struct.unpack_from(">H", blk, p); p += 2 + k; bounds.append(None)
            lo, hi = bounds
            dims.append("" if hi is None or lo is None else str(hi - lo + 1))
        return elem + "".join("[%s]" % x for x in dims)


def member_offset(blk):
    """AT_location of a member: OP_CONST n, OP_ADD -> n."""
    if not blk:
        return None
    p, stack = 0, []
    while p < len(blk):
        op = blk[p]; p += 1
        if op in (OP_REG, OP_BASEREG, OP_ADDR, OP_CONST):
            v, = struct.unpack_from(">I", blk, p); p += 4
            stack.append(v)
        elif op == OP_ADD and len(stack) >= 2:
            b, a = stack.pop(), stack.pop(); stack.append(a + b)
        elif op == OP_ADD and len(stack) == 1:
            pass
        else:
            return None
    return stack[-1] if stack else None


def addr_of(blk):
    if blk and blk[0] == OP_ADDR and len(blk) >= 5:
        return struct.unpack_from(">I", blk, 1)[0]
    return None


# ---------------------------------------------------------------- output
def cu_of(d):
    while d is not None and d.tag != 0x11:
        d = d.parent
    return d


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--elf", default=os.path.join(ROOT, "Gamecube Files", "Speed.elf"))
    ap.add_argument("--out", default=os.path.join(ROOT, "docs", "gc_symbols"))
    args = ap.parse_args()
    dbg = read_section(args.elf, ".debug")
    dies, order = parse(dbg)
    T = Types(dies)
    os.makedirs(args.out, exist_ok=True)

    cus = [d for d in order if d.tag == 0x11]
    with open(os.path.join(args.out, "tus.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("# Translation units in Speed.elf (DWARF v1), generated by tools/dwarf1_dump.py\n")
        f.write("# low_pc   high_pc   source\n")
        for c in cus:
            f.write("%08x  %08x  %s\n" % (c.a.get(AT_LOW_PC, 0), c.a.get(AT_HIGH_PC, 0), c.name()))

    # ---- types: keep the first full definition of each named aggregate
    seen = {}
    for d in order:
        t = TAG.get(d.tag)
        if t in ("structure_type", "class_type", "union_type", "enumeration_type") and d.name():
            key = (t, d.name())
            if AT_BYTE_SIZE not in d.a:
                continue  # a forward declaration
            if key not in seen or (not seen[key].children and d.children):
                seen[key] = d
    with open(os.path.join(args.out, "structs.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("# Aggregate layouts in Speed.elf (DWARF v1), generated by tools/dwarf1_dump.py\n")
        f.write("# offsets are hex; one definition per name (first complete one).\n\n")
        for (t, nm), d in sorted(seen.items(), key=lambda kv: kv[0][1].lower()):
            cu = cu_of(d)
            if t == "enumeration_type":
                f.write("enum %s  // size 0x%x  (%s)\n{\n" % (nm, d.a.get(AT_BYTE_SIZE, 0), cu.name() if cu else "?"))
                el = d.a.get(AT_ELEMENT_LIST, b"")
                p, items = 0, []
                while p + 4 < len(el):  # DWARF v1 lists enumerators in reverse
                    v, = struct.unpack_from(">i", el, p); p += 4
                    q = el.index(b"\0", p); items.append((v, el[p:q].decode("latin-1"))); p = q + 1
                for v, s in reversed(items):
                    f.write("    %s = %d,\n" % (s, v))
                f.write("};\n\n")
                continue
            kw = {"structure_type": "struct", "class_type": "class", "union_type": "union"}[t]
            f.write("%s %s  // size 0x%x  (%s)\n{\n" % (kw, nm, d.a.get(AT_BYTE_SIZE, 0), cu.name() if cu else "?"))
            for c in d.children:
                ct = TAG.get(c.tag)
                if ct == "inheritance":
                    f.write("    /* base %s */ : %s\n" % (
                        "0x%x" % (member_offset(c.a.get(AT_LOCATION)) or 0), T.of(c)))
                elif ct == "member":
                    off = member_offset(c.a.get(AT_LOCATION))
                    bits = ""
                    if AT_BIT_SIZE in c.a:
                        bits = " : %d /*bit_off %d*/" % (c.a[AT_BIT_SIZE], c.a.get(AT_BIT_OFFSET, 0))
                    f.write("    /* %s */ %s %s%s;\n" % (
                        "0x%04x" % off if off is not None else "  ??  ", T.of(c), c.name() or "<anon>", bits))
                elif ct in ("global_subroutine", "subroutine"):
                    f.write("    /* method */ %s %s();\n" % (T.of(c), c.name()))
            f.write("};\n\n")
        f.write("\n# ---- typedefs\n")
        tds = {}
        for d in order:
            if d.tag == 0x16 and d.name() and d.name() not in tds:
                tds[d.name()] = T.of(d)
        for nm in sorted(tds, key=str.lower):
            f.write("typedef %s %s;\n" % (tds[nm], nm))

    # ---- functions
    funcs = []
    for d in order:
        if d.tag in (0x06, 0x14) and AT_LOW_PC in d.a:
            params = []
            for c in d.children:
                if c.tag == 0x05:
                    params.append("%s %s" % (T.of(c), c.name() or ""))
                elif c.tag == 0x18:
                    params.append("...")
            cu = cu_of(d)
            funcs.append((d.a[AT_LOW_PC], d.a.get(AT_HIGH_PC, d.a[AT_LOW_PC]),
                          "%s %s(%s)" % (T.of(d), d.name() or "?", ", ".join(p.strip() for p in params)),
                          d.a.get(AT_MANGLED, ""), cu.name() if cu else "?",
                          "static " if d.tag == 0x14 else ""))
    funcs.sort()
    with open(os.path.join(args.out, "functions.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("# Functions in Speed.elf (DWARF v1), generated by tools/dwarf1_dump.py\n")
        f.write("# address   size   prototype   [mangled]   {translation unit}\n")
        for lo, hi, proto, mangled, cu, st in funcs:
            f.write("%08x %6x  %s%s%s  {%s}\n" % (lo, hi - lo, st, proto,
                                                  ("  [%s]" % mangled) if mangled else "", cu))

    # ---- globals
    gl = []
    for d in order:
        if d.tag in (0x07, 0x0C) and AT_LOCATION in d.a:
            ad = addr_of(d.a[AT_LOCATION])
            if ad is None:
                continue
            cu = cu_of(d)
            gl.append((ad, T.of(d), d.name() or "?", cu.name() if cu else "?",
                       "static " if d.tag == 0x0C else ""))
    gl.sort()
    with open(os.path.join(args.out, "globals.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("# Global / static variables in Speed.elf (DWARF v1), generated by tools/dwarf1_dump.py\n")
        for ad, ty, nm, cu, st in gl:
            f.write("%08x  %s%s %s  {%s}\n" % (ad, st, ty, nm, cu))

    print("%d entries, %d TUs, %d aggregates, %d functions, %d globals -> %s" % (
        len(order), len(cus), len(seen), len(funcs), len(gl), os.path.relpath(args.out, ROOT)))


if __name__ == "__main__":
    main()
