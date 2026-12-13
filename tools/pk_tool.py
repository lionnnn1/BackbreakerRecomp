#!/usr/bin/env python3
"""Backbreaker asset archive (PackedOutputX360.pkh/.pkd) tool.
Index .pkh: [u32 count][u32 total name bytes] then per entry [u32 name length incl. NUL][name][u32 offset][u32 size].
  pk_tool.py list  <pkh>                      list entries (offset size name)
  pk_tool.py get   <pkh> <pkd> <pattern> <dir> extract entries whose name contains pattern
  pk_tool.py build <out.pkh> <out.pkd> <root>   pack every file under root (name = path relative to root,
                                                with backslashes), data 0x800-aligned like the original
"""
import os, struct, sys

def read_index(pkh_path):
    d = open(pkh_path, 'rb').read()
    count, _ = struct.unpack_from('<II', d, 0)
    o, ents = 8, []
    while len(ents) < count and o + 4 <= len(d):
        ln, = struct.unpack_from('<I', d, o); o += 4
        name = d[o:o + ln].rstrip(b'\0').decode('latin1'); o += ln
        off, size = struct.unpack_from('<II', d, o); o += 8
        ents.append((name, off, size))
    return ents

def main():
    cmd = sys.argv[1]
    ents = read_index(sys.argv[2])
    if cmd == 'list':
        for n, off, size in ents:
            print(f'{off:10d} {size:9d} {n}')
    elif cmd == 'get':
        pkd, pat, out = sys.argv[3], sys.argv[4].lower(), sys.argv[5]
        with open(pkd, 'rb') as f:
            for n, off, size in ents:
                if pat in n.lower():
                    f.seek(off)
                    data = f.read(size)
                    path = os.path.join(out, n.replace('\\', '/'))
                    os.makedirs(os.path.dirname(path), exist_ok=True)
                    open(path, 'wb').write(data)
                    print(size, n)

def build(pkh_out, pkd_out, root):
    files = []
    for dirpath, _, names in os.walk(root):
        for n in sorted(names):
            full = os.path.join(dirpath, n)
            files.append((os.path.relpath(full, root).replace('/', '\\'), full))
    files.sort()
    # Header: entry count, then the total bytes of all names (NULs included), as in the original.
    name_bytes = sum(len(name.encode('latin1')) + 1 for name, _ in files)
    index = bytearray(struct.pack('<II', len(files), name_bytes))
    with open(pkd_out, 'wb') as pkd:
        for name, full in files:
            data = open(full, 'rb').read()
            off = pkd.tell()
            pkd.write(data)
            pad = (-pkd.tell()) % 0x800
            pkd.write(b'\0' * pad)
            raw = name.encode('latin1') + b'\0'
            index += struct.pack('<I', len(raw)) + raw + struct.pack('<II', off, len(data))
            print(len(data), name)
    open(pkh_out, 'wb').write(index)

if __name__ == '__main__':
    if sys.argv[1] == 'build':
        build(sys.argv[2], sys.argv[3], sys.argv[4])
        sys.exit(0)
    main()
