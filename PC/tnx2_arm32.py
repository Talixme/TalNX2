"""The 32-bit instructions (A32) of games such as Mario Kart 8 Deluxe without its updates. tnx2_core uses this instead of its own functions when such a game runs."""
import re
import struct

import numpy as np

try:
    import capstone
except ImportError:
    capstone = None
try:
    import keystone
except ImportError:
    keystone = None

NOP = 0xE1A00000  # mov r0, r0
RETURN = 0xE12FFF1E  # bx lr
CONDITIONS = "eq ne cs cc mi pl vs vc hi ls ge lt gt le".split()
NAMES = ["r%d" % i for i in range(13)] + ["sp", "lr", "pc"]
BRANCH = re.compile(r"(b|bl)(%s|hs|lo|al)?" % "|".join(CONDITIONS), re.I)


def signed(value, bits):
    return value - (1 << bits) if value >> bits - 1 & 1 else value


def make_disassembler():
    return capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_ARM | capstone.CS_MODE_V8)


def split(text):
    """Lines, or instructions with ; between them."""
    for line in re.split("[\n;]", text):
        line = re.sub("//.*", "", line).strip()
        if line:
            yield line


def number_of(text):
    text = text.strip().lstrip("#")
    return int(text, 0) if re.fullmatch(r"-?(0[xX][0-9A-Fa-f]+|\d+)", text) else None


