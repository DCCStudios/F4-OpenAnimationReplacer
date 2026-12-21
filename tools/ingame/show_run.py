"""Print the sprint-related clip timelines and events of recorded scenarios. Usage: python show_run.py <folder> <name> ..."""
import json, sys
def runs(t): return " ".join(("T" if v else "f") + str(n) for v, n in t or [])
for n in sys.argv[2:]:
    d = json.load(open("%s/%s.json" % (sys.argv[1], n)))["rec"]
    print("==", n, "frames", d.get("frames"))
    for c in d["clips"]:
        if any(k in c["key"] for k in ("sprint", "runforward", "idleready", "rungundown", "idlegundown")):
            print("   %-34s dur=%.2f act %s | rep %s" % (c["key"][-34:], c.get("duration") or 0, runs(c["active"]), runs(c["replaced"])))
    print("  ", [(t, x) for t, x in d["events"] if x.lstrip(">") in ("SprintStart", "SprintStop", "MoveStart", "MoveStop")])
