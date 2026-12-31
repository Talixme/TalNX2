"""Moves cheats to another version of the same game.

A new version has the same code at other places, with other jumps, and sometimes with other registers or fields. So this compares the
code of both versions, and doesn't only look for the pattern of a cheat. For every place that a cheat uses it finds
    the same function, by rare groups of instructions around the place, or by what calls it
    the same instruction in it, by laying both functions side by side
It says how sure it is. What it isn't sure of has to be looked at and tried by a person.
"""
import copy
import re
import struct
from difflib import SequenceMatcher

import numpy as np

import tnx2_core as core

AROUND = 160   # instructions to each side that are compared
GROUP = 4      # instructions that are looked for together
SURE, CHECK, MISSING = "sure", "check", "missing"


def loose(words):
    """Without what changes when a game is built again: targets, distances and the numbers in adds and accesses. Registers stay."""
    w = words.astype(np.uint32)
    out = w.copy()

    def drop(is_form, mask):
        out[is_form] &= np.uint32(~mask & 0xFFFFFFFF)
    drop((w & 0x7C000000) == 0x14000000, 0x03FFFFFF)
    drop((w & 0x1F000000) == 0x10000000, 0x60FFFFE0)
    drop(((w & 0x7E000000) == 0x34000000) | ((w & 0xFF000000) == 0x54000000), 0x00FFFFE0)
    drop((w & 0x7E000000) == 0x36000000, 0x0007FFE0)
    drop((w & 0x1F800000) == 0x11000000, 0x003FFC00)    # add and sub
    drop((w & 0x3B000000) == 0x39000000, 0x003FFC00)    # ldr and str
    drop((w & 0x3B200000) == 0x38000000, 0x001FF000)    # ldur and the like
    drop((w & 0x3A000000) == 0x28000000, 0x003F8000)    # ldp and stp
    return out


def looser(words):
    """Without the registers too."""
    out = loose(words)
    is_literal = (out & 0x7F800000) == 0x52800000        # movz has no other registers
    is_literal |= ((out & 0x7F800000) == 0x72800000) | ((out & 0x7F800000) == 0x12800000)
    is_jump = ((out & 0x7C000000) == 0x14000000) | ((out & 0xFF000000) == 0x54000000)
    has_third = ((out & 0x1F000000) == 0x0A000000) | ((out & 0x1F000000) == 0x0B000000) | ((out & 0x1FE00000) == 0x1A800000)
    rest = ~(is_literal | is_jump)
    out[is_literal] &= np.uint32(0xFFFFFFE0)
    out[rest] &= np.uint32(0xFFFFFC00)
    out[has_third] &= np.uint32(0xFFE0FFFF)
    return out


class Side:
    """The code of one version."""

    def __init__(self, code):
        self.code, self.words = code, code.words
        self.loose, self.looser = loose(code.words), looser(code.words)
        self._index = {}

    def index(self, kind):
        """All groups of instructions, sorted by a number that is made of them."""
        if kind not in self._index:
            groups = self.groups(kind)
            order = np.argsort(groups, kind="stable").astype(np.uint32)
            self._index[kind] = groups[order], order
        return self._index[kind]

    def groups(self, kind, start=0, end=None):
        words = getattr(self, kind)[start:end].astype(np.uint64)
        count = max(0, len(words) - GROUP + 1)
        out = np.zeros(count, np.uint64)
        for i in range(GROUP):
            out = (out ^ words[i:i + count]) * np.uint64(0x9E3779B97F4A7C15)
            out ^= out >> np.uint64(29)
        return out


class Place:
    def __init__(self, offset, state, score=0.0, note="", others=()):
        self.offset, self.state, self.score, self.note, self.others = offset, state, score, note, list(others)
        self.fields, self.size = [], 0


