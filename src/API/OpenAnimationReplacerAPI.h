#pragma once

// =============================================================================
// Open Animation Replacer F4 — DLL Export Header (internal)
// =============================================================================
// This header defines the DLL exports. Plugin authors do NOT include this file;
// they use the redistributable OpenAnimationReplacerAPI-Conditions.h instead.
// =============================================================================

#ifdef OAR_EXPORTS
#define OAR_API __declspec(dllexport)
#else
#define OAR_API __declspec(dllimport)
#endif

// The exported function returns a pointer to the IConditionsAPI implementation.
// Plugin authors access it via OAR::Conditions::GetAPI() in the SDK header.
extern "C" OAR_API void* RequestPluginAPI_Conditions();

// Returns a pointer to the IClipsAPI implementation (clip/replacement queries).
// Plugin authors access it via OAR::Clips::GetAPI() in the SDK header
// (OpenAnimationReplacerAPI-Clips.h).
extern "C" OAR_API void* RequestPluginAPI_Clips();

// Test-tool export: the active clips of one reference as JSON text.
// a_paramsJson is {"ref":"0x14"} (hex string or number; missing or 0 = player).
// Returns {"ok":true,"ref":"0x14","count":N,"clips":[...]}; each clip carries
// animationName, resolvedPath (real file, "" until resolved), suffix,
// perspective, replaced, replacementPath, subMod, mod, localTime, duration.
// MAIN THREAD ONLY. The returned text belongs to OAR and stays valid until the
// next call.
extern "C" OAR_API const char* OAR_ActiveClipsV1(const char* a_paramsJson);

// Test-tool export: what the GUI's "Root motion" column shows, as JSON text.
// Returns {"ok":true,"mods":[{"mod","subMods":[{"subMod","preserveExtractedMotion",
// "cachedFiles","withRootMotion","animations":[{"original","replacement",
// "hasRootMotion","label"}]}]}]} where label is "Dropped", "Kept" or "-".
// a_paramsJson is unused. MAIN THREAD ONLY; text valid until the next call.
extern "C" OAR_API const char* OAR_RootMotionReportV1(const char* a_paramsJson);

// Test-tool export: parse condition JSON with the config parser and evaluate
// it now. a_paramsJson: {"ref":"0x14","clip":"posea_idle1","conditions":[{...}]}.
// "clip" is optional: the leaf name of an active clip on the reference to pass
// as the clip generator (clip-dependent conditions need one), or "auto" for the
// first active clip with a resolved path. Returns {"ok":true,"ref","clipUsed",
// "results":[{"parsed":bool,"result":bool}]} in input order.
// MAIN THREAD ONLY; text valid until the next call.
extern "C" OAR_API const char* OAR_EvalConditionsV1(const char* a_paramsJson);

// Test-tool export: queue "Reload All Configs" (runs on the next game tick).
extern "C" OAR_API const char* OAR_ReloadConfigsV1(const char* a_paramsJson);

// Test-tool export: evaluate conditions once per game tick while the caller is
// blocked (holding a key). Start with {"ref":"0x14","conditions":[{...}],
// "frames":600,"clip":"auto","perspective":"first","sampleEvery":5}; frames
// is capped at 20000. "clip" is optional and resolved again every tick (leaf
// name, or "auto" for the first active clip with a resolved path); on a tick
// where it is not active every condition records false. "perspective" is
// optional ("first" or "third") and limits both the clip timeline and the
// clip match. Returns {"ok":true,"recording":true,"frames","ref","parsed":[bool]}.
// {"fetch":true} returns the recording so far, {"stop":true} ends it and
// returns the same: {"ok","recording","frames","framesRequested","ref","clip",
// "clipUsed","perspective","results":[{"parsed":bool,"runs":[[value,count]]}],
// "clipActive":[[value,count]],"samples":{"every","localTime":[],"duration":[]},
// "clips":[{"key","perspective","active":[[value,count]],"replaced":[[value,
// count]],"oneShotSpent":[[value,count]],"replacementPath","subMod",
// "firstTick","lastTick","duration"}], ("oneShotSpent" is true on ticks
// where a "oneShot" submod has been released for that clip's play-through)
// "clipsTruncated"}. Samples are taken every sampleEvery-th tick for the
// matched clip, -1 when it was not active. "clips" holds up to 64 distinct
// clips of the reference. One recording at a time. Call on the MAIN THREAD;
// text valid until the next call.
extern "C" OAR_API const char* OAR_RecordConditionsV1(const char* a_paramsJson);

// Test-tool export: raw state of one actor for measurement, read only.
// a_paramsJson is {"ref":"0x14"}. Returns {"ok":true,"ref","actorState":{every
// ActorState bitfield},"flags":{niFlags,boolFlags,moreFlags,teammateFlag,
// guardFlag,currentCompanion},"queries":{isSneaking,isJumping,isSwimming,
// weaponDrawn,sprinting,characterState,sprintToggled},"movement":{movementSpeed,
// animationSpeed,currentSpeed,maxSpeeds,walkSpeed,runSpeed,runThreshold,
// desiredSpeed},"fall":{fallDistance,actorZ,controllerState,fallStartHeight,
// fallTime,...}}. MAIN THREAD ONLY; text valid until the next call.
extern "C" OAR_API const char* OAR_ActorStateV1(const char* a_paramsJson);

// Called once per game tick from Hooks::HookedActorUpdate; advances the
// OAR_RecordConditionsV1 recording. One atomic read when none is running.
namespace OARTestExports
{
	void TickConditionRecorder();
	// Probe for the recorder: an animation event seen this tick. a_prefix marks
	// the direction ("" = sent by the graph, ">" = sent to the graph). One
	// atomic read when no recording runs.
	void NoteAnimEvent(const char* a_prefix, const char* a_name);
}
