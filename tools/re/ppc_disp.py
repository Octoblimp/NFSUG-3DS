"""Functions with a load/store at displacement DISP: python ppc_disp.py <repo> 0xDISP [lwz]"""
import collections
import sys

sys.path.insert(0, sys.argv[1] + '/tools')
import gc_xref as X

disp = int(sys.argv[2], 16)
only = sys.argv[3] if len(sys.argv) > 3 else None
OPS = {32: 'lwz', 36: 'stw', 48: 'lfs', 52: 'stfs', 34: 'lbz', 38: 'stb', 40: 'lhz', 42: 'lha'}
data, secs, syms = X.load()
fsyms = [s for s in syms if s[0] >= 0x80000000]
hits = collections.OrderedDict()
for a, w in X.text_words(data, secs):
    op = OPS.get(w >> 26)
    if op and (w & 0xffff) == disp and ((w >> 16) & 31) not in (1, 2, 13) and (not only or op == only):
        hits.setdefault(X.owner(fsyms, a), []).append('%08x %s' % (a, op))
for f, l in hits.items():
    print(f, ' '.join(l[:4]))
