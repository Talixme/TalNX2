"""TalNX2: search, edit and hook Switch 2 games from the PC, and build trainers for the console. Needs talnx2.nso (kaiHEN)."""
import json
import os
import queue
import re
import sys
import threading
import time
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

try:
    import numpy as np
    import tnx2_mcp as mcp
    import tnx2_core as core
    import tnx2_promo as promo
    import tnx2_publish as publish
    import tnx2_update as update
    import tnx2_port as port
    from tnx2_core import Cancelled, Cheat, Client, Code, ConsoleSearch, Search, TalError, Trainer, Value
except ImportError as error:
    root = tk.Tk()
    root.withdraw()
    messagebox.showerror("TalNX2", "%s\n\nRun this first:\npip install numpy capstone keystone-engine" % error)
    sys.exit(1)

HERE = os.path.dirname(os.path.abspath(sys.argv[0]))
CHEATS = os.path.join(os.path.dirname(HERE), "Cheats")
SETTINGS = os.path.join(HERE, "talnx2_settings.json")
CACHE = os.path.join(HERE, "code_cache")
BG, PANEL, FIELD, TEXT, DIM, ACCENT, GOOD, BAD, WARN = "#16181d", "#1e2128", "#282c35", "#e6e8ec", "#8d95a5", "#3b82d6", "#6ed282", "#ff8270", "#f0be5a"
MONO = ("Consolas" if os.name == "nt" else "DejaVu Sans Mono", 10)
FONT = ("Segoe UI" if os.name == "nt" else "DejaVu Sans", 10)
TYPE_NAMES = {"u8": "1 byte", "s8": "1 byte (signed)", "u16": "2 bytes", "s16": "2 bytes (signed)", "u32": "4 bytes", "s32": "4 bytes (signed)",
              "u64": "8 bytes", "s64": "8 bytes (signed)", "f32": "float", "f64": "double"}
TYPE_OF = {v: k for k, v in TYPE_NAMES.items()}
SHOWN = 500


def style():
    s = ttk.Style()
    s.theme_use("clam")
    s.configure(".", background=BG, foreground=TEXT, fieldbackground=FIELD, bordercolor=PANEL, lightcolor=PANEL, darkcolor=PANEL, font=FONT, troughcolor=PANEL, insertcolor=TEXT)
    s.configure("TButton", background=FIELD, padding=(10, 4), borderwidth=0, width=0)
    s.configure("TScrollbar", background="#3a404c", troughcolor=PANEL, bordercolor=PANEL, arrowcolor=DIM, borderwidth=0)
    s.map("TScrollbar", background=[("disabled", PANEL), ("active", "#4a5160")])
    s.map("TButton", background=[("disabled", PANEL), ("active", "#353a46")], foreground=[("disabled", DIM)])
    s.configure("Main.TButton", background=ACCENT)
    s.map("Main.TButton", background=[("disabled", PANEL), ("active", "#5596e0")])
    s.configure("TNotebook", background=BG, borderwidth=0)
    s.configure("TNotebook.Tab", background=PANEL, foreground=DIM, padding=(16, 6), borderwidth=0)
    s.map("TNotebook.Tab", background=[("selected", FIELD)], foreground=[("selected", TEXT)])
    s.configure("Treeview", background=PANEL, fieldbackground=PANEL, foreground=TEXT, rowheight=23, borderwidth=0)
    s.map("Treeview", background=[("selected", "#2f5f99")], foreground=[("selected", "white")])
    s.configure("Treeview.Heading", background=FIELD, foreground=DIM, borderwidth=0, padding=3)
    s.map("Treeview.Heading", background=[("active", FIELD)])
    s.map("TCombobox", fieldbackground=[("readonly", FIELD)], foreground=[("readonly", TEXT)])
    s.configure("TCombobox", background=FIELD, arrowcolor=TEXT)
    s.map("TCheckbutton", background=[("active", BG)])
    s.configure("Dim.TLabel", foreground=DIM)
    s.configure("Title.TLabel", font=(FONT[0], 11, "bold"))
    s.configure("Horizontal.TProgressbar", background=ACCENT, borderwidth=0)


def make_tree(parent, columns, height=10, mono=False, tree=False, mode="browse"):
    """columns: [(id, title, width)]"""
    frame = ttk.Frame(parent)
    view = ttk.Treeview(frame, columns=[c[0] for c in columns], show="tree headings" if tree else "headings", height=height, selectmode=mode)
    for i, (id_, title, width) in enumerate(columns):
        view.heading(id_, text=title, anchor="w")
        view.column(id_, width=width, stretch=i == len(columns) - 1, anchor="w")
    if mono:
        ttk.Style().configure("Mono.Treeview", font=MONO, rowheight=21)
        view.configure(style="Mono.Treeview")
    bar = ttk.Scrollbar(frame, command=view.yview)
    view.configure(yscrollcommand=bar.set)
    bar.pack(side="right", fill="y")
    view.pack(side="left", fill="both", expand=True)
    return frame, view


def make_text(parent, **options):
    return tk.Text(parent, bg=PANEL, fg=TEXT, insertbackground=TEXT, font=MONO, relief="flat", padx=8, pady=6, selectbackground="#2f5f99", **options)


def make_menu(parent, items):
    menu = tk.Menu(parent, tearoff=0, bg=FIELD, fg=TEXT, activebackground=ACCENT, font=FONT, borderwidth=0)
    for item in items:
        if item is None:
            menu.add_separator()
        else:
            menu.add_command(label=item[0], command=item[1])
    return menu


def bind_menu(view, items):
    menu = make_menu(view, items)

    def show(event):
        row = view.identify_row(event.y)
        if row and row not in view.selection():
            view.selection_set(row)
            view.focus(row)
        menu.tk_popup(event.x_root, event.y_root)
    view.bind("<Button-3>", show)


class Dialog(tk.Toplevel):
    """Fields one below the other. fields: [(key, label, default, options or None)]. .result is a dict, or None."""

    def __init__(self, parent, title, fields, hint=None, button="OK", check=None):
        super().__init__(parent, bg=BG, padx=16, pady=14)
        self.title(title)
        self.transient(parent)
        self.resizable(False, False)
        self.result, self.vars, self.check = None, {}, check
        if hint:
            ttk.Label(self, text=hint, style="Dim.TLabel", wraplength=460, justify="left").grid(row=0, column=0, columnspan=2, sticky="w", pady=(0, 10))
        first = None
        for i, (key, label, default, options) in enumerate(fields, 1):
            ttk.Label(self, text=label).grid(row=i, column=0, sticky="w", padx=(0, 12), pady=3)
            var = self.vars[key] = tk.StringVar(value=default)
            entry = ttk.Combobox(self, textvariable=var, values=options, state="readonly", width=38) if options else ttk.Entry(self, textvariable=var, width=40)
            entry.grid(row=i, column=1, sticky="we", pady=3)
            first = first or entry
            if not options:
                entry.bind("<FocusIn>", lambda e: e.widget.select_range(0, "end"))
        self.error = ttk.Label(self, foreground=BAD, wraplength=460)
        self.error.grid(row=98, column=0, columnspan=2, sticky="w")
        row = ttk.Frame(self)
        row.grid(row=99, column=0, columnspan=2, sticky="e", pady=(12, 0))
        ttk.Button(row, text="Cancel", command=self.destroy).pack(side="left", padx=6)
        ttk.Button(row, text=button, style="Main.TButton", command=self.accept).pack(side="left")
        self.bind("<Return>", lambda e: self.accept())
        self.bind("<Escape>", lambda e: self.destroy())
        self.geometry("+%d+%d" % (parent.winfo_rootx() + 160, parent.winfo_rooty() + 120))
        if first:
            first.focus_set()
        self.grab_set()
        self.wait_window()

    def accept(self):
        result = {k: v.get().strip() for k, v in self.vars.items()}
        try:
            self.result = self.check(result) if self.check else result
        except (ValueError, TalError) as error:
            self.error.config(text=str(error))
            return
        self.destroy()


