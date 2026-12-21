"""CustomTkinter GUI for the F4 OAR Conversion Tool.

Workflow: configure one conversion job, Add to Queue (form clears), repeat for
other folders with different destinations / SubMod names, then Run Queue.
"""

from __future__ import annotations

import copy
import datetime as dt
import os
import queue
import re
import shutil
import sys
import threading
import tkinter as tk
import tkinter.filedialog as fd
import tkinter.messagebox as mb
from pathlib import Path

import customtkinter as ctk

from oar_conversion_tool import ba2_write
from oar_conversion_tool.ba2_io import Ba2Error
from oar_conversion_tool.engine import (
    JobOptions,
    build_preview,
    discover_roots,
    discover_subgraphs,
    extract_ba2_source,
    run_job,
)
from oar_conversion_tool.esp_io import parse_esp
from oar_conversion_tool.paths import AnimRoot
from oar_conversion_tool.weapon_match import RootWeaponGroup, WeaponMatch, match_roots_to_weapons

# Fallout-inspired dark theme
BG = "#1a1d1a"
PANEL = "#242824"
ACCENT = "#3d8c40"
ACCENT_HOVER = "#4caf50"
TEXT = "#e8f0e8"
MUTED = "#8a9a8a"
DANGER = "#c45c26"

PLUGIN_SUFFIXES = {".esp", ".esm", ".esl"}

# When packing a mod folder directly (no Meshes wrapper), skip these so the
# output archive/plugin/backups never get swept into the BA2 being written.
_PACK_SKIP_SUFFIXES = {".ba2", ".esp", ".esm", ".esl", ".bak", ".tmp"}


def _is_noncontent_file(path: Path) -> bool:
    return path.suffix.lower() in _PACK_SKIP_SUFFIXES


def _debounce_scrollable(frame, delay_ms: int = 60) -> None:
    """Make a CTkScrollableFrame resize smoothly instead of lagging.

    CTk rebinds the parent canvas' <Configure> to run _fit_frame_dimensions_to_canvas
    on EVERY resize event; that resizes the inner frame, which relays out every child
    panel and redraws each rounded-corner canvas - the cascade that makes dragging the
    window laggy with a form this large. We replace both the canvas resize handler and
    the inner-frame scrollregion handler with trailing-edge debounced versions that
    fire once, after the size settles. Guarded so an unfamiliar CTk version is left
    untouched rather than broken.
    """
    canvas = getattr(frame, "_parent_canvas", None)
    fit = getattr(frame, "_fit_frame_dimensions_to_canvas", None)
    if canvas is None or fit is None:
        return
    pending: dict[str, object] = {"fit": None, "region": None}

    def _schedule(key, fn):
        token = pending.get(key)
        if token is not None:
            try:
                frame.after_cancel(token)  # type: ignore[arg-type]
            except Exception:  # noqa: BLE001
                pass
        pending[key] = frame.after(delay_ms, fn)

    def _on_canvas_configure(event):
        _schedule("fit", lambda e=event: fit(e))

    def _on_inner_configure(_event=None):
        _schedule("region", lambda: canvas.configure(scrollregion=canvas.bbox("all")))

    try:
        canvas.bind("<Configure>", _on_canvas_configure)
        frame.bind("<Configure>", _on_inner_configure)
    except Exception:  # noqa: BLE001
        pass


ctk.set_appearance_mode("dark")
ctk.set_default_color_theme("green")


def _tool_dir() -> Path:
    """Directory for writable logs: next to the exe when frozen, else next to gui.py."""
    if getattr(sys, "frozen", False):
        return Path(sys.executable).resolve().parent
    return Path(__file__).resolve().parent


def _strip_ba2_main_suffix(stem: str) -> str:
    """Drop a trailing "Main" archive-role word from a BA2 stem for auto-naming.

    BA2s are conventionally split by content role, e.g. "SomeMod - Main.ba2",
    "SomeMod_Main.ba2", "SomeMod Main.ba2". That trailing role word is meaningful
    for archive bookkeeping but is noise in a suggested Pack/SubMod name, so strip
    only the word "main" itself (requires a preceding separator, so "Mainline" or
    a bare "Main.ba2" are left alone). The separator before it (a dash or
    underscore) is kept, e.g. "SomeMod - Main" -> "SomeMod -", so the suggested
    name still reads like it was deliberately trimmed rather than truncated.
    Leaves other BA2 role suffixes (Textures, Voices, etc.) untouched since those
    weren't asked for.
    """
    stripped = re.sub(r"(?<=[\s_-])main\s*$", "", stem, flags=re.IGNORECASE).rstrip()
    return stripped or stem


def _discover_plugins(folder: Path) -> list[Path]:
    """Find plugin files directly in folder (not recursive). Prefer non-_OAR names."""
    if not folder.is_dir():
        return []
    hits: list[Path] = []
    for p in folder.iterdir():
        if p.is_file() and p.suffix.lower() in PLUGIN_SUFFIXES:
            hits.append(p)
    hits.sort(key=lambda p: (p.stem.lower().endswith("_oar"), p.name.lower()))
    return hits


class EspPickerDialog(ctk.CTkToplevel):
    """Simple multi-ESP chooser when a source folder has more than one plugin."""

    def __init__(self, master, plugins: list[Path]):
        super().__init__(master)
        self.title("Select ESP")
        self.geometry("560x320")
        self.configure(fg_color=BG)
        self.transient(master)
        self.grab_set()
        self.result: Path | None = None

        ctk.CTkLabel(
            self,
            text="Multiple plugins found in the source folder. Pick one:",
            text_color=TEXT,
        ).pack(anchor="w", padx=14, pady=(14, 8))

        self.listbox = tk.Listbox(
            self,
            bg="#1e221e",
            fg=TEXT,
            selectbackground=ACCENT,
            highlightthickness=0,
            font=("Segoe UI", 11),
        )
        self.listbox.pack(fill="both", expand=True, padx=14, pady=4)
        self._plugins = plugins
        for p in plugins:
            self.listbox.insert("end", p.name)
        self.listbox.selection_set(0)

        brow = ctk.CTkFrame(self, fg_color="transparent")
        brow.pack(fill="x", padx=14, pady=12)
        ctk.CTkButton(
            brow, text="Use Selected", command=self._ok,
            fg_color=ACCENT, hover_color=ACCENT_HOVER,
        ).pack(side="left")
        ctk.CTkButton(
            brow, text="Skip (no ESP)", command=self._skip,
            fg_color="#3a3f3a",
        ).pack(side="left", padx=8)

        self.protocol("WM_DELETE_WINDOW", self._skip)
        self.wait_window(self)

    def _ok(self) -> None:
        sel = self.listbox.curselection()
        if sel:
            self.result = self._plugins[sel[0]]
        self.destroy()

    def _skip(self) -> None:
        self.result = None
        self.destroy()