class Porter:
    def __init__(self, old, new, progress=None):
        """old, new: tnx2_core.Code"""
        if old.is_32_bit or new.is_32_bit:
            raise ValueError("This only works with 64-bit games")
        self.report = progress or (lambda part: None)
        self.old, self.new = Side(old), Side(new)
        self.report(0.1)
        self.known = {}

    # ---- one place in the code

    def bounds(self, side, at):
        """The function around it, as far as it's worth comparing."""
        start = side.code.function_start(at * 4) // 4
        first = max(start, at - AROUND)
        last = min(at + AROUND, len(side.words))
        starts = side.code._starts
        i = np.searchsorted(starts, at * 4, "right")
        if i < len(starts):
            last = min(last, int(starts[i]) // 4)
        return first, max(last, min(at + 4, len(side.words)))

    def guess(self, at, first, last, kind):
        """[(where the place could be, votes)] by groups around it. Rare ones count more."""
        values, order = self.new.index(kind)
        groups = self.old.groups(kind, first, last)
        low, high = np.searchsorted(values, groups), np.searchsorted(values, groups, "right")
        votes = {}
        for i in np.nonzero((high > low) & (high - low <= 64))[0].tolist():
            weight = 1 / (high[i] - low[i])
            for place in order[low[i]:high[i]].tolist():
                guess = place + at - first - i
                votes[guess] = votes.get(guess, 0) + weight
        # instructions that were added or removed between a group and the place move its vote a bit
        found = []
        places = sorted(votes)
        array, weights = np.array(places, np.int64), np.array([votes[p] for p in places])
        if not places:
            return []
        total = np.concatenate([[0], np.cumsum(weights)])
        near = total[np.searchsorted(array, array + 24, "right")] - total[np.searchsorted(array, array - 24)]
        for i in np.argsort(-(near + weights * 0.01), kind="stable")[:400].tolist():
            if all(abs(places[i] - f[0]) > 6 for f in found):
                found.append((places[i], float(near[i])))
                if len(found) == 12:
                    break
        return found

    def align(self, at, guess, first, last):
        """Lays the code around both places side by side: (index in the new code, how much is the same, note)"""
        start, end = max(0, guess - (at - first) - 40), min(len(self.new.words), guess + (last - at) + 40)
        mine, theirs = self.old.looser[first:last].tolist(), self.new.looser[start:end].tolist()
        matcher = SequenceMatcher(None, mine, theirs, autojunk=False)
        blocks = matcher.get_matching_blocks()
        same = sum(b.size for b in blocks) / max(1, last - first)
        exact = found = 0
        pairs = {}
        for b in blocks:
            for n in range(b.size):
                pairs[first + b.a + n] = start + b.b + n
        for a, b in pairs.items():
            exact += self.old.loose[a] == self.new.loose[b]
        exact /= max(1, last - first)
        where = pairs.get(at)
        return where, (same + exact) / 2, pairs

    def place(self, offset, depth=0):
        """Where the instruction at this offset is in the new version."""
        if offset in self.known:
            return self.known[offset]
        at = offset // 4
        if not 0 <= at < len(self.old.words):
            return Place(None, MISSING, note="isn't in the code")
        self.known[offset] = Place(None, MISSING, note="goes in a circle")  # for functions that call each other
        first, last = self.bounds(self.old, at)
        # the code before a function isn't a part of it, but after a short one there's not enough to compare
        tried = {}
        for kind in ("loose", "looser"):
            for guess, votes in self.guess(at, first, last, kind):
                where, score, pairs = self.align(at, guess, first, last)
                key = where if where is not None else -guess
                if key not in tried or tried[key][0] < score:
                    tried[key] = score, pairs, where
            if tried and max(t[0] for t in tried.values()) > 0.9:
                break
        best = sorted(tried.values(), key=lambda t: -t[0])
        out = self.choose(offset, at, first, last, best, depth)
        self.known[offset] = out
        return out

    def choose(self, offset, at, first, last, best, depth):
        good = [b for b in best if b[0] >= 0.45]
        if good:
            # of places that look the same, the one with the same numbers too
            close = [b for b in good if b[0] > good[0][0] - 0.03 and b[2] is not None]
            if len(close) > 1:
                numbers = [self.same_numbers(at, b[1]) for b in close]
                top = max(numbers)
                if sorted(numbers)[-2] < top - 0.04:
                    good = [close[numbers.index(top)]]
        twins = [b for b in good if b[2] is not None and b[0] > good[0][0] - 0.03] if good else []
        is_short = last - first < 12
        if (len(twins) > 1 or is_short or not good) and depth < 2:
            named = self.by_callers(offset, first, last, depth)
            if named:
                chosen = [b for b in good if b[2] is not None and abs(b[2] * 4 - named) <= 0x100]
                if chosen:
                    good, twins = chosen[:1], chosen[:1]
                elif first * 4 == offset or not good:
                    where, score, pairs = self.align(at, named // 4, first, last)
                    if where is not None:
                        good, twins = [(score, pairs, where)], [(score, pairs, where)]
        if not good:
            return Place(None, MISSING, note="this code isn't in the new version, or changed a lot")
        score, pairs, where = good[0]
        if where is None:
            # or it's in one that only looks a bit less alike
            parts = [self.moved_part(at, b[1], b[0]) for b in good[:6] if b[1]]
            parts = sorted((p for p in parts if p.offset is not None), key=lambda p: -p.size)
            if not parts:
                return Place(None, MISSING, score, "the function is there, but this instruction isn't")
            if len({p.offset for p in parts}) > 1 and parts[1].size > parts[0].size * 0.6 and parts[1].offset != parts[0].offset:
                parts[0].state, parts[0].note = CHECK, "%d places look the same" % len(parts)
            return parts[0]
        out = Place(where * 4, SURE, score, others=[t[2] * 4 for t in twins[1:]])
        if len(twins) > 1:
            out.state, out.note = CHECK, "%d places look the same" % len(twins)
        # registers around it. code of a cheat uses them
        near = [a for a in range(max(first, at - 8), min(last, at + 9)) if a in pairs]
        same = sum(int(self.old.loose[a]) == int(self.new.loose[pairs[a]]) for a in near)
        if out.state == SURE and (score < 0.7 or len(near) < min(8, last - first) or same < len(near) * 0.8):
            out.state, out.note = CHECK, "the code around it changed"
        if out.state == SURE and is_short:
            out.state, out.note = CHECK, "it's in a very short function, and there can be others like it"
        if self.old.loose[at] != self.new.loose[where]:
            out.state, out.note = CHECK, "the instruction uses other registers"
        out.fields = self.moved_fields(pairs)
        return out

    def same_numbers(self, at, pairs):
        """How many instructions around the place are the same with all numbers, except for jumps."""
        near = [a for a in range(at - 30, at + 31) if a in pairs]
        same = 0
        for a in near:
            keep = ~core.variable_mask(int(self.old.words[a])) & 0xFFFFFFFF
            same += (int(self.old.words[a]) ^ int(self.new.words[pairs[a]])) & keep == 0
        return same / 61

    def moved_part(self, at, pairs, score):
        """The function is there, but its parts have another order now. Then the instructions right around the place have to be enough."""
        low, high = min(pairs.values()), max(pairs.values())
        middle = max(0, min(self.new.code.function_start((low + high) // 2 * 4) // 4, low - 128))
        starts = self.new.code._starts
        i = np.searchsorted(starts, high * 4, "right")
        end = min(max(int(starts[i]) // 4 if i < len(starts) else 0, high + 128), high + 0x2000, len(self.new.words))
        found = []
        for where in (np.nonzero(self.new.loose[middle:end] == self.old.loose[at])[0] + middle).tolist():
            size = 1
            for step in (-1, 1):
                for n in range(1, 24):
                    if not 0 <= min(at, where) + step * n or max(at, where) + step * n >= min(len(self.old.words), len(self.new.words)):
                        break
                    if self.old.loose[at + step * n] != self.new.loose[where + step * n]:
                        break
                    size += 1
            found.append((size, where))
        found.sort(reverse=True)
        if not found or found[0][0] < 5 or len(found) > 1 and found[1][0] > found[0][0] * 0.6:
            return Place(None, MISSING, score, "the function is there, but this instruction isn't")
        size, where = found[0]
        out = Place(where * 4, SURE if size >= 10 else CHECK, score, "" if size >= 10 else "only %d instructions around it are the same" % size)
        out.fields, out.size = self.moved_fields(pairs), size
        return out

    def by_callers(self, offset, first, last, depth):
        """The new place of the function's start or of a jump to the place, if the callers agree."""
        start = self.old.code.function_start(offset)
        votes = {}
        callers = [w for w, kind in self.old.code.xrefs(start) if kind != "data"][:12]
        for where in callers:
            new = self.place(where, depth + 1)
            if new.offset is None or new.state != SURE:
                continue
            word = self.new.code.word(new.offset)
            if word & 0x7C000000 != 0x14000000:
                continue
            target = new.offset + (core.signed(word & 0x3FFFFFF, 26) << 2)
            votes[target] = votes.get(target, 0) + 1
        if not votes:
            return None
        target, count = max(votes.items(), key=lambda v: v[1])
        return target + offset - start if count * 2 > sum(votes.values()) else None

    def moved_fields(self, pairs):
        """[(old offset, new offset)] of fields in objects that are at another place now. Not those on the stack, or after an adrp."""
        found, stays = {}, set()
        for a, b in pairs.items():
            one, two = int(self.old.words[a]), int(self.new.words[b])
            if one & 0x3B000000 != 0x39000000 or two & 0x3B000000 != 0x39000000 or one >> 5 & 31 == 31:
                continue
            if (one ^ two) & ~0x003FFC00:
                continue
            base = one >> 5 & 31
            if any(int(self.old.words[n]) & 0x9F00001F == 0x90000000 | base for n in range(max(0, a - 12), a)):
                continue
            size = one >> 30 if not (one >> 26 & 1 and one >> 23 & 1) else 4
            if one == two:
                stays.add((one >> 10 & 0xFFF) << size)
            else:
                found[(one >> 10 & 0xFFF) << size, (two >> 10 & 0xFFF) << size] = 1
        return sorted(f for f in found if f[0] not in stays)

    # ---- data, like the start of a pointer

    def data(self, offset):
        """Where a static address is now, by the code that uses it."""
        votes, places = {}, [w for w, kind in self.old.code.xrefs(offset) if kind == "data"]
        for where in places[:24]:
            new = self.place(where)
            if new.offset is None:
                continue
            all_where, targets = self.new.code.references()
            for target in targets[all_where == new.offset].tolist():
                votes[target] = votes.get(target, 0) + (2 if new.state == SURE else 1)
        if not votes:
            return Place(None, MISSING, note="no code uses this address directly")
        target, count = max(votes.items(), key=lambda v: v[1])
        share = count / sum(votes.values())
        return Place(target, SURE if share > 0.7 and count >= 2 else CHECK, share, "" if share > 0.7 and count >= 2 else "the code that uses it doesn't agree")

    # ---- cheats

    def pattern(self, action, place):
        """The pattern stays if it still finds the right place, then it's good for even more versions."""
        text, delta = action.get("pattern"), action.get("delta", 0)
        if text:
            if self.new.code.find(text, 2) == [place - delta]:
                return text, delta
        found = self.new.code.signature(place)
        return found or ("", 0)

    def action(self, action):
        """(the action for the new version or None, state, notes)"""
        new, notes, state = copy.deepcopy(action), [], SURE

        def use(place, name):
            nonlocal state
            if place.state != SURE:
                state = MISSING if place.state == MISSING or state == MISSING else CHECK
                notes.append("%s: %s" % (name, place.note))
            return place.offset
        if action["kind"] in ("freeze", "once"):
            place = self.data(action["base"])
            new["base"] = use(place, "main+%X" % action["base"])
            return (new if new["base"] is not None else None), state, notes
        place = self.place(action["offset"])
        offset = use(place, "main+%X" % action["offset"])
        if offset is None:
            return None, MISSING, notes
        new["offset"] = offset
        if action.get("pattern"):
            found = self.new.code.find(action["pattern"], 2)
            if len(found) == 1 and found[0] + action.get("delta", 0) != offset:
                state = CHECK
                notes.append("main+%X: its pattern is at main+%X instead of main+%X" % (action["offset"], found[0] + action.get("delta", 0), offset))
        new["pattern"], new["delta"] = self.pattern(action, offset)
        if action["kind"] == "patch":
            count = len(action["off"]) // 8
            new["off"] = self.new.code.data[offset:offset + count * 4].hex().upper()
            one, two = (np.frombuffer(bytes.fromhex(t), "<u4") for t in (action["off"], new["off"]))
            if state == SURE and (loose(one) != loose(two)).any():
                state = CHECK
                notes.append("main+%X: other instructions are there now" % action["offset"])
        else:
            new["original"] = self.new.code.word(offset)
        asm = action.get("asm") or ""

        def change(match):
            target = int(match[2], 16)
            moved = use(self.place(target), "main+%X, that it jumps to" % target)
            return match[1] + "0x%X" % (moved if moved is not None else target)
        new["asm"] = re.sub(r"(main\s*\+\s*)(0x[0-9a-fA-F]+)", change, asm)
        if state == MISSING:
            return None, state, notes
        used = {int(n, 16 if n.lower().startswith("0x") else 10) for n in re.findall(r"\[\s*[xw]\d+\s*,\s*#?(0x[0-9a-fA-F]+|\d+)\s*\]", asm)}
        for before, now in place.fields:
            if before in used:
                state = CHECK
                notes.append("+%X is +%X in this function now, and the cheat uses +%X" % (before, now, before))
        for target in {int(t, 16) for t in re.findall(r"bl\s+main\s*\+\s*(0x[0-9a-fA-F]+)", asm)}:
            if self.is_address(target):
                state = CHECK
                notes.append("main+%X only returns an address, and the distance from there can be another one now" % target)
        return new, state, notes

    def is_address(self, target):
        words = [self.old.code.word(target + i * 4) for i in range(4)]
        return any(w & 0x9F000000 == 0x90000000 for w in words[:2]) and 0xD65F03C0 in words


def port(trainer, old, new, version="", progress=None):
    """(the trainer for the new version, [(name, state, notes)] of all its cheats). Cheats that aren't there anymore are left out."""
    report = progress or (lambda part: None)
    old = without_cheats(old, trainer)
    porter = Porter(old, new, report)
    out = copy.deepcopy(trainer)
    out.build, out.version, out.cheats = new.build, version, []
    results, places = [], {}
    for i, cheat in enumerate(trainer.cheats):
        report(0.2 + 0.8 * i / len(trainer.cheats))
        moved, state, notes = copy.deepcopy(cheat), SURE, []
        moved.actions = []
        for action in cheat.actions:
            changed, one, more = porter.action(action)
            notes += [n for n in more if n not in notes]
            state = one if [SURE, CHECK, MISSING].index(one) > [SURE, CHECK, MISSING].index(state) else state
            moved.actions.append(changed)
        if cheat.parent >= 0 and cheat.parent not in places:
            state, notes = MISSING, notes + ["the cheat above it is missing"]
        if state != MISSING:
            if cheat.parent >= 0:
                moved.parent = places[cheat.parent]
            places[i] = len(out.cheats)
            out.cheats.append(moved)
        results.append((cheat.name, state, notes))
    report(1)
    return out, results


def originals(trainer):
    """{offset: bytes} that the game has where the cheats change it"""
    out = {}
    for cheat in trainer.cheats:
        for action in cheat.actions:
            if action["kind"] == "patch":
                out[action["offset"]] = bytes.fromhex(action["off"])
            elif action["kind"] == "cave":
                out[action["offset"]] = struct.pack("<I", action["original"])
    return out


def without_cheats(code, trainer):
    """The code could have been copied while cheats were on."""
    data = bytearray(code.data)
    for offset, original in originals(trainer).items():
        if 0 <= offset <= len(data) - len(original):
            data[offset:offset + len(original)] = original
    return code if data == code.data else core.Code(bytes(data), code.code_size, code.build, code.base)


def load_code(path, build):
    """The code of a version that the program kept."""
    with open(path, "rb") as f:
        data = f.read()
    return core.Code(data, len(data) & ~3, build)
