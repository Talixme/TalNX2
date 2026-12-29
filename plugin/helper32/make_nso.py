"""Makes an .nso file of a 32-bit module: make_nso.py in.elf out.nso id. elf2nso only takes 64-bit ones."""
import hashlib
import struct
import sys

elf = open(sys.argv[1], "rb").read()
assert elf[:5] == b"\x7fELF\x01", "not a 32-bit elf file"
table, = struct.unpack_from("<I", elf, 28)
sections, = struct.unpack_from("<I", elf, 32)
count, section_count = struct.unpack_from("<H", elf, 44)[0], struct.unpack_from("<H", elf, 48)[0]
parts = []
for i in range(count):
    kind, offset, address, _, size, memory, flags, _ = struct.unpack_from("<8I", elf, table + i * 32)
    if kind == 1:
        parts.append((address, elf[offset:offset + size], memory, flags))
assert [p[3] for p in parts] == [5, 4, 6], "needs code, constants and data"
found = {}
for i in range(section_count):
    s = struct.unpack_from("<10I", elf, sections + i * 40)
    found[s[1]] = s[3], s[5]
    if s[1] == 9:  # SHT_REL
        for at in range(s[4], s[4] + s[5], 8):
            assert struct.unpack_from("<I", elf, at)[0] >= parts[2][0], "the code would have to change when it's loaded"
strings, symbols = found[3] if 3 in found else (0, 0), found[11]
head = bytearray(0x100)
struct.pack_into("<4s3I", head, 0, b"NSO0", 0, 0, 0)
at = len(head)
for i, (address, data, memory, _) in enumerate(parts):
    struct.pack_into("<4I", head, 0x10 + i * 16, at, address, len(data), memory - len(data) if i == 2 else 0)
    struct.pack_into("<I", head, 0x60 + i * 4, len(data))
    head[0xA0 + i * 32:0xC0 + i * 32] = hashlib.sha256(data).digest()
    at += len(data)
identity = bytes.fromhex(sys.argv[3].removeprefix("0x"))
head[0x40:0x40 + len(identity)] = identity
start = parts[1][0]
struct.pack_into("<4I", head, 0x90, strings[0] - start if strings[0] else 0, strings[1], symbols[0] - start, symbols[1])
with open(sys.argv[2], "wb") as f:
    f.write(bytes(head) + b"".join(p[1] for p in parts))