class ConfirmDialog(ctk.CTkToplevel):
    """Themed yes/no dialog used for run confirmation and overwrite prompts.

    Looks like the rest of the tool (dark panel, green accent) instead of a stock
    Windows message box. ``sections`` is optional structured content rendered as
    compact cards; ``body`` is plain muted text above them.
    """

    def __init__(
        self,
        master,
        *,
        title: str,
        heading: str,
        body: str = "",
        sections: list[tuple[str, list[str]]] | None = None,
        confirm_text: str = "Confirm",
        cancel_text: str = "Cancel",
        danger: bool = False,
        width: int = 680,
        height: int = 440,
    ):
        super().__init__(master)
        self.title(title)
        # Never request a taller window than the display can show. CTkToplevel.geometry()
        # scales whatever height we pass by the window's CTk scaling factor before handing
        # it to Tk (e.g. 1.5x at 150% display scaling), but winfo_screenheight() reports
        # the unscaled screen size Tk itself operates in - dividing that by the same
        # factor converts it back to the units `height` is expressed in, so the caller's
        # content-driven height (which can be large for a job that fans out to 100+
        # per-weapon SubMods, see weapon_match.py) can't push the window - and the
        # Confirm/Run button pinned to its bottom - off the bottom of the screen.
        scaling = ctk.ScalingTracker.get_window_scaling(self) or 1.0
        max_height = int(self.winfo_screenheight() / scaling) - 80
        height = max(260, min(height, max_height))
        self.geometry(f"{width}x{height}")
        self.minsize(480, 260)
        self.configure(fg_color=BG)
        self.transient(master)
        self.grab_set()
        self.result = False

        # Accent bar at the top so the dialog reads as part of the tool, not OS chrome.
        accent_bar = ctk.CTkFrame(
            self, fg_color=DANGER if danger else ACCENT, height=3, corner_radius=0
        )
        accent_bar.pack(fill="x")
        accent_bar.pack_propagate(False)

        head = ctk.CTkFrame(self, fg_color="transparent")
        head.pack(fill="x", padx=18, pady=(14, 4))
        ctk.CTkLabel(
            head,
            text=heading,
            font=ctk.CTkFont(size=16, weight="bold"),
            text_color=DANGER if danger else ACCENT,
            anchor="w",
        ).pack(fill="x")
        if body:
            ctk.CTkLabel(
                head,
                text=body,
                text_color=MUTED,
                font=ctk.CTkFont(size=12),
                anchor="w",
                justify="left",
                wraplength=width - 48,
            ).pack(fill="x", pady=(4, 0))

        # Pack the button row at the bottom BEFORE the scrollable content below: a
        # large job (e.g. an EFT-style pack fanning out to 100+ per-weapon SubMods)
        # can produce far more section content than any fixed dialog height can show,
        # and packing side="bottom" first reserves its space up front so Confirm/Run
        # stays visible and only the middle content area scrolls, no matter how tall
        # the sections list grows.
        brow = ctk.CTkFrame(self, fg_color="transparent")
        brow.pack(side="bottom", fill="x", padx=18, pady=(8, 16))
        ctk.CTkButton(
            brow,
            text=cancel_text,
            command=self._cancel,
            fg_color="#3a3f3a",
            hover_color="#4a504a",
            width=110,
        ).pack(side="left")
        confirm_fg = DANGER if danger else ACCENT
        confirm_hover = "#e07038" if danger else ACCENT_HOVER
        ctk.CTkButton(
            brow,
            text=confirm_text,
            command=self._ok,
            fg_color=confirm_fg,
            hover_color=confirm_hover,
            width=140,
        ).pack(side="right")

        if sections:
            scroll = ctk.CTkScrollableFrame(self, fg_color=BG)
            scroll.pack(fill="both", expand=True, padx=14, pady=(6, 4))
            for section_title, lines in sections:
                card = ctk.CTkFrame(scroll, fg_color=PANEL, corner_radius=8)
                card.pack(fill="x", pady=(0, 8))
                ctk.CTkLabel(
                    card,
                    text=section_title,
                    font=ctk.CTkFont(size=13, weight="bold"),
                    text_color=TEXT,
                    anchor="w",
                ).pack(fill="x", padx=12, pady=(10, 2))
                for line in lines:
                    ctk.CTkLabel(
                        card,
                        text=line,
                        text_color=MUTED,
                        font=ctk.CTkFont(size=12),
                        anchor="w",
                        justify="left",
                        wraplength=width - 72,
                    ).pack(fill="x", padx=12, pady=1)
                # Bottom pad inside the card so the last line isn't flush with the edge.
                ctk.CTkFrame(card, fg_color="transparent", height=8).pack(fill="x")

        self.protocol("WM_DELETE_WINDOW", self._cancel)
        self.bind("<Escape>", lambda _e: self._cancel())
        self.bind("<Return>", lambda _e: self._ok())
        self.after(10, self._center_on_master)
        self.wait_window(self)

    def _center_on_master(self) -> None:
        """Place the dialog over the parent window rather than at screen (0,0)."""
        try:
            self.update_idletasks()
            master = self.master
            mw = master.winfo_width()
            mh = master.winfo_height()
            mx = master.winfo_rootx()
            my = master.winfo_rooty()
            w = self.winfo_width()
            h = self.winfo_height()
            x = mx + max(0, (mw - w) // 2)
            y = my + max(0, (mh - h) // 2)
            self.geometry(f"+{x}+{y}")
        except Exception:  # noqa: BLE001
            pass

    def _ok(self) -> None:
        self.result = True
        self.destroy()

    def _cancel(self) -> None:
        self.result = False
        self.destroy()


class ProgressDialog(ctk.CTkToplevel):
    """A small modal popup with a progress bar, status/detail lines and Cancel.

    Driven entirely from the main thread (the run worker pushes updates through a
    queue that the app drains and forwards here).
    """

    def __init__(self, master, title="Running", on_cancel=None):
        super().__init__(master)
        self.title(title)
        self.geometry("560x190")
        self.resizable(False, False)
        self.configure(fg_color=BG)
        self._on_cancel = on_cancel
        self.protocol("WM_DELETE_WINDOW", self._cancel)  # window X = cancel

        self._status = ctk.CTkLabel(
            self, text="Starting…", font=ctk.CTkFont(size=13, weight="bold"),
            text_color=TEXT, anchor="w")
        self._status.pack(fill="x", anchor="w", padx=16, pady=(16, 4))
        self._bar = ctk.CTkProgressBar(self, width=520)
        self._bar.set(0)
        self._bar.pack(padx=16, pady=4)
        self._detail = ctk.CTkLabel(
            self, text="", font=ctk.CTkFont(size=11), text_color=MUTED,
            anchor="w", justify="left", wraplength=520)
        self._detail.pack(fill="x", anchor="w", padx=16, pady=(4, 8))
        self._cancel_btn = ctk.CTkButton(
            self, text="Cancel", width=110, command=self._cancel,
            fg_color=DANGER, hover_color="#d46c36")
        self._cancel_btn.pack(pady=(0, 12))

        self.transient(master)
        self.update_idletasks()
        self._center_on(master)
        try:
            self.grab_set()
        except Exception:  # noqa: BLE001
            pass

    def _center_on(self, master) -> None:
        try:
            mx, my = master.winfo_rootx(), master.winfo_rooty()
            mw, mh = master.winfo_width(), master.winfo_height()
            w, h = self.winfo_width(), self.winfo_height()
            self.geometry(f"+{mx + (mw - w) // 2}+{my + (mh - h) // 3}")
        except Exception:  # noqa: BLE001
            pass

    def _cancel(self) -> None:
        if self._on_cancel is not None:
            self._on_cancel()
        try:
            self._cancel_btn.configure(text="Cancelling…", state="disabled")
        except Exception:  # noqa: BLE001
            pass

    def set_progress(self, fraction: float) -> None:
        try:
            self._bar.set(max(0.0, min(1.0, fraction)))
        except Exception:  # noqa: BLE001
            pass

    def set_status(self, text: str) -> None:
        try:
            self._status.configure(text=text)
        except Exception:  # noqa: BLE001
            pass

    def set_detail(self, text: str) -> None:
        try:
            self._detail.configure(text=text[:200])
        except Exception:  # noqa: BLE001
            pass

    def finish(self) -> None:
        try:
            self.grab_release()
        except Exception:  # noqa: BLE001
            pass
        try:
            self.destroy()
        except Exception:  # noqa: BLE001
            pass


class OARConversionApp(ctk.CTk):
    def __init__(self) -> None:
        super().__init__()
        self.title("F4 OAR Conversion Tool")
        self.geometry("1100x700")
        self.minsize(960, 600)
        self.configure(fg_color=BG)

        # Current form state (one job being edited)
        self.source_dirs: list[Path] = []
        self.subgraph_paths: list[Path] = []
        self.esp_path: Path | None = None
        self.scanned_roots: list[AnimRoot] = []
        self.root_vars: dict[str, ctk.BooleanVar] = {}
        # root_key -> " -> WeaponEdid (0xForm)" suffix, only populated when a Scan finds
        # 2+ distinct weapon forms (see _match_groups/_build_root_labels), so a single-
        # weapon job's checkboxes stay exactly as plain as before.
        self._root_weapon_labels: dict[str, str] = {}

        # BA2 archive used in lieu of a source folder (None when using a plain folder).
        self.ba2_path: Path | None = None
        self.ba2_extract_dir: Path | None = None

        # Queued jobs, each a full JobOptions snapshot
        self.queue: list[JobOptions] = []

        # True while a run is executing on the background worker thread.
        self._running = False

        # Session log file (also mirrored in the on-screen textbox)
        self.log_path = self._open_log_file()

        self._build()
        self._sync_esp_controls()
        self._refresh_queue_view()
        self._log(f"Log file: {self.log_path}")
        self.protocol("WM_DELETE_WINDOW", self._on_close)

    def _on_close(self) -> None:
        """Avoid leaking an unused BA2 extraction if the window is closed mid-form."""
        self._discard_active_ba2()
        self.destroy()

    def _open_log_file(self) -> Path:
        log_dir = _tool_dir() / "logs"
        log_dir.mkdir(parents=True, exist_ok=True)
        stamp = dt.datetime.now().strftime("%Y%m%d_%H%M%S")
        path = log_dir / f"F4OARConversionTool_{stamp}.log"
        path.write_text(
            f"F4 OAR Conversion Tool session started {dt.datetime.now().isoformat()}\n",
            encoding="utf-8",
        )
        return path

    def _build(self) -> None:
        pad = {"padx": 8, "pady": 3}

        titlerow = ctk.CTkFrame(self, fg_color="transparent")
        titlerow.pack(fill="x", padx=12, pady=(8, 0))
        ctk.CTkLabel(
            titlerow,
            text="F4 OAR Conversion Tool",
            font=ctk.CTkFont(size=18, weight="bold"),
            text_color=ACCENT,
        ).pack(side="left")
        ctk.CTkLabel(
            titlerow,
            text="  |  Configure one folder \u2192 Add to Queue \u2192 repeat \u2192 Confirm & Run Queue.",
            text_color=MUTED,
            font=ctk.CTkFont(size=11),
        ).pack(side="left")
        ctk.CTkLabel(
            self,
            text=(
                "Preview/log also saved to logs/. BA2 support format re-derived from "
                "BSA Browser by AlexxEG (github.com/AlexxEG/BSA_Browser)."
            ),
            text_color=MUTED,
            font=ctk.CTkFont(size=10),
        ).pack(anchor="w", padx=12, pady=(0, 3))

        # Scrollable form area; log stays pinned at the bottom of the window
        body = ctk.CTkScrollableFrame(self, fg_color=BG)
        body.pack(fill="both", expand=True, padx=6, pady=1)
        _debounce_scrollable(body)

        # --- Current job inputs ---
        inputs = ctk.CTkFrame(body, fg_color=PANEL, corner_radius=8)
        inputs.pack(fill="x", **pad)
        ctk.CTkLabel(
            inputs,
            text="Current job: inputs",
            font=ctk.CTkFont(size=13, weight="bold"),
        ).pack(anchor="w", padx=10, pady=(6, 1))

        row = ctk.CTkFrame(inputs, fg_color="transparent")
        row.pack(fill="x", padx=10, pady=1)
        ctk.CTkButton(
            row, text="Source Folder…", command=self._set_source,
            fg_color=ACCENT, hover_color=ACCENT_HOVER,
        ).pack(side="left")
        ctk.CTkButton(
            row, text="Subgraph .txt…", command=self._add_subgraph,
            fg_color=ACCENT, hover_color=ACCENT_HOVER,
        ).pack(side="left", padx=6)
        ctk.CTkButton(
            row, text="BA2 Archive…", command=self._set_ba2,
            fg_color=ACCENT, hover_color=ACCENT_HOVER,
        ).pack(side="left", padx=6)
        ctk.CTkButton(
            row, text="ESP…", command=self._choose_esp,
            fg_color=ACCENT, hover_color=ACCENT_HOVER,
        ).pack(side="left")
        ctk.CTkButton(
            row, text="Clear Form", command=self._clear_form,
            fg_color="#3a3f3a", hover_color="#4a504a",
        ).pack(side="left", padx=6)
        self.keep_ba2 = ctk.BooleanVar(value=False)
        ctk.CTkCheckBox(
            row,
            text="Keep extracted BA2 files",
            variable=self.keep_ba2,
            fg_color=ACCENT,
        ).pack(side="left", padx=(10, 0))

        self.inputs_label = ctk.CTkLabel(
            inputs,
            text=(
                "No inputs yet. Pick a Source Folder or a BA2 Archive (ESP is auto-detected "
                "from the same folder either way)."
            ),
            text_color=MUTED,
            justify="left",
            anchor="w",
        )
        self.inputs_label.pack(fill="x", padx=10, pady=(1, 6))

        # --- Destination / names ---
        destf = ctk.CTkFrame(body, fg_color=PANEL, corner_radius=8)
        destf.pack(fill="x", **pad)
        ctk.CTkLabel(
            destf,
            text="Current job: output",
            font=ctk.CTkFont(size=13, weight="bold"),
        ).pack(anchor="w", padx=10, pady=(6, 1))

        drow = ctk.CTkFrame(destf, fg_color="transparent")
        drow.pack(fill="x", padx=10, pady=1)
        self.dest_var = ctk.StringVar(value="")
        ctk.CTkEntry(drow, textvariable=self.dest_var).pack(side="left", fill="x", expand=True)
        ctk.CTkButton(
            drow, text="Browse…", width=90, command=self._browse_dest,
            fg_color=ACCENT, hover_color=ACCENT_HOVER,
        ).pack(side="left", padx=6)
        self.keep_dest = ctk.BooleanVar(value=False)
        ctk.CTkCheckBox(
            drow,
            text="Keep this path between jobs",
            variable=self.keep_dest,
            fg_color=ACCENT,
        ).pack(side="left")

        # BA2 packing, right under the destination path. When enabled, running the
        # queue packs each job's output into the BA2 in its destination - convert
        # and pack in one pass; no separate button.
        ba2row = ctk.CTkFrame(destf, fg_color="transparent")
        ba2row.pack(fill="x", padx=10, pady=1)
        self.pack_enabled = ctk.BooleanVar(value=False)
        ctk.CTkCheckBox(
            ba2row, text="Pack into BA2 on run", variable=self.pack_enabled,
            command=self._sync_pack_controls, fg_color=ACCENT,
        ).pack(side="left")
        self.pack_compress = ctk.BooleanVar(value=True)
        self.pack_compress_cb = ctk.CTkCheckBox(
            ba2row, text="Compress", variable=self.pack_compress, fg_color=ACCENT)
        self.pack_compress_cb.pack(side="left", padx=(16, 0))
        self.pack_delete_loose = ctk.BooleanVar(value=False)
        self.pack_delete_cb = ctk.CTkCheckBox(
            ba2row, text="Delete loose after", variable=self.pack_delete_loose, fg_color=DANGER)
        self.pack_delete_cb.pack(side="left", padx=12)

        ba2row2 = ctk.CTkFrame(destf, fg_color="transparent")
        ba2row2.pack(fill="x", padx=10, pady=1)
        ctk.CTkLabel(ba2row2, text="Target BA2").pack(side="left")
        self.pack_target_var = ctk.StringVar(value="")
        self.pack_target_entry = ctk.CTkEntry(ba2row2, textvariable=self.pack_target_var)
        self.pack_target_entry.pack(side="left", fill="x", expand=True, padx=6)
        self.pack_target_btn = ctk.CTkButton(
            ba2row2, text="BA2…", width=70, command=self._browse_pack_target,
            fg_color=ACCENT, hover_color=ACCENT_HOVER)
        self.pack_target_btn.pack(side="left")
        self.pack_target_clear = ctk.CTkButton(
            ba2row2, text="Clear", width=60, command=self._clear_pack_target,
            fg_color="#3a3f3a", hover_color="#4a504a")
        self.pack_target_clear.pack(side="left", padx=6)

        self.pack_help = ctk.CTkLabel(
            destf,
            text=(
                "When on, each job also packs its destination's Meshes tree into a BA2 so OAR "
                "loads it directly. Leave Target BA2 blank to auto-use the '- Main.ba2' in the "
                "destination (or create '<Plugin> - Main.ba2'); or pick/name an exact file with "
                "BA2… (existing = merge, new = create). Loose files override a BA2 - tick "
                "'Delete loose after' to activate it. Runs with Confirm & Run Queue / Run Current."
            ),
            text_color=MUTED, font=ctk.CTkFont(size=11), justify="left", anchor="w",
            wraplength=1000,
        )
        self.pack_help.pack(fill="x", padx=10, pady=(0, 1))
        self._sync_pack_controls()

        nrow = ctk.CTkFrame(destf, fg_color="transparent")
        nrow.pack(fill="x", padx=10, pady=(1, 6))
        ctk.CTkLabel(nrow, text="Pack").pack(side="left")
        self.pack_var = ctk.StringVar(value="OAR Conversion")
        ctk.CTkEntry(nrow, textvariable=self.pack_var, width=160).pack(side="left", padx=6)
        ctk.CTkLabel(nrow, text="TR SubMod").pack(side="left")
        self.tr_name_var = ctk.StringVar(value="Tactical Reload")
        ctk.CTkEntry(nrow, textvariable=self.tr_name_var, width=170).pack(side="left", padx=6)
        ctk.CTkLabel(nrow, text="Idle SubMod").pack(side="left")
        self.idle_name_var = ctk.StringVar(value="Idle Empty")
        ctk.CTkEntry(nrow, textvariable=self.idle_name_var, width=150).pack(side="left", padx=6)

        # --- Operations ---
        ops = ctk.CTkFrame(body, fg_color=PANEL, corner_radius=8)
        ops.pack(fill="x", **pad)
        ctk.CTkLabel(
            ops,
            text="Current job: operations",
            font=ctk.CTkFont(size=13, weight="bold"),
        ).pack(anchor="w", padx=10, pady=(6, 1))

        self.do_tr = ctk.BooleanVar(value=True)
        self.do_idle = ctk.BooleanVar(value=False)
        self.do_3rd = ctk.BooleanVar(value=False)
        self.do_esp = ctk.BooleanVar(value=False)
        self.remove_kw = ctk.BooleanVar(value=True)
        self.remove_master = ctk.BooleanVar(value=True)
        self.overwrite = ctk.BooleanVar(value=False)

        orow = ctk.CTkFrame(ops, fg_color="transparent")
        orow.pack(fill="x", padx=10, pady=1)
        ctk.CTkCheckBox(orow, text="Tactical Reload → OAR", variable=self.do_tr, fg_color=ACCENT).pack(side="left")
        ctk.CTkCheckBox(orow, text="Idle Empty", variable=self.do_idle, fg_color=ACCENT).pack(side="left", padx=12)
        ctk.CTkCheckBox(orow, text="Include 3rd person", variable=self.do_3rd, fg_color=ACCENT).pack(side="left")

        self.esp_frame = ctk.CTkFrame(ops, fg_color="transparent")
        self.esp_frame.pack(fill="x", padx=10, pady=1)
        self.esp_check = ctk.CTkCheckBox(
            self.esp_frame,
            text="Patch ESP (strip AnimsReloadReserve / drop TR master if unused)",
            variable=self.do_esp,
            fg_color=ACCENT,
            command=self._sync_esp_controls,
        )
        self.esp_check.pack(side="left")
        self.kw_check = ctk.CTkCheckBox(
            self.esp_frame, text="Strip keyword", variable=self.remove_kw, fg_color=ACCENT
        )
        self.kw_check.pack(side="left", padx=10)
        self.master_check = ctk.CTkCheckBox(
            self.esp_frame, text="Drop TR master if unused", variable=self.remove_master, fg_color=ACCENT
        )
        self.master_check.pack(side="left")

        erow = ctk.CTkFrame(ops, fg_color="transparent")
        erow.pack(fill="x", padx=10, pady=(1, 6))
        ctk.CTkLabel(erow, text="Idle bones").pack(side="left")
        self.bones_var = ctk.StringVar(value="WeaponBolt")
        ctk.CTkEntry(erow, textvariable=self.bones_var, width=140).pack(side="left", padx=6)
        ctk.CTkLabel(erow, text="Manual IsEquipped FormID (single-weapon jobs only)").pack(side="left")
        self.equip_fid_var = ctk.StringVar(value="")
        ctk.CTkEntry(erow, textvariable=self.equip_fid_var, width=80).pack(side="left", padx=4)
        ctk.CTkLabel(erow, text="plugin").pack(side="left")
        self.equip_plugin_var = ctk.StringVar(value="")
        ctk.CTkEntry(erow, textvariable=self.equip_plugin_var, width=120).pack(side="left", padx=4)

        # --- Weapon folders (formerly "anim roots") ---
        rootsf = ctk.CTkFrame(body, fg_color=PANEL, corner_radius=8)
        rootsf.pack(fill="x", **pad)
        rhead = ctk.CTkFrame(rootsf, fg_color="transparent")
        rhead.pack(fill="x", padx=10, pady=(6, 0))
        ctk.CTkLabel(
            rhead,
            text="Weapon folders to convert",
            font=ctk.CTkFont(size=13, weight="bold"),
        ).pack(side="left")
        ctk.CTkButton(
            rhead, text="Rescan", width=80, command=self._scan,
            fg_color=ACCENT, hover_color=ACCENT_HOVER,
        ).pack(side="left", padx=6)
        ctk.CTkButton(
            rhead, text="All", width=50,
            command=lambda: self._set_all_roots(True), fg_color="#3a3f3a",
        ).pack(side="left")
        ctk.CTkButton(
            rhead, text="None", width=50,
            command=lambda: self._set_all_roots(False), fg_color="#3a3f3a",
        ).pack(side="left", padx=4)

        ctk.CTkLabel(
            rootsf,
            text=(
                "Checked = copied into the SubMod. A folder gets its own weapon match "
                "(-> shown inline) and IsEquipped SubMod whenever the ESP has 2+ weapons."
            ),
            text_color=MUTED,
            font=ctk.CTkFont(size=11),
            justify="left",
            anchor="w",
            wraplength=1000,
        ).pack(fill="x", padx=10, pady=(0, 1))

        self.roots_frame = ctk.CTkScrollableFrame(rootsf, height=90, fg_color="#1e221e")
        self.roots_frame.pack(fill="x", padx=10, pady=(1, 6))
        _debounce_scrollable(self.roots_frame)

        # --- Queue actions ---
        qact = ctk.CTkFrame(body, fg_color=PANEL, corner_radius=8)
        qact.pack(fill="x", **pad)
        brow = ctk.CTkFrame(qact, fg_color="transparent")
        brow.pack(fill="x", padx=10, pady=6)
        ctk.CTkButton(
            brow, text="Preview Current", command=self._preview_current,
            fg_color="#3a3f3a", hover_color="#4a504a", width=130,
        ).pack(side="left")
        ctk.CTkButton(
            brow, text="Add to Queue", command=self._add_to_queue,
            fg_color=ACCENT, hover_color=ACCENT_HOVER, width=120,
        ).pack(side="left", padx=8)
        ctk.CTkCheckBox(
            brow, text="Overwrite existing", variable=self.overwrite, fg_color=DANGER
        ).pack(side="left", padx=6)

        # --- Queue list ---
        queuef = ctk.CTkFrame(body, fg_color=PANEL, corner_radius=8)
        queuef.pack(fill="x", **pad)
        qhead = ctk.CTkFrame(queuef, fg_color="transparent")
        qhead.pack(fill="x", padx=10, pady=(6, 1))
        ctk.CTkLabel(qhead, text="Job queue", font=ctk.CTkFont(size=13, weight="bold")).pack(side="left")
        self.queue_count_label = ctk.CTkLabel(qhead, text="(0)", text_color=MUTED)
        self.queue_count_label.pack(side="left", padx=6)
        ctk.CTkButton(
            qhead, text="Remove Selected", width=120, command=self._remove_selected_queue,
            fg_color="#3a3f3a",
        ).pack(side="right", padx=4)
        ctk.CTkButton(
            qhead, text="Clear Queue", width=100, command=self._clear_queue,
            fg_color="#3a3f3a",
        ).pack(side="right", padx=4)

        self.queue_frame = ctk.CTkScrollableFrame(queuef, height=80, fg_color="#1e221e")
        self.queue_frame.pack(fill="x", padx=10, pady=(1, 3))
        _debounce_scrollable(self.queue_frame)
        self.queue_select_vars: list[ctk.BooleanVar] = []

        qrun = ctk.CTkFrame(queuef, fg_color="transparent")
        qrun.pack(fill="x", padx=10, pady=(0, 6))
        ctk.CTkButton(
            qrun, text="Preview Queue", command=self._preview_queue,
            fg_color="#3a3f3a", hover_color="#4a504a", width=120,
        ).pack(side="left")
        ctk.CTkButton(
            qrun, text="Confirm & Run Queue", command=self._run_queue,
            fg_color=ACCENT, hover_color=ACCENT_HOVER, width=170,
        ).pack(side="left", padx=8)
        ctk.CTkButton(
            qrun, text="Run Current Only", command=self._run_current,
            fg_color="#3a3f3a", hover_color="#4a504a", width=130,
        ).pack(side="left")
        # Session preference (not per-job): wipe BA2_Extracted/ after the run finishes.
        # Default off so kept/failed extractions stay available for inspection.
        self.clear_cache_after = ctk.BooleanVar(value=False)
        ctk.CTkCheckBox(
            qrun,
            text="Clear BA2 cache after jobs",
            variable=self.clear_cache_after,
            fg_color=ACCENT,
        ).pack(side="left", padx=(12, 0))

        # Pinned log (outside scrollable body so it always fits)
        log_bar = ctk.CTkFrame(self, fg_color=PANEL, corner_radius=0)
        log_bar.pack(fill="x", side="bottom")
        log_head = ctk.CTkFrame(log_bar, fg_color="transparent")
        log_head.pack(fill="x", padx=10, pady=(4, 0))
        ctk.CTkLabel(log_head, text="Log", font=ctk.CTkFont(size=12, weight="bold")).pack(side="left")
        self.log_path_label = ctk.CTkLabel(log_head, text="", text_color=MUTED, font=ctk.CTkFont(size=10))
        self.log_path_label.pack(side="left", padx=8)
        ctk.CTkButton(
            log_head, text="Open Log Folder", width=120, command=self._open_log_folder,
            fg_color="#3a3f3a",
        ).pack(side="right")

        self.log = ctk.CTkTextbox(log_bar, height=110, fg_color="#121512", text_color=TEXT)
        self.log.pack(fill="x", padx=10, pady=(3, 6))
        self.log_path_label.configure(text=str(self.log_path))
        self._log(
            "Ready. Pick Source Folder (ESP auto-detects), set destination, Rescan if needed, "
            "then Preview / Add to Queue."
        )

    # ----- logging / labels -----

    def _log(self, msg: str) -> None:
        line = msg if msg.endswith("\n") else msg + "\n"
        try:
            self.log.insert("end", line)
            self.log.see("end")
        except Exception:  # noqa: BLE001
            pass
        try:
            with self.log_path.open("a", encoding="utf-8") as fh:
                fh.write(line)
        except OSError:
            pass

    def _open_log_folder(self) -> None:
        folder = self.log_path.parent
        try:
            import os

            os.startfile(str(folder))  # type: ignore[attr-defined]
        except Exception as exc:  # noqa: BLE001
            mb.showinfo("Log folder", f"{folder}\n\n({exc})")

    def _refresh_inputs_label(self) -> None:
        lines = []
        if self.ba2_path:
            lines.append(f"BA2: {self.ba2_path} (extracted -> {self.ba2_extract_dir})")
        else:
            for p in self.source_dirs:
                lines.append(f"Source: {p}")
        for p in self.subgraph_paths:
            lines.append(f"Subgraph: {p}")
        if self.esp_path:
            lines.append(f"ESP: {self.esp_path}")
        self.inputs_label.configure(
            text="\n".join(lines)
            if lines
            else "No inputs yet. Pick a Source Folder or a BA2 Archive (ESP is auto-detected)."
        )

    def _apply_auto_names(self, pack: str) -> None:
        """Set pack + TR/Idle SubMod names from a source/ESP stem.

        `pack` may still carry a trailing separator left over from
        `_strip_ba2_main_suffix` (e.g. "SomeMod -"), which reads fine inside a
        longer SubMod name ("SomeMod - Tactical Reload") but looks like a typo
        as a standalone Pack name ("SomeMod -"). So the Pack field gets that
        trailing punctuation trimmed off, while the SubMod names keep it.
        """
        pack = pack.strip() or "OAR Conversion"
        pack_label = pack.rstrip(" -_") or pack
        self.pack_var.set(pack_label)
        self.tr_name_var.set(f"{pack} Tactical Reload")
        self.idle_name_var.set(f"{pack} Idle Empty")

    # ----- form inputs -----

    def _discard_active_ba2(self) -> None:
        """Drop (and, unless kept, delete) any BA2 extraction from the current form.

        Called before switching to a plain Source Folder or picking a different BA2, so
        an abandoned extraction (never added to the queue, so run_job never cleans it up)
        does not linger under BA2_Extracted/ forever.
        """
        if self.ba2_extract_dir is None:
            return
        old_dir = self.ba2_extract_dir
        if self.keep_ba2.get():
            self._log(f"Keeping previous BA2 extraction (user preference): {old_dir}")
        else:
            try:
                shutil.rmtree(old_dir, ignore_errors=True)
                self._log(f"Discarded unused BA2 extraction: {old_dir}")
            except OSError as exc:
                self._log(f"Warning: could not remove {old_dir}: {exc}")
        self.ba2_path = None
        self.ba2_extract_dir = None

    def _clear_ba2_cache(self) -> None:
        """Delete the whole BA2_Extracted/ tree after a run (session 'clear cache' option).

        Removes every leftover extraction folder, including ones kept by per-job
        'Keep extracted BA2 files' or left behind after a failed job. Also drops any
        form-side reference that pointed into that tree so the UI does not keep a
        path that no longer exists.
        """
        cache_root = _tool_dir() / "BA2_Extracted"
        if not cache_root.exists():
            self._log("BA2 cache already empty (nothing under BA2_Extracted/).")
            return
        try:
            entries = list(cache_root.iterdir())
        except OSError as exc:
            self._log(f"Warning: could not list BA2 cache {cache_root}: {exc}")
            return
        removed = 0
        for entry in entries:
            try:
                if entry.is_dir():
                    shutil.rmtree(entry, ignore_errors=False)
                else:
                    entry.unlink(missing_ok=True)
                removed += 1
            except OSError as exc:
                self._log(f"Warning: could not remove BA2 cache entry {entry}: {exc}")
        # Drop the empty root too so the next extraction recreates it cleanly.
        try:
            cache_root.rmdir()
        except OSError:
            pass
        if self.ba2_extract_dir is not None:
            self.ba2_path = None
            self.ba2_extract_dir = None
            self._refresh_inputs_label()
        self._log(f"Cleared BA2 cache: removed {removed} entr{'y' if removed == 1 else 'ies'} under {cache_root}")

    def _set_source(self) -> None:
        """One primary source folder per job (replaces previous)."""
        p = fd.askdirectory(title="Source mod / meshes folder for this job")
        if not p:
            return
        self._discard_active_ba2()
        folder = Path(p)
        self.source_dirs = [folder]
        self._apply_auto_names(folder.name)
        self._autodetect_esp(folder)
        self._refresh_inputs_label()
        self._scan()

    def _set_ba2(self) -> None:
        """Pick a BA2 archive in lieu of a source folder; extract meshes\\actors from it."""
        p = fd.askopenfilename(
            title="BA2 archive for this job (in lieu of a source folder)",
            filetypes=[("Fallout 4 archives", "*.ba2"), ("All", "*.*")],
        )
        if not p:
            return
        self._discard_active_ba2()
        ba2_path = Path(p)
        extract_root = _tool_dir() / "BA2_Extracted"
        self._log(f"Extracting meshes\\actors from {ba2_path.name}…")
        try:
            extract_dir = extract_ba2_source(ba2_path, extract_root, log=self._log)
        except Ba2Error as exc:
            self._log(f"BA2 extraction failed: {exc}")
            mb.showerror("BA2 extraction failed", str(exc))
            return
        except OSError as exc:
            self._log(f"BA2 extraction failed: {exc}")
            mb.showerror("BA2 extraction failed", str(exc))
            return

        self.ba2_path = ba2_path
        self.ba2_extract_dir = extract_dir
        self.source_dirs = [extract_dir]
        self._apply_auto_names(_strip_ba2_main_suffix(ba2_path.stem))
        # ESPs ship as loose files next to the BA2, not inside it.
        self._autodetect_esp(ba2_path.parent)
        self._refresh_inputs_label()
        self._scan()

    def _autodetect_esp(self, folder: Path) -> None:
        plugins = _discover_plugins(folder)
        if not plugins:
            self._log(f"No ESP/ESM/ESL found directly in {folder}")
            return
        if len(plugins) == 1:
            self._set_esp(plugins[0], from_autodetect=True)
            return
        # Prefer a single non-_OAR plugin if that uniquely identifies the source
        primary = [p for p in plugins if not p.stem.lower().endswith("_oar")]
        if len(primary) == 1:
            self._set_esp(primary[0], from_autodetect=True)
            self._log(
                f"Auto-selected {primary[0].name} "
                f"(ignored {len(plugins) - 1} other plugin(s) in folder)."
            )
            return
        dlg = EspPickerDialog(self, plugins)
        if dlg.result is not None:
            self._set_esp(dlg.result, from_autodetect=True)
        else:
            self._log("ESP selection skipped.")

    def _add_subgraph(self) -> None:
        paths = fd.askopenfilenames(
            title="Subgraph text for this job",
            filetypes=[("Text", "*.txt"), ("All", "*.*")],
        )
        for p in paths:
            path = Path(p)
            if path not in self.subgraph_paths:
                self.subgraph_paths.append(path)
        self._refresh_inputs_label()

    def _choose_esp(self) -> None:
        p = fd.askopenfilename(
            title="ESP/ESM/ESL for this job",
            filetypes=[("Plugins", "*.esp *.esm *.esl"), ("All", "*.*")],
        )
        if not p:
            return
        self._set_esp(Path(p), from_autodetect=False)

    def _set_esp(self, path: Path, *, from_autodetect: bool) -> None:
        self.esp_path = path
        parent = path.parent
        if not self.source_dirs:
            self.source_dirs = [parent]
            self._apply_auto_names(parent.name if from_autodetect else path.stem)
        try:
            info = parse_esp(path)
            if info.weapons:
                w = info.weapons[0]
                self.equip_fid_var.set(w["form_id_hex"])
                self.equip_plugin_var.set(path.name)
            if not from_autodetect:
                # Manual pick: refresh names from ESP stem when still defaults
                cur_pack = self.pack_var.get().strip()
                if cur_pack in ("", "OAR Conversion") or cur_pack == parent.name:
                    self._apply_auto_names(path.stem)
            self._log(
                f"ESP: {path.name}; masters={info.masters}; WEAP count={len(info.weapons)}"
            )
        except Exception as exc:  # noqa: BLE001
            self._log(f"ESP parse warning: {exc}")
        self._refresh_inputs_label()
        self._sync_esp_controls()

    def _clear_form(self, *, keep_queued_ba2: bool = False) -> None:
        """Reset the current-job form so the next folder can be configured.

        keep_queued_ba2=True is used right after Add to Queue: the queued JobOptions
        snapshot already owns the ba2_extract_dir reference (run_job cleans it up when
        that job runs), so the form must forget it here WITHOUT deleting the folder.
        """
        if self.ba2_extract_dir is not None and not keep_queued_ba2:
            self._discard_active_ba2()
        else:
            self.ba2_path = None
            self.ba2_extract_dir = None
        self.source_dirs.clear()
        self.subgraph_paths.clear()
        self.esp_path = None
        self.scanned_roots.clear()
        self.root_vars.clear()
        self._root_weapon_labels.clear()
        if not self.keep_dest.get():
            self.dest_var.set("")
        self.pack_var.set("OAR Conversion")
        self.tr_name_var.set("Tactical Reload")
        self.idle_name_var.set("Idle Empty")
        self.bones_var.set("WeaponBolt")
        self.equip_fid_var.set("")
        self.equip_plugin_var.set("")
        self.do_tr.set(True)
        self.do_idle.set(False)
        self.do_3rd.set(False)
        self.do_esp.set(False)
        self.remove_kw.set(True)
        self.remove_master.set(True)
        self.overwrite.set(False)
        self.keep_ba2.set(False)
        self._render_roots()
        self._refresh_inputs_label()
        self._sync_esp_controls()

    # ------------------------------------------------------------------
    # BA2 packing (runs as part of the queue when enabled)
    # ------------------------------------------------------------------

    def _sync_pack_controls(self) -> None:
        """Grey the BA2 sub-controls unless BA2 packing is enabled."""
        on = bool(self.pack_enabled.get())
        state = "normal" if on else "disabled"
        for name in ("pack_compress_cb", "pack_delete_cb", "pack_target_entry",
                     "pack_target_btn", "pack_target_clear"):
            widget = getattr(self, name, None)
            try:
                if widget is not None:
                    widget.configure(state=state)
            except Exception:  # noqa: BLE001
                pass

    def _browse_pack_target(self) -> None:
        initial = self.dest_var.get().strip() or None
        p = fd.asksaveasfilename(
            title="Target BA2 (pick an existing one to merge, or type a new name)",
            defaultextension=".ba2",
            filetypes=[("BA2 archives", "*.ba2")],
            initialdir=initial,
            confirmoverwrite=False,  # picking an existing BA2 means "merge", not overwrite
        )
        if p:
            self.pack_target_var.set(p)

    def _clear_pack_target(self) -> None:
        self.pack_target_var.set("")

    def _find_existing_ba2(self, dest_dir: Path, plugin_stem: str | None) -> Path | None:
        """An existing BA2 in dest_dir to merge into, or None to create fresh.

        Prefers '<plugin> - Main.ba2', then any single '- Main.ba2', then a single
        '.ba2'. Ignores our own .bak/.tmp. Ambiguous folders (several candidates)
        return None so a fresh, correctly-named archive is created instead.
        """
        candidates = [p for p in dest_dir.glob("*.ba2")
                      if p.is_file() and not p.name.lower().endswith((".bak", ".tmp"))]
        if not candidates:
            return None
        if plugin_stem:
            want = f"{plugin_stem} - main.ba2".lower()
            for p in candidates:
                if p.name.lower() == want:
                    return p
        mains = [p for p in candidates if p.name.lower().endswith(" - main.ba2")]
        if len(mains) == 1:
            return mains[0]
        if len(candidates) == 1:
            return candidates[0]
        return None

    def _plugin_stem_for(self, dest_dir: Path, esp_path: Path | None) -> str | None:
        """Best base name for the BA2: a plugin in the destination, else the job's ESP."""
        for pattern in ("*.esp", "*.esm", "*.esl"):
            for plugin in sorted(dest_dir.glob(pattern)):
                if plugin.is_file():
                    return plugin.stem
        if esp_path is not None:
            return esp_path.stem
        return None

    def _pack_job(self, dest_dir: Path, esp_path: Path | None, *,
                  compress: bool, delete_loose: bool, target: str, log=None) -> bool:
        """Pack dest_dir's Meshes tree into the BA2 there. Returns True on success.

        Settings are passed in (snapshotted on the main thread) so this can run on
        the run worker without touching Tk. `log` is the thread-safe logger; it
        defaults to the direct logger for a main-thread call. Merges into an
        existing '- Main.ba2' (or the chosen target) if present, otherwise creates
        '<plugin> - Main.ba2'. Verified before replacing; existing archive is
        backed up first.
        """
        log = log or self._log
        meshes = self._find_meshes_dir(dest_dir)
        if meshes is None:
            log(f"BA2: no Meshes folder in {dest_dir}; nothing to pack.")
            return True  # not a failure - just nothing to do
        if meshes.name.lower().endswith(".mohidden"):
            log(f"BA2: source tree is MO2-hidden ({meshes.name}); packing as Meshes\\")

        plugin_stem = self._plugin_stem_for(dest_dir, esp_path)
        try:
            typed_target = target.strip()
            if typed_target:
                # An explicit target file overrides the auto-resolve. Existing file
                # -> merge into it; a new path -> create it there.
                out_path = Path(typed_target)
                if out_path.suffix.lower() != ".ba2":
                    out_path = out_path.with_suffix(".ba2")
                if out_path.is_file():
                    log(f"BA2: merging into chosen {out_path.name} …")
                    builder = ba2_write.merge_into_existing(out_path, {}, compress=compress)
                else:
                    log(f"BA2: creating chosen {out_path.name} …")
                    builder = ba2_write.Ba2Builder(compress=compress)
            else:
                existing = self._find_existing_ba2(dest_dir, plugin_stem)
                if existing is not None:
                    out_path = existing
                    log(f"BA2: merging into existing {existing.name} …")
                    builder = ba2_write.merge_into_existing(existing, {}, compress=compress)
                else:
                    name = f"{plugin_stem} - Main" if plugin_stem else f"{dest_dir.name} - Main"
                    out_path = dest_dir / f"{name}.ba2"
                    log(f"BA2: creating {out_path.name} …")
                    builder = ba2_write.Ba2Builder(compress=compress)

            added = builder.add_tree(meshes, prefix="Meshes")
            log(f"BA2: {added} file(s) from {meshes.name}\\")
            if added == 0:
                log("BA2: nothing under Meshes to pack; skipped.")
                return True

            tmp_out = out_path.with_name(out_path.name + ".tmp")
            builder.write(tmp_out)
            info = ba2_write.parse_ba2(tmp_out)
            if len(info.entries) != len(builder):
                tmp_out.unlink(missing_ok=True)
                raise ba2_write.Ba2Error(
                    f"verification failed: wrote {len(builder)} but re-read {len(info.entries)}")
            if out_path.exists():
                backup = out_path.with_name(out_path.name + ".bak")
                shutil.copy2(out_path, backup)
                log(f"  backed up existing archive -> {backup.name}")
                out_path.unlink()
            shutil.move(str(tmp_out), str(out_path))
            log(f"BA2: wrote {out_path.name} ({len(builder)} files, verified)")

            if delete_loose:
                shutil.rmtree(meshes)
                log(f"  deleted loose {meshes.name}\\ - the BA2 now takes effect")
            else:
                log("  loose Meshes kept; they override the BA2 until removed.")
            return True
        except Exception as exc:  # noqa: BLE001
            log(f"BA2 ERROR: {exc}")
            return False

    def _find_meshes_dir(self, src_dir: Path) -> Path | None:
        """The Meshes tree under src_dir, or src_dir itself if it is one. None if neither.

        Also recognises MO2's hidden rename 'Meshes.mohidden' - a converted output
        folder whose Meshes tree the user hid in MO2 to swap it for a BA2. A plain
        'Meshes' is preferred when both are present. It is always packed under the
        real 'Meshes\\' prefix regardless of the folder's on-disk name.
        """
        meshes_names = ("meshes", "meshes.mohidden")
        if not src_dir.is_dir():
            return None
        if src_dir.name.lower() in meshes_names:
            return src_dir
        hidden: Path | None = None
        for child in src_dir.iterdir():
            if not child.is_dir():
                continue
            low = child.name.lower()
            if low == "meshes":
                return child
            if low == "meshes.mohidden":
                hidden = child
        return hidden

    def _browse_dest(self) -> None:
        p = fd.askdirectory(title="Destination folder for this job")
        if p:
            self.dest_var.set(p)

    def _sync_esp_controls(self) -> None:
        has_esp = self.esp_path is not None and self.esp_path.is_file()
        state = "normal" if has_esp else "disabled"
        self.esp_check.configure(state=state)
        self.kw_check.configure(state=state if self.do_esp.get() else "disabled")
        self.master_check.configure(state=state if self.do_esp.get() else "disabled")
        if not has_esp:
            self.do_esp.set(False)

    def _job_options(self) -> JobOptions:
        bones = [b.strip() for b in self.bones_var.get().split(",") if b.strip()]
        selected = []
        for root in self.scanned_roots:
            key = self._root_key(root)
            var = self.root_vars.get(key)
            if var is not None and var.get():
                selected.append(root)
        fid = self.equip_fid_var.get().strip() or None
        plugin = self.equip_plugin_var.get().strip() or None
        dest = Path(self.dest_var.get()) if self.dest_var.get().strip() else None
        return JobOptions(
            source_dirs=list(self.source_dirs),
            subgraph_paths=list(self.subgraph_paths),
            esp_path=self.esp_path,
            destination=dest,
            ba2_path=self.ba2_path,
            ba2_extract_dir=self.ba2_extract_dir,
            keep_ba2_extracted=self.keep_ba2.get(),
            do_tactical_reload=self.do_tr.get(),
            do_idle_empty=self.do_idle.get(),
            include_1st=True,
            include_3rd=self.do_3rd.get(),
            selected_roots=list(selected),
            pack_name=self.pack_var.get().strip() or "OAR Conversion",
            tr_submod_name=self.tr_name_var.get().strip() or "Tactical Reload",
            idle_submod_name=self.idle_name_var.get().strip() or "Idle Empty",
            idle_bones=bones or ["WeaponBolt"],
            equipped_form_id=fid,
            equipped_plugin=plugin,
            patch_esp=self.do_esp.get(),
            remove_tr_keyword=self.remove_kw.get(),
            remove_tr_master=self.remove_master.get(),
            overwrite=self.overwrite.get(),
        )

    @staticmethod
    def _root_key(root: AnimRoot) -> str:
        return f"{root.source_mod}::{root.perspective}::{root.name}"

    def _match_groups(self, opts: JobOptions, roots: list[AnimRoot]) -> list[RootWeaponGroup]:
        """Weapon-match roots for display only (Scan/queue summaries); never raises.

        Mirrors engine.build_preview's own matching so the checkbox list and queue
        summary agree with what a Run will actually produce, without needing to run a
        full preview just to find out.
        """
        if not roots:
            return []
        esp_info = None
        if opts.esp_path and opts.esp_path.is_file():
            try:
                esp_info = parse_esp(opts.esp_path)
            except Exception:  # noqa: BLE001
                esp_info = None
        try:
            subgraphs = discover_subgraphs(opts) if (esp_info or opts.subgraph_paths) else []
        except Exception:  # noqa: BLE001
            subgraphs = []
        try:
            return match_roots_to_weapons(
                roots, esp_info, subgraphs,
                include_1st=opts.include_1st, include_3rd=opts.include_3rd,
            )
        except Exception:  # noqa: BLE001
            return []

    @staticmethod
    def _build_root_labels(groups: list[RootWeaponGroup]) -> dict[str, str]:
        """root_key -> ' -> Weapon(s)' suffix, only for a real multi-weapon split.

        A single matched weapon (or none at all) is the common case already implied by
        the plain root checkbox, so it stays unlabeled to keep that case exactly as
        compact as before Scan ever ran.

        ``match_roots_to_weapons`` expands a root shared by several weapons into one
        group per weapon (so Run emits one SubMod per weapon), which means the same
        root can now appear in multiple groups here. Collect those back per root so a
        checkbox still reads as "this one folder covers N weapons" instead of only
        showing whichever weapon's group happened to be processed last.
        """
        matched = [g for g in groups if g.weapons]
        if len(matched) < 2:
            return {}
        by_root: dict[str, list[WeaponMatch]] = {}
        for g in matched:
            for w in g.weapons:
                for r in g.roots:
                    by_root.setdefault(OARConversionApp._root_key(r), []).append(w)
        labels: dict[str, str] = {}
        for key, weapons in by_root.items():
            if len(weapons) == 1:
                w = weapons[0]
                labels[key] = f"  \u2192  {w.edid} ({w.form_id_hex})"
            else:
                edids = ", ".join(w.edid for w in weapons)
                labels[key] = f"  \u2192  {len(weapons)} weapons ({edids}) - split into {len(weapons)} SubMods"
        return labels

    def _scan(self) -> None:
        opts = self._job_options()
        if not opts.source_dirs and opts.esp_path:
            opts.source_dirs = [opts.esp_path.parent]
            self.source_dirs = list(opts.source_dirs)
            self._refresh_inputs_label()
        if not opts.source_dirs:
            self._log("Scan skipped: no source folder.")
            return
        self.scanned_roots = discover_roots(opts)
        groups = self._match_groups(opts, self.scanned_roots)
        self._root_weapon_labels = self._build_root_labels(groups)
        self._render_roots()
        n_matched = len([g for g in groups if g.weapons])
        extra = f"; {n_matched} distinct weapon(s) matched -> will split into {n_matched} SubMod(s) per operation" if n_matched > 1 else ""
        self._log(f"Scan found {len(self.scanned_roots)} weapon folder(s) for current job{extra}.")

    def _render_roots(self) -> None:
        for w in self.roots_frame.winfo_children():
            w.destroy()
        self.root_vars.clear()
        if not self.scanned_roots:
            ctk.CTkLabel(
                self.roots_frame,
                text="No weapon folders yet. Set a Source Folder (auto-scans) or click Rescan.",
                text_color=MUTED,
            ).pack(anchor="w", pady=2)
            return
        for root in self.scanned_roots:
            key = self._root_key(root)
            var = ctk.BooleanVar(value=True)
            self.root_vars[key] = var
            label = f"[{root.perspective}] {root.name}" + self._root_weapon_labels.get(key, "")
            ctk.CTkCheckBox(
                self.roots_frame, text=label, variable=var, fg_color=ACCENT
            ).pack(anchor="w", pady=1)

    def _set_all_roots(self, value: bool) -> None:
        for var in self.root_vars.values():
            var.set(value)

    # ----- queue -----

    def _job_summary(self, opts: JobOptions, index: int | None = None) -> str:
        src = opts.source_dirs[0].name if opts.source_dirs else "(no source)"
        dest = str(opts.destination) if opts.destination else "(no dest)"
        n_matched = len([g for g in self._match_groups(opts, opts.selected_roots) if g.weapons])
        submod_tag = f" ({n_matched}x SubMods)" if n_matched > 1 else ""
        ops = []
        if opts.do_tactical_reload:
            ops.append(f"TR:{opts.tr_submod_name}{submod_tag}")
        if opts.do_idle_empty:
            ops.append(f"Idle:{opts.idle_submod_name}{submod_tag}")
        if opts.patch_esp:
            ops.append("ESP")
        roots = ", ".join(r.name for r in opts.selected_roots) or "(no folders)"
        prefix = f"#{index + 1} " if index is not None else ""
        return (
            f"{prefix}{src} | pack={opts.pack_name} | {' '.join(ops) or 'none'} | "
            f"folders=[{roots}] | dest={dest}"
        )

    def _refresh_queue_view(self) -> None:
        for w in self.queue_frame.winfo_children():
            w.destroy()
        self.queue_select_vars = []
        self.queue_count_label.configure(text=f"({len(self.queue)})")
        if not self.queue:
            ctk.CTkLabel(
                self.queue_frame,
                text="Queue is empty. Configure a job above and click Add to Queue.",
                text_color=MUTED,
            ).pack(anchor="w", pady=4)
            return
        for i, opts in enumerate(self.queue):
            var = ctk.BooleanVar(value=False)
            self.queue_select_vars.append(var)
            ctk.CTkCheckBox(
                self.queue_frame,
                text=self._job_summary(opts, i),
                variable=var,
                fg_color=ACCENT,
            ).pack(anchor="w", pady=2)

    def _ensure_roots_for_preview(self, opts: JobOptions) -> JobOptions:
        """If the form has no selection yet, auto-scan so Preview has something to show."""
        if opts.selected_roots or not (opts.do_tactical_reload or opts.do_idle_empty):
            return opts
        if not self.scanned_roots:
            self._scan()
        if self.scanned_roots and not opts.selected_roots:
            # Re-read selection after scan (all checked by default)
            return self._job_options()
        return opts

    def _add_to_queue(self) -> None:
        opts = self._ensure_roots_for_preview(self._job_options())
        preview = build_preview(opts)
        if preview.errors:
            self._log("Cannot queue:\n  " + "\n  ".join(preview.errors))
            mb.showerror("Cannot queue", "\n".join(preview.errors))
            return
        if not preview.plans and not opts.patch_esp:
            msg = "Nothing to do. Scan and select weapon folders, or enable ESP patch."
            self._log(msg)
            mb.showerror("Cannot queue", msg)
            return
        if (opts.do_tactical_reload or opts.do_idle_empty) and not opts.selected_roots:
            msg = "Scan and select at least one weapon folder."
            self._log(msg)
            mb.showerror("Cannot queue", msg)
            return

        snapshot = copy.deepcopy(opts)
        self.queue.append(snapshot)
        self._refresh_queue_view()
        self._log(f"Queued job #{len(self.queue)}: {self._job_summary(snapshot)}")
        # keep_queued_ba2=True: the snapshot above now owns ba2_extract_dir: run_job will
        # delete/keep it when this job actually runs, so the form must not delete it now.
        self._clear_form(keep_queued_ba2=True)
        self._log("Form cleared. Configure the next folder, or Confirm & Run Queue.")

    def _remove_selected_queue(self) -> None:
        keep: list[JobOptions] = []
        for opts, var in zip(self.queue, self.queue_select_vars):
            if not var.get():
                keep.append(opts)
        removed = len(self.queue) - len(keep)
        self.queue = keep
        self._refresh_queue_view()
        if removed:
            self._log(f"Removed {removed} job(s) from queue.")

    def _clear_queue(self) -> None:
        if not self.queue:
            return
        if not mb.askyesno("Clear queue", f"Remove all {len(self.queue)} queued job(s)?"):
            return
        self.queue.clear()
        self._refresh_queue_view()
        self._log("Queue cleared.")

    def _preview_job(self, opts: JobOptions, label: str) -> None:
        preview = build_preview(opts)
        self._log(f"=== {label} ===")
        if preview.errors:
            for e in preview.errors:
                self._log(f"ERROR: {e}")
        for m in preview.messages:
            self._log(m)
        if not preview.plans and not opts.patch_esp and not preview.errors:
            self._log("(No file plans. Set destination, enable an operation, and select weapon folders.)")
        for plan in preview.plans:
            self._log(f"{plan.label}: {len(plan.files)} files -> {plan.submod_dir}")
            for fp in plan.files[:12]:
                self._log(f"  {fp.source.name} -> {fp.dest}")
            if len(plan.files) > 12:
                self._log(f"  ... and {len(plan.files) - 12} more")
        if opts.patch_esp and opts.esp_path:
            out = opts.esp_output or opts.esp_path.with_name(
                opts.esp_path.stem + "_OAR" + opts.esp_path.suffix
            )
            self._log(f"ESP patch would write: {out}")
        self._log(f"(Full preview also saved to {self.log_path})")

    def _preview_current(self) -> None:
        opts = self._ensure_roots_for_preview(self._job_options())
        self._preview_job(opts, "Preview current job")

    def _preview_queue(self) -> None:
        if not self.queue:
            mb.showinfo("Queue empty", "Add at least one job to the queue first.")
            return
        for i, opts in enumerate(self.queue):
            self._preview_job(opts, f"Preview queue #{i + 1}: {self._job_summary(opts)}")

    def _ask_confirm(
        self,
        *,
        title: str,
        heading: str,
        body: str = "",
        sections: list[tuple[str, list[str]]] | None = None,
        confirm_text: str = "Confirm",
        cancel_text: str = "Cancel",
        danger: bool = False,
        width: int = 680,
        height: int = 440,
    ) -> bool:
        """Show a themed ConfirmDialog and return True if the user confirmed."""
        dlg = ConfirmDialog(
            self,
            title=title,
            heading=heading,
            body=body,
            sections=sections,
            confirm_text=confirm_text,
            cancel_text=cancel_text,
            danger=danger,
            width=width,
            height=height,
        )
        return bool(dlg.result)

    def _confirm_and_run_jobs(self, jobs: list[JobOptions], title: str) -> None:
        if self._running:
            mb.showinfo("Busy", "A run is already in progress. Wait for it to finish or Cancel it.")
            return
        if not jobs:
            mb.showerror("Nothing to run", "No jobs to run.")
            return

        sections: list[tuple[str, list[str]]] = []
        any_esp = False
        total_files = 0
        total_plans = 0
        for i, opts in enumerate(jobs):
            preview = build_preview(opts)
            if preview.errors:
                self._log(f"Job #{i + 1} errors: {preview.errors}")
                mb.showerror(
                    "Cannot run",
                    f"Job #{i + 1} has errors:\n" + "\n".join(preview.errors),
                )
                return

            src = opts.source_dirs[0].name if opts.source_dirs else "(no source)"
            if opts.ba2_path:
                src = opts.ba2_path.name
            card_title = f"Job #{i + 1}  ·  {src}"
            card_lines: list[str] = [
                f"Pack  {opts.pack_name}",
            ]
            if opts.destination:
                card_lines.append(f"Dest  {opts.destination}")
            for plan in preview.plans:
                total_plans += 1
                total_files += len(plan.files)
                card_lines.append(
                    f"{plan.label}  ·  {len(plan.files)} file(s)"
                )
                card_lines.append(f"    →  {plan.submod_dir}")
            if opts.patch_esp and opts.esp_path:
                any_esp = True
                out = opts.esp_output or opts.esp_path.with_name(
                    opts.esp_path.stem + "_OAR" + opts.esp_path.suffix
                )
                card_lines.append(f"ESP patch  {opts.esp_path.name}  →  {out.name}")
            if not preview.plans and not opts.patch_esp:
                card_lines.append("(no file plans)")
            sections.append((card_title, card_lines))

        n_jobs = len(jobs)
        summary_bits = [f"{n_jobs} job{'s' if n_jobs != 1 else ''}"]
        if total_plans:
            summary_bits.append(f"{total_plans} SubMod{'s' if total_plans != 1 else ''}")
            summary_bits.append(f"{total_files} file{'s' if total_files != 1 else ''}")
        if any_esp:
            summary_bits.append("ESP patch")
        if self.clear_cache_after.get():
            summary_bits.append("clear BA2 cache after")
        run_ok = self._ask_confirm(
            title=title,
            heading=title,
            body=" · ".join(summary_bits) + ". Review below, then run.",
            sections=sections,
            confirm_text="Run",
            cancel_text="Cancel",
            width=720,
            # Sized off total_plans, not just n_jobs: one job can still fan out to
            # dozens/hundreds of per-weapon SubMods (see weapon_match.py's per-weapon
            # split), which dwarfs a single job's card far more than job count implies.
            # ConfirmDialog itself clamps this to the screen height, so an oversized
            # value here just means "show more before scrolling," never a window that
            # opens taller than the display.
            height=260 + 90 * max(1, n_jobs) + 6 * total_plans,
        )
        if not run_ok:
            return

        if any_esp and not self._ask_confirm(
            title="Write patched ESP?",
            heading="Write patched ESP?",
            body=(
                "One or more jobs will write a new ESP next to the original "
                "(the source plugin is not overwritten in-place)."
            ),
            confirm_text="Continue",
            cancel_text="Cancel",
            width=520,
            height=220,
        ):
            return

        for i, opts in enumerate(jobs):
            preview = build_preview(opts)
            for plan in preview.plans:
                if plan.submod_dir.exists() and any(plan.submod_dir.iterdir()) and not opts.overwrite:
                    if not self._ask_confirm(
                        title="Overwrite existing SubMod?",
                        heading="Overwrite existing SubMod?",
                        body=f"Job #{i + 1} already has output at this path.",
                        sections=[
                            (
                                plan.label,
                                [
                                    str(plan.submod_dir),
                                    f"{len(plan.files)} file(s) will replace existing content.",
                                ],
                            )
                        ],
                        confirm_text="Overwrite",
                        cancel_text="Cancel",
                        danger=True,
                        width=620,
                        height=280,
                    ):
                        return
                    opts.overwrite = True

        # Everything above ran on the main thread (previews, confirmations). The
        # jobs themselves run on a worker so the UI stays responsive; a progress
        # popup shows status and offers Cancel.
        self._start_async_run(jobs, title)

    def _start_async_run(self, jobs: list[JobOptions], title: str) -> None:
        # Snapshot all UI settings here, on the main thread - the worker must not
        # read Tk variables (Tcl is not thread-safe).
        pack = bool(self.pack_enabled.get())
        pack_opts = dict(
            compress=bool(self.pack_compress.get()),
            delete_loose=bool(self.pack_delete_loose.get()),
            target=self.pack_target_var.get().strip(),
        )
        # Applied on the main thread in _finish_async_run - _clear_ba2_cache touches
        # Tk, so it must not run on the worker.
        self._pending_clear_cache = bool(self.clear_cache_after.get())
        total = len(jobs)

        self._running = True
        events: queue.Queue = queue.Queue()
        cancel = threading.Event()
        popup = ProgressDialog(self, title=title, on_cancel=cancel.set)
        self._log(f"=== {title} ({total} job(s)){' + BA2 packing' if pack else ''} ===")

        def emit(msg: str) -> None:
            events.put(("log", msg))

        def worker() -> None:
            failed = 0
            for i, opts in enumerate(jobs):
                if cancel.is_set():
                    emit(f"Cancelled before job #{i + 1}.")
                    break
                src = (opts.ba2_path.name if opts.ba2_path
                       else (opts.source_dirs[0].name if opts.source_dirs else "job"))
                events.put(("progress", i, total, f"Job {i + 1}/{total}: {src}"))
                emit(f"--- Running job #{i + 1}/{total} ---")
                try:
                    result = run_job(opts, log=emit)
                except Exception as exc:  # noqa: BLE001
                    failed += 1
                    emit(f"Job #{i + 1} crashed: {exc}")
                    continue
                if result.errors:
                    failed += 1
                    emit(f"Job #{i + 1} finished with errors.")
                    continue
                emit(f"Job #{i + 1} completed.")
                if pack and opts.destination is not None:
                    ok = self._pack_job(Path(opts.destination), opts.esp_path,
                                        log=emit, **pack_opts)
                    if not ok:
                        failed += 1
                        emit(f"Job #{i + 1} BA2 packing failed.")
                events.put(("progress", i + 1, total, f"Job {i + 1}/{total} done"))
            events.put(("done", failed, cancel.is_set()))

        threading.Thread(target=worker, daemon=True).start()
        self.after(50, lambda: self._pump_run(events, popup, total))

    def _pump_run(self, events: queue.Queue, popup: ProgressDialog, total: int) -> None:
        """Drain worker events on the main thread and update the log + popup."""
        try:
            while True:
                item = events.get_nowait()
                kind = item[0]
                if kind == "log":
                    self._log(item[1])
                    popup.set_detail(item[1])
                elif kind == "progress":
                    done, tot, label = item[1], item[2], item[3]
                    popup.set_progress(done / tot if tot else 0.0)
                    popup.set_status(label)
                elif kind == "done":
                    self._finish_async_run(popup, total, failed=item[1], cancelled=item[2])
                    return
        except queue.Empty:
            pass
        self.after(50, lambda: self._pump_run(events, popup, total))

    def _finish_async_run(self, popup: ProgressDialog, total: int, *,
                          failed: int, cancelled: bool) -> None:
        popup.finish()
        self._running = False
        # Session 'clear BA2 cache after jobs' - run here on the main thread since it
        # logs and touches the form.
        if getattr(self, "_pending_clear_cache", False):
            self._pending_clear_cache = False
            try:
                self._clear_ba2_cache()
            except Exception as exc:  # noqa: BLE001
                self._log(f"Cache clear failed: {exc}")
        # The current-job form may reference a BA2 extraction folder that run_job
        # deleted; forget it so the form doesn't point at a removed directory.
        if self.ba2_extract_dir is not None and not self.ba2_extract_dir.exists():
            self.ba2_path = None
            self.ba2_extract_dir = None
            self._refresh_inputs_label()
        if cancelled:
            self._log("Run cancelled.")
            mb.showinfo("Cancelled",
                        "Run cancelled. Finished jobs are done; the rest were skipped.")
        elif failed:
            mb.showerror("Finished with errors",
                         f"{failed} of {total} job(s) failed. See log.")
        else:
            self._log("All jobs completed successfully.")
            mb.showinfo("Done", f"All {total} job(s) completed.")

    def _run_current(self) -> None:
        opts = self._ensure_roots_for_preview(self._job_options())
        self._confirm_and_run_jobs([opts], "Confirm & Run Current")

    def _run_queue(self) -> None:
        if not self.queue:
            mb.showinfo("Queue empty", "Add jobs with Add to Queue first.")
            return
        self._confirm_and_run_jobs(list(self.queue), "Confirm & Run Queue")


def main() -> None:
    app = OARConversionApp()
    app.mainloop()


if __name__ == "__main__":
    main()
