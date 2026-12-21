"""First look: does OAR_EvalConditionsV1 answer, which creatures can be spawned, and which clips do they play.

Usage: python oar_recon.py <output folder>"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from oar_harness import Game, dump  # noqa: E402

CREATURES = {"feralghoul": "0x0758AD", "deathclaw": "0x01DB4C", "molerat": "0x01D966", "mirelurk": "0x111EB6",
             "supermutant": "0x111EB8", "viciousdog": "0x01D15A", "bloatfly": "0x029469", "radscorpion": "0x0636AA",
             "yaoguai": "0x0A0F33", "radstag": "0x115A8B", "brahmin": "0x14055E", "stingwing": "0x05FBB3",
             "bloodbug": "0x028669", "mirelurkking": "0x0B7F95", "gorilla": "0x0D9809", "mrhandy": "0x157C5F",
             "eyebot": "0x0A563F", "mirelurkhunter": "0x064C5E"}


def main():
    out = os.path.abspath(sys.argv[1])
    res = {"creatures": {}}
    with Game() as g:
        try:
            g.enter_world()
            g.con("tgm")
            g.con("tcai")
            res["eval"] = g.evaluate([
                {"condition": "IsForm", "Form": {"pluginName": "Fallout4.esm", "formID": "0x14"}},
                {"condition": "IsForm", "Form": {"pluginName": "Fallout4.esm", "formID": "0x7"}},
                {"condition": "IsSneaking"},
                {"condition": "NoSuchCondition"},
            ], clip="auto")
            res["playerClips"] = g.clips()
            res["status"] = g.call("harness.status")
            for spec, fid in CREATURES.items():
                entry = {}
                try:
                    found = g.call("world.find", spec="Fallout4.esm|" + fid)
                    entry["find"] = found
                    if True:
                        placed = g.call("world.place", form=found["formId"], distance=400)
                        entry["placed"] = placed
                        ref = (placed.get("ref") or placed).get("formId")
                        entry["ref"] = ref
                        g.frames(240)
                        entry["clips"] = g.clips(ref)
                        g.frames(12)
                        entry["clips2"] = g.clips(ref)
                        entry["get"] = g.call("world.get", ref=ref)
                        g.call("world.remove", ref=ref)
                        g.frames(30)
                except Exception as e:
                    entry["error"] = "%s: %s" % (type(e).__name__, e)
                res["creatures"][spec] = entry
        except Exception as e:
            res["error"] = "%s: %s" % (type(e).__name__, e)
        finally:
            dump(os.path.join(out, "recon.json"), res)
    print("error:", res.get("error"))
    print("eval:", res.get("eval"))
    for k, v in res["creatures"].items():
        cl = (v.get("clips2") or {}).get("clips") or []
        print(k, "|", (v.get("find") or {}).get("formId"), (v.get("find") or {}).get("type"), "|", v.get("ref"), "|", v.get("error") or "",
              "|", [(c.get("animationName"), c.get("resolvedPath")) for c in cl][:6])


if __name__ == "__main__":
    main()
