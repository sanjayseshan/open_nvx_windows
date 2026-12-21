#!/usr/bin/env python3
"""Apply WINVBE's NT image flags and checksum without external Python modules."""
import struct
import sys

path, *options = sys.argv[1:]
data = bytearray(open(path, "rb").read())
pe = struct.unpack_from("<I", data, 0x3C)[0]
if data[pe:pe + 4] != b"PE\0\0":
    raise SystemExit(f"{path}: invalid PE signature")
sections = struct.unpack_from("<H", data, pe + 6)[0]
optional_size = struct.unpack_from("<H", data, pe + 20)[0]
optional = pe + 24
if "noentry" in options:
    struct.pack_into("<I", data, optional + 16, 0)
# NT 3.1's loader must not see the generic NT 4.0 OS version emitted by
# the shared OpenRM link. Match ages2001's NT 3.x images (1.0 here); the
# NT 3.10 target ABI is represented separately by SubsystemVersion.
struct.pack_into("<HH", data, optional + 40, 1, 0)
struct.pack_into("<I", data, optional + 64, 0)
data[optional + 2] = 3
data[optional + 3] = 10
struct.pack_into("<H", data, optional + 70, 0)
if path.lower().endswith(".sys"):
    characteristics = struct.unpack_from("<H", data, pe + 22)[0]
    struct.pack_into("<H", data, pe + 22, characteristics & ~0x2000)
if "nonpaged" in options:
    table = pe + 24 + optional_size
    for index in range(sections):
        offset = table + index * 40
        name = bytes(data[offset:offset + 8]).rstrip(b"\0")
        if name in (b".text", b".data", b".rdata", b".idata", b".bss"):
            flags = struct.unpack_from("<I", data, offset + 36)[0]
            struct.pack_into("<I", data, offset + 36, flags | 0x08000000)
total = 0
for offset in range(0, len(data) - 1, 2):
    total += struct.unpack_from("<H", data, offset)[0]
    total = (total & 0xFFFF) + (total >> 16)
if len(data) & 1:
    total += data[-1]
    total = (total & 0xFFFF) + (total >> 16)
total = (total & 0xFFFF) + (total >> 16)
total += len(data)
struct.pack_into("<I", data, optional + 64, total)
with open(path, "wb") as stream:
    stream.write(data)
print(path, "checksum", hex(total))
