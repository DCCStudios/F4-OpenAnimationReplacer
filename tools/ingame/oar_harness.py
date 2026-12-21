"""Shared helpers for OAR's hidden-game tests (HeadlessHarness, Nexus 112236).

Read section 44 of F4SE_Plugin_Development_Reference.md first. Every script here launches through the toolkit's
hidden_desktop (separate window station), needs the user's MO2 closed, and restores the selected MO2 profile."""
import json
import os
import re
import subprocess
import sys

HARNESS = os.environ.get("FO4_HARNESS", r"E:\Fallout 4 Modding\HeadlessHarness\HeadlessHarness-0.3.0")
TOOLKIT_TESTS = r"E:\Fallout 4 Modding\Maya Rig\hax_fo4\tests\ingame"
MO2 = r"F:\Modlists\MagnumOpus"
TEST_MOD = os.path.join(MO2, "mods", "OAR Harness Tests")
OAR_ROOT = os.path.join(TEST_MOD, "meshes", "actors")
USER_PROFILE = "Magnum Opus"

sys.path.insert(0, os.path.join(HARNESS, "runner"))
import fo4test as ft  # noqa: E402
sys.path.insert(0, TOOLKIT_TESTS)
import hidden_desktop  # noqa: E402


def running(names=("Fallout4.exe", "ModOrganizer.exe")):
    out = subprocess.run(["tasklist"], capture_output=True, text=True).stdout.lower()
    return [n for n in names if n.lower() in out]


def restore_profile():
    ini = os.path.join(MO2, "ModOrganizer.ini")
    with open(ini, "r", encoding="utf-8", errors="surrogateescape") as fh:
        text = fh.read()
    new = re.sub(r"(?m)^selected_profile=.*$", "selected_profile=@ByteArray(%s)" % USER_PROFILE, text)
    if new != text:
        with open(ini, "w", encoding="utf-8", errors="surrogateescape", newline="") as fh:
            fh.write(new)


class Game:
    """One hidden launch. Use as a context manager; it always quits the game and restores the profile."""

    def __init__(self):
        self.h = None
        self.mo2 = None

    def __enter__(self):
        busy = running()
        if busy:
            raise RuntimeError("refusing to launch, already running: %s" % ", ".join(busy))
        self.mo2 = hidden_desktop.install(ft)
        self.h = ft.launch("og")
        return self

    def __exit__(self, *exc):
        try:
            if self.h is not None:
                try:
                    ft.quit_game(self.h)
                except Exception:
                    pass
            hidden_desktop.stop_mo2(self.mo2)
        finally:
            restore_profile()
        return False

    def call(self, method, **params):
        return self.h.call(method, **params)

    def con(self, command):
        return self.h.call("console.run", command=command).get("output")

    def frames(self, n, timeout_ms=120000):
        self.h.call("wait.frames", n=n, timeoutMs=timeout_ms)

    def oar(self, export, params=None):
        return self.h.call("plugin.call", module="OpenAnimationReplacer.dll", export=export, params=params or {})

    def enter_world(self, cell="qasmoke", settle=600):
        self.con("coc %s" % cell)
        self.h.call("wait.state", state="ingame", timeoutMs=240000)
        self.frames(settle)

    def third_person(self, zoom_out=12):
        self.h.call("camera.set", mode="third")
        for _ in range(zoom_out):
            self.h.call("input.button", key="WheelDown", holdMs=30)

    def number(self, command):
        m = re.search(r">>\s*(-?\d+(?:\.\d+)?)", self.con(command) or "")
        return float(m.group(1)) if m else None

    def clips(self, ref="0x14"):
        return self.oar("OAR_ActiveClipsV1", {"ref": ref})

    def evaluate(self, conditions, ref="0x14", clip=None):
        p = {"ref": ref, "conditions": conditions}
        if clip:
            p["clip"] = clip
        return self.oar("OAR_EvalConditionsV1", p)

    def shot(self, path, width=960):
        full = path[:-4] + "_full.png"
        self.h.call("capture.shot", path=full, timeoutMs=15000)
        subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", full, "-vf", "scale=%d:-1" % width, path], check=False)
        try:
            os.remove(full)
        except OSError:
            pass
        return path

    def record(self, path, frames, fps=30, scale=2):
        self.h.call("capture.recordStart", path=path, frames=frames, fps=fps, scale=scale)
        self.frames(frames + 30)
        return self.h.call("capture.recordStop", timeoutMs=120000)


def dump(path, obj):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "w", encoding="utf-8") as fh:
        json.dump(obj, fh, indent=1)


class ProfileMods:
    """Temporarily enable extra MO2 mods and plugins in the shared test profile; always restored on exit.

    Edit the profile only while MO2 is closed. The other session that uses this profile expects it unchanged."""

    def __init__(self, mods=(), plugins=()):
        self.mods, self.plugins = list(mods), list(plugins)
        self.profile = os.path.join(MO2, "profiles", "Harness Test")
        self.saved = {}

    def __enter__(self):
        busy = running()
        if busy:
            raise RuntimeError("refusing to edit the profile, already running: %s" % ", ".join(busy))
        for name in ("modlist.txt", "plugins.txt", "loadorder.txt"):
            p = os.path.join(self.profile, name)
            if os.path.exists(p):
                with open(p, "rb") as fh:
                    self.saved[name] = fh.read()
        text = self.saved["modlist.txt"].decode("utf-8")
        nl = "\r\n" if "\r\n" in text else "\n"
        for mod in self.mods:
            if "-" + mod + nl in text:
                text = text.replace("-" + mod + nl, "+" + mod + nl, 1)
            elif "+" + mod + nl not in text:
                raise RuntimeError("mod not in the profile's modlist: " + mod)
        with open(os.path.join(self.profile, "modlist.txt"), "wb") as fh:
            fh.write(text.encode("utf-8"))
        for name in ("plugins.txt", "loadorder.txt"):
            body = self.saved.get(name, b"").decode("utf-8")
            nl2 = "\r\n" if "\r\n" in body else "\n"
            if body and not body.endswith(("\n", "\r")):
                body += nl2
            for plug in self.plugins:
                line = ("*" if name == "plugins.txt" else "") + plug
                if line.lower() not in body.lower():
                    body += line + nl2
            with open(os.path.join(self.profile, name), "wb") as fh:
                fh.write(body.encode("utf-8"))
        return self

    def __exit__(self, *exc):
        for name, data in self.saved.items():
            with open(os.path.join(self.profile, name), "wb") as fh:
                fh.write(data)
        return False
