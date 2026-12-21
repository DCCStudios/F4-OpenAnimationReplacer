#include "API/OpenAnimationReplacerAPI.h"
#include "BaseConditions.h"
#include "Hooks.h"
#include "ActiveReplacementTracker.h"
#include "OpenAnimationReplacer.h"
#include "AnimationCache.h"
#include "Conditions.h"

#include <cmath>

namespace
{
	// =========================================================================
	// API Result codes (mirrors OAR::Conditions::APIResult in the SDK header)
	// =========================================================================
	enum class APIResult : uint8_t
	{
		OK,
		AlreadyRegistered,
		Invalid,
		Failed
	};

	// Factory function type matching the SDK header's ConditionFactoryFn
	using ConditionFactoryFn = std::unique_ptr<ICondition>(*)();

	// =========================================================================
	// IConditionsAPI — virtual interface matching the SDK header
	// =========================================================================
	// The vtable layout here MUST match OAR::Conditions::IConditionsAPI exactly.
	// External plugins cast the void* return from RequestPluginAPI_Conditions
	// to their SDK header's IConditionsAPI* and call through the vtable.

	class IConditionsAPIInternal
	{
	public:
		virtual ~IConditionsAPIInternal() = default;
		virtual uint32_t GetAPIVersion() const = 0;
		virtual APIResult RegisterCondition(const char* a_name, ConditionFactoryFn a_factory) = 0;
		virtual bool UnregisterCondition(const char* a_name) = 0;
		virtual uint32_t GetRegisteredConditionCount() const = 0;
	};

	// =========================================================================
	// ConditionsAPIImpl — the actual implementation
	// =========================================================================

	class ConditionsAPIImpl : public IConditionsAPIInternal
	{
	public:
		uint32_t GetAPIVersion() const override
		{
			return 2;
		}

		APIResult RegisterCondition(const char* a_name, ConditionFactoryFn a_factory) override
		{
			if (!a_name || !a_factory) {
				logger::error("[OAR-API] RegisterCondition called with null arguments");
				return APIResult::Invalid;
			}

			auto* factory = ConditionFactory::GetSingleton();
			std::string name(a_name);

			if (factory->GetAllFactories().count(name)) {
				logger::warn("[OAR-API] Condition '{}' already registered", name);
				return APIResult::AlreadyRegistered;
			}

			// The external plugin's factory returns std::unique_ptr<OAR::ICondition>.
			// Since OAR::ICondition (in the SDK header) is binary-identical to our
			// internal ICondition (same vtable layout, same MSVC CRT), we can safely
			// store and call the factory directly.
			factory->Register(name, [a_factory]() -> std::unique_ptr<ICondition> {
				return a_factory();
			});

			OAR_VLOG("[OAR-API] Registered custom condition: '{}'", name);
			return APIResult::OK;
		}

		bool UnregisterCondition(const char* a_name) override
		{
			if (!a_name) return false;

			auto* factory = ConditionFactory::GetSingleton();
			std::string name(a_name);

			auto& factories = const_cast<std::unordered_map<std::string, ConditionFactory::FactoryFn>&>(
				factory->GetAllFactories());
			auto it = factories.find(name);
			if (it == factories.end()) {
				logger::warn("[OAR-API] Cannot unregister '{}': not found", name);
				return false;
			}

			factories.erase(it);
			OAR_VLOG("[OAR-API] Unregistered condition: '{}'", name);
			return true;
		}

		uint32_t GetRegisteredConditionCount() const override
		{
			return static_cast<uint32_t>(ConditionFactory::GetSingleton()->GetAllFactories().size());
		}
	};

	static ConditionsAPIImpl g_conditionsAPI;

	// =========================================================================
	// Clips API — clip/replacement data queries for external plugins
	// =========================================================================
	// The POD structs and the vtable layout here MUST match the redistributable
	// SDK header (OpenAnimationReplacerAPI-Clips.h) exactly. External plugins
	// cast the void* from RequestPluginAPI_Clips to their IClipsAPI*.

	// Mirrors OAR::Clips::ClipInfo
	struct ClipInfoPOD
	{
		uint64_t clipHandle;
		uint32_t actorFormID;
		uint8_t graphIndex;
		uint8_t perspective;
		uint8_t playbackMode;
		uint8_t replacementKind;
		float duration;
		float localTime;
		float playbackSpeed;
		float originalDuration;
		int32_t subModPriority;
		char animationName[128];
		char resolvedPath[260];
		char suffix[128];
		char subModName[128];
		char modName[128];
		char replacementPath[260];
	};

	// Mirrors OAR::Clips::ClipAnnotation
	struct ClipAnnotationPOD
	{
		float time;
		char text[124];
	};

	// Mirrors OAR::Clips::ActiveReplacementInfo
	struct ActiveReplacementInfoPOD
	{
		uint32_t actorFormID;
		bool conditionsPassed;
		char clipSuffix[128];
		char subModName[128];
		char replacementPath[260];
		char originalPath[260];
		char actorName[64];
	};

	// Mirrors OAR::Clips::Stats
	struct StatsPOD
	{
		uint32_t replacerModCount;
		uint32_t subModCount;
		uint32_t replacementAnimCount;
		uint32_t cachedAnimFileCount;
		uint32_t activeReplacementCount;
	};

	// Mirrors OAR::Clips::GraphInfo
	struct GraphInfoPOD
	{
		uint32_t actorFormID;
		uint8_t graphIndex;
		uint8_t isFirstPerson;
		uint8_t isRebuilding;
		uint8_t _pad0;
		uint32_t activeNodeCount;
		uint32_t activeClipCount;
		uint32_t boneCount;
		uint32_t animationNameCount;
		uint32_t eventNameCount;
		char characterName[64];
		char projectAnimationPath[260];
		char behaviorPath[260];
	};

	// Mirrors OAR::Clips::BoneInfo
	struct BoneInfoPOD
	{
		int16_t index;
		int16_t parentIndex;
		char name[92];
	};

	// Mirrors OAR::Clips::NameEntry
	struct NameEntryPOD
	{
		char name[260];
	};

