"""Which console or INI setting gives world FOV 100 with viewmodel FOV 80 in first person?

Usage: python oar_fovprobe.py <output folder>
One launch in DebugRange with the SCAR drawn, time frozen. For each setting, restore 105/105 (the profile's values),
apply the setting, wait, take a screenshot. Compare the world scale (walls, NPC row) and the gun's size between shots.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from oar_harness import Game, ProfileMods, dump  # noqa: E402

STEPS = [
    ("stock_105_105", []),
    ("con_fov_100_80", ["fov 100 80"]),
    ("con_fov_80_100", ["fov 80 100"]),
    ("con_fov_80_80", ["fov 80 80"]),
    ("con_fov_100_100", ["fov 100 100"]),
    ("ini_world100_1st80", ['setini "fDefaultWorldFOV:Display" 100', 'setini "fDefault1stPersonFOV:Display" 80']),
    ("ini_world100_1st80_then_con", ['setini "fDefaultWorldFOV:Display" 100', 'setini "fDefault1stPersonFOV:Display" 80', "fov 100 80"]),
]
RESET = ["fov 105 105", 'setini "fDefaultWorldFOV:Display" 105', 'setini "fDefault1stPersonFOV:Display" 105']


def main():
    out = os.path.abspath(sys.argv[1]); os.makedirs(out, exist_ok=True)
    res = {}
    with ProfileMods(mods=["SCAR-H Redux"], plugins=["SCAR-H.esp"]):
        with Game() as g:
            try:
                g.enter_world("DebugRange"); g.con("tgm"); g.con("set timescale to 0"); g.call("hud.set", visible=False)
                gid = g.call("world.find", spec="SCAR-H.esp|0x2E1F")["formId"].replace("0x", "")
                g.con("player.additem %s 1" % gid); g.con("player.equipitem %s" % gid); g.frames(120)
                g.call("camera.set", mode="first"); g.frames(60)
                if "1.00" not in (g.con("player.isweaponout") or ""):
                    g.call("input.button", key="event:ReadyWeapon", holdMs=80); g.frames(240)
                for name, cmds in STEPS:
                    for c in RESET:
                        g.con(c)
                    g.frames(20)
                    outs = [g.con(c) for c in cmds]
                    g.frames(40)
                    g.shot(os.path.join(out, name + ".png"))
                    res[name] = {"commands": cmds, "console": outs,
                                 "ini": [g.con('getini "fDefaultWorldFOV:Display"'), g.con('getini "fDefault1stPersonFOV:Display"')]}
            except Exception as ex:
                res["error"] = "%s: %s" % (type(ex).__name__, ex)
            finally:
                dump(os.path.join(out, "_fovprobe.json"), res)
    print("error:", res.get("error"))
    for k, v in res.items():
        if k != "error":
            print(k, v["console"], [s.strip() for s in v["ini"]])


if __name__ == "__main__":
    main()
