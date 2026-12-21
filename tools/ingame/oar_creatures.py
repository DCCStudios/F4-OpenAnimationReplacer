"""Animation replacement on creatures: spawn each one, read its active clips from OAR, capture a frame and a video.

Usage: python oar_creatures.py <output folder> <label> [creature ...]
Run once with the test mod empty (label "vanilla") and once after `python test_mod.py creatures` (label "replaced")."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from oar_harness import Game, dump  # noqa: E402

# name -> (Fallout4.esm form ID of an actor to spawn, actor folder its animations live in)
CREATURES = {
    "feralghoul": ("0x0758AD", "feralghoul"), "deathclaw": ("0x01DB4C", "deathclaw"), "molerat": ("0x01D966", "molerat"),
    "mirelurk": ("0x111EB6", "mirelurk"), "supermutant": ("0x111EB8", "supermutant"), "viciousdog": ("0x01D15A", "dogmeat"),
    "bloatfly": ("0x029469", "bloatfly"), "radscorpion": ("0x0636AA", "radscorpion"), "yaoguai": ("0x0A0F33", "yaoguai"),
    "radstag": ("0x115A8B", "radstag"), "brahmin": ("0x14055E", "brahmin"), "stingwing": ("0x05FBB3", "stingwing"),
    "bloodbug": ("0x028669", "mosquito"), "mirelurkking": ("0x0B7F95", "mirelurkking"), "gorilla": ("0x0D9809", "gorilla"),
    "eyebot": ("0x0A563F", "eyebot"), "mirelurkhunter": ("0x064C5E", "mirelurkhunter"),
}
BIG = ("deathclaw", "yaoguai", "mirelurkking", "gorilla", "supermutant", "brahmin", "radstag", "mirelurkhunter", "mirelurk", "radscorpion")
BIG_DISTANCE = 620
VIDEO = ("feralghoul", "deathclaw", "supermutant", "mirelurk", "yaoguai")


def main():
    out = os.path.abspath(sys.argv[1])
    label = sys.argv[2]
    names = sys.argv[3:] or list(CREATURES)
    os.makedirs(out, exist_ok=True)
    res = {"label": label, "creatures": {}}
    with Game() as g:
        try:
            g.enter_world()
            g.con("tgm")
            g.con("tcai")
            g.con("tdetect")
            g.con("fov 70")
            g.con("set timescale to 0")
            g.call("hud.set", visible=False)
            g.call("camera.set", mode="first")
            res["report"] = g.oar("OAR_RootMotionReportV1")
            for name in names:
                fid, folder = CREATURES[name]
                e = {"folder": folder}
                try:
                    found = g.call("world.find", spec="Fallout4.esm|" + fid)
                    placed = g.call("world.place", form=found["formId"], distance=600)
                    ref = (placed.get("ref") or placed).get("formId")
                    e["ref"] = ref
                    g.con("%s.setrestrained 1" % ref.replace("0x", ""))
                    g.frames(240)
                    info = g.call("world.get", ref=ref)
                    pos = (info.get("ref") or info)["position"]
                    d, hgt = (450, 120) if name in BIG else (210, 60)
                    g.call("camera.set", mode="free", position=[pos[0], pos[1] - d, pos[2] + hgt], rotation=[0.05, 0.0])
                    samples = []
                    for i in range(6):                      # sample over about 12 game seconds
                        g.frames(120)
                        c = g.clips(ref)
                        samples.append([{k: x.get(k) for k in ("animationName", "resolvedPath", "suffix", "replaced",
                                                                "replacementPath", "subMod", "localTime", "duration")}
                                        for x in c.get("clips") or []])
                        if i == 2:
                            e["shot"] = g.shot(os.path.join(out, "%s_%s.png" % (name, label)))
                    e["samples"] = samples
                    e["replacedSeen"] = sorted({x["replacementPath"] or x["animationName"] for s in samples for x in s if x["replaced"]})
                    e["namesSeen"] = sorted({x["animationName"] for s in samples for x in s})
                    if name in VIDEO:
                        e["video"] = g.record(os.path.join(out, "%s_%s.mp4" % (name, label)), frames=240)
                    g.call("world.remove", ref=ref)
                    g.frames(60)
                except Exception as ex:
                    e["error"] = "%s: %s" % (type(ex).__name__, ex)
                res["creatures"][name] = e
        except Exception as ex:
            res["error"] = "%s: %s" % (type(ex).__name__, ex)
        finally:
            dump(os.path.join(out, "creatures_%s.json" % label), res)
    print("error:", res.get("error"))
    for k, v in res["creatures"].items():
        print("%-15s replaced=%s  err=%s  names=%s" % (k, v.get("replacedSeen"), v.get("error"), v.get("namesSeen")))


if __name__ == "__main__":
    main()