	class IClipsAPIInternal
	{
	public:
		virtual ~IClipsAPIInternal() = default;
		virtual uint32_t GetAPIVersion() const = 0;
		virtual uint32_t GetActorClips(uint32_t a_actorFormID, ClipInfoPOD* a_outBuffer, uint32_t a_maxCount) = 0;
		virtual bool FindClip(uint32_t a_actorFormID, const char* a_nameOrLeaf, ClipInfoPOD* a_out) = 0;
		virtual uint32_t GetClipAnnotations(uint64_t a_clipHandle, ClipAnnotationPOD* a_outBuffer, uint32_t a_maxCount) = 0;
		virtual uint32_t GetActiveReplacements(uint32_t a_actorFormID, ActiveReplacementInfoPOD* a_outBuffer, uint32_t a_maxCount) = 0;
		virtual bool GetStats(StatsPOD* a_out) = 0;
		// v2 additions — appended, never reordered (ABI compatibility with v1 consumers)
		virtual uint32_t GetActorGraphs(uint32_t a_actorFormID, GraphInfoPOD* a_outBuffer, uint32_t a_maxCount) = 0;
		virtual uint32_t GetGraphBones(uint32_t a_actorFormID, uint32_t a_graphIndex, uint32_t a_startIndex, BoneInfoPOD* a_outBuffer, uint32_t a_maxCount) = 0;
		virtual uint32_t GetGraphAnimationNames(uint32_t a_actorFormID, uint32_t a_graphIndex, uint32_t a_startIndex, NameEntryPOD* a_outBuffer, uint32_t a_maxCount) = 0;
		virtual uint32_t GetGraphEventNames(uint32_t a_actorFormID, uint32_t a_graphIndex, uint32_t a_startIndex, NameEntryPOD* a_outBuffer, uint32_t a_maxCount) = 0;		// v3 additions — appended, never reordered
		virtual bool SetAnnotationBackupEnabled(const void* a_graph, bool a_enabled) = 0;
		virtual bool IsAnnotationBackupEnabled(const void* a_graph) = 0;
	};

	// Truncating copy into a fixed buffer, always null-terminated.
	template <size_t N>
	static void CopyToBuf(char (&a_dst)[N], const std::string& a_src)
	{
		const size_t n = std::min(a_src.size(), N - 1);
		std::memcpy(a_dst, a_src.data(), n);
		a_dst[n] = '\0';
	}