def assemble(text, address=0):
    if keystone is None:
        raise RuntimeError("keystone-engine isn't installed. Run: pip install keystone-engine")
    ks = keystone.Ks(keystone.KS_ARCH_ARM, keystone.KS_MODE_ARM | keystone.KS_MODE_V8)
    words = []
    for line in split(text):
        at = address + len(words) * 4
        parts = line.split(None, 1)
        name = parts[0].lower()
        branch = BRANCH.fullmatch(name)
        if len(parts) == 2 and name in (".word", ".float"):
            words.append(struct.unpack("<I", struct.pack("<f", float(parts[1])))[0] if name == ".float" else number_of(parts[1]) & 0xFFFFFFFF)
            continue
        if branch and len(parts) == 2 and number_of(parts[1]) is not None:
            distance = number_of(parts[1]) - at - 8
            if distance & 3 or not -0x2000000 <= distance < 0x2000000:
                raise ValueError("%s: too far away" % line)
            condition = (branch.group(2) or "al").lower()
            condition = {"hs": "cs", "lo": "cc"}.get(condition, condition)
            words.append((14 if condition == "al" else CONDITIONS.index(condition)) << 28 | (0x0B000000 if branch.group(1).lower() == "bl" else 0x0A000000) | distance >> 2 & 0xFFFFFF)
            continue
        if re.search(r",\s*=", line):
            raise ValueError("%s: use movw and movt, or a value" % line)
        try:
            data, _ = ks.asm(line, at)
        except keystone.KsError as error:
            raise ValueError("%s: %s" % (line, str(error).split(" (")[0])) from None
        if not data or len(data) % 4:
            raise ValueError("%s: not an instruction" % line)
        words += struct.unpack("<%dI" % (len(data) // 4), bytes(data))
    return words


def decode_access(word):
    """Like in tnx2_core. The registers are 0 to 15, and 31 is none."""
    if word >> 28 == 15:
        if word & 0xFF100000 != 0xF4000000 and word & 0xFF100000 != 0xF4100000:
            return None
        rn, load, kind = word >> 16 & 15, word >> 20 & 1, word >> 8 & 15  # vld1, vst1 and so on
        if not word >> 23 & 1:
            size = {7: 8, 10: 16, 6: 24, 2: 32, 8: 16, 9: 16, 3: 32, 4: 24, 5: 24, 0: 32, 1: 32}.get(kind)
            if not size:
                return None
        else:
            size = (1 << (word >> 6 & 3 if kind >> 2 == 3 else kind >> 2)) * ((kind & 3) + 1)
        return (rn, 0, 31, 0, 0, size), not load, True
    rn, load, up = word >> 16 & 15, word >> 20 & 1, word >> 23 & 1
    before = word >> 24 & 1
    sign = 1 if up else -1
    group = word >> 25 & 7
    out = None
    if group == 2 or group == 3 and not word >> 4 & 1:  # ldr, str, ldrb, strb
        size = 1 if word >> 22 & 1 else 4
        if group == 2:
            out = (rn, sign * (word & 0xFFF) if before else 0, 31, 0, 0, size), not load, False
        elif not before:
            out = (rn, 0, 31, 0, 0, size), not load, False
        elif up and not word >> 5 & 3:
            out = (rn, 0, word & 15, word >> 7 & 31, 0, size), not load, False
    elif group == 0 and word & 0x90 == 0x90 and word >> 5 & 3:  # ldrh, ldrsb, ldrsh, ldrd, strd, strh
        op = word >> 5 & 3
        size, store = ({1: 2, 2: 1, 3: 2}[op], False) if load else {1: (2, True), 2: (8, False), 3: (8, True)}[op]
        if not before:
            out = (rn, 0, 31, 0, 0, size), store, False
        elif word >> 22 & 1:
            out = (rn, sign * (word >> 4 & 0xF0 | word & 15), 31, 0, 0, size), store, False
        elif up:
            out = (rn, 0, word & 15, 0, 0, size), store, False
    elif group == 0 and word & 0x0F800FF0 in (0x01800F90, 0x01800E90, 0x01800C90):  # ldrex, ldaex, lda and so on
        out = (rn, 0, 31, 0, 0, {0: 4, 1: 8, 2: 1, 3: 2}[word >> 21 & 3]), not load, False
    elif group == 4:  # ldm, stm
        size = bin(word & 0xFFFF).count("1") * 4
        out = (rn, (4 if before else 0) if up else (-size if before else 4 - size), 31, 0, 0, size), not load, False
    elif group == 6 and word >> 9 & 7 == 5:  # vldr, vstr, vldm, vstm
        words = word & 0xFF
        if before and not word >> 21 & 1:
            out = (rn, sign * words * 4, 31, 0, 0, 8 if word >> 8 & 1 else 4), not load, True
        elif words and (before or up):
            words &= ~1 if word >> 8 & 1 else ~0
            out = (rn, 0 if up else -words * 4, 31, 0, 0, words * 4), not load, True
    # constants between the functions
    return out if out and out[0][0] != 15 and out[0][5] else None


def variable_mask(word):
    if word & 0x0E000000 == 0x0A000000 and word >> 28 != 15:  # b, bl
        return 0x00FFFFFF
    if word & 0x0F3F0000 == 0x051F0000 and word >> 28 != 15:  # ldr r0, [pc, #...]
        return 0x00000FFF
    if word & 0x0F3F0E00 == 0x0D1F0A00 and word >> 28 != 15:  # vldr s0, [pc, #...]
        return 0x000000FF
    return 0


def get_register(word):
    """What a simple load or store moves: (name, number, is_float, size), or None."""
    if word >> 28 == 15:
        return None
    if word >> 26 & 3 == 1 and not (word >> 25 & 1 and word >> 4 & 1):
        return NAMES[word >> 12 & 15], word >> 12 & 15, False, 1 if word >> 22 & 1 else 4
    if word & 0x0F200E00 == 0x0D000A00:
        d, vd = word >> 22 & 1, word >> 12 & 15
        return ("d%d" % (d << 4 | vd), d << 4 | vd, True, 8) if word >> 8 & 1 else ("s%d" % (vd << 1 | d), vd << 1 | d, True, 4)
    if word & 0x0E000090 == 0x90 and word >> 5 & 3 and (word >> 20 & 1 or word >> 5 & 3 == 1):
        return NAMES[word >> 12 & 15], word >> 12 & 15, False, 1 if word >> 5 & 3 == 2 else 2
    return None


# ---------------------------------------------------------------- searches, on all instructions at once

def find_calls(w):
    """(where, target, is_call) of b and bl"""
    where = np.nonzero(((w & 0x0E000000) == 0x0A000000) & (w >> 28 != 15))[0].astype(np.int64)
    distance = (w[where] & 0xFFFFFF).astype(np.int64)
    return where * 4, where * 4 + 8 + np.where(distance & 0x800000, distance - 0x1000000, distance) * 4


def find_references(w, limit):
    """Distances that code loads and adds to pc: (where, target). limit: the end of the module."""
    n = len(w)
    wide = w.astype(np.int64)
    where, target = [], []
    # ldr rX, [pc, #...]
    at = np.nonzero(((w & 0x0F7F0000) == 0x051F0000) & (w >> 28 != 15))[0].astype(np.int64)
    distance = wide[at] & 0xFFF
    place = (at * 4 + 8 + np.where(wide[at] >> 23 & 1, distance, -distance)) >> 2
    ok = (place >= 0) & (place < n)
    at, place = at[ok], place[ok]
    sources = [(at, wide[at] >> 12 & 15, wide[place])]
    # movw rX, #low and movt rX, #high
    low = np.nonzero(((w & 0x0FF00000) == 0x03000000) & (w >> 28 != 15))[0].astype(np.int64)
    for step in range(1, 7):
        second = low + step
        ok = second < n
        first, second = low[ok], second[ok]
        same = ((wide[second] & 0x0FF00000) == 0x03400000) & ((wide[second] >> 12 & 15) == (wide[first] >> 12 & 15))
        a, b = wide[first[same]], wide[second[same]]
        value = (a >> 4 & 0xF000 | a & 0xFFF) | (b >> 4 & 0xF000 | b & 0xFFF) << 16
        sources.append((second[same], a >> 12 & 15, value))
    for at, register, value in sources:
        open_ = np.ones(len(at), bool)
        for step in range(1, 24):
            index = at + step
            ok = open_ & (index < n)
            following = np.zeros(len(at), np.int64)
            following[ok] = wide[index[ok]]
            rn, rd, rm = following >> 16 & 15, following >> 12 & 15, following & 15
            is_add = ((following & 0x0FE00FF0) == 0x00800000) & (((rn == 15) & (rm == register)) | ((rn == register) & (rm == 15)))
            is_load = ((following & 0x0F600FF0) == 0x07000000) | ((following & 0x0F600FF0) == 0x07800000)
            is_load &= (rn == 15) & (rm == register)
            hit = ok & (is_add | is_load)
            place = (value + index * 4 + 8) & 0xFFFFFFFF
            inside = hit & (place < limit)
            where.append(index[inside] * 4)
            target.append(place[inside])
            # the register has something else after this
            changes = ((following >> 26 & 3) == 0) & (rd == register) & ((following >> 23 & 3) != 2) | ((following >> 26 & 3) == 1) & ((following >> 20 & 1) == 1) & (rd == register)
            is_call = (following & 0x0F000000) == 0x0B000000
            open_ &= ~(ok & (hit | changes | is_call & (register < 4)))
    where, target = np.concatenate(where), np.concatenate(target)
    both = np.unique(np.stack((target, where), 1), axis=0)
    return both[:, 1], both[:, 0]


def find_constant(w, value):
    value &= 0xFFFFFFFF
    n, out, usable = len(w), set(), w >> 28 != 15
    for kind, wanted in ((0x03A00000, value), (0x03E00000, ~value & 0xFFFFFFFF)):  # mov, mvn
        codes = [turn << 8 | rotated for turn in range(16) for rotated in [(wanted << turn * 2 | wanted >> 32 - turn * 2) & 0xFFFFFFFF if turn else wanted] if rotated < 256]
        for code in codes:
            out |= set((np.nonzero(((w & 0x0FEF0FFF) == kind | code) & usable)[0] * 4).tolist())
    low, high = value & 0xFFFF, value >> 16

    def find(base, part):
        at = np.nonzero(((w & 0x0FFF0FFF) == base | (part & 0xF000) << 4 | part & 0xFFF) & usable)[0]
        return at.tolist(), (w[at] >> 12 & 15).tolist()
    firsts = {}
    for a, r in zip(*find(0x03000000, low)):
        firsts.setdefault(r, []).append(a)
    if high == 0:
        out |= {a * 4 for list_ in firsts.values() for a in list_}
    else:
        for b, r in zip(*find(0x03400000, high)):
            out |= {b * 4 for a in firsts.get(r, ()) if 0 < b - a <= 16}
    # from between the functions
    for at in np.nonzero(w == value)[0].tolist():
        start = max(0, at - 1026)
        part = w[start:at].astype(np.int64)
        distance = (at - np.arange(start, at) - 2) * 4
        hits = ((part & 0x0FFF0000) == 0x059F0000) & ((part & 0xFFF) == distance) | ((part & 0x0FBF0F00) == 0x0D9F0A00) & ((part & 0xFF) * 4 == distance)
        out |= set(((np.nonzero(hits)[0] + start) * 4).tolist())
    # vmov.f32 s0, #...
    exponent = value >> 25 & 0x3F
    if value & 0x7FFFF == 0 and exponent in (0x20, 0x1F):
        small = value >> 24 & 0x80 | (0x40 if exponent == 0x1F else 0) | value >> 19 & 0x3F
        out |= set((np.nonzero(((w & 0x0FBF0FFF) == 0x0EB00A00 | (small & 0xF0) << 12 | small & 15) & usable)[0] * 4).tolist())
    return sorted(out)


def is_start(word):
    """push {..., lr}"""
    return word & 0xFFFF4000 == 0xE92D4000 or word == 0xE52DE004


def find_accesses(w, field_offset, size, stores, loads, kind):
    found = []
    rn, up, is_load = w >> 16 & 15, w >> 23 & 1, (w >> 20 & 1) == 1
    usable = (w >> 28 != 15) & (rn != 15) & (rn != 13)

    def add(is_form, distance, access_size, is_store, is_float):
        if kind and is_float != (kind == "f"):
            return
        offset = np.where(up, distance, -distance)
        found.append(np.nonzero(usable & is_form & (offset < field_offset + size) & (offset + access_size > field_offset) & ((is_store & stores) | (~is_store & loads)))[0])
    add((w & 0x0F000000) == 0x05000000, w & 0xFFF, np.where(w >> 22 & 1, 1, 4), ~is_load, False)
    op = w >> 5 & 3
    add(((w & 0x0F400090) == 0x01400090) & (op != 0), (w >> 4 & 0xF0) | (w & 15), np.where(is_load, np.where(op == 2, 1, 2), np.where(op == 1, 2, 8)), ~is_load & (op != 2), False)
    add((w & 0x0F200E00) == 0x0D000A00, (w & 0xFF) * 4, np.where(w >> 8 & 1, 8, 4), ~is_load, True)
    return sorted(set((np.concatenate(found) * 4).tolist())) if found else []


# ---------------------------------------------------------------- hooks

def build_cave(text, value_types, sizes):
    """Like in tnx2_core: (words, relocs, values).
        original                 the instruction that the hook replaced
        return                   goes back to behind the hook. it's also added at the end
        ldr r0, {Name}           loads a value that can be changed. vldr s0, {Name} for floats, ldrd r0, r1, {Name} or vldr d0, {Name} for 8 bytes
        b main+0x1234            and bl or bne, to a place in the game. bl changes lr, so a hook has to save it if the game still needs it
        ldr r0, label            and .word 0x1234 or .float 1.5 behind the label
    """
    lines, labels, index = [], {}, 0
    for number, line in enumerate(text.splitlines(), 1):
        line = re.sub("(//|;).*", "", line).strip()
        while m := re.match(r"([A-Za-z_.][\w.]*):\s*", line):
            if m.group(1) in labels:
                raise ValueError("Line %d: the label %s is there twice" % (number, m.group(1)))
            labels[m.group(1)] = index
            line = line[m.end():]
        if not line:
            continue
        far = re.fullmatch(r"(b|bl)(%s|hs|lo)?\s+main\s*\+\s*(0x[0-9a-f]+)" % "|".join(CONDITIONS), line, re.I)
        size = 3 if line.lower() == "original" else 2 if line.lower() == "return" else 1
        if far:
            size = (3 if far.group(1).lower() == "bl" else 2) + bool(far.group(2))
        lines.append((number, index, line, far))
        index += size
    last = lines[-1] if lines else None
    if not last or last[2].lower() != "return" and not last[2].startswith(".") and not (last[3] and last[3].group(1).lower() == "b" and not last[3].group(2)):
        lines.append((0, index, "return", None))
        index += 2
    loads = {}
    for number, at, line, _ in lines:
        if m := re.fullmatch(r"(ldr|ldrd|vldr)\s+((?:r\d+|lr|ip|fp|sl|sb|sp)|[sd]\d+)\s*(?:,\s*(r\d+)\s*)?,\s*(?:\{([^}]+)\}|([A-Za-z_.][\w.]*))", line, re.I):
            if m.group(4) is None and m.group(5) not in labels:
                continue
            if m.group(4) is not None and m.group(4) not in value_types:
                raise ValueError("Line %d: there is no value called %s" % (number, m.group(4)))
            loads[at] = m
        elif re.search(r"\{[^}]*\}", line) and not re.match(r"(push|pop|ldm|stm|vld|vst|vpush|vpop)", line, re.I):
            raise ValueError("Line %d: only ldr, ldrd and vldr can load a value" % number)
    used = list(dict.fromkeys(m.group(4) for m in loads.values() if m.group(4)))
    places = {}
    for name in sorted(used, key=lambda n: -sizes[value_types[n]]):
        wide = sizes[value_types[name]] == 8
        index += index & 1 if wide else 0
        places[name] = index
        index += 2 if wide else 1
    words, relocs, base = [NOP] * index, [], 0x100000

    def jump(at, kind, target):
        words[at], words[at + 1] = 0xE51FF004, 0  # ldr pc, [pc, #-4]
        relocs.append((at + 1, kind, target))
    for number, at, line, far in lines:
        lower = line.lower()
        try:
            if lower == "original":
                relocs.append((at, 1, 0))
            elif lower == "return":
                jump(at, 2, 0)
            elif far:
                is_call = far.group(1).lower() == "bl"
                if far.group(2):
                    condition = {"hs": "cs", "lo": "cc"}.get(far.group(2).lower(), far.group(2).lower())
                    # over it with the opposite condition
                    words[at] = (CONDITIONS.index(condition) ^ 1) << 28 | 0x0A000000 | (3 if is_call else 2) - 1
                    at += 1
                if is_call:
                    words[at] = 0xE28FE004  # add lr, pc, #4
                    at += 1
                jump(at, 0, int(far.group(3), 16))
            elif at in loads:
                m = loads[at]
                kind, first, second = m.group(1).lower(), m.group(2).lower(), m.group(3)
                name = m.group(4)
                is_wide = kind == "ldrd" or first[0] == "d"
                if (kind == "vldr") != (first[0] in "d" or first[0] == "s" and first[1:].isdigit()) or (kind == "ldrd") != bool(second):
                    raise ValueError("Use ldr r0, vldr s0, vldr d0 or ldrd r0, r1")
                if name is not None and is_wide != (sizes[value_types[name]] == 8):
                    raise ValueError("%s has %d bytes, so it needs %s" % (name, sizes[value_types[name]], "vldr d0 or ldrd r0, r1" if not is_wide else "ldr r0 or vldr s0"))
                distance = ((places[name] if name is not None else labels[m.group(5)]) - at) * 4 - 8
                text_ = "%s %s, [pc, #%d]" % (kind, first + (", " + second if second else ""), distance)
                words[at], = assemble(text_, base)
            else:
                parts = line.split(None, 1)
                if BRANCH.fullmatch(parts[0]) and len(parts) == 2:
                    label = parts[1].strip()
                    if label == "return":
                        raise ValueError("Put 'return' in a line of its own, and jump to a label before it")
                    if label not in labels:
                        raise ValueError("There is no label %s" % label)
                    line = "%s #0x%x" % (parts[0], labels[label] * 4 + base)
                encoded = assemble(line, at * 4 + base)
                if len(encoded) != 1:
                    raise ValueError("needs more than one instruction")
                words[at] = encoded[0]
        except ValueError as error:
            raise ValueError("Line %d: %s" % (number, error)) from None
    return words, relocs, [(places[name], name) for name in used]


def make_templates(word):
    """Code that fits the instruction, for the window of a hook."""
    out = {"Only Original": "original\nreturn\n"}
    access, moved = decode_access(word), get_register(word)
    if not access or not moved or moved[1] == 15 and not moved[2]:
        return out
    name, number, is_float, size = moved
    load = "vldr" if is_float else "ldr"
    if not access[1]:
        if name != NAMES[access[0][0]] or not word >> 21 & 1:
            out["Load Value"] = "// the game always reads this value\noriginal\n%s %s, {Value}\nreturn\n" % (load, name)
        return out
    out["Set Value"] = "// the game always stores this value\n%s %s, {Value}\noriginal\nreturn\n" % (load, name)
    if is_float:
        kind = "f64" if size == 8 else "f32"
        spare = name[0] + ("15" if number != 15 else "14")
        out["Not Below"] = "// never lower than the value\nvpush {%s}\nvldr %s, {Minimum}\nvmaxnm.%s %s, %s, %s\nvpop {%s}\noriginal\nreturn\n" % (spare, spare, kind, name, name, spare, spare)
        out["Multiply"] = "vpush {%s}\nvldr %s, {Multiplier}\nvmul.%s %s, %s, %s\nvpop {%s}\noriginal\nreturn\n" % (spare, spare, kind, name, name, spare, spare)
    elif access[0][0] != 13:
        spare, flags = [r for r in (1, 2, 3, 4, 5, 12) if r not in (number, access[0][0], access[0][2])][:2]
        out["Not Below"] = "// never lower than the value\npush {r%d, r%d}\nmrs r%d, apsr\nldr r%d, {Minimum}\ncmp %s, r%d\nmovlt %s, r%d\nmsr apsr_nzcvq, r%d\npop {r%d, r%d}\noriginal\nreturn\n" % (spare, flags, flags, spare, name, spare, name, spare, flags, spare, flags)
    return out
