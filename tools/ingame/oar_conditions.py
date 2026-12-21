"""Evaluate OAR conditions in the running game against condition_cases.json.

Usage: python oar_conditions.py <output folder> <state> [<state> ...]
One hidden launch per state, so states cannot leak into each other. Each case's JSON goes through OAR's own config
parser and Evaluate() by way of the export OAR_EvalConditionsV1, on the reference the case names.
Writes <output>/<state>.json with, per case: expect, got, parsed, pass."""
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from oar_harness import Game, dump  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
# States whose setup needs a key held while the game is read: input.button blocks the pipe until release.
NEEDS_HELD_KEY = {"ads", "blocking", "sprinting", "moving_backward", "key_held", "firing"}
# Conditions whose evaluation ended the game process in an earlier run. Not evaluated again until fixed.
CRASHES = set(filter(None, os.environ.get("OAR_SKIP_CONDITIONS", "").split(",")))
POLLED = {"jumping", "melee_attacking", "reloading", "playing_idle", "dry_fired"}
EVENTS = {"sneak": "event:Sneak", "readyweapon": "event:ReadyWeapon", "automove": "event:AutoMove",
          "primaryattack": "event:PrimaryAttack", "jump": "event:Jump", "reload": "event:ReadyWeapon"}


def load_cases():
    with open(os.path.join(HERE, "condition_cases.json"), encoding="utf-8") as fh:
        data = json.load(fh)
    by_state = {}
    for cond in data["conditions"]:
        for case in cond["cases"]:
            by_state.setdefault(case["state"], []).append((cond, case))
    return by_state


def do_setup(g, steps, log):
    """Runs a case's setup lines. Returns the spawned reference ID, if the steps spawn one."""
    spawned = None
    for step in steps:
        kind, _, text = step.partition(": ")
        text = text.strip()
        low = text.lower()
        if kind == "console" and low in ("tgm", "tai", "tcai"):
            continue                                        # toggles: the driver already set god mode once
        if kind == "console":
            low = low.replace("placeatme 2898b", "placeatme 047162")   # LvlRaider is a leveled list; EncRaider01Melee spawns
            m = re.match(r"player\.placeatme\s+([0-9a-f]+)", low)
            if m:
                found = g.call("world.find", spec="Fallout4.esm|0x" + m.group(1))
                placed = g.call("world.place", form=found["formId"], distance=220)
                spawned = (placed.get("ref") or placed)["formId"]
                g.frames(240)
                log.append("spawned %s from %s" % (spawned, m.group(1)))
                continue
            if "<" in text:
                if not spawned:
                    raise RuntimeError("setup names a spawned reference before spawning one: " + text)
                text = re.sub(r"<[^>]*>", spawned.replace("0x", ""), text)
            if low.startswith("coc "):
                g.con(text)
                g.call("wait.state", state="ingame", timeoutMs=240000)
                g.frames(600)
            else:
                log.append("%s -> %s" % (text, (g.con(text) or "").strip()[:80]))
                g.frames(20)
        elif kind == "input":
            if "togglepov" in low:
                g.call("camera.set", mode="first")
                g.frames(90)
                continue
            key = next((v for k, v in EVENTS.items() if low.startswith(k)), None)
            if key is None:
                raise RuntimeError("no automation for input step: " + text)
            if " hold " in " " + low and "hold" in low.split(",")[0]:
                raise RuntimeError("held key not possible through the harness: " + text)
            g.call("input.button", key=key, holdMs=80)
            g.frames(8 if "poll" in low else 150)
        else:                                               # "harness: wait ..." and similar notes
            g.frames(200)
    return spawned


def evaluate(g, cond, case, ref):
    clip = case.get("clip")
    want_clip = "auto" if (cond.get("needsClip") and clip not in ("none",)) or clip == "auto" else None
    r = g.evaluate([case["json"]], ref=ref, clip=want_clip)
    one = (r.get("results") or [{}])[0]
    return {"parsed": one.get("parsed"), "got": one.get("result"), "clipUsed": r.get("clipUsed"), "error": one.get("error") or r.get("error")}


def run_state(state, pairs, out):
    res = {"state": state, "cases": []}
    if state in NEEDS_HELD_KEY:
        res["skipped"] = "needs a key held while reading the game; the harness cannot do both"
        dump(os.path.join(out, state + ".json"), res)
        return res
    with Game() as g:
        try:
            g.enter_world()
            g.con("tgm")
            g.third_person()
            g.frames(120)
            if state == "baseline":
                try:
                    res["bindings"] = g.call("input.state", mappings=True).get("bindings")
                except Exception as ex:
                    res["bindings"] = str(ex)
            for cond, case in pairs:
                if cond["name"] in CRASHES:
                    res["cases"].append({"id": case["id"], "condition": cond["name"], "expect": case["expect"], "pass": None,
                                         "setupError": "not run: evaluating this condition ended the game process (see CRASHES)"})
                    continue
                row = {"id": case["id"], "condition": cond["name"], "expect": case["expect"], "confidence": case.get("confidence"),
                       "json": case["json"], "codeReading": case.get("codeReading")}
                log = []
                try:
                    spawned = do_setup(g, case.get("setup") or [], log) if state != "baseline" else None
                    ref = "0x14" if case["ref"] == "player" else spawned
                    if ref is None:
                        raise RuntimeError("case needs a spawned reference and the setup did not spawn one")
                    if state in POLLED:
                        gots = []
                        for _ in range(40):
                            e = evaluate(g, cond, case, ref)
                            gots.append(bool(e["got"]))
                            g.frames(3)
                        e["got"] = any(gots)
                        e["samplesTrue"] = sum(gots)
                    else:
                        e = evaluate(g, cond, case, ref)
                    row.update(e)
                    row["pass"] = bool(e["parsed"]) and e["got"] == case["expect"]
                except Exception as ex:
                    row["setupError"] = "%s: %s" % (type(ex).__name__, ex)
                    row["pass"] = None
                row["log"] = log
                res["cases"].append(row)
                if "HarnessGone" in str(row.get("setupError")):
                    res["error"] = "game went away during " + case["id"]
                    break
        except Exception as ex:
            res["error"] = "%s: %s" % (type(ex).__name__, ex)
        finally:
            dump(os.path.join(out, state + ".json"), res)
    return res


def main():
    out = os.path.abspath(sys.argv[1])
    by_state = load_cases()
    states = sys.argv[2:]
    if states == ["all"]:
        states = ["baseline"] + sorted(s for s in by_state if s != "baseline")
    for state in states:
        res = run_state(state, by_state.get(state, []), out)
        rows = res["cases"]
        print("%-20s cases=%d pass=%d fail=%d notrun=%d %s" % (
            state, len(rows), sum(1 for r in rows if r["pass"] is True), sum(1 for r in rows if r["pass"] is False),
            sum(1 for r in rows if r["pass"] is None), res.get("error") or res.get("skipped") or ""), flush=True)


if __name__ == "__main__":
    main()