	// Path leaf (after the last slash), lowercased for case-insensitive compare.
	static std::string LeafLower(std::string_view a_path)
	{
		const auto pos = a_path.find_last_of("\\/");
		std::string leaf{ pos == std::string_view::npos ? a_path : a_path.substr(pos + 1) };
		// Drop a trailing ".hkx" so "wpnfire.hkx" and "wpnfire" both match.
		if (leaf.size() > 4 && _stricmp(leaf.c_str() + leaf.size() - 4, ".hkx") == 0) {
			leaf.resize(leaf.size() - 4);
		}
		std::transform(leaf.begin(), leaf.end(), leaf.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return leaf;
	}

	static RE::TESObjectREFR* ResolveQueryActor(uint32_t a_formID)
	{
		if (a_formID == 0 || a_formID == 0x14) {
			return RE::PlayerCharacter::GetSingleton();
		}
		auto* form = RE::TESForm::GetFormByID(a_formID);
		return form ? form->As<RE::TESObjectREFR>() : nullptr;
	}

	static void FillClipInfoPOD(ClipInfoPOD& a_dst, const OARClipQueryData& a_src)
	{
		a_dst.clipHandle = a_src.clipHandle;
		a_dst.actorFormID = a_src.actorFormID;
		a_dst.graphIndex = a_src.graphIndex;
		a_dst.perspective = a_src.perspective;
		a_dst.playbackMode = a_src.playbackMode;
		a_dst.replacementKind = a_src.replacementKind;
		a_dst.duration = a_src.duration;
		a_dst.localTime = a_src.localTime;
		a_dst.playbackSpeed = a_src.playbackSpeed;
		a_dst.originalDuration = a_src.originalDuration;
		a_dst.subModPriority = a_src.subModPriority;
		CopyToBuf(a_dst.animationName, a_src.animationName);
		CopyToBuf(a_dst.resolvedPath, a_src.resolvedPath);
		CopyToBuf(a_dst.suffix, a_src.suffix);
		CopyToBuf(a_dst.subModName, a_src.subModName);
		CopyToBuf(a_dst.modName, a_src.modName);
		CopyToBuf(a_dst.replacementPath, a_src.replacementPath);
	}

	// Copies a paged window [a_startIndex, a_startIndex + a_maxCount) of a
	// name list into fixed NameEntry buffers. Returns the TOTAL list size.
	static uint32_t CopyNamePage(const std::vector<std::string>& a_names,
		uint32_t a_startIndex, NameEntryPOD* a_outBuffer, uint32_t a_maxCount)
	{
		const auto total = static_cast<uint32_t>(a_names.size());
		if (a_outBuffer && a_maxCount > 0 && a_startIndex < total) {
			const uint32_t n = std::min<uint32_t>(a_maxCount, total - a_startIndex);
			for (uint32_t i = 0; i < n; ++i) {
				CopyToBuf(a_outBuffer[i].name, a_names[a_startIndex + i]);
			}
		}
		return total;
	}

	class ClipsAPIImpl : public IClipsAPIInternal
	{
	public:
		uint32_t GetAPIVersion() const override
		{
			return 3;
		}

		uint32_t GetActorClips(uint32_t a_actorFormID, ClipInfoPOD* a_outBuffer, uint32_t a_maxCount) override
		{
			auto* refr = ResolveQueryActor(a_actorFormID);
			if (!refr) return 0;

			std::vector<OARClipQueryData> clips;
			CollectActorClipQueryData(refr, clips);

			if (a_outBuffer && a_maxCount > 0) {
				const uint32_t n = std::min<uint32_t>(a_maxCount, static_cast<uint32_t>(clips.size()));
				for (uint32_t i = 0; i < n; ++i) {
					FillClipInfoPOD(a_outBuffer[i], clips[i]);
				}
			}
			return static_cast<uint32_t>(clips.size());
		}

		bool FindClip(uint32_t a_actorFormID, const char* a_nameOrLeaf, ClipInfoPOD* a_out) override
		{
			if (!a_nameOrLeaf || !a_out) return false;
			auto* refr = ResolveQueryActor(a_actorFormID);
			if (!refr) return false;

			const std::string wanted = LeafLower(a_nameOrLeaf);
			if (wanted.empty()) return false;

			std::vector<OARClipQueryData> clips;
			CollectActorClipQueryData(refr, clips);

			for (const auto& c : clips) {
				if (LeafLower(c.suffix) == wanted ||
					LeafLower(c.animationName) == wanted ||
					LeafLower(c.resolvedPath) == wanted) {
					FillClipInfoPOD(*a_out, c);
					return true;
				}
			}
			return false;
		}

		uint32_t GetClipAnnotations(uint64_t a_clipHandle, ClipAnnotationPOD* a_outBuffer, uint32_t a_maxCount) override
		{
			std::vector<std::pair<float, std::string>> annots;
			CollectClipAnnotations(static_cast<uintptr_t>(a_clipHandle), annots);

			if (a_outBuffer && a_maxCount > 0) {
				const uint32_t n = std::min<uint32_t>(a_maxCount, static_cast<uint32_t>(annots.size()));
				for (uint32_t i = 0; i < n; ++i) {
					a_outBuffer[i].time = annots[i].first;
					CopyToBuf(a_outBuffer[i].text, annots[i].second);
				}
			}
			return static_cast<uint32_t>(annots.size());
		}

		uint32_t GetActiveReplacements(uint32_t a_actorFormID, ActiveReplacementInfoPOD* a_outBuffer, uint32_t a_maxCount) override
		{
			const auto snapshot = ActiveReplacementTracker::GetSingleton()->GetSnapshot();

			uint32_t total = 0;
			uint32_t written = 0;
			for (const auto& e : snapshot) {
				// a_actorFormID == 0 means "all actors" here (unlike the clip
				// queries, where 0 is a player shorthand — replacements are
				// global state, clips need one concrete graph to walk).
				if (a_actorFormID != 0 && e.actorFormID != a_actorFormID) continue;
				total++;
				if (a_outBuffer && written < a_maxCount) {
					auto& dst = a_outBuffer[written++];
					dst.actorFormID = e.actorFormID;
					dst.conditionsPassed = e.conditionsPassed;
					CopyToBuf(dst.clipSuffix, e.clipSuffix);
					CopyToBuf(dst.subModName, e.subModName);
					CopyToBuf(dst.replacementPath, e.replacementPath);
					CopyToBuf(dst.originalPath, e.fullPath);
					CopyToBuf(dst.actorName, e.actorName);
				}
			}
			return total;
		}

		bool GetStats(StatsPOD* a_out) override
		{
			if (!a_out) return false;

			auto* oar = OpenAnimationReplacer::GetSingleton();
			uint32_t mods = 0;
			uint32_t subMods = 0;
			{
				std::shared_lock lock(oar->GetModsMutex());
				mods = static_cast<uint32_t>(oar->GetReplacerMods().size());
				for (const auto& mod : oar->GetReplacerMods()) {
					subMods += static_cast<uint32_t>(mod->GetSubMods().size());
				}
			}
			a_out->replacerModCount = mods;
			a_out->subModCount = subMods;
			a_out->replacementAnimCount = static_cast<uint32_t>(oar->GetTotalReplacementCount());
			a_out->cachedAnimFileCount = static_cast<uint32_t>(AnimationCache::GetSingleton()->GetCacheSize());
			a_out->activeReplacementCount = static_cast<uint32_t>(ActiveReplacementTracker::GetSingleton()->GetCount());
			return true;
		}

		uint32_t GetActorGraphs(uint32_t a_actorFormID, GraphInfoPOD* a_outBuffer, uint32_t a_maxCount) override
		{
			auto* refr = ResolveQueryActor(a_actorFormID);
			if (!refr) return 0;

			std::vector<OARGraphQueryData> graphs;
			CollectActorGraphQueryData(refr, graphs);

			if (a_outBuffer && a_maxCount > 0) {
				const uint32_t n = std::min<uint32_t>(a_maxCount, static_cast<uint32_t>(graphs.size()));
				for (uint32_t i = 0; i < n; ++i) {
					auto& dst = a_outBuffer[i];
					const auto& src = graphs[i];
					dst.actorFormID = src.actorFormID;
					dst.graphIndex = src.graphIndex;
					dst.isFirstPerson = src.isFirstPerson ? 1 : 0;
					dst.isRebuilding = src.isRebuilding ? 1 : 0;
					dst._pad0 = 0;
					dst.activeNodeCount = src.activeNodeCount;
					dst.activeClipCount = src.activeClipCount;
					dst.boneCount = src.boneCount;
					dst.animationNameCount = src.animationNameCount;
					dst.eventNameCount = src.eventNameCount;
					CopyToBuf(dst.characterName, src.characterName);
					CopyToBuf(dst.projectAnimationPath, src.projectAnimationPath);
					CopyToBuf(dst.behaviorPath, src.behaviorPath);
				}
			}
			return static_cast<uint32_t>(graphs.size());
		}

		uint32_t GetGraphBones(uint32_t a_actorFormID, uint32_t a_graphIndex, uint32_t a_startIndex, BoneInfoPOD* a_outBuffer, uint32_t a_maxCount) override
		{
			auto* refr = ResolveQueryActor(a_actorFormID);
			if (!refr) return 0;

			std::vector<OARBoneQueryData> bones;
			CollectGraphBones(refr, a_graphIndex, bones);

			const auto total = static_cast<uint32_t>(bones.size());
			if (a_outBuffer && a_maxCount > 0 && a_startIndex < total) {
				const uint32_t n = std::min<uint32_t>(a_maxCount, total - a_startIndex);
				for (uint32_t i = 0; i < n; ++i) {
					const auto& src = bones[a_startIndex + i];
					auto& dst = a_outBuffer[i];
					dst.index = src.index;
					dst.parentIndex = src.parentIndex;
					CopyToBuf(dst.name, src.name);
				}
			}
			return total;
		}

		uint32_t GetGraphAnimationNames(uint32_t a_actorFormID, uint32_t a_graphIndex, uint32_t a_startIndex, NameEntryPOD* a_outBuffer, uint32_t a_maxCount) override
		{
			auto* refr = ResolveQueryActor(a_actorFormID);
			if (!refr) return 0;

			std::vector<std::string> names;
			CollectGraphAnimationNames(refr, a_graphIndex, names);
			return CopyNamePage(names, a_startIndex, a_outBuffer, a_maxCount);
		}

		uint32_t GetGraphEventNames(uint32_t a_actorFormID, uint32_t a_graphIndex, uint32_t a_startIndex, NameEntryPOD* a_outBuffer, uint32_t a_maxCount) override
		{
			auto* refr = ResolveQueryActor(a_actorFormID);
			if (!refr) return 0;

			std::vector<std::string> names;
			CollectGraphEventNames(refr, a_graphIndex, names);
			return CopyNamePage(names, a_startIndex, a_outBuffer, a_maxCount);
		}

		// ===== v3 =====
		bool SetAnnotationBackupEnabled(const void* a_graph, bool a_enabled) override
		{
			return SetGraphAnnotationBackupEnabled(a_graph, a_enabled);
		}

		bool IsAnnotationBackupEnabled(const void* a_graph) override
		{
			return IsGraphAnnotationBackupEnabled(a_graph);
		}
	};

	static ClipsAPIImpl g_clipsAPI;
}

// =============================================================================
// DLL export — external plugins call GetProcAddress for this symbol
// =============================================================================

extern "C" OAR_API void* RequestPluginAPI_Conditions()
{
	OAR_VLOG("[OAR-API] Conditions API requested (version 2)");
	return static_cast<IConditionsAPIInternal*>(&g_conditionsAPI);
}

extern "C" OAR_API void* RequestPluginAPI_Clips()
{
	OAR_VLOG("[OAR-API] Clips API requested (version 3)");
	return static_cast<IClipsAPIInternal*>(&g_clipsAPI);
}

extern "C" OAR_API const char* OAR_ActiveClipsV1(const char* a_paramsJson)
{
	using json = nlohmann::json;
	static std::string s_result;

	json out;
	try {
		uint32_t formID = 0x14;
		if (a_paramsJson && a_paramsJson[0] != '\0') {
			const auto params = json::parse(a_paramsJson, nullptr, false);
			if (params.is_object() && params.contains("ref")) {
				const auto& r = params["ref"];
				if (r.is_string()) {
					formID = static_cast<uint32_t>(std::strtoul(r.get<std::string>().c_str(), nullptr, 0));
				} else if (r.is_number_unsigned() || r.is_number_integer()) {
					formID = r.get<uint32_t>();
				}
			}
		}
		if (formID == 0) formID = 0x14;

		auto* refr = ResolveQueryActor(formID);
		if (!refr) {
			out = { { "ok", false }, { "error", "reference not found" } };
		} else {
			std::vector<OARClipQueryData> clips;
			CollectActorClipQueryData(refr, clips);

			static constexpr const char* kPerspective[] = { "unknown", "first", "third" };
			json arr = json::array();
			for (const auto& c : clips) {
				arr.push_back({
					{ "graph", c.graphIndex },
					{ "perspective", kPerspective[c.perspective < 3 ? c.perspective : 0] },
					{ "animationName", c.animationName },
					{ "resolvedPath", c.resolvedPath },
					{ "suffix", c.suffix },
					{ "replaced", c.replacementKind != 0 },
					{ "replacementPath", c.replacementPath },
					{ "subMod", c.subModName },
					{ "mod", c.modName },
					{ "localTime", c.localTime },
					{ "duration", c.duration },
					{ "playbackSpeed", c.playbackSpeed },
				});
			}
			out = { { "ok", true }, { "ref", std::format("0x{:X}", refr->GetFormID()) },
				{ "count", clips.size() }, { "clips", std::move(arr) } };
		}
		// Paths are not guaranteed UTF-8; replace bad bytes instead of throwing.
		s_result = out.dump(-1, ' ', false, json::error_handler_t::replace);
	} catch (const std::exception& e) {
		s_result = std::string("{\"ok\":false,\"error\":\"exception\"}");
		logger::warn("[OAR-API] OAR_ActiveClipsV1 failed: {}", e.what());
	}
	return s_result.c_str();
}

extern "C" OAR_API const char* OAR_RootMotionReportV1(const char*)
{
	using json = nlohmann::json;
	static std::string s_result;
	try {
		auto* cache = AnimationCache::GetSingleton();
		json mods = json::array();
		for (const auto& mod : OpenAnimationReplacer::GetSingleton()->GetReplacerMods()) {
			if (!mod) continue;
			json subs = json::array();
			for (const auto& sub : mod->GetSubMods()) {
				if (!sub) continue;
				std::vector<std::string> paths;
				size_t total = 0;
				cache->CollectRootMotionFiles(&*sub, paths, total);
				const bool preserve = sub->GetPreserveExtractedMotion();
				json anims = json::array();
				for (auto* ra : sub->GetReplacementAnimations()) {
					if (!ra) continue;
					const bool has = AnimationCache::RootMotionListHas(paths, ra->GetReplacementPath());
					anims.push_back({ { "original", ra->GetOriginalPath() },
						{ "replacement", ra->GetReplacementPath() },
						{ "hasRootMotion", has },
						{ "label", has ? (preserve ? "Kept" : "Dropped") : "-" } });
				}
				subs.push_back({ { "subMod", sub->GetName() }, { "preserveExtractedMotion", preserve },
					{ "cachedFiles", total }, { "withRootMotion", paths.size() },
					{ "animations", std::move(anims) } });
			}
			mods.push_back({ { "mod", mod->GetName() }, { "subMods", std::move(subs) } });
		}
		json out = { { "ok", true }, { "mods", std::move(mods) } };
		s_result = out.dump(-1, ' ', false, json::error_handler_t::replace);
	} catch (const std::exception& e) {
		s_result = "{\"ok\":false,\"error\":\"exception\"}";
		logger::warn("[OAR-API] OAR_RootMotionReportV1 failed: {}", e.what());
	}
	return s_result.c_str();
}

extern "C" OAR_API const char* OAR_EvalConditionsV1(const char* a_paramsJson)
{
	using json = nlohmann::json;
	static std::string s_result;
	try {
		const auto params = json::parse(a_paramsJson ? a_paramsJson : "{}", nullptr, false);
		if (!params.is_object() || !params.contains("conditions") || !params["conditions"].is_array()) {
			s_result = "{\"ok\":false,\"error\":\"params need a conditions array\"}";
			return s_result.c_str();
		}
		uint32_t formID = 0x14;
		if (params.contains("ref")) {
			const auto& r = params["ref"];
			if (r.is_string()) formID = static_cast<uint32_t>(std::strtoul(r.get<std::string>().c_str(), nullptr, 0));
			else if (r.is_number_integer() || r.is_number_unsigned()) formID = r.get<uint32_t>();
		}
		auto* refr = ResolveQueryActor(formID);
		if (!refr) {
			s_result = "{\"ok\":false,\"error\":\"reference not found\"}";
			return s_result.c_str();
		}

		RE::hkbClipGenerator* clipGen = nullptr;
		std::string clipUsed;
		if (params.contains("clip") && params["clip"].is_string()) {
			const auto want = params["clip"].get<std::string>();
			const auto wantLeaf = LeafLower(want);
			std::vector<OARClipQueryData> clips;
			CollectActorClipQueryData(refr, clips);
			for (const auto& c : clips) {
				const bool match = want == "auto" ? !c.resolvedPath.empty()
					: (LeafLower(c.resolvedPath) == wantLeaf || LeafLower(c.animationName) == wantLeaf ||
						LeafLower(c.suffix) == wantLeaf);
				if (match) {
					clipGen = reinterpret_cast<RE::hkbClipGenerator*>(c.clipHandle);
					clipUsed = c.resolvedPath.empty() ? c.animationName : c.resolvedPath;
					break;
				}
			}
		}

		json results = json::array();
		for (const auto& condJson : params["conditions"]) {
			json one = { { "parsed", false }, { "result", false } };
			try {
				if (auto cond = CreateConditionFromJson(condJson)) {
					one["parsed"] = true;
					one["result"] = cond->Evaluate(refr, clipGen, nullptr);
				}
			} catch (const std::exception& e) {
				one["error"] = e.what();
			}
			results.push_back(std::move(one));
		}
		json out = { { "ok", true }, { "ref", std::format("0x{:X}", refr->GetFormID()) },
			{ "clipUsed", clipUsed }, { "results", std::move(results) } };
		s_result = out.dump(-1, ' ', false, json::error_handler_t::replace);
	} catch (const std::exception& e) {
		s_result = "{\"ok\":false,\"error\":\"exception\"}";
		logger::warn("[OAR-API] OAR_EvalConditionsV1 failed: {}", e.what());
	}
	return s_result.c_str();
}

extern "C" OAR_API const char* OAR_ReloadConfigsV1(const char*)
{
	RequestConfigReload();
	return "{\"ok\":true}";
}

// =============================================================================
// Test-tool exports: per-tick condition recording and raw actor state
// =============================================================================

namespace
{
	// Run-length encoded bool track, dumped as [[value, count], ...].
	struct RleTrack
	{
		std::vector<std::pair<bool, uint32_t>> runs;

