import os, sys, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from oar_harness import Game, dump
out = os.path.abspath(sys.argv[1]); os.makedirs(out, exist_ok=True)
res = {}
with Game() as g:
    try:
        g.enter_world(); g.con("tgm"); g.con("tcai"); g.con("tdetect"); g.call("hud.set", visible=False)
        res["pos0"] = [g.number("player.getpos x"), g.number("player.getpos y"), g.number("player.getpos z"), g.number("player.getangle z")]
        res["cam0"] = g.call("camera.get")
        f = g.call("world.find", spec="Fallout4.esm|0x01DB4C")
        p = g.call("world.place", form=f["formId"], distance=600)
        ref = (p.get("ref") or p)["formId"]; res["placed"] = p
        g.con("%s.setrestrained 1" % ref.replace("0x", "")); g.frames(240)
        info = g.call("world.get", ref=ref); res["get"] = info
        pos = (info.get("ref") or info)["position"]
        for i, (d, hgt, pitch) in enumerate([(450, 120, 0.05), (300, 100, 0.0), (600, 160, 0.1)]):
            res["cam%d" % (i + 1)] = g.call("camera.set", mode="free", position=[pos[0], pos[1] - d, pos[2] + hgt], rotation=[pitch, 0.0])
            g.frames(30); g.shot(os.path.join(out, "probe_%d.png" % i))
    except Exception as e:
        res["error"] = "%s: %s" % (type(e).__name__, e)
    dump(os.path.join(out, "probe.json"), res)
print(json.dumps(res, indent=0)[:1500])
