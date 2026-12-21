"""Builds and clears the MO2 mod "OAR Harness Tests": OAR replacement folders made from vanilla clips.

A replacement is a vanilla clip of the same actor installed as the replacement for another vanilla clip, so the swap
is visible in a capture and needs no authored animation. Edit the mod only while MO2 and the game are closed."""
import json
import os
import shutil
import struct
import zlib

from oar_harness import TEST_MOD

BA2 = r"F:\Modlists\MagnumOpus\Stock Game\Data\Fallout4 - Animations.ba2"
_index = None


def _load_index():
    global _index
    if _index is None:
        f = open(BA2, "rb")
        h = f.read(24)
        n = struct.unpack_from("<I", h, 12)[0]
        noff = struct.unpack_from("<Q", h, 16)[0]
        recs = [struct.unpack("<I4sIIQIII", f.read(36)) for _ in range(n)]
        f.seek(noff)
        names = []
        for _ in range(n):
            ln = struct.unpack("<H", f.read(2))[0]
            names.append(f.read(ln).decode("latin1").lower())
        _index = (f, dict(zip(names, recs)))
    return _index


def vanilla(path):
    """Bytes of a vanilla animation, path relative to Data (meshes\\actors\\...)."""
    f, idx = _load_index()
    r = idx[path.lower().replace("/", "\\")]
    f.seek(r[4])
    data = f.read(r[5] or r[6])
    return zlib.decompress(data) if r[5] else data


def clear():
    """Remove every file of the test mod. The folder itself stays, so the profile's modlist line stays valid."""
    if os.path.isdir(TEST_MOD):
        for name in os.listdir(TEST_MOD):
            p = os.path.join(TEST_MOD, name)
            shutil.rmtree(p) if os.path.isdir(p) else os.remove(p)
    os.makedirs(TEST_MOD, exist_ok=True)


def add_submod(actor, mod, sub, files, conditions=None, priority=1000, extra=None, anim_root="animations"):
    """files: {relative path after Animations\\ of the clip to replace: Data-relative path of the vanilla donor clip}.
    actor: folder under meshes\\actors, for example "character" or "deathclaw"."""
    base = os.path.join(TEST_MOD, "meshes", "actors", actor, anim_root, "OpenAnimationReplacer", mod)
    os.makedirs(os.path.join(base, sub), exist_ok=True)
    with open(os.path.join(base, "config.json"), "w", encoding="utf-8") as fh:
        json.dump({"name": mod, "author": "", "description": "OAR harness test"}, fh, indent=1)
    cfg = {"name": sub, "priority": priority, "disabled": False, "interruptible": True, "replaceAnnotations": False,
           "conditions": conditions or []}
    cfg.update(extra or {})
    with open(os.path.join(base, sub, "config.json"), "w", encoding="utf-8") as fh:
        json.dump(cfg, fh, indent=1)
    for target, donor in files.items():
        dst = os.path.join(base, sub, *target.replace("/", "\\").split("\\"))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, "wb") as fh:
            fh.write(vanilla(donor))
    return os.path.join(base, sub, "config.json")


# actor folder -> (clip to replace, donor clip), both relative to meshes\actors\<folder>\animations\
CREATURE_SWAPS = {
    "feralghoul": ("idle.hkx", "attack1.hkx"),
    "deathclaw": ("deathclaw_idle.hkx", "deathclaw_attackpowerforward.hkx"),
    "molerat": ("idle.hkx", "attack2.hkx"),
    "mirelurk": ("idle.hkx", "attack1.hkx"),
    "supermutant": ("mt\\neutral\\posea_idle1.hkx", "mt\\neutral\\posea_idleflavor2.hkx"),
    "dogmeat": ("default\\neutral\\posea_idle1.hkx", "default\\neutral\\sitcomfort_idle.hkx"),
    "bloatfly": ("idle.hkx", "rangedattack.hkx"),
    "radscorpion": ("idle.hkx", "attack1.hkx"),
    "yaoguai": ("idle.hkx", "attack2.hkx"),
    "radstag": ("idle.hkx", "attack1.hkx"),
    "brahmin": ("idle.hkx", "attack1.hkx"),
    "stingwing": ("idle.hkx", "attack1.hkx"),
    "mosquito": ("idle.hkx", "attack1.hkx"),
    "mirelurkking": ("idle.hkx", "attack1.hkx"),
    "gorilla": ("idle.hkx", "attack1.hkx"),
    "eyebot": ("idle.hkx", "rangedattack.hkx"),
    "mirelurkhunter": ("idle.hkx", "attack1.hkx"),
}