class App(tk.Tk):
    VERSION = core.VERSION
    problem = None  # the last thing that didn't work, for tools

    def __init__(self):
        super().__init__()
        style()
        self.title("TalNX2 %s - Switch 2 Cheat Tool" % self.VERSION)
        self.configure(bg=BG)
        self.geometry("1240x820")
        self.minsize(1160, 640)
        self.client = self.code = None
        self.pid = 0
        self.jobs = queue.Queue()     # what background threads want the window to do
        self.last_host, self.helper_tried = None, 0  # the console that it stays connected to, and a process
        self.is_busy = self.wants_cancel = False
        self.settings = {}
        cheats = os.path.join(os.path.dirname(HERE), "Cheats")
        if os.path.isdir(cheats):
            core.tidy_cheat_files(cheats)
        try:
            with open(SETTINGS, encoding="utf-8") as f:
                self.settings = json.load(f)
        except (OSError, ValueError):
            pass
        self.make_top()
        self.make_bottom()
        self.tabs = ttk.Notebook(self)
        self.tabs.pack(fill="both", expand=True, padx=10, pady=(4, 0))
        self.search = SearchTab(self)
        self.memory = MemoryTab(self)
        self.asm = CodeTab(self)
        self.debugger = DebugTab(self)
        self.pointers = PointerTab(self)
        self.trainer = TrainerTab(self)
        for tab, name in ((self.search, "Search"), (self.memory, "Memory"), (self.asm, "Code"), (self.debugger, "Debugger"), (self.pointers, "Pointers"), (self.trainer, "Trainer")):
            self.tabs.add(tab, text=name)
        self.protocol("WM_DELETE_WINDOW", self.quit_app)
        self.after(30, self.run_queue)
        threading.Thread(target=self.refresh_loop, daemon=True).start()
        self.server = mcp.Server(self, self.show_tool)
        self.save_settings()
        self.after(200, self.go_on)
        self.after(1500, self.look_again)

    # ---- claude

    def connect_claude(self):
        path = os.path.normpath(os.path.join(HERE, "TalNX2.mcpb"))
        messagebox.showinfo("TalNX2", "Windows doesn't know what to open this file with, so install it in Claude Desktop itself:\n\n"
                                      "1. Settings > Extensions\n2. Drag TalNX2.mcpb into that window, or use Advanced settings > Install extension\n3. Press Install\n\n"
                                      "The folder with the file opens now. Claude doesn't have to be restarted, now or after updates.\n\n"
                                      "Claude can then read and change the running game, press buttons, use the files in /talnx2 on the console's SD card, and use this window. You see below what it does.")
        try:
            if os.name == "nt":
                import subprocess
                subprocess.Popen('explorer /select,"%s"' % path)
        except OSError as error:
            messagebox.showerror("TalNX2", "Can't open the folder: %s\n\n%s" % (error, path))

    def show_tool(self, name):
        self.last_tool = name.replace("_", " ").title(), time.monotonic()
        self.show_claude(False)

    last_tool = "", -100

    def show_claude(self, again=True):
        """The extension asks every 5 seconds, as long as Claude runs."""
        name, at = self.last_tool
        if self.server.is_working or time.monotonic() - at < 6:
            self.claude.config(text="\u25cf Claude: " + name, foreground=ACCENT)
        elif time.monotonic() - self.server.seen_at < 16:
            self.claude.config(text="\u25cf Claude Connected", foreground=GOOD)
        else:
            self.claude.config(text="\u25cf Claude Not Connected", foreground=DIM)
        if again:
            self.after(1000, self.show_claude)

    def restart(self):
        """Opens the program again, for changed files. Nothing is asked, so what isn't saved is kept."""
        self.trainer.keep_details()
        self.trainer.prepare()
        self.settings["go_on"] = {"connect": self.client is not None, "pid": self.pid, "trainer": self.trainer.trainer.to_json(), "path": self.trainer.path, "changed": self.trainer.is_changed,
                                  "entries": [dict(e, frozen=False, value=None, slot=None, now=0) for e in self.search.entries]}
        self.save_settings()
        if self.client:
            self.debugger.clear_all()
            self.client.close()
        self.server.close()
        mcp.start_window()
        self.destroy()

    def start_server(self):
        """Not before everything is there again, or Claude would find an empty program."""
        self.after(50, self.start_server) if self.is_busy else self.server.start()

    def go_on(self):
        state = self.settings.pop("go_on", None)
        self.after(50, self.start_server)
        if not state:
            return
        self.save_settings()
        try:
            self.trainer.set_trainer(Trainer.from_json(state["trainer"]), state["path"])
            self.trainer.is_changed = state["changed"]
            self.search.entries, self.pid = state["entries"], state["pid"]
            self.search.show_entries()
        except (ValueError, KeyError, TypeError) as error:
            self.say("Can't open what was there before: %s" % error, BAD)
        if state["connect"]:
            self.connect()

    # ---- the frame around the tabs

    def make_top(self):
        top = ttk.Frame(self, padding=(10, 10, 10, 4))
        top.pack(fill="x")
        ttk.Label(top, text="Console IP").pack(side="left")
        self.host = tk.StringVar(value=self.settings.get("host", "192.168.1."))
        entry = ttk.Entry(top, textvariable=self.host, width=16)
        entry.pack(side="left", padx=8)
        entry.bind("<Return>", lambda e: self.connect())
        self.connect_button = ttk.Button(top, text="Connect", style="Main.TButton", command=self.connect)
        self.connect_button.pack(side="left")
        ttk.Button(top, text="Install Helper", command=self.install).pack(side="left", padx=8)
        ttk.Button(top, text="Update Plugin", command=self.update_plugin).pack(side="left", padx=(0, 8))
        ttk.Button(top, text="Stop All Cheats", command=self.stop_all).pack(side="left")
        ttk.Button(top, text="Connect Claude...", command=self.connect_claude).pack(side="right")
        self.game = ttk.Label(top, text="Not connected", style="Dim.TLabel")
        self.game.pack(side="left", padx=14)
        self.game.bind("<Double-1>", lambda e: self.rename_game())
        self.name = self.name_build = ""

    def make_bottom(self):
        bottom = ttk.Frame(self, padding=(10, 6, 10, 8))
        bottom.pack(side="bottom", fill="x")
        self.status = ttk.Label(bottom, text="Open the TalNX2 menu on the console to see its IP", style="Dim.TLabel")
        self.status.pack(side="left", fill="x", expand=True)
        self.cancel = ttk.Button(bottom, text="Cancel", command=self.stop, state="disabled")
        self.cancel.pack(side="right")
        self.versions = ttk.Label(bottom, style="Dim.TLabel", cursor="hand2")
        self.versions.pack(side="right", padx=14)
        self.versions.bind("<Button-1>", lambda e: self.find_update(True))
        self.update_button = ttk.Button(bottom, style="Main.TButton", command=self.update_program)  # shown when there is a new version
        self.new_version, self.new_cheats = None, []
        self.cheats_button = ttk.Button(bottom, command=self.get_cheats)  # shown when GitHub has some that aren't here
        self.show_versions()
        self.progress = ttk.Progressbar(bottom, length=240, maximum=1000)
        self.progress.pack(side="right", padx=10)
        self.claude = ttk.Label(bottom, text="\u25cf Claude Not Connected", style="Dim.TLabel")
        self.claude.pack(side="right", padx=10)
        self.after(500, self.show_claude)

    def say(self, text, color=DIM):
        if color in (WARN, BAD):
            self.problem = str(text)
        self.status.config(text=str(text).replace("\n", "  "), foreground=color)

    def quit_app(self):
        if not self.trainer.can_leave():
            return
        self.save_settings()
        if self.client:
            self.debugger.clear_all()
            self.client.close()
        self.server.close()
        self.destroy()

    def save_settings(self):
        self.settings["host"] = self.host.get().strip()
        self.settings["python"] = sys.executable  # Claude's extension opens the window with it
        try:
            with open(SETTINGS, "w", encoding="utf-8") as f:
                json.dump(self.settings, f, indent=1)
        except OSError:
            pass

    # ---- background work

    def run_queue(self):
        try:
            while True:
                self.jobs.get_nowait()()
        except queue.Empty:
            pass
        self.after(30, self.run_queue)

    def report(self, part):
        now = time.monotonic()
        if now - getattr(self, "reported_at", 0) > 0.05:
            self.reported_at = now
            self.jobs.put(lambda: self.progress.config(value=part * 1000))

    def job(self, text, work, done=None, needs_client=True):
        """Runs work() in the background, and then done(result) in the window. One at a time."""
        if self.is_busy:
            return self.say("Something else is still running. Wait for it or press Cancel", WARN)
        if needs_client and not self.client:
            return self.say("Connect to the console first", WARN)
        self.is_busy, self.wants_cancel = True, False
        self.say(text, TEXT)
        self.cancel.config(state="normal")

        def run():
            result = failed = None
            try:
                result = work()
            except Cancelled:
                failed = "Cancelled"
            except (TalError, ValueError, RuntimeError) as error:
                failed = str(error)
            except OSError as error:
                failed = "Lost the connection: %s" % error
                self.jobs.put(self.disconnect)
            except Exception as error:
                failed = "%s: %s" % (type(error).__name__, error)
            self.jobs.put(lambda: finish(result, failed))

        def finish(result, failed):
            self.is_busy = False
            self.cancel.config(state="disabled")
            self.progress.config(value=0)
            if failed:
                self.say(failed, WARN if failed == "Cancelled" else BAD)
            else:
                self.say("Ready")
                if done:
                    done(result)
        threading.Thread(target=run, daemon=True).start()

    def stop(self):
        self.wants_cancel = True

    def is_cancelled(self):
        return self.wants_cancel

    def quick(self, work):
        """For single short commands. True if it worked."""
        if not self.client:
            self.say("Connect to the console first", WARN)
            return False
        try:
            work()
            return True
        except (TalError, ValueError, RuntimeError) as error:
            self.say(error, BAD)
        except OSError as error:
            self.disconnect()
            self.say("Lost the connection: %s" % error, BAD)
        return False

    # ---- the console

    def connect(self):
        if self.client:
            self.debugger.clear_all()
            self.last_host = None
            self.disconnect()
            return
        host = self.host.get().strip()

        def work():
            client = Client(host)
            client.hello()
            return client

        self.job("Connecting to %s..." % host, work, lambda client: self.connected(client, host), needs_client=False)

    def connected(self, client, host):
        self.client, self.last_host = client, host
        self.connect_button.config(text="Disconnect", style="TButton")
        self.save_settings()
        self.show_game(client.info)
        if client.info["error"]:
            self.say(core.ERRORS.get(client.info["error"], client.info["message"]), WARN)
        self.show_versions()
        if client.version < core.parse_version(self.VERSION):
            self.say("The console has version %s of the plugin, and this is %s. Press Update Plugin" % (client.info["version"], self.VERSION), WARN)
            if self.settings.get("plugin_too") == self.VERSION:  # that was asked before the program was updated
                self.after(50, self.finish_update)
        elif client.version > core.parse_version(self.VERSION):
            self.say("The console has version %s of the plugin, and this is %s. Get the new program from GitHub" % (client.info["version"], self.VERSION), WARN)

    def reconnect(self, host):
        """After the network or the plugin was away. In the background."""
        try:
            client = Client(host)
            client.hello()
        except (OSError, ValueError, TalError):
            return
        def use():
            if self.client or self.last_host != host:
                client.close()
            else:
                self.connected(client, host)
        self.jobs.put(use)

    def finish_update(self):
        """The plugin comes with the program, so it doesn't need another click after an update. Only once, even if it doesn't work."""
        if self.is_busy:
            return self.after(200, self.finish_update)
        if self.settings.pop("plugin_too", None) and self.client:
            self.save_settings()
            self.update_plugin()

    def update_plugin(self):
        path = os.path.join(os.path.dirname(HERE), "SD", "kaihen", "plugins", "talnx2", "talnx2.nso")

        def work():
            with open(path, "rb") as f:
                data = f.read()
            client, host = self.client, self.last_host
            if data[:4] != b"NSO0":
                raise ValueError("%s isn't a plugin" % path)
            client.write_file("/kaihen/plugins/talnx2/talnx2.nso", data, self.report)
            if client.version < (1, 6):
                raise ValueError("The new plugin is on the SD card. This time, press Reload kaiHEN on the console too")
            client.restart_plugin()
            for _ in range(20):
                time.sleep(1.5)
                try:
                    new = Client(host)
                    new.hello()
                    self.update_overlay(new)
                    return new, host
                except (OSError, ValueError):
                    pass
            raise RuntimeError("The plugin doesn't answer. Press Reload kaiHEN on the console")

        def done(result):
            self.connected(*result)
            self.problem = None  # that the game needs its helper isn't one of the update
        self.job("Updating the plugin...", work, done)

    def update_overlay(self, client):
        """The menu for Ultrahand, if that is on the console. Not worth an error, the plugin works without it."""
        path = os.path.join(os.path.dirname(HERE), "SD", "switch", ".overlays", "talnx2.ovl")
        try:
            if client.version >= (1, 13) and os.path.exists(path) and client.has_ultrahand():
                with open(path, "rb") as f:
                    client.write_file(core.OVERLAY_PATH, f.read(), self.report)
        except (OSError, ValueError, TalError) as error:
            self.jobs.put(lambda: self.say("The overlay for Ultrahand couldn't be updated: %s" % error, WARN))

    def start_helper(self, client, pid):
        """Games of nx2-flow's game loader get it without a restart, once they show something."""
        try:
            restarts, reason = client.install()
            text = "The helper runs in the game" if not restarts else "The helper couldn't start in the running game: %s. Close the game and start it again" % reason
            self.helper_tried = pid
            self.jobs.put(lambda: self.say(text, WARN if restarts else GOOD))
            info = client.hello()
            self.jobs.put(lambda: self.show_game(info))
        except TalError:
            pass  # still starting, or the menu of nx2-flow

    def disconnect(self):
        self.name_build = self.name = ""
        self.debugger.disconnected()
        if self.client:
            self.client.close()
        self.client = None
        self.connect_button.config(text="Connect", style="Main.TButton")
        self.game.config(text="Not connected", foreground=DIM)
        self.show_versions()

    def show_versions(self):
        plugin = self.client.info["version"] if self.client else ""
        self.versions.config(text="Program %s   Plugin %s" % (self.VERSION, plugin or "-"), foreground=WARN if plugin and plugin != self.VERSION else DIM)

    def look_again(self):
        self.find_update()
        self.after(1800000, self.look_again)

    def find_update(self, is_asked=False):
        """Looks on GitHub for a new version of the program. Only says something if there is one, or if the user asked."""
        def run():
            cheats, came = [], dict(known)
            try:
                found, problem = update.find(), None
                cheats = update.find_cheats(CHEATS, came)
            except (RuntimeError, OSError) as error:
                found, problem = None, str(error)
            self.jobs.put(lambda: show(found, problem, cheats, came))

        def show(found, problem, cheats, came):
            if not problem:
                self.settings["github_cheats"] = {**self.settings.get("github_cheats", {}), **came}
                self.show_new_cheats(cheats)
            if found and found["is_new"]:
                self.new_version = found
                self.update_button.config(text="Update To %s" % found["version"])
                self.update_button.pack(side="right", before=self.status, padx=(8, 0))  # before it, or a long text there leaves no room
            if is_asked and not self.is_busy:
                self.say(problem or ("Version %s is on GitHub" % found["version"] if found["is_new"] else "You have the newest version. GitHub has %d new or changed cheat files" % len(cheats) if cheats else "You have the newest version, and all cheats"), WARN if problem else GOOD)
        known = self.settings.get("github_cheats", {})
        threading.Thread(target=run, daemon=True).start()

    def show_new_cheats(self, cheats):
        self.new_cheats = cheats
        if cheats:
            self.cheats_button.config(text="Get %d Cheat File%s" % (len(cheats), "" if len(cheats) == 1 else "s"))
            self.cheats_button.pack(side="right", before=self.status, padx=(8, 0))
        else:
            self.cheats_button.pack_forget()

    def get_cheats(self):
        found = self.new_cheats
        names = [f["name"].rsplit("_", 1)[0] + (" (newer)" if f["replaces"] else "") for f in found]
        if self.is_busy or not messagebox.askokcancel("TalNX2", "Get these from GitHub into the Cheats folder?\n\n%s%s\n\nFiles that you changed yourself stay as they are." % (
                "\n".join(names[:15]), "\nand %d more" % (len(names) - 15) if len(names) > 15 else "")):
            return
        known = dict(self.settings.get("github_cheats", {}))

        def work():
            # one could have been saved since it looked
            update.get_cheats(update.find_cheats(CHEATS, known), CHEATS, known, self.report)

        def done(_):
            self.settings["github_cheats"] = known
            self.save_settings()
            self.show_new_cheats([])
            self.say("The cheats are in the Cheats folder", GOOD)
        self.job("Getting cheats from GitHub...", work, done, needs_client=False)

    def update_program(self):
        found = self.new_version
        if self.is_busy or not messagebox.askokcancel("TalNX2", "Update from %s to %s?\n\nThe program closes and opens again. Your cheats, settings and the trainer you are working on stay. "
                                                      "The files of this version go into Old\\%s.\n\nIf the console is connected, its plugin is updated right after that. The game stays open, but cheats turn off." % (self.VERSION, found["version"], self.VERSION)):
            return

        def report(part):
            if self.is_cancelled():
                raise Cancelled
            self.report(part)

        def work():
            if update.update(found, os.path.dirname(HERE), report):
                import subprocess
                options = {"creationflags": subprocess.CREATE_NO_WINDOW} if os.name == "nt" else {}
                if subprocess.run([sys.executable, "-m", "pip", "install", "-q", "-r", os.path.join(HERE, "requirements.txt")], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, **options).returncode:
                    raise RuntimeError("The new version is here, but needs more packages. Close the program and open Start.bat")

        def done(_):
            if self.client:
                self.settings["plugin_too"] = found["version"]
            self.restart()
        self.job("Getting version %s..." % found["version"], work, done, needs_client=False)

    def get_author(self):
        """The name for new trainers: the last one that was written here, or that of the newest project."""
        if "author" not in self.settings:
            folder, newest = os.path.join(os.path.dirname(HERE), "Cheats"), ""
            try:
                paths = [os.path.join(folder, name) for name in os.listdir(folder) if name.endswith(".tnxproj")]
                with open(max(paths, key=os.path.getmtime), encoding="utf-8") as f:
                    newest = str(json.load(f).get("author", ""))
            except (OSError, ValueError, AttributeError):
                pass
            self.settings["author"] = newest
        return self.settings["author"]

    def set_author(self, name):
        self.settings["author"] = name.strip()

    def show_game(self, info):
        if info["pid"] != self.pid:
            self.pid = info["pid"]
            self.code = None
            self.search.game_changed()
            self.asm.game_changed()
            self.debugger.game_changed()
        if info["build"] != self.name_build and info["build"] and info["pid"]:
            self.name_build, self.name = info["build"], self.settings.get("names", {}).get(info["build"], "")
            if not self.name:
                self.find_name(self.client, info["build"])
            self.find_version(self.client, info["build"])
        if not info["pid"]:
            self.game.config(text="No game is running", foreground=DIM)
        else:
            state = "Ready" if info["error"] == 0 else "Restart the game to load the helper" if info["error"] in (101, 102) and info["installed"] else info["message"]
            self.game.config(text="%s   %s   %s" % (self.name or "%016X" % info["program"], info["build"], state), foreground=GOOD if info["error"] == 0 else WARN)

    def find_name(self, client, build):
        def run():
            try:
                name = client.game_name()
            except (OSError, ValueError):
                return
            if name:
                self.jobs.put(lambda: self.set_name(build, name))
        threading.Thread(target=run, daemon=True).start()

    def set_name(self, build, name):
        self.settings.setdefault("names", {})[build] = name
        self.save_settings()
        if build == self.name_build:
            self.name = name
            if self.client:
                self.show_game(self.client.info)
            # a new trainer is for this game
            if not self.trainer.title_text.get() and not self.trainer.trainer.cheats:
                self.trainer.title_text.set(name)
                self.trainer.is_changed = False

    def find_version(self, client, build):
        def run():
            try:
                version = client.game_version()
            except (OSError, ValueError):
                return
            if version:
                self.jobs.put(lambda: self.set_version(build, version))
        threading.Thread(target=run, daemon=True).start()

    def set_version(self, build, version):
        self.settings.setdefault("versions", {})[build] = version
        self.save_settings()
        if self.trainer.trainer.build == build:
            self.trainer.fill_version()

    def rename_game(self):
        if self.name_build:
            result = Dialog(self, "Name Of The Game", [("name", "Name", self.name, None)], check=lambda r: r["name"].strip()).result
            if result:
                self.set_name(self.name_build, result)

    def install(self):
        def done(result):
            restarts, reason = result
            if not restarts:
                return self.say("The helper runs in the game", GOOD)
            how = "Close the game and start it again from nx2-flow, as always." if self.client and self.client.info.get("flow") else \
                "Close the game and start it again.\nWith nx2-flow through LayeredFS: start it from its icon in the HOME menu, without holding R."
            messagebox.showinfo("TalNX2", "The helper is on the SD card.\n\n" + how + ("\n\nIt couldn't start right away: " + reason if reason else ""))
        bits = 0
        if self.client and self.client.info["error"] == 101 and self.client.version >= (1, 10):
            answer = messagebox.askyesnocancel("TalNX2", "Is this a 32-bit game, such as Mario Kart 8 Deluxe without its updates?\n\nMost games of the first Switch are 64-bit. With the wrong helper the game doesn't start. Then press Remove helper from all games in the menu on the console.")
            if answer is None:
                return
            bits = 32 if answer else 64
        self.job("Installing the helper...", lambda: self.client.install(bits), done)

    def stop_all(self):
        def work():
            for i, cheat in enumerate(self.client.trainer()["cheats"]):
                if cheat["on"]:
                    self.client.set_on(i, False)
            time.sleep(0.5)
            self.client.clear()
            self.jobs.put(self.debugger.game_changed)

        def done(_):
            for entry in self.search.entries:
                entry["frozen"] = False
            self.search.show_entries()
            self.say("Everything is off", GOOD)
        self.job("Turning everything off...", work, done)

    def with_code(self, use):
        """Calls use(code) once the game's code is on the PC."""
        if self.code:
            return use(self.code)

        def done(code):
            self.code = code
            if getattr(self.client, "missing", 0):
                self.say("Code: %.1f MB. %d KB of the game couldn't be read and are shown as zeros" % (code.code_size / 1e6, self.client.missing >> 10), WARN)
                self.problem = None
            else:
                self.say("Code: %.1f MB" % (code.code_size / 1e6))
            use(code)
        trainer = self.trainer.trainer
        originals = port.originals(trainer) if trainer.build == self.client.info["build"] else None
        self.job("Copying the game's code to the PC. Only the first time...", lambda: Code.from_game(self.client, CACHE, self.report, originals), done)

    def refresh_loop(self):
        """Keeps values, code and switches up to date, without blocking the window."""
        turn = 0
        while True:
            time.sleep(0.4)
            client, turn = self.client, turn + 1
            if not client:
                if self.last_host and not self.is_busy and turn % 10 == 0:
                    self.reconnect(self.last_host)
                continue
            try:
                if turn % 6 == 0:
                    info = client.hello()
                    self.jobs.put(lambda i=info: self.show_game(i))
                    if turn % 12 == 0 and self.settings.get("helper_auto", True) and info.get("flow") and info["error"] in (102, 103) and client.version >= (1, 6) and self.helper_tried != info["pid"] and not self.is_busy:
                        self.start_helper(client, info["pid"])
                if client.info.get("error"):
                    continue
                self.search.refresh(client)
                if self.current_tab == 1:
                    self.memory.refresh(client)
                if self.current_tab == 5 or turn % 6 == 0:
                    state = client.trainer()
                    self.jobs.put(lambda s=state: self.trainer.show_state(s))
            except TalError:
                pass
            except (OSError, ValueError):
                if client is self.client:
                    self.jobs.put(self.disconnect)
                    self.jobs.put(lambda: self.say("Lost the connection to the console", BAD))

    current_tab = 0

    def open_tab(self, tab):
        self.tabs.select(tab)

    # ---- addresses

    def parse_address(self, text):
        """'main+1234', '1234' (an offset in the game if it's small) or a complete address, always hex"""
        text = text.strip().lower().replace("0x", "").replace(" ", "")
        main = self.client.main if self.client else 0
        if text.startswith("main"):
            return main + int(text[4:].lstrip("+") or "0", 16)
        value = int(text, 16)
        return value + main if self.client and value < self.client.info["modules"][1]["end"] - main else value

    def format_address(self, address):
        if self.client and len(self.client.info.get("modules", [])) > 1:
            module = self.client.info["modules"][1]
            if module["start"] <= address < module["end"]:
                return "main+%X" % (address - module["start"])
        return "%X" % address


# ================================================================ search and address list

