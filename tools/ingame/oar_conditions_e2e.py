"""End to end: does a submod with one condition replace the player's run clip exactly when the condition is true.

Usage: python oar_conditions_e2e.py <output folder> [max cases]
For every baseline player case in condition_cases.json: write the condition into the test submod's config.json,
ask OAR to reload its configs, start the player running, and read from OAR whether mt\\neutral\\runforward.hkx is
replaced. This goes through the real config parser, candidate selection and clip swap, not only Evaluate().
The first case run is a control with no condition (must replace) and one with a condition that is false."""
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from oar_harness import Game, dump  # noqa: E402
import test_mod  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
TARGET = "mt\\neutral\\runforward.hkx"
DONOR = "meshes\\actors\\character\\animations\\mt\\neutral\\sneakrunforward.hkx"
START = (-1792.0, -1344.0, 225.0)
SKIP = set(filter(None, os.environ.get("OAR_SKIP_CONDITIONS", "").split(",")))


def write_config(path, conditions):
    with open(path, "w", encoding="utf-8") as fh:
        json.dump({"name": "E2E", "priority": 1000, "disabled": False, "interruptible": True, "replaceAnnotations": False,
                   "preserveExtractedMotion": True, "conditions": conditions}, fh, indent=1)


def main():
    out = os.path.abspath(sys.argv[1])
    limit = int(sys.argv[2]) if len(sys.argv) > 2 else None
    with open(os.path.join(HERE, "condition_cases.json"), encoding="utf-8") as fh:
        data = json.load(fh)
    cases = [("control.noCondition", "(none)", [], True), ("control.falseCondition", "IsForm",
             [{"condition": "IsForm", "Form": {"pluginName": "Fallout4.esm", "formID": "0x7"}}], False)]
    for cond in data["conditions"]:
        if cond.get("needsClip") or cond["name"] in SKIP:
            continue
        for case in cond["cases"]:
            if case["state"] == "baseline" and case["ref"] == "player":
                cases.append((case["id"], cond["name"], [case["json"]], case["expect"]))
    if limit:
        cases = cases[:limit]
    test_mod.clear()
    cfg = test_mod.add_submod("character", "HarnessE2E", "E2E", {TARGET: DONOR})
    res = {"cases": []}
    with Game() as g:
        try:
            g.enter_world()
            g.con("tgm")
            g.third_person()

            def run_once():
                g.con("player.setpos x %s" % START[0]); g.con("player.setpos y %s" % START[1]); g.con("player.setangle z %s" % START[2])
                g.frames(40)
                g.call("input.button", key="event:AutoMove", holdMs=80)
                g.frames(130)
                clips = g.clips().get("clips") or []
                run = [c for c in clips if (c.get("resolvedPath") or "").lower().endswith(TARGET)]
                g.call("input.button", key="event:AutoMove", holdMs=80)
                g.frames(140)
                return run

            for cid, name, conditions, expect in cases:
                row = {"id": cid, "condition": name, "expect": expect}
                try:
                    write_config(cfg, conditions)
                    g.oar("OAR_ReloadConfigsV1")
                    g.frames(60)
                    run = run_once()
                    row["runClips"] = len(run)
                    row["got"] = any(c.get("replaced") for c in run) if run else None
                    row["pass"] = None if row["got"] is None else row["got"] == expect
                except Exception as ex:
                    row["error"] = "%s: %s" % (type(ex).__name__, ex)
                    row["pass"] = None
                res["cases"].append(row)
                if "HarnessGone" in str(row.get("error")):
                    res["error"] = "game went away during " + cid
                    break
        except Exception as ex:
            res["error"] = "%s: %s" % (type(ex).__name__, ex)
        finally:
            dump(os.path.join(out, "e2e.json"), res)
    test_mod.clear()
    rows = res["cases"]
    print("error:", res.get("error"), "| cases", len(rows), "pass", sum(1 for r in rows if r["pass"] is True),
          "fail", sum(1 for r in rows if r["pass"] is False), "notrun", sum(1 for r in rows if r["pass"] is None))
    for r in rows:
        if r["pass"] is not True:
            print("  ", r["id"], "expect", r["expect"], "got", r.get("got"), r.get("error") or "", "runClips", r.get("runClips"))


if __name__ == "__main__":
    main()
