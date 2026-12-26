"""English, single-file Windows setup. Only the two confirmed buttons may write to the game."""
from __future__ import annotations

import ctypes
from pathlib import Path
import queue
import sys
import threading
import tkinter as tk
from tkinter import filedialog, messagebox

import standalone_install as setup
import render_install as ri


BG, PANEL, EDGE = "#08191E", "#10292F", "#22454B"
TEXT, SOFT, MINT, AMBER = "#EFFAF8", "#ADCBCA", "#6AF1CA", "#FFD592"
FONT = "Segoe UI"
TITLE = "AbfRender  ·  Setup"


def do_work(action, game, manual, previous, progress):
    """Only called from the worker. Discovery never selects arbitrarily between two copies."""
    if action == "detect":
        games = setup.discover()
        if len(games) != 1:
            title = "Choose a game folder" if games else "Game not found"
            return setup.Review(None, title,
                                r"Select the Abiotic Factor folder inside your Steam library's steamapps\common.",
                                blocked=True)
        game = games[0]
    executable = Path(sys.executable if getattr(sys, "frozen", False) else __file__)
    options = dict(local=setup.appdata(), executable=executable, manual=manual)
    target = setup.target_for(game, **options)
    if action in ("detect", "plan"):
        return setup.review(target)
    ri.check(target == previous, "The selected game or record changed. Check again to continue.")
    if action == "verify":
        setup.run_action(target, "verify")
        info = f"All {setup.COUNT} files match this release and Steam build {ri.BUILD}."
        try:
            ri.ensure_closed()
        except setup.ERRORS as error:
            return setup.Review(target, "Files verified", f"{info} {error}", blocked=True)
        return setup.Review(target, "Files verified", info, removable=True)
    if action == "remove":
        ri.check(target.digest, "No matching installation record. No files were removed.")
        result = setup.run_action(target, "remove")
        return setup.Review(None, "Removed", result)
    ri.check(action == "install", "Unknown action.")
    import runtime
    runtime.install(target, progress)
    refreshed = setup.target_for(game, **options)
    setup.run_action(refreshed, "verify")
    return setup.Review(refreshed, "Update complete" if target.digest else "Installed",
                        f"All {setup.COUNT} files verified. Open Settings > Graphics in game.",
                        removable=True)


