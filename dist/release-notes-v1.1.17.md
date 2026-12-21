## v1.1.17

ALPHA build. Install by dropping the `F4SE` folder into `Data` or installing the ZIP through your mod manager.

This release adds transition animations: sprint start, sprint stop and aim-in clips that play once and hand back to the normal loop. The README has a new "Transition animations" section with full config examples.

### Added

- **Event-bound one-shots.** `oneShot` in a submod's `config.json` now takes a behavior graph event name. `"after:SprintStop"` arms the replacement when the event fires and plays it once. `"sightedStateExit"` (no prefix) plays once and stays spent until that event fires. Player only. On other actors an event one-shot falls back to once per clip start.
- **One-shot options.** `oneShotExpires` (seconds an armed one-shot stays valid), `oneShotCancel` (an event that ends the play early), `oneShotHold`, `oneShotMinTimeSince` and `restartClipOnRelease`.
- **Contact-preserving blends.** When both poses of an OAR blend agree on where a hand or foot sits relative to the weapon, the other hand, the camera, head, chest, pelvis or root, OAR keeps it there for the whole blend. This stops the support hand drifting off the weapon between two clips that hold it in the same place. On by default. Turn it off with `bKeepContactsDuringBlends = false` under `[General]` in the INI.
- **`graceMs` on `IsSprinting` and `IsADS`.** The condition stays true for that many milliseconds after the state ends.
- **GUI.** One-shot mode and event pickers in the submod settings, with a dropdown of the events in the player's behavior graphs and a free text field. Each animation with root motion gets a note naming the setting it needs.

### Changed

- `AnimTimeRemaining` and `AnimProgress` measure against the submod's own replacement length, not the vanilla clip's.
- One one-shot play is shared by every clip generator it lands on, so the game's cross-fades between those clips stay in step.
- A cancel that arrives during a blend-in reverses the blend from its current weight.

### Fixed

- **`IsRunning` and `FallDistance`** returned wrong values. Both are fixed and covered by the in-game tests.
- **GUI saves for BA2-only mods.** Submods that exist only in an archive now get folder paths under `Data`, so a config saved from the GUI lands where the loader reads it. The archive itself is not modified. The loose file wins.
- **Hooks stayed off** when the world was entered without a load message.

### Recommended aim-in setup

Use `"oneShot": "after:sightedStateEnter"` with `"oneShotExpires": 0.25`, and ship the same file as both `wpnidlesighted.hkx` and `wpnwalkforwardsighted.hkx`. Do not use `"oneShot": "sightedStateExit"` for an aim-in. It stays armed through a walking aim and plays when the player stops.

### Notes

- The transition features were tested in first person on the player, on the pre-next-gen runtime (1.10.163). Third person, NPCs, and the NG and AE runtimes are untested for these features.
- Known issue: stopping a sprint and moving again within a few frames can show a one-frame pose blip.
- For developers: the repo now has an in-game test suite under `tools/ingame` and a design document for dynamic bones (`docs/DYNAMIC_BONES_DESIGN.md`, design only, not implemented).
- No breaking API or config changes. Plugins built against Clips API v3 need no rebuild.
