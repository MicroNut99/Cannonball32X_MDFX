#!/usr/bin/env python3
"""sort_structs.py <krikzz's lib_base/structs.sv> <out> - the same typedefs in dependency order (Verilator wants
each type declared before it is used; Quartus does not mind). Only for the simulation."""
import re, sys
src = open(sys.argv[1]).read()
src = re.sub(r'//[^\n]*', '', src)
blocks = re.findall(r'(typedef\s+struct\s*\{.*?\}\s*(\w+)\s*;|interface\s+(\w+).*?endinterface)', src, re.S)
items = []
for text, tname, iname in blocks:
    items.append((tname or iname, text))
names = {n for n, _ in items}
done, out = set(), []
def emit(n):
    if n in done: return
    t = dict(items)[n]
    done.add(n)
    for m in re.findall(r'\b(\w+)\b', t):
        if m in names and m != n: emit(m)
    out.append(t)
for n, _ in items: emit(n)
open(sys.argv[2], 'w').write('\n\n'.join(out) + '\n')
