"""From GitHub: finds the newest release, checks it, and puts its files here. Gets new cheat files too."""
import hashlib
import http.client
import io
import json
import os
import re
import shutil
import urllib.parse
import urllib.request
import zipfile

import tnx2_core as core

RELEASE_URL = "https://api.github.com/repos/Talixme/TalNX2/releases/latest"
FILE_URL = "https://github.com/Talixme/TalNX2/releases/download/"
FOLDERS = ("PC/", "SD/")  # of the .zip. cheats and what else is in this folder stay as they are
PLUGIN = "SD/kaihen/plugins/talnx2/talnx2.nso"
MAX_SIZE = 50_000_000
CHEATS_URL = "https://api.github.com/repos/Talixme/TalNX2/git/trees/main:Cheats"
CHEAT_URL = "https://raw.githubusercontent.com/Talixme/TalNX2/main/Cheats/"


def _load(url, size, report=None):
    request = urllib.request.Request(url, headers={"User-Agent": "TalNX2/" + core.VERSION})
    data = bytearray()
    try:
        with urllib.request.urlopen(request, timeout=20) as answer:
            while part := answer.read(0x10000):
                data += part
                if len(data) > size:
                    raise ValueError("GitHub sent more than it should")
                if report:
                    report(len(data) / size)
    except http.client.HTTPException as error:
        raise OSError("the connection ended too early") from error
    return bytes(data)


def find():
    """The newest release: its version, and the .zip."""
    try:
        release = json.loads(_load(RELEASE_URL, 1_000_000))
        version = release["tag_name"].removeprefix("v")
        name = "TalNX2-%s.zip" % version
        asset = next((a for a in release["assets"] if a["name"] == name), None)
        found = {"version": version, "is_new": core.parse_version(version) > core.parse_version(core.VERSION)}
        if asset:
            found.update(url=asset["browser_download_url"], size=int(asset["size"]), digest=asset.get("digest") or "")
        return found
    except OSError as error:
        raise RuntimeError("Can't look for a new version on GitHub: %s" % getattr(error, "reason", error)) from None
    except (KeyError, TypeError, ValueError):
        raise RuntimeError("GitHub sent an answer that isn't valid") from None


def read_zip(data, version):
    """The files that belong into this folder, by their path. Nothing is written if one isn't right."""
    files, top = {}, "TalNX2-%s/" % version
    try:
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            if sum(i.file_size for i in z.infolist()) > MAX_SIZE:
                raise ValueError("The new version is too large")
            for info in z.infolist():
                name = info.filename.removeprefix(top)
                if info.is_dir() or not name.startswith(FOLDERS):
                    continue
                if any(part in ("", ".", "..") for part in name.split("/")) or any(c in name for c in '\\:*?"<>|'):
                    raise ValueError("The new version has a file with a wrong name")
                files[name] = z.read(info)
    except zipfile.BadZipFile:
        raise ValueError("The new version didn't arrive as it is on GitHub. Try again") from None
    for name in ("PC/TalNX2.py", "PC/tnx2_core.py", "PC/tnx2_mcp.py", PLUGIN):
        if name not in files:
            raise ValueError("The new version has no %s" % name)
    for name, text in files.items():
        if name.endswith(".py"):
            try:
                compile(text, name, "exec")
            except (SyntaxError, ValueError):
                raise ValueError("The new version needs a newer Python") from None
    if files[PLUGIN][:4] != b"NSO0":
        raise ValueError("The plugin in the new version isn't valid")
    return files


def install(files, folder):
    """Puts them into the folder. The ones before go into Old/<their version>. Returns if other Python packages are needed."""
    changed = {}
    for name, data in files.items():
        path = os.path.join(folder, *name.split("/"))
        try:
            with open(path, "rb") as f:
                if f.read() == data:
                    continue
        except FileNotFoundError:
            pass
        changed[name] = path
    old, done = os.path.join(folder, "Old", core.VERSION), []
    try:
        for name, path in changed.items():
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path + ".new", "wb") as f:
                f.write(files[name])
        for name, path in changed.items():
            kept = os.path.join(old, *name.split("/"))
            if os.path.exists(path):
                os.makedirs(os.path.dirname(kept), exist_ok=True)
                shutil.copy2(path, kept)
            else:
                kept = None
            os.replace(path + ".new", path)
            done.append((path, kept))
    except OSError as error:
        # half of a new version doesn't start
        for path, kept in done:
            if kept:
                shutil.copy2(kept, path)
            else:
                os.remove(path)
        raise RuntimeError("Can't write the new version: %s. Everything is as it was" % error) from None
    finally:
        for path in changed.values():
            if os.path.exists(path + ".new"):
                os.remove(path + ".new")
    return "PC/requirements.txt" in changed


