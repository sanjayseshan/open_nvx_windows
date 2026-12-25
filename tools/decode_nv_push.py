#!/usr/bin/env python3
"""Decode NVK push dumps written by nvkmd_nvx (C:\\nvx_push.bin).

usage: decode_nv_push.py <nvx_push.bin> [byte_offset_of_interest] [context_dwords]

Each record: 'NPUH' magic, VA lo, VA hi, byte count, then the raw push.  Method
headers are the Fermi+ format (type 31:29, count 28:16, subc 15:13, mthd 11:0).
Method names come from Mesa's class headers for the class bound on that subc
(SET_OBJECT is tracked; defaults: 0=3D 1=compute 2=I2M 3=2D 4=copy).
"""
import re
import struct
import sys
from pathlib import Path

HDR = Path(__file__).resolve().parent.parent / 'build/cache/nvk-win-x64/src/src/nouveau/headers/nvidia/classes'
DEFAULT_SUBC = {0: 0xc797, 1: 0xc7c0, 2: 0xa140, 3: 0x902d, 4: 0xc7b5}
HOST = 0xc56f  # host/channel methods (< 0x100) share the GPFIFO class layout
_names = {}


def names(cls):
    if cls in _names:
        return _names[cls]
    table = {}
    f = HDR / ('cl%04x.h' % cls)
    if f.exists():
        lines = [l for l in f.read_text().splitlines() if l.startswith('#define')]
        # A method define is a hex offset whose next define is one of its bitfields
        # (hi:lo); that keeps field *values* (also hex) out of the table.
        for k, l in enumerate(lines):
            m = re.match(r'#define\s+(NV[0-9A-F]{4}_[A-Z0-9_]+)(\(([a-z])\))?\s+\(?(0x[0-9A-Fa-f]+)(\+\(\3\)\*(\d+))?\)?\s*$', l)
            if not m:
                continue
            nxt = lines[k + 1] if k + 1 < len(lines) else ''
            if not re.search(r'\s\d+:\d+\s*$', nxt):
                continue
            name, base = m.group(1), int(m.group(4), 16)
            if base % 4 or base >= 0x4000:
                continue
            if m.group(2):
                stride = int(m.group(6) or 4)
                for idx in range(64):
                    table.setdefault(base + idx * stride, '%s(%d)' % (name, idx))
            else:
                table.setdefault(base, name)
    _names[cls] = table
    return table


def mname(subc_cls, mthd):
    cls = HOST if mthd < 0x100 else subc_cls
    n = names(cls).get(mthd)
    if n is None and cls != HOST:
        # arrays: NVC797_FOO(i) are macros; report base
        return 'mthd 0x%04x' % mthd
    return n or 'mthd 0x%04x' % mthd


def decode(words, base_off, focus=None, ctx=24):
    subc_cls = dict(DEFAULT_SUBC)
    out = []
    i = 0
    while i < len(words):
        h = words[i]
        typ, cnt, subc, mth = h >> 29, (h >> 16) & 0x1fff, (h >> 13) & 7, (h & 0xfff) << 2
        line_off = base_off + i * 4
        if typ == 4:  # IMMD
            out.append((line_off, 'IMMD subc%d %s = 0x%x' % (subc, mname(subc_cls[subc], mth), cnt)))
            i += 1
            continue
        if typ not in (1, 3, 5) or cnt == 0:
            out.append((line_off, 'raw 0x%08x (type %d)' % (h, typ)))
            i += 1
            continue
        data = words[i + 1:i + 1 + cnt]
        for k, d in enumerate(data):
            m = mth if typ == 3 else (mth + 4 * k if typ == 1 else (mth if k == 0 else mth + 4))
            if m == 0 and k == 0:  # SET_OBJECT
                subc_cls[subc] = d & 0xffff
            out.append((line_off + 4 + 4 * k, '%s subc%d %s = 0x%x' % (
                {1: 'INC ', 3: 'NINC', 5: '1INC'}[typ], subc, mname(subc_cls[subc], m), d)))
        i += 1 + cnt
    for off, txt in out:
        if focus is None or abs(off - focus) <= ctx * 4:
            mark = ' <<<' if focus is not None and off <= focus < off + 4 else ''
            print('%06x  %s%s' % (off, txt, mark))


def main():
    blob = Path(sys.argv[1]).read_bytes()
    focus = int(sys.argv[2], 0) if len(sys.argv) > 2 else None
    ctx = int(sys.argv[3], 0) if len(sys.argv) > 3 else 24
    p = 0
    rec = 0
    while p + 16 <= len(blob):
        magic, lo, hi, n = struct.unpack_from('<4I', blob, p)
        if magic != 0x4855504e:
            sys.exit('bad record magic at %d' % p)
        va = lo | (hi << 32)
        words = list(struct.unpack_from('<%dI' % (n // 4), blob, p + 16))
        print('=== push %d va=0x%x bytes=0x%x' % (rec, va, n))
        decode(words, 0, focus if rec == 0 else None, ctx)
        p += 16 + n
        rec += 1


if __name__ == '__main__':
    main()
