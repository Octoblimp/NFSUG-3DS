#!/usr/bin/env python3
"""
NFSUG-3DS Data Setup's window (TASKS.md #9), over tools/stage.py's stage().

Copied from NFSU2-3DS tools/nfsu2_gui.py and cut down to the Data Setup: UG1 has no Mod Packer
yet (modfs, #30). Picks the PC game's folder and the data folder, runs the staging on a worker
thread, and shows its log and a progress bar. The paths are remembered in
~/.nfsug_3ds_tool.json.

From Python: `python tools/nfsug_setup.pyw`; built: "NFSUG-3DS Data Setup.exe"
(tools/build_apps.py). The same work without a window: `nfsug-3ds setup --pc ... --gamedir ...`.
"""
import json
import os
import queue
import sys
import threading
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stage  # noqa: E402

import tkinter as tk  # noqa: E402
from tkinter import filedialog, messagebox, ttk  # noqa: E402

SETTINGS = os.path.join(os.path.expanduser("~"), ".nfsug_3ds_tool.json")
TITLE = "NFSUG-3DS Data Setup"


def load_settings():
    try:
        with open(SETTINGS, encoding="utf-8") as fh:
            return json.load(fh)
    except Exception:
        return {}


def save_settings(d):
    try:
        with open(SETTINGS, "w", encoding="utf-8") as fh:
            json.dump(d, fh, indent=1)
    except Exception:
        pass