# actor folder -> (subfolder under animations\\ whose clips are all replaced, donor clip relative to animations\\)
CREATURE_ALL = {
    "feralghoul": ("", "attack1.hkx"), "deathclaw": ("", "deathclaw_attackpowerforward.hkx"), "molerat": ("", "attack2.hkx"),
    "mirelurk": ("", "attack1.hkx"), "supermutant": ("mt\\neutral\\", "mt\\neutral\\posea_idleflavor2.hkx"),
    "dogmeat": ("default\\neutral\\", "default\\neutral\\sitcomfort_idle.hkx"), "bloatfly": ("", "rangedattack.hkx"),
    "radscorpion": ("", "attack1.hkx"), "yaoguai": ("", "attack2.hkx"), "radstag": ("", "attack1.hkx"),
    "brahmin": ("", "attack1.hkx"), "stingwing": ("", "attack1.hkx"), "mosquito": ("", "attack1.hkx"),
    "mirelurkking": ("", "attack1.hkx"), "gorilla": ("", "attack1.hkx"), "eyebot": ("", "rangedattack.hkx"),
    "mirelurkhunter": ("", "attack1.hkx"),
}


def add_creature_all(only=None):
    """Replace every clip in the creature's folder (not its subfolders) with one donor, so whatever it plays is swapped."""
    _, idx = _load_index()
    for actor, (sub, donor) in CREATURE_ALL.items():
        if only and actor not in only:
            continue
        prefix = "meshes\\actors\\%s\\animations\\%s" % (actor, sub)
        files = {}
        for name in idx:
            if name.startswith(prefix) and name.endswith(".hkx") and "\\" not in name[len(prefix):]:
                rel = name[len("meshes\\actors\\%s\\animations\\" % actor):]
                leaf = rel.rsplit("\\", 1)[-1]
                core = leaf[len(actor) + 1:] if leaf.startswith(actor + "_") else leaf
                # Full-body idle and locomotion clips only. Partial clips (blend_head01, additive ear or tail
                # layers) have a different track layout; a full-body donor on one of them crashed the game.
                whole = core.startswith(("idle", "walk", "run", "turn", "combat_idle", "sprint", "posea_idle", "jog"))
                partial = any(k in core for k in ("blend", "additive", "offset", "flavor", "mouth", "lungs", "tail", "ear", "eye"))
                if rel != donor and whole and not partial:
                    files[rel] = "meshes\\actors\\%s\\animations\\%s" % (actor, donor)
        add_submod(actor, "HarnessCreature_" + actor, "SwapAll", files)


def add_creature_swaps(only=None):
    for actor, (target, donor) in CREATURE_SWAPS.items():
        if only and actor not in only:
            continue
        add_submod(actor, "HarnessCreature_" + actor, "Swap", {target: "meshes\\actors\\%s\\animations\\%s" % (actor, donor)})


if __name__ == "__main__":
    import sys
    clear()
    if len(sys.argv) > 1 and sys.argv[1] == "creatures":
        add_creature_swaps()
    if len(sys.argv) > 1 and sys.argv[1] == "creatures_all":
        add_creature_all()
    print("test mod:", TEST_MOD, "files:", sum(len(f) for _, _, f in os.walk(TEST_MOD)))
