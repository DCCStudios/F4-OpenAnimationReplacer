"""Visible proof that a condition gates a replacement: the player's run clip is replaced only while the vault suit is worn.

Usage: python oar_condition_demo.py <output folder>
Submod: mt\\neutral\\runforward.hkx -> vanilla sneakrunforward.hkx, condition IsWorn Vault 111 jumpsuit (0x1EED7).
Runs without the suit (expect vanilla run), with it (expect the crouched run), and without it again."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from oar_harness import Game, dump  # noqa: E402
import test_mod  # noqa: E402

START = (-1792.0, -1344.0, 225.0)


def main():
    out = os.path.abspath(sys.argv[1]); os.makedirs(out, exist_ok=True)
    test_mod.clear()
    test_mod.add_submod("character", "HarnessDemo", "SuitRun", {"mt\\neutral\\runforward.hkx":
                        "meshes\\actors\\character\\animations\\mt\\neutral\\sneakrunforward.hkx"},
                        conditions=[{"condition": "IsWorn", "Form": {"pluginName": "Fallout4.esm", "formID": "0x1EED7"}}],
                        extra={"preserveExtractedMotion": True})
    res = {"runs": []}
    with Game() as g:
        try:
            g.enter_world(); g.con("tgm"); g.third_person(); g.con("fov 70"); g.con("set timescale to 0")
            g.call("hud.set", visible=False)
            res["issneaking_before"] = g.con("player.issneaking")
            g.call("input.button", key="event:Sneak", holdMs=80); g.frames(120)
            res["issneaking_after_press"] = g.con("player.issneaking")
            res["sneak_eval"] = g.evaluate([{"condition": "IsSneaking"}])
            g.call("input.button", key="event:Sneak", holdMs=80); g.frames(120)
            for label, cmd in (("1_no_suit", None), ("2_suit_worn", "player.equipitem 1EED7"), ("3_suit_removed", "player.unequipitem 1EED7")):
                if label == "2_suit_worn":
                    g.con("player.additem 1EED7 1")
                if cmd:
                    g.con(cmd); g.frames(120)
                g.con("player.setpos x %s" % START[0]); g.con("player.setpos y %s" % START[1]); g.con("player.setangle z %s" % START[2])
                g.frames(60)
                ev = g.evaluate([{"condition": "IsWorn", "Form": {"pluginName": "Fallout4.esm", "formID": "0x1EED7"}}])
                g.call("input.button", key="event:AutoMove", holdMs=80); g.frames(110)
                clips = [c for c in g.clips().get("clips") or [] if "runforward" in (c.get("resolvedPath") or "").lower()]
                g.shot(os.path.join(out, "demo_%s.png" % label))
                rec = g.record(os.path.join(out, "demo_%s.mp4" % label), frames=90)
                g.call("input.button", key="event:AutoMove", holdMs=80); g.frames(150)
                res["runs"].append({"label": label, "conditionTrue": (ev.get("results") or [{}])[0].get("result"),
                                    "runClips": [{k: c.get(k) for k in ("resolvedPath", "replaced", "replacementPath", "subMod")} for c in clips],
                                    "video": rec.get("saved")})
        except Exception as ex:
            res["error"] = "%s: %s" % (type(ex).__name__, ex)
        finally:
            dump(os.path.join(out, "demo.json"), res)
    test_mod.clear()
    print("error:", res.get("error")); print("sneak:", res.get("issneaking_before"), "|", res.get("issneaking_after_press"), "|", res.get("sneak_eval"))
    for r in res["runs"]:
        print(r["label"], "condition", r["conditionTrue"], "replaced", [c["replaced"] for c in r["runClips"]], "video", r["video"])


if __name__ == "__main__":
    main()
