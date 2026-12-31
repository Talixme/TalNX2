"""TalNX2 core: talks to the Switch 2 plugin, searches memory, analyses code and builds trainers.
No GUI in here, so it can also be used from scripts:

    from tnx2_core import Client
    c = Client("192.168.1.50"); print(c.hello()["build"])
"""
import bisect
import json
import os
import re
import socket
import struct
import threading
import time
from dataclasses import dataclass, field

import numpy as np

import tnx2_arm32 as arm32

try:
    import capstone
    from capstone import arm64_const as A64
except ImportError:
    capstone = None
try:
    import keystone
except ImportError:
    keystone = None

PORT = 7332
MAGIC = 0x32584E54
REQUEST = struct.Struct("<4I8Q")
OUTPUT_SIZE, INPUT_SIZE, DIRECT_SIZE = 0x40000, 0x10000, 0x100000

OP_INFO, OP_QUERY, OP_READ, OP_WRITE, OP_SCAN, OP_GATHER, OP_PATTERN, OP_POINTERS, OP_FREEZE, OP_RESOLVE, OP_CAVE_ON, \
    OP_CAVE_OFF, OP_CAVE_SET, OP_TRACE_ON, OP_TRACE_OFF, OP_TRACE_READ, OP_CLEAR, OP_WATCH_ON, OP_WATCH_OFF, OP_WATCH_READ, OP_STOP_READ, OP_RESUME = range(1, 23)
OP_HELLO, OP_INSTALL, OP_REMOVE, OP_DIRECT = 100, 101, 102, 103
OP_LOAD, OP_TRAINER, OP_SET_ON, OP_SET_VALUE, OP_CLOSE = 110, 111, 112, 113, 114
OP_LIST_FILES, OP_READ_FILE, OP_WRITE_FILE, OP_DELETE_FILE, OP_SCREENSHOT, OP_PRESS, OP_REMOVE_PAD = 120, 121, 122, 123, 130, 131, 132
OP_SCAN_START, OP_SCAN_NEXT, OP_SCAN_WORK, OP_SCAN_GO, OP_SCAN_CANCEL, OP_SCAN_END, OP_SCAN_READ = range(140, 147)
OP_GET_NAME, OP_CLOSE_GAME, OP_PROCESSES, OP_LIST_PADS = 133, 134, 135, 136
VERSION = "1.13.0"  # of the program, and of the plugin that comes with it
OP_WRITE_DIRECT, OP_WALK_DIRECT, OP_RESTART = 104, 105, 107
PLUGIN_PATH = "/kaihen/plugins/talnx2/talnx2.nso"
OVERLAY_PATH = "/switch/.overlays/talnx2.ovl"  # shows the menu in Ultrahand
CHEAT_FOLDER, OLD_CHEAT_FOLDER = "/talnx2/cheats", "/talnx2/trainers"  # the second one before 1.8
BUTTONS = {n: 1 << i for i, n in enumerate(["A", "B", "X", "Y", "LSTICK", "RSTICK", "L", "R", "ZL", "ZR", "PLUS", "MINUS", "LEFT", "UP", "RIGHT", "DOWN"])}
BUTTONS.update(HOME=1 << 18, CAPTURE=1 << 19)

HEAP, DATA, CODE, CONSTANTS = 1, 2, 4, 8
TYPES = ["u8", "u16", "u32", "u64", "s8", "s16", "s32", "s64", "f32", "f64"]
FORMATS = dict(zip(TYPES, "BHIQbhiqfd"))
SIZES = {t: struct.calcsize("<" + f) for t, f in FORMATS.items()}
DTYPES = {t: np.dtype("<" + {"u": "u", "s": "i", "f": "f"}[t[0]] + str(SIZES[t])) for t in TYPES}
ERRORS = {
    1: "Wrong argument", 2: "This memory can't be read", 3: "kaiHEN refused to change the code", 4: "The game has other code there",
    5: "No space left for hooks near the game's code. Restart the game to free it", 6: "Can't hook between LDXR and STXR, the game would hang",
    7: "This instruction can't be moved (ADR or LDR literal). Hook the one before or after it", 8: "There is already a hook at this address",
    9: "That isn't on", 10: "The console doesn't let this memory be watched, because the graphics chip or a service shares it. Use Find Writers By Offset",
    11: "Can't catch memory faults in this game. Use Find Writers By Offset", 100: "No game is running", 101: "Can't reach this game without the helper. Press Install Helper, close the game and start it again",
    102: "The helper isn't in this game. Press Install Helper, close the game and start it again the same way",
    103: "The game has another version of the helper. Press Install Helper",
    104: "The game doesn't answer. Is it paused in the HOME menu?", 105: "Lost the connection to the game",
}
FREEZE = struct.Struct("<Q8i2IQ2I")
TRACE = struct.Struct("<3Qq4BIQ2I")
RECORD = struct.Struct("<3Qq4BIQ2I4I12Q12I31QQQ32Q")
HIT = struct.Struct("<2Q2I31QQ")
STOP = struct.Struct("<4I3Q31QQQ64Q24Q")
WATCHES = 4
PC_FREEZES = 128


class TalError(Exception):
    def __init__(self, code, text=None, detail=0):
        self.code, self.detail = code, detail
        text = text or ERRORS.get(code, "Error %d" % code)
        if code in (3, 4, 10, 11):
            text += " (0x%X)" % detail
        super().__init__(text)


class Cancelled(Exception):
    pass


def pack_value(type_, value):
    """The value as 64 bits."""
    value = float(value) if type_[0] == "f" else int(value)
    if type_[0] != "f":
        value &= (1 << SIZES[type_] * 8) - 1
        return value
    return int.from_bytes(struct.pack("<" + FORMATS[type_], value), "little")


def unpack_value(type_, bits):
    return struct.unpack("<" + FORMATS[type_], (bits & (1 << SIZES[type_] * 8) - 1).to_bytes(SIZES[type_], "little"))[0]


def parse_value(type_, text):
    text = text.strip()
    if type_[0] == "f":
        return float(text.replace(",", "."))
    value = int(text, 0) if text.lower().lstrip("-").startswith("0x") else int(text)
    bits = SIZES[type_] * 8
    low, high = (0, 2 ** bits - 1) if type_[0] == "u" else (-2 ** (bits - 1), 2 ** (bits - 1) - 1)
    if not low <= value <= high:
        raise ValueError("%s goes from %d to %d" % (type_, low, high))
    return value


def format_value(type_, value):
    return "%.6g" % value if type_[0] == "f" else str(int(value))


def parse_version(text):
    return tuple(int(n) for n in re.findall(r"\d+", text)[:3])