		void Push(bool a_value, uint32_t a_count = 1)
		{
			if (a_count == 0) return;
			if (!runs.empty() && runs.back().first == a_value) {
				runs.back().second += a_count;
			} else {
				runs.emplace_back(a_value, a_count);
			}
		}

		nlohmann::json ToJson() const
		{
			auto arr = nlohmann::json::array();
			for (const auto& [value, count] : runs) {
				arr.push_back(nlohmann::json::array({ value, count }));
			}
			return arr;
		}
	};

	// One distinct clip seen on the recorded reference.
	struct ClipTimeline
	{
		std::string key;              // resolved path when known, else animation name, lowercased
		uint8_t perspective{ 0 };
		RleTrack active;
		RleTrack replaced;
		RleTrack oneShotSpent;         // any "oneShot" submod spent for this clip (see IsAnyOneShotSpentOnClip)
		std::string replacementPath;  // first non-empty seen
		std::string subMod;           // first non-empty seen
		uint32_t firstTick{ 0 };
		uint32_t lastTick{ 0 };
		float duration{ 0.0f };       // at first sight
		bool seen{ false };           // scratch, this tick
		bool seenReplaced{ false };   // scratch, this tick
		bool seenOneShotSpent{ false };  // scratch, this tick
		// Per-generator mode only: [tick, localTime, playbackSpeed] while active, at most kMaxTimes entries.
		static constexpr size_t kMaxTimes = 400;
		std::vector<std::array<float, 3>> times;
	};

