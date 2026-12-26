"""elf -> nxh, the format that loader/runtime/hook.c of nx2-flow reads. the plugin fills in the title and version."""
import struct, sys
elf = open(sys.argv[1], "rb").read()
assert elf[:4] == b"\x7fELF" and elf[4] == 2
entry, = struct.unpack_from("<Q", elf, 24)
phoff, shoff = struct.unpack_from("<QQ", elf, 32)
phnum, shentsize, shnum, shstr = struct.unpack_from("<4H", elf, 56)
sections = [struct.unpack_from("<IIQQQQIIQQ", elf, shoff + i * shentsize) for i in range(shnum)]
symbols, relocs = {}, []
for s in sections:
    if s[1] == 2:  # symtab
        names = sections[s[6]]
        for at in range(s[4], s[4] + s[5], 24):
            name, info, other, index, value, size = struct.unpack_from("<IBBHQQ", elf, at)
            start = names[4] + name
            symbols[elf[start:elf.index(b"\0", start)].decode()] = value
    if s[1] == 4 and s[2] & 2:  # rela that is loaded
        for at in range(s[4], s[4] + s[5], 24):
            offset, info, addend = struct.unpack_from("<QQq", elf, at)
            assert info == 1027, "only R_AARCH64_RELATIVE works, not %d" % (info & 0xFFFFFFFF)
            relocs.append((offset, addend))
constants, data, bss, end = (symbols[n] for n in ("g_Constants", "g_Data", "g_Bss", "g_End"))
image = bytearray(bss - 0x1000)
for i in range(phnum):
    kind, flags, offset, address, _, size, memory, _ = struct.unpack_from("<IIQQQQQQ", elf, phoff + i * 56)
    if kind == 1:
        image[address - 0x1000:address - 0x1000 + size] = elf[offset:offset + size]
assert all(data <= o < bss and o % 8 == 0 and 0x1000 <= a < end for o, a in relocs)
size = 80 + len(image) + 8 * len(relocs)
out = struct.pack("<4sIQ32s8I", b"NXH1", 1, 0, b"", size, len(image), constants, data, end - bss, entry, len(relocs), 0) + image
out += b"".join(struct.pack("<II", *r) for r in relocs)
open(sys.argv[2], "wb").write(out)
print("nxh: %d bytes, code to %x, data at %x, bss %x, %d relocations" % (len(out), constants, data, end - bss, len(relocs)))