class Client:
    """One connection to the plugin. Any thread can use it."""

    def __init__(self, host, port=PORT, timeout=12):
        self.lock = threading.RLock()
        self.id = 0
        self.info = {}
        self.sock = socket.create_connection((host, port), 5)
        self.sock.settimeout(timeout)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass

    def _receive(self, size):
        data = bytearray(size)
        view, done = memoryview(data), 0
        while done < size:
            part = self.sock.recv_into(view[done:])
            if part == 0:
                raise ConnectionError("The console closed the connection")
            done += part
        return data

    def call(self, op, *args, payload=b""):
        args = [a & 0xFFFFFFFFFFFFFFFF for a in args] + [0] * (8 - len(args))
        with self.lock:
            self.id = (self.id + 1) & 0xFFFFFFFF
            try:
                self.sock.sendall(REQUEST.pack(MAGIC, op, len(payload), self.id, *args) + payload)
                magic, error, size, id_, *rets = REQUEST.unpack(self._receive(REQUEST.size))
                if magic != MAGIC or id_ != self.id:
                    raise ConnectionError("Wrong answer from the console")
                data = self._receive(size)
            except OSError:
                # half of an answer may still be on its way, so this connection can't be used anymore
                self.close()
                raise
        if error:
            raise TalError(error, bytes(data).decode("utf-8", "replace") if error == 106 else None, rets[0])
        return rets, data

    # ---- the game

    def hello(self):
        self.info = json.loads(self.call(OP_HELLO)[1].decode("utf-8", "replace"))
        if self.info.get("error") == 0:
            set_bits(self.info.get("bits", 64))
        return self.info

    @property
    def main(self):
        modules = self.info.get("modules", [])
        return modules[1]["start"] if len(modules) > 1 else 0

    def regions(self):
        """[(address, size, type, attributes, permission, kind)]"""
        out, address = [], 0
        while True:
            rets, data = self.call(OP_QUERY, address)
            out += [r for r in struct.iter_unpack("<QQIIII", data)]
            address = rets[0]
            if address == 0:
                return out

    def read(self, address, size, strict=False):
        """Pages that can't be read are zeros, or an error if it's strict."""
        out = bytearray()
        while len(out) < size:
            part = min(size - len(out), OUTPUT_SIZE)
            rets, data = self.call(OP_READ, address + len(out), part)
            if strict and rets[1]:
                raise TalError(2)
            out += data
        return bytes(out)

    def write(self, address, data):
        for i in range(0, len(data), INPUT_SIZE):
            part = data[i:i + INPUT_SIZE]
            self.call(OP_WRITE, address + i, len(part), payload=bytes(part))

    def read_value(self, address, type_):
        return struct.unpack("<" + FORMATS[type_], self.read(address, SIZES[type_], True))[0]

    def write_value(self, address, type_, value):
        self.write(address, pack_value(type_, value).to_bytes(8, "little")[:SIZES[type_]])

    def read_direct(self, address, size, progress=None):
        """Code and data outside of the heap, much faster. Works without the helper too."""
        out, self.missing = bytearray(), 0
        while len(out) < size:
            at = address + len(out)
            rets, data = self.call(OP_DIRECT, at, min(size - len(out), DIRECT_SIZE))
            if rets[0]:
                # kaihen can't map all of it, but the helper is inside of the game
                try:
                    data = b"".join(self._read_known(at + i, min(OUTPUT_SIZE, len(data) - i)) for i in range(0, len(data), OUTPUT_SIZE))
                except TalError:
                    self.missing += rets[0]
            out += data
            if progress:
                progress(len(out) / size)
        return bytes(out)

    def _read_known(self, address, size):
        rets, data = self.call(OP_READ, address, size)
        self.missing += rets[1] * 0x1000
        return data

    def freeze(self, slot, base, offsets, type_, value, on=True):
        self.call(OP_FREEZE, slot, payload=pack_chain(base, offsets, type_, value, on))

    def resolve(self, base, offsets):
        return self.call(OP_RESOLVE, payload=pack_chain(base, offsets, "u8", 0, True))[0][0]

    def gather(self, addresses, type_, progress=None):
        """Values at many addresses at once, and whether each one could be read."""
        values, valid, step = [], [], INPUT_SIZE // 8
        for i in range(0, len(addresses), step):
            part = np.ascontiguousarray(addresses[i:i + step], dtype="<u8")
            _, data = self.call(OP_GATHER, len(part), TYPES.index(type_), payload=part.tobytes())
            raw = np.frombuffer(data, "u1", len(part) * 8).reshape(-1, 8)[:, :SIZES[type_]]
            values.append(np.ascontiguousarray(raw).view(DTYPES[type_])[:, 0].copy())
            valid.append(np.frombuffer(data, "u1", len(part), len(part) * 8) != 0)
            if progress:
                progress((i + len(part)) / len(addresses))
        if not values:
            return np.empty(0, DTYPES[type_]), np.empty(0, bool)
        return np.concatenate(values), np.concatenate(valid)

    # ---- searches

    def _ranges(self, kinds):
        """The wanted memory without what is between it, so that the progress is right."""
        out = []
        for address, size, _, _, _, kind in self.regions():
            if kind & kinds:
                if out and out[-1][1] == address:
                    out[-1][1] += size
                else:
                    out.append([address, address + size])
        return out

    def _walk(self, ranges, run, progress=None, cancel=None):
        total, done = max(1, sum(e - s for s, e in ranges)), 0
        for start, end in ranges:
            at = start
            while at < end:
                if cancel and cancel():
                    raise Cancelled()
                following = run(at, end)
                if following <= at:
                    raise TalError(105, "The search can't go on at 0x%X" % at)
                at = min(following, end)
                if progress:
                    progress((done + at - start) / total)
            done += end - start

    def scan(self, type_, low, high, kinds=HEAP | DATA, step=None, ranges=None, progress=None, cancel=None, limit=20000000):
        """All addresses with low <= value <= high. Returns (addresses, values)."""
        addresses, values, count = [], [], 0
        low, high, step = pack_value(type_, low), pack_value(type_, high), step or SIZES[type_]

        def run(at, end):
            nonlocal count
            rets, data = self.call(OP_SCAN, at, end, TYPES.index(type_), low, high, kinds, step)
            if data:
                pairs = np.frombuffer(data, "<u8").reshape(-1, 2)
                addresses.append(pairs[:, 0].copy())
                raw = np.ascontiguousarray(pairs[:, 1]).view("u1").reshape(-1, 8)[:, :SIZES[type_]]
                values.append(np.ascontiguousarray(raw).view(DTYPES[type_])[:, 0].copy())
                count += len(pairs)
                if count > limit:
                    raise TalError(1, "More than %d results. Use a rarer value or a smaller range" % limit)
            return rets[0]
        self._walk(self._ranges(kinds) if ranges is None else ranges, run, progress, cancel)
        if not addresses:
            return np.empty(0, "<u8"), np.empty(0, DTYPES[type_])
        return np.concatenate(addresses), np.concatenate(values)

    def find_pattern(self, pattern, kinds=CODE, ranges=None, progress=None, cancel=None, limit=5000):
        bytes_, masks = parse_pattern(pattern)
        out = []

        def run(at, end):
            rets, data = self.call(OP_PATTERN, at, end, len(bytes_), kinds, payload=bytes_ + masks)
            out.extend(np.frombuffer(data, "<u8").tolist())
            return end if len(out) > limit else rets[0]
        self._walk(self._ranges(kinds) if ranges is None else ranges, run, progress, cancel)
        return out[:limit]

    def find_pointers(self, targets, max_offset, kinds=HEAP | DATA, ranges=None, progress=None, cancel=None, limit=2000000):
        """Where memory points to at most max_offset before one of the targets."""
        targets = np.unique(np.asarray(targets, "<u8"))
        out, count = [], 0
        ranges = self._ranges(kinds) if ranges is None else ranges
        parts = [targets[i:i + INPUT_SIZE // 8] for i in range(0, len(targets), INPUT_SIZE // 8)]
        for number, part in enumerate(parts):
            def run(at, end, part=part):
                nonlocal count
                rets, data = self.call(OP_POINTERS, at, end, len(part), max_offset, kinds, payload=part.tobytes())
                if data:
                    out.append(np.frombuffer(data, "<u8").reshape(-1, 2).copy())
                    count += len(out[-1])
                    if count > limit:
                        raise TalError(1, "Too many pointers. Use a smaller offset")
                return rets[0]
            self._walk(ranges, run, progress and (lambda p, n=number: progress((n + p) / len(parts))), cancel)
        return np.unique(np.concatenate(out), axis=0) if out else np.empty((0, 2), "<u8")

    # ---- hooks

    def cave_on(self, id_, hook, original, words, relocs):
        """relocs: [(index, kind, absolute target)]. Returns where the code is."""
        payload = struct.pack("<%dI" % len(words), *words) + b"".join(struct.pack("<IIQ", *r) for r in relocs)
        return self.call(OP_CAVE_ON, id_, hook, original, len(words), len(relocs), payload=payload)[0][0]

    def cave_off(self, id_):
        self.call(OP_CAVE_OFF, id_)

    def cave_set(self, id_, index, bits, size=4):
        self.call(OP_CAVE_SET, id_, index, bits, size)

    def trace_on(self, id_, address, access=None, watch=(0, 0), stops=False, thread=0):
        base, offset, index, shift, extend, size = access or (255, 0, 31, 0, 0, 0)
        self.call(OP_TRACE_ON, id_, payload=TRACE.pack(address, watch[0], watch[1], offset, base, index, shift, extend, size, thread, int(stops), 0))

    def trace_slots(self):
        """How many hooks can be there at once. Less in games that nx2-flow's game loader runs. The last one is for trace windows."""
        return self.call(OP_INFO)[0][2]

    def trace_off(self, id_=0xFFFFFFFF):
        self.call(OP_TRACE_OFF, id_)

    def traces(self, first, count):
        out, step = [], OUTPUT_SIZE // RECORD.size
        for i in range(first, first + count, step):
            _, data = self.call(OP_TRACE_READ, i, min(step, first + count - i))
            for r in RECORD.iter_unpack(data):
                out.append({"address": r[0], "on": r[12], "hits": r[14], "matched": r[15],
                            "uses": [(a, n) for a, n in zip(r[16:28], r[28:40]) if n],
                            "x": list(r[40:71]), "sp": r[71], "flags": r[72],
                            # in 32-bit games d0 is s0 and s1
                            "d": [r[73 + i // 2] >> i % 2 * 32 & 0xFFFFFFFF for i in range(32)] if BITS == 32 else list(r[73:105])})
        return out

    # ---- the debugger

    def watch_on(self, id_, address, size, reads=False, stops=False):
        self.call(OP_WATCH_ON, id_, address, size, int(reads), int(stops))

    def watch_off(self, id_=0xFFFFFFFF):
        self.call(OP_WATCH_OFF, id_)

    def hits(self, id_):
        """What used a watched address: [{"pc", "address", "count", "code", "x", "sp"}]"""
        _, data = self.call(OP_WATCH_READ, id_)
        return [{"pc": h[0], "address": h[1], "count": h[2], "code": h[3], "x": list(h[4:35]), "sp": h[35]} for h in HIT.iter_unpack(data)]

    def stop(self):
        """The stopped thread, or None. Ask often: without this, the thread goes on by itself after 10 seconds."""
        s = STOP.unpack(self.call(OP_STOP_READ)[1])
        if s[0] != 1:
            return None
        q = s[40:104]
        # a watch stops after the instruction
        return {"kind": s[1], "id": s[2], "number": s[3], "pc": s[4], "next": s[4] + 4 * s[1], "thread": s[5], "address": s[6], "x": list(s[7:38]), "sp": s[38], "flags": s[39],
                "q": [q[i] | q[i + 1] << 64 for i in range(0, 64, 2)], "calls": [c for c in s[104:128] if c]}

    def resume(self, stop=None, thread=0):
        """Lets the thread go on, with other registers if a stop is given. thread: the one that others wait for, for steps."""
        payload = b""
        if stop:
            q = [part for value in stop["q"] for part in (value & 0xFFFFFFFFFFFFFFFF, value >> 64)]
            payload = STOP.pack(0, 0, 0, 0, 0, 0, 0, *stop["x"], stop["sp"], stop["flags"], *q, *([0] * 24))
        self.call(OP_RESUME, int(stop is not None), thread, payload=payload)

    def clear(self):
        self.call(OP_CLEAR)

    # ---- the plugin

    def install(self, bits=0):
        """Whether the game has to be started again, and why. Games of nx2-flow's game loader get the helper right away."""
        rets, text = self.call(OP_INSTALL, bits)
        if self.version < (1, 6):
            return True, ""
        return bool(rets[1]), bytes(text).decode("utf-8", "replace")

    @property
    def cheat_folder(self):
        return CHEAT_FOLDER if self.version >= (1, 8) else OLD_CHEAT_FOLDER

    @property
    def version(self):
        return parse_version(self.info.get("version", "0"))

    def restart_plugin(self):
        """With the file that is on the sd card now. The connection ends."""
        try:
            self.call(OP_RESTART)
        except OSError:
            pass
        self.close()

    def direct_regions(self):
        """[(address, size, type, attributes, permission)], also without the helper."""
        return [r[:5] for r in struct.iter_unpack("<QQIIIIII", self.call(OP_WALK_DIRECT)[1])]

    def remove(self):
        return self.call(OP_REMOVE)[0][0]

    def load_trainer(self, text, save):
        self.call(OP_LOAD, int(save), payload=text.encode())

    def trainer(self):
        return json.loads(self.call(OP_TRAINER)[1].decode("utf-8", "replace"))

    def set_on(self, cheat, on):
        self.call(OP_SET_ON, cheat, int(on))

    def set_value(self, cheat, value, bits):
        self.call(OP_SET_VALUE, cheat, value, bits)

    def close_trainer(self, delete=False):
        self.call(OP_CLOSE, int(delete))

    # ---- the console

    def files(self, path):
        """[{"name", "folder", "size"}] of a folder on the SD card"""
        return json.loads(self.call(OP_LIST_FILES, payload=path.encode())[1].decode("utf-8", "replace"))

    def read_file(self, path, progress=None):
        out, total = bytearray(), 1
        while len(out) < total:
            rets, data = self.call(OP_READ_FILE, len(out), DIRECT_SIZE, payload=path.encode())
            total = rets[0]
            if not data:
                break
            out += data
            if progress:
                progress(len(out) / total)
        return bytes(out)

    def game_name(self):
        """From nx2-flow if it started this game, because the title that it runs in has another name. Otherwise from the console."""
        if self.info.get("name"):  # nx2-flow started it with LayeredFS, in the place of another title
            return self.info["name"]
        title, build = "%016x" % self.info["program"], self.info["build"]
        try:
            _, data = self.call(OP_READ_FILE, 0, 0x20000, payload=("/nx2-flow/%s/log.txt" % title).encode())
            text = bytes(data).decode("utf-8", "replace")
            # an older start may have left it there
            found = re.search(r"^\[game\] sdmc:(.+?): the game [0-9a-f]{16}", text, re.M)
            if found and re.search(r"\bbuild " + re.escape(build), text, re.I):
                name = found.group(1).rstrip("/").rsplit("/", 1)[-1]
                name = re.sub(r"\.(nup|nsp|xci|nxz|xcz|nsz)$", "", name, flags=re.I)
                return re.sub(r"\s*[\[(][^\])]*[\])]", "", name).replace("_", " ").strip() or name
        except TalError:
            pass
        try:
            return bytes(self.call(OP_GET_NAME, self.info["program"])[1]).decode("utf-8", "replace").strip()
        except TalError:
            return ""

    def game_version(self):
        """What people call the version, such as 1.8.0, from what nx2-flow knows about the game that runs. Empty if it's not sure."""
        title = "%016x" % self.info["program"]

        def read(path):
            try:
                return self.read_file(path).decode("utf-8", "replace")
            except TalError:
                return ""
        # the folder that LayeredFS uses
        home = re.search(r"^home\tsdmc:(/.+)$", read("/nx2-flow/.layered"), re.M)
        if home:
            info = dict(line.split("=", 1) for line in read(home[1].strip() + "/info.txt").splitlines() if "=" in line)
            if info.get("title_id", "").lower() == title and info.get("version"):
                return info["version"].strip()
        # its list of games. two files of the same game can have two versions
        games = [line.split("\t") for line in read("/nx2-flow/cache/library.txt").splitlines()]
        versions = {game[6].strip() for game in games if len(game) > 6 and game[3].lower() == title and game[6].strip()}
        return versions.pop() if len(versions) == 1 else ""

    def has_ultrahand(self):
        try:
            return any(f["name"] == "ovlmenu.ovl" for f in self.files("/switch/.overlays"))
        except (TalError, ValueError):
            return False  # there is no such folder

    def write_file(self, path, data, progress=None):
        """Only in /talnx2, or the plugin itself."""
        name, step = path.encode(), OUTPUT_SIZE - 0x1000
        for at in range(0, max(1, len(data)), step):
            self.call(OP_WRITE_FILE, at, int(at + step >= len(data)), len(name), payload=name + bytes(data[at:at + step]))
            if progress:
                progress(min(1, (at + step) / max(1, len(data))))

    def delete_file(self, path):
        self.call(OP_DELETE_FILE, payload=path.encode())

    def screenshot(self):
        """A jpeg of what is on the console's screen."""
        rets, data = self.call(OP_SCREENSHOT)
        data = bytearray(data)
        while len(data) < rets[0]:  # one answer has up to 1 mb
            part = self.call(OP_SCREENSHOT, len(data))[1]
            if not part:
                raise RuntimeError("The console didn't send all of the picture")
            data += part
        return bytes(data)

    def press(self, buttons=(), left=(0, 0), right=(0, 0), hold_ms=100):
        """Presses buttons of a virtual controller. Sticks go from -1 to 1."""
        bits = 0
        for name in buttons:
            if name.upper() not in BUTTONS:
                raise ValueError("%s isn't a button. They are %s" % (name, ", ".join(BUTTONS)))
            bits |= BUTTONS[name.upper()]
        self.call(OP_PRESS, bits, *(int(max(-1, min(1, v)) * 0x7FFF) for v in (*left, *right)), hold_ms)

    def remove_pad(self, handle=0):
        self.call(OP_REMOVE_PAD, handle)

    def pads(self):
        return self.call(OP_LIST_PADS)[1].decode("utf-8", "replace")

    def close_game(self):
        """Also when it hangs and the HOME button does nothing. What it hasn't saved is lost."""
        self.call(OP_CLOSE_GAME, self.hello()["pid"])

    def processes(self):
        """Everything that runs on the console, as {process: title}"""
        return dict(struct.iter_unpack("<QQ", self.call(OP_PROCESSES)[1]))


def pack_chain(base, offsets, type_, value, on):
    if len(offsets) > 8:
        raise ValueError("At most 8 offsets")
    return FREEZE.pack(base, *(list(offsets) + [0] * (8 - len(offsets))), len(offsets), TYPES.index(type_), pack_value(type_, value), int(on), 0)


# ---------------------------------------------------------------- searches with several steps

class Search:
    """Keeps what was found, and compares it with what is there now."""
    FIRST = ["Exact Value", "Fuzzy Value", "Bigger Than", "Smaller Than", "Between Value", "Approximate Value", "Unknown Initial Value", "Unknown Initial Low Value"]
    NEXT = ["Exact Value", "Fuzzy Value", "Bigger Than", "Smaller Than", "Between Value", "Approximate Value", "Increased Value", "Increased Value By", "Decreased Value",
            "Decreased Value By", "Changed Value", "Unchanged Value"]
    ONLY_FLOAT = {"Fuzzy Value", "Approximate Value"}
    NEEDS_VALUE = {"Exact Value", "Fuzzy Value", "Bigger Than", "Smaller Than", "Between Value", "Approximate Value", "Increased Value By", "Decreased Value By"}

    def __init__(self, client):
        self.client = client
        self.type = "u32"
        self.addresses = np.empty(0, "<u8")
        self.values = self.first_values = np.empty(0, DTYPES[self.type])
        self.snapshot = None  # [(address, array)] after a search for an unknown value
        self.is_low = False
        self.length = 0       # of a text or bytes, that has no next search
        self.undo_steps, self.redo_steps = [], []

    # ---- steps

    def _state(self):
        return self.addresses, self.values, self.first_values, self.snapshot

    def _keep(self):
        self.undo_steps = self.undo_steps[-9:] + [self._state()]
        self.redo_steps = []

    def undo(self):
        if self.undo_steps:
            self.redo_steps.append(self._state())
            self.addresses, self.values, self.first_values, self.snapshot = self.undo_steps.pop()

    def redo(self):
        if self.redo_steps:
            self.undo_steps.append(self._state())
            self.addresses, self.values, self.first_values, self.snapshot = self.redo_steps.pop()

    @property
    def count(self):
        return sum(len(a) for _, a in self.snapshot) if self.snapshot is not None else len(self.addresses)

    @staticmethod
    def limits(type_, compare, a, b=0):
        """The lowest and highest value that match. For Approximate Value, b is how far away they can be."""
        dtype, is_float = DTYPES[type_].type, type_[0] == "f"
        info = np.finfo(DTYPES[type_]) if is_float else np.iinfo(DTYPES[type_])
        lowest, highest = info.min.item() if is_float else info.min, info.max.item() if is_float else info.max

        def after(value, to):
            return float(np.nextafter(dtype(value), dtype(to))) if is_float else value + (1 if to > 0 else -1)
        if compare == "Exact Value":
            return a, a
        if compare == "Between Value":
            return min(a, b), max(a, b)
        if compare == "Bigger Than":
            return after(a, np.inf if is_float else 1), highest
        if compare == "Smaller Than":
            return lowest, after(a, -np.inf if is_float else -1)
        if compare == "Fuzzy Value":  # less than 1 away
            return after(a - 1, np.inf), after(a + 1, -np.inf)
        if compare == "Approximate Value":
            return a - b, after(a + b, -np.inf)
        raise ValueError("The first search needs a value")

    # ---- the first search

    def _start(self, type_, addresses, values, snapshot=None, is_low=False, length=0):
        self.type, self.addresses, self.values, self.first_values = type_, addresses, values, values
        self.snapshot, self.is_low, self.length = snapshot, is_low, length
        self.undo_steps, self.redo_steps = [], []

    def _clip(self, kinds, area):
        ranges = self.client._ranges(kinds)
        return ranges if area is None else [[max(s, area[0]), min(e, area[1])] for s, e in ranges if s < area[1] and e > area[0]]

    def first(self, type_, compare, a, b=0, kinds=HEAP | DATA, step=None, area=None, progress=None, cancel=None):
        low, high = self.limits(type_, compare, a, b)
        if low > high:
            raise ValueError("No value can match that")
        ranges = self._clip(kinds, area)
        for part in ranges:  # aligned, or no value would be
            part[0] = (part[0] + SIZES[type_] - 1) // SIZES[type_] * SIZES[type_] if not step else part[0]
        self._start(type_, *self.client.scan(type_, low, high, kinds, step, ranges, progress, cancel))

    def first_unknown(self, type_, kinds, max_mb, is_low=False, area=None, progress=None, cancel=None):
        ranges, total = self._clip(kinds, area), 0
        size = sum(e - s for s, e in ranges)
        if size > max_mb << 20:
            raise TalError(1, "The game uses %d MB there, and the limit is %d MB. Raise the limit, use Range Scan, or search a value" % (size >> 20, max_mb))
        snapshot = []
        for start, end in ranges:
            for at in range(start & ~7, end, OUTPUT_SIZE):
                if cancel and cancel():
                    raise Cancelled()
                part = min(OUTPUT_SIZE, (end - at) & ~7)
                snapshot.append((at, np.frombuffer(self.client.read(at, part), DTYPES[type_])))
                total += part
                if progress:
                    progress(total / max(1, size))
        self._start(type_, np.empty(0, "<u8"), np.empty(0, DTYPES[type_]), snapshot, is_low)

    def first_bytes(self, pattern, kinds, area=None, progress=None, cancel=None):
        """A text or bytes. pattern: as for find_pattern"""
        found = self.client.find_pattern(pattern, kinds, self._clip(kinds, area), progress, cancel, 100000)
        self._start("u8", np.array(found, "<u8"), np.zeros(len(found), "u1"), length=len(parse_pattern(pattern)[0]))

    # ---- the ones after it

    def _test(self, compare, now, old, a, b):
        if compare in self.FIRST:
            low, high = self.limits(self.type, compare, a, b)
            # numpy would compare floats as doubles
            low, high = DTYPES[self.type].type(low), DTYPES[self.type].type(high)
            return (now >= low) & (now <= high)
        with np.errstate(all="ignore"):
            if compare == "Changed Value":
                return now != old
            if compare == "Unchanged Value":
                return now == old
            if compare == "Increased Value":
                return now > old
            if compare == "Decreased Value":
                return now < old
            wide = np.float64 if self.type[0] == "f" else np.int64
            difference = now.astype(wide) - old.astype(wide)
            wanted = a if compare == "Increased Value By" else -a
            return np.abs(difference - wanted) < 0.01 if self.type[0] == "f" else difference == wanted

    def refresh(self, progress=None, cancel=None):
        """Only takes the values as they are now."""
        now, valid = self.client.gather(self.addresses, self.type, progress)
        self._keep()
        self.addresses, self.values, self.first_values = self.addresses[valid], now[valid], self.first_values[valid]

    def next(self, compare, a=0, b=0, is_not=False, from_first=False, progress=None, cancel=None):
        if self.length:
            raise ValueError("Texts and bytes only have a first search")
        if self.snapshot is not None:
            addresses, values, found = [], [], 0
            for i, (at, old) in enumerate(self.snapshot):
                if cancel and cancel():
                    raise Cancelled()
                now = np.frombuffer(self.client.read(at, old.nbytes), DTYPES[self.type])
                keep = self._test(compare, now, old, a, b) ^ is_not
                if self.is_low:
                    with np.errstate(all="ignore"):
                        keep &= (np.abs(old) >= 0.001) & (np.abs(old) <= 65535) if self.type[0] == "f" else (old != 0) & (old <= 65535) & (old >= (-65535 if SIZES[self.type] > 2 and self.type[0] == "s" else np.iinfo(old.dtype).min))
                hit = np.nonzero(keep)[0]
                addresses.append(at + hit.astype("<u8") * SIZES[self.type])
                values.append(now[hit])
                found += len(hit)
                if found > 60000000:
                    raise TalError(1, "Too many results are left. Use a comparison that removes more, such as Unchanged or Decreased")
                if progress:
                    progress((i + 1) / len(self.snapshot))
            self._keep()
            self.addresses = np.concatenate(addresses).astype("<u8")
            self.values = self.first_values = np.concatenate(values)
            self.snapshot = None
            return
        now, valid = self.client.gather(self.addresses, self.type, progress)
        keep = valid & (self._test(compare, now, self.first_values if from_first else self.values, a, b) ^ is_not)
        self._keep()
        self.addresses, self.values, self.first_values = self.addresses[keep], now[keep], self.first_values[keep]


class ConsoleSearch(Search):
    """The same, but the console does all of it and keeps the results on its SD card. Only the number of results and the first ones come over the network."""
    SHOWN = 2000
    COMPARES = {"Changed Value": 1, "Unchanged Value": 2, "Increased Value": 3, "Decreased Value": 4, "Increased Value By": 5, "Decreased Value By": 5}

    def __init__(self, client):
        super().__init__(client)
        self.total = 0

    @staticmethod
    def is_there(client):
        return bool(client.info.get("scan"))

    @property
    def count(self):
        return super().count if self.length else self.total

    def _use(self, rets):
        self.total = rets[3]
        self.snapshot = [] if rets[4] else None
        self.undo_steps, self.redo_steps = [None] * rets[5], [None] * rets[6]
        self.addresses, self.values = np.empty(0, "<u8"), np.empty(0, DTYPES[self.type])
        if self.total and self.snapshot is None:
            _, data = self.client.call(OP_SCAN_READ, self.SHOWN)
            pairs = np.frombuffer(data, "<u8").reshape(-1, 2)
            raw = np.ascontiguousarray(pairs[:, 1]).view("u1").reshape(-1, 8)[:, :SIZES[self.type]]
            self.addresses, self.values = pairs[:, 0].copy(), np.ascontiguousarray(raw).view(DTYPES[self.type])[:, 0].copy()
        self.first_values = self.values

    def _run(self, op, *args, payload=b"", progress=None, cancel=None):
        rets, _ = self.client.call(op, *args, payload=payload)
        try:
            while rets[0]:
                if cancel and cancel():
                    raise Cancelled()
                rets, _ = self.client.call(OP_SCAN_WORK, 200)
                if progress:
                    progress(rets[1] / max(1, rets[2]))
        except Cancelled:
            self.client.call(OP_SCAN_CANCEL)
            raise
        self._use(rets)

    def _pack(self, ranges):
        if not ranges:
            raise ValueError("There is no memory to search in")
        # the console takes 256 KB at once
        while len(ranges) > OUTPUT_SIZE // 16:
            i = min(range(1, len(ranges)), key=lambda i: ranges[i][0] - ranges[i - 1][1])
            ranges[i - 1:i + 1] = [[ranges[i - 1][0], ranges[i][1]]]
        return b"".join(struct.pack("<QQ", *r) for r in ranges)

    def _start_there(self, type_):
        self.type, self.length, self.total, self.snapshot = type_, 0, 0, None

    def first(self, type_, compare, a, b=0, kinds=HEAP | DATA, step=None, area=None, progress=None, cancel=None):
        low, high = self.limits(type_, compare, a, b)
        if low > high:
            raise ValueError("No value can match that")
        size = SIZES[type_]
        ranges = [[s if step else (s + size - 1) // size * size, e] for s, e in self._clip(kinds, area)]
        self._start_there(type_)
        self._run(OP_SCAN_START, TYPES.index(type_), 0, pack_value(type_, low), pack_value(type_, high), step or size, kinds, payload=self._pack(ranges), progress=progress, cancel=cancel)

    def first_unknown(self, type_, kinds, max_mb, is_low=False, area=None, progress=None, cancel=None):
        ranges = [[s & ~7, e & ~7] for s, e in self._clip(kinds, area)]
        size = sum(e - s for s, e in ranges)
        if size > max_mb << 20:
            raise TalError(1, "The game uses %d MB there, and the limit is %d MB. Raise the limit, use Range Scan, or search a value" % (size >> 20, max_mb))
        self._start_there(type_)
        self._run(OP_SCAN_START, TYPES.index(type_), 1, int(is_low), payload=self._pack(ranges), progress=progress, cancel=cancel)

    def first_bytes(self, pattern, kinds, area=None, progress=None, cancel=None):
        super().first_bytes(pattern, kinds, area, progress, cancel)
        self.client.call(OP_SCAN_END)

    def next(self, compare, a=0, b=0, is_not=False, from_first=False, progress=None, cancel=None):
        if self.length:
            raise ValueError("Texts and bytes only have a first search")
        low = high = 0
        if compare in self.FIRST:
            code = 0
            low, high = (pack_value(self.type, v) for v in self.limits(self.type, compare, a, b))
        else:
            code = self.COMPARES[compare]
            if code == 5:
                by = -a if compare.startswith("Decreased") else a
                low = pack_value("f64" if self.type[0] == "f" else "s64", by)
        self._run(OP_SCAN_NEXT, code, low, high, int(is_not), int(from_first), progress=progress, cancel=cancel)

    def refresh(self, progress=None, cancel=None):
        self._run(OP_SCAN_NEXT, 6, progress=progress, cancel=cancel)

    def undo(self):
        if self.undo_steps:
            self._use(self.client.call(OP_SCAN_GO, 0)[0])

    def redo(self):
        if self.redo_steps:
            self._use(self.client.call(OP_SCAN_GO, 1)[0])


def find_chains(client, target, depth=4, max_offset=0x800, modules=None, max_results=2000, progress=None, cancel=None, width=4000):
    """Pointer chains from the game's own data to the address: [(module offset, [offsets])], relative to the main module."""
    main = client.main
    start, end = modules or (client.info["modules"][1]["start"], client.info["modules"][1]["end"])
    level, seen, chains = {int(target): [()]}, {int(target)}, []
    ranges = client._ranges(HEAP | DATA)
    for number in range(depth):
        targets = sorted(level)
        pairs = client.find_pointers(targets, max_offset, ranges=ranges, cancel=cancel,
                                     progress=progress and (lambda p, n=number: progress((n + p) / depth)))
        following = {}
        for address, value in pairs.tolist():
            i = bisect.bisect_left(targets, value)
            while i < len(targets) and targets[i] - value <= max_offset:
                tails = [(targets[i] - value,) + tail for tail in level[targets[i]]]
                i += 1
                if start <= address < end:
                    chains += [(address - main, list(tail)) for tail in tails]
                elif address not in seen:
                    known = following.setdefault(address, [])
                    if len(known) < 4:
                        known += tails[:4 - len(known)]
            if len(chains) >= max_results:
                break
        if len(chains) >= max_results or not following:
            break
        seen.update(following)
        # those with small offsets are the most likely ones
        level = dict(sorted(following.items(), key=lambda item: sum(item[1][0]))[:width])
    chains.sort(key=lambda c: (len(c[1]), sum(c[1])))
    return chains[:max_results]


# ---------------------------------------------------------------- dumps for a decompiler

class Module:
    """A module of the running game, as an ELF file that Ghidra, IDA and others open. Its addresses start at 0, so they are the same as main+... here."""

    def __init__(self, data, code_size, data_start, size, start, build=""):
        self.data, self.code_size, self.data_start, self.size, self.start, self.build = bytearray(data), code_size, data_start, size, start, build
        self.symbols, self.imports, self.bss = [], [], size
        try:
            self._read_links()
        except (struct.error, ValueError, IndexError):
            pass
        self.data += bytes(max(0, min(self.bss, size) - len(self.data)))

    @staticmethod
    def find_bss(head, size):
        """Where the data ends that is in the game's file. Behind it everything starts as 0, and can be gigabytes."""
        if len(head) < 8:
            return None
        at = struct.unpack_from("<I", head, 4)[0]
        if at + 28 > len(head) or bytes(head[at:at + 4]) != b"MOD0":
            return None
        dynamic, bss, end = struct.unpack_from("<3i", head, at + 4)
        return (at + bss, at + dynamic) if 0 < at + bss <= size else None

    def _read_links(self):
        found = self.find_bss(self.data, self.size)
        if not found:
            return
        self.bss, dynamic = found
        tags, relocations = {}, []
        while True:
            tag, value = struct.unpack_from("<II" if BITS == 32 else "<QQ", self.data, dynamic)
            dynamic += BITS // 4
            if tag == 0:
                break
            tags.setdefault(tag, value - self.start if self.start <= value < self.start + self.size else value)
        strings, table = tags[5], tags[6]
        if 4 in tags:
            count = struct.unpack_from("<I", self.data, tags[4] + 4)[0]
        else:
            count = (strings - table) // (16 if BITS == 32 else 24) if strings > table else 0

        def name(index):
            end = self.data.index(0, strings + index)
            return self.data[strings + index:end].decode("utf-8", "replace")
        every = []
        for i in range(count):
            if BITS == 32:
                text, value, size, info, _, section = struct.unpack_from("<IIIBBH", self.data, table + i * 16)
            else:
                text, info, _, section, value, size = struct.unpack_from("<IBBHQQ", self.data, table + i * 24)
            every.append(name(text))
            if section and every[-1]:
                self.symbols.append((every[-1], value, size, info & 15))
        if BITS == 32:
            for start, size in ((tags.get(17), tags.get(18, 0)), (tags.get(23), tags.get(2, 0))):
                if start is not None:
                    relocations += ((offset, info >> 8 << 32, 0) for offset, info in struct.iter_unpack("<II", self.data[start:start + size - size % 8]))
        for start, size in () if BITS == 32 else ((tags.get(7), tags.get(8, 0)), (tags.get(23), tags.get(2, 0))):
            if start is not None:
                relocations += struct.iter_unpack("<QQq", self.data[start:start + size - size % 24])
        for offset, info, _ in relocations:
            if info >> 32 and info >> 32 < len(every):
                self.imports.append((offset, every[info >> 32]))

    def rebase(self):
        """Pointers into the module start at 0 too."""
        step = pointer_size()
        start = (self.code_size + step - 1) & -step
        end = len(self.data) & -step
        values = np.frombuffer(bytes(self.data[start:end]), "<u%d" % step).copy()
        inside = (values >= self.start) & (values < self.start + self.size)
        values[inside] -= values.dtype.type(self.start)
        self.data[start:end] = values.tobytes()

    def to_elf(self):
        names, texts, symbols = {}, bytearray(b"\0"), [bytes(16 if BITS == 32 else 24)]
        sections = [("", 0, 0, 0, 0, 0, 0, 0, 0)]
        rodata, data_end = self.code_size, min(self.bss, len(self.data))
        places = [(".text", 1, 6, 0, self.code_size), (".rodata", 1, 2, rodata, self.data_start), (".data", 1, 3, self.data_start, data_end), (".bss", 8, 3, data_end, self.size)]

        def pack_symbol(text, info, section, value, size):
            return struct.pack("<IIIBBH", text, value, size, info, 0, section) if BITS == 32 else struct.pack("<IBBHQQ", text, info, 0, section, value, size)

        def add_text(text):
            if text not in names:
                names[text] = len(texts)
                texts.extend(text.encode("utf-8", "replace") + b"\0")
            return names[text]
        for text, value, size, kind in self.symbols:
            section = next((i for i, p in enumerate(places, 1) if p[3] <= value < p[4]), 0xFFF1)
            symbols.append(pack_symbol(add_text(text), 0x10 | kind, section, value, size))
        for offset, text in self.imports:  # the place that has the pointer to it
            section = next((i for i, p in enumerate(places, 1) if p[3] <= offset < p[4]), 0xFFF1)
            symbols.append(pack_symbol(add_text("ptr_" + text), 0x11, section, offset, pointer_size()))
        page, body = 0x1000, bytearray(self.data[:data_end])
        first = page
        sections += [(n, t, f, a, first + a, max(0, e - a), 0, 0, 16) for n, t, f, a, e in places]
        body += bytes(-len(body) % 16)
        symbol_at = first + len(body)
        body += b"".join(symbols)
        text_at = first + len(body)
        body += texts
        sections.append((".symtab", 2, 0, 0, symbol_at, len(symbols) * len(symbols[0]), 6, 1, pointer_size()))
        sections.append((".strtab", 3, 0, 0, text_at, len(texts), 0, 0, 1))
        shown, places_of = bytearray(), []
        for s in sections + [(".shstrtab",)]:
            places_of.append(len(shown))
            shown += s[0].encode() + b"\0"
        sections.append((".shstrtab", 3, 0, 0, first + len(body), len(shown), 0, 0, 1))
        body += shown
        body += bytes(-len(body) % 8)
        table_at = first + len(body)
        for s, text in zip(sections, places_of):
            body += struct.pack("<10I" if BITS == 32 else "<IIQQQQIIQQ", text, s[1], s[2], s[3], s[4], s[5], s[6], s[7], s[8], len(symbols[0]) if s[1] == 2 else 0)
        loads = [(5, 0, self.code_size, self.code_size), (4, rodata, self.data_start - rodata, self.data_start - rodata), (6, self.data_start, data_end - self.data_start, self.size - self.data_start)]
        if BITS == 32:
            head = struct.pack("<16sHHIIIIIHHHHHH", b"\x7fELF\1\1\1", 3, 40, 1, 0, 52, table_at, 0x05000000, 52, 32, len(loads), 40, len(sections), len(sections) - 1)
            for flags, address, in_file, in_memory in loads:
                head += struct.pack("<8I", 1, first + address, address, address, in_file, in_memory, flags, page)
            return head + bytes(first - len(head)) + bytes(body)
        head = struct.pack("<16sHHIQQQIHHHHHH", b"\x7fELF\2\1\1", 3, 183, 1, 0, 64, table_at, 0, 64, 56, len(loads), 64, len(sections), len(sections) - 1)
        for flags, address, in_file, in_memory in loads:
            head += struct.pack("<IIQQQQQQ", 1, flags, first + address, address, address, in_file, in_memory, page)
        return head + bytes(first - len(head)) + bytes(body)


def dump_module(client, index=1, code=None, progress=None, max_data=0x20000000):
    """The module with its symbols. code: what Code.from_game copied, without patches and hooks."""
    m = client.info["modules"][index]
    start, size = m["start"], m["end"] - m["start"]
    fixed = m["data_start"] - start
    data = code.data if code and index == 1 and len(code.data) == fixed else client.read_direct(start, fixed, progress)
    found = Module.find_bss(data, size)
    end = found[0] if found else size
    if end - fixed > max_data:
        end = fixed + max_data
    if end > fixed:
        data = data + client.read_direct(start + fixed, end - fixed, progress)
    module = Module(data, m["code_end"] - start, fixed, size, start, m["build"])
    module.bss = min(module.bss, end)
    module.rebase()
    return module


# ---------------------------------------------------------------- code

BITS = 64  # of the code in the running game, or in the open trainer. 32 for some games of the first Switch


def set_bits(bits):
    global BITS
    BITS = 32 if bits == 32 else 64


def pointer_size():
    return BITS // 8


def register_names():
    return arm32.NAMES if BITS == 32 else ["x%d" % i for i in range(31)] + ["sp"]


def pointer_type():
    return "u%d" % BITS


def nop():
    return arm32.NOP if BITS == 32 else 0xD503201F


def parse_pattern(text):
    """'FD 7B ?? A9' -> bytes and masks"""
    text = text.replace(",", " ").strip()
    tokens = text.split() if " " in text else [text[i:i + 2] for i in range(0, len(text), 2)]
    bytes_, masks = bytearray(), bytearray()
    for token in tokens:
        if set(token) == {"?"}:
            bytes_.append(0)
            masks.append(0)
        elif re.fullmatch("[0-9A-Fa-f]{2}", token):
            bytes_.append(int(token, 16))
            masks.append(0xFF)
        else:
            raise ValueError("'%s' isn't a byte. Use pairs of digits, and ?? for any byte" % token)
    if 0xFF not in masks or len(bytes_) > 256:
        raise ValueError("A pattern has 1 to 256 bytes, and at least one that isn't ??")
    return bytes(bytes_), bytes(masks)


def signed(value, bits):
    return value - (1 << bits) if value >> bits - 1 & 1 else value


def assemble(text, address=0):
    """One or more instructions -> list of words. Branch targets are absolute addresses."""
    if BITS == 32:
        return arm32.assemble(text, address)
    if keystone is None:
        raise RuntimeError("keystone-engine isn't installed. Run: pip install keystone-engine")
    ks = keystone.Ks(keystone.KS_ARCH_ARM64, keystone.KS_MODE_LITTLE_ENDIAN)
    words = []
    for line in re.split("[\n;]", text):
        line = re.sub("//.*", "", line).strip()
        if not line:
            continue
        try:
            data, _ = ks.asm(line, address + len(words) * 4)
        except keystone.KsError as error:
            raise ValueError("%s: %s" % (line, str(error).split(" (")[0])) from None
        if not data or len(data) % 4:
            raise ValueError("%s: not an instruction" % line)
        words += struct.unpack("<%dI" % (len(data) // 4), bytes(data))
    return words


def decode_access(word):
    """How an instruction uses memory: (base, offset, index, shift, extend, size), is_store, is_float. None if it doesn't, or uses a literal."""
    if BITS == 32:
        return arm32.decode_access(word)
    size_bits, vector = word >> 30, word >> 26 & 1
    rn = word >> 5 & 31
    if word & 0x3A000000 == 0x28000000:  # pairs
        opc, load, mode = word >> 30, word >> 22 & 1, word >> 23 & 3
        if opc == 3 and not vector:
            return None
        size = 4 << opc if vector else (4 if opc != 2 else 8)
        offset = signed(word >> 15 & 0x7F, 7) * size
        return (rn, 0 if mode == 1 else offset, 31, 0, 0, size * 2), not load, bool(vector)
    if word & 0x3A000000 != 0x38000000:
        return None
    opc = word >> 22 & 3
    size = 16 if vector and opc >= 2 and size_bits == 0 else 1 << size_bits
    if size_bits == 3 and opc == 2 and not vector:
        return None  # prfm
    store = opc in (0, 2) if vector else opc == 0
    if word >> 24 & 1:
        return (rn, (word >> 10 & 0xFFF) * size, 31, 0, 0, size), store, bool(vector)
    if not word >> 21 & 1:
        mode = word >> 10 & 3
        return (rn, 0 if mode == 1 else signed(word >> 12 & 0x1FF, 9), 31, 0, 0, size), store, bool(vector)
    if word >> 10 & 3 == 2:
        option, shift = word >> 13 & 7, (size.bit_length() - 1) if word >> 12 & 1 else 0
        return (rn, 0, word >> 16 & 31, shift, {2: 1, 6: 2}.get(option, 0), size), store, bool(vector)
    if word >> 10 & 3 == 0:  # atomics such as ldadd
        return (rn, 0, 31, 0, 0, size), True, False
    return None


def next_addresses(word, pc, x, flags, over=False):
    """Where the thread goes after an instruction. over: not into functions that it calls."""
    def signed_field(first, bits):
        return signed(word >> first & (1 << bits) - 1, bits) * 4
    if word & 0x7C000000 == 0x14000000:  # b, bl
        return pc + 4 if over and word >> 31 else pc + signed_field(0, 26)
    if word & 0xFF000000 == 0x54000000:  # b.cond
        n, z, c, v = (bool(flags >> bit & 1) for bit in (31, 30, 29, 28))
        condition = word & 15
        value = [z, c, n, v, c and not z, n == v, n == v and not z, True][condition >> 1]
        if condition & 1 and condition != 15:
            value = not value
        return pc + signed_field(5, 19) if value else pc + 4
    register = word & 31
    value = 0 if register == 31 else x[register]
    if word & 0x7E000000 == 0x34000000:  # cbz, cbnz
        value = value if word >> 31 else value & 0xFFFFFFFF
        return pc + signed_field(5, 19) if (value != 0) == bool(word >> 24 & 1) else pc + 4
    if word & 0x7E000000 == 0x36000000:  # tbz, tbnz
        bit = word >> 31 << 5 | word >> 19 & 31
        return pc + signed_field(5, 14) if bool(value >> bit & 1) == bool(word >> 24 & 1) else pc + 4
    if word & 0xFE000000 == 0xD6000000:  # br, blr, ret
        is_call = word >> 21 & 3 == 1
        target = word >> 5 & 31
        return pc + 4 if over and is_call or target == 31 else x[target]
    return pc + 4


# bits of an instruction that change when the game is built again
def variable_mask(word):
    if BITS == 32:
        return arm32.variable_mask(word)
    if word & 0x7C000000 == 0x14000000:  # b, bl
        return 0x03FFFFFF
    if word & 0x1F000000 == 0x10000000:  # adr, adrp
        return 0x60FFFFE0
    if word & 0x7E000000 == 0x34000000 or word & 0xFF000000 == 0x54000000:  # cbz, b.cond
        return 0x00FFFFE0
    if word & 0x7E000000 == 0x36000000:  # tbz
        return 0x0007FFE0
    return 0


class Code:
    """The main module of the game, copied to the PC. All addresses here are offsets from its start."""

    def __init__(self, data, code_size, build="", base=0):
        self.data, self.code_size, self.build, self.base = data, code_size & ~3, build, base
        self.words = np.frombuffer(data, "<u4", self.code_size // 4)
        self._calls = self._refs = self._strings = self._starts = None
        self.is_32_bit = BITS == 32
        if capstone:
            self.cs = arm32.make_disassembler() if self.is_32_bit else capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
            self.cs.detail = False

    def hooks(self):
        """Where cheats that are on have put a jump to their own code. The game never jumps out of its own."""
        if self.is_32_bit:
            return []
        where = np.nonzero((self.words & 0xFC000000) == 0x14000000)[0].astype(np.int64)
        distance = (self.words[where] & 0x3FFFFFF).astype(np.int64)
        target = where * 4 + np.where(distance & 0x2000000, distance - 0x4000000, distance) * 4
        return (where[(target < 0) | (target >= self.code_size)] * 4).tolist()

    @classmethod
    def from_game(cls, client, folder=None, progress=None, originals=None):
        """originals: {offset: bytes} of what cheats change, to have the game's own code even while they are on"""
        info = client.info
        if len(info.get("modules", [])) < 2:
            raise TalError(100)
        module = info["modules"][1]
        # the data that changes isn't needed, and some games have gigabytes of it
        start, size, code_size = module["start"], module["data_start"] - module["start"], module["code_end"] - module["start"]
        path = os.path.join(folder, info["build"] + ".bin") if folder and info["build"].strip("0") else None
        # what is on the disk is the original code, without patches and hooks
        if path and os.path.exists(path) and os.path.getsize(path) == size:
            with open(path, "rb") as f:
                code = cls(f.read(), code_size, info["build"], start)
            if not code.hooks():
                return code
        data = bytearray(client.read_direct(start, size, progress))
        for offset, original in (originals or {}).items():
            if 0 <= offset <= code_size - len(original):
                data[offset:offset + len(original)] = original
        data = bytes(data)
        code = cls(data, code_size, info["build"], start)
        if path and not client.missing and not code.hooks():
            os.makedirs(folder, exist_ok=True)
            with open(path + ".tmp", "wb") as f:
                f.write(data)
            os.replace(path + ".tmp", path)
        return code

    def word(self, offset):
        return int(self.words[offset >> 2]) if 0 <= offset < self.code_size else 0

    def disassemble(self, offset, count, data=None):
        """[(offset, word, mnemonic, operands)]. Branch targets are offsets too."""
        if capstone is None:
            raise RuntimeError("capstone isn't installed. Run: pip install capstone")
        data = data if data is not None else self.data[offset:min(offset + count * 4, self.code_size)]
        out = []
        for i in range(0, len(data) - 3, 4):
            raw = bytes(data[i:i + 4])
            word = int.from_bytes(raw, "little")
            found = next(self.cs.disasm_lite(raw, offset + i, 1), None)
            out.append((offset + i, word, found[2], found[3]) if found else (offset + i, word, ".word", "0x%08X" % word))
        return out

    # ---- references

    def calls(self):
        """All b and bl: (where, target), sorted by target."""
        if self._calls is None and self.is_32_bit:
            where, target = arm32.find_calls(self.words)
            order = np.argsort(target, kind="stable")
            self._calls = where[order], target[order]
        if self._calls is None:
            where = np.nonzero((self.words & 0x7C000000) == 0x14000000)[0].astype(np.int64)
            distance = (self.words[where] & 0x3FFFFFF).astype(np.int64)
            target = where * 4 + np.where(distance & 0x2000000, distance - 0x4000000, distance) * 4
            order = np.argsort(target, kind="stable")
            self._calls = where[order] * 4, target[order]
        return self._calls

    def references(self):
        """Data that code uses with adrp and then add, ldr or str: (where, target), sorted by target."""
        if self._refs is None and self.is_32_bit:
            self._refs = arm32.find_references(self.words, len(self.data) + 0x10000000)
        if self._refs is None:
            w = self.words
            at = np.nonzero((w & 0x9F000000) == 0x90000000)[0].astype(np.int64)
            word = w[at].astype(np.int64)
            pages = (word >> 5 & 0x7FFFF) << 2 | word >> 29 & 3
            page = (at * 4 & ~0xFFF) + np.where(pages & 0x100000, pages - 0x200000, pages) * 4096
            register, open_ = word & 31, np.ones(len(at), bool)
            where, target = [], []
            for step in range(1, 9):
                index = at + step
                ok = open_ & (index < len(w))
                following = np.zeros(len(at), np.int64)
                following[ok] = w[index[ok]]
                same = ok & ((following >> 5 & 31) == register)
                is_add = same & ((following & 0xFF800000) == 0x91000000)
                is_access = same & ((following & 0x3B000000) == 0x39000000)
                size = following >> 30 & 3
                size = np.where((following >> 26 & 1 == 1) & (size == 0) & (following >> 23 & 1 == 1), 4, size)
                immediate = (following >> 10 & 0xFFF) << np.where(is_access, size, 0)
                hit = is_add | is_access
                where.append(index[hit] * 4)
                target.append(page[hit] + immediate[hit])
                # the register has something else after this
                open_ &= ~(ok & ((following & 31) == register) & ~((following & 0x3B400000) == 0x39000000))
            where, target = np.concatenate(where), np.concatenate(target)
            order = np.argsort(target, kind="stable")
            self._refs = where[order], target[order]
        return self._refs

    def is_call(self, words):
        return (words >> 24 & 1 if self.is_32_bit else words >> 31) == 1

    def xrefs(self, offset, size=1):
        """[(where, kind)] of what calls, jumps to or uses this place."""
        out = []
        for (where, target), kind in ((self.calls(), "call"), (self.references(), "data")):
            a, b = np.searchsorted(target, [offset, offset + size])
            for at in where[a:b].tolist():
                out.append((at, kind if kind == "data" or self.is_call(self.word(at)) else "jump"))
        return sorted(out)

    def constant(self, value):
        """Where code puts a number of 32 bits into a register: [offset]"""
        if self.is_32_bit:
            return arm32.find_constant(self.words, value)
        value &= 0xFFFFFFFF
        w, low, high = self.words, value & 0xFFFF, value >> 16

        def find(base, part):
            at = np.nonzero((w & 0x7FFFFFE0) == base | part << 5)[0]
            return at, w[at] & 31
        if high == 0:
            return (find(0x52800000, low)[0] * 4).tolist()
        out = set((find(0x52A00000, high)[0] * 4).tolist()) if low == 0 else set()
        if high == 0xFFFF:
            out |= set((find(0x12800000, ~low & 0xFFFF)[0] * 4).tolist())
        seconds = {}
        at, register = find(0x72A00000, high)
        for a, r in zip(at.tolist(), register.tolist()):
            seconds.setdefault(r, []).append(a)
        at, register = find(0x52800000, low)
        for a, r in zip(at.tolist(), register.tolist()):
            out |= {max(a, b) * 4 for b in seconds.get(r, ()) if 0 < b - a <= 16}
        return sorted(out)

    def function_start(self, offset):
        """The likely start of the function around it."""
        if self._starts is None:
            where, target = self.calls()
            starts = target[self.is_call(self.words[where >> 2])]
            self._starts = np.unique(starts[(starts >= 0) & (starts < self.code_size)])
        i = np.searchsorted(self._starts, offset, "right") - 1
        best = int(self._starts[i]) if i >= 0 else 0
        # functions that are only called through pointers aren't in the list, but most start by making room on the stack
        for at in range(offset & ~3, max(best, offset - 0x8000), -4):
            word, before = self.word(at), self.word(at - 4)
            if self.is_32_bit:
                if arm32.is_start(word):
                    return at
                continue
            is_room = word & 0xFFC07FFF == 0xA9807BFD or word & 0xFF8003FF == 0xD10003FF or word & 0xFFE00C1F == 0xF8000C1E & 0xFFE00C1F
            if is_room and (before == 0xD65F03C0 or before & 0xFC000000 == 0x14000000 or before in (0, 0xD503201F)):
                return at
        return best

    def strings(self, text="", limit=2000):
        """[(offset, string)] with the text in it, from outside of the code."""
        if self._strings is None:
            self._strings = [(self.code_size + m.start(), m.group().decode("ascii")) for m in re.finditer(rb"[\x20-\x7E]{4,}(?=\0)", self.data[self.code_size:])]
        text = text.lower()
        out = []
        for offset, string in self._strings:
            if text in string.lower():
                out.append((offset, string))
                if len(out) == limit:
                    break
        return out

    def find(self, pattern, limit=1000):
        bytes_, masks = parse_pattern(pattern)
        # looks for the longest part without ?? first, that is fast
        runs = [(m.end() - m.start(), m.start()) for m in re.finditer(b"\xFF+", masks)]
        length, at = max(runs)
        fixed, out = bytes_[at:at + length], []
        i = self.data.find(fixed, at, self.code_size)
        while i >= 0 and len(out) < limit:
            start = i - at
            if start + len(bytes_) <= self.code_size and all(self.data[start + n] == bytes_[n] for n in range(len(bytes_)) if masks[n]):
                out.append(start)
            i = self.data.find(fixed, i + 1, self.code_size)
        return out

    def accesses(self, field_offset, size=4, stores=True, loads=False, kind=None):
        """Instructions that use [register, #field_offset], or a part around it. kind: 'f' or 'i' for only those registers."""
        out, part = [], 1 << 21  # in parts, or games with a lot of code need too much memory
        for i in range(0, len(self.words), part):
            out += [i * 4 + at for at in self._accesses(self.words[i:i + part].astype(np.int64), field_offset, size, stores, loads, kind)]
        return out

    @staticmethod
    def _accesses(w, field_offset, size, stores, loads, kind):
        if BITS == 32:
            return arm32.find_accesses(w, field_offset, size, stores, loads, kind)
        vector = (w >> 26 & 1) == 1
        size_bits, opc = w >> 30, w >> 22 & 3
        found = []

        def add(is_form, offset, access_size, is_store):
            ok = is_form & (offset < field_offset + size) & (offset + access_size > field_offset) & ((is_store & stores) | (~is_store & loads))
            if kind:
                ok &= vector == (kind == "f")
            # the stack isn't an object
            ok &= (w >> 5 & 31) != 31
            found.append(np.nonzero(ok)[0])
        plain = (w & 0x3A000000) == 0x38000000
        is_wide = vector & (opc >= 2) & (size_bits == 0)
        access_size = np.where(is_wide, 16, 1 << size_bits)
        is_store = np.where(vector, (opc & 1) == 0, opc == 0)
        no_prfm = ~((size_bits == 3) & (opc == 2) & ~vector)
        add(plain & no_prfm & ((w >> 24 & 1) == 1), (w >> 10 & 0xFFF) * access_size, access_size, is_store)
        nine = w >> 12 & 0x1FF
        nine = np.where(nine & 0x100, nine - 0x200, nine)
        add(plain & no_prfm & ((w >> 24 & 1) == 0) & ((w >> 21 & 1) == 0) & ((w >> 10 & 3) != 1), nine, access_size, is_store)
        pair = (w & 0x3A000000) == 0x28000000
        seven = w >> 15 & 0x7F
        seven = np.where(seven & 0x40, seven - 0x80, seven)
        pair_size = np.where(vector, 4 << size_bits, np.where(size_bits == 2, 8, 4))
        add(pair & ((w >> 23 & 3) != 1) & ~((size_bits == 3)), seven * pair_size, pair_size * 2, (w >> 22 & 1) == 0)
        return sorted(set((np.concatenate(found) * 4).tolist()))

    def signature(self, offset, longest=40):
        """The shortest pattern around the offset that is only there: (pattern, distance from its start to the offset)."""
        def make(word):
            mask = variable_mask(word)
            keep = sum(0xFF << i * 8 for i in range(4) if not mask >> i * 8 & 0xFF)
            return keep, " ".join("%02X" % (word >> i * 8 & 0xFF) if keep >> i * 8 & 0xFF else "??" for i in range(4))
        for before in (0, 2, 4, 8, 12):
            start = (offset >> 2) - before
            if start < 0:
                break
            tokens, candidates = [], None
            for count in range(min(longest, len(self.words) - start)):
                word = self.word((start + count) * 4)
                keep, text = make(word)
                tokens.append(text)
                if keep == 0 and candidates is None:
                    continue
                if candidates is None:
                    candidates = np.nonzero((self.words & np.uint32(keep)) == word & keep)[0] - count
                    candidates = candidates[candidates >= 0]
                else:
                    candidates = candidates[candidates + count < len(self.words)]
                    candidates = candidates[(self.words[candidates + count] & np.uint32(keep)) == word & keep]
                if count >= 3 and len(candidates) == 1 and count >= before:
                    return " ".join(tokens), offset - start * 4
        return None


def find_objects(client, address, back=0x4000):
    """Objects that the address may be a part of. Objects of C++ start with a pointer to constants of the game:
    [(start of the object, offset of the address in it, vtable)], the closest one first."""
    module = client.info["modules"][1]
    step = pointer_size()
    kind = "<u%d" % step
    start = (address - back) & -step
    data = np.frombuffer(client.read(start, (address & -step) - start + step), kind)
    low, high = module["code_end"], module["data_start"]
    hits = np.nonzero((data >= low) & (data < high) & (data % step == 0))[0]
    out = []
    pointers = {int(data[i]) for i in hits[-24:]}
    code = {}
    for pointer in pointers:
        # the functions in it are in the code
        first = np.frombuffer(client.read(pointer, 4 * step), kind)
        code[pointer] = int(np.count_nonzero((first >= module["start"]) & (first < module["code_end"])))
    for i in hits[::-1][:24]:
        at = start + int(i) * step
        out.append((at, address - at, int(data[i]), code[int(data[i])]))
    out.sort(key=lambda o: (o[3] == 0, o[1]))
    return [o[:3] for o in out]


def find_writers(client, code, address, size, candidates, seconds=1.5, progress=None, cancel=None, on_found=None):
    """Hooks the candidates in groups, and keeps those that really use the address. Returns traces with 'offset' in them."""
    group = max(1, min(client.trace_slots() - 1, 96))
    out, skipped = [], 0
    try:
        for i in range(0, len(candidates), group):
            if cancel and cancel():
                raise Cancelled()
            part, ids = candidates[i:i + group], []
            for n, offset in enumerate(part):
                access = decode_access(code.word(offset))
                try:
                    client.trace_on(n, client.main + offset, access[0], (address, address + size))
                    ids.append((n, offset))
                except TalError as error:
                    if error.code in (100, 101, 102, 104, 105):
                        raise
                    skipped += 1
            stop_at = time.monotonic() + seconds
            while time.monotonic() < stop_at and not (cancel and cancel()):
                time.sleep(0.05)
            records = client.traces(0, len(part)) if ids else []
            client.trace_off()
            for n, offset in ids:
                if records[n]["matched"]:
                    records[n]["offset"] = offset
                    out.append(records[n])
                    if on_found:
                        on_found(records[n])
            if progress:
                progress(min(1, (i + group) / len(candidates)))
    finally:
        try:
            client.trace_off()
        except (TalError, OSError):
            pass
    return out, skipped


# ---------------------------------------------------------------- caves

@dataclass
class Cave:
    words: list
    relocs: list        # (index, kind, offset in the main module)
    values: list        # (index of the word, name of the value)


BRANCHES = {"b", "bl", "cbz", "cbnz", "tbz", "tbnz"}


def is_branch(name):
    return bool(arm32.BRANCH.fullmatch(name)) if BITS == 32 else name in BRANCHES or name.startswith("b.")


def build_cave(text, value_types, bits=None):
    """Assembles code that a hook jumps to. Besides instructions and labels it can have:
        original            the instruction that the hook replaced
        return              goes back to behind the hook. it's also added at the end
        ldr w8, {Name}      loads a value that can be changed (w, x, s or d register)
        b main+0x1234       and bl, to a place in the game
    In 32-bit games it's like in tnx2_arm32.
    """
    if (bits or BITS) == 32:
        return Cave(*arm32.build_cave(text, value_types, SIZES))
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
        lines.append((number, index, line))
        index += 3 if line.lower() == "original" else 1
    if not lines or lines[-1][2].lower() not in ("return", "ret"):
        lines.append((0, index, "return"))
        index += 1
    # the values come after the code, and those of 8 bytes start at a multiple of 8
    used = []
    for _, _, line in lines:
        for name in re.findall(r"\{([^}]+)\}", line):
            if name not in value_types:
                raise ValueError("There is no value called %s" % name)
            if name not in used:
                used.append(name)
    places = {}
    for name in sorted(used, key=lambda n: -SIZES[value_types[n]]):
        wide = SIZES[value_types[name]] == 8
        index += index & 1 if wide else 0
        places[name] = index
        index += 2 if wide else 1
    words, relocs = [0xD503201F] * index, []
    for number, at, line in lines:
        lower = line.lower()
        try:
            if lower == "original":
                relocs.append((at, 1, 0))
            elif lower == "return":
                words[at] = 0x14000000
                relocs.append((at, 2, 0))
            elif m := re.fullmatch(r"(b|bl)\s+main\s*\+\s*(0x[0-9a-f]+)", lower):
                words[at] = 0x94000000 if m.group(1) == "bl" else 0x14000000
                relocs.append((at, 0, int(m.group(2), 16)))
            elif m := re.fullmatch(r"ldr\s+([wxsd])(\d+)\s*,\s*\{([^}]+)\}", line, re.I):
                kind, name = m.group(1).lower(), m.group(3)
                if (kind in "xd") != (SIZES[value_types[name]] == 8):
                    raise ValueError("%s has %d bytes, so it needs a%s register" % (name, SIZES[value_types[name]], "n x or d" if SIZES[value_types[name]] == 8 else " w or s"))
                opcode = {"w": 0x18000000, "x": 0x58000000, "s": 0x1C000000, "d": 0x5C000000}[kind]
                words[at] = opcode | (places[name] - at & 0x7FFFF) << 5 | int(m.group(2))
            else:
                parts = line.split(None, 1)
                if (parts[0].lower() in BRANCHES or parts[0].lower().startswith("b.")) and len(parts) == 2:
                    label = parts[1].split(",")[-1].strip()
                    if label == "return":
                        raise ValueError("Put 'return' in a line of its own, and jump to a label before it")
                    if label not in labels:
                        raise ValueError("There is no label %s" % label)
                    line = line[:line.rindex(label)] + "#0x%x" % (labels[label] * 4 + 0x100000)
                encoded = assemble(line, at * 4 + 0x100000)
                if len(encoded) != 1:
                    raise ValueError("needs more than one instruction")
                words[at] = encoded[0]
        except ValueError as error:
            raise ValueError("Line %d: %s" % (number, error)) from None
    return Cave(words, relocs, [(places[name], name) for name in used])


# ---------------------------------------------------------------- trainers

@dataclass
class Value:
    name: str
    type: str = "s32"
    default: float = 0
    min: float = 0
    max: float = 0
    names: str = ""  # to choose from in the menu, like 1:Super;2:Fire. empty for any number

    @property
    def choices(self):
        """{name: number}"""
        return {name: number for number, name in parse_names(self.type, self.names)}


SAVE_NOTE = "CHANGES YOUR SAVE FOREVER"  # the plugin finds it in notes, asks before, and shows it in another color


@dataclass
class Cheat:
    name: str = "New Cheat"
    group: str = ""
    note: str = ""
    parent: int = -1
    values: list = field(default_factory=list)
    actions: list = field(default_factory=list)
    # {"kind": "patch", "offset", "pattern", "delta", "off": hex, "on": hex, "asm"}
    # {"kind": "cave", "offset", "pattern", "delta", "original", "asm"}
    # {"kind": "freeze" or "once", "base", "offsets", "type", "value": text or "@Name"}

    @property
    def changes_save(self):
        return self.note.startswith(SAVE_NOTE)

    @changes_save.setter
    def changes_save(self, on):
        rest = self.note[len(SAVE_NOTE):].lstrip(". ") if self.changes_save else self.note
        self.note = (SAVE_NOTE + ". " + rest).strip(". ") if on else rest

    @property
    def short_note(self):
        """Without what the menu shows in another way. Like ReadNote in the plugin."""
        note = self.note[len(SAVE_NOTE):].lstrip(". ") if self.changes_save else self.note
        for value in self.values:
            for number, name in parse_names(value.type, value.names)[:1]:
                at = re.search(r"(^| )" + re.escape("%s %s" % (format_value(value.type, number), name)), note)
                if at:
                    note = note[:at.start()] + " " + (note[at.start():].split(". ", 1) + [""])[1]
        return note.strip()


def parse_names(type_, text):
    """[(number, name)] of 1:Super;2:Fire"""
    out = []
    for part in filter(None, (p.strip() for p in str(text).split(";"))):
        number, colon, name = part.partition(":")
        if not colon or not name.strip():
            raise ValueError("Names are like 1:Super;2:Fire")
        out.append((parse_value(type_, number.strip()), name.strip()))
    return out


def cheat_file_name(title, build):
    """The console finds the file of a game by the build ID at the end, without opening the others. Like Files_GetName in the plugin."""
    name = re.sub(r'[\x00-\x1f\\/:*?"<>|]', "", str(title)).encode()[:100].decode("utf-8", "ignore").strip(" .")
    return "%s_%s.tnx" % (name or "Cheats", build.upper())


def tidy_cheat_files(folder):
    """Gives .tnx files with another name theirs. If there are several for one version, the newest stays, and the others get .bak at the end."""
    files = {}
    for name in sorted(os.listdir(folder)):
        path = os.path.join(folder, name)
        if not name.lower().endswith(".tnx") or not os.path.isfile(path):
            continue
        match = re.search(r"_([0-9A-F]{16})\.tnx$", name, re.I)
        right = name
        if not match:
            try:
                with open(path, encoding="utf-8", errors="replace") as f:
                    head = dict(line.rstrip("\r\n").split("=", 1) for line in f.read(1024).split("[cheat]")[0].splitlines() if "=" in line)
            except OSError:
                continue
            match = re.fullmatch(r"([0-9A-F]{16})", head.get("build", ""), re.I)
            if not match:
                continue
            right = cheat_file_name(head.get("title", ""), match[1])
        files.setdefault(match[1].upper(), []).append((os.path.getmtime(path), path, os.path.join(folder, right)))
    for found in files.values():
        found.sort()
        try:
            for _, path, _ in found[:-1]:
                os.replace(path, path + ".bak")
            if found[-1][1] != found[-1][2]:
                os.replace(found[-1][1], found[-1][2])
        except OSError:
            pass  # another program has it open


@dataclass
class Trainer:
    title: str = ""
    author: str = ""
    build: str = ""
    program: str = ""
    cheats: list = field(default_factory=list)
    version: str = ""  # of the game, like 1.8.0. only for people
    bits: int = 0      # 32 or 64. 0 before the first hook or patch

    @property
    def file_name(self):
        return cheat_file_name(self.title, self.build)

    # ---- the project, with everything that is needed to edit it

    def to_json(self):
        return json.dumps(self, default=lambda o: o.__dict__, indent=1)

    @classmethod
    def from_json(cls, text):
        data = json.loads(text)
        trainer = cls(**{k: data[k] for k in ("title", "author", "build", "program")}, version=data.get("version", ""), bits=data.get("bits", 64 if data["cheats"] else 0))
        for c in data["cheats"]:
            values = [Value(**v) for v in c.pop("values")]
            trainer.cheats.append(Cheat(values=values, **c))
        return trainer

    # ---- the file for the console

    def to_tnx(self):
        def clean(text):
            return re.sub(r"[\r\n]+", " ", str(text)).strip()

        def number(v):
            return repr(float(v)) if isinstance(v, float) and v != int(v) else str(int(v))

        def site(action):
            text = "%X" % action["offset"]
            return "%s|%s|%s" % (text, action["pattern"], signed_hex(action["delta"])) if action.get("pattern") else text
        lines = ["# TalNX2 trainer", "tnx=1", "title=" + clean(self.title), "author=" + clean(self.author), "game=" + self.program, "build=" + self.build]
        if self.version:
            lines.append("version=" + clean(self.version))
        for i, cheat in enumerate(self.cheats):
            if cheat.parent >= i:
                raise ValueError("%s: the cheat above it has to come first" % cheat.name)
            lines += ["", "[cheat]", "name=" + clean(cheat.name)]
            if cheat.group:
                lines.append("group=" + clean(cheat.group))
            if cheat.note:
                lines.append("note=" + clean(cheat.note))
            if cheat.parent >= 0:
                lines.append("parent=%d" % cheat.parent)
            names = [v.name for v in cheat.values]
            if len(set(names)) != len(names):
                raise ValueError("%s: two values have the same name" % cheat.name)
            for v in cheat.values:
                if ";" in v.name:
                    raise ValueError("%s: a value's name can't have a ;" % cheat.name)
                lines.append("value=%s;%s;%s;%s;%s" % (clean(v.name), v.type, number(v.default), number(v.min), number(v.max)))
                if v.names:
                    lines.append("names=" + ";".join("%s:%s" % (number(n), clean(name)) for n, name in parse_names(v.type, v.names)))
            types = {v.name: v.type for v in cheat.values}
            for action in cheat.actions:
                try:
                    if action["kind"] == "patch":
                        lines.append("patch=%s;%s;%s" % (site(action), action["off"], action["on"]))
                    elif action["kind"] == "cave":
                        cave = build_cave(action["asm"], types, self.bits)
                        lines.append("cave=%s;%08X;%s;%s;%s" % (site(action), action["original"], struct.pack("<%dI" % len(cave.words), *cave.words).hex().upper(),
                                     ",".join("%X:%X:%X" % r for r in cave.relocs), ",".join("%X:%X" % (w, names.index(n)) for w, n in cave.values)))
                    else:
                        value = action["value"]
                        if value.startswith("@"):
                            if value[1:] not in names:
                                raise ValueError("There is no value called %s" % value[1:])
                            if types[value[1:]] != action["type"]:
                                raise ValueError("%s has another type than the address" % value[1:])
                            value = "@%X" % names.index(value[1:])
                        lines.append("%s=%X;%s;%s;%s" % (action["kind"], action["base"], ",".join(signed_hex(o) for o in action["offsets"]), action["type"], value))
                except ValueError as error:
                    raise ValueError("%s: %s" % (cheat.name, error)) from None
        return "\n".join(lines) + "\n"

    # ---- cheat codes in atmosphère's format

    def to_atmosphere(self):
        """(text, names of the cheats that can't be written as codes)"""
        out, skipped = [], []
        for cheat in self.cheats:
            codes = []
            try:
                for action in cheat.actions:
                    codes += self._codes(action, cheat)
            except ValueError:
                skipped.append(cheat.name)
                continue
            if codes:
                name = (self.cheats[cheat.parent].name + " - " if cheat.parent >= 0 else "") + cheat.name
                out.append("[%s]\n%s\n" % (name.replace("]", ")"), "\n".join(codes)))
        return "\n".join(out), skipped

    @staticmethod
    def _codes(action, cheat):
        if action["kind"] == "patch":
            data = bytes.fromhex(action["on"])
            return [
                "0400%04X %08X %08X" % (action["offset"] + i >> 32 & 0xFF, action["offset"] + i & 0xFFFFFFFF, int.from_bytes(data[i:i + 4], "little"))
                for i in range(0, len(data), 4)]
        if action["kind"] != "freeze":
            raise ValueError("only patches and pointers")
        size = SIZES[action["type"]]
        value = action["value"]
        if value.startswith("@"):
            value = next(v.default for v in cheat.values if v.name == value[1:])
        else:
            value = parse_value(action["type"], value)
        bits = pack_value(action["type"], value)
        if any(o < 0 for o in action["offsets"]):
            raise ValueError("negative offset")
        if not action["offsets"]:
            words = "%08X %08X" % (bits >> 32, bits & 0xFFFFFFFF) if size == 8 else "%08X" % bits
            return ["0%d00%04X %08X %s" % (size, action["base"] >> 32 & 0xFF, action["base"] & 0xFFFFFFFF, words)]
        codes = ["580F%04X %08X" % (action["base"] >> 32 & 0xFF, action["base"] & 0xFFFFFFFF)]
        codes += ["580F1%03X %08X" % (o >> 32 & 0xFF, o & 0xFFFFFFFF) for o in action["offsets"][:-1]]
        codes.append("780F0000 %08X" % action["offsets"][-1])
        codes.append("6%d0F0000 %08X %08X" % (size, bits >> 32, bits & 0xFFFFFFFF))
        return codes


def signed_hex(value):
    return "-%X" % -value if value < 0 else "%X" % value