	struct ConditionRecorder
	{
		static constexpr uint32_t kMaxFrames = 20000;
		static constexpr size_t kMaxClips = 64;

		bool recording{ false };
		uint32_t formID{ 0x14 };
		uint32_t framesWanted{ 0 };
		uint32_t framesDone{ 0 };
		uint32_t sampleEvery{ 5 };
		uint8_t perspective{ 0 };     // 0 = any, else OARClipPerspective
		bool hasClip{ false };
		bool clipAuto{ false };
		bool clipsTruncated{ false };
		bool perGenerator{ false };  // one timeline per clip generator instead of per animation
		std::string clipWant;
		std::string clipWantLeaf;
		std::string clipUsed;         // first clip that matched
		std::vector<std::unique_ptr<ICondition>> conditions;  // null = failed to parse
		std::vector<RleTrack> results;
		RleTrack clipActive;
		std::vector<float> sampleLocalTime;  // -1 when the clip was not active
		std::vector<float> sampleDuration;
		std::vector<ClipTimeline> clips;
		std::vector<OARClipQueryData> scratch;
		// Probes: raw values per tick, run-length encoded as text.
		struct ValueTrack
		{
			std::string name;
			int type{ 0 };  // 0 int, 1 bool, 2 float
			std::vector<std::pair<std::string, uint32_t>> runs;
			void Push(std::string a_value)
			{
				if (!runs.empty() && runs.back().first == a_value) ++runs.back().second;
				else runs.emplace_back(std::move(a_value), 1u);
			}
			nlohmann::json ToJson() const
			{
				auto arr = nlohmann::json::array();
				for (const auto& [value, count] : runs) arr.push_back(nlohmann::json::array({ value, count }));
				return arr;
			}
		};
		ValueTrack gunState;
		std::vector<ValueTrack> variables;
		std::vector<std::pair<uint32_t, std::string>> events;  // tick, name
		// Node probes: per tick, the node's position (3) and rotation (9, row
		// major) in the reference node's space, NaN when either node is missing.
		struct NodeTrack
		{
			std::string name;
			std::vector<float> data;
		};
		std::vector<NodeTrack> nodes;
		std::string nodeRef{ "Camera" };
	};

	std::mutex s_recorderMutex;
	ConditionRecorder s_recorder;
	// Lets the per-tick call return without taking the mutex when idle.
	std::atomic<bool> s_recorderActive{ false };

	uint32_t ParseRefParam(const nlohmann::json& a_params)
	{
		uint32_t formID = 0x14;
		if (a_params.is_object() && a_params.contains("ref")) {
			const auto& r = a_params["ref"];
			if (r.is_string()) formID = static_cast<uint32_t>(std::strtoul(r.get<std::string>().c_str(), nullptr, 0));
			else if (r.is_number_integer() || r.is_number_unsigned()) formID = r.get<uint32_t>();
		}
		return formID == 0 ? 0x14 : formID;
	}

	double Round3(float a_value)
	{
		return std::round(static_cast<double>(a_value) * 1000.0) / 1000.0;
	}

	const std::string& ClipKeySource(const OARClipQueryData& a_clip)
	{
		return a_clip.resolvedPath.empty() ? a_clip.animationName : a_clip.resolvedPath;
	}