def update(found, folder, report=None):
    if not found.get("url", "").startswith(FILE_URL) or not 0 < found["size"] < MAX_SIZE:
        raise RuntimeError("This release has no TalNX2-%s.zip" % found["version"])
    try:
        data = _load(found["url"], found["size"], report)
    except OSError as error:
        raise RuntimeError("Can't get the new version from GitHub: %s" % getattr(error, "reason", error)) from None
    kind, _, digest = found["digest"].partition(":")
    if len(data) != found["size"] or kind == "sha256" and hashlib.sha256(data).hexdigest() != digest:
        raise RuntimeError("The new version didn't arrive as it is on GitHub. Try again")
    return install(read_zip(data, found["version"]), folder)


# ================================================================ cheats

def git_hash(data):
    """The name that git gives to a file."""
    return hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest()


def find_cheats(folder, known):
    """The files on GitHub that are new, or newer than the ones here. Files that were changed here, or that never came from GitHub, stay as they are.
    known: Name and hash of what came from GitHub. It gets the ones that are the same too"""
    try:
        tree = json.loads(_load(CHEATS_URL, 5_000_000))["tree"]
        online = {str(f["path"]): str(f["sha"]) for f in tree if f["type"] == "blob"}
    except OSError as error:
        raise RuntimeError("Can't look for cheats on GitHub: %s" % getattr(error, "reason", error)) from None
    except (KeyError, TypeError, ValueError):
        raise RuntimeError("GitHub sent an answer that isn't valid") from None
    here = {}  # by build ID, they can have another name
    for name in os.listdir(folder) if os.path.isdir(folder) else ():
        if match := re.search(r"_([0-9A-F]{16})\.tnx$", name, re.I):
            here[match[1].upper()] = name
    found = []
    for name, sha in sorted(online.items()):
        match = re.fullmatch(r"[^\\/:*?\"<>|\x00-\x1f.][^\\/:*?\"<>|\x00-\x1f]{0,180}_([0-9A-F]{16})\.tnx", name, re.I)
        if not match or not re.fullmatch(r"[0-9a-f]{40}", sha):
            continue
        mine = here.get(match[1].upper())
        if mine:
            with open(os.path.join(folder, mine), "rb") as f:
                data = f.read()
            hashes = git_hash(data), git_hash(data.replace(b"\r\n", b"\n"))
            if sha in hashes:
                known[mine] = sha
                continue
            if known.get(mine) not in hashes:
                continue
        found.append({"name": name, "hash": sha, "replaces": mine})
    return found


def get_cheats(found, folder, known, report=None):
    """Loads them into the folder. Nothing is written before all of them are here."""
    files = []
    for i, entry in enumerate(found):
        try:
            data = _load(CHEAT_URL + urllib.parse.quote(entry["name"]), 1_000_000)
        except OSError as error:
            raise RuntimeError("Can't get the cheats from GitHub: %s" % getattr(error, "reason", error)) from None
        if git_hash(data) != entry["hash"]:
            raise RuntimeError("GitHub still changes %s. Try again in 5 minutes" % entry["name"])
        files.append(data)
        if report:
            report((i + 1) / len(found))
    os.makedirs(folder, exist_ok=True)
    for entry, data in zip(found, files):
        path = os.path.join(folder, entry["name"])
        with open(path + ".new", "wb") as f:
            f.write(data)
        os.replace(path + ".new", path)
        mine = entry["replaces"]
        if mine and mine.lower() != entry["name"].lower():
            os.remove(os.path.join(folder, mine))
            known.pop(mine, None)
        known[entry["name"]] = entry["hash"]
