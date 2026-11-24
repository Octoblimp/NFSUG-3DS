"""Virtual calls through vtable slot DISP made with r4 = IMM: python ppc_vcall.py <repo> 0xDISP IMM [win=12]

Finds every `bctrl` that a `lwz rX, DISP(rY)` feeds within WIN instructions and
before which `li r4, IMM` was set, and prints it with the function it is in.
"""
import sys

sys.path.insert(0, sys.argv[1] + '/tools')
import gc_xref as X

disp = int(sys.argv[2], 16)
imm = int(sys.argv[3], 0)
win = int(sys.argv[4]) if len(sys.argv) > 4 else 12
data, secs, syms = X.load()
code = list(X.text_words(data, secs))
fsyms = [s for s in syms if s[0] >= 0x80000000]

for i, (a, w) in enumerate(code):
    if w not in (0x4e800421, 0x4e800021):   # bctrl, blrl
        continue
    back = [c[1] for c in code[max(0, i - win):i]]
    vt = any((x >> 26) == 32 and (x & 0xffff) == disp for x in back)
    li4 = [x for x in back if (x >> 26) == 14 and ((x >> 21) & 31) == 4 and ((x >> 16) & 31) == 0]
    if vt and li4 and (li4[-1] & 0xffff) == imm:
        print('%08x  %s' % (a, X.owner(fsyms, a)))
