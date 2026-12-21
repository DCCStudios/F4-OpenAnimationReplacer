"""First-person SCAR transition tests: aim in, sprint start, sprint end, driven by OAR's clip-time conditions.

Usage: python oar_scar_transitions.py <output folder> <scenario> [<scenario> ...]
Needs the MO2 mod "SCAR-H Redux" (enabled in the test profile for this run only, then restored). Replacement clips are
copied into the test mod "OAR Harness Tests"; the owner's mods are never changed.
Each scenario writes one submod config (or none), reloads OAR's configs, performs timed key presses, and records every
game tick which first-person clips are active, replaced and one-shot spent, plus the local time of one watched clip.
Output per scenario: <name>.json (the recorder's answer) and <name>.mp4."""
import json
import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from oar_harness import Game, ProfileMods, TEST_MOD, dump  # noqa: E402
import test_mod  # noqa: E402

# The owner's SCAR test replacer mod (loose tree). Override with OAR_SCAR_TEST_MOD.
SCRATCH = os.environ.get("OAR_SCAR_TEST_MOD", r"F:\Modlists\MagnumOpus\mods\OAR Test Anim - Copy\Meshes.mohidden\Actors\Character\_1stPerson\Animations\OpenAnimationReplacer\SCAR OAR Test")
SCAR = r"F:\Modlists\MagnumOpus\mods\SCAR-H Redux\meshes\actors\character\_1stperson\animations\SCAR"
CLIPS = {
    "ads_in": os.path.join(SCRATCH, "SCAR ADS Transition In", "SCAR", "wpnidlesighted.hkx"),   # the owner's 0.533 s aim-in transition
    "equipfast": os.path.join(SCAR, "wpnequipfast.hkx"),                                        # stand-in "transition" for sprint tests
    "sprint": os.path.join(SCAR, "wpnsprint.hkx"),
    # The owner's sprint stop, frames 11 to 25 of SCARH_SprintStop.mb, exported by the toolkit session.
    "sprint_stop": os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "scar_sprint_stop.hkx"),
    # The owner's sprint start, frames 0 to 11 of "Idle 7 Idle Sprint Haru Sprint Start.max", exported by the toolkit session.
    "sprint_start": os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "scar_sprint_start.hkx"),
}
ROOT = os.path.join(TEST_MOD, "meshes", "actors", "character", "_1stperson", "animations", "OpenAnimationReplacer", "HarnessSCAR")
BASE = [
    {"condition": "IsForm", "Form": {"pluginName": "Fallout4.esm", "formID": "0x14"}},
    {"condition": "IsWeaponDrawn"},
    {"condition": "IsEquipped", "Form": {"pluginName": "SCAR-H.esp", "formID": "0x2E1F"}},
]


def num(cond, comparison, value):
    """comparison: 0 ==, 1 !=, 2 >, 3 >=, 4 <, 5 <="""
    return {"condition": cond, "comparison": comparison, "numericValue": {"type": "Static", "value": value}}


def submod(target, clip, rules=(), also=(), name="Transition", **options):
    cfg = {"name": name, "priority": 3000, "disabled": False, "interruptible": True, "replaceAnnotations": False,
           "replaceOnEcho": True, "replaceOnLoop": False, "customBlendTimeOnInterrupt": 0.0, "deactivationDelay": 0.0,
           "conditions": BASE + list(rules)}
    cfg.update(options)
    return {"target": target, "clip": clip, "also": list(also), "config": cfg}


# Behavior graph variables sampled every tick (names taken from the game's behavior files).
PROBE_VARS = [{"name": n, "type": t} for n, t in (("iSyncSightedState", "int"), ("bAimActive", "bool"), ("iSyncFireState", "int"),
              ("iAttackState", "int"), ("isAttacking", "bool"), ("isReloading", "bool"), ("iZoomState", "int"), ("iSyncGunDown", "int"),
              ("bAimEnabled", "bool"), ("isSightedOver", "bool"), ("iState", "int"), ("isAttackNotReady", "bool"))]
AIM_RELOAD = [("seq", [{"key": "event:SecondaryAttack", "startMs": 0, "holdMs": 1500}, {"key": "event:PrimaryAttack", "startMs": 350, "holdMs": 40},
                       {"key": "event:ReadyWeapon", "startMs": 700, "holdMs": 40}])]
AIM = [("press", "event:SecondaryAttack", 500)]
AIM_TWICE = [("press", "event:SecondaryAttack", 350), ("wait", 150), ("press", "event:SecondaryAttack", 350)]
AIM_LONG = [("press", "event:SecondaryAttack", 1100)]
AIM_FIRE = [("seq", [{"key": "event:SecondaryAttack", "startMs": 0, "holdMs": 1300}, {"key": "event:PrimaryAttack", "startMs": 500, "holdMs": 40}])]
SPRINT = [("press", "event:AutoMove", 80), ("wait", 120), ("press", "event:Sprint", 600), ("wait", 200), ("press", "event:AutoMove", 80)]
# Sprint is a toggle on the keyboard: press to start, press again to stop. Short enough to stay on flat ground in QASmoke.
SPRINT_SHORT = [("press", "event:AutoMove", 80), ("wait", 40), ("press", "event:Sprint", 60), ("wait", 70), ("press", "event:Sprint", 60), ("wait", 70), ("press", "event:AutoMove", 80)]
SPRINT_STOPDEAD = [("press", "event:AutoMove", 80), ("wait", 40), ("press", "event:Sprint", 60), ("wait", 70), ("press", "event:AutoMove", 80)]
SPRINT_STOPDEAD_LONG = [("press", "event:AutoMove", 80), ("wait", 40), ("press", "event:Sprint", 60), ("wait", 150), ("press", "event:AutoMove", 80)]
# Sprint, toggle sprint off, keep running about 2 s, then stop.
SPRINT_SHORT_LONGRUN = [("press", "event:AutoMove", 80), ("wait", 40), ("press", "event:Sprint", 60), ("wait", 70), ("press", "event:Sprint", 60), ("wait", 130), ("press", "event:AutoMove", 80)]
# Walk, aim, stop while still aiming; and aim, walk, stop while still aiming.
WALK_AIM_STOP = [("seq", [{"key": "event:AutoMove", "startMs": 0, "holdMs": 60}, {"key": "event:SecondaryAttack", "startMs": 150, "holdMs": 1800},
                          {"key": "event:AutoMove", "startMs": 900, "holdMs": 60}])]