class SearchTab(ttk.Frame):
    def __init__(self, app):
        super().__init__(app.tabs, padding=10)
        self.app, self.search, self.entries = app, None, []
        app.tabs.bind("<<NotebookTabChanged>>", lambda e: setattr(app, "current_tab", app.tabs.index("current")))
        panes = ttk.PanedWindow(self, orient="vertical")
        panes.pack(fill="both", expand=True)
        upper, lower = ttk.Frame(panes), ttk.Frame(panes, padding=(0, 8, 0, 0))
        panes.add(upper, weight=3)
        panes.add(lower, weight=2)

        left = ttk.Frame(upper)
        left.pack(side="left", fill="both", expand=True)
        self.found = ttk.Label(left, text="No scan yet", style="Dim.TLabel")
        self.found.pack(anchor="w", pady=(0, 4))
        frame, self.results = make_tree(left, [("address", "Address", 190), ("value", "Value", 140), ("before", "At Last Scan", 140)], mono=True, mode="extended")
        frame.pack(fill="both", expand=True)
        self.results.bind("<Double-1>", lambda e: self.add_selected())
        bind_menu(self.results, [("Add To Address List", self.add_selected), ("Browse Memory", self.browse_result)])

        right = ttk.Frame(upper, padding=(14, 0, 0, 0))
        right.pack(side="right", fill="y")
        self.type, self.compare = tk.StringVar(value=TYPE_NAMES["u32"]), tk.StringVar(value="Exact Value")
        self.value, self.second, self.limit = tk.StringVar(), tk.StringVar(), tk.StringVar(value="4000")
        self.range_from, self.range_to = tk.StringVar(), tk.StringVar()
        self.use_heap, self.use_data, self.alignment = tk.BooleanVar(value=True), tk.BooleanVar(value=True), tk.BooleanVar(value=True)
        self.use_range, self.is_not, self.from_first, self.is_hex = tk.BooleanVar(), tk.BooleanVar(), tk.BooleanVar(), tk.BooleanVar()

        def line(pad=(6, 0)):
            row = ttk.Frame(right)
            row.pack(fill="x", pady=pad)
            return row
        row = line((0, 0))
        ttk.Checkbutton(row, text="Heap", variable=self.use_heap).pack(side="left")
        ttk.Checkbutton(row, text="Game Data (Static)", variable=self.use_data).pack(side="left", padx=12)
        self.on_console = tk.BooleanVar(value=True)
        self.shown = ttk.Label(row, text="Shown: 0", style="Dim.TLabel")
        self.shown.pack(side="right")
        row = line()
        ttk.Checkbutton(row, text="Range Scan", variable=self.use_range, command=self.update_fields).pack(side="left")
        self.to_entry = ttk.Entry(row, textvariable=self.range_to, width=14, font=MONO)
        self.to_entry.pack(side="right")
        ttk.Label(row, text="and").pack(side="right", padx=6)
        self.from_entry = ttk.Entry(row, textvariable=self.range_from, width=14, font=MONO)
        self.from_entry.pack(side="right")
        row = line()
        self.not_box = ttk.Checkbutton(row, text="Not", variable=self.is_not)
        self.not_box.pack(side="left")
        self.first_box = ttk.Checkbutton(row, text="Compare to first", variable=self.from_first)
        self.first_box.pack(side="left", padx=12)
        self.align_box = ttk.Checkbutton(row, text="Alignment", variable=self.alignment)
        self.align_box.pack(side="right")
        row = line()
        self.hex_box = ttk.Checkbutton(row, text="Hex", variable=self.is_hex)
        self.hex_box.pack(side="left", padx=(0, 10))
        self.value_entry = ttk.Entry(row, textvariable=self.value)
        self.value_entry.pack(side="left", fill="x", expand=True)
        self.and_label = ttk.Label(row, text="and")
        self.second_entry = ttk.Entry(row, textvariable=self.second, width=14)
        for entry in (self.value_entry, self.second_entry):
            entry.bind("<Return>", lambda e: self.next() if self.search else self.first())
        row = line()
        self.type_box = ttk.Combobox(row, textvariable=self.type, values=[*TYPE_OF, "string", "hex"], state="readonly", width=16, height=12)
        self.type_box.pack(side="left")
        self.compare_box = ttk.Combobox(row, textvariable=self.compare, state="readonly", width=24, height=12)
        self.compare_box.pack(side="left", padx=(8, 0), fill="x", expand=True)
        row = line((12, 0))
        self.first_button = ttk.Button(row, text="First Scan", style="Main.TButton", command=self.first)
        self.first_button.pack(side="left", expand=True, fill="x")
        self.next_button = ttk.Button(row, text="Next Scan", command=self.next, state="disabled")
        self.next_button.pack(side="left", expand=True, fill="x", padx=8)
        ttk.Button(row, text="Refresh", command=self.refresh_results).pack(side="left", expand=True, fill="x")
        row = line((10, 0))
        self.state = ttk.Label(row, text="Status: ready")
        self.state.pack(side="left")
        self.redo_button = ttk.Button(row, text="\u21b7", command=lambda: self.go_step("redo"), state="disabled")
        self.redo_button.pack(side="right")
        self.undo_button = ttk.Button(row, text="\u21b6", command=lambda: self.go_step("undo"), state="disabled")
        self.undo_button.pack(side="right", padx=4)
        self.time = ttk.Label(right, text="Scan time: 00:00:00", style="Dim.TLabel")
        self.time.pack(anchor="w", pady=(6, 0))
        ttk.Checkbutton(line((10, 0)), text="Search On The Console (Faster, Uses Its SD Card)", variable=self.on_console).pack(side="left")
        self.limit_row = line((6, 0))
        ttk.Label(self.limit_row, text="Unknown Value Limit (MB)", style="Dim.TLabel").pack(side="left")
        ttk.Entry(self.limit_row, textvariable=self.limit, width=8).pack(side="right")
        ttk.Label(right, style="Dim.TLabel", wraplength=340, justify="left", text="Save your game before you scan. Fuzzy finds what is less than 1 away: 12 finds 11.4 and 12.7. "
                  "Approximate rounds: 12 finds 11.5 to 12.5, and 12.3 finds 12.25 to 12.35.").pack(anchor="w", pady=(12, 0))
        for var in (self.type, self.compare):
            var.trace_add("write", lambda *a: self.update_fields())
        self.update_fields()

        bar = ttk.Frame(lower)
        bar.pack(fill="x", pady=(0, 4))
        ttk.Label(bar, text="Address List", style="Title.TLabel").pack(side="left")
        for text, command in (("Add Address", self.add_manual), ("Find What Writes", self.find_writers), ("Pointer Search", self.pointer_search), ("Add To Trainer", self.to_trainer)):
            ttk.Button(bar, text=text, command=command).pack(side="right", padx=(6, 0))
        frame, self.list = make_tree(lower, [("freeze", "Freeze", 60), ("name", "Name", 230), ("address", "Address", 330), ("type", "Type", 120), ("value", "Value", 140)], 7)
        frame.pack(fill="both", expand=True)
        self.list.bind("<Double-1>", self.edit_entry)
        self.list.bind("<space>", lambda e: self.toggle_freeze())
        self.list.bind("<Delete>", lambda e: self.delete_entry())
        bind_menu(self.list, [("Change Value", self.change_value), ("Freeze On/Off", self.toggle_freeze), ("Edit", self.edit_details), None, ("Browse Memory", self.browse_entry),
                              ("Find What Writes", self.find_writers), None, ("Watch Writes (Can Close The Game)", lambda: self.watch(False)), ("Watch Accesses (Can Close The Game)", lambda: self.watch(True)),
                              ("Break On Write (Can Close The Game)", lambda: self.watch(False, True)), ("Break On Access (Can Close The Game)", lambda: self.watch(True, True)), None, ("Pointer Search", self.pointer_search), ("Add To Trainer", self.to_trainer), None, ("Delete", self.delete_entry)])

    def game_changed(self):
        self.reset()
        for entry in self.entries:
            entry["frozen"] = False
        # without a pointer they are somewhere else after a restart
        self.entries = [e for e in self.entries if e["offsets"] or e["is_static"]]
        self.show_entries()

    # ---- searching

    def update_fields(self):
        """Shows what goes with the type, the comparison and the step."""
        if getattr(self, "is_updating", False):
            return
        self.is_updating = True
        type_ = self.type.get()
        is_bytes, is_float, is_next = type_ in ("string", "hex"), type_ in ("float", "double"), self.search is not None and self.search.count > 0
        names = ["Exact Value"] if is_bytes else [n for n in (Search.NEXT if is_next else Search.FIRST) if is_float or n not in Search.ONLY_FLOAT]
        self.compare_box.config(values=names)
        if self.compare.get() not in names:
            self.compare.set(names[0])
        compare = self.compare.get()

        def enable(widget, on, normal="normal"):
            widget.config(state=normal if on else "disabled")
        enable(self.value_entry, compare in Search.NEEDS_VALUE)
        if compare == "Between Value":
            self.and_label.pack(side="left", padx=6)
            self.second_entry.pack(side="left")
        else:
            self.and_label.pack_forget()
            self.second_entry.pack_forget()
        enable(self.not_box, is_next and not is_bytes)
        enable(self.first_box, is_next and compare not in Search.FIRST)
        enable(self.hex_box, not is_bytes and not is_float)
        enable(self.align_box, not is_next and not is_bytes)
        # the type of the results can't change
        enable(self.type_box, not is_next, "readonly")
        enable(self.from_entry, self.use_range.get() and not is_next)
        enable(self.to_entry, self.use_range.get() and not is_next)
        enable(self.next_button, is_next and not is_bytes)
        self.first_button.config(text="New Scan" if self.search else "First Scan")
        self.undo_button.config(state="normal" if self.search and self.search.undo_steps else "disabled")
        self.redo_button.config(state="normal" if self.search and self.search.redo_steps else "disabled")
        self.is_updating = False

    def get_values(self, type_, compare):
        def parse(text):
            text = text.strip()
            if not text:
                raise ValueError("Enter a value")
            if self.is_hex.get() and type_[0] != "f":
                value = int(text, 16)
                if value >> core.SIZES[type_] * 8:
                    raise ValueError("That has more than %d bytes" % core.SIZES[type_])
                return core.unpack_value(type_, value)
            return core.parse_value(type_, text)
        if compare not in Search.NEEDS_VALUE:
            return 0, 0
        a = parse(self.value.get())
        if compare == "Between Value":
            return a, parse(self.second.get())
        if compare == "Approximate Value":
            # half of the last digit
            digits = self.value.get().strip().replace(",", ".").partition(".")[2]
            return a, 0.5 * 10 ** -len(digits)
        return a, 0

    def first(self):
        app = self.app
        # a new one starts with everything open again
        if self.search is not None:
            self.reset()
            return
        if not app.client:
            return app.say("Connect to the console first", WARN)
        name, compare = self.type.get(), self.compare.get()
        kinds = core.HEAP * self.use_heap.get() | core.DATA * self.use_data.get()
        try:
            if not kinds:
                raise ValueError("Choose Heap or Game Data")
            area = None
            if self.use_range.get():
                area = app.parse_address(self.range_from.get()), app.parse_address(self.range_to.get())
                if area[0] >= area[1]:
                    raise ValueError("The range has to end after it starts")
            if name in ("string", "hex"):
                text = self.value.get()
                pattern = " ".join("%02X" % b for b in text.encode()) if name == "string" else text
                core.parse_pattern(pattern)
                # texts of the game itself are constants
                kinds |= core.CONSTANTS if self.use_data.get() else 0
            else:
                type_ = TYPE_OF[name]
                a, b = self.get_values(type_, compare)
            limit = int(self.limit.get())
        except ValueError as error:
            return app.say(error, WARN)
        search, step = (ConsoleSearch if self.on_console.get() and ConsoleSearch.is_there(app.client) else Search)(app.client), None if self.alignment.get() else 1

        def work():
            if name in ("string", "hex"):
                search.first_bytes(pattern, kinds, area, app.report, app.is_cancelled)
            elif compare.startswith("Unknown"):
                search.first_unknown(type_, kinds, limit, "Low" in compare, area, app.report, app.is_cancelled)
            else:
                search.first(type_, compare, a, b, kinds, step, area, app.report, app.is_cancelled)
            return search
        self.run("Scanning...", work)

    def next(self):
        app, search, compare = self.app, self.search, self.compare.get()
        if not search or not search.count:
            return
        try:
            a, b = self.get_values(search.type, compare)
        except ValueError as error:
            return app.say(error, WARN)
        is_not, from_first = self.is_not.get(), self.from_first.get()

        def work():
            search.next(compare, a, b, is_not, from_first, app.report, app.is_cancelled)
            return search
        self.run("Scanning...", work)

    def run(self, text, work):
        if self.app.is_busy:
            return self.app.say("Something else is still running. Wait for it or press Cancel", WARN)
        started = time.monotonic()
        self.state.config(text="Status: scanning")

        def tick():
            took = time.monotonic() - started
            self.time.config(text="Scan time: %02d:%02d:%02d" % (took // 3600, took // 60 % 60, took % 60))
            if self.app.is_busy:
                self.after(200, tick)
            else:
                self.state.config(text="Status: ready")
        self.app.job(text, work, self.show_results)
        tick()

    def reset(self):
        self.search = None
        self.is_not.set(False)
        self.from_first.set(False)
        self.results.delete(*self.results.get_children())
        self.found.config(text="No scan yet")
        self.shown.config(text="Shown: 0")
        self.update_fields()

    def go_step(self, name):
        search = self.search
        if search:
            def work():
                getattr(search, name)()
                return search
            self.run("Going back..." if name == "undo" else "Going on...", work)

    def refresh_results(self):
        """Reads all of them again, so that Changed and the like start from now."""
        search = self.search
        if not search or search.snapshot is not None or search.length or not search.count:
            return

        def work():
            search.refresh(self.app.report, self.app.is_cancelled)
            return search
        self.run("Reading...", work)

    def show_results(self, search):
        self.search = search
        self.results.delete(*self.results.get_children())
        count = search.count
        if search.snapshot is not None:
            self.found.config(text="%s values remembered. Change it in the game and choose Increased, Changed..." % format(count, ","))
            self.shown.config(text="Shown: 0")
        else:
            self.found.config(text="%s found%s" % (format(count, ","), ", the first %d are shown" % SHOWN if count > SHOWN else ""))
            self.shown.config(text="Shown: %d" % min(count, SHOWN))
            for address, value in zip(search.addresses[:SHOWN].tolist(), search.values[:SHOWN].tolist()):
                text = self.value.get() if search.length else core.format_value(search.type, value)
                self.results.insert("", "end", iid=str(address), values=(self.app.format_address(address), text, text))
        self.update_fields()

    def refresh(self, client):
        """From the background thread."""
        search = self.search
        if search is not None and search.snapshot is None and not search.length and self.app.current_tab == 0 and not self.app.is_busy and len(search.addresses):
            type_, addresses = search.type, search.addresses[:SHOWN]
            values, valid = client.gather(addresses, type_)
            self.app.jobs.put(lambda: self.update_results(search, addresses.tolist(), values.tolist(), valid.tolist(), type_))
        out = []
        for entry in list(self.entries):
            address = client.resolve(client.main + entry["base"] if entry["is_static"] else entry["base"], entry["offsets"]) if entry["offsets"] else \
                client.main + entry["base"] if entry["is_static"] else entry["base"]
            try:
                out.append((entry, address, client.read_value(address, entry["type"]) if address else None))
            except TalError:
                out.append((entry, address, None))
        if out:
            self.app.jobs.put(lambda: self.update_entries(out))

    def update_results(self, search, addresses, values, valid, type_):
        if search is not self.search:
            return
        for address, value, ok in zip(addresses, values, valid):
            if self.results.exists(str(address)):
                text = core.format_value(type_, value) if ok else "?"
                if self.results.set(str(address), "value") != text:
                    self.results.set(str(address), "value", text)

    def browse_result(self):
        for item in self.results.selection()[:1]:
            self.app.memory.go(int(item))

    def add_selected(self):
        for item in self.results.selection():
            self.add_entry("No Name", int(item), [], self.search.type)

    # ---- the address list

    def add_entry(self, name, address, offsets, type_):
        """The address is absolute. Inside of the game's own data it's kept as an offset."""
        module = self.app.client.info["modules"][1] if self.app.client else {"start": 0, "end": 0}
        is_static = module["start"] <= address < module["end"]
        self.entries.append({"name": name, "base": address - module["start"] if is_static else address, "is_static": is_static, "offsets": list(offsets),
                             "type": type_, "frozen": False, "value": None, "now": 0, "slot": None})
        self.show_entries()
        self.list.selection_set(str(len(self.entries) - 1))

    def describe(self, entry):
        text = "main+%X" % entry["base"] if entry["is_static"] else "%X" % entry["base"]
        return text + "".join(" > %s" % core.signed_hex(o) for o in entry["offsets"])

    def show_entries(self):
        chosen = self.list.selection()
        self.list.delete(*self.list.get_children())
        for i, e in enumerate(self.entries):
            text = "?" if e["value"] is None else core.format_value(e["type"], e["value"])
            self.list.insert("", "end", iid=str(i), values=("ON" if e["frozen"] else "-", e["name"], self.describe(e), TYPE_NAMES[e["type"]], text))
        self.list.selection_set([c for c in chosen if self.list.exists(c)])

    def update_entries(self, found):
        for entry, address, value in found:
            entry["now"], entry["value"] = address, value
            for i, e in enumerate(self.entries):
                if e is entry and self.list.exists(str(i)):
                    self.list.set(str(i), "value", "?" if value is None else core.format_value(entry["type"], value))

    def selected(self):
        chosen = self.list.selection()
        if not chosen:
            self.app.say("Choose an address in the list first", WARN)
            return None
        return self.entries[int(chosen[0])]

    def edit_entry(self, event):
        column, entry = self.list.identify_column(event.x), self.selected() if self.list.identify_row(event.y) else None
        if entry:
            self.toggle_freeze() if column == "#1" else self.change_value() if column == "#5" else self.edit_details()

    def absolute(self, entry):
        return entry["base"] + (self.app.client.main if entry["is_static"] and self.app.client else 0)

    def change_value(self):
        entry = self.selected()
        if not entry:
            return
        start = "" if entry["value"] is None else core.format_value(entry["type"], entry["value"])
        result = Dialog(self.app, "Change Value", [("value", "New Value", start, None)], check=lambda r: core.parse_value(entry["type"], r["value"])).result
        if result is None:
            return

        def work():
            client = self.app.client
            address = client.resolve(self.absolute(entry), entry["offsets"])
            if not address:
                raise TalError(2, "The pointer isn't there right now")
            client.write_value(address, entry["type"], result)
            if entry["frozen"]:
                client.freeze(entry["slot"], self.absolute(entry), entry["offsets"], entry["type"], result)
        self.app.quick(work)

    def toggle_freeze(self):
        entry = self.selected()
        if not entry:
            return
        if not entry["frozen"]:
            used = {e["slot"] for e in self.entries if e["frozen"]}
            free = [s for s in range(core.PC_FREEZES) if s not in used]
            if entry["value"] is None or not free:
                return self.app.say("There's no value to freeze" if free else "Too many are frozen", WARN)
            entry["slot"] = free[0]
        on = not entry["frozen"]
        value = entry["value"] if entry["value"] is not None else 0
        if self.app.quick(lambda: self.app.client.freeze(entry["slot"], self.absolute(entry), entry["offsets"], entry["type"], value, on)):
            entry["frozen"] = on
            self.show_entries()

    def ask_entry(self, title, name, address, offsets, type_):
        def check(r):
            parts = [int(o, 16) for o in re.split(r"[\s,>]+", r["offsets"].strip()) if o]
            if len(parts) > 8:
                raise ValueError("At most 8 offsets")
            return r["name"] or "No Name", self.app.parse_address(r["address"]), parts, TYPE_OF[r["type"]]
        return Dialog(self.app, title, [("name", "Name", name, None), ("address", "Address (main+1234 Or Absolute)", address, None),
                                        ("offsets", "Pointer Offsets (18, 3C)", offsets, None), ("type", "Type", TYPE_NAMES[type_], list(TYPE_OF))], check=check).result

    def add_manual(self):
        if not self.app.client:
            return self.app.say("Connect to the console first", WARN)
        result = self.ask_entry("Add Address", "", "", "", "s32")
        if result:
            self.add_entry(*result)

    def edit_details(self):
        entry = self.selected()
        if not entry or not self.app.client:
            return
        result = self.ask_entry("Edit Address", entry["name"], self.app.format_address(self.absolute(entry)), ", ".join(core.signed_hex(o) for o in entry["offsets"]), entry["type"])
        if not result:
            return
        if entry["frozen"]:
            self.toggle_freeze()
        index = self.entries.index(entry)
        self.add_entry(*result)
        self.entries[index] = self.entries.pop()
        self.show_entries()

    def delete_entry(self):
        entry = self.selected()
        if not entry:
            return
        if entry["frozen"]:
            self.toggle_freeze()
        self.entries.remove(entry)
        self.show_entries()

    def browse_entry(self):
        entry = self.selected()
        if entry and entry["now"]:
            self.app.memory.go(entry["now"])

    def watch(self, reads, stops=False):
        entry = self.selected()
        if not entry:
            return
        if not entry["now"]:
            return self.app.say("The address isn't there right now", WARN)
        if not self.app.debugger.ask_risk():
            return
        self.app.debugger.add_watch(entry["now"], core.SIZES[entry["type"]], reads, stops, entry["name"])

    def find_writers(self):
        entry = self.selected()
        if entry and entry["now"]:
            self.app.asm.start_writers(entry["now"], entry["type"])

    def pointer_search(self):
        entry = self.selected()
        if entry and entry["now"]:
            self.app.pointers.set_target(entry["now"], entry["type"], entry["name"])

    def to_trainer(self):
        entry = self.selected()
        if not entry:
            return
        if not entry["is_static"]:
            return self.app.say("This address changes when the game restarts. Find a pointer to it first (Pointer Search)", WARN)
        value = entry["value"] or 0
        self.app.trainer.add_cheat(Cheat("Inf " + entry["name"], values=[Value("Value", entry["type"], value)],
                                         actions=[{"kind": "freeze", "base": entry["base"], "offsets": entry["offsets"], "type": entry["type"], "value": "@Value"}]))


# ================================================================ memory

class MemoryTab(ttk.Frame):
    ROWS = 28

    def __init__(self, app):
        super().__init__(app.tabs, padding=10)
        self.app, self.address, self.data, self.history = app, 0, b"", []
        bar = ttk.Frame(self)
        bar.pack(fill="x", pady=(0, 6))
        self.where = tk.StringVar()
        ttk.Label(bar, text="Address").pack(side="left")
        entry = ttk.Entry(bar, textvariable=self.where, width=24, font=MONO)
        entry.pack(side="left", padx=8)
        entry.bind("<Return>", lambda e: self.go_text())
        for text, command in (("Go", self.go_text), ("Back", self.back), ("Page Up", lambda: self.move(-1)), ("Page Down", lambda: self.move(1)), ("Follow Pointer", self.follow),
                              ("Write", self.write), ("Add To List", self.add)):
            ttk.Button(bar, text=text, command=command).pack(side="left", padx=(0, 6))
        self.text = make_text(self, wrap="none", cursor="arrow", height=self.ROWS)
        self.text.pack(fill="both", expand=True)
        self.text.tag_configure("dim", foreground=DIM)
        self.text.tag_configure("changed", foreground=BAD)
        self.text.tag_configure("chosen", background="#2f5f99")
        self.text.bind("<Button-1>", self.click)
        self.text.bind("<MouseWheel>", lambda e: self.move(-0.15 if e.delta > 0 else 0.15))
        self.text.bind("<Button-4>", lambda e: self.move(-0.15))
        self.text.bind("<Button-5>", lambda e: self.move(0.15))
        self.text.bind("<Key>", lambda e: "break")
        self.info = ttk.Label(self, font=MONO, style="Dim.TLabel", justify="left")
        self.info.pack(anchor="w", pady=(6, 0))
        self.chosen = 0

    def go(self, address, remember=True):
        if remember and self.address:
            self.history.append(self.chosen)
        self.address, self.chosen, self.data = address & ~15, address, b""
        self.where.set(self.app.format_address(address))
        self.app.open_tab(self)

    def go_text(self):
        try:
            self.go(self.app.parse_address(self.where.get()))
        except ValueError:
            self.app.say("That isn't an address", WARN)

    def back(self):
        if self.history:
            self.go(self.history.pop(), False)

    def move(self, pages):
        self.address = max(0, self.address + int(pages * self.ROWS) * 16)
        self.data = b""
        return "break"

    def refresh(self, client):
        address = self.address
        if address:
            data = client.read(address, self.ROWS * 16)
            self.app.jobs.put(lambda: self.show(address, data))

    def show(self, address, data):
        if address != self.address:
            return
        old = self.data if len(self.data) == len(data) else data
        self.data, text = data, self.text
        text.delete("1.0", "end")
        for row in range(0, len(data), 16):
            text.insert("end", "%-16s  " % self.app.format_address(address + row), "dim")
            for i in range(row, row + 16):
                tags = ("chosen",) if address + i == self.chosen else ("changed",) if old[i] != data[i] else ()
                text.insert("end", "%02X" % data[i], tags)
                text.insert("end", "  " if i % 8 == 7 else " ")
            text.insert("end", "".join(chr(b) if 32 <= b < 127 else "." for b in data[row:row + 16]) + "\n", "dim")
        at = self.chosen - address
        if 0 <= at <= len(data) - 8:
            values = ["%s %s" % (t, core.format_value(t, core.unpack_value(t, int.from_bytes(data[at:at + 8], "little")))) for t in ("u8", "s16", "s32", "s64", "f32", "f64")]
            self.info.config(text="%s    %s    pointer %X" % (self.app.format_address(self.chosen), "    ".join(values), int.from_bytes(data[at:at + 8], "little")))

    def click(self, event):
        line, column = map(int, self.text.index("@%d,%d" % (event.x, event.y)).split("."))
        column -= 18
        i = column // 3 if column < 25 else 8 + (column - 25) // 3
        if 0 <= i < 16 and (line - 1) * 16 < len(self.data):
            self.chosen = self.address + (line - 1) * 16 + i
            self.where.set(self.app.format_address(self.chosen))
            self.show(self.address, self.data)

    def follow(self):
        at = (self.chosen & ~7) - self.address
        if 0 <= at <= len(self.data) - 8:
            self.go(int.from_bytes(self.data[at:at + 8], "little"))

    def write(self):
        def check(r):
            if r["type"] == "Hex Bytes":
                return bytes.fromhex(r["value"])
            type_ = TYPE_OF[r["type"]]
            return core.pack_value(type_, core.parse_value(type_, r["value"])).to_bytes(8, "little")[:core.SIZES[type_]]
        result = Dialog(self.app, "Write To %s" % self.app.format_address(self.chosen), [("type", "Type", TYPE_NAMES["s32"], list(TYPE_OF) + ["Hex Bytes"]), ("value", "Value", "", None)], check=check).result
        if result:
            self.app.quick(lambda: self.app.client.write(self.chosen, result))

    def add(self):
        if self.app.client and self.chosen:
            self.app.search.add_entry("No Name", self.chosen, [], "s32")
            self.app.say("Added to the address list", GOOD)


# ================================================================ code

class CodeTab(ttk.Frame):
    ROWS = 34

    def __init__(self, app):
        super().__init__(app.tabs, padding=10)
        self.app, self.offset, self.history, self.trace_window = app, 0, [], None
        self.changes = {}  # offset -> original word, of what was written here
        bar = ttk.Frame(self)
        bar.pack(fill="x", pady=(0, 6))
        self.where, self.find = tk.StringVar(), tk.StringVar()
        ttk.Label(bar, text="Address").pack(side="left")
        entry = ttk.Entry(bar, textvariable=self.where, width=18, font=MONO)
        entry.pack(side="left", padx=8)
        entry.bind("<Return>", lambda e: self.go_text())
        for text, command in (("Go", self.go_text), ("Back", self.back)):
            ttk.Button(bar, text=text, command=command).pack(side="left", padx=(0, 6))
        self.kind = tk.StringVar(value="Text")
        ttk.Combobox(bar, textvariable=self.kind, values=["Text", "Pattern (AOB)", "Instructions", "Object Offset"], state="readonly", width=14).pack(side="left", padx=(18, 6))
        entry = ttk.Entry(bar, textvariable=self.find, width=40, font=MONO)
        entry.pack(side="left", fill="x", expand=True)
        entry.bind("<Return>", lambda e: self.search())
        ttk.Button(bar, text="Search", style="Main.TButton", command=self.search).pack(side="left", padx=(6, 0))

        panes = ttk.PanedWindow(self, orient="horizontal")
        panes.pack(fill="both", expand=True)
        left, right = ttk.Frame(panes), ttk.Frame(panes, padding=(10, 0, 0, 0))
        panes.add(left, weight=5)
        panes.add(right, weight=3)
        frame, self.view = make_tree(left, [("address", "Offset", 90), ("bytes", "Bytes", 100), ("name", "Instruction", 80), ("operands", "", 250), ("comment", "", 180)], self.ROWS, True, mode="extended")
        frame.pack(fill="both", expand=True)
        self.view.tag_configure("changed", foreground=BAD)
        self.view.tag_configure("jump", foreground="#8cc4ff")
        self.view.tag_configure("end", foreground=WARN)
        self.view.bind("<Double-1>", lambda e: self.follow())
        for keys, rows in (("<MouseWheel>", None), ("<Button-4>", -4), ("<Button-5>", 4), ("<Prior>", -28), ("<Next>", 28)):
            self.view.bind(keys, lambda e, r=rows: self.scroll(r if r is not None else -4 if e.delta > 0 else 4))
        bind_menu(self.view, [("Follow Jump", self.follow), ("Who Uses This", self.show_xrefs), ("Go To Start Of Function", self.go_start), None,
                              ("Set Breakpoint", self.set_breakpoint), ("Trace (Show Registers)", self.trace), ("Edit Instruction", self.edit), ("Turn Into NOP", self.nop), ("Restore Original", self.restore), None,
                              ("Copy Pattern (AOB)", self.copy_signature), ("Copy Lines", self.copy), None, ("Add Patch To Trainer", self.patch_to_trainer), ("Add Hook To Trainer", self.hook_to_trainer)])
        self.found = ttk.Label(right, text="Results", style="Dim.TLabel", wraplength=380, justify="left")
        self.found.pack(anchor="w", pady=(0, 4))
        frame, self.results = make_tree(right, [("address", "Offset", 90), ("text", "", 300)], mono=True)
        frame.pack(fill="both", expand=True)
        self.results.bind("<Double-1>", lambda e: self.open_result())

    def game_changed(self):
        self.changes.clear()
        self.view.delete(*self.view.get_children())
        self.results.delete(*self.results.get_children())

    # ---- the list of instructions

    def go(self, offset, remember=True):
        def use(code):
            if not 0 <= offset < code.code_size:
                return self.app.say("That isn't in the game's code", WARN)
            if remember and self.view.get_children():
                self.history.append(self.offset)
            self.offset = offset & ~3
            self.where.set("%X" % self.offset)
            self.app.open_tab(self)
            self.show(max(0, self.offset - 24), self.offset)
        self.app.with_code(use)

    def go_text(self):
        try:
            address = self.app.parse_address(self.where.get())
        except ValueError:
            return self.app.say("That isn't an address", WARN)
        self.go(address - (self.app.client.main if self.app.client else 0))

    def back(self):
        if self.history:
            self.go(self.history.pop(), False)

    def show(self, top, chosen=None):
        code, client = self.app.code, self.app.client
        count = min(self.ROWS, (code.code_size - top) // 4)
        original, live = code.data[top:top + count * 4], None
        if client:
            try:
                live = client.read(client.main + top, count * 4)
            except (TalError, OSError):
                pass
        lines = code.disassemble(top, count, live or original)
        self.top = top
        self.view.delete(*self.view.get_children())
        where, target = code.references()
        for offset, word, name, operands in lines:
            comment = ""
            if m := re.search(r"#(?:0x)?([0-9a-f]+)$", operands):
                if name in core.BRANCHES or name.startswith("b."):
                    operands = operands[:m.start()] + m.group(1).upper()
            if word >> 26 != 5 and name in ("add", "ldr", "str", "ldrb", "ldrsw") and code.word(offset) == word:
                comment = self.get_data_comment(code, offset)
            tags = ["changed"] if word != code.word(offset) else ["end"] if name == "ret" else ["jump"] if name in core.BRANCHES or name.startswith("b.") or name in ("blr", "br") else []
            self.view.insert("", "end", iid=str(offset), values=("%X" % offset, "%08X" % int.from_bytes(word.to_bytes(4, "little"), "big"), name, operands, comment), tags=tags)
        if chosen is not None and self.view.exists(str(chosen)):
            self.view.selection_set(str(chosen))
            self.view.focus(str(chosen))

    def get_data_comment(self, code, offset):
        if not hasattr(code, "by_place"):
            where, target = code.references()
            order = np.argsort(where)
            code.by_place = where[order], target[order]
        where, target = code.by_place
        i = np.searchsorted(where, offset)
        if i >= len(where) or where[i] != offset:
            return ""
        place = int(target[i])
        if code.code_size <= place < len(code.data):
            text = code.data[place:place + 60].split(b"\0")[0]
            if len(text) >= 4 and all(32 <= b < 127 for b in text):
                return '"%s"' % text.decode()
        return "main+%X" % place

    def scroll(self, rows):
        if self.app.code and self.view.get_children():
            last = self.app.code.code_size - self.ROWS * 4
            self.show(max(0, min(self.top + rows * 4, last)), self.chosen())
        return "break"

    def chosen(self):
        items = self.view.selection()
        return int(items[0]) if items else None

    def follow(self):
        offset = self.chosen()
        if offset is None:
            return
        values = self.view.item(str(offset), "values")
        if core.is_branch(values[2]):
            self.go(int(values[3].split(",")[-1].strip().lstrip("#").replace("0x", ""), 16))
        elif values[4].startswith("main+"):
            self.app.memory.go(self.app.client.main + int(values[4][5:], 16))

    def go_start(self):
        if self.chosen() is not None:
            self.go(self.app.code.function_start(self.chosen()))

    def copy(self):
        text = "\n".join("  ".join(str(v) for v in self.view.item(i, "values")[:4]) for i in self.view.selection())
        self.clipboard_clear()
        self.clipboard_append(text)

    # ---- results

    def show_results(self, title, rows):
        """rows: [(offset, text)]"""
        self.found.config(text=title)
        self.results.delete(*self.results.get_children())
        for offset, text in rows[:2000]:
            self.results.insert("", "end", values=("%X" % offset, text))
        self.app.open_tab(self)

    def open_result(self):
        items = self.results.selection()
        if not items:
            return
        offset = int(self.results.item(items[0], "values")[0], 16)
        if offset < self.app.code.code_size:
            return self.go(offset)
        self.show_xrefs(offset)

    def describe(self, code, offsets):
        return [(o, "%s %s" % code.disassemble(o, 1)[0][2:]) for o in offsets]

    def search(self):
        text, kind = self.find.get().strip(), self.kind.get()
        if not text:
            return

        def use(code):
            def work():
                if kind == "Text":
                    rows = [(o, s) for o, s in code.strings(text)]
                    return "%d texts. Double-click one to see the code that uses it" % len(rows), rows
                if kind == "Pattern (AOB)":
                    offsets = code.find(text)
                elif kind == "Instructions":
                    words = core.assemble(text, 0)
                    offsets = code.find(" ".join("%02X" % b for w in words for b in w.to_bytes(4, "little")))
                else:
                    parts = text.replace("+", " ").split()
                    offsets = code.accesses(int(parts[0], 16), 4, True, True)
                return "%d places" % len(offsets), self.describe(code, offsets[:2000])
            self.app.job("Searching the code...", work, lambda r: self.show_results(*r), needs_client=False)
        self.app.with_code(use)

    def show_xrefs(self, offset=None):
        offset = self.chosen() if offset is None else offset
        if offset is None:
            return
        code = self.app.code
        rows = [(at, "%-5s in %X" % (kind, code.function_start(at))) for at, kind in code.xrefs(offset)]
        self.show_results("%d places use %X" % (len(rows), offset), rows)
        if not rows:
            self.app.say("Nothing uses this address directly. It may be called through a pointer", WARN)

    # ---- who writes

    def start_writers(self, address, type_):
        app = self.app

        def use(code):
            app.job("Looking for the object around the address...", lambda: core.find_objects(app.client, address), lambda objects: self.choose_object(code, address, type_, objects))
        app.with_code(use)

    def choose_object(self, code, address, type_, objects):
        window = tk.Toplevel(self.app, bg=BG, padx=16, pady=14)
        window.title("Find What Writes To %s" % self.app.format_address(address))
        window.transient(self.app)
        window.geometry("+%d+%d" % (self.app.winfo_rootx() + 160, self.app.winfo_rooty() + 100))
        ttk.Label(window, wraplength=560, justify="left", style="Dim.TLabel",
                  text="Games change a value with an instruction such as str w8, [x0, #0x3C]. Choose the offset of the value in its object (the first ones are the most likely), press "
                       "Start and make the value change in the game until it's done. Hooks go in and out of the code meanwhile, so save your game first.").pack(anchor="w")
        frame, view = make_tree(window, [("offset", "Offset", 90), ("object", "Object Starts At", 170), ("count", "Instructions To Test", 200)], 8, True)
        frame.pack(fill="both", pady=8)
        size, kind = core.SIZES[type_], "f" if type_[0] == "f" else None
        for start, offset, _ in objects:
            count = len(code.accesses(offset, size, True, False, kind))
            if not view.exists(str(offset)):
                view.insert("", "end", iid=str(offset), values=("%X" % offset, self.app.format_address(start), count))
        row = ttk.Frame(window)
        row.pack(fill="x")
        manual, reads, seconds = tk.StringVar(), tk.BooleanVar(), tk.StringVar(value="2")
        for label, var in (("Or Offset (Hex)", manual), ("Seconds For Each Group", seconds)):
            ttk.Label(row, text=label).pack(side="left")
            ttk.Entry(row, textvariable=var, width=8).pack(side="left", padx=(6, 14))
        ttk.Checkbutton(row, text="Reads Too", variable=reads).pack(side="left")

        def start():
            try:
                chosen = int(manual.get(), 16) if manual.get().strip() else int(view.selection()[0])
                wait = min(30.0, max(0.3, float(seconds.get().replace(",", "."))))
            except (ValueError, IndexError):
                return self.app.say("Choose an offset in the list, or enter one", WARN)
            window.destroy()
            self.run_writers(code, address, size, chosen, reads.get(), kind, wait)
        ttk.Button(row, text="Start", style="Main.TButton", command=start).pack(side="right")
        first = view.get_children()
        if first:
            view.selection_set(first[0])

    def run_writers(self, code, address, size, offset, reads, kind, seconds):
        app = self.app
        if app.debugger.has_breakpoints():
            return app.say("This uses the same hooks as breakpoints. Delete those in the Debugger tab first", WARN)
        candidates = code.accesses(offset, size, True, reads, kind)
        if not candidates:
            return app.say("No instruction uses that offset", WARN)

        def work():
            return core.find_writers(app.client, code, address, size, candidates, seconds, app.report, app.is_cancelled)

        def done(result):
            records, skipped = result
            rows = [(r["offset"], "%-28s %d times" % (" ".join(code.disassemble(r["offset"], 1)[0][2:]), r["matched"])) for r in sorted(records, key=lambda r: -r["matched"])]
            self.show_results("%d of %d instructions used it%s" % (len(rows), len(candidates), ", %d couldn't be tested" % skipped if skipped else ""), rows)
            if rows:
                self.go(rows[0][0])
            else:
                app.say("None of them used it. Did the value change meanwhile? Try another offset", WARN)
        app.job("Testing %d instructions. Make the value change in the game now!" % len(candidates), work, done)

    def set_breakpoint(self):
        if self.chosen() is not None:
            self.app.debugger.add_breakpoint(self.chosen())

    # ---- trace

    def trace(self):
        offset, app = self.chosen(), self.app
        if offset is None or not app.client:
            return
        access = core.decode_access(app.code.word(offset))
        if self.trace_window and self.trace_window.winfo_exists():
            self.trace_window.destroy()
        slots = []

        def start():
            slots.append(max(0, app.client.trace_slots() - 1))
            app.client.trace_on(slots[0], app.client.main + offset, access and access[0])
        if app.quick(start):
            self.trace_window = TraceWindow(app, offset, access, slots[0])

    # ---- changes

    def write(self, offset, words):
        app = self.app
        data = b"".join(w.to_bytes(4, "little") for w in words)
        for i in range(len(words)):
            self.changes.setdefault(offset + i * 4, app.code.word(offset + i * 4))
        if app.quick(lambda: app.client.write(app.client.main + offset, data)):
            self.show(self.top, offset) if hasattr(self, "top") else self.go(offset)

    def edit(self):
        offset = self.chosen()
        if offset is None:
            return
        values = self.view.item(str(offset), "values")

        def check(r):
            # branches are shown without #0x
            text = re.sub(r"^(\s*(?:b|bl|b\.\w+|cbn?z|tbn?z%s)\s.*?)([0-9A-Fa-f]+)$" % ("|bl?[a-z]{2}" if core.BITS == 32 else ""), r"\1#0x\2", r["text"])
            return core.assemble(text, offset)
        words = Dialog(self.app, "Edit %X" % offset, [("text", "Instructions", "%s %s" % (values[2], values[3]), None)], hint="Several instructions are separated by ; and replace the ones that follow", check=check).result
        if words:
            self.write(offset, words)

    def nop(self):
        for item in self.view.selection():
            self.write(int(item), [core.nop()])

    def restore(self):
        for item in self.view.selection():
            self.write(int(item), [self.app.code.word(int(item))])

    def copy_signature(self):
        offset = self.chosen()
        if offset is None:
            return
        result = self.app.code.signature(offset)
        if not result:
            return self.app.say("There is no pattern that is only there", WARN)
        self.clipboard_clear()
        self.clipboard_append(result[0])
        self.app.say("Copied. The instruction is %d bytes after the start: %s" % (result[1], result[0]), GOOD)

    def site(self, offset):
        pattern, delta = self.app.code.signature(offset) or ("", 0)
        return {"offset": offset, "pattern": pattern, "delta": delta}

    def patch_to_trainer(self):
        """What was changed in the chosen lines, or a nop if nothing was."""
        items = [int(i) for i in self.view.selection()]
        if not items:
            return
        app, code = self.app, self.app.code
        count = (max(items) - min(items)) // 4 + 1
        original = code.data[min(items):min(items) + count * 4]
        live = original
        if app.client:
            try:
                live = app.client.read(app.client.main + min(items), count * 4)
            except (TalError, OSError):
                pass
        if live == original:
            live = core.nop().to_bytes(4, "little") * count
        text = "; ".join(" ".join(line[2:]) for line in code.disassemble(min(items), count, live))
        action = dict(self.site(min(items)), kind="patch", off=original.hex().upper(), on=live.hex().upper(), asm=text)
        app.trainer.add_cheat(Cheat("New Patch", actions=[action]))

    def hook_to_trainer(self):
        offset, app = self.chosen(), self.app
        if offset is None:
            return
        cheat = Cheat("New Hook")
        action = dict(self.site(offset), kind="cave", original=app.code.word(offset), asm="original")
        if HookEditor(app, cheat, action).ok:
            cheat.actions.append(action)
            app.trainer.add_cheat(cheat)


class TraceWindow(tk.Toplevel):
    def __init__(self, app, offset, access, slot):
        super().__init__(app, bg=BG, padx=14, pady=12)
        self.app, self.offset, self.slot, self.is_open = app, offset, slot, True
        self.title("Trace %X" % offset)
        self.head = ttk.Label(self, style="Title.TLabel")
        self.head.pack(anchor="w")
        ttk.Label(self, text="  ".join(app.code.disassemble(offset, 1)[0][2:]), font=MONO).pack(anchor="w", pady=(2, 6))
        self.registers = make_text(self, width=92, height=17)
        self.registers.pack()
        if access:
            ttk.Label(self, text="Addresses It Uses (Double-Click To Add To The List)", style="Dim.TLabel").pack(anchor="w", pady=(8, 2))
            frame, self.uses = make_tree(self, [("address", "Address", 200), ("count", "Times", 120)], 6, True)
            frame.pack(fill="x")
            self.uses.bind("<Double-1>", lambda e: [app.search.add_entry("No Name", int(i), [], "f32" if access[2] else "s32") for i in self.uses.selection()])
        else:
            self.uses = None
        self.protocol("WM_DELETE_WINDOW", self.destroy)
        threading.Thread(target=self.loop, args=(app.client,), daemon=True).start()

    def destroy(self):
        if self.is_open:
            self.is_open = False
            if self.app.client:
                self.app.quick(lambda: self.app.client.trace_off(self.slot))
        super().destroy()

    def loop(self, client):
        while self.is_open:
            try:
                record = client.traces(self.slot, 1)[0]
            except (TalError, OSError):
                break
            self.app.jobs.put(lambda r=record: self.is_open and self.show(r))
            time.sleep(0.4)

    def show(self, r):
        self.head.config(text="%d Hits" % r["hits"])
        lines = []
        names = ["X%d" % i for i in range(31)] + ["SP"]
        values = r["x"] + [r["sp"]]
        if core.BITS == 32:
            names = [n.upper() for n in core.register_names()]
        for row in range(11):
            lines.append("  ".join("%-3s %-16s" % (names[i], self.app.format_address(values[i])) for i in range(row, len(names), 11)))
        lines.append("")
        for row in range(4):
            lines.append("  ".join("S%-2d %-12s" % (i, core.format_value("f32", core.unpack_value("f32", r["d"][i]))) for i in range(row, 16, 4)))
        self.registers.delete("1.0", "end")
        self.registers.insert("1.0", "\n".join(lines))
        if self.uses:
            chosen = self.uses.selection()
            self.uses.delete(*self.uses.get_children())
            for address, count in sorted(r["uses"], key=lambda u: -u[1]):
                self.uses.insert("", "end", iid=str(address), values=(self.app.format_address(address), count))
            self.uses.selection_set([c for c in chosen if self.uses.exists(c)])


# ================================================================ debugger

class DebugTab(ttk.Frame):
    """Breakpoints on code, and on addresses that something writes or reads. All of them are in the game's own process, nothing else of the console stops."""

    def __init__(self, app):
        super().__init__(app.tabs, padding=10)
        self.app, self.points, self.steps, self.stop, self.edited, self.last_number, self.turn = app, [], [], None, False, 0, 0
        bar = ttk.Frame(self)
        bar.pack(fill="x", pady=(0, 8))
        self.buttons = []
        for text, key, command in (("Continue (F9)", "<F9>", self.resume), ("Step Into (F7)", "<F7>", lambda: self.step(False)), ("Step Over (F8)", "<F8>", lambda: self.step(True)), ("Step Out", None, self.step_out)):
            button = ttk.Button(bar, text=text, command=command, state="disabled")
            button.pack(side="left", padx=(0, 6))
            self.buttons.append(button)
            if key:
                app.bind(key, lambda e, c=command: c())
        self.label = ttk.Label(bar, text="Running", style="Title.TLabel")
        self.label.pack(side="left", padx=12)
        for text, command in (("Clear All", self.clear_all), ("Delete", self.delete), ("On Address...", self.ask_watch), ("On Code...", self.ask_breakpoint)):
            ttk.Button(bar, text=text, command=command).pack(side="right", padx=(6, 0))
        ttk.Label(bar, text="New Breakpoint", style="Dim.TLabel").pack(side="right")

        panes = ttk.PanedWindow(self, orient="horizontal")
        panes.pack(fill="both", expand=True)
        left, right = ttk.Frame(panes), ttk.Frame(panes, padding=(10, 0, 0, 0))
        panes.add(left, weight=5)
        panes.add(right, weight=3)
        frame, self.code = make_tree(left, [("mark", "", 26), ("address", "Offset", 90), ("name", "Instruction", 80), ("operands", "", 250), ("comment", "", 160)], 13, True)
        frame.pack(fill="both", expand=True)
        self.code.tag_configure("now", background="#4d4420", foreground="white")
        self.code.tag_configure("changed", foreground=BAD)
        self.code.bind("<Double-1>", lambda e: self.open_code())
        bind_menu(self.code, [("Show In Code Tab", self.open_code), ("Run To Here", self.run_to), ("Set Breakpoint", lambda: self.selected_offset() is not None and self.add_breakpoint(self.selected_offset()))])
        ttk.Label(left, text="Breakpoints", style="Title.TLabel").pack(anchor="w", pady=(8, 4))
        frame, self.list = make_tree(left, [("kind", "Kind", 130), ("where", "Where", 190), ("what", "", 250), ("hits", "Hits", 70)], 5)
        frame.pack(fill="both")
        self.list.bind("<<TreeviewSelect>>", lambda e: self.show_hits())
        self.list.bind("<Delete>", lambda e: self.delete())
        self.hits_title = ttk.Label(left, text="Code That Used The Address", style="Title.TLabel")
        self.hits_title.pack(anchor="w", pady=(8, 4))
        frame, self.hits = make_tree(left, [("offset", "Offset", 110), ("what", "Instruction", 240), ("count", "Times", 70), ("caller", "Called From", 130)], 6, True)
        frame.pack(fill="both")
        self.hits.bind("<Double-1>", lambda e: self.open_hit())
        bind_menu(self.hits, [("Show In Code Tab", self.open_hit), ("Set Breakpoint", self.break_at_hit), ("Show Registers", self.show_hit_registers)])

        self.registers_title = ttk.Label(right, text="Registers", style="Title.TLabel")
        self.registers_title.pack(anchor="w", pady=(0, 4))
        frame, self.registers = make_tree(right, [("name", "", 50), ("value", "Value", 170), ("info", "", 130)], 20, True)
        frame.pack(fill="both", expand=True)
        self.registers.tag_configure("changed", foreground=BAD)
        self.registers.bind("<Double-1>", lambda e: self.edit_register())
        bind_menu(self.registers, [("Change", self.edit_register), ("Browse Memory", self.browse_register), ("Add To Address List", self.list_register)])
        ttk.Label(right, text="Call Stack", style="Title.TLabel").pack(anchor="w", pady=(8, 4))
        frame, self.calls = make_tree(right, [("where", "Returns To", 200), ("function", "Function", 120)], 6, True)
        frame.pack(fill="both")
        self.calls.bind("<Double-1>", lambda e: self.open_call())
        self.old_registers, self.found = {}, {}
        threading.Thread(target=self.loop, daemon=True).start()

    # ---- breakpoints

    def has_breakpoints(self):
        return any(p["kind"] == "code" for p in self.points) or bool(self.steps)

    def slots(self):
        """The last hook is for trace windows, and the three before it for steps."""
        return self.app.client.trace_slots()

    def add_breakpoint(self, offset):
        app = self.app
        if any(p["kind"] == "code" and p["offset"] == offset for p in self.points):
            return app.say("There is already a breakpoint", WARN)

        def use(code):
            point = {"kind": "code", "offset": offset, "hits": 0}

            def start():
                used = {p["slot"] for p in self.points if p["kind"] == "code"}
                free = [s for s in range(self.slots() - 4) if s not in used]
                if not free:
                    raise TalError(5)
                point["slot"] = free[0]
                point["word"] = int.from_bytes(app.client.read(app.client.main + offset, 4), "little")
                app.client.stop()  # or it wouldn't stop, as if the pc was gone
                access = core.decode_access(point["word"])
                app.client.trace_on(point["slot"], app.client.main + offset, access and access[0], stops=True)
            if app.quick(start):
                self.points.append(point)
                app.open_tab(self)
                self.show_points()
                app.say("The game stops there the next time. Save it first, it can close if it's stopped for long", GOOD)
        app.with_code(use)

    def add_watch(self, address, size, reads, stops, name=""):
        app = self.app

        def use(code):
            used = {p["slot"] for p in self.points if p["kind"] != "code"}
            free = [s for s in range(core.WATCHES) if s not in used]
            if not free:
                return app.say("The console can watch %d addresses at once. Delete one first" % core.WATCHES, WARN)

            def start():
                app.client.stop()
                app.client.watch_on(free[0], address, size, reads, stops)
            if app.quick(start):
                self.points.append({"kind": "access" if reads else "write", "address": address, "size": size, "stops": stops, "name": name, "slot": free[0], "hits": 0})
                app.open_tab(self)
                self.show_points()
                self.list.selection_set(str(len(self.points) - 1))
                app.say("Now make the value change in the game" if not reads else "Listening. The code that reads the value shows up here", GOOD)
        app.with_code(use)

    def ask_breakpoint(self):
        def check(r):
            address = self.app.parse_address(r["address"])
            return (address - (self.app.client.main if self.app.client else 0),)
        if not self.app.client:
            return self.app.say("Connect to the console first", WARN)
        result = Dialog(self.app, "Breakpoint On Code", [("address", "Offset", "", None)], check=check).result
        if result:
            self.add_breakpoint(result[0])

    def ask_risk(self):
        return messagebox.askokcancel("TalNX2", "This protects the memory around the address, and that closed a game on a real console at the next change of the value.\n\n"
                                                "Find What Writes doesn't do that. Save your game before you go on.", icon="warning", default="cancel")

    def ask_watch(self):
        if not self.app.client:
            return self.app.say("Connect to the console first", WARN)
        if not self.ask_risk():
            return
        sizes = {"1 byte": 1, "2 bytes": 2, "4 bytes": 4, "8 bytes": 8}

        def check(r):
            return self.app.parse_address(r["address"]), sizes[r["size"]], r["kind"] == "Reads And Writes", r["stops"] == "Stop The Game"
        result = Dialog(self.app, "Breakpoint On An Address", [("address", "Address", "", None), ("size", "Size", "4 bytes", list(sizes)), ("kind", "Of", "Writes", ["Writes", "Reads And Writes"]),
                                                               ("stops", "Then", "Only List The Code", ["Only List The Code", "Stop The Game"])], check=check).result
        if result:
            self.add_watch(*result)

    def turn_off(self, point):
        client = self.app.client
        if client:
            client.trace_off(point["slot"]) if point["kind"] == "code" else client.watch_off(point["slot"])

    def selected_point(self):
        items = self.list.selection()
        return self.points[int(items[0])] if items and int(items[0]) < len(self.points) else None

    def delete(self):
        point = self.selected_point()
        if point:
            self.app.quick(lambda: self.turn_off(point))
            self.points.remove(point)
            self.show_points()

    def clear_all(self):
        client = self.app.client
        if client and (self.points or self.steps or self.stop):
            for work in [lambda p=p: self.turn_off(p) for p in self.points] + [self.remove_steps]:
                self.app.quick(work)
            if self.stop:
                self.app.quick(client.resume)
        self.game_changed()

    def disconnected(self):
        """The game goes on by itself after a few seconds."""
        self.game_changed()

    def game_changed(self):
        self.points, self.steps, self.found = [], [], {}
        self.show_points()
        self.show_running()

    def show_points(self):
        chosen = self.list.selection()
        self.list.delete(*self.list.get_children())
        for i, p in enumerate(self.points):
            if p["kind"] == "code":
                text = "Stop At Code", "main+%X" % p["offset"], " ".join(self.app.code.disassemble(p["offset"], 1, p["word"].to_bytes(4, "little"))[0][2:]) if self.app.code else ""
            else:
                text = ("Stop On " if p["stops"] else "List ") + ("Access" if p["kind"] == "access" else "Writes"), self.app.format_address(p["address"]), "%s  %d bytes" % (p["name"], p["size"])
            self.list.insert("", "end", iid=str(i), values=(*text, p["hits"]))
        self.list.selection_set([c for c in chosen if self.list.exists(c)])
        self.show_hits()

    # ---- what happens in the game

    def loop(self):
        """In the background. While the console has breakpoints that stop, it has to be asked all the time."""
        while True:
            time.sleep(0.12)
            app, client = self.app, self.app.client
            if not client or client.info.get("error") or not (self.points or self.steps or self.stop):
                continue
            self.turn += 1
            try:
                stop = client.stop()
                if (stop["number"] if stop else None) != (self.stop["number"] if self.stop else None):
                    app.jobs.put(lambda s=stop: self.show_stop(s))
                if self.turn % 4 == 0:
                    found = {p["slot"]: client.hits(p["slot"]) for p in list(self.points) if p["kind"] != "code"}
                    slots = [p["slot"] for p in self.points if p["kind"] == "code"]
                    records = client.traces(0, max(slots) + 1) if slots else []
                    app.jobs.put(lambda f=found, r=records: self.update_hits(f, r))
            except (TalError, OSError, ValueError):
                pass

    def update_hits(self, found, records):
        self.found = found
        for i, p in enumerate(self.points):
            hits = sum(h["count"] for h in found.get(p["slot"], [])) if p["kind"] != "code" else records[p["slot"]]["matched"] if p["slot"] < len(records) else 0
            if hits != p["hits"] and self.list.exists(str(i)):
                p["hits"] = hits
                self.list.set(str(i), "hits", hits)
        self.show_hits()

    def show_hits(self):
        point = self.selected_point()
        hits = self.found.get(point["slot"], []) if point and point["kind"] != "code" else []
        rows = {}
        for h in sorted(hits, key=lambda h: -h["count"]):
            text = " ".join(self.app.code.disassemble(0, 1, h["code"].to_bytes(4, "little"))[0][2:]) if self.app.code else ""
            rows[str(h["pc"])] = (self.app.format_address(h["pc"]), text, h["count"], self.app.format_address(h["x"][30]))
        # without a jump of the selection
        for item in self.hits.get_children():
            if item not in rows:
                self.hits.delete(item)
        for i, (item, values) in enumerate(rows.items()):
            if self.hits.exists(item):
                if [str(v) for v in self.hits.item(item, "values")] != [str(v) for v in values]:
                    self.hits.item(item, values=values)
                self.hits.move(item, "", i)
            else:
                self.hits.insert("", i, iid=item, values=values)

    def selected_hit(self):
        items, point = self.hits.selection(), self.selected_point()
        return next((h for h in self.found.get(point["slot"], []) if str(h["pc"]) == items[0]), None) if items and point else None

    def to_offset(self, address):
        offset = address - self.app.client.main if self.app.client else -1
        if self.app.code and 0 <= offset < self.app.code.code_size:
            return offset
        self.app.say("This is in another module of the game, such as the SDK's copy functions. See Called From for the game's own code", WARN)
        return None

    def open_hit(self):
        hit = self.selected_hit()
        if hit and self.to_offset(hit["pc"]) is not None:
            self.app.asm.go(self.to_offset(hit["pc"]))
        elif hit and 0 <= hit["x"][30] - 4 - self.app.client.main < self.app.code.code_size:
            self.app.asm.go(hit["x"][30] - 4 - self.app.client.main)

    def break_at_hit(self):
        hit = self.selected_hit()
        if hit and self.to_offset(hit["pc"]) is not None:
            self.add_breakpoint(self.to_offset(hit["pc"]))

    def show_hit_registers(self):
        hit = self.selected_hit()
        if hit and not self.stop:
            self.registers_title.config(text="Registers At The Last Hit Of %s" % self.app.format_address(hit["pc"]))
            self.fill_registers(hit["x"], hit["sp"], None, None)

    # ---- a stopped thread

    def show_running(self):
        self.stop, self.edited = None, False
        self.label.config(text="Running", foreground=TEXT)
        for button in self.buttons:
            button.config(state="disabled")
        for item in self.code.get_children():
            self.code.item(item, tags=())
            self.code.set(item, "mark", "")
        self.calls.delete(*self.calls.get_children())

    def show_stop(self, stop):
        if stop is None:
            return self.show_running()
        if stop["number"] == self.last_number:
            return
        self.stop, self.last_number, self.edited = stop, stop["number"], False
        self.app.quick(self.remove_steps)
        self.app.open_tab(self)
        where = self.app.format_address(stop["next"])
        self.label.config(text="Stopped At %s%s" % (where, ", After A Use Of %s" % self.app.format_address(stop["address"]) if stop["kind"] else ""), foreground=WARN)
        for button in self.buttons:
            button.config(state="normal")
        self.show_code(stop["next"])
        self.registers_title.config(text="Registers")
        self.fill_registers(stop["x"], stop["sp"], stop["flags"], stop["q"])
        self.calls.delete(*self.calls.get_children())
        # a function that didn't store it yet has it in x30
        if self.is_early(stop) and stop["calls"][:1] != [stop["x"][30]]:
            stop["calls"] = [stop["x"][30], *stop["calls"]]
        for i, address in enumerate(stop["calls"]):
            offset = address - self.app.client.main
            inside = self.app.code and 0 <= offset < self.app.code.code_size
            self.calls.insert("", "end", iid=str(i), values=(self.app.format_address(address), "%X" % self.app.code.function_start(offset - 4) if inside else ""))

    def live_word(self, address):
        """The instruction, and not the jump of a breakpoint that is there."""
        offset = address - self.app.client.main
        for p in self.points:
            if p["kind"] == "code" and p["offset"] == offset:
                return p["word"]
        return int.from_bytes(self.app.client.read(address, 4, True), "little")

    def show_code(self, address):
        self.code.delete(*self.code.get_children())
        client, code = self.app.client, self.app.code
        start = address - 6 * 4
        try:
            data = bytearray(client.read(start, 20 * 4))
        except (TalError, OSError):
            return
        for p in self.points:
            at = client.main + p["offset"] - start if p["kind"] == "code" else -1
            if 0 <= at < len(data):
                data[at:at + 4] = p["word"].to_bytes(4, "little")
        for at, word, name, operands in code.disassemble(start - client.main, 20, bytes(data)):
            where = client.main + at
            if name in core.BRANCHES or name.startswith("b."):
                operands = re.sub(r"#(?:0x)?(-?[0-9a-f]+)$", lambda m: m.group(1).upper(), operands)
            comment = self.app.asm.get_data_comment(code, at) if 0 <= at < code.code_size and code.word(at) == word else ""
            marks = "\u25cf" if any(p["kind"] == "code" and p["offset"] == at for p in self.points) else ""
            self.code.insert("", "end", iid=str(where), values=("\u25b6" if where == address else marks, self.app.format_address(where).replace("main+", ""), name, operands, comment),
                             tags=("now",) if where == address else ())
        self.code.see(str(address))

    def fill_registers(self, x, sp, flags, q):
        rows = [("X%d" % i, x[i], self.describe(x[i])) for i in range(31)] + [("SP", sp, "")]
        if flags is not None:
            rows.append(("NZCV", flags >> 28 & 15, " ".join(n for n, bit in zip("NZCV", (31, 30, 29, 28)) if flags >> bit & 1)))
        for i, value in enumerate(q or []):
            rows.append(("S%d" % i, value & 0xFFFFFFFF, core.format_value("f32", core.unpack_value("f32", value))))
        self.registers.delete(*self.registers.get_children())
        for name, value, info in rows:
            self.registers.insert("", "end", iid=name, values=(name, "%X" % value, info), tags=("changed",) if name in self.old_registers and self.old_registers[name] != value else ())
        self.old_registers = {name: value for name, value, _ in rows}

    def describe(self, value):
        text = self.app.format_address(value)
        if text.startswith("main+"):
            return text
        return str(value) if value < 1 << 31 else str(value - (1 << 64)) if value >> 63 else ""

    def selected_register(self):
        items = self.registers.selection()
        return items[0] if items else None

    def edit_register(self):
        name, stop = self.selected_register(), self.stop
        if not name:
            return
        if not stop or name in ("SP", "NZCV"):
            return self.app.say("Registers can only be changed while the game is stopped, and not this one" if stop else "Registers can only be changed while the game is stopped", WARN)
        i = int(name[1:])

        def check(r):
            if name[0] == "S":
                return (core.pack_value("f32", core.parse_value("f32", r["value"])),)
            text = r["value"].lower()
            return ((int(text, 0) if text.startswith(("0x", "-")) or r["base"] == "Decimal" else int(text, 16)) & 0xFFFFFFFFFFFFFFFF,)
        fields = [("value", "Value", core.format_value("f32", core.unpack_value("f32", stop["q"][i])) if name[0] == "S" else "%X" % stop["x"][i], None)]
        if name[0] == "X":
            fields.append(("base", "Written As", "Hex", ["Hex", "Decimal"]))
        result = Dialog(self.app, "Change %s" % name, fields, check=check).result
        if not result or self.stop is not stop:
            return
        if name[0] == "S":
            stop["q"][i] = stop["q"][i] & ~0xFFFFFFFF | result[0]
        else:
            stop["x"][i] = result[0]
        self.edited = True
        self.fill_registers(stop["x"], stop["sp"], stop["flags"], stop["q"])

    def register_value(self):
        name = self.selected_register()
        return int(self.registers.set(name, "value"), 16) if name and (name[0] == "X" or name == "SP") else None

    def browse_register(self):
        if self.register_value():
            self.app.memory.go(self.register_value())

    def list_register(self):
        if self.register_value() and self.app.client:
            self.app.search.add_entry(self.selected_register(), self.register_value(), [], "u32")

    def selected_offset(self):
        items = self.code.selection()
        return self.to_offset(int(items[0])) if items and self.app.client else None

    def open_code(self):
        if self.selected_offset() is not None:
            self.app.asm.go(self.selected_offset())

    def open_call(self):
        items = self.calls.selection()
        if items and self.stop:
            offset = self.to_offset(self.stop["calls"][int(items[0])] - 4)
            if offset is not None:
                self.app.asm.go(offset)

    # ---- going on

    def remove_steps(self):
        steps, self.steps = self.steps, []
        for slot in steps:
            try:
                self.app.client.trace_off(slot)
            except TalError:
                pass

    def resume(self):
        stop = self.stop
        if stop and self.app.quick(lambda: self.app.client.resume(stop if self.edited else None)):
            self.show_running()

    def go_to(self, address):
        """Runs until this thread gets there."""
        stop, app = self.stop, self.app

        def work():
            app.client.stop()
            if not any(p["kind"] == "code" and app.client.main + p["offset"] == address for p in self.points):
                # the one that the thread is in right now can't be used again yet
                self.turn_slot = (getattr(self, "turn_slot", 0) + 1) % 3
                slot = self.slots() - 2 - self.turn_slot
                app.client.trace_on(slot, address, stops=True, thread=stop["thread"])
                self.steps.append(slot)
            app.client.resume(stop if self.edited else None, stop["thread"])
        if stop and app.quick(work):
            self.show_running()
            self.label.config(text="Running To %s" % app.format_address(address))

    def step(self, over):
        stop = self.stop
        if not stop:
            return
        try:
            word = self.live_word(stop["next"])
        except (TalError, OSError) as error:
            return self.app.say(error, BAD)
        self.go_to(core.next_addresses(word, stop["next"], stop["x"], stop["flags"], over))

    def is_early(self, stop):
        """True before a function made its place on the stack, and in small ones without any."""
        offset, code = stop["next"] - self.app.client.main, self.app.code
        return 0 <= offset < code.code_size and not any(code.word(at) & 0xFFC003FF == 0x910003FD for at in range(code.function_start(offset), offset, 4))

    def step_out(self):
        stop = self.stop
        if not stop:
            return
        target = stop["calls"][0] if stop["calls"] else stop["x"][30]
        self.go_to(target)

    def run_to(self):
        items = self.code.selection()
        if self.stop and items:
            self.go_to(int(items[0]))


# ================================================================ pointers

class PointerTab(ttk.Frame):
    def __init__(self, app):
        super().__init__(app.tabs, padding=10)
        self.app, self.type, self.name, self.chains = app, "s32", "No Name", []
        bar = ttk.Frame(self)
        bar.pack(fill="x", pady=(0, 6))
        self.target, self.depth, self.largest = tk.StringVar(), tk.StringVar(value="4"), tk.StringVar(value="800")
        for label, var, width in (("Address", self.target, 20), ("Levels", self.depth, 5), ("Largest Offset (Hex)", self.largest, 8)):
            ttk.Label(bar, text=label).pack(side="left")
            ttk.Entry(bar, textvariable=var, width=width, font=MONO).pack(side="left", padx=(6, 14))
        ttk.Button(bar, text="Search", style="Main.TButton", command=self.search).pack(side="left")
        ttk.Button(bar, text="Keep Those That Reach The Address", command=self.check).pack(side="left", padx=6)
        ttk.Button(bar, text="Add To List", command=self.add).pack(side="right")
        self.info = ttk.Label(self, style="Dim.TLabel", wraplength=1100, justify="left",
                              text="Finds ways from the game's own data to the address, which work after a restart too. To be sure: restart the game, find the value again, enter its new address and press Keep.")
        self.info.pack(anchor="w", pady=(0, 6))
        frame, self.view = make_tree(self, [("chain", "Chain", 700), ("levels", "Levels", 80)], mono=True, mode="extended")
        frame.pack(fill="both", expand=True)
        self.view.bind("<Double-1>", lambda e: self.add())

    def set_target(self, address, type_, name):
        self.target.set("%X" % address)
        self.type, self.name = type_, name
        self.app.open_tab(self)

    def get_target(self):
        return self.app.parse_address(self.target.get())

    def search(self):
        app = self.app
        try:
            target, depth, largest = self.get_target(), min(8, int(self.depth.get())), int(self.largest.get(), 16)
        except ValueError:
            return app.say("Enter an address, the levels and the largest offset", WARN)
        app.job("Searching pointers. This takes a while in large games...", lambda: core.find_chains(app.client, target, depth, largest, progress=app.report, cancel=app.is_cancelled), self.show)

    def show(self, chains):
        self.chains = chains
        self.view.delete(*self.view.get_children())
        for i, (base, offsets) in enumerate(chains):
            self.view.insert("", "end", iid=str(i), values=("main+%X" % base + "".join(" > %s" % core.signed_hex(o) for o in offsets), len(offsets)))
        self.app.say("%d chains" % len(chains) if chains else "No chain found. Try more levels or a larger offset", GOOD if chains else WARN)

    def check(self):
        app = self.app
        try:
            target = self.get_target()
        except ValueError:
            return app.say("Enter the address where the value is now", WARN)

        def work():
            out = []
            for i, (base, offsets) in enumerate(self.chains):
                if app.is_cancelled():
                    raise Cancelled()
                if app.client.resolve(app.client.main + base, offsets) == target:
                    out.append((base, offsets))
                app.report((i + 1) / len(self.chains))
            return out
        app.job("Checking...", work, self.show)

    def add(self):
        if self.app.client:
            for item in self.view.selection():
                base, offsets = self.chains[int(item)]
                self.app.search.add_entry(self.name, self.app.client.main + base, offsets, self.type)
            self.app.say("Added to the address list", GOOD)


# ================================================================ trainer

class HookEditor(tk.Toplevel):
    """The code that runs instead of one instruction."""

    def __init__(self, app, cheat, action):
        super().__init__(app, bg=BG, padx=14, pady=12)
        self.app, self.cheat, self.action, self.ok = app, cheat, action, False
        self.title("Hook At %X" % action["offset"])
        self.transient(app)
        word = action["original"]
        line = ["", word, ".word", "%08X" % word]
        if app.code:
            line = app.code.disassemble(action["offset"], 1, word.to_bytes(4, "little"))[0]
        ttk.Label(self, text="Original:  %s %s" % tuple(line[2:]), font=MONO).pack(anchor="w")
        ttk.Label(self, style="Dim.TLabel", wraplength=640, justify="left", text="original = the replaced instruction.   return = back to the game.   ldr %s, {Name} loads a value that can be changed "
                  "in the menu.   bl main+0x1234 calls the game.   Registers other than the ones the game expects to change have to be saved." % ("r0" if core.BITS == 32 else "w8")).pack(anchor="w", pady=6)
        row = ttk.Frame(self)
        row.pack(fill="x", pady=(0, 6))
        ttk.Label(row, text="Template").pack(side="left")
        self.templates = self.make_templates(word)
        for name in self.templates:
            ttk.Button(row, text=name, command=lambda n=name: self.use(n)).pack(side="left", padx=(6, 0))
        self.text = make_text(self, width=84, height=18, undo=True)
        self.text.insert("1.0", action["asm"])
        self.text.pack(fill="both", expand=True)
        self.error = ttk.Label(self, foreground=BAD, wraplength=640)
        self.error.pack(anchor="w", pady=4)
        row = ttk.Frame(self)
        row.pack(fill="x")
        ttk.Button(row, text="Cancel", command=self.destroy).pack(side="right", padx=(6, 0))
        ttk.Button(row, text="Save", style="Main.TButton", command=self.save).pack(side="right")
        ttk.Button(row, text="Check", command=self.check).pack(side="left")
        self.geometry("+%d+%d" % (app.winfo_rootx() + 140, app.winfo_rooty() + 80))
        self.text.focus_set()
        self.grab_set()
        self.wait_window()

    @staticmethod
    def make_templates(word):
        """Code that fits the instruction."""
        out = {"Only Original": "original\nreturn\n"}
        if core.BITS == 32:
            return core.arm32.make_templates(word)
        access = core.decode_access(word)
        if not access or word & 0x3A000000 == 0x28000000 or access[0][5] not in (1, 2, 4, 8):
            return out
        (_, _, _, _, _, size), is_store, is_float = access
        rt = word & 31
        register = "%s%d" % (("d" if size == 8 else "s") if is_float else ("x" if size == 8 else "w"), rt)
        if rt == 31 and not is_float or is_float and size < 4:
            return out
        if is_store:
            out["Set Value"] = "// the game always stores this value\nldr %s, {Value}\noriginal\nreturn\n" % register
            if is_float:
                spare = register[0] + ("30" if rt != 30 else "29")
                out["Not Below"] = "// never lower than the value. uses %s, check that the game doesn't need it here\nldr %s, {Minimum}\nfmaxnm %s, %s, %s\noriginal\nreturn\n" % (spare, spare, register, register, spare)
                out["Multiply"] = "ldr %s, {Multiplier}\nfmul %s, %s, %s\noriginal\nreturn\n" % (spare, register, register, spare)
            else:
                spare = next(r for r in (9, 10, 11, 12) if r not in (rt, word >> 5 & 31, word >> 16 & 31 if access[0][2] != 31 else -1))
                name = register[0] + str(spare)
                out["Not Below"] = "// never lower than the value\nstr x%d, [sp, #-16]!\nldr %s, {Minimum}\ncmp %s, %s\nb.ge done\nmov %s, %s\ndone:\nldr x%d, [sp], #16\noriginal\nreturn\n" % (
                    spare, name, register, name, register, name, spare)
                if (word >> 5 & 31) == 31:
                    del out["Not Below"]
        else:
            out["Load Value"] = "// the game always reads this value\noriginal\nldr %s, {Value}\nreturn\n" % register
        return out

    def use(self, name):
        self.text.delete("1.0", "end")
        self.text.insert("1.0", self.templates[name])

    def check(self):
        """Adds values that are new, and returns if everything can be assembled."""
        text = self.text.get("1.0", "end").strip()
        types = {v.name: v.type for v in self.cheat.values}
        new = []
        for register, name in re.findall(r"ldrd?\s+([rwxsd])\d+\s*(?:,\s*r\d+\s*)?,\s*\{([^}]+)\}", text, re.I):
            if name not in types:
                types[name] = {"w": "s32", "r": "s32", "x": "s64", "s": "f32", "d": "f64"}[register.lower()]
                new.append(Value(name, types[name], 2 if name == "Multiplier" else 100 if types[name][0] == "s" else 100.0))
        try:
            cave = core.build_cave(text, types)
        except (ValueError, RuntimeError) as error:
            self.error.config(text=str(error), foreground=BAD)
            return None
        self.error.config(text="OK, %d words%s" % (len(cave.words), ". New values: " + ", ".join(v.name for v in new) if new else ""), foreground=GOOD)
        return text, new

    def save(self):
        result = self.check()
        if result:
            self.action["asm"], self.ok = result[0], True
            self.cheat.values += result[1]
            self.destroy()


class PromoWindow(tk.Toplevel):
    """The picture for a post, with a preview."""

    def __init__(self, app, trainer, icon=None):
        super().__init__(app, bg=BG, padx=16, pady=14)
        self.title("Promo Image")
        self.transient(app)
        self.app, self.trainer, self.icon, self.picture, self.image = app, trainer, icon, None, None
        self.zoom, self.x, self.y, self.dragged, self.waiting = 1.0, 0.5, 0.5, None, None
        row = ttk.Frame(self)
        row.pack(fill="x")
        ttk.Button(row, text="Choose Picture...", command=self.choose).pack(side="left")
        self.console = ttk.Button(row, text="From The Console", command=self.capture)
        self.console.pack(side="left", padx=6)
        ttk.Button(row, text="Choose Icon...", command=self.choose_icon).pack(side="left")
        self.colors = tk.StringVar(value=app.settings.get("promo_colors") if app.settings.get("promo_colors") in promo.COLORS else promo.COLORS[0])
        box = ttk.Combobox(row, textvariable=self.colors, values=promo.COLORS, state="readonly", width=7)
        box.pack(side="left", padx=(6, 0))
        box.bind("<<ComboboxSelected>>", lambda e: self.draw())
        ttk.Button(row, text="Save...", style="Main.TButton", command=self.save).pack(side="right")
        self.hint = ttk.Label(self, style="Dim.TLabel", justify="left")
        self.hint.pack(anchor="w", pady=(10, 8))
        self.width = min(1080, max(720, self.winfo_screenwidth() - 260))
        self.height = min(round(self.width * 0.6), self.winfo_screenheight() - 300)
        self.canvas = tk.Canvas(self, bg=PANEL, highlightthickness=0, width=self.width, height=self.height)
        self.canvas.pack()
        self.canvas.bind("<Button-1>", self.start_drag)
        self.canvas.bind("<B1-Motion>", self.drag)
        self.canvas.bind("<ButtonRelease-1>", lambda e: self.draw())
        self.canvas.bind("<MouseWheel>", lambda e: self.change_zoom(e.delta > 0))
        self.canvas.bind("<Button-4>", lambda e: self.change_zoom(True))
        self.canvas.bind("<Button-5>", lambda e: self.change_zoom(False))
        self.bind("<Escape>", lambda e: self.destroy())
        self.geometry("+%d+%d" % (app.winfo_rootx() + 60, max(0, app.winfo_rooty() + 20)))
        self.say("Choose a picture of the game to go with the icon, or take one from the console." if icon else "There is no icon of this game on the PC or in nx2-flow on the console. Choose one, and a picture if you like.")
        self.draw()

    def say(self, text, color=DIM):
        self.hint.config(text=text, foreground=color)

    def use(self, picture):
        self.picture, self.zoom, self.x, self.y = picture, 1.0, 0.5, 0.5
        self.say("Drag the picture to move it, and use the mouse wheel to make it larger.")
        self.draw()

    def ask(self, folder):
        path = filedialog.askopenfilename(parent=self, initialdir=os.path.join(os.path.dirname(HERE), folder), filetypes=[("Pictures", "*.jpg *.jpeg *.png *.webp *.bmp"), ("All Files", "*.*")])
        if path:
            try:
                return promo.open_picture(path)
            except (OSError, ValueError) as error:
                self.say(str(error), BAD)

    def choose(self):
        picture = self.ask("Screenshots")
        if picture:
            self.use(picture)

    def choose_icon(self):
        icon = self.ask("Icons")
        if icon:
            size = min(icon.size)
            self.icon = promo.crop(icon, (size, size))
            self.draw()

    def capture(self):
        client = self.app.client
        if not client:
            return self.say("Connect to the console first", WARN)

        def work():
            data = client.screenshot()
            folder = os.path.join(os.path.dirname(HERE), "Screenshots")
            path = os.path.join(folder, time.strftime("%Y-%m-%d %H.%M.%S.jpg"))
            try:
                os.makedirs(folder, exist_ok=True)
                with open(path, "wb") as f:
                    f.write(data)
                return promo.open_picture(path)
            except OSError as error:
                raise RuntimeError(str(error)) from None
        self.app.job("Taking a picture of the console's screen...", work, lambda picture: self.winfo_exists() and self.use(picture))
        self.show_problem()

    def show_problem(self):
        """What the main window says is behind this one."""
        if not self.winfo_exists():
            return
        if self.app.is_busy:
            self.say(self.app.status.cget("text"))
            self.after(100, self.show_problem)
        elif self.app.status.cget("text") != "Ready":
            self.say(self.app.status.cget("text"), BAD)

    def draw(self):
        if self.waiting:
            self.after_cancel(self.waiting)
        self.waiting = None
        try:
            self.image = promo.render(self.trainer, self.picture, self.zoom, self.x, self.y, self.colors.get(), self.icon)
        except (OSError, ValueError) as error:
            self.image = None
            return self.say(str(error), BAD)
        self.scale = min(self.width / self.image.width, self.height / self.image.height)
        small = self.image.resize((round(self.image.width * self.scale), round(self.image.height * self.scale)))
        self.left = (self.width - small.width) // 2
        self.preview = self.to_tk(small)
        self.canvas.delete("all")
        self.canvas.create_image(self.left, 0, image=self.preview, anchor="nw")

    @staticmethod
    def to_tk(image):
        return tk.PhotoImage(data=b"P6 %d %d 255\n" % image.size + image.tobytes())

    def draw_soon(self):
        """Once for many moves of the mouse."""
        if not self.waiting:
            self.waiting = self.after(20, self.draw)

    def start_drag(self, event):
        self.dragged = event.x, event.y

    def drag(self, event):
        if not self.picture or not self.image or not self.dragged:
            return
        dx, dy = event.x - self.dragged[0], event.y - self.dragged[1]
        self.dragged = event.x, event.y
        left, top, right, bottom = self.image.info["picture"]
        w, h = (right - left) * self.scale, (bottom - top) * self.scale
        # how large the whole picture would be in the preview
        fit = max(w / self.picture.width, h / self.picture.height) * self.zoom
        for name, moved, spare in (("x", dx, self.picture.width * fit - w), ("y", dy, self.picture.height * fit - h)):
            if spare > 1:
                setattr(self, name, min(1.0, max(0.0, getattr(self, name) - moved / spare)))
        self.draw_soon()

    def change_zoom(self, larger):
        if not self.picture or not self.image:
            return
        self.zoom = min(5.0, max(1.0, self.zoom * (1.1 if larger else 1 / 1.1)))
        self.draw_soon()

    def save(self):
        if not self.image:
            return
        self.draw()  # with the last move of the picture
        folder = publish.folder_of(self.trainer, os.path.join(os.path.dirname(HERE), "Publish"))
        try:
            os.makedirs(folder, exist_ok=True)
        except OSError as error:
            return self.say(str(error), BAD)
        path = filedialog.asksaveasfilename(parent=self, initialdir=folder, initialfile="Promo.jpg", defaultextension=".jpg", filetypes=[("JPEG", "*.jpg"), ("PNG", "*.png")])
        if not path:
            return
        try:
            promo.save(self.image, path)
        except (OSError, ValueError) as error:
            return self.say(str(error), BAD)
        self.app.settings["promo_colors"] = self.colors.get()
        self.app.save_settings()
        self.say("Saved %s" % path, GOOD)


class PortResults(tk.Toplevel):
    """What became of the cheats in another version of the game."""
    STATES = {port.SURE: ("Moved", ""), port.CHECK: ("Check it", "check"), port.MISSING: ("Not found", "missing")}

    def __init__(self, app, results):
        super().__init__(app, bg=BG, padx=16, pady=14)
        self.title("Cheats For The Running Version")
        self.transient(app)
        ttk.Label(self, text="The project of the other version stays as it is. Save this one under its own name. Moved means that the same code was found, not that the cheat was tried. "
                             "Try them all, first the ones to check. What wasn't found is left out.", style="Dim.TLabel", wraplength=780, justify="left").pack(anchor="w", pady=(0, 10))
        frame, view = make_tree(self, [("name", "Cheat", 240), ("state", "Result", 90), ("notes", "What To Look At", 480)], min(20, max(6, len(results))))
        view.tag_configure("check", foreground=WARN)
        view.tag_configure("missing", foreground=BAD)
        for name, state, notes in sorted(results, key=lambda r: (port.MISSING, port.CHECK, port.SURE).index(r[1])):
            text, tag = self.STATES[state]
            view.insert("", "end", values=(name, text, "; ".join(notes)), tags=(tag,))
        frame.pack(fill="both", expand=True)
        ttk.Button(self, text="OK", style="Main.TButton", command=self.destroy).pack(anchor="e", pady=(12, 0))
        self.bind("<Escape>", lambda e: self.destroy())
        self.geometry("+%d+%d" % (app.winfo_rootx() + 160, app.winfo_rooty() + 100))


class TrainerTab(ttk.Frame):
    def __init__(self, app):
        super().__init__(app.tabs, padding=10)
        self.app, self.trainer, self.path, self.is_changed = app, Trainer(), None, False
        self.sent = None  # names of the cheats that the console has
        self.moved_name = ""  # for the file, after its cheats were moved to another version. the project of the other one stays
        self.state = {}
        bar = ttk.Frame(self)
        bar.pack(fill="x", pady=(0, 8))
        for text, command in (("New", self.new), ("Open", self.open), ("Save", self.save), ("Export...", self.export), ("Publish...", self.show_publish)):
            self.last_button = ttk.Button(bar, text=text, command=command)
            self.last_button.pack(side="left", padx=(0, 6))
        self.publish_menu = make_menu(self, [("Files And Text For A Post", self.publish), ("Promo Image", self.make_promo)])
        ttk.Button(bar, text="Send To Console", command=lambda: self.send(True)).pack(side="right")
        ttk.Button(bar, text="Test On Console", style="Main.TButton", command=lambda: self.send(False)).pack(side="right", padx=6)
        self.version_text = tk.StringVar()
        self.title_text, self.author = tk.StringVar(), tk.StringVar(value=app.get_author())
        for label, var, width in (("Title", self.title_text, 22), ("Version", self.version_text, 7), ("Author", self.author, 12)):
            ttk.Label(bar, text=label).pack(side="left", padx=(12, 6))
            entry = ttk.Entry(bar, textvariable=var, width=width)
            entry.pack(side="left")
            if var is self.author:
                entry.bind("<KeyRelease>", lambda e: app.set_author(self.author.get()))
            var.trace_add("write", lambda *a: setattr(self, "is_changed", True))
        self.is_changed = False

        panes = ttk.PanedWindow(self, orient="horizontal")
        panes.pack(fill="both", expand=True)
        left, right = ttk.Frame(panes), ttk.Frame(panes, padding=(12, 0, 0, 0))
        panes.add(left, weight=5)
        panes.add(right, weight=4)
        frame, self.view = make_tree(left, [("state", "On", 60), ("info", "", 300)], tree=True)
        self.view.column("#0", width=280)
        self.view.heading("#0", text="Cheat", anchor="w")
        self.view.tag_configure("on", foreground=GOOD)
        self.view.tag_configure("error", foreground=BAD)
        self.view.tag_configure("value", foreground=DIM)
        frame.pack(fill="both", expand=True)
        self.view.bind("<<TreeviewSelect>>", lambda e: self.show_details())
        self.view.bind("<Double-1>", self.double_click)
        self.view.bind("<space>", lambda e: self.toggle())
        row = ttk.Frame(left)
        row.pack(fill="x", pady=(8, 0))
        for text, command in (("Add Cheat", lambda: self.add_cheat(Cheat())), ("Add Switch Inside", self.add_child), ("Up", lambda: self.move(-1)), ("Down", lambda: self.move(1)), ("Delete", self.delete), ("On/Off", self.toggle)):
            ttk.Button(row, text=text, command=command).pack(side="left", padx=(0, 6))
        row = ttk.Frame(left)
        row.pack(fill="x", pady=(6, 0))
        ttk.Button(row, text="Move To The Running Version...", command=self.port).pack(side="left")
        ttk.Label(row, text="After an update of the game, or for an older one", style="Dim.TLabel").pack(side="left", padx=8)

        self.vars = {k: tk.StringVar() for k in ("name", "group", "note")}
        form = ttk.Frame(right)
        form.pack(fill="x")
        for i, key in enumerate(self.vars):
            ttk.Label(form, text=key.title()).grid(row=i, column=0, sticky="w", padx=(0, 10), pady=2)
            entry = ttk.Entry(form, textvariable=self.vars[key])
            entry.grid(row=i, column=1, sticky="we", pady=2)
            entry.bind("<FocusOut>", lambda e: self.keep_details())
            entry.bind("<Return>", lambda e: self.keep_details())
        form.columnconfigure(1, weight=1)
        self.changes_save = tk.BooleanVar()
        ttk.Checkbutton(form, text="Changes the save forever (the menu asks first)", variable=self.changes_save, command=self.set_changes_save).grid(row=len(self.vars), column=1, sticky="w", pady=2)
        self.values = self.make_list(right, "Values (Shown Under The Switch)", [("name", "Name", 130), ("type", "Type", 50), ("default", "Default", 90), ("limits", "Limits", 120)],
                                     (("Add", self.add_value), ("Edit", self.edit_value), ("Delete", self.delete_value)), self.edit_value)
        self.actions = self.make_list(right, "What It Does", [("kind", "Kind", 70), ("where", "Where", 170), ("what", "", 220)],
                                      (("Add Pointer", self.add_pointer), ("Edit", self.edit_action), ("Take From...", self.take_action), ("Delete", self.delete_action)), self.edit_action)
        ttk.Label(right, style="Dim.TLabel", wraplength=420, justify="left", text="Patches and hooks come from the Code tab. If a cheat has one option, put it into the cheat itself. "
                  "With two or more, make a cheat for the whole and add a switch inside for each.").pack(anchor="w", pady=(8, 0))
        self.shown = None

    def make_list(self, parent, title, columns, buttons, edit):
        row = ttk.Frame(parent)
        row.pack(fill="x", pady=(12, 4))
        ttk.Label(row, text=title, style="Title.TLabel").pack(side="left")
        for text, command in reversed(buttons):
            ttk.Button(row, text=text, command=command).pack(side="right", padx=(6, 0))
        frame, view = make_tree(parent, columns, 5)
        frame.pack(fill="both", expand=True)
        view.bind("<Double-1>", lambda e: edit())
        return view

    # ---- the list of cheats

    def show(self, chosen=None):
        """Each cheat, then its values, and then the switches inside of it. The console's menu has the same order."""
        chosen = chosen if chosen is not None else self.current()
        self.view.delete(*self.view.get_children())
        for i, cheat in enumerate(self.trainer.cheats):
            parent = str(cheat.parent) if cheat.parent >= 0 else ""
            state = self.state.get(i)
            text = state["error"] if state and state["error"] else cheat.note or cheat.group
            self.view.insert(parent, "end", iid=str(i), text="  " + cheat.name, open=True, tags=self.get_tags(state),
                             values=("-" if state is None else "ON" if state["applied"] else "..." if state["on"] else "OFF", text))
            for j, value in enumerate(cheat.values):
                bits = state["values"][j] if state and j < len(state["values"]) else core.pack_value(value.type, value.default)
                self.view.insert(str(i), "end", iid="%d/%d" % (i, j), text="  " + value.name, values=("", self.get_value_text(value, core.unpack_value(value.type, bits))), tags=("value",))
        if chosen is not None and self.view.exists(str(chosen)):
            self.view.selection_set(str(chosen))
        self.show_details()

    @staticmethod
    def get_tags(state):
        return ("error",) if state and state["error"] else ("on",) if state and state["applied"] else ()

    def current(self):
        items = self.view.selection()
        return int(items[0].split("/")[0]) if items else None

    def cheat(self):
        i = self.current()
        if i is None or i >= len(self.trainer.cheats):
            self.app.say("Choose a cheat first", WARN)
            return None
        return self.trainer.cheats[i]

    def changed(self, chosen=None):
        self.is_changed, self.sent, self.state = True, None, {}
        self.show(chosen)

    def add_cheat(self, cheat):
        # groups stay together in the menu
        if not cheat.group and cheat.parent < 0 and self.trainer.cheats:
            cheat.group = next((c.group for c in reversed(self.trainer.cheats) if c.parent < 0), "")
        self.trainer.cheats.append(cheat)
        self.app.open_tab(self)
        self.changed(len(self.trainer.cheats) - 1)
        self.app.say("Added to the trainer. Press Test On Console to try it", GOOD)

    def add_child(self):
        cheat = self.cheat()
        if cheat:
            index = self.trainer.cheats.index(cheat)
            end = self.block_end(index)
            self.insert(end, [Cheat("New Switch", parent=index)])
            self.changed(end)

    def block_end(self, index):
        """Behind the cheat and everything inside of it."""
        end = index + 1
        while end < len(self.trainer.cheats) and self.is_inside(end, index):
            end += 1
        return end

    def is_inside(self, i, index):
        while i >= 0:
            i = self.trainer.cheats[i].parent
            if i == index:
                return True
        return False

    def insert(self, at, cheats):
        for c in self.trainer.cheats:
            if c.parent >= at:
                c.parent += len(cheats)
        self.trainer.cheats[at:at] = cheats

    def sort_blocks(self):
        """Children right behind their parent, which can come from Add in the other tabs."""
        old, order = self.trainer.cheats, []

        def add(index):
            order.append(index)
            for i, c in enumerate(old):
                if c.parent == index:
                    add(i)
        for i, c in enumerate(old):
            if c.parent < 0:
                add(i)
        self.reorder(order)

    def reorder(self, order):
        old = self.trainer.cheats
        places = {o: n for n, o in enumerate(order)}
        for c in old:
            c.parent = places.get(c.parent, -1)
        self.trainer.cheats = [old[o] for o in order]

    def move(self, step):
        cheat = self.cheat()
        if not cheat:
            return
        index = self.trainer.cheats.index(cheat)
        siblings = [i for i, c in enumerate(self.trainer.cheats) if c.parent == cheat.parent]
        at = siblings.index(index) + step
        if not 0 <= at < len(siblings):
            return
        a, b = sorted((index, siblings[at]))
        count = len(self.trainer.cheats)
        end = self.block_end(b)
        self.reorder([*range(0, a), *range(b, end), *range(a, b), *range(end, count)])
        self.changed(self.trainer.cheats.index(cheat))

    def delete(self):
        cheat = self.cheat()
        if not cheat:
            return
        index = self.trainer.cheats.index(cheat)
        end = self.block_end(index)
        if end - index > 1 and not messagebox.askyesno("TalNX2", "Delete %s and the %d switches inside of it?" % (cheat.name, end - index - 1)):
            return
        self.reorder([i for i in range(len(self.trainer.cheats)) if not index <= i < end])
        self.shown = None
        self.changed()

    # ---- on the console

    def send(self, saves):
        app = self.app
        self.keep_details()
        if not app.client:
            return app.say("Connect to the console first", WARN)
        try:
            self.sort_blocks()
            self.prepare()
            text = self.trainer.to_tnx()
        except (ValueError, RuntimeError) as error:
            return app.say(error, BAD)
        build = app.client.info["build"]
        if saves and self.trainer.build and self.trainer.build != build:
            # another game or none is running, so this is only for later
            path = "%s/%s" % (app.client.cheat_folder, self.trainer.file_name if app.client.version >= (1, 8) else self.trainer.build + ".tnx")
            return app.job("Sending the trainer...", lambda: app.client.write_file(path, text.encode()), lambda _: app.say("It's on the console, and is there when the version %s of the game runs" % self.trainer.build, GOOD))
        if self.trainer.build != build:
            answer = messagebox.askyesnocancel("TalNX2", "This trainer was made for the version %s of the game, but %s is running.\n\nMove its cheats to the running version first?\n\n"
                                                         "With No it's used as it is. Code that isn't the same is found by its pattern, or refused." % (self.trainer.build, build))
            if answer is None:
                return
            if answer:
                return self.port()
        names = [c.name for c in self.trainer.cheats]

        def done(_):
            self.sent = names
            self.show()
            app.say("It's on the console. Open TalNX2 in its menu to use it, also without the PC" if saves else "The console has it. Double-click a cheat to turn it on", GOOD)
        app.job("Sending the trainer...", lambda: app.client.load_trainer(text, saves), done)

    def prepare(self):
        t, info = self.trainer, self.app.client.info if self.app.client else None
        t.title, t.author, t.version = self.title_text.get(), self.author.get(), self.version_text.get()
        if info and info["build"] and not t.build:
            t.build = info["build"]
        if info and info["program"] and t.build and t.build == info["build"]:
            t.program = "%016X" % info["program"]
        if info and info["error"] == 0 and t.build == info["build"]:
            t.bits = core.BITS
        self.fill_version()

    def fill_version(self):
        """The one that the console said for this build, if nobody typed another."""
        if not self.version_text.get().strip():
            self.version_text.set(self.app.settings.get("versions", {}).get(self.trainer.build, ""))
            self.trainer.version = self.version_text.get()

    def with_version(self, done):
        """Runs done() when the version of the game is there, for what others get to see. Whoever cancels gets nothing."""
        self.keep_details()
        self.prepare()
        client, build = self.app.client, self.trainer.build
        if self.trainer.version.strip() or not self.trainer.cheats or not self.trainer.title.strip():
            return done()

        def look():
            try:
                return client.game_version()
            except (OSError, ValueError):
                return ""

        def use(version):
            if version:
                self.app.set_version(build, version)
            else:
                version = self.ask_version()
                if not version:
                    return self.app.say("Cancelled. The version of the game is needed first", WARN)
                self.version_text.set(version)
                if build:
                    self.app.set_version(build, version)
            self.prepare()
            done()
        # it can still be on its way, right after the game started
        if client and build and build == client.info["build"]:
            return self.app.job("Looking for the version of the game...", look, use)
        use("")

    def ask_version(self):
        def check(r):
            version = re.sub(r"^[vV](?=\d)", "", r["version"])
            if not re.fullmatch(r"\d[\w.\-]{0,19}", version, re.A):
                raise ValueError("Write it with numbers and dots, such as 1.2.0")
            return version
        return Dialog(self.app, "Version Of The Game", [("version", "Version", "", None)], button="Continue", check=check,
                      hint="TalNX2 can't see the version of %s. Write it here, such as 1.2.0. Many games show it on their title screen." % self.trainer.title).result

    def show_state(self, state):
        if self.sent is None or [c["name"] for c in state["cheats"]] != [re.sub(r"[\r\n]+", " ", n).strip() for n in self.sent]:
            return
        for i, cheat in enumerate(state["cheats"]):
            old = self.state.get(i)
            self.state[i] = cheat
            if cheat == old or not self.view.exists(str(i)):
                continue
            mine = self.trainer.cheats[i]
            self.view.item(str(i), tags=self.get_tags(cheat), values=("ON" if cheat["applied"] else "..." if cheat["on"] else "OFF", cheat["error"] or mine.note or mine.group))
            for j, bits in enumerate(cheat["values"]):
                if self.view.exists("%d/%d" % (i, j)):
                    self.view.set("%d/%d" % (i, j), "info", self.get_value_text(mine.values[j], core.unpack_value(mine.values[j].type, bits)))

    def double_click(self, event):
        item = self.view.identify_row(event.y)
        if "/" in item:
            self.change_live_value(*map(int, item.split("/")))
        elif item:
            self.toggle()
        return "break"

    def toggle(self):
        i = self.current()
        if i is None:
            return
        if self.sent is None:
            return self.app.say("Press Test On Console first", WARN)
        on = not self.state.get(i, {"on": 0})["on"]
        if on and self.trainer.cheats[i].changes_save and not messagebox.askokcancel("TalNX2", "%s changes your save for good. Turning it off doesn't undo it. Make a copy of your save first.\n\nTurn it on?" % self.trainer.cheats[i].name):
            return
        if self.app.quick(lambda: self.app.client.set_on(i, on)) and on:
            parent = self.trainer.cheats[i].parent
            if parent >= 0 and not self.state.get(parent, {"on": 0})["on"]:
                self.app.say("%s has to be on too" % self.trainer.cheats[parent].name, WARN)

    def change_live_value(self, i, j):
        value = self.trainer.cheats[i].values[j]
        now = core.unpack_value(value.type, self.state[i]["values"][j]) if i in self.state else value.default
        choices = value.choices
        chosen = next((name for name, number in choices.items() if number == now), "") if choices else core.format_value(value.type, now)
        result = Dialog(self.app, value.name, [("value", "New Value", chosen, list(choices) or None)],
                        check=lambda r: (choices[r["value"]] if r["value"] in choices else core.parse_value(value.type, r["value"]),)).result
        if not result:
            return
        if self.sent is not None:
            self.app.quick(lambda: self.app.client.set_value(i, j, core.pack_value(value.type, result[0])))
        else:
            value.default = result[0]
            self.changed(i)

    # ---- the details of one cheat

    def show_details(self):
        self.keep_details()
        i = self.current()
        self.shown = self.trainer.cheats[i] if i is not None and i < len(self.trainer.cheats) else None
        cheat = self.shown or Cheat("")
        for key, var in self.vars.items():
            var.set(getattr(cheat, key))
        self.changes_save.set(cheat.changes_save)
        self.values.delete(*self.values.get_children())
        for j, v in enumerate(cheat.values):
            limits = "%s - %s" % (core.format_value(v.type, v.min), core.format_value(v.type, v.max)) if v.min < v.max else "None"
            self.values.insert("", "end", iid=str(j), values=(v.name, v.type, self.get_value_text(v, v.default), limits))
        self.actions.delete(*self.actions.get_children())
        for j, a in enumerate(cheat.actions):
            if a["kind"] in ("patch", "cave"):
                where = "main+%X%s" % (a["offset"], " (AOB)" if a["pattern"] else "")
                what = a.get("asm", a.get("on", "")).replace("\n", "; ")
            else:
                where = "main+%X%s" % (a["base"], "".join(" > " + core.signed_hex(o) for o in a["offsets"]))
                what = "%s = %s" % (a["type"], a["value"].lstrip("@"))
            self.actions.insert("", "end", iid=str(j), values=({"cave": "hook"}.get(a["kind"], a["kind"]), where, what))

    def keep_details(self):
        cheat = self.shown
        if not cheat or cheat not in self.trainer.cheats:
            return
        new = {k: v.get().strip() for k, v in self.vars.items()}
        if all(getattr(cheat, k) == v for k, v in new.items()) or not new["name"]:
            return
        for key, value in new.items():
            setattr(cheat, key, value)
        self.shown = None
        self.changed()

    def set_changes_save(self):
        self.keep_details()
        cheat = self.cheat()
        if cheat:
            cheat.changes_save = self.changes_save.get()
            self.shown = None
            self.changed()

    @staticmethod
    def get_value_text(value, number):
        name = next((name for n, name in core.parse_names(value.type, value.names) if n == number), None)
        text = core.format_value(value.type, number)
        return "%s (%s)" % (name, text) if name else text

    def ask_value(self, value):
        def check(r):
            type_ = TYPE_OF[r["type"]]
            if not r["name"] or re.search("[;{}@]", r["name"]):
                raise ValueError("The name can't be empty, or have ; { } @")
            return Value(r["name"], type_, core.parse_value(type_, r["default"]), core.parse_value(type_, r["min"] or "0"), core.parse_value(type_, r["max"] or "0"),
                         ";".join("%s:%s" % (core.format_value(type_, n), name) for n, name in core.parse_names(type_, r["names"])))
        return Dialog(self.app, "Value", [("name", "Name", value.name, None), ("type", "Type", TYPE_NAMES[value.type], list(TYPE_OF)), ("default", "Default", core.format_value(value.type, value.default), None),
                                          ("min", "Lowest", core.format_value(value.type, value.min), None), ("max", "Highest", core.format_value(value.type, value.max), None), ("names", "Names", value.names, None)],
                      hint="There are no limits if the lowest and highest are the same. With names, like 1:Super;2:Fire, the menu shows a list to choose from", check=check).result

    def add_value(self):
        cheat = self.cheat()
        value = cheat and self.ask_value(Value("Value"))
        if value:
            cheat.values.append(value)
            self.changed()

    def pick(self, view):
        items = view.selection()
        return int(items[0]) if items else None

    def edit_value(self):
        cheat, j = self.cheat(), self.pick(self.values)
        if not cheat or j is None:
            return
        old, value = cheat.values[j], self.ask_value(cheat.values[j])
        if not value:
            return
        cheat.values[j] = value
        for a in cheat.actions:
            if a.get("value") == "@" + old.name:
                a["value"], a["type"] = "@" + value.name, value.type
            if a["kind"] == "cave":
                a["asm"] = a["asm"].replace("{%s}" % old.name, "{%s}" % value.name)
        self.changed()

    def delete_value(self):
        cheat, j = self.cheat(), self.pick(self.values)
        if cheat and j is not None:
            name = cheat.values[j].name
            if any(a.get("value") == "@" + name or "{%s}" % name in a.get("asm", "") for a in cheat.actions):
                return self.app.say("%s is still used by what the cheat does" % name, WARN)
            del cheat.values[j]
            self.changed()

    def ask_pointer(self, cheat, a):
        def check(r):
            offsets = [int(o, 16) for o in re.split(r"[\s,>]+", r["offsets"].strip()) if o]
            type_, value = TYPE_OF[r["type"]], r["value"]
            if len(offsets) > 8:
                raise ValueError("At most 8 offsets")
            if value.startswith("@"):
                if value[1:] not in [v.name for v in cheat.values]:
                    raise ValueError("The cheat has no value called %s" % value[1:])
            else:
                core.parse_value(type_, value)
            return {"kind": "freeze" if r["kind"] == "Freeze" else "once", "base": int(r["base"].lower().replace("main+", "").replace("0x", ""), 16), "offsets": offsets, "type": type_, "value": value}
        return Dialog(self.app, "Pointer", [("kind", "Kind", "Freeze" if a["kind"] == "freeze" else "Write Once", ["Freeze", "Write Once"]), ("base", "main+", "%X" % a["base"], None),
                                            ("offsets", "Offsets", ", ".join(core.signed_hex(o) for o in a["offsets"]), None), ("type", "Type", TYPE_NAMES[a["type"]], list(TYPE_OF)),
                                            ("value", "Value, Or @Name", a["value"], None)], check=check).result

    def add_pointer(self):
        cheat = self.cheat()
        if cheat:
            result = self.ask_pointer(cheat, {"kind": "freeze", "base": 0, "offsets": [], "type": cheat.values[0].type if cheat.values else "s32", "value": "@" + cheat.values[0].name if cheat.values else "0"})
            if result:
                cheat.actions.append(result)
                self.changed()

    def edit_action(self):
        cheat, j = self.cheat(), self.pick(self.actions)
        if not cheat or j is None:
            return
        a = cheat.actions[j]
        if a["kind"] == "cave":
            if HookEditor(self.app, cheat, a).ok:
                self.changed()
        elif a["kind"] == "patch":
            def check(r):
                words = core.assemble(r["asm"], a["offset"])
                if len(words) * 8 != len(a["off"]):
                    raise ValueError("It has to have %d instructions, like the original" % (len(a["off"]) // 8))
                return r["asm"], b"".join(w.to_bytes(4, "little") for w in words).hex().upper()
            result = Dialog(self.app, "Patch At %X" % a["offset"], [("asm", "Instructions", re.sub(r"\b(?<!#)0x", "#0x", a.get("asm", "nop")), None)], hint="Separated by ;", check=check).result
            if result:
                a["asm"], a["on"] = result
                self.changed()
        else:
            result = self.ask_pointer(cheat, a)
            if result:
                cheat.actions[j] = result
                self.changed()

    def take_action(self):
        """Merges another cheat into this one, for those that need several patches or hooks."""
        cheat = self.cheat()
        others = [c for c in self.trainer.cheats if c is not cheat and c.actions and self.block_end(self.trainer.cheats.index(c)) == self.trainer.cheats.index(c) + 1]
        if not cheat or not others:
            return self.app.say("There is no other cheat to take something from", WARN)
        names = ["%d: %s" % (self.trainer.cheats.index(c), c.name) for c in others]
        result = Dialog(self.app, "Take From", [("from", "Cheat", names[0], names)], hint="Everything that the other cheat does moves into %s, and the other one is deleted" % cheat.name).result
        if not result:
            return
        other = others[names.index(result["from"])]
        if {v.name for v in other.values} & {v.name for v in cheat.values}:
            return self.app.say("Both have a value with the same name. Change one first", WARN)
        cheat.values += other.values
        cheat.actions += other.actions
        index = self.trainer.cheats.index(other)
        self.reorder([i for i in range(len(self.trainer.cheats)) if i != index])
        self.changed(self.trainer.cheats.index(cheat))

    def delete_action(self):
        cheat, j = self.cheat(), self.pick(self.actions)
        if cheat and j is not None:
            del cheat.actions[j]
            self.changed()

    # ---- files

    def can_leave(self):
        self.keep_details()
        if not self.is_changed or not self.trainer.cheats:
            return True
        answer = messagebox.askyesnocancel("TalNX2", "Save the changes to the trainer?")
        return answer is False or (answer is True and self.save())

    def port(self, done=None):
        """Finds the places of all cheats in the version that runs now."""
        app = self.app
        self.keep_details()
        self.prepare()
        trainer, info = self.trainer, app.client.info if app.client else None
        if not trainer.cheats or not trainer.build:
            return app.say("Open the project of the other version first", WARN)
        if not info or info["error"] or not info["build"]:
            return app.say("Connect, and open the game in the version that you want the cheats for", WARN)
        if trainer.build == info["build"]:
            return app.say("These cheats are for the running version already", GOOD)
        path = os.path.join(CACHE, trainer.build + ".bin")
        if not os.path.exists(path):
            return app.say("The code of the version %s isn't on this PC. Open the game once in that version, and its code in the Code tab" % trainer.build, BAD)

        def use(code):
            if code.hooks():
                app.code = None
                return app.say("Some cheats are on. Turn them off in the console's menu, and try again", BAD)

            def work():
                version = app.settings.get("versions", {}).get(code.build, "")
                try:
                    version = version or app.client.game_version()
                except (OSError, ValueError, TalError):
                    pass
                return port.port(trainer, port.load_code(path, trainer.build), code, version, app.report)
            app.job("Moving %d cheats to the running version..." % len(trainer.cheats), work, show)

        def show(result):
            moved, results = result
            self.set_trainer(moved, None)
            self.is_changed = True
            self.moved_name = "%s %s" % (moved.title, moved.version or moved.build)
            self.prepare()
            counts = {state: sum(r[1] == state for r in results) for state in (port.SURE, port.CHECK, port.MISSING)}
            app.say("%d cheats moved, %d to check, %d not found. Try them before you share them" % (counts[port.SURE], counts[port.CHECK], counts[port.MISSING]), GOOD if not counts[port.MISSING] else WARN)
            if done:
                done(results)
            else:
                PortResults(app, results)
        app.with_code(use)

    def set_trainer(self, trainer, path):
        self.shown, self.trainer, self.path, self.moved_name = None, trainer, path, ""
        self.title_text.set(trainer.title)
        self.author.set(trainer.author or ("" if trainer.cheats else self.app.get_author()))
        self.version_text.set(trainer.version)
        self.changed()
        self.is_changed = False

    def new(self):
        if self.can_leave():
            self.set_trainer(Trainer(), None)

    def open(self):
        if not self.can_leave():
            return
        path = filedialog.askopenfilename(filetypes=[("TalNX2 Project", "*.tnxproj")])
        if not path:
            return
        try:
            with open(path, encoding="utf-8") as f:
                self.set_trainer(Trainer.from_json(f.read()), path)
        except (OSError, ValueError, KeyError, TypeError) as error:
            messagebox.showerror("TalNX2", "Can't open it: %s" % error)

    def save(self):
        self.keep_details()
        self.prepare()
        path = self.path or filedialog.asksaveasfilename(defaultextension=".tnxproj", filetypes=[("TalNX2 Project", "*.tnxproj")], initialfile=re.sub(r'[\\/:*?"<>|]', "", self.moved_name or self.trainer.title) or "trainer")
        if not path:
            return False
        try:
            with open(path, "w", encoding="utf-8") as f:
                f.write(self.trainer.to_json())
        except OSError as error:
            messagebox.showerror("TalNX2", "Can't save it: %s" % error)
            return False
        self.path, self.is_changed = path, False
        self.app.say("Saved %s" % path, GOOD)
        return True

    def publish(self):
        self.with_version(self.make_files)

    def make_files(self):
        """The files and the text to share it."""
        self.keep_details()
        try:
            self.sort_blocks()
            self.prepare()
            folder, title, message, missing = publish.publish(self.trainer, os.path.join(os.path.dirname(HERE), "Cheats"), os.path.join(os.path.dirname(HERE), "Publish"))
        except (OSError, ValueError, RuntimeError) as error:
            return self.app.say(error, BAD)
        self.show()
        self.app.clipboard_clear()
        self.app.clipboard_append(message)
        self.app.say("The files are in %s" % folder, WARN if missing else GOOD)
        if os.name == "nt":
            os.startfile(folder)
        if messagebox.askyesno("TalNX2", "The files are in the folder that opened. The message for GBAtemp is copied, and it's in Post.txt with its title.\n\n%s"
                               "Only publish what you have tried in the game.\n\nOpen GitHub too, to upload the .tnx file?" % ("The title of the post still needs %s.\n\n" % " and ".join(missing) if missing else "")):
            import webbrowser
            webbrowser.open(publish.UPLOAD_URL)

    def show_publish(self):
        self.publish_menu.tk_popup(self.last_button.winfo_rootx(), self.last_button.winfo_rooty() + self.last_button.winfo_height())

    def make_promo(self):
        self.with_version(self.open_promo)

    def open_promo(self):
        if not self.trainer.cheats or not self.trainer.title.strip():
            return self.app.say("The trainer needs a title and cheats first", BAD)

        def load():
            try:
                promo.load_pillow()
            except OSError as error:
                raise RuntimeError("Can't install Pillow: %s" % error) from None
            return promo.find_icon(self.trainer.program, os.path.join(os.path.dirname(HERE), "Icons"), self.app.client)
        self.app.job("Getting ready to draw. The first time it installs Pillow...", load, lambda icon: PromoWindow(self.app, self.trainer, icon), needs_client=False)

    def export(self):
        self.keep_details()
        self.sort_blocks()
        self.prepare()
        name = self.trainer.file_name[:-4] if self.trainer.build else "%s_BUILDID" % (self.trainer.title or "Cheats")
        path = filedialog.asksaveasfilename(initialfile=name, defaultextension=".tnx", filetypes=[("Trainer For The Console", "*.tnx"), ("Atmosphere Cheat Codes", "*.txt")])
        if not path:
            return
        # cheat codes are only found with the build ID as the name
        if os.path.basename(path).lower() == name.lower() + ".txt" and self.trainer.build:
            path = os.path.join(os.path.dirname(path), self.trainer.build + ".txt")
        try:
            text, skipped = self.trainer.to_atmosphere() if path.lower().endswith(".txt") else (self.trainer.to_tnx(), [])
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(text)
        except (OSError, ValueError, RuntimeError) as error:
            return self.app.say(error, BAD)
        self.show()
        self.app.say("Exported %s" % os.path.basename(path) + (". Without %s, codes can't have hooks" % ", ".join(skipped) if skipped else ""), WARN if skipped else GOOD)


if __name__ == "__main__":
    if os.name == "nt":
        try:
            import ctypes
            ctypes.windll.shcore.SetProcessDpiAwareness(1)
        except (OSError, AttributeError):
            pass
    App().mainloop()
