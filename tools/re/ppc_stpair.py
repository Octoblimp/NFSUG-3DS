"""Stores to [rA + D1] and [rA + D2] (same rA) within WIN instructions, in Speed.elf's .text.

python ppc_stpair.py <repo> 0xD1 0xD2 [win=8]
"""
import sys

sys.path.insert(0, sys.argv[1] + '/tools')
import gc_xref as X

d1, d2 = int(sys.argv[2], 16), int(sys.argv[3], 16)
win = int(sys.argv[4]) if len(sys.argv) > 4 else 8
data, secs, syms = X.load()
code = list(X.text_words(data, secs))
fsyms = [s for s in syms if s[0] >= 0x80000000]


def store(w):
    if (w >> 26) in (36, 37, 52):   # stw, stwu, stfs
        return (w >> 16) & 31, w & 0xffff
    return None


for i, (a, w) in enumerate(code):
    s = store(w)
    if not s or s[1] != d1:
        continue
    for j in range(max(0, i - win), min(len(code), i + win)):
        t = store(code[j][1])
        if t and t[1] == d2 and t[0] == s[0]:
            print('%08x  %s' % (a, X.owner(fsyms, a)))
            break