	void RecorderTickLocked(ConditionRecorder& r)  // caller holds s_recorderMutex
	{
		const uint32_t tick = r.framesDone;
		auto* refr = ResolveQueryActor(r.formID);
		if (auto* probeActor = refr ? refr->As<RE::Actor>() : nullptr) {
			r.gunState.Push(std::to_string(static_cast<uint32_t>(probeActor->gunState)));
			for (auto& v : r.variables) {
				RE::BSFixedString varName(v.name.c_str());
				std::string text = "?";
				if (v.type == 1) { bool b = false; if (refr->GetGraphVariableImplBool(varName, b)) text = b ? "1" : "0"; }
				else if (v.type == 2) { float f = 0.f; if (refr->GetGraphVariableImplFloat(varName, f)) text = std::format("{:.2f}", f); }
				else { int32_t i = 0; if (refr->GetGraphVariableImplInt(varName, i)) text = std::to_string(i); }
				v.Push(std::move(text));
			}
		}

		if (!r.nodes.empty()) {
			RE::NiAVObject* root = refr ? refr->Get3D(true) : nullptr;
			RE::NiAVObject* refNode = root ? root->GetObjectByName(RE::BSFixedString(r.nodeRef.c_str())) : nullptr;
			for (auto& n : r.nodes) {
				RE::NiAVObject* o = root ? root->GetObjectByName(RE::BSFixedString(n.name.c_str())) : nullptr;
				if (!o || !refNode) {
					n.data.insert(n.data.end(), 12, std::numeric_limits<float>::quiet_NaN());
					continue;
				}
				const auto& rt = refNode->GetWorldTransform();
				const auto& ot = o->GetWorldTransform();
				const float d[3] = { ot.translate.x - rt.translate.x, ot.translate.y - rt.translate.y, ot.translate.z - rt.translate.z };
				for (int i = 0; i < 3; ++i) {
					float v = 0.f;
					for (int j = 0; j < 3; ++j) v += rt.rotate.entry[j][i] * d[j];
					n.data.push_back(v);
				}
				for (int i = 0; i < 3; ++i) {
					for (int k = 0; k < 3; ++k) {
						float v = 0.f;
						for (int j = 0; j < 3; ++j) v += rt.rotate.entry[j][i] * ot.rotate.entry[j][k];
						n.data.push_back(v);
					}
				}
			}
		}

		r.scratch.clear();
		if (refr) CollectActorClipQueryData(refr, r.scratch);

		for (auto& t : r.clips) {
			t.seen = false;
			t.seenReplaced = false;
			t.seenOneShotSpent = false;
		}

		const OARClipQueryData* matched = nullptr;
		for (const auto& c : r.scratch) {
			if (r.perspective != 0 && c.perspective != r.perspective) continue;

			if (r.hasClip && !matched) {
				const bool match = r.clipAuto ? !c.resolvedPath.empty()
					: (LeafLower(c.resolvedPath) == r.clipWantLeaf || LeafLower(c.animationName) == r.clipWantLeaf ||
						LeafLower(c.suffix) == r.clipWantLeaf);
				if (match) matched = &c;
			}

			const auto& baseName = ClipKeySource(c);
			if (baseName.empty()) continue;
			// Several generators can play the same animation at once (blend trees,
			// shared binding slots); per-generator mode keeps them apart.
			const std::string name = r.perGenerator
				? baseName + std::format("#{:X}", static_cast<uint64_t>(c.clipHandle) & 0xFFFFFFull)
				: baseName;
			ClipTimeline* timeline = nullptr;
			for (auto& t : r.clips) {
				if (_stricmp(t.key.c_str(), name.c_str()) == 0) {
					timeline = &t;
					break;
				}
			}
			if (!timeline) {
				if (r.clips.size() >= ConditionRecorder::kMaxClips) {
					r.clipsTruncated = true;
					continue;
				}
				auto& t = r.clips.emplace_back();
				t.key = name;
				std::transform(t.key.begin(), t.key.end(), t.key.begin(),
					[](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
				t.perspective = c.perspective;
				t.firstTick = tick;
				t.duration = c.duration;
				// Pad the ticks before first sight so every track has one entry per tick.
				t.active.Push(false, tick);
				t.replaced.Push(false, tick);
				t.oneShotSpent.Push(false, tick);
				timeline = &t;
			}
			timeline->seen = true;
			timeline->lastTick = tick;
			if (c.replacementKind != 0) timeline->seenReplaced = true;
			if (IsAnyOneShotSpentOnClip(c.clipHandle)) timeline->seenOneShotSpent = true;
			if (timeline->replacementPath.empty() && !c.replacementPath.empty()) timeline->replacementPath = c.replacementPath;
			if (timeline->subMod.empty() && !c.subModName.empty()) timeline->subMod = c.subModName;
			if (r.perGenerator && timeline->times.size() < ClipTimeline::kMaxTimes)
				timeline->times.push_back({ static_cast<float>(tick), c.localTime, c.playbackSpeed });
		}
		for (auto& t : r.clips) {
			t.active.Push(t.seen);
			t.replaced.Push(t.seenReplaced);
			t.oneShotSpent.Push(t.seenOneShotSpent);
		}

		RE::hkbClipGenerator* clipGen = nullptr;
		if (matched) {
			clipGen = reinterpret_cast<RE::hkbClipGenerator*>(matched->clipHandle);
			if (r.clipUsed.empty()) r.clipUsed = ClipKeySource(*matched);
		}
		if (r.hasClip) {
			r.clipActive.Push(matched != nullptr);
			if (r.sampleEvery != 0 && tick % r.sampleEvery == 0) {
				r.sampleLocalTime.push_back(matched ? matched->localTime : -1.0f);
				r.sampleDuration.push_back(matched ? matched->duration : -1.0f);
			}
		}

		// A named clip that is not active this tick records false.
		const bool canEvaluate = refr && (!r.hasClip || matched);
		for (size_t i = 0; i < r.conditions.size(); ++i) {
			bool value = false;
			if (canEvaluate && r.conditions[i]) {
				try {
					value = r.conditions[i]->Evaluate(refr, clipGen, nullptr);
				} catch (const std::exception&) {
					value = false;
				}
			}
			r.results[i].Push(value);
		}

		if (++r.framesDone >= r.framesWanted) {
			r.recording = false;
			s_recorderActive.store(false, std::memory_order_relaxed);
		}
	}

	nlohmann::json RecorderToJson(const ConditionRecorder& r)
	{
		using json = nlohmann::json;
		static constexpr const char* kPerspective[] = { "unknown", "first", "third" };

		json results = json::array();
		for (size_t i = 0; i < r.conditions.size(); ++i) {
			results.push_back({ { "parsed", r.conditions[i] != nullptr }, { "runs", r.results[i].ToJson() } });
		}

		json localTimes = json::array();
		json durations = json::array();
		for (const float v : r.sampleLocalTime) localTimes.push_back(Round3(v));
		for (const float v : r.sampleDuration) durations.push_back(Round3(v));

		json clips = json::array();
		for (const auto& t : r.clips) {
			clips.push_back({
				{ "key", t.key },
				{ "perspective", kPerspective[t.perspective < 3 ? t.perspective : 0] },
				{ "active", t.active.ToJson() },
				{ "replaced", t.replaced.ToJson() },
				{ "oneShotSpent", t.oneShotSpent.ToJson() },
				{ "replacementPath", t.replacementPath },
				{ "subMod", t.subMod },
				{ "firstTick", t.firstTick },
				{ "lastTick", t.lastTick },
				{ "duration", Round3(t.duration) },
				{ "times", [&] {
					json a = json::array();
					for (const auto& v : t.times) a.push_back(json::array({ static_cast<int>(v[0]), Round3(v[1]), Round3(v[2]) }));
					return a;
				}() },
			});
		}

		json out = {
			{ "ok", true },
			{ "recording", r.recording },
			{ "frames", r.framesDone },
			{ "framesRequested", r.framesWanted },
			{ "ref", std::format("0x{:X}", r.formID) },
			{ "clip", r.hasClip ? json(r.clipWant) : json(nullptr) },
			{ "clipUsed", r.clipUsed },
			{ "perspective", r.perspective == 0 ? json(nullptr) : json(kPerspective[r.perspective < 3 ? r.perspective : 0]) },
			{ "results", std::move(results) },
			{ "clipActive", r.clipActive.ToJson() },
			{ "samples", { { "every", r.sampleEvery }, { "localTime", std::move(localTimes) }, { "duration", std::move(durations) } } },
			{ "clips", std::move(clips) },
			{ "clipsTruncated", r.clipsTruncated },
		};
		{
			json vars = json::object();
			for (const auto& v : r.variables) vars[v.name] = v.ToJson();
			json evts = json::array();
			for (const auto& [t, n] : r.events) evts.push_back(json::array({ t, n }));
			out["gunState"] = r.gunState.ToJson();
			out["variables"] = std::move(vars);
			out["events"] = std::move(evts);
			if (!r.nodes.empty()) {
				json nodes = json::object();
				for (const auto& n : r.nodes) {
					json arr = json::array();
					for (float f : n.data) arr.push_back(std::isfinite(f) ? std::round(f * 10000.f) / 10000.f : 0.f);
					nodes[n.name] = std::move(arr);
				}
				out["nodes"] = std::move(nodes);
				out["nodeRef"] = r.nodeRef;
			}
		}
		return out;
	}
}

namespace OARTestExports
{
	void NoteAnimEvent(const char* a_prefix, const char* a_name)
	{
		if (!a_name || !s_recorderActive.load(std::memory_order_relaxed)) return;
		std::lock_guard lock(s_recorderMutex);
		if (!s_recorder.recording || s_recorder.events.size() >= 600) return;
		s_recorder.events.emplace_back(s_recorder.framesDone, std::string(a_prefix ? a_prefix : "") + a_name);
	}

	void TickConditionRecorder()
	{
		if (!s_recorderActive.load(std::memory_order_relaxed)) return;
		std::lock_guard lock(s_recorderMutex);
		if (!s_recorder.recording) return;
		try {
			RecorderTickLocked(s_recorder);
		} catch (const std::exception& e) {
			// Stop instead of failing every tick.
			s_recorder.recording = false;
			s_recorderActive.store(false, std::memory_order_relaxed);
			logger::warn("[OAR-API] condition recording stopped: {}", e.what());
		}
	}
}

extern "C" OAR_API const char* OAR_RecordConditionsV1(const char* a_paramsJson)
{
	using json = nlohmann::json;
	static std::string s_result;
	try {
		const auto params = json::parse(a_paramsJson ? a_paramsJson : "{}", nullptr, false);
		if (!params.is_object()) {
			s_result = "{\"ok\":false,\"error\":\"params must be a JSON object\"}";
			return s_result.c_str();
		}

		std::lock_guard lock(s_recorderMutex);
		auto& r = s_recorder;

		if (params.value("stop", false)) {
			r.recording = false;
			s_recorderActive.store(false, std::memory_order_relaxed);
		}
		if (params.value("fetch", false) || params.value("stop", false)) {
			s_result = RecorderToJson(r).dump(-1, ' ', false, json::error_handler_t::replace);
			return s_result.c_str();
		}

		if (!params.contains("conditions") || !params["conditions"].is_array()) {
			s_result = "{\"ok\":false,\"error\":\"params need a conditions array, or fetch, or stop\"}";
			return s_result.c_str();
		}
		if (r.recording) {
			s_result = "{\"ok\":false,\"error\":\"a recording is already running\"}";
			return s_result.c_str();
		}

		r = ConditionRecorder{};
		r.formID = ParseRefParam(params);
		{
			const auto frames = params.value("frames", 600);
			r.framesWanted = static_cast<uint32_t>(std::clamp(frames, 1, static_cast<int>(ConditionRecorder::kMaxFrames)));
			const auto every = params.value("sampleEvery", 5);
			r.sampleEvery = static_cast<uint32_t>(std::clamp(every, 1, static_cast<int>(ConditionRecorder::kMaxFrames)));
			r.perGenerator = params.value("perGenerator", false);
			if (params.contains("nodes") && params["nodes"].is_array()) {
				for (const auto& v : params["nodes"]) {
					if (!v.is_string() || r.nodes.size() >= 8) continue;
					r.nodes.push_back({ v.get<std::string>(), {} });
				}
				if (params.contains("nodeRef") && params["nodeRef"].is_string()) r.nodeRef = params["nodeRef"].get<std::string>();
			}
			if (params.contains("variables") && params["variables"].is_array()) {
				for (const auto& v : params["variables"]) {
					if (!v.is_object() || !v.contains("name") || r.variables.size() >= 32) continue;
					ConditionRecorder::ValueTrack t;
					t.name = v["name"].get<std::string>();
					const auto type = v.value("type", std::string("int"));
					t.type = type == "bool" ? 1 : (type == "float" ? 2 : 0);
					r.variables.push_back(std::move(t));
				}
			}
		}
		if (params.contains("clip") && params["clip"].is_string()) {
			r.clipWant = params["clip"].get<std::string>();
			r.hasClip = !r.clipWant.empty();
			r.clipAuto = r.clipWant == "auto";
			r.clipWantLeaf = LeafLower(r.clipWant);
		}
		if (params.contains("perspective") && params["perspective"].is_string()) {
			const auto p = params["perspective"].get<std::string>();
			if (p == "first") r.perspective = static_cast<uint8_t>(OARClipPerspective::kFirstPerson);
			else if (p == "third") r.perspective = static_cast<uint8_t>(OARClipPerspective::kThirdPerson);
		}

		json parsed = json::array();
		for (const auto& condJson : params["conditions"]) {
			std::unique_ptr<ICondition> cond;
			try {
				cond = CreateConditionFromJson(condJson);
			} catch (const std::exception&) {
				cond.reset();
			}
			parsed.push_back(cond != nullptr);
			r.conditions.push_back(std::move(cond));
		}
		r.results.resize(r.conditions.size());
		r.scratch.reserve(64);
		r.recording = true;
		s_recorderActive.store(true, std::memory_order_relaxed);

		json out = { { "ok", true }, { "recording", true }, { "frames", r.framesWanted },
			{ "ref", std::format("0x{:X}", r.formID) }, { "parsed", std::move(parsed) } };
		s_result = out.dump(-1, ' ', false, json::error_handler_t::replace);
	} catch (const std::exception& e) {
		s_result = "{\"ok\":false,\"error\":\"exception\"}";
		logger::warn("[OAR-API] OAR_RecordConditionsV1 failed: {}", e.what());
	}
	return s_result.c_str();
}

extern "C" OAR_API const char* OAR_ActorStateV1(const char* a_paramsJson)
{
	using json = nlohmann::json;
	static std::string s_result;
	try {
		const auto params = json::parse(a_paramsJson ? a_paramsJson : "{}", nullptr, false);
		auto* refr = ResolveQueryActor(ParseRefParam(params));
		auto* actor = refr ? refr->As<RE::Actor>() : nullptr;
		if (!actor) {
			s_result = "{\"ok\":false,\"error\":\"reference not found or not an actor\"}";
			return s_result.c_str();
		}

		// ActorState bitfields, raw.
		json state = {
			{ "moveMode", static_cast<uint32_t>(actor->moveMode) },
			{ "flyState", static_cast<uint32_t>(actor->flyState) },
			{ "lifeState", static_cast<uint32_t>(actor->lifeState) },
			{ "knockState", static_cast<uint32_t>(actor->knockState) },
			{ "meleeAttackState", static_cast<uint32_t>(actor->meleeAttackState) },
			{ "talkingToPlayer", static_cast<uint32_t>(actor->talkingToPlayer) },
			{ "forceRun", static_cast<uint32_t>(actor->forceRun) },
			{ "forceSneak", static_cast<uint32_t>(actor->forceSneak) },
			{ "headTracking", static_cast<uint32_t>(actor->headTracking) },
			{ "reanimating", static_cast<uint32_t>(actor->reanimating) },
			{ "weaponState", static_cast<uint32_t>(actor->weaponState) },
			{ "wantBlocking", static_cast<uint32_t>(actor->wantBlocking) },
			{ "flightBlocked", static_cast<uint32_t>(actor->flightBlocked) },
			{ "recoil", static_cast<uint32_t>(actor->recoil) },
			{ "allowFlying", static_cast<uint32_t>(actor->allowFlying) },
			{ "staggered", static_cast<uint32_t>(actor->staggered) },
			{ "inWrongProcessLevel", static_cast<uint32_t>(actor->inWrongProcessLevel) },
			{ "stance", static_cast<uint32_t>(actor->stance) },
			{ "gunState", static_cast<uint32_t>(actor->gunState) },
			{ "interactingState", static_cast<uint32_t>(actor->interactingState) },
			{ "headTrackRotation", static_cast<uint32_t>(actor->headTrackRotation) },
			{ "inSyncAnim", static_cast<uint32_t>(actor->inSyncAnim) },
		};
		state["moveModeHex"] = std::format("0x{:X}", static_cast<uint32_t>(actor->moveMode));

		uint32_t boolFlags = 0;
		std::memcpy(&boolFlags, &actor->boolFlags, sizeof(boolFlags));
		json flags = {
			{ "niFlags", std::format("0x{:08X}", actor->niFlags.flags) },
			{ "boolFlags", std::format("0x{:08X}", boolFlags) },
			{ "moreFlags", std::format("0x{:08X}", actor->moreFlags) },
			{ "teammateFlag", ConditionProbes::HasTeammateFlag(actor) },
			{ "guardFlag", ConditionProbes::HasGuardFlag(actor) },
			{ "currentCompanion", ConditionProbes::IsCurrentCompanion(actor) },
		};

		json queries = {
			{ "isSneaking", actor->IsSneaking() },
			{ "isJumping", actor->IsJumping() },
			{ "isSwimming", actor->IsSwimming() },
			{ "weaponDrawn", actor->GetWeaponMagicDrawn() },
			{ "sprinting", actor->DoGetSprinting() },
			{ "characterState", static_cast<int32_t>(actor->DoGetCharacterState()) },
		};
		if (auto* player = actor->As<RE::PlayerCharacter>()) {
			queries["sprintToggled"] = static_cast<bool>(player->sprintToggled);
		}

		json movement = {
			{ "movementSpeed", actor->DoGetMovementSpeed() },
			{ "animationSpeed", actor->DoGetAnimationSpeed() },
			{ "currentSpeed", actor->DoGetCurrentSpeed() },
		};
		{
			RE::Movement::MaxSpeeds speeds{};
			if (actor->DoGetCurrentMaxSpeeds(speeds)) {
				json rows = json::array();
				for (const auto& row : speeds.speeds) {
					rows.push_back(json::array({ row[0], row[1], row[2], row[3] }));
				}
				movement["maxSpeeds"] = std::move(rows);
			}
			float walk = 0.0f, run = 0.0f, threshold = 0.0f;
			if (ConditionProbes::GetWalkRunSpeeds(actor, walk, run)) {
				movement["walkSpeed"] = walk;
				movement["runSpeed"] = run;
			}
			if (ConditionProbes::GetRunThreshold(actor, threshold)) {
				movement["runThreshold"] = threshold;
			}
		}
		if (actor->currentProcess && actor->currentProcess->middleHigh) {
			movement["desiredSpeed"] = actor->currentProcess->middleHigh->desiredSpeed;
		}

		json fall = { { "fallDistance", ConditionProbes::GetFallDistance(actor) }, { "actorZ", actor->data.location.z } };
		if (actor->currentProcess && actor->currentProcess->middleHigh) {
			if (auto* controller = actor->currentProcess->middleHigh->charController.get()) {
				fall["controllerState"] = static_cast<int32_t>(controller->context.m_currentState);
				fall["controllerPreviousState"] = static_cast<int32_t>(controller->context.m_previousState);
				fall["fallStartHeight"] = controller->fallStartHeight;
				fall["fallTime"] = controller->fallTime;
				fall["jumpHeight"] = controller->jumpHeight;
				fall["center"] = controller->center;
				fall["controllerFlags"] = std::format("0x{:08X}", controller->flags);
			}
		}

		json out = { { "ok", true }, { "ref", std::format("0x{:X}", actor->GetFormID()) },
			{ "actorState", std::move(state) }, { "flags", std::move(flags) }, { "queries", std::move(queries) },
			{ "movement", std::move(movement) }, { "fall", std::move(fall) } };
		// A NaN speed (unloaded actor) dumps as null.
		s_result = out.dump(-1, ' ', false, json::error_handler_t::replace);
	} catch (const std::exception& e) {
		s_result = "{\"ok\":false,\"error\":\"exception\"}";
		logger::warn("[OAR-API] OAR_ActorStateV1 failed: {}", e.what());
	}
	return s_result.c_str();
}