class App:
    def __init__(self, root):
        self.root = root
        root.title(TITLE)
        root.minsize(640, 520)
        self.cfg = load_settings()
        self.q = queue.Queue()
        self.worker = None
        self.stop_flag = False

        pad = {"padx": 8, "pady": 4}
        top = ttk.Frame(root)
        top.pack(fill="x", **pad)
        top.columnconfigure(1, weight=1)
        pc0 = stage.PC if stage.PC and os.path.isdir(stage.PC) else ""
        self.pc = tk.StringVar(value=self.cfg.get("pc", pc0))
        self.gd = tk.StringVar(value=self.cfg.get("gamedir", stage.default_gamedir()))
        self._folder_row(top, 0, "NFSU PC install:", self.pc,
                         "The folder Speed.exe is in (your PC copy of the game).")
        self._folder_row(top, 2, "Game data folder:", self.gd,
                         "Made here: NFSUG on the SD card (CIA), 3ds/NFSUG (.3dsx), or Azahar's.")
        self.pc_state = ttk.Label(top, foreground="#a33")
        self.pc_state.grid(row=4, column=0, columnspan=3, sticky="w")
        self.pc.trace_add("write", lambda *_: self._check_pc())
        self._check_pc()

        s = ttk.LabelFrame(root, text="Set up game data", padding=8)
        s.pack(fill="x", **pad)
        ttk.Label(s, wraplength=600, justify="left", text=(
            "Copies the files the port reads from the PC install into the game data folder and "
            "makes the packs it needs (the city's worlds, the menu's backdrop, the sound banks). "
            "Only what is missing or out of date is redone, so running it again is quick; the "
            "first run takes several minutes. Your PC saves and mods (SAVE, scripts) are never "
            "copied.")).pack(anchor="w")
        row = ttk.Frame(s)
        row.pack(fill="x", pady=(6, 0))
        self.prune = tk.BooleanVar(value=bool(self.cfg.get("prune", False)))
        ttk.Checkbutton(row, text="Delete files the port no longer reads (never the saves)",
                        variable=self.prune).pack(side="left")
        self.setup_btn = ttk.Button(row, text="Set up / update", command=self.setup)
        self.setup_btn.pack(side="right")

        bar = ttk.Frame(root)
        bar.pack(fill="x", **pad)
        self.prog = ttk.Progressbar(bar, mode="determinate")
        self.prog.pack(side="left", fill="x", expand=True)
        self.stop_btn = ttk.Button(bar, text="Stop", command=self.stop, state="disabled")
        self.stop_btn.pack(side="left", padx=(8, 0))
        self.status = ttk.Label(root, text="Ready.")
        self.status.pack(fill="x", padx=8)
        logf = ttk.Frame(root)
        logf.pack(fill="both", expand=True, **pad)
        self.log = tk.Text(logf, height=14, wrap="none",
                           font=("Consolas", 9) if os.name == "nt" else ("Courier", 10))
        sb = ttk.Scrollbar(logf, command=self.log.yview)
        self.log.configure(yscrollcommand=sb.set, state="disabled")
        self.log.pack(side="left", fill="both", expand=True)
        sb.pack(side="right", fill="y")
        root.protocol("WM_DELETE_WINDOW", self.close)
        root.after(100, self.pump)

    def _folder_row(self, parent, r, label, var, hint):
        ttk.Label(parent, text=label).grid(row=r, column=0, sticky="w")
        ttk.Entry(parent, textvariable=var).grid(row=r, column=1, sticky="ew")

        def pick():
            d = filedialog.askdirectory(initialdir=var.get() or os.path.expanduser("~"),
                                        title=label.rstrip(":"))
            if d:
                var.set(os.path.normpath(d))
        ttk.Button(parent, text="Browse...", command=pick).grid(row=r, column=2, padx=(8, 0))
        ttk.Label(parent, text=hint, foreground="#555").grid(row=r + 1, column=1, sticky="w")

    def _check_pc(self):
        p = self.pc.get()
        if not p:
            self.pc_state.config(text="Pick the PC install.")
            return False
        missing = stage.check_install(p) if os.path.isdir(p) else ["the folder"]
        self.pc_state.config(text="" if not missing else
                             "Not an NFSU PC install here (%s missing)." % ", ".join(missing))
        return not missing

    def write(self, line):
        self.log.configure(state="normal")
        self.log.insert("end", line + "\n")
        self.log.see("end")
        self.log.configure(state="disabled")

    def pump(self):
        try:
            while True:
                kind, a = self.q.get_nowait()
                if kind == "log":
                    self.write(a)
                elif kind == "prog":
                    i, n, name = a
                    self.prog.configure(maximum=max(n, 1), value=i)
                    self.status.config(text="%d / %d  %s" % (i, n, name))
                elif kind == "done":
                    self._busy(False)
                    self.status.config(text=a)
        except queue.Empty:
            pass
        self.root.after(100, self.pump)

    def _busy(self, on):
        self.setup_btn.configure(state="disabled" if on else "normal")
        self.stop_btn.configure(state="normal" if on else "disabled")

    def setup(self):
        if self.worker and self.worker.is_alive():
            return
        if not self._check_pc():
            messagebox.showerror(TITLE, self.pc_state.cget("text") or "Pick the PC install.")
            return
        pc, gd, prune = self.pc.get(), self.gd.get(), self.prune.get()
        self.cfg.update(pc=pc, gamedir=gd, prune=prune)
        save_settings(self.cfg)
        self.stop_flag = False
        self._busy(True)
        self.write("=== set up " + gd)

        def body():
            log = lambda s: self.q.put(("log", s))  # noqa: E731
            prog = lambda i, n, name: self.q.put(("prog", (i, n, name)))  # noqa: E731
            try:
                rc = stage.stage(pc, gd, prune, log=log, progress=prog,
                                 stop=lambda: self.stop_flag)
                msg = "Game data up to date in " + gd if rc == 0 else "Failed (see the log)."
            except stage.Stopped:
                msg = "Stopped."
                log(msg)
            except Exception as e:
                msg = "Failed: %s" % e
                log(traceback.format_exc().rstrip())
            self.q.put(("done", msg))
        self.worker = threading.Thread(target=body, daemon=True)
        self.worker.start()

    def stop(self):
        self.stop_flag = True
        self.status.config(text="Stopping...")

    def close(self):
        if self.worker and self.worker.is_alive():
            if not messagebox.askyesno(TITLE, "Setup is running. Stop it and quit?"):
                return
            self.stop_flag = True
        self.root.destroy()


def main():
    root = tk.Tk()
    try:
        ttk.Style().theme_use("vista" if os.name == "nt" else "clam")
    except tk.TclError:
        pass
    App(root)
    root.mainloop()


if __name__ == "__main__":
    main()
