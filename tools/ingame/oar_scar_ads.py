"""The owner's test case: a first-person aim-in transition on the SCAR, driven by the clip-time conditions.

Usage: python oar_scar_ads.py <output folder> [variant ...]
Needs the MO2 mod "SCAR-H Redux" (enabled in the test profile only for this run, then restored) and the transition
clip from the owner's "OAR Test Anim - Copy" mod, extracted beforehand to SRC_CLIP. The owner's files are not changed.
Each variant is the owner's "SCAR ADS Transition In" submod without its track filter and with one clip-time rule.
For each: hold aim about 3.3 game seconds, release, and record every game tick which first-person clips are active
and replaced, plus the rule's value. Writes <variant>.json and <variant>.mp4."""
import json
import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from oar_harness import Game, ProfileMods, TEST_MOD, dump  # noqa: E402
import test_mod  # noqa: E402

SRC_CLIP = os.environ.get("SCAR_ADS_CLIP", r"F:\Modlists\MagnumOpus\mods\OAR Test Anim - Copy\Meshes.mohidden\Actors\Character\_1stPerson"
                          r"\Animations\OpenAnimationReplacer\SCAR OAR Test\SCAR ADS Transition In\SCAR\wpnidlesighted.hkx")
SUB = os.path.join(TEST_MOD, "meshes", "actors", "character", "_1stperson", "animations", "OpenAnimationReplacer", "HarnessSCAR")
BASE = [
    {"condition": "IsForm", "Form": {"pluginName": "Fallout4.esm", "formID": "0x14"}},
    {"condition": "IsWeaponDrawn"},
    {"condition": "IsEquipped", "Form": {"pluginName": "SCAR-H.esp", "formID": "0x2E1F"}},
    {"condition": "IsReloading", "negated": True},
    {"condition": "IsAttacking", "negated": True},
]


def num(cond, comparison, value, negated=False):
    return {"condition": cond, "comparison": comparison, "negated": negated, "numericValue": {"type": "Static", "value": value}}


# comparison: 0 ==, 1 !=, 2 >, 3 >=, 4 <, 5 <=
VARIANTS = {
    "0_vanilla": None,                                              # submod disabled: what the game does by itself
    "1_no_time_rule": [],
    "2_remaining_le_0.1_as_written": [num("AnimTimeRemaining", 5, 0.1)],
    "3_remaining_gt_0.1": [num("AnimTimeRemaining", 2, 0.1)],
    "4_progress_lt_0.9": [num("AnimProgress", 4, 0.9)],
    "5_elapsed_lt_0.3": [num("AnimTimeElapsed", 4, 0.3)],
    "6_elapsed_lt_0.5_long_hold": [num("AnimTimeElapsed", 4, 0.5)],
}
WATCH = [num("AnimTimeRemaining", 2, 0.1), num("AnimProgress", 4, 0.9), num("AnimTimeElapsed", 4, 0.3), {"condition": "IsADS"}]


def write_submod(rules):
    os.makedirs(os.path.join(SUB, "ADSIn", "SCAR"), exist_ok=True)
    with open(os.path.join(SUB, "config.json"), "w", encoding="utf-8") as fh:
        json.dump({"name": "HarnessSCAR", "author": "", "description": "OAR harness test"}, fh, indent=1)
    shutil.copyfile(SRC_CLIP, os.path.join(SUB, "ADSIn", "SCAR", "wpnidlesighted.hkx"))
    cfg = {"name": "ADSIn", "description": "SCAR ADS Transition In, no track filter", "priority": 3000, "disabled": rules is None,
           "interruptible": True, "replaceAnnotations": True, "replaceOnEcho": True, "replaceOnLoop": False,
           "customBlendTimeOnInterrupt": 0.0, "deactivationDelay": 0.2, "conditions": BASE + (rules or [])}
    with open(os.path.join(SUB, "ADSIn", "config.json"), "w", encoding="utf-8") as fh:
        json.dump(cfg, fh, indent=1)


def runs(track):
    return " ".join("%s%d" % ("T" if v else "f", n) for v, n in track or [])


def main():
    out = os.path.abspath(sys.argv[1]); os.makedirs(out, exist_ok=True)
    names = sys.argv[2:] or list(VARIANTS)
    test_mod.clear()
    write_submod(VARIANTS[names[0]])
    res = {}
    with ProfileMods(mods=["SCAR-H Redux"], plugins=["SCAR-H.esp"]):
        with Game() as g:
            try:
                g.enter_world(); g.con("tgm"); g.con("set timescale to 0"); g.call("hud.set", visible=False)
                gun = g.call("world.find", spec="SCAR-H.esp|0x2E1F")
                res["gun"] = gun
                gid = gun["formId"].replace("0x", "")
                g.con("player.additem %s 1" % gid); g.con("player.equipitem %s" % gid); g.frames(120)
                g.call("camera.set", mode="first"); g.frames(60)
                if "is not" in (g.con("player.isweaponout") or "") or "0" in (g.con("player.isweaponout") or "0"):
                    g.call("input.button", key="event:ReadyWeapon", holdMs=80); g.frames(240)
                res["weaponOut"] = g.con("player.isweaponout")
                res["idleClips"] = [c.get("resolvedPath") or c.get("animationName") for c in g.clips().get("clips") or []]
                for name in names:
                    write_submod(VARIANTS[name])
                    g.oar("OAR_ReloadConfigsV1"); g.frames(120)
                    g.call("capture.recordStart", path=os.path.join(out, name + ".mp4"), frames=1000, fps=60, scale=2)
                    start = g.oar("OAR_RecordConditionsV1", {"ref": "0x14", "conditions": WATCH, "frames": 1000, "clip": "wpnidlesighted",
                                                             "perspective": "first", "sampleEvery": 5})
                    g.frames(40)
                    g.call("input.button", key="event:SecondaryAttack", holdMs=1100)
                    g.frames(200)
                    rec = g.oar("OAR_RecordConditionsV1", {"fetch": True})
                    video = g.call("capture.recordStop", timeoutMs=120000)
                    res[name] = {"start": start, "rec": rec, "video": video.get("saved")}
                    dump(os.path.join(out, name + ".json"), res[name])
            except Exception as ex:
                res["error"] = "%s: %s" % (type(ex).__name__, ex)
            finally:
                dump(os.path.join(out, "scar_ads.json"), res)
    test_mod.clear()
    print("error:", res.get("error"), "| gun:", res.get("gun"), "| weapon out:", (res.get("weaponOut") or "").strip())
    print("idle clips:", res.get("idleClips"))
    for name in names:
        rec = (res.get(name) or {}).get("rec") or {}
        print("==", name, "frames", rec.get("frames"), "clipUsed", rec.get("clipUsed"))
        for label, r in zip(("remaining>0.1", "progress<0.9", "elapsed<0.3", "IsADS"), rec.get("results") or []):
            print("   %-14s %s" % (label, runs(r.get("runs"))))
        for c in rec.get("clips") or []:
            if "sighted" in c["key"] or any(v for v, _ in c.get("replaced") or []):
                print("   clip %s dur=%.3f\n        active   %s\n        replaced %s" % (c["key"][-60:], c.get("duration") or 0, runs(c.get("active")), runs(c.get("replaced"))))
        s = rec.get("samples") or {}
        print("   localTime", [round(x, 2) for x in (s.get("localTime") or [])][:8])


if __name__ == "__main__":
    main()
