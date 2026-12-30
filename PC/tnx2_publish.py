"""Everything to share a trainer: the .tnx, an archive with it, and the text for a post in GBAtemp."""
import os
import re
import shutil
import subprocess
import zipfile

import tnx2_core as core

UPLOAD_URL = "https://github.com/Talixme/TalNX2/upload/main/Cheats"  # others make a pull request with it


def make_post(trainer, extra=()):
    """(title, message). BBCode, in English like the forum."""
    cheats = trainer.cheats
    title = "[Switch 2] %s TID %s VER %s BID %s" % (trainer.title, trainer.program or "TITLE_ID", trainer.version or "VERSION", trainer.build)
    out = ["[B]%d cheat%s for %s, made by me. Offline only.[/B]" % (len(cheats), "" if len(cheats) == 1 else "s", trainer.title), "",
           "[B]Title ID:[/B] %s  |  [B]Version:[/B] %s  |  [B]Build ID:[/B] %s" % (trainer.program or "TITLE_ID", trainer.version or "VERSION", trainer.build), "",
           "They need TalNX2 %s or later, my free plugin for kaiHEN, and nx2-imgui 0.11.0 or later. They are not Atmosph\u00e8re codes." % core.VERSION, ""]

    def is_permanent(cheat):
        while not cheat.changes_save and cheat.parent >= 0:
            cheat = cheats[cheat.parent]
        return cheat.changes_save

    def add_groups(chosen):
        groups = {}
        for cheat in chosen:
            top = cheat
            while top.parent >= 0:
                top = cheats[top.parent]
            groups.setdefault(top.group or "Cheats", []).append(cheat.name)
        out.extend("[B]%s:[/B] %s" % (group, ", ".join(names)) for group, names in groups.items())
        out.append("")
    permanent = [c for c in cheats if is_permanent(c)]
    if len(permanent) < len(cheats):
        add_groups([c for c in cheats if not is_permanent(c)])
    if permanent:
        out.append("[B]These change your save forever:[/B]")
        add_groups(permanent)
    steps = (["Back up your save"] if permanent else []) + [
        "Install TalNX2: https://github.com/Talixme/TalNX2",
        "Open its menu in the game. It gets the cheats from GitHub by itself, or copy the .tnx file to /talnx2/cheats on the SD card",
        "Turn on what you want"]
    out += ["[B]How to use[/B]"] + ["%d. %s" % (i, step) for i, step in enumerate(steps, 1)] + [""]
    notes = ["- %s: %s" % (c.name, c.short_note.rstrip(".")) for c in cheats if c.short_note]
    if notes:
        out += ["[B]Good to know[/B]"] + notes + [""]
    if extra:
        out += ["Also in the archive: %s" % ", ".join(extra), ""]
    out.append("Only for the build ID in the title. Don't play online with cheats on.")
    return title, "\n".join(out)


def find_rar():
    for name in ("ProgramFiles", "ProgramFiles(x86)"):
        path = os.path.join(os.environ.get(name, ""), "WinRAR", "Rar.exe")
        if os.path.isfile(path):
            return path
    return shutil.which("rar")


def folder_of(trainer, target):
    return os.path.join(target, trainer.file_name[:-4].strip("_ "))


def publish(trainer, cheats, target):
    """Writes the files into a folder of their own in target. (folder, post title, message, what is missing)"""
    if not trainer.cheats or not trainer.title or not re.fullmatch("[0-9A-Fa-f]{16}", trainer.build):
        raise ValueError("The trainer needs cheats, a title and the build ID of its game first")
    text, name = trainer.to_tnx(), trainer.file_name
    # lists of items and so on, which are called like the game
    extra = [f for f in sorted(os.listdir(cheats)) if f.lower().endswith(".txt") and f.startswith(trainer.title + " ")] if os.path.isdir(cheats) else []
    title, message = make_post(trainer, extra)
    folder = folder_of(trainer, target)
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, name), "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    for file in extra:
        shutil.copy2(os.path.join(cheats, file), folder)
    with open(os.path.join(folder, "Post.txt"), "w", encoding="utf-8") as f:
        f.write(title + "\n\n" + message + "\n")
    rar, archive = find_rar(), os.path.join(folder, name[:-4])
    for ending in (".rar", ".zip"):
        if os.path.exists(archive + ending):
            os.remove(archive + ending)
    options = {"creationflags": subprocess.CREATE_NO_WINDOW} if os.name == "nt" else {}
    if not rar or subprocess.run([rar, "a", "-ep", "-idq", archive + ".rar", *(os.path.join(folder, f) for f in (name, *extra))], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, **options).returncode:
        with zipfile.ZipFile(archive + ".zip", "w", zipfile.ZIP_DEFLATED) as z:
            for file in (name, *extra):
                z.write(os.path.join(folder, file), file)
    missing = [what for what, there in (("the version of the game", trainer.version), ("the title ID", trainer.program)) if not there]
    return folder, title, message, missing
