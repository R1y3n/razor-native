#!/usr/bin/env python3
"""Generate COM vtable stub declarations from MinGW's D3D8 header."""
import re, sys
H = '/usr/i686-w64-mingw32/include/d3d8.h'
src = open(H).read()

def methods(interface):
    start = src.index('#define INTERFACE %s\n' % interface)
    end = src.index('#undef INTERFACE', start)
    sec = src[start:end]
    pat = re.compile(r'STDMETHOD(?:_\([^)]*\)|\((\w+)\))\((.*?)\)\s*PURE;', re.S)
    out = []
    for m in pat.finditer(sec):
        name = m.group(1)
        if not name:
            name = re.search(r'STDMETHOD_\([^,]+,\s*(\w+)', sec[m.start():m.start()+90]).group(1)
        args = re.sub(r'^\s*THIS_?\s*', '', m.group(2), flags=re.S).strip()
        nargs = 0 if not args else args.count(',') + 1
        out.append((name, nargs))
    return out