AIM_WALK_STOP = [("seq", [{"key": "event:SecondaryAttack", "startMs": 0, "holdMs": 2200}, {"key": "event:AutoMove", "startMs": 700, "holdMs": 60},
                          {"key": "event:AutoMove", "startMs": 1300, "holdMs": 60}])]
OWNER_RULES = [{"condition": "IsReloading", "negated": True}, {"condition": "IsAttacking", "negated": True}]
AIM_AFTER = {"oneShot": "after:sightedStateEnter", "oneShotExpires": 0.25}
SIGHTED = "SCAR\\wpnidlesighted.hkx"
WALK_SIGHTED = "SCAR\\wpnwalkforwardsighted.hkx"
SPRINT_CLIP = "SCAR\\wpnsprint.hkx"
RUN_CLIP = "SCAR\\wpnrunforwardready.hkx"
IDLE_CLIP = "SCAR\\wpnidleready.hkx"
IDLE_VARIANTS = ["SCAR\\wpnidlereadya.hkx", "SCAR\\wpnidlereadyb.hkx", "SCAR\\wpnidlereadyc.hkx", "SCAR\\wpnidlereadyd.hkx"]

SCENARIOS = {
    # --- aim in ---
    "aim_vanilla_twice": {"submod": None, "steps": AIM_TWICE, "watch": "wpnafterjiggleadd"},
    "aim_elapsed_twice": {"submod": submod(SIGHTED, "ads_in", [num("AnimTimeElapsed", 4, 0.5)]), "steps": AIM_TWICE, "watch": "wpnafterjiggleadd"},
    "aim_elapsed_blend015": {"submod": submod(SIGHTED, "ads_in", [num("AnimTimeElapsed", 4, 0.5)], customBlendTimeOnInterrupt=0.15), "steps": AIM},
    "aim_oneshot_norule": {"submod": submod(SIGHTED, "ads_in", oneShot=True), "steps": AIM},
    "aim_oneshot_remaining": {"submod": submod(SIGHTED, "ads_in", [num("AnimTimeRemaining", 2, 0.05)], oneShot=True), "steps": AIM},
    "aim_oneshot_progress": {"submod": submod(SIGHTED, "ads_in", [num("AnimProgress", 4, 0.95)], oneShot=True), "steps": AIM},
    "aim_oneshot_blend015": {"submod": submod(SIGHTED, "ads_in", oneShot=True, customBlendTimeOnInterrupt=0.15), "steps": AIM},
    "aim_oneshot_long": {"submod": submod(SIGHTED, "ads_in", oneShot=True), "steps": AIM_LONG},
    "aim_oneshot_twice": {"submod": submod(SIGHTED, "ads_in", oneShot=True), "steps": AIM_TWICE},
    "aim_noshot_norule": {"submod": submod(SIGHTED, "ads_in"), "steps": AIM},
    # Hold aim, fire one shot part-way through, keep aiming: does the aim-in transition play again after the shot?
    "aim_fire_vanilla": {"submod": None, "steps": AIM_FIRE},
    "aim_reload_vanilla": {"submod": None, "steps": AIM_RELOAD},
    # "after:" form: spent until the event arrives, then once.
    "aim_fire_after": {"submod": submod(SIGHTED, "ads_in", oneShot="after:rifleSightedStart"), "steps": AIM_FIRE},
    "aim_twice_after": {"submod": submod(SIGHTED, "ads_in", oneShot="after:rifleSightedStart"), "steps": AIM_TWICE},
    "sprint_short_vanilla": {"submod": None, "steps": SPRINT_SHORT, "watch": "wpnrunforwardready"},
    "sprint_short_end_after": {"submod": submod(RUN_CLIP, "ads_in", oneShot="after:SprintStop"), "steps": SPRINT_SHORT, "watch": "wpnrunforwardready"},
    "sprint_short_end_grace": {"submod": submod(RUN_CLIP, "ads_in", [{"condition": "IsSprinting", "graceMs": 150}], oneShot=True),
                               "steps": SPRINT_SHORT, "watch": "wpnrunforwardready"},
    # Stop dead out of a sprint: movement is switched off while sprinting.
    "sprint_stopdead_vanilla": {"submod": None, "steps": SPRINT_STOPDEAD, "watch": "wpnrunforwardready"},
    "sprint_stopdead_after": {"submod": submod(RUN_CLIP, "ads_in", oneShot="after:SprintStop"), "steps": SPRINT_STOPDEAD, "watch": "wpnrunforwardready"},
    # A longer donor (1.833 s) on the run clip: does the transition last longer?
    "sprint_stopdead_after_long": {"submod": submod(RUN_CLIP, "equipfast", oneShot="after:SprintStop"), "steps": SPRINT_STOPDEAD, "watch": "wpnrunforwardready"},
    "sprint_short_end_after_long": {"submod": submod(RUN_CLIP, "equipfast", oneShot="after:SprintStop"), "steps": SPRINT_SHORT, "watch": "wpnrunforwardready"},
    # Stop dead: the stop animation on the IDLE clip, armed by SprintStop. Stand-in donor: wpnequipfast (1.833 s).
    "stopdead_idle_after": {"submod": submod(IDLE_CLIP, "equipfast", oneShot="after:SprintStop"), "steps": SPRINT_STOPDEAD, "watch": "wpnidleready", "perGenerator": True},
    "stopdead_idle_after_2": {"submod": submod(IDLE_CLIP, "equipfast", oneShot="after:SprintStop"), "steps": SPRINT_STOPDEAD, "watch": "wpnidleready", "perGenerator": True},
    "stopdead_idle_after_3": {"submod": submod(IDLE_CLIP, "equipfast", oneShot="after:SprintStop"), "steps": SPRINT_STOPDEAD, "watch": "wpnidleready", "perGenerator": True},
    "keeprun_idle_after": {"submod": submod(IDLE_CLIP, "equipfast", oneShot="after:SprintStop"), "steps": SPRINT_SHORT, "watch": "wpnidleready", "perGenerator": True},
    # Stop dead on the run clip again, one timeline per generator, to see which generator carries the transition.
    "stopdead_run_pergen": {"submod": submod(RUN_CLIP, "equipfast", oneShot="after:SprintStop"), "steps": SPRINT_STOPDEAD, "watch": "wpnrunforwardready", "perGenerator": True},
    "stopdead_run_pergen_2": {"submod": submod(RUN_CLIP, "equipfast", oneShot="after:SprintStop"), "steps": SPRINT_STOPDEAD, "watch": "wpnrunforwardready", "perGenerator": True},
    "stopdead_vanilla_pergen": {"submod": None, "steps": SPRINT_STOPDEAD, "watch": "wpnrunforwardready", "perGenerator": True},
    # The same with the arming expiring 0.25 game seconds after the event.
    "stopdead_idle_expire": {"submod": submod(IDLE_CLIP, "equipfast", oneShot="after:SprintStop", oneShotExpires=0.25), "steps": SPRINT_STOPDEAD, "watch": "wpnidleready", "perGenerator": True},
    "stopdead_idle_expire_2": {"submod": submod(IDLE_CLIP, "equipfast", oneShot="after:SprintStop", oneShotExpires=0.25), "steps": SPRINT_STOPDEAD, "watch": "wpnidleready", "perGenerator": True},
    "keeprun_idle_expire": {"submod": submod(IDLE_CLIP, "equipfast", oneShot="after:SprintStop", oneShotExpires=0.25), "steps": SPRINT_SHORT, "watch": "wpnidleready", "perGenerator": True},
    "keeprun_idle_expire_2": {"submod": submod(IDLE_CLIP, "equipfast", oneShot="after:SprintStop", oneShotExpires=0.25), "steps": SPRINT_SHORT, "watch": "wpnidleready", "perGenerator": True},
    # The owner's sprint stop on the idle clip and its random variants, armed by SprintStop, 0.25 s expiry.
    # Run with OAR_CELL=DebugRange (open ground, the sprint can end by key, not by a ledge).
    "stop_real_vanilla": {"submod": None, "steps": SPRINT_STOPDEAD, "watch": "wpnidleready", "perGenerator": True},
    **{"stop_real_%d" % i: {"submod": submod(IDLE_CLIP, "sprint_stop", also=IDLE_VARIANTS, oneShot="after:SprintStop", oneShotExpires=0.25),
                            "steps": SPRINT_STOPDEAD, "watch": "wpnidleready", "perGenerator": True} for i in range(1, 6)},
    "stop_real_keeprun": {"submod": submod(IDLE_CLIP, "sprint_stop", also=IDLE_VARIANTS, oneShot="after:SprintStop", oneShotExpires=0.25),
                          "steps": SPRINT_SHORT, "watch": "wpnidleready", "perGenerator": True},
    # The owner's sprint start (on wpnsprint, armed by SprintStart, loop restarted on release) and sprint stop (on the idle
    # clips, armed by SprintStop, 0.25 s expiry) installed together. Run with OAR_CELL=DebugRange.
    **{"both_%d" % i: {"submod": submod(SPRINT_CLIP, "sprint_start", name="SprintStart", oneShot="after:SprintStart", restartClipOnRelease=True),
                       "more": [submod(IDLE_CLIP, "sprint_stop", also=IDLE_VARIANTS, name="SprintStop", oneShot="after:SprintStop", oneShotExpires=0.25)],
                       "steps": SPRINT_STOPDEAD, "watch": "wpnidleready", "perGenerator": True} for i in range(1, 4)},
    # Longer sprint (about 2.5 s) before stopping dead.
    **{"both_long_%d" % i: {"submod": submod(SPRINT_CLIP, "sprint_start", name="SprintStart", oneShot="after:SprintStart", restartClipOnRelease=True),
                            "more": [submod(IDLE_CLIP, "sprint_stop", also=IDLE_VARIANTS, name="SprintStop", oneShot="after:SprintStop", oneShotExpires=0.25)],
                            "steps": SPRINT_STOPDEAD_LONG, "watch": "wpnidleready", "perGenerator": True} for i in range(1, 3)},
    # Sprint toggled off while still running: the start plays, the stop must not.
    "both_keeprun": {"submod": submod(SPRINT_CLIP, "sprint_start", name="SprintStart", oneShot="after:SprintStart", restartClipOnRelease=True),
                     "more": [submod(IDLE_CLIP, "sprint_stop", also=IDLE_VARIANTS, name="SprintStop", oneShot="after:SprintStop", oneShotExpires=0.25)],
                     "steps": SPRINT_SHORT, "watch": "wpnidleready", "perGenerator": True},
    # The sprint stop on both endings: stop dead (idle clips) and sprint-to-run (run clip). Two submods, because the
    # one-shot "played" stamp is per submod and on a stop-dead the run clip starts 2 to 3 frames before the idle.
    **{"all_%s_%d" % (kind, i): {
        "submod": submod(SPRINT_CLIP, "sprint_start", name="SprintStart", oneShot="after:SprintStart", restartClipOnRelease=True),
        "more": [submod(IDLE_CLIP, "sprint_stop", also=IDLE_VARIANTS, name="SprintStop", oneShot="after:SprintStop", oneShotExpires=0.25),
                 submod(RUN_CLIP, "sprint_stop", name="SprintStopRun", oneShot="after:SprintStop", oneShotExpires=0.25, restartClipOnRelease=True)],
        "steps": steps, "watch": watch, "perGenerator": True}
        for kind, steps, watch, n in (("stopdead", SPRINT_STOPDEAD, "wpnidleready", 3), ("run", SPRINT_SHORT_LONGRUN, "wpnrunforwardready", 3))
        for i in range(1, n + 1)},
    # Fixes for the two stop-dead snaps the owner saw: the idle restarts at frame 0 when the stop releases (the stop's last
    # frame matches wpnidleready frame 0), and the run copy needs movement input (desired speed), so a stop-dead, which
    # releases input before the run generator starts, no longer plays the stop on the run generator.
    **{"fix_%s_%d" % (kind, i): {
        "submod": submod(SPRINT_CLIP, "sprint_start", name="SprintStart", oneShot="after:SprintStart", restartClipOnRelease=True),
        "more": [submod(IDLE_CLIP, "sprint_stop", also=IDLE_VARIANTS, name="SprintStop", oneShot="after:SprintStop", oneShotExpires=0.25,
                        restartClipOnRelease=True),
                 submod(RUN_CLIP, "sprint_stop", [num("MovementSpeed", 2, 1.0)], name="SprintStopRun", oneShot="after:SprintStop",
                        oneShotExpires=0.25, restartClipOnRelease=True)],
        "steps": steps, "watch": watch, "perGenerator": True}
        for kind, steps, watch, n in (("stopdead", SPRINT_STOPDEAD, "wpnidleready", 3), ("run", SPRINT_SHORT_LONGRUN, "wpnrunforwardready", 2))
        for i in range(1, n + 1)},
    # One stop submod on the run clip, the idle and its variants. Needs the shared play (OAR build of 2026-12-14 22:xx):
    # generators that start while the stop plays join it on the same clock instead of playing vanilla.
    **{"sync_%s_%d" % (kind, i): {
        "submod": submod(SPRINT_CLIP, "sprint_start", name="SprintStart", oneShot="after:SprintStart", restartClipOnRelease=True),
        "more": [submod(IDLE_CLIP, "sprint_stop", also=IDLE_VARIANTS + [RUN_CLIP], name="SprintStop", oneShot="after:SprintStop",
                        oneShotExpires=0.25, restartClipOnRelease=True)],
        "steps": steps, "watch": watch, "perGenerator": True}
        for kind, steps, watch, n in (("stopdead", SPRINT_STOPDEAD, "wpnidleready", 3), ("run", SPRINT_SHORT_LONGRUN, "wpnrunforwardready", 2))
        for i in range(1, n + 1)},
    # Same as sync, plus a 0.2 s blend-out from the stop's release pose (OAR build of 2026-12-14, snapshot at release time).
    **{"blend_%s_%d" % (kind, i): {
        "submod": submod(SPRINT_CLIP, "sprint_start", name="SprintStart", oneShot="after:SprintStart", restartClipOnRelease=True),
        "more": [submod(IDLE_CLIP, "sprint_stop", also=IDLE_VARIANTS + [RUN_CLIP], name="SprintStop", oneShot="after:SprintStop",
                        oneShotExpires=0.25, restartClipOnRelease=True, customBlendOutTime=0.2)],
        "steps": steps, "watch": watch, "perGenerator": True}
        for kind, steps, watch, n in (("stopdead", SPRINT_STOPDEAD, "wpnidleready", 4), ("run", SPRINT_SHORT_LONGRUN, "wpnrunforwardready", 1))
        for i in range(1, n + 1)},
    # Stop dead, then move again 2 or 20 frames later (during the stop), with and without oneShotCancel (2026-12-16).
    **{"restart_%s_%d_%s" % (kind, w, mode): {
        "submod": submod(SPRINT_CLIP, "sprint_start", name="SprintStart", oneShot="after:SprintStart", restartClipOnRelease=True),
        "more": [submod(IDLE_CLIP, "sprint_stop", also=IDLE_VARIANTS + [RUN_CLIP], name="SprintStop", oneShot="after:SprintStop",
                        oneShotExpires=0.25, restartClipOnRelease=True, customBlendOutTime=0.2,
                        **({"oneShotCancel": "MoveStart"} if mode == "cancel" else {}))],
        "steps": SPRINT_STOPDEAD + [("wait", w), ("press", "event:AutoMove", 80), ("wait", 90), ("press", "event:AutoMove", 80)],
        "watch": "wpnrunforwardready", "perGenerator": True}
        for kind, w in (("early", 2), ("during", 20)) for mode in ("old", "cancel")},
    **{"restart_%s_vanilla" % kind: {"submod": None,
        "steps": SPRINT_STOPDEAD + [("wait", w), ("press", "event:AutoMove", 80), ("wait", 90), ("press", "event:AutoMove", 80)],
        "watch": "wpnrunforwardready", "perGenerator": True} for kind, w in (("early", 2), ("during", 20))},
    # Sprint about 3 s, stop dead, move again d ms later in one timed sequence (2026-12-16).
    # "installed" mirrors the user's SCAR Sprint Start and Sprint Stop configs.
    **{"rs_%d_%s" % (d, mode): {
        "submod": None if mode == "vanilla" else submod(SPRINT_CLIP, "sprint_start", name="SprintStart", oneShot="after:SprintStart",
                         restartClipOnRelease=True, oneShotHold="SprintStop"),
        "more": [] if mode == "vanilla" else [submod(IDLE_CLIP, "sprint_stop", also=IDLE_VARIANTS + [RUN_CLIP], name="SprintStop", oneShot="after:SprintStop",
                        oneShotExpires=0.25, restartClipOnRelease=True, oneShotCancel="MoveStart",
                        customBlendOutTime={"blend35": 0.35, "blend50": 0.5, "blendin": 0.5}.get(mode, 0.2),
                        **({"customBlendTimeOnInterrupt": 0.25} if mode == "blendin" else {}),
                        oneShotMinTimeSince={"event": "SprintStart", "seconds": 0.35},
                        **({"oneShotHold": "MoveStart"} if mode == "installedhold" else {}))],
        "steps": [("press", "event:AutoMove", 80), ("wait", 40), ("press", "event:Sprint", 60), ("wait", 600),
                  ("seq", [{"key": "event:AutoMove", "startMs": 0, "holdMs": min(20, d // 2)}, {"key": "event:AutoMove", "startMs": d, "holdMs": min(20, d // 2)}]),
                  ("wait", 250), ("press", "event:AutoMove", 80)],
        "watch": "wpnidleready", "perGenerator": True}
        for d in (15, 40, 80, 140, 220) for mode in ("installed", "vanilla", "installedhold", "blend35", "blend50", "blendin")},
    # Sprint toggled off 6 or 12 frames after it was toggled on, so the sprint start is cut short, then keep running (2026-12-16).
    **{"int_%d_%s" % (w, mode): {
        "submod": None if mode == "vanilla" else submod(SPRINT_CLIP, "sprint_start", name="SprintStart", oneShot="after:SprintStart", restartClipOnRelease=True,
                         **({"oneShotCancel": "SprintStop", "customBlendOutTime": 0.2} if mode == "minsince_startcancel" else {}),
                         **({"oneShotHold": "SprintStop"} if mode == "minsince_hold" else {})),
        "more": [] if mode == "vanilla" else [submod(IDLE_CLIP, "sprint_stop", also=IDLE_VARIANTS + [RUN_CLIP], name="SprintStop", oneShot="after:SprintStop",
                        oneShotExpires=0.25, restartClipOnRelease=True, customBlendOutTime=0.2, oneShotCancel="MoveStart",
                        **({"oneShotMinTimeSince": {"event": "SprintStart", "seconds": 0.35}} if mode.startswith("minsince") else {}))],
        "steps": ([("press", "event:AutoMove", 80), ("wait", 40), ("press", "event:Sprint", 60), ("wait", w), ("press", "event:Sprint", 60),
                   ("wait", 120), ("press", "event:AutoMove", 80)] if w in (6, 12) else
                  # One timed sequence keeps the two sprint presses w ms apart; separate presses landed 23+ frames apart.
                  [("press", "event:AutoMove", 80), ("wait", 40),
                   ("seq", [{"key": "event:Sprint", "startMs": 0, "holdMs": min(40, w // 2)}, {"key": "event:Sprint", "startMs": w, "holdMs": min(40, w // 2)}]),
                   ("wait", 120), ("press", "event:AutoMove", 80)]),
        "watch": "wpnsprint", "perGenerator": True}
        for w in (6, 12, 25, 45, 100, 200) for mode in ("vanilla", "current", "minsince", "minsince_startcancel", "minsince_hold")},
    "fix_vanilla_stopdead": {"submod": None, "steps": SPRINT_STOPDEAD, "watch": "wpnidleready", "perGenerator": True},
    "fix_vanilla_run": {"submod": None, "steps": SPRINT_SHORT_LONGRUN, "watch": "wpnrunforwardready", "perGenerator": True},
    "both_vanilla": {"submod": None, "steps": SPRINT_STOPDEAD, "watch": "wpnidleready", "perGenerator": True},
    "sprint_end_after": {"submod": submod(RUN_CLIP, "ads_in", oneShot="after:SprintStop"), "steps": SPRINT, "watch": "wpnrunforwardready"},
    "sprint_start_after": {"submod": submod(SPRINT_CLIP, "sprint_start", oneShot="after:SprintStart", restartClipOnRelease=True),
                           "steps": SPRINT, "watch": "wpnsprint"},
    "aim_fire_conditions": {"submod": None, "steps": AIM_FIRE, "watch": None},
    # One-shot bounded by the engine's own aim session event instead of the clip restart.
    "aim_fire_resetevent": {"submod": submod(SIGHTED, "ads_in", oneShot="sightedStateExit"), "steps": AIM_FIRE},
    "aim_twice_resetevent": {"submod": submod(SIGHTED, "ads_in", oneShot="sightedStateExit"), "steps": AIM_TWICE},
    "aim_firetwice_resetevent": {"submod": submod(SIGHTED, "ads_in", oneShot="sightedStateExit"), "steps": [("seq", [
        {"key": "event:SecondaryAttack", "startMs": 0, "holdMs": 1500}, {"key": "event:PrimaryAttack", "startMs": 400, "holdMs": 40},
        {"key": "event:PrimaryAttack", "startMs": 900, "holdMs": 40}])]},
    # Walking aim: the game plays wpnwalkforwardsighted, and the sighted idle first starts at the stop. "sightedStateExit"
    # stays armed until it plays, so it played the aim-in at the stop (2026-12-21). The after form with an expiry does not.
    "walkaim_stop_vanilla": {"submod": None, "steps": WALK_AIM_STOP, "perGenerator": True},
    "walkaim_stop_resetevent": {"submod": submod(SIGHTED, "ads_in", OWNER_RULES, oneShot="sightedStateExit"), "steps": WALK_AIM_STOP, "perGenerator": True},
    "walkaim_stop_after": {"submod": submod(SIGHTED, "ads_in", OWNER_RULES, **AIM_AFTER), "steps": WALK_AIM_STOP, "perGenerator": True},
    "aim_after": {"submod": submod(SIGHTED, "ads_in", OWNER_RULES, **AIM_AFTER), "steps": AIM},
    "aim_fire_after_enter": {"submod": submod(SIGHTED, "ads_in", OWNER_RULES, **AIM_AFTER), "steps": AIM_FIRE},
    "aim_twice_after_enter": {"submod": submod(SIGHTED, "ads_in", OWNER_RULES, **AIM_AFTER), "steps": AIM_TWICE},
    "aim_walk_stop_after": {"submod": submod(SIGHTED, "ads_in", OWNER_RULES, **AIM_AFTER), "steps": AIM_WALK_STOP, "perGenerator": True},
    # The aim-in on the walk-sighted clip too: once per aim on whichever clip the aim starts on (2026-12-21).
    "walkaim_stop_both": {"submod": submod(SIGHTED, "ads_in", OWNER_RULES, also=[WALK_SIGHTED], **AIM_AFTER), "steps": WALK_AIM_STOP, "perGenerator": True},
    "aim_walk_stop_both": {"submod": submod(SIGHTED, "ads_in", OWNER_RULES, also=[WALK_SIGHTED], **AIM_AFTER), "steps": AIM_WALK_STOP, "perGenerator": True},
    "aim_fire_oneshot": {"submod": submod(SIGHTED, "ads_in", oneShot=True), "steps": AIM_FIRE},
    "aim_fire_oneshot_owner_rules": {"submod": submod(SIGHTED, "ads_in", [{"condition": "IsReloading", "negated": True},
                                     {"condition": "IsAttacking", "negated": True}], oneShot=True), "steps": AIM_FIRE},
    "aim_noshot_remaining": {"submod": submod(SIGHTED, "ads_in", [num("AnimTimeRemaining", 2, 0.05)]), "steps": AIM},
    "aim_noshot_progress": {"submod": submod(SIGHTED, "ads_in", [num("AnimProgress", 4, 0.9)]), "steps": AIM},
    "aim_noshot_remaining_long": {"submod": submod(SIGHTED, "ads_in", [num("AnimTimeRemaining", 2, 0.05)]), "steps": AIM_LONG},
    # --- sprint ---
    "sprint_vanilla": {"submod": None, "steps": SPRINT, "watch": "wpnsprint"},
    # Forward and Sprint released on the same instant: what does the game start when you stop dead out of a sprint?
    "sprint_stop_vanilla": {"submod": None, "watch": "wpnsprint", "steps": [("seq", [
        {"key": "event:Forward", "startMs": 0, "holdMs": 900}, {"key": "event:Sprint", "startMs": 300, "holdMs": 600}])]},
    # Sprint start: the game starts wpnsprint.hkx (0.6 s loop). Stand-in transition: wpnequipfast.hkx (1.833 s).
    "sprint_start_noshot": {"submod": submod(SPRINT_CLIP, "equipfast"), "steps": SPRINT, "watch": "wpnsprint"},
    "sprint_start_oneshot": {"submod": submod(SPRINT_CLIP, "equipfast", oneShot=True), "steps": SPRINT, "watch": "wpnsprint"},
    "sprint_start_oneshot_remaining": {"submod": submod(SPRINT_CLIP, "equipfast", [num("AnimTimeRemaining", 2, 1.0)], oneShot=True),
                                       "steps": SPRINT, "watch": "wpnsprint"},
    "sprint_start_real_oneshot": {"submod": submod(SPRINT_CLIP, "sprint_start", oneShot=True), "steps": SPRINT, "watch": "wpnsprint"},
    "sprint_start_real_restart": {"submod": submod(SPRINT_CLIP, "sprint_start", oneShot=True, restartClipOnRelease=True),
                                  "steps": SPRINT, "watch": "wpnsprint"},
    "sprint_start_real_noshot": {"submod": submod(SPRINT_CLIP, "sprint_start"), "steps": SPRINT, "watch": "wpnsprint"},
    # Sprint end: the game starts wpnrunforwardready.hkx, which also starts on an ordinary run.
    "sprint_end_norule": {"submod": submod(RUN_CLIP, "ads_in", oneShot=True), "steps": SPRINT, "watch": "wpnrunforwardready"},
    "sprint_end_grace": {"submod": submod(RUN_CLIP, "ads_in", [{"condition": "IsSprinting", "graceMs": 150}], oneShot=True),
                         "steps": SPRINT, "watch": "wpnrunforwardready"},
}


def subs(sc):
    """A scenario's submods: "submod" (one or None) plus "more" (extra submods, each in its own folder)."""
    return ([sc["submod"]] if sc.get("submod") else []) + list(sc.get("more", []))


def place_files(sm):
    for tgt in [sm["target"]] + sm.get("also", []):
        dst = os.path.join(ROOT, sm["config"]["name"], *tgt.split("\\"))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(CLIPS[sm["clip"]], dst)


def install(sm):
    test_mod.clear()
    os.makedirs(ROOT, exist_ok=True)
    with open(os.path.join(ROOT, "config.json"), "w", encoding="utf-8") as fh:
        json.dump({"name": "HarnessSCAR", "author": "", "description": "OAR harness test"}, fh, indent=1)
    if sm is None:
        return
    dst = os.path.join(ROOT, "Transition", *sm["target"].split("\\"))
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(CLIPS[sm["clip"]], dst)
    with open(os.path.join(ROOT, "Transition", "config.json"), "w", encoding="utf-8") as fh:
        json.dump(sm["config"], fh, indent=1)


def runs(track):
    return " ".join("%s%d" % ("T" if v else "f", n) for v, n in track or [])


def main():
    out = os.path.abspath(sys.argv[1]); os.makedirs(out, exist_ok=True)
    names = sys.argv[2:]
    extra = os.environ.get("OAR_SCENARIOS")
    if extra:                                               # more scenarios from a JSON file, same shape as SCENARIOS
        with open(extra, encoding="utf-8") as fh:
            for k, v in json.load(fh).items():
                v["steps"] = [tuple(s) for s in v["steps"]]
                SCENARIOS[k] = v
    # Files must exist before launch: MO2 lists a mod's files when it starts. Config contents change live.
    install(submod(SIGHTED, "ads_in"))
    for sc in (SCENARIOS[n] for n in names):
        for sm in subs(sc):
            place_files(sm)
            with open(os.path.join(ROOT, sm["config"]["name"], "config.json"), "w", encoding="utf-8") as fh:
                json.dump(dict(sm["config"], disabled=True), fh, indent=1)      # off until its scenario runs
    res = {}
    with ProfileMods(mods=["SCAR-H Redux"], plugins=["SCAR-H.esp"]):
        with Game() as g:
            try:
                g.enter_world(os.environ.get("OAR_CELL", "qasmoke")); g.con("tgm"); g.con("set timescale to 0"); g.call("hud.set", visible=False)
                gid = g.call("world.find", spec="SCAR-H.esp|0x2E1F")["formId"].replace("0x", "")
                g.con("player.additem %s 1" % gid)
                for ammo in ("0001F66B", "0001F278", "0001F66A", "0001F276"):      # .308, 5.56, .45, 10mm: whichever the gun takes
                    g.con("player.additem %s 300" % ammo)
                g.con("player.equipitem %s" % gid); g.frames(120)
                g.call("camera.set", mode="first"); g.frames(60)
                if "1.00" not in (g.con("player.isweaponout") or ""):
                    g.call("input.button", key="event:ReadyWeapon", holdMs=80); g.frames(240)
                res["weaponOut"] = (g.con("player.isweaponout") or "").strip()
                fov = os.environ.get("OAR_FOV")             # "world viewmodel", e.g. "100 80"
                if fov:
                    world, view = fov.split()
                    g.frames(30)
                    g.shot(os.path.join(out, "_fov_stock.png"))
                    res["camBefore"] = g.call("camera.get")
                    # In first person the names are swapped (measured 2026-12-14, out/fovprobe): fDefault1stPersonFOV
                    # sets the world, fDefaultWorldFOV sets the viewmodel. Console "fov A B" writes A to
                    # fDefaultWorldFOV and B to fDefault1stPersonFOV, so world 100 / viewmodel 80 is "fov 80 100".
                    res["fovCon"] = g.con("fov %s %s" % (view, world))
                    g.frames(30)
                    g.shot(os.path.join(out, "_fov_set.png"))
                    res["camAfter"] = g.call("camera.get")
                    res["iniRead"] = [g.con('getini "fDefaultWorldFOV:Display"'), g.con('getini "fDefault1stPersonFOV:Display"')]
                    dump(os.path.join(out, "_fov.json"), {k: res.get(k) for k in ("camBefore", "camAfter", "fovCon", "iniRead")})
                cfg_path = os.path.join(ROOT, "Transition", "config.json")
                with open(cfg_path, encoding="utf-8") as fh:
                    disabled = json.load(fh)
                disabled["disabled"] = True
                # Warm-up: the first aim press of a launch is sometimes ignored.
                with open(cfg_path, "w", encoding="utf-8") as fh:
                    json.dump(disabled, fh)
                g.oar("OAR_ReloadConfigsV1"); g.frames(120)
                g.call("input.button", key="event:SecondaryAttack", holdMs=200); g.frames(200)
                for name in names:
                    sc = SCENARIOS[name]
                    # only this scenario's replacement files may sit in the submod folders; unused folders are disabled
                    for dirpath, _, files in os.walk(ROOT):
                        for f in files:
                            if f.lower().endswith(".hkx"):
                                os.remove(os.path.join(dirpath, f))
                    for folder in os.listdir(ROOT):
                        fp = os.path.join(ROOT, folder, "config.json")
                        if os.path.isfile(fp):
                            with open(fp, encoding="utf-8") as fh:
                                c = json.load(fh)
                            c["disabled"] = True
                            with open(fp, "w", encoding="utf-8") as fh:
                                json.dump(c, fh, indent=1)
                    for sm in subs(sc):
                        place_files(sm)
                        with open(os.path.join(ROOT, sm["config"]["name"], "config.json"), "w", encoding="utf-8") as fh:
                            json.dump(sm["config"], fh, indent=1)
                    cfg = [sm["config"] for sm in subs(sc)] or None
                    g.oar("OAR_ReloadConfigsV1"); g.frames(150)
                    total = 60 + sum(int(s[2] * 0.5) + 20 if s[0] == "press" else (s[1] if s[0] == "wait" else 600) for s in sc["steps"]) + 260
                    g.call("capture.recordStart", path=os.path.join(out, name + ".mp4"), frames=total, fps=60, scale=2)
                    rec_params = {"ref": "0x14", "conditions": [{"condition": "IsADS"}, {"condition": "IsSprinting"}, {"condition": "IsAttacking"}, {"condition": "IsFiring"}, num("MovementSpeed", 2, 1.0)],
                                  "frames": total, "perspective": "first", "variables": PROBE_VARS, "sampleEvery": 2, "nodes": ["Weapon", "LArm_Hand", "RArm_Hand", "WeaponBolt", "WeaponTrigger", "WeaponExtra1"]}
                    if sc.get("perGenerator"):
                        rec_params["perGenerator"] = True
                    if sc.get("watch", "wpnidlesighted"):       # watch None: conditions are evaluated on every tick, with no clip
                        rec_params["clip"] = sc.get("watch", "wpnidlesighted")
                    g.oar("OAR_RecordConditionsV1", rec_params)
                    g.frames(40)
                    for step in sc["steps"]:
                        if step[0] == "press":
                            g.call("input.button", key=step[1], holdMs=step[2])
                        elif step[0] == "seq":                      # overlapping timed presses: [{key, startMs, holdMs}]
                            g.call("input.button", sequence=step[1])
                        else:
                            g.frames(step[1])
                    g.frames(220)
                    rec = g.oar("OAR_RecordConditionsV1", {"fetch": True})
                    g.oar("OAR_RecordConditionsV1", {"stop": True})
                    video = g.call("capture.recordStop", timeoutMs=120000)
                    res[name] = {"config": cfg, "rec": rec, "video": video.get("saved")}
                    dump(os.path.join(out, name + ".json"), res[name])
            except Exception as ex:
                res["error"] = "%s: %s" % (type(ex).__name__, ex)
            finally:
                dump(os.path.join(out, "_run.json"), {k: (v if k in ("error", "weaponOut") else "see file") for k, v in res.items()})
    test_mod.clear()
    print("error:", res.get("error"), "| weapon out:", res.get("weaponOut"))
    for name in names:
        rec = (res.get(name) or {}).get("rec") or {}
        r = rec.get("results") or [{}, {}]
        print("==", name, "frames", rec.get("frames"), "| IsADS", runs(r[0].get("runs")), "| IsSprinting", runs(r[1].get("runs")),
              "| IsAttacking", runs((r[2] if len(r) > 2 else {}).get("runs")), "| IsFiring", runs((r[3] if len(r) > 3 else {}).get("runs")))
        for c in rec.get("clips") or []:
            rep = any(v for v, _ in c.get("replaced") or [])
            if rep or any(k in c["key"] for k in ("sighted.hkx", "sprint", "jiggle")) or os.environ.get("OAR_ALL_CLIPS"):
                print("   %-46s dur=%.3f act %s" % (c["key"][-46:], c.get("duration") or 0, runs(c.get("active"))))
                if rep or c.get("oneShotSpent"):
                    print("   %46s replaced %s | spent %s" % ("", runs(c.get("replaced")), runs(c.get("oneShotSpent"))))
        if os.environ.get("OAR_PROBE"):
            print("   gunState", " ".join("%s:%d" % (v, n) for v, n in rec.get("gunState") or []))
            for vn, tr in (rec.get("variables") or {}).items():
                if len(tr) > 1:
                    print("   var %-18s %s" % (vn, " ".join("%s:%d" % (v, n) for v, n in tr)))
                else:
                    print("   var %-18s constant %s" % (vn, tr[0][0] if tr else "-"))
            print("   events", " ".join("%d:%s" % (t, n) for t, n in (rec.get("events") or [])[:120]))
        s = (rec.get("samples") or {}).get("localTime") or []
        print("   watched clip %s localTime: %s" % (rec.get("clipUsed", "")[-30:], " ".join("%.2f" % x if x >= 0 else "-" for x in s[:150])))


if __name__ == "__main__":
    main()