class Window:
    def __init__(self, root):
        self.root = root
        self.game = self.manual = self.review = None
        self.busy = False
        self.results = queue.Queue()
        root.title(TITLE)
        # Keep the action row reachable on a small desktop with Windows text scaling enabled.
        current_scale = float(root.tk.call("tk", "scaling"))
        screen_scale = min(root.winfo_screenwidth() / 540, root.winfo_screenheight() / 500)
        if current_scale > screen_scale:
            root.tk.call("tk", "scaling", max(1.0, screen_scale))
        root.configure(bg=BG)
        root.protocol("WM_DELETE_WINDOW", self.close)
        root.bind("<Escape>", lambda _: self.close())
        root.bind("<F5>", lambda _: self.refresh())
        outer = tk.Frame(root, bg=BG)
        outer.pack(fill="both", expand=True, padx=26, pady=20)
        outer.columnconfigure(0, weight=1)
        outer.rowconfigure(3, weight=1)

        def row(index, **kw):
            frame = tk.Frame(outer, bg=BG)
            frame.grid(column=0, row=index, sticky="ew", **kw)
            return frame

        def label(parent, text, size=10, color=TEXT, bold=False, **kw):
            return tk.Label(parent, text=text, fg=color, bg=parent["bg"],
                            font=(FONT, size, "bold" if bold else "normal"),
                            anchor="w", justify="left", bd=0, **kw)

        def button(parent, text, command, mode="plain"):
            accent = mode == "primary"
            return tk.Button(parent, text=text, command=command, font=(FONT, 10, "bold"),
                             cursor="hand2", padx=15, pady=7, bd=0, relief="flat", takefocus=True,
                             highlightthickness=1, highlightcolor=TEXT, highlightbackground=BG,
                             fg=BG if accent else (AMBER if mode == "warning" else TEXT),
                             bg=MINT if accent else EDGE, disabledforeground="#4D7777" if accent else "#759296",
                             activebackground="#ACFFE7" if accent else "#30565D", activeforeground=BG if accent else TEXT)

        head = row(0, pady=(0, 19))
        icon = tk.Canvas(head, bg=BG, width=52, height=48, highlightthickness=0)
        icon.pack(side="left", padx=(0, 13))
        for dy, color in ((0, MINT), (15, "#319E91")):
            icon.create_polygon(2, 16+dy, 25, 2+dy, 48, 16+dy, 48, 27+dy,
                                25, 13+dy, 2, 27+dy, fill=color)
        brand = tk.Frame(head, bg=BG)
        brand.pack(side="left")
        label(brand, "AbfRender", 21, TEXT, True).pack(anchor="w")
        release = ""
        if getattr(sys, "frozen", False):
            import setup_payload
            release = "  /  " + setup_payload.HASHES[ri.PLUGIN][:8]
        edition = "GRAPHICS MOD"
        label(brand, "ABIOTIC FACTOR   /   " + edition, 9, MINT, True).pack(anchor="w")
        label(head, "Steam  ·  Windows x64\nBuild " + ri.BUILD + release, 10, SOFT).pack(side="right")

        address = row(1, pady=(0, 14))
        address.columnconfigure(0, weight=1)
        label(address, "GAME FOLDER", 9, SOFT, True).grid(row=0, column=0, sticky="w", pady=(0, 6))
        self.path = tk.StringVar(root, "Looking for your Steam library…")
        self.entry = tk.Entry(address, textvariable=self.path, font=(FONT, 10), width=59, bd=0,
                              state="readonly", readonlybackground=PANEL, fg=TEXT, selectbackground=EDGE)
        self.entry.grid(row=1, column=0, sticky="nsew", ipady=6, ipadx=8)
        self.browse = button(address, "Browse…", self.choose)
        self.browse.grid(row=1, column=1, padx=(9, 0))
        self.detect = button(address, "Detect", lambda: self.start("detect"))
        self.detect.grid(row=1, column=2, padx=(8, 0))

        card = tk.Frame(outer, bg=PANEL)
        card.grid(row=2, column=0, sticky="ew")
        card.columnconfigure(1, weight=1)
        self.stripe = tk.Frame(card, bg=MINT, width=4)
        self.stripe.grid(row=0, column=0, rowspan=3, sticky="ns")
        self.status = label(card, "Checking installation", 15, MINT, True)
        self.status.grid(row=0, column=1, sticky="ew", padx=16, pady=(12, 3))
        self.detail = label(card, "", 10, TEXT, wraplength=610)
        self.detail.grid(row=1, column=1, sticky="ew", padx=16, pady=(0, 6))
        self.record = label(card, "", 9, SOFT, wraplength=610)
        self.record.grid(row=2, column=1, sticky="ew", padx=16, pady=(0, 12))

        notes = row(3, pady=(13, 14))
        notes.columnconfigure(1, weight=1)
        paragraphs = (
            ("Runtime", "NVIDIA Streamline 2.14.16  ·  276 MB download or local ZIP"),
            ("In game", "Open Settings > Graphics for NVIDIA options. Press F8 for diagnostics."),
            ("Recovery", "Use -NoAbfRender in Steam launch options to skip the graphics plugin."),
            ("Your files", "Saves, subscribed mods, language packs and personal settings stay in place."),
        )
        self.notes = []
        for index, (name, description) in enumerate(paragraphs):
            label(notes, name, 10, MINT, True).grid(row=index, column=0, sticky="nw", pady=3, padx=(0, 16))
            note = label(notes, description, 10, SOFT, wraplength=542)
            note.grid(row=index, column=1, sticky="w", pady=3)
            self.notes.append(note)
        tk.Frame(outer, height=1, bg=EDGE).grid(row=4, column=0, sticky="ew")
        actions = row(5, pady=(15, 12))
        self.refresh_button = button(actions, "Check again", self.refresh)
        self.verify = button(actions, "Verify", lambda: self.start("verify"))
        self.remove = button(actions, "Remove", lambda: self.confirm("remove"), "warning")
        self.install = button(actions, "Install", lambda: self.confirm("install"), "primary")
        self.refresh_button.pack(side="left")
        self.verify.pack(side="left", padx=(8, 0))
        self.install.pack(side="right")
        self.remove.pack(side="right", padx=(0, 8))
        foot = row(6)
        self.legacy = tk.Button(foot, text="Locate previous install record…", command=self.record_file,
                                fg=SOFT, bg=BG, activeforeground=MINT, activebackground=BG, cursor="hand2",
                                disabledforeground="#709293", font=(FONT, 9, "underline"), bd=0, takefocus=True)
        self.legacy.pack(side="left")
        label(foot, "F5  Check again     Esc  Close", 9, SOFT).pack(side="right")
        outer.bind("<Configure>", self.reflow)
        self.controls = [self.browse, self.detect, self.legacy, self.install, self.remove, self.verify, self.refresh_button]
        self.show(setup.Review(None, "Checking installation", "Checking the Steam game and setup files…"))
        root.update_idletasks()
        root.minsize(root.winfo_reqwidth(), root.winfo_reqheight())

    def reflow(self, event):
        if event.width < 300:
            return
        for widget in (self.detail, self.record):
            widget.configure(wraplength=event.width - 44)
        for note in self.notes:
            note.configure(wraplength=event.width - 116)

    def close(self):
        if not self.busy:
            self.root.destroy()

    def show(self, review):
        self.review = review
        target = review.target
        if target:
            self.game = target.root
        self.path.set(str(self.game) if self.game else "Choose your Steam game folder")
        self.entry.xview_moveto(1.0)
        color = AMBER if review.blocked else MINT
        self.stripe.configure(bg=color)
        self.status.configure(text=review.title, fg=color)
        self.detail.configure(text=review.detail)
        if target and target.digest:
            note = "Previous project record" if target.legacy else "Installation record"
            self.record.configure(text=f"{note}  ·  {target.receipt}")
        else:
            self.record.configure(text="Setup checks are read-only. Install and removal require confirmation.")
        self.install.configure(text="Update / repair" if target and target.digest else "Install")
        for control in self.controls:
            control.configure(state="normal")
        if not self.game:
            self.legacy.configure(state="disabled")
        if not review.pending:
            self.install.configure(state="disabled")
        if not review.removable:
            self.remove.configure(state="disabled")
        if not target or not target.digest:
            self.verify.configure(state="disabled")

    def choose(self):
        selection = filedialog.askdirectory(parent=self.root, title="Choose your Abiotic Factor game folder",
                                            mustexist=True)
        if selection:
            self.game, self.manual = Path(selection), None
            self.start("plan")

    def record_file(self):
        selection = filedialog.askopenfilename(parent=self.root, title="Select the previous local/render-install record",
                                               filetypes=[("Installation records", "*.json")])
        if selection:
            self.manual = Path(selection)
            self.start("plan")

    def refresh(self):
        self.start("plan" if self.game else "detect")

    def confirm(self, action):
        if self.busy or not self.review or not self.review.target:
            return
        if action == "remove" and self.review.removable:
            question = "Remove the recorded AbfRender files? Your settings will be kept."
        elif action == "install" and self.review.pending:
            product = "AbfRender"
            question = f"Install or update {product}? {self.review.pending} of {setup.COUNT} files differ."
        else:
            return
        if messagebox.askyesno(TITLE, question, parent=self.root, default="no",
                               detail=f"{self.game}\n\nKeep the game closed until setup is finished." +
                               ("\n\nSetup uses the official NVIDIA Streamline 2.14.16 ZIP beside this EXE or downloads it from GitHub (276 MB). Review the terms in the guide before proceeding." if action == "install" else "")):
            self.start(action)

    def start(self, action):
        if self.busy:
            return
        self.busy = True
        if action == "detect":
            self.game = self.manual = None
            self.path.set("Looking for your Steam library…")
        elif self.game:
            self.path.set(str(self.game))
        for control in self.controls:
            control.configure(state="disabled")
        self.status.configure(text={"install": "Installing…", "remove": "Removing…",
                                    "verify": "Verifying…"}.get(action, "Checking installation…"), fg=MINT)
        self.stripe.configure(bg=MINT)
        self.detail.configure(text="Please wait. Keep the game closed until setup is finished.")
        self.record.configure(text="")
        args = (action, self.game, self.manual, self.review.target)

        def work():
            try:
                result = do_work(*args, self.results.put)
            except Exception as error:
                result = setup.Review(None, "Setup paused", str(error) or type(error).__name__, blocked=True)
            self.results.put(result)

        threading.Thread(target=work, daemon=False).start()
        self.root.after(80, self.finish)

    def finish(self):
        try:
            result = self.results.get_nowait()
        except queue.Empty:
            self.root.after(80, self.finish)
            return
        if isinstance(result, str):
            self.detail.configure(text=result)
            self.root.after(10, self.finish)
            return
        self.busy = False
        if not result.target:
            self.manual = None
        self.show(result)


def self_test():
    """No Steam discovery, registry reads, processes, credentials or game paths in test mode."""
    plan = setup.bundled_payload()
    ri.check(len(plan) == 18 and set(plan) == ri.OWNED, "Incomplete package.")
    root = tk.Tk()
    root.withdraw()
    try:
        app = Window(root)
        app.show(setup.Review(None, "Self-test", "No game path selected."))
        root.update_idletasks()
        ri.check(not root.winfo_ismapped() and root.winfo_reqwidth() > 400, "Window layout failed.")
        ri.check(all(c["state"] == "disabled" for c in (app.install, app.remove, app.verify)),
                 "Action enabled without a target.")
    finally:
        root.destroy()


def main():
    if sys.argv[1:] == ["--self-test"]:
        try:
            self_test()
        except Exception as error:
            if sys.stderr:
                print(error, file=sys.stderr)
            return 1
        return 0
    if len(sys.argv) != 1:
        return 2  # No unattended install or path overrides.
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateMutexW.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_wchar_p]
    kernel.CreateMutexW.restype = ctypes.c_void_p
    kernel.CloseHandle.argtypes = [ctypes.c_void_p]
    handle = kernel.CreateMutexW(None, 0, r"Local\AbfRenderSetup-427410")
    exists = ctypes.get_last_error() == 183
    try:
        if not handle or exists:
            messagebox.showwarning(TITLE, "Setup is already open or cannot obtain an exclusive session.")
            return 1
        root = tk.Tk()
        app = Window(root)
        root.after(1, lambda: app.start("detect"))
        root.mainloop()
        return 0
    finally:
        if handle:
            kernel.CloseHandle(handle)


if __name__ == "__main__":
    raise SystemExit(main())
