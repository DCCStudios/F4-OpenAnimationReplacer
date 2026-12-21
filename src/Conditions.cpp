#include "Conditions.h"
#include "Utils.h"
#include "Hooks.h"
#include "OpenAnimationReplacer.h"
#include <imgui.h>
#include <numbers>
#include "UI/Localization.h"
#include "UI/UIFormPicker.h"
#include "RE_Additions.h"

// ===== FormComponent =====

void FormComponent::Initialize(const nlohmann::json& a_json)
{
	if (a_json.contains("Form")) {
		auto& formJson = a_json["Form"];
		if (formJson.contains("pluginName")) pluginName = formJson["pluginName"].get<std::string>();
		if (formJson.contains("formID")) {
			auto& fid = formJson["formID"];
			if (fid.is_string()) {
				localFormID = std::stoul(fid.get<std::string>(), nullptr, 16);
			} else {
				localFormID = fid.get<uint32_t>();
			}
		}
	}
}

void FormComponent::Serialize(nlohmann::json& a_json) const
{
	auto& formJson = a_json["Form"];
	formJson["pluginName"] = pluginName;
	formJson["formID"] = std::format("0x{:X}", localFormID);
}

void FormComponent::ResolveForm()
{
	cachedForm = Utils::LookupForm(localFormID, pluginName);
	if (!cachedForm) {
		logger::warn("[OAR] Failed to resolve form 0x{:X} from '{}'", localFormID, pluginName);
	}
}

std::string FormComponent::GetDisplayString() const
{
	if (cachedForm) {
		if (auto* fullName = dynamic_cast<RE::TESFullName*>(cachedForm)) {
			const char* name = fullName->GetFullName();
			if (name && name[0])
				return std::format("{} [{}:0x{:X}]", name, pluginName, localFormID);
		}
		return std::format("{}:0x{:X}", pluginName, localFormID);
	}
	if (localFormID != 0 || !pluginName.empty())
		return std::format("{}:0x{:X}", pluginName, localFormID);
	return "(none)";
}

void FormComponent::DrawEditWidgets(const char* a_label, bool& a_dirty, RE::ENUM_FORM_ID a_formTypeHint)
{
	if (UIFormPicker::DrawFormPicker(a_label, pluginName, localFormID, a_formTypeHint, a_dirty)) {
		ResolveForm();
	}
	ImGui::SameLine();
	const auto resolveLabel = std::format("Resolve##{}", a_label);
	if (ImGui::SmallButton(UICommon::T(resolveLabel.c_str()))) {
		ResolveForm();
	}
}

void FormComponent::DrawEditWidgets(const char* a_label, bool& a_dirty, const std::vector<RE::ENUM_FORM_ID>& a_formTypeHints)
{
	if (UIFormPicker::DrawFormPicker(a_label, pluginName, localFormID, a_formTypeHints, a_dirty)) {
		ResolveForm();
	}
	ImGui::SameLine();
	const auto resolveLabel = std::format("Resolve##{}", a_label);
	if (ImGui::SmallButton(UICommon::T(resolveLabel.c_str()))) {
		ResolveForm();
	}
}

// ===== NumericComponent =====

float NumericComponent::GetValue(RE::TESObjectREFR* a_refr) const
{
	switch (type) {
	case ValueType::kStatic:
		return staticValue;
	case ValueType::kGlobalVariable:
		if (formComponent.cachedForm) {
			if (auto* glob = formComponent.cachedForm->As<RE::TESGlobal>()) {
				return glob->value;
			}
		}
		return 0.0f;
	case ValueType::kActorValue:
		// Resolved per call: the struct has no cache slot, and DLL-created
		// ActorValues can register after config parse.
		if (a_refr && !actorValueName.empty()) {
			if (auto* actor = a_refr->As<RE::Actor>()) {
				if (auto* avInfo = RE::TESForm::GetFormByEditorID<RE::ActorValueInfo>(actorValueName)) {
					return actor->GetActorValue(*avInfo);
				}
			}
		}
		return 0.0f;
	default:
		return 0.0f;
	}
}

void NumericComponent::Initialize(const nlohmann::json& a_json)
{
	if (a_json.contains("type")) {
		std::string typeStr = a_json["type"].get<std::string>();
		if (typeStr == "GlobalVariable") {
			type = ValueType::kGlobalVariable;
			formComponent.Initialize(a_json);
			formComponent.ResolveForm();
		} else if (typeStr == "ActorValue") {
			type = ValueType::kActorValue;
			if (a_json.contains("actorValue")) actorValueName = a_json["actorValue"].get<std::string>();
		} else {
			type = ValueType::kStatic;
		}
	}
	if (a_json.contains("value")) staticValue = a_json["value"].get<float>();
}

void NumericComponent::Serialize(nlohmann::json& a_json) const
{
	switch (type) {
	case ValueType::kStatic:
		a_json["type"] = "Static";
		a_json["value"] = staticValue;
		break;
	case ValueType::kGlobalVariable:
		a_json["type"] = "GlobalVariable";
		formComponent.Serialize(a_json);
		break;
	case ValueType::kActorValue:
		a_json["type"] = "ActorValue";
		a_json["actorValue"] = actorValueName;
		break;
	}
}

// ===== Concrete Conditions =====

bool IsFormCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !form.cachedForm) return false;
	return a_refr->GetFormID() == form.cachedForm->GetFormID();
}

void IsFormCondition::InitializeImpl(const nlohmann::json& a_json)
{
	form.Initialize(a_json);
	form.ResolveForm();
}

void IsFormCondition::SerializeImpl(nlohmann::json& a_json) const { form.Serialize(a_json); }

bool IsActorBaseCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !form.cachedForm) return false;
	auto* base = a_refr->data.objectReference;
	return base && base->GetFormID() == form.cachedForm->GetFormID();
}

void IsActorBaseCondition::InitializeImpl(const nlohmann::json& a_json)
{
	form.Initialize(a_json);
	form.ResolveForm();
}

void IsActorBaseCondition::SerializeImpl(nlohmann::json& a_json) const { form.Serialize(a_json); }

bool IsRaceCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !form.cachedForm) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor || !actor->race) return false;
	return actor->race->GetFormID() == form.cachedForm->GetFormID();
}

void IsRaceCondition::InitializeImpl(const nlohmann::json& a_json)
{
	form.Initialize(a_json);
	form.ResolveForm();
}

void IsRaceCondition::SerializeImpl(nlohmann::json& a_json) const { form.Serialize(a_json); }

bool IsFemaleCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* base = a_refr->data.objectReference;
	if (!base || base->GetFormType() != RE::ENUM_FORM_ID::kNPC_) return false;
	// TESActorBaseData inherits at known offset within TESNPC.
	// The female flag is bit 0 of actorBaseFlags (first field of ACTOR_BASE_DATA struct).
	// TESNPC layout in FO4: TESForm(0x20) + several components.
	// TESActorBaseData starts after TESForm+TESFullName+... The flags are accessible via
	// the TESActorBaseData virtual GetIsGhost() pattern. Instead, use actorData offset.
	// In CommonLibF4's TESActorBaseData: actorData.actorBaseFlags at the struct start.
	// Access via BGSKeywordForm/component offset - safer to use raw byte access.
	// Known working pattern: TESNPC + 0x190 is approximately where actorData.actorBaseFlags lives
	// But this is fragile. Use the NPCF keyword approach instead:
	// Most reliable: check if the actor has the NPCF keyword or graph variable
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	// Use graph variable approach: bIsFemale
	bool isFemale = false;
	static const RE::BSFixedString kVarName("bIsFemale");
	actor->GetGraphVariableImplBool(kVarName, isFemale);
	return isFemale;
}

bool IsWeaponDrawnCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	return actor->GetWeaponMagicDrawn();
}

bool IsInCombatCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	return actor->IsInCombat();
}

// Milliseconds since the player was last seen sprinting by the per-frame
// tracker, or -1 when never. Defined next to the tracker below.
static int64_t MsSincePlayerSprint();

bool IsSprintingCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* player = a_refr->As<RE::PlayerCharacter>();
	if (player) {
		// The engine's own sprint query. PlayerCharacter::sprintToggled is the
		// toggle request, not the state: in the 2026-12-13 recording it was true
		// for 14 frames at sprint start, false for the 225 frames of sprinting
		// that followed, and true again for 40 frames as the sprint ended.
		if (player->DoGetSprinting()) return true;
		// Grace window, same idea as IsADS: the clip a sprint-end transition
		// replaces starts on the frame the sprint state has already dropped.
		if (graceMs > 0) {
			const int64_t since = MsSincePlayerSprint();
			if (since >= 0 && since <= graceMs) return true;
		}
		return false;
	}
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	return (actor->moveMode & 0x100) != 0;
}

bool IsFirstPersonCondition::EvaluateImpl(RE::TESObjectREFR*, RE::hkbClipGenerator* a_clipGen, const SubMod*) const
{
	return GetPlayingClipPerspective(a_clipGen) == OARClipPerspective::kFirstPerson;
}

bool IsThirdPersonCondition::EvaluateImpl(RE::TESObjectREFR*, RE::hkbClipGenerator* a_clipGen, const SubMod*) const
{
	return GetPlayingClipPerspective(a_clipGen) == OARClipPerspective::kThirdPerson;
}

bool IsInAirCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	return actor->flyState != 0 || actor->IsJumping();
}

// DLL-created keywords (F4Parkour's GetOrCreateKeyword and the like) can
// register AFTER OAR parsed its configs: F4SE plugin init order is load-order
// dependent, so the same setup resolves on one machine and not another
// (field report 2026-09-01). A parse-time null therefore must not be final —
// re-resolve lazily on evaluation until the keyword exists. Once resolved the
// cache is permanent and this is a null check; while unresolved it is one hash
// lookup per evaluation. The racy write is benign: every thread writes the
// same pointer.
static RE::BGSKeyword* LateResolveKeyword(std::atomic<RE::BGSKeyword*>& a_cached,
	const std::string& a_editorID, const char* a_condName)
{
	RE::BGSKeyword* kw = a_cached.load(std::memory_order_relaxed);
	if (kw || a_editorID.empty()) return kw;
	kw = RE::TESForm::GetFormByEditorID<RE::BGSKeyword>(a_editorID);
	if (kw) {
		a_cached.store(kw, std::memory_order_relaxed);
		logger::info("[OAR] {}: late-resolved keyword '{}' (0x{:08X}) — it registered after config parse (DLL-created)",
			a_condName, a_editorID, kw->GetFormID());
	}
	return kw;
}

bool HasKeywordCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !LateResolveKeyword(cachedKeyword, editorID, "HasKeyword")) return false;
	return a_refr->HasKeyword(cachedKeyword, nullptr);
}

void HasKeywordCondition::DrawEditWidgets(bool& a_dirty)
{
	if (UIFormPicker::DrawKeywordPicker("HasKeyword", editorID, a_dirty)) {
		if (!editorID.empty()) {
			cachedKeyword = RE::TESForm::GetFormByEditorID<RE::BGSKeyword>(editorID);
		}
	}
	ImGui::SameLine();
	if (ImGui::SmallButton(UICommon::T("Resolve##kw"))) {
		if (!editorID.empty()) {
			cachedKeyword = RE::TESForm::GetFormByEditorID<RE::BGSKeyword>(editorID);
		}
	}
	if (auto* kwOk = cachedKeyword.load()) {
		ImGui::SameLine();
		ImGui::TextColored(ImVec4(0.4f, 0.8f, 0.4f, 1.0f), UICommon::T("OK (0x%X)"), kwOk->GetFormID());
	}
}

void HasKeywordCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("editorID")) {
		editorID = a_json["editorID"].get<std::string>();
		cachedKeyword = RE::TESForm::GetFormByEditorID<RE::BGSKeyword>(editorID);
		if (!cachedKeyword) {
			logger::warn("[OAR] Failed to resolve keyword by editorID '{}'", editorID);
		}
	} else {
		keywordForm.Initialize(a_json);
		keywordForm.ResolveForm();
		cachedKeyword = keywordForm.cachedForm ? keywordForm.cachedForm->As<RE::BGSKeyword>() : nullptr;
	}
}

void HasKeywordCondition::SerializeImpl(nlohmann::json& a_json) const
{
	if (!editorID.empty()) {
		a_json["editorID"] = editorID;
	} else {
		keywordForm.Serialize(a_json);
	}
}

bool IsInFactionCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !form.cachedForm) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	auto* faction = form.cachedForm->As<RE::TESFaction>();
	if (!faction) return false;
	return actor->IsInFaction(faction);
}

void IsInFactionCondition::InitializeImpl(const nlohmann::json& a_json)
{
	form.Initialize(a_json);
	form.ResolveForm();
}

void IsInFactionCondition::SerializeImpl(nlohmann::json& a_json) const { form.Serialize(a_json); }

bool RandomCondition::EvaluateImpl(RE::TESObjectREFR*, RE::hkbClipGenerator*, const SubMod*) const
{
	static thread_local std::mt19937 rng(std::random_device{}());
	std::uniform_real_distribution<float> dist(0.0f, 1.0f);
	return dist(rng) < threshold;
}

void RandomCondition::DrawEditWidgets(bool& a_dirty)
{
	ImGui::SetNextItemWidth(150);
	if (ImGui::SliderFloat(UICommon::T("Threshold##rand"), &threshold, 0.0f, 1.0f, "%.2f")) {
		a_dirty = true;
	}
}

void RandomCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("threshold")) threshold = a_json["threshold"].get<float>();
}

void RandomCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["threshold"] = threshold;
}

bool LevelCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	// Try graph variable iLevel first
	int32_t intLevel = 0;
	static const RE::BSFixedString kLevelVar("iLevel");
	if (actor->GetGraphVariableImplInt(kLevelVar, intLevel) && intLevel > 0) {
		return CompareValues(static_cast<float>(intLevel), comparison, numericValue.GetValue(a_refr));
	}
	// Fallback: the engine's own level query. It handles the player and
	// PC-level-mult NPCs, whose base record stores a multiplier, not a level.
	const auto level = actor->GetLevel();
	if (level > 0) {
		return CompareValues(static_cast<float>(level), comparison, numericValue.GetValue(a_refr));
	}
	return false;
}

void LevelCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void LevelCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

bool ORCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator* a_clipGen, const SubMod* a_sub) const
{
	return childConditions.EvaluateAny(a_refr, a_clipGen, a_sub);
}

void ORCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("conditions") && a_json["conditions"].is_array()) {
		for (const auto& condJson : a_json["conditions"]) {
			if (auto cond = CreateConditionFromJson(condJson)) {
				childConditions.AddCondition(std::move(cond));
			}
		}
	}
}

void ORCondition::SerializeImpl(nlohmann::json& a_json) const
{
	auto& arr = a_json["conditions"];
	arr = nlohmann::json::array();
	for (const auto& cond : childConditions.GetConditions()) {
		nlohmann::json condJson;
		cond->Serialize(condJson);
		arr.push_back(condJson);
	}
}

bool ANDCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator* a_clipGen, const SubMod* a_sub) const
{
	return childConditions.EvaluateAll(a_refr, a_clipGen, a_sub);
}

void ANDCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("conditions") && a_json["conditions"].is_array()) {
		for (const auto& condJson : a_json["conditions"]) {
			if (auto cond = CreateConditionFromJson(condJson)) {
				childConditions.AddCondition(std::move(cond));
			}
		}
	}
}

void ANDCondition::SerializeImpl(nlohmann::json& a_json) const
{
	auto& arr = a_json["conditions"];
	arr = nlohmann::json::array();
	for (const auto& cond : childConditions.GetConditions()) {
		nlohmann::json condJson;
		cond->Serialize(condJson);
		arr.push_back(condJson);
	}
}

// ===== Expanded conditions =====

namespace
{
	struct VanillaWeaponType
	{
		std::uint32_t formID;
		std::string_view editorID;
	};

	constexpr VanillaWeaponType kVanillaWeaponTypes[] = {
		{ 0x0016968B, "WeaponTypeAlienBlaster" },
		{ 0x00226455, "WeaponTypeAssaultRifle" },
		{ 0x0004A0A2, "WeaponTypeAutomatic" },
		{ 0x00092A86, "WeaponTypeBallistic" },
		{ 0x0021968A, "WeaponTypeBottlecapMine" },
		{ 0x00225766, "WeaponTypeBroadsider" },
		{ 0x0021968B, "WeaponTypeCryoGrenade" },
		{ 0x0022575F, "WeaponTypeCryolater" },
		{ 0x00219686, "WeaponTypeCryoMine" },
		{ 0x0004C922, "WeaponTypeExplosive" },
		{ 0x0022575C, "WeaponTypeFatman" },
		{ 0x00225760, "WeaponTypeFlamer" },
		{ 0x00225761, "WeaponTypeFlareGun" },
		{ 0x00225762, "WeaponTypeGammaGun" },
		{ 0x0022575E, "WeaponTypeGatlingLaser" },
		{ 0x00226456, "WeaponTypeGaussRifle" },
		{ 0x0010C415, "WeaponTypeGrenade" },
		{ 0x00226453, "WeaponTypeHandToHand" },
		{ 0x0004A0A3, "WeaponTypeHeavyGun" },
		{ 0x00225763, "WeaponTypeJunkJet" },
		{ 0x00092A84, "WeaponTypeLaser" },
		{ 0x00226452, "WeaponTypeLaserMusket" },
		{ 0x0004A0A4, "WeaponTypeMelee1H" },
		{ 0x0004A0A5, "WeaponTypeMelee2H" },
		{ 0x0010C414, "WeaponTypeMine" },
		{ 0x0022575D, "WeaponTypeMinigun" },
		{ 0x0022575B, "WeaponTypeMissileLauncher" },
		{ 0x0021A29F, "WeaponTypeMolotov" },
		{ 0x0021968C, "WeaponTypeNukaGrenade" },
		{ 0x00219688, "WeaponTypeNukaMine" },
		{ 0x0004A0A0, "WeaponTypePistol" },
		{ 0x00092A85, "WeaponTypePlasma" },
		{ 0x0021968D, "WeaponTypePlasmaGrenade" },
		{ 0x00219689, "WeaponTypePlasmaMine" },
		{ 0x00249FD5, "WeaponTypePossiblyVerySmallClipSize" },
		{ 0x0021968E, "WeaponTypePulseGrenade" },
		{ 0x00219687, "WeaponTypePulseMine" },
		{ 0x00225764, "WeaponTypeRailwayRifle" },
		{ 0x0004A0A1, "WeaponTypeRifle" },
		{ 0x00225767, "WeaponTypeRipper" },
		{ 0x00225768, "WeaponTypeShishkebab" },
		{ 0x00226454, "WeaponTypeShotgun" },
		{ 0x001E325D, "WeaponTypeSniper" },
		{ 0x00225765, "WeaponTypeSyringer" },
		{ 0x0004A0A6, "WeaponTypeThrown" },
		{ 0x0005240E, "WeaponTypeUnarmed" }
	};

	std::int32_t FindVanillaWeaponType(std::string_view a_editorID)
	{
		for (std::size_t i = 0; i < std::size(kVanillaWeaponTypes); ++i) {
			if (kVanillaWeaponTypes[i].editorID == a_editorID) {
				return static_cast<std::int32_t>(i);
			}
		}
		return -1;
	}

	std::int32_t FindVanillaWeaponType(std::uint32_t a_formID)
	{
		for (std::size_t i = 0; i < std::size(kVanillaWeaponTypes); ++i) {
			if (kVanillaWeaponTypes[i].formID == a_formID) {
				return static_cast<std::int32_t>(i);
			}
		}
		return -1;
	}
}

bool IsEquippedTypeCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !cachedKeyword) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor || !actor->currentProcess || !actor->currentProcess->middleHigh) return false;
	auto* mh = actor->currentProcess->middleHigh;
	RE::BSAutoLock lock{ mh->equippedItemsLock };
	for (auto& eq : mh->equippedItems) {
		auto* obj = eq.item.object;
		if (!obj || obj->GetFormType() != RE::ENUM_FORM_ID::kWEAP) continue;
		auto* weap = static_cast<RE::TESObjectWEAP*>(obj);
		auto* idata = eq.item.instanceData ? eq.item.instanceData.get() : nullptr;
		if (weap->HasKeyword(cachedKeyword, idata)) return true;
		if (idata) {
			auto* kwForm = idata->GetKeywordData();
			if (kwForm && kwForm->HasKeyword(cachedKeyword, nullptr)) return true;
		}
	}
	return false;
}

void IsEquippedTypeCondition::InitializeImpl(const nlohmann::json& a_json)
{
	weaponKeywordForm.Initialize(a_json);
	weaponKeywordForm.ResolveForm();
	cachedKeyword = weaponKeywordForm.cachedForm ? weaponKeywordForm.cachedForm->As<RE::BGSKeyword>() : nullptr;
}

void IsEquippedTypeCondition::SerializeImpl(nlohmann::json& a_json) const
{
	weaponKeywordForm.Serialize(a_json);
}

std::string IsWeaponTypeCondition::GetParameterString() const
{
	if (selectedWeaponType >= 0 && static_cast<std::size_t>(selectedWeaponType) < std::size(kVanillaWeaponTypes)) {
		return std::string(kVanillaWeaponTypes[selectedWeaponType].editorID);
	}
	return "(none)";
}

void IsWeaponTypeCondition::DrawEditWidgets(bool& a_dirty)
{
	const auto validSelection = selectedWeaponType >= 0 && static_cast<std::size_t>(selectedWeaponType) < std::size(kVanillaWeaponTypes);
	const char* preview = validSelection ? kVanillaWeaponTypes[selectedWeaponType].editorID.data() : "Select weapon type...";
	if (ImGui::BeginCombo(UICommon::T("Weapon Type"), UICommon::T(preview))) {
		for (std::size_t i = 0; i < std::size(kVanillaWeaponTypes); ++i) {
			const auto selected = selectedWeaponType == static_cast<std::int32_t>(i);
			const auto label = std::format("{} [0x{:08X}]", kVanillaWeaponTypes[i].editorID, kVanillaWeaponTypes[i].formID);
			if (ImGui::Selectable(label.c_str(), selected)) {
				selectedWeaponType = static_cast<std::int32_t>(i);
				ResolveKeyword();
				a_dirty = true;
			}
			if (selected) {
				ImGui::SetItemDefaultFocus();
			}
		}
		ImGui::EndCombo();
	}
}

bool IsWeaponTypeCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !cachedKeyword) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor || !actor->currentProcess || !actor->currentProcess->middleHigh) return false;
	auto* mh = actor->currentProcess->middleHigh;
	RE::BSAutoLock lock{ mh->equippedItemsLock };
	for (auto& eq : mh->equippedItems) {
		auto* obj = eq.item.object;
		if (!obj || obj->GetFormType() != RE::ENUM_FORM_ID::kWEAP) continue;
		auto* weap = static_cast<RE::TESObjectWEAP*>(obj);
		auto* idata = eq.item.instanceData ? eq.item.instanceData.get() : nullptr;
		if (weap->HasKeyword(cachedKeyword, idata)) return true;
		if (idata) {
			auto* kwForm = idata->GetKeywordData();
			if (kwForm && kwForm->HasKeyword(cachedKeyword, nullptr)) return true;
		}
	}
	return false;
}

void IsWeaponTypeCondition::InitializeImpl(const nlohmann::json& a_json)
{
	selectedWeaponType = -1;
	if (a_json.contains("weaponType") && a_json["weaponType"].is_string()) {
		selectedWeaponType = FindVanillaWeaponType(a_json["weaponType"].get<std::string>());
	}

	if (selectedWeaponType < 0 && a_json.contains("formID")) {
		try {
			const auto& formID = a_json["formID"];
			const auto value = formID.is_string() ?
				static_cast<std::uint32_t>(std::stoul(formID.get<std::string>(), nullptr, 0)) :
				formID.get<std::uint32_t>();
			selectedWeaponType = FindVanillaWeaponType(value);
		} catch (const std::exception&) {
			logger::warn("[OAR] IsWeaponType has an invalid formID value");
		}
	}

	ResolveKeyword();
}

void IsWeaponTypeCondition::SerializeImpl(nlohmann::json& a_json) const
{
	if (selectedWeaponType < 0 || static_cast<std::size_t>(selectedWeaponType) >= std::size(kVanillaWeaponTypes)) return;
	const auto& weaponType = kVanillaWeaponTypes[selectedWeaponType];
	a_json["weaponType"] = weaponType.editorID;
	a_json["formID"] = std::format("0x{:08X}", weaponType.formID);
}

void IsWeaponTypeCondition::ResolveKeyword()
{
	cachedKeyword = nullptr;
	if (selectedWeaponType < 0 || static_cast<std::size_t>(selectedWeaponType) >= std::size(kVanillaWeaponTypes)) return;
	const auto& weaponType = kVanillaWeaponTypes[selectedWeaponType];
	auto* form = Utils::LookupForm(weaponType.formID, "Fallout4.esm");
	cachedKeyword = form ? form->As<RE::BGSKeyword>() : nullptr;
	if (!cachedKeyword) {
		logger::warn("[OAR] IsWeaponType failed to resolve {} [Fallout4.esm:0x{:08X}]", weaponType.editorID, weaponType.formID);
	}
}

bool IsInPowerArmorCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor || !actor->biped) return false;
	constexpr std::uint32_t kPAFrameSlot = 40;
	return actor->biped->object[kPAFrameSlot].parent.object != nullptr;
}

bool IsSneakingCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	// The engine's own query. The old moveMode mask (0x600) included the
	// swim bit 0x400 and read false for a crouched player in game.
	return actor->IsSneaking() || actor->forceSneak != 0;
}

bool CurrentWeatherCondition::EvaluateImpl(RE::TESObjectREFR*, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!form.cachedForm) return false;
	auto* sky = RE::Sky::GetSingleton();
	if (!sky || !sky->currentWeather) return false;
	return sky->currentWeather->GetFormID() == form.cachedForm->GetFormID();
}

void CurrentWeatherCondition::InitializeImpl(const nlohmann::json& a_json)
{
	form.Initialize(a_json);
	form.ResolveForm();
}

void CurrentWeatherCondition::SerializeImpl(nlohmann::json& a_json) const
{
	form.Serialize(a_json);
}

namespace
{
	// kSighted covers holding aim, kFireSighted covers firing while aimed —
	// the same pair MagnaScopes and FPInertia key their aim logic on.
	// ActorState::gunState is a 4-bit field of a signed enum, so kFireSighted
	// (8) reads back as -8 and never equals the enumerator. Measured in game
	// 2026-12-13: the raw read was 4294967288 on the frame of an aimed shot,
	// which made IsADS, IsFiring and IsAttacking all false for an aimed shot.
	// Always compare the low four bits.
	std::uint32_t GunStateBits(RE::GUN_STATE a_state)
	{
		return static_cast<std::uint32_t>(a_state) & 0xFu;
	}

	bool IsSightedGunState(RE::GUN_STATE a_state)
	{
		const auto gs = GunStateBits(a_state);
		return gs == static_cast<std::uint32_t>(RE::GUN_STATE::kSighted) || gs == static_cast<std::uint32_t>(RE::GUN_STATE::kFireSighted);
	}

	int64_t SteadyNowMs()
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	// Last moment the PLAYER was in a sighted gun state, stamped every frame
	// by ConditionTracking::TickPlayerAimState. -1 until first sighted frame.
	std::atomic<int64_t> s_lastPlayerSightedMs{ -1 };
	// Same for the player sprinting, for IsSprinting's grace window.
	std::atomic<int64_t> s_lastPlayerSprintMs{ -1 };
}

namespace ConditionTracking
{
	void TickPlayerAimState()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (player && IsSightedGunState(player->gunState)) {
			s_lastPlayerSightedMs.store(SteadyNowMs(), std::memory_order_relaxed);
		}
		if (player && player->DoGetSprinting()) {
			s_lastPlayerSprintMs.store(SteadyNowMs(), std::memory_order_relaxed);
		}
	}
}

bool IsADSCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;

	if (IsSightedGunState(actor->gunState)) return true;

	// Grace window: reload clips activate on the same frame the engine drops
	// sighted state (kSighted -> kReloading), so an instantaneous probe at
	// clip evaluation misses aim-initiated reloads. The per-frame stamp from
	// TickPlayerAimState is only maintained for the player.
	if (graceMs > 0 && actor == RE::PlayerCharacter::GetSingleton()) {
		const int64_t last = s_lastPlayerSightedMs.load(std::memory_order_relaxed);
		if (last >= 0 && SteadyNowMs() - last <= graceMs) return true;
	}
	return false;
}

static int64_t MsSincePlayerSprint()
{
	const int64_t last = s_lastPlayerSprintMs.load(std::memory_order_relaxed);
	return last < 0 ? -1 : SteadyNowMs() - last;
}

std::string IsSprintingCondition::GetParameterString() const
{
	return graceMs > 0 ? std::format("grace {}ms", graceMs) : "";
}

void IsSprintingCondition::DrawEditWidgets(bool& a_dirty)
{
	int grace = graceMs;
	if (ImGui::SliderInt(UICommon::T("Grace window (ms)##sprint"), &grace, 0, 2000)) {
		graceMs = grace;
		a_dirty = true;
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip(UICommon::T(
			"Keeps the condition true this long after the sprint ends (player only).\n"
			"Use about 150-300ms on the clip the game starts when a sprint ends\n"
			"to play a sprint-end transition. 0 = current sprint state only."));
}

void IsSprintingCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("graceMs")) graceMs = a_json["graceMs"].get<int32_t>();
}

void IsSprintingCondition::SerializeImpl(nlohmann::json& a_json) const
{
	if (graceMs > 0) a_json["graceMs"] = graceMs;
}

std::string IsADSCondition::GetParameterString() const
{
	return graceMs > 0 ? std::format("grace {}ms", graceMs) : "";
}

void IsADSCondition::DrawEditWidgets(bool& a_dirty)
{
	int grace = graceMs;
	if (ImGui::SliderInt(UICommon::T("Grace window (ms)"), &grace, 0, 2000)) {
		graceMs = grace;
		a_dirty = true;
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip(UICommon::T(
			"Keeps the condition true this long after leaving sights (player only).\n"
			"Reloads drop sighted state the moment they start, so use ~300-500ms\n"
			"to catch aim-initiated reloads. 0 = current aim state only."));
}

void IsADSCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("graceMs")) graceMs = a_json["graceMs"].get<int32_t>();
}

void IsADSCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["graceMs"] = graceMs;
}

static const char* ComparisonOpToString(ComparisonOperator op)
{
	switch (op) {
	case ComparisonOperator::kEqual: return "==";
	case ComparisonOperator::kNotEqual: return "!=";
	case ComparisonOperator::kGreater: return ">";
	case ComparisonOperator::kGreaterEqual: return ">=";
	case ComparisonOperator::kLess: return "<";
	case ComparisonOperator::kLessEqual: return "<=";
	default: return "?";
	}
}

std::string CompareActorValueCondition::GetParameterString() const
{
	return std::format("{} {} {:.1f}", actorValueName, ComparisonOpToString(comparison), numericValue.staticValue);
}

void CompareActorValueCondition::DrawEditWidgets(bool& a_dirty)
{
	char buf[128]{};
	strncpy_s(buf, actorValueName.c_str(), sizeof(buf) - 1);
	ImGui::SetNextItemWidth(150);
	if (ImGui::InputText(UICommon::T("Actor Value##cav"), buf, sizeof(buf))) {
		actorValueName = buf;
		a_dirty = true;
	}
	ImGui::SameLine();
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##cavOp", &compIdx, ops, 6)) {
		comparison = static_cast<ComparisonOperator>(compIdx);
		a_dirty = true;
	}
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##cavVal", &numericValue.staticValue, 0, 0, "%.1f")) {
		a_dirty = true;
	}
}

bool CompareActorValueCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;

	// Retry while unresolved: DLL-created ActorValues register after config
	// parse (same late-binding as DLL-created keywords). Warn only once.
	if (!cachedAVInfo && !actorValueName.empty()) {
		cachedAVInfo = RE::TESForm::GetFormByEditorID<RE::ActorValueInfo>(actorValueName);
		if (!cachedAVInfo && !avInfoResolved) {
			logger::warn("[OAR] CompareActorValue: failed to resolve AV '{}' (will keep retrying)", actorValueName);
		}
		avInfoResolved = true;
	}
	if (!cachedAVInfo) return false;
	float actorVal = actor->GetActorValue(*cachedAVInfo);
	float compareVal = numericValue.GetValue(a_refr);
	return CompareValues(actorVal, comparison, compareVal);
}

void CompareActorValueCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("actorValue")) actorValueName = a_json["actorValue"].get<std::string>();
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void CompareActorValueCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["actorValue"] = actorValueName;
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// ===== New Conditions =====

std::string CurrentMagazineAmmoCondition::GetParameterString() const
{
	return std::format("ammo {} {:.0f}", ComparisonOpToString(comparison), numericValue.staticValue);
}

void CurrentMagazineAmmoCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##ammoOp", &compIdx, ops, 6)) {
		comparison = static_cast<ComparisonOperator>(compIdx);
		a_dirty = true;
	}
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##ammoVal", &numericValue.staticValue, 0, 0, "%.0f")) {
		a_dirty = true;
	}
}

bool CurrentMagazineAmmoCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor || !actor->currentProcess || !actor->currentProcess->middleHigh) return false;

	// Graph variable FIRST: EquippedWeaponData::ammoCount lags the final shot —
	// on a full-auto weapon the empty reload auto-triggers the same instant the
	// last round fires, and ammoCount still reads non-zero at that instant, so
	// 'NOT ammo == 0' falsely passed and the tactical-reload replacement won
	// the empty reload (MP7A2, 2026-08-19). The behavior graph chose the
	// empty-reload branch at that same instant, so reading the graph's own
	// ammo variable synchronizes this condition with the engine's animation
	// choice by construction. Fall back to EquippedWeaponData when the graph
	// does not expose the variable.
	float ammoCount = -1.0f;
	const char* ammoSource = "none";
	{
		int32_t graphAmmo = 0;
		static const RE::BSFixedString kLoadedAmmoVar("LoadedAmmoCount");
		if (actor->GetGraphVariableImplInt(kLoadedAmmoVar, graphAmmo)) {
			ammoCount = static_cast<float>(graphAmmo);
			ammoSource = "graph";
		}
	}

	float weaponDataAmmo = -1.0f;
	{
		auto* mh = actor->currentProcess->middleHigh;
		RE::BSAutoLock lock{ mh->equippedItemsLock };
		for (auto& eq : mh->equippedItems) {
			if (!eq.data) continue;
			auto* wd = static_cast<RE::EquippedWeaponData*>(eq.data.get());
			if (!wd || !wd->ammo) continue;
			weaponDataAmmo = static_cast<float>(wd->ammoCount);
			break;
		}
	}
	if (ammoCount < 0.0f) {
		if (weaponDataAmmo < 0.0f) return false;
		ammoCount = weaponDataAmmo;
		ammoSource = "weaponData";
	}

	// Field-verification diagnostic: a weapon whose graph exposes the variable
	// but never maintains it shows up here as a persistent divergence.
	if (weaponDataAmmo >= 0.0f && ammoCount != weaponDataAmmo) {
		static std::atomic<int> s_ammoDivergeLog{ 0 };
		if (s_ammoDivergeLog.fetch_add(1, std::memory_order_relaxed) < 20) {
			logger::info("[OAR-Cond] CurrentMagazineAmmo source divergence: graph={:.0f} weaponData={:.0f} (using {})",
				ammoCount, weaponDataAmmo, ammoSource);
		}
	}

	float compareVal = numericValue.GetValue(a_refr);
	return CompareValues(ammoCount, comparison, compareVal);
}

void CurrentMagazineAmmoCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void CurrentMagazineAmmoCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

void IsEquippedHasKeywordCondition::DrawEditWidgets(bool& a_dirty)
{
	if (UIFormPicker::DrawKeywordPicker("EqHasKeyword", editorID, a_dirty)) {
		if (!editorID.empty()) {
			cachedKeyword = RE::TESForm::GetFormByEditorID<RE::BGSKeyword>(editorID);
		}
	}
	ImGui::SameLine();
	if (ImGui::SmallButton(UICommon::T("Resolve##eqkw"))) {
		if (!editorID.empty()) {
			cachedKeyword = RE::TESForm::GetFormByEditorID<RE::BGSKeyword>(editorID);
		}
	}
	if (auto* kwOk = cachedKeyword.load()) {
		ImGui::SameLine();
		ImGui::TextColored(ImVec4(0.4f, 0.8f, 0.4f, 1.0f), "OK (0x%X)", kwOk->GetFormID());
	}
}

bool IsEquippedHasKeywordCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !LateResolveKeyword(cachedKeyword, editorID, "IsEquippedHasKeyword")) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor || !actor->currentProcess || !actor->currentProcess->middleHigh) return false;
	auto* mh = actor->currentProcess->middleHigh;
	RE::BSAutoLock lock{ mh->equippedItemsLock };
	for (auto& eq : mh->equippedItems) {
		auto* obj = eq.item.object;
		if (!obj || obj->GetFormType() != RE::ENUM_FORM_ID::kWEAP) continue;
		auto* weap = static_cast<RE::TESObjectWEAP*>(obj);
		auto* idata = eq.item.instanceData ? eq.item.instanceData.get() : nullptr;
		if (weap->HasKeyword(cachedKeyword, idata)) return true;
		if (idata) {
			auto* kwForm = idata->GetKeywordData();
			if (kwForm && kwForm->HasKeyword(cachedKeyword, nullptr)) return true;
		}
	}
	return false;
}

void IsEquippedHasKeywordCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("editorID")) {
		editorID = a_json["editorID"].get<std::string>();
		cachedKeyword = RE::TESForm::GetFormByEditorID<RE::BGSKeyword>(editorID);
		if (!cachedKeyword) {
			logger::warn("[OAR] Failed to resolve equipped keyword by editorID '{}'", editorID);
		}
	} else {
		keywordForm.Initialize(a_json);
		keywordForm.ResolveForm();
		cachedKeyword = keywordForm.cachedForm ? keywordForm.cachedForm->As<RE::BGSKeyword>() : nullptr;
	}
}

void IsEquippedHasKeywordCondition::SerializeImpl(nlohmann::json& a_json) const
{
	if (!editorID.empty()) {
		a_json["editorID"] = editorID;
	} else {
		keywordForm.Serialize(a_json);
	}
}

bool IsEquippedCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !form.cachedForm) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor || !actor->currentProcess || !actor->currentProcess->middleHigh) return false;
	auto* mh = actor->currentProcess->middleHigh;
	RE::BSAutoLock lock{ mh->equippedItemsLock };
	for (auto& eq : mh->equippedItems) {
		auto* obj = eq.item.object;
		if (obj && obj->GetFormID() == form.cachedForm->GetFormID()) return true;
	}
	return false;
}

void IsEquippedCondition::InitializeImpl(const nlohmann::json& a_json)
{
	form.Initialize(a_json);
	form.ResolveForm();
}

void IsEquippedCondition::SerializeImpl(nlohmann::json& a_json) const
{
	form.Serialize(a_json);
}

// ===== Priority 1 Conditions =====

// XOR
bool XORCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator* a_clipGen, const SubMod* a_sub) const
{
	int passCount = 0;
	for (const auto& cond : childConditions.GetConditions()) {
		if (cond->Evaluate(a_refr, a_clipGen, a_sub)) passCount++;
		if (passCount > 1) return false;
	}
	return passCount == 1;
}

void XORCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("conditions") && a_json["conditions"].is_array()) {
		for (const auto& condJson : a_json["conditions"]) {
			if (auto cond = CreateConditionFromJson(condJson)) {
				childConditions.AddCondition(std::move(cond));
			}
		}
	}
}

void XORCondition::SerializeImpl(nlohmann::json& a_json) const
{
	auto& arr = a_json["conditions"];
	arr = nlohmann::json::array();
	for (const auto& cond : childConditions.GetConditions()) {
		nlohmann::json condJson;
		cond->Serialize(condJson);
		arr.push_back(condJson);
	}
}

// IsChild
bool IsChildCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	return a_refr && a_refr->IsChild();
}

namespace
{
	// Actor::niFlags (Actor+0x2D0) bits. Read from the game's own condition
	// functions in the console function table: GetPlayerTeammate tests bit 26
	// and IsGuard tests bit 30, on both the OG and NG executables.
	constexpr std::uint32_t kActorNiFlag_PlayerTeammate = 1u << 26;
	constexpr std::uint32_t kActorNiFlag_Guard = 1u << 30;

	// CurrentCompanionFaction [FACT:00023C01] in Fallout4.esm. Companion base
	// records list it at rank -1 (not a member); the follower scripts raise
	// the rank to 0 while the companion travels with the player.
	constexpr std::uint32_t kCurrentCompanionFactionID = 0x023C01;

	// Resolved on first use and retried while null, never at static init:
	// forms do not exist until the game data has loaded. The racy write is
	// benign, every thread writes the same pointer.
	RE::TESFaction* GetCurrentCompanionFaction()
	{
		static std::atomic<RE::TESFaction*> s_cached{ nullptr };
		auto* faction = s_cached.load(std::memory_order_relaxed);
		if (faction) return faction;
		auto* form = Utils::LookupForm(kCurrentCompanionFactionID, "Fallout4.esm");
		faction = form ? form->As<RE::TESFaction>() : nullptr;
		if (faction) s_cached.store(faction, std::memory_order_relaxed);
		return faction;
	}

	// Faction rank the way FactionRank reads it: runtime changes on the
	// reference (ExtraFactionChanges) win over the base NPC's faction list.
	// Returns false when the faction is in neither list.
	bool FindFactionRank(RE::TESObjectREFR* a_refr, const RE::TESFaction* a_faction, std::int32_t& a_rank)
	{
		if (!a_refr || !a_faction) return false;
		bool found = false;
		if (auto* extraList = a_refr->extraList.get()) {
			if (auto* changes = extraList->GetByType<RE::ExtraFactionChanges>()) {
				for (const auto& entry : changes->factionChanges) {
					if (entry.faction == a_faction) {
						a_rank = static_cast<std::int32_t>(entry.rank);
						found = true;
					}
				}
			}
		}
		if (found) return true;
		auto* base = a_refr->data.objectReference;
		if (base && base->GetFormType() == RE::ENUM_FORM_ID::kNPC_) {
			for (const auto& entry : static_cast<RE::TESNPC*>(base)->factions) {
				if (entry.faction == a_faction) {
					a_rank = static_cast<std::int32_t>(entry.rank);
					return true;
				}
			}
		}
		return false;
	}
}

namespace ConditionProbes
{
	bool HasTeammateFlag(const RE::Actor* a_actor)
	{
		return a_actor && (a_actor->niFlags.flags & kActorNiFlag_PlayerTeammate) != 0;
	}

	bool HasGuardFlag(const RE::Actor* a_actor)
	{
		return a_actor && (a_actor->niFlags.flags & kActorNiFlag_Guard) != 0;
	}

	bool IsCurrentCompanion(RE::Actor* a_actor)
	{
		if (!a_actor) return false;
		std::int32_t rank = -1;
		return FindFactionRank(a_actor, GetCurrentCompanionFaction(), rank) && rank >= 0;
	}

	float GetFallDistance(RE::Actor* a_actor)
	{
		if (!a_actor || !a_actor->currentProcess || !a_actor->currentProcess->middleHigh) return 0.0f;
		auto* controller = a_actor->currentProcess->middleHigh->charController.get();
		if (!controller) return 0.0f;
		// fallStartHeight is only kept up to date while the controller is in
		// its in-air state: the engine raises it to the highest Z reached, in
		// game units (Havok Z times 69.99125).
		if (controller->context.m_currentState != RE::hknpCharacterState::hknpCharacterStateType::kInAir) return 0.0f;
		const float drop = controller->fallStartHeight - a_actor->data.location.z;
		return drop > 0.0f ? drop : 0.0f;
	}

	bool GetWalkRunSpeeds(RE::Actor* a_actor, float& a_walk, float& a_run)
	{
		if (!a_actor) return false;
		RE::Movement::MaxSpeeds speeds{};
		if (!a_actor->DoGetCurrentMaxSpeeds(speeds)) return false;
		// Row kForward, columns 1 (walk) and 2 (run): the two values the
		// engine's Actor::IsRunning blends.
		const auto forward = static_cast<std::size_t>(RE::Movement::SPEED_DIRECTION::kForward);
		a_walk = speeds.speeds[forward][1];
		a_run = speeds.speeds[forward][2];
		return true;
	}

	bool GetRunThreshold(RE::Actor* a_actor, float& a_threshold)
	{
		float walk = 0.0f;
		float run = 0.0f;
		if (!GetWalkRunSpeeds(a_actor, walk, run) || run <= 0.0f) return false;
		// Actor::IsRunning: threshold = walk * (1 - k) + run * k with
		// k = (0.5 + 1) * 0.5. The first 0.5 is a tunable in the executable
		// that is read here as its shipped value.
		constexpr float k = 0.75f;
		a_threshold = walk * (1.0f - k) + run * k;
		return true;
	}
}

// IsPlayerTeammate
bool IsPlayerTeammateCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	// Flag OR faction: the flag covers "setplayerteammate 1" and most active
	// followers, the faction covers companions the follower scripts manage.
	return ConditionProbes::HasTeammateFlag(actor) || ConditionProbes::IsCurrentCompanion(actor);
}

// IsTalking
bool IsTalkingCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	return a_refr && a_refr->IsTalking();
}

// IsAttacking — melee OR gun firing (any combat action)
bool IsAttackingCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	if (actor->meleeAttackState != 0) return true;
	auto gs = static_cast<std::uint32_t>(actor->gunState) & 0xFu;
	return gs == 7 || gs == 8; // kFire, kFireSighted
}

// IsReloading — gunState == 4 (kReloading)
bool IsReloadingCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	auto gs = static_cast<std::uint32_t>(actor->gunState) & 0xFu;
	return gs == 4;
}

// IsFiring — gunState 7 (kFire) or 8 (kFireSighted)
bool IsFiringCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	auto gs = static_cast<std::uint32_t>(actor->gunState) & 0xFu;
	return gs == 7 || gs == 8;
}

// IsDryFiring — true when the engine has dispatched ActionFireEmpty to this actor.
// Hooks Actor::NotifyAnimationGraphImpl and watches for the "ActionFireEmpty" event
// that the engine sends when the player presses fire with no ammo.
bool IsDryFiringCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	uint32_t formID = a_refr->GetFormID();
	uint32_t currentGen = GetFireEmptyGeneration(formID);
	auto& state = m_actorState[formID];

	if (!state.active) {
		// Not currently active — check if a NEW press occurred
		if (currentGen == 0 || currentGen == state.activationGen)
			return false;  // no new press since last deactivation

		// New press detected — activate
		state.active = true;
		state.activationGen = currentGen;
		state.activationTime = std::chrono::steady_clock::now();
		return true;
	}

	// Currently active — check if duration has elapsed
	auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now() - state.activationTime).count();

	if (elapsed >= static_cast<int64_t>(durationMs)) {
		// Timer expired — deactivate
		state.active = false;
		return false;
	}

	// Still within the active window
	if (retriggerable && currentGen != state.activationGen) {
		// Retriggerable: new press detected while active — trip a one-frame false
		// to force the replacement system to restart the animation clip.
		// Update activationGen and reset the timer for the new press.
		state.activationGen = currentGen;
		state.activationTime = std::chrono::steady_clock::now();
		return false;
	}

	// Non-retriggerable: ignore any new presses, just ride out the timer
	return true;
}

std::string IsDryFiringCondition::GetParameterString() const
{
	std::string result = std::format("{}ms", durationMs);
	if (retriggerable) result += " retrig";
	return result;
}

void IsDryFiringCondition::DrawEditWidgets(bool& a_dirty)
{
	int dur = durationMs;
	if (ImGui::SliderInt(UICommon::T("Duration (ms)"), &dur, 50, 5000)) {
		durationMs = dur;
		a_dirty = true;
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip(UICommon::T("How long the condition stays true after pressing fire with no ammo."));

	if (ImGui::Checkbox(UICommon::T("Retriggerable"), &retriggerable)) {
		a_dirty = true;
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip(UICommon::T("If checked, pressing fire again before the animation finishes will restart it from the beginning."));
}

void IsDryFiringCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("durationMs")) durationMs = a_json["durationMs"].get<int32_t>();
	if (a_json.contains("retriggerable")) retriggerable = a_json["retriggerable"].get<bool>();
}

void IsDryFiringCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["durationMs"] = durationMs;
	a_json["retriggerable"] = retriggerable;
}

// IsButtonHeld — checks if a user event's mapped key is currently pressed via BSInputDeviceManager.
// Builds a cached list of all user event names from the game's ControlMap (main gameplay context).
static const std::vector<std::string>& GetCachedUserEventNames()
{
	static std::vector<std::string> s_eventNames;
	static bool s_initialized = false;

	if (!s_initialized) {
		s_initialized = true;
		auto* controlMap = RE::ControlMap::GetSingleton();
		if (controlMap) {
			constexpr auto kMainGameplay = RE::UserEvents::INPUT_CONTEXT_ID::kMainGameplay;
			auto* ctx = controlMap->controlMaps[static_cast<int>(kMainGameplay)];
			if (ctx) {
				// Collect unique event names across all device mappings
				std::set<std::string> uniqueNames;
				for (int devIdx = 0; devIdx < static_cast<int>(RE::INPUT_DEVICE::kSupported); ++devIdx) {
					auto& mappings = ctx->deviceMappings[devIdx];
					for (auto& mapping : mappings) {
						const char* name = mapping.eventID.c_str();
						if (name && name[0] != '\0') {
							uniqueNames.insert(name);
						}
					}
				}
				s_eventNames.assign(uniqueNames.begin(), uniqueNames.end());
			}
		}
		// Fallback list if ControlMap isn't ready yet
		if (s_eventNames.empty()) {
			s_eventNames = {
				"Activate", "Attack", "AutoMove", "Back", "Block", "Favorites",
				"Forward", "Grenade", "Jump", "Look", "Melee", "Move",
				"PipBoy", "PipBoyLight", "ReadyWeapon", "Run", "Sneak",
				"Sprint", "StrafeLeft", "StrafeRight", "TogglePOV",
				"ToggleRun", "TweenMenu", "VATS", "ZoomIn", "ZoomOut"
			};
			s_initialized = false; // Try again next frame if ControlMap wasn't ready
		}
	}
	return s_eventNames;
}

void IsButtonHeldCondition::DrawEditWidgets(bool& a_dirty)
{
	const auto& eventNames = GetCachedUserEventNames();

	// Find current selection index
	int currentIdx = -1;
	for (int i = 0; i < static_cast<int>(eventNames.size()); ++i) {
		if (eventNames[i] == userEvent) {
			currentIdx = i;
			break;
		}
	}

	const char* preview = currentIdx >= 0 ? eventNames[currentIdx].c_str() : UICommon::T("(select event)");
	ImGui::SetNextItemWidth(180);
	if (ImGui::BeginCombo(UICommon::T("User Event##btnheld"), preview)) {
		for (int i = 0; i < static_cast<int>(eventNames.size()); ++i) {
			bool isSelected = (i == currentIdx);
			if (ImGui::Selectable(eventNames[i].c_str(), isSelected)) {
				userEvent = eventNames[i];
				a_dirty = true;
			}
			if (isSelected)
				ImGui::SetItemDefaultFocus();
		}
		ImGui::EndCombo();
	}
}

bool IsButtonHeldCondition::EvaluateImpl(RE::TESObjectREFR*, RE::hkbClipGenerator*, const SubMod*) const
{
	if (userEvent.empty()) return false;

	auto* controlMap = RE::ControlMap::GetSingleton();
	if (!controlMap) return false;

	auto* deviceMgr = RE::BSInputDeviceManager::GetSingleton();
	if (!deviceMgr) return false;

	// Resolve the user event to a key code from the main gameplay context
	const RE::BSFixedString eventID(userEvent.c_str());
	constexpr auto kMainGameplay = RE::UserEvents::INPUT_CONTEXT_ID::kMainGameplay;
	auto* ctx = controlMap->controlMaps[static_cast<int>(kMainGameplay)];
	if (!ctx) return false;

	// Check each device type for a mapping, then check if that key is held
	for (int devIdx = 0; devIdx < static_cast<int>(RE::INPUT_DEVICE::kSupported); ++devIdx) {
		auto& mappings = ctx->deviceMappings[devIdx];
		for (auto& mapping : mappings) {
			if (mapping.eventID == eventID && mapping.inputKey >= 0) {
				// Found the mapped key for this device — check if it's pressed
				auto* device = deviceMgr->devices[devIdx];
				if (!device) continue;

				auto keyCode = static_cast<std::uint32_t>(mapping.inputKey);
				auto it = device->deviceButtons.find(keyCode);
				if (it != device->deviceButtons.end() && it->second) {
					// heldDownSecs > 0 means the button is currently pressed
					if (it->second->heldDownSecs > 0.f) {
						return true;
					}
				}
			}
		}
	}

	return false;
}

void IsButtonHeldCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("userEvent")) userEvent = a_json["userEvent"].get<std::string>();
}

void IsButtonHeldCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["userEvent"] = userEvent;
}

// IsBlocking
bool IsBlockingCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	return actor->wantBlocking != 0;
}

// IsRunning
bool IsRunningCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	// No moveMode bits: their Fallout 4 layout is not known. Everything here
	// is a typed read or an IMovementState virtual.
	if (actor->flyState != 0 || actor->IsJumping() || actor->IsSwimming()) return false;
	// The engine's own sprint query (console function IsSprinting).
	if (actor->DoGetSprinting()) return false;
	float threshold = 0.0f;
	if (!ConditionProbes::GetRunThreshold(actor, threshold)) return false;
	return actor->DoGetMovementSpeed() >= threshold;
}

// IsInInterior
bool IsInInteriorCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* cell = a_refr->GetParentCell();
	return cell && cell->IsInterior();
}

// IsWorldSpace
bool IsWorldSpaceCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !form.cachedForm) return false;
	auto* cell = a_refr->GetParentCell();
	if (!cell || cell->IsInterior()) return false;
	// For exterior cells, worldSpace is stored in a union at offset 0xC8 in TESObjectCELL
	auto* cellBytes = reinterpret_cast<uint8_t*>(cell);
	auto* worldSpace = *reinterpret_cast<RE::TESWorldSpace**>(cellBytes + 0xC8);
	return worldSpace && worldSpace->GetFormID() == form.cachedForm->GetFormID();
}

void IsWorldSpaceCondition::InitializeImpl(const nlohmann::json& a_json) { form.Initialize(a_json); form.ResolveForm(); }
void IsWorldSpaceCondition::SerializeImpl(nlohmann::json& a_json) const { form.Serialize(a_json); }

// IsParentCell
bool IsParentCellCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !form.cachedForm) return false;
	auto* cell = a_refr->GetParentCell();
	return cell && cell->GetFormID() == form.cachedForm->GetFormID();
}

void IsParentCellCondition::InitializeImpl(const nlohmann::json& a_json) { form.Initialize(a_json); form.ResolveForm(); }
void IsParentCellCondition::SerializeImpl(nlohmann::json& a_json) const { form.Serialize(a_json); }

// IsInLocation
bool IsInLocationCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !form.cachedForm) return false;
	// The reference's current location or any of its parent locations
	int guard = 0;
	for (auto* loc = a_refr->GetCurrentLocation(); loc && guard < 32; loc = loc->parentLoc, ++guard) {
		if (loc->GetFormID() == form.cachedForm->GetFormID()) return true;
	}
	return false;
}

void IsInLocationCondition::InitializeImpl(const nlohmann::json& a_json) { form.Initialize(a_json); form.ResolveForm(); }
void IsInLocationCondition::SerializeImpl(nlohmann::json& a_json) const { form.Serialize(a_json); }

// HasPerk
bool HasPerkCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !form.cachedForm) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	auto* perk = form.cachedForm->As<RE::BGSPerk>();
	if (!perk) return false;
	uint32_t perkID = perk->GetFormID();
	// Check base form perks (TESActorBase inherits BGSPerkRankArray at offset 0x188)
	auto* base = a_refr->data.objectReference;
	if (base && base->GetFormType() == RE::ENUM_FORM_ID::kNPC_) {
		auto* perkArray = reinterpret_cast<RE::BGSPerkRankArray*>(reinterpret_cast<uint8_t*>(base) + 0x188);
		if (perkArray && perkArray->perks) {
			for (uint32_t i = 0; i < perkArray->perkCount; ++i) {
				if (perkArray->perks[i].perk && perkArray->perks[i].perk->GetFormID() == perkID) return true;
			}
		}
	}
	// Runtime-added perks: the engine's own rank query (0 = not owned).
	return actor->GetPerkRank(perk) > 0;
}

void HasPerkCondition::InitializeImpl(const nlohmann::json& a_json) { form.Initialize(a_json); form.ResolveForm(); }
void HasPerkCondition::SerializeImpl(nlohmann::json& a_json) const { form.Serialize(a_json); }

// HasSpell
bool HasSpellCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !form.cachedForm) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	auto* spell = form.cachedForm->As<RE::SpellItem>();
	if (!spell) return false;
	for (auto* s : actor->addedSpells) {
		if (s && s->GetFormID() == spell->GetFormID()) return true;
	}
	// Spells listed on the base actor record
	auto* base = a_refr->data.objectReference;
	if (base && base->GetFormType() == RE::ENUM_FORM_ID::kNPC_) {
		auto* spellData = static_cast<RE::TESNPC*>(base)->spellData;
		if (spellData && spellData->spells && spellData->numSpells < 4096) {
			for (uint32_t i = 0; i < spellData->numSpells; ++i) {
				if (spellData->spells[i] && spellData->spells[i]->GetFormID() == spell->GetFormID()) return true;
			}
		}
	}
	return false;
}

void HasSpellCondition::InitializeImpl(const nlohmann::json& a_json) { form.Initialize(a_json); form.ResolveForm(); }
void HasSpellCondition::SerializeImpl(nlohmann::json& a_json) const { form.Serialize(a_json); }

// Scale
std::string ScaleCondition::GetParameterString() const
{
	return std::format("scale {} {:.2f}", ComparisonOpToString(comparison), numericValue.staticValue);
}

void ScaleCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##scaleOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##scaleVal", &numericValue.staticValue, 0, 0, "%.2f")) { a_dirty = true; }
}

bool ScaleCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	float scale = static_cast<float>(a_refr->refScale) / 100.0f;
	return CompareValues(scale, comparison, numericValue.GetValue(a_refr));
}

void ScaleCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void ScaleCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// CurrentGameTime
std::string CurrentGameTimeCondition::GetParameterString() const
{
	return std::format("time {} {:.1f}h", ComparisonOpToString(comparison), numericValue.staticValue);
}

void CurrentGameTimeCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##timeOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##timeVal", &numericValue.staticValue, 0, 0, "%.1f")) { a_dirty = true; }
}

bool CurrentGameTimeCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	auto* calendar = RE::Calendar::GetSingleton();
	if (!calendar) return false;
	float hours = calendar->GetHoursPassed();
	float hourOfDay = std::fmod(hours, 24.0f);
	return CompareValues(hourOfDay, comparison, numericValue.GetValue(a_refr));
}

void CurrentGameTimeCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void CurrentGameTimeCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// FactionRank
std::string FactionRankCondition::GetParameterString() const
{
	return std::format("{} rank {} {:.0f}", factionForm.GetDisplayString(), ComparisonOpToString(comparison), numericValue.staticValue);
}

void FactionRankCondition::DrawEditWidgets(bool& a_dirty)
{
	factionForm.DrawEditWidgets("Faction", a_dirty, RE::ENUM_FORM_ID::kFACT);
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##frkOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##frkVal", &numericValue.staticValue, 0, 0, "%.0f")) { a_dirty = true; }
}

bool FactionRankCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !factionForm.cachedForm) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	auto* faction = factionForm.cachedForm->As<RE::TESFaction>();
	if (!faction) return false;
	if (!actor->IsInFaction(faction)) return false;
	// Rank: runtime changes on the reference (ExtraFactionChanges) win over
	// the base NPC's faction list. A member found in neither reads as rank 0.
	float rank = 0.0f;
	bool rankFound = false;
	if (auto* extraList = a_refr->extraList.get()) {
		if (auto* changes = extraList->GetByType<RE::ExtraFactionChanges>()) {
			for (const auto& entry : changes->factionChanges) {
				if (entry.faction == faction) {
					rank = static_cast<float>(entry.rank);
					rankFound = true;
				}
			}
		}
	}
	if (!rankFound) {
		auto* base = a_refr->data.objectReference;
		if (base && base->GetFormType() == RE::ENUM_FORM_ID::kNPC_) {
			for (const auto& entry : static_cast<RE::TESNPC*>(base)->factions) {
				if (entry.faction == faction) {
					rank = static_cast<float>(entry.rank);
					break;
				}
			}
		}
	}
	return CompareValues(rank, comparison, numericValue.GetValue(a_refr));
}

void FactionRankCondition::InitializeImpl(const nlohmann::json& a_json)
{
	factionForm.Initialize(a_json);
	factionForm.ResolveForm();
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void FactionRankCondition::SerializeImpl(nlohmann::json& a_json) const
{
	factionForm.Serialize(a_json);
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// CrimeGold
std::string CrimeGoldCondition::GetParameterString() const
{
	return std::format("{} gold {} {:.0f}", factionForm.GetDisplayString(), ComparisonOpToString(comparison), numericValue.staticValue);
}

void CrimeGoldCondition::DrawEditWidgets(bool& a_dirty)
{
	factionForm.DrawEditWidgets("Faction", a_dirty, RE::ENUM_FORM_ID::kFACT);
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##cgOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##cgVal", &numericValue.staticValue, 0, 0, "%.0f")) { a_dirty = true; }
}

bool CrimeGoldCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !factionForm.cachedForm) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	auto* faction = factionForm.cachedForm->As<RE::TESFaction>();
	if (!faction) return false;
	float gold = static_cast<float>(actor->GetCrimeGoldValue(faction));
	return CompareValues(gold, comparison, numericValue.GetValue(a_refr));
}

void CrimeGoldCondition::InitializeImpl(const nlohmann::json& a_json)
{
	factionForm.Initialize(a_json);
	factionForm.ResolveForm();
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void CrimeGoldCondition::SerializeImpl(nlohmann::json& a_json) const
{
	factionForm.Serialize(a_json);
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// LifeState
std::string LifeStateCondition::GetParameterString() const
{
	return std::format("state {} {:.0f}", ComparisonOpToString(comparison), numericValue.staticValue);
}

void LifeStateCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##lsOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##lsVal", &numericValue.staticValue, 0, 0, "%.0f")) { a_dirty = true; }
}

bool LifeStateCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	float state = static_cast<float>(actor->lifeState);
	return CompareValues(state, comparison, numericValue.GetValue(a_refr));
}

void LifeStateCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void LifeStateCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// SitSleepState
std::string SitSleepStateCondition::GetParameterString() const
{
	return std::format("state {} {:.0f}", ComparisonOpToString(comparison), numericValue.staticValue);
}

void SitSleepStateCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##ssOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##ssVal", &numericValue.staticValue, 0, 0, "%.0f")) { a_dirty = true; }
}

bool SitSleepStateCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	float state = static_cast<float>(actor->DoGetSitSleepState());
	return CompareValues(state, comparison, numericValue.GetValue(a_refr));
}

void SitSleepStateCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void SitSleepStateCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// HasTarget
bool HasTargetCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	return static_cast<bool>(actor->currentCombatTarget);
}

// CurrentTargetDistance
std::string CurrentTargetDistanceCondition::GetParameterString() const
{
	return std::format("dist {} {:.0f}", ComparisonOpToString(comparison), numericValue.staticValue);
}

void CurrentTargetDistanceCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##tdOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##tdVal", &numericValue.staticValue, 0, 0, "%.0f")) { a_dirty = true; }
}

bool CurrentTargetDistanceCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor || !static_cast<bool>(actor->currentCombatTarget)) return false;
	auto targetPtr = actor->currentCombatTarget.get();
	if (!targetPtr) return false;
	auto& myPos = a_refr->data.location;
	auto& tgtPos = targetPtr->data.location;
	float dx = tgtPos.x - myPos.x;
	float dy = tgtPos.y - myPos.y;
	float dz = tgtPos.z - myPos.z;
	float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
	return CompareValues(dist, comparison, numericValue.GetValue(a_refr));
}

void CurrentTargetDistanceCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void CurrentTargetDistanceCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// IsMovementDirection
std::string IsMovementDirectionCondition::GetParameterString() const
{
	const char* dirs[] = { UICommon::T("Forward"), UICommon::T("Right"), UICommon::T("Back"), UICommon::T("Left") };
	return (direction >= 0 && direction <= 3) ? dirs[direction] : "Unknown";
}

void IsMovementDirectionCondition::DrawEditWidgets(bool& a_dirty)
{
	const char* dirs[] = { UICommon::T("Forward"), UICommon::T("Right"), UICommon::T("Back"), UICommon::T("Left") };
	ImGui::SetNextItemWidth(120);
	if (ImGui::Combo(UICommon::T("Direction##md"), &direction, dirs, 4)) { a_dirty = true; }
}

bool IsMovementDirectionCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	// Use graph variable "Direction" which gives the movement direction angle [-1,1] mapped from [-180,180]
	// 0 = forward, 1/-1 = backward, 0.5 = right, -0.5 = left
	float directionVal = 0.f;
	static const RE::BSFixedString kDirection("Direction");
	actor->GetGraphVariableImplFloat(kDirection, directionVal);
	// direction enum: 0=forward, 1=right, 2=back, 3=left
	switch (direction) {
	case 0: return (directionVal > -0.25f && directionVal < 0.25f);
	case 1: return (directionVal >= 0.25f && directionVal < 0.75f);
	case 2: return (directionVal >= 0.75f || directionVal <= -0.75f);
	case 3: return (directionVal <= -0.25f && directionVal > -0.75f);
	}
	return false;
}

void IsMovementDirectionCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("direction")) direction = a_json["direction"].get<int32_t>();
}

void IsMovementDirectionCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["direction"] = direction;
}

// IsCombatState
std::string IsCombatStateCondition::GetParameterString() const
{
	return std::format("state {} {:.0f}", ComparisonOpToString(comparison), numericValue.staticValue);
}

void IsCombatStateCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##csOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##csVal", &numericValue.staticValue, 0, 0, "%.0f")) { a_dirty = true; }
}

bool IsCombatStateCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	float state = actor->IsInCombat() ? 1.0f : 0.0f;
	return CompareValues(state, comparison, numericValue.GetValue(a_refr));
}

void IsCombatStateCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void IsCombatStateCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// ===== Priority 2 Conditions =====

// HasGraphVariable
std::string HasGraphVariableCondition::GetParameterString() const
{
	return std::format("'{}' {} {:.1f}", variableName, ComparisonOpToString(comparison), floatValue);
}

void HasGraphVariableCondition::DrawEditWidgets(bool& a_dirty)
{
	char buf[128]{};
	strncpy_s(buf, variableName.c_str(), sizeof(buf) - 1);
	ImGui::SetNextItemWidth(150);
	if (ImGui::InputText("Variable##gv", buf, sizeof(buf))) { variableName = buf; a_dirty = true; }
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SameLine();
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##gvOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##gvVal", &floatValue, 0, 0, "%.1f")) { a_dirty = true; }
}

bool HasGraphVariableCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || variableName.empty()) return false;
	static const RE::BSFixedString varNameStr(variableName.c_str());
	RE::BSFixedString dynVarName(variableName.c_str());
	switch (varType) {
	case VarType::kFloat: {
		float val = 0.f;
		if (!a_refr->GetGraphVariableImplFloat(dynVarName, val)) return false;
		return CompareValues(val, comparison, floatValue);
	}
	case VarType::kInt: {
		int32_t val = 0;
		if (!a_refr->GetGraphVariableImplInt(dynVarName, val)) return false;
		return CompareValues(static_cast<float>(val), comparison, static_cast<float>(intValue));
	}
	case VarType::kBool: {
		bool val = false;
		if (!a_refr->GetGraphVariableImplBool(dynVarName, val)) return false;
		return val == boolValue;
	}
	}
	return false;
}

void HasGraphVariableCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("variableName")) variableName = a_json["variableName"].get<std::string>();
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("type")) {
		auto t = a_json["type"].get<std::string>();
		if (t == "Bool") varType = VarType::kBool;
		else if (t == "Int") varType = VarType::kInt;
		else varType = VarType::kFloat;
	}
	if (a_json.contains("value")) {
		switch (varType) {
		case VarType::kFloat: floatValue = a_json["value"].get<float>(); break;
		case VarType::kInt: intValue = a_json["value"].get<int32_t>(); break;
		case VarType::kBool: boolValue = a_json["value"].get<bool>(); break;
		}
	}
}

void HasGraphVariableCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["variableName"] = variableName;
	a_json["comparison"] = static_cast<int32_t>(comparison);
	switch (varType) {
	case VarType::kFloat: a_json["type"] = "Float"; a_json["value"] = floatValue; break;
	case VarType::kInt: a_json["type"] = "Int"; a_json["value"] = intValue; break;
	case VarType::kBool: a_json["type"] = "Bool"; a_json["value"] = boolValue; break;
	}
}

// IsReplacerEnabled
bool IsReplacerEnabledCondition::EvaluateImpl(RE::TESObjectREFR*, RE::hkbClipGenerator*, const SubMod*) const
{
	auto* oar = OpenAnimationReplacer::GetSingleton();
	if (!oar) return false;
	for (auto& mod : oar->GetReplacerMods()) {
		if (!modName.empty() && mod->GetName() != modName) continue;
		if (subModName.empty()) return true;
		for (auto& sub : mod->GetSubMods()) {
			if (sub->GetName() == subModName) return !sub->IsDisabled();
		}
	}
	return false;
}

void IsReplacerEnabledCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("modName")) modName = a_json["modName"].get<std::string>();
	if (a_json.contains("subModName")) subModName = a_json["subModName"].get<std::string>();
}

void IsReplacerEnabledCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["modName"] = modName;
	a_json["subModName"] = subModName;
}

// MovementSpeed
std::string MovementSpeedCondition::GetParameterString() const
{
	return std::format("speed {} {:.0f}", ComparisonOpToString(comparison), numericValue.staticValue);
}

void MovementSpeedCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##msOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##msVal", &numericValue.staticValue, 0, 0, "%.0f")) { a_dirty = true; }
}

bool MovementSpeedCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor || !actor->currentProcess || !actor->currentProcess->middleHigh) return false;
	float speed = actor->currentProcess->middleHigh->desiredSpeed;
	return CompareValues(speed, comparison, numericValue.GetValue(a_refr));
}

void MovementSpeedCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void MovementSpeedCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// IsSwimming
bool IsSwimmingCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	return actor->IsSwimming();
}

// IsOverEncumbered
bool IsOverEncumberedCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	// Compare inventory weight vs carry weight actor value
	auto* avInfo = RE::TESForm::GetFormByEditorID<RE::ActorValueInfo>("CarryWeight");
	if (!avInfo) return false;
	float carryWeight = actor->GetActorValue(*avInfo);
	// Get inventory weight from the refr
	float invWeight = 0.f;
	if (a_refr->inventoryList) {
		invWeight = a_refr->inventoryList->cachedWeight;
	}
	return invWeight > carryWeight;
}

// LocationHasKeyword
void LocationHasKeywordCondition::DrawEditWidgets(bool& a_dirty)
{
	if (UIFormPicker::DrawKeywordPicker("LocKeyword", editorID, a_dirty)) {
		if (!editorID.empty()) {
			cachedKeyword = RE::TESForm::GetFormByEditorID<RE::BGSKeyword>(editorID);
		}
	}
}

bool LocationHasKeywordCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !LateResolveKeyword(cachedKeyword, editorID, "LocationHasKeyword")) return false;
	auto* loc = a_refr->GetCurrentLocation();
	if (!loc) return false;
	return loc->HasKeyword(cachedKeyword, nullptr);
}

void LocationHasKeywordCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("editorID")) {
		editorID = a_json["editorID"].get<std::string>();
		cachedKeyword = RE::TESForm::GetFormByEditorID<RE::BGSKeyword>(editorID);
	}
}

void LocationHasKeywordCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["editorID"] = editorID;
}

// LocationCleared
bool LocationClearedCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* loc = a_refr->GetCurrentLocation();
	return loc && loc->cleared;
}

// ===== Priority 3 Conditions =====

// IsTrespassing
bool IsTrespassingCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	return actor && actor->trespassing;
}

// IsCurrentPackage
bool IsCurrentPackageCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !form.cachedForm) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor || !actor->currentProcess) return false;
	auto* pkg = actor->currentProcess->currentPackage.package;
	return pkg && pkg->GetFormID() == form.cachedForm->GetFormID();
}

void IsCurrentPackageCondition::InitializeImpl(const nlohmann::json& a_json) { form.Initialize(a_json); form.ResolveForm(); }
void IsCurrentPackageCondition::SerializeImpl(nlohmann::json& a_json) const { form.Serialize(a_json); }

// IsInScene
bool IsInSceneCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	return a_refr->GetCurrentScene() != nullptr;
}

// CurrentFurniture
bool CurrentFurnitureCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor || !actor->currentProcess || !actor->currentProcess->middleHigh) return false;
	// occupiedFurniture is an ObjectRefHandle in MiddleHighProcessData
	auto* mh = actor->currentProcess->middleHigh;
	// If form is specified, compare its base object. If not, just check if any furniture is occupied.
	auto furniture = mh->occupiedFurniture.get();
	if (!furniture) return false;
	if (!form.cachedForm) return true;
	auto* furnBase = furniture->data.objectReference;
	return furnBase && furnBase->GetFormID() == form.cachedForm->GetFormID();
}

void CurrentFurnitureCondition::InitializeImpl(const nlohmann::json& a_json) { form.Initialize(a_json); form.ResolveForm(); }
void CurrentFurnitureCondition::SerializeImpl(nlohmann::json& a_json) const { form.Serialize(a_json); }

// ===== Context Wrappers =====

// TARGET - evaluate children against combat target
bool TargetConditionWrapper::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator* a_clipGen, const SubMod* a_sub) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor || !static_cast<bool>(actor->currentCombatTarget)) return false;
	auto target = actor->currentCombatTarget.get();
	if (!target) return false;
	return childConditions.EvaluateAll(target.get(), a_clipGen, a_sub);
}

void TargetConditionWrapper::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("conditions") && a_json["conditions"].is_array()) {
		for (const auto& condJson : a_json["conditions"]) {
			if (auto cond = CreateConditionFromJson(condJson)) {
				childConditions.AddCondition(std::move(cond));
			}
		}
	}
}

void TargetConditionWrapper::SerializeImpl(nlohmann::json& a_json) const
{
	auto& arr = a_json["conditions"];
	arr = nlohmann::json::array();
	for (const auto& cond : childConditions.GetConditions()) {
		nlohmann::json condJson;
		cond->Serialize(condJson);
		arr.push_back(condJson);
	}
}

// PLAYER - evaluate children against the player
bool PlayerConditionWrapper::EvaluateImpl(RE::TESObjectREFR*, RE::hkbClipGenerator* a_clipGen, const SubMod* a_sub) const
{
	auto* player = RE::PlayerCharacter::GetSingleton();
	if (!player) return false;
	return childConditions.EvaluateAll(player, a_clipGen, a_sub);
}

void PlayerConditionWrapper::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("conditions") && a_json["conditions"].is_array()) {
		for (const auto& condJson : a_json["conditions"]) {
			if (auto cond = CreateConditionFromJson(condJson)) {
				childConditions.AddCondition(std::move(cond));
			}
		}
	}
}

void PlayerConditionWrapper::SerializeImpl(nlohmann::json& a_json) const
{
	auto& arr = a_json["conditions"];
	arr = nlohmann::json::array();
	for (const auto& cond : childConditions.GetConditions()) {
		nlohmann::json condJson;
		cond->Serialize(condJson);
		arr.push_back(condJson);
	}
}

// ===== Additional Missing Conditions =====

// IsUnique - check TESNPC unique flag (bit 5 of actorBaseFlags in TESActorBaseData)
bool IsUniqueCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* base = a_refr->data.objectReference;
	if (!base || base->GetFormType() != RE::ENUM_FORM_ID::kNPC_) return false;
	return static_cast<RE::TESNPC*>(base)->IsUnique();
}

// IsSummoned
bool IsSummonedCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor || !actor->currentProcess || !actor->currentProcess->middleHigh) return false;
	return actor->currentProcess->middleHigh->summonedCreature;
}

// IsGhost - TESActorBaseData::GetIsGhost() virtual
bool IsGhostCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* base = a_refr->data.objectReference;
	if (!base || base->GetFormType() != RE::ENUM_FORM_ID::kNPC_) return false;
	return static_cast<RE::TESNPC*>(base)->actorData.actorBaseFlags.all(RE::ACTOR_BASE_DATA::Flag::kIsGhost);
}

// IsGreetingPlayer
bool IsGreetingPlayerCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	auto* player = RE::PlayerCharacter::GetSingleton();
	if (!player) return false;
	return player->greetingPlayer;
}

// IsGuard
bool IsGuardCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	// The engine's own guard flag, the bit the console function IsGuard reads.
	return ConditionProbes::HasGuardFlag(actor);
}

// Height
std::string HeightCondition::GetParameterString() const
{
	return std::format("height {} {:.2f}", ComparisonOpToString(comparison), numericValue.staticValue);
}

void HeightCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##htOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##htVal", &numericValue.staticValue, 0, 0, "%.2f")) { a_dirty = true; }
}

bool HeightCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	float height = a_refr->GetActorHeightOrRefBound();
	return CompareValues(height, comparison, numericValue.GetValue(a_refr));
}

void HeightCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void HeightCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// Weight (equipped weight)
std::string WeightCondition::GetParameterString() const
{
	return std::format("weight {} {:.1f}", ComparisonOpToString(comparison), numericValue.staticValue);
}

void WeightCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##wtOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##wtVal", &numericValue.staticValue, 0, 0, "%.1f")) { a_dirty = true; }
}

bool WeightCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	float weight = actor->equippedWeight;
	return CompareValues(weight, comparison, numericValue.GetValue(a_refr));
}

void WeightCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void WeightCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// InventoryCount
std::string InventoryCountCondition::GetParameterString() const
{
	return std::format("{} count {} {:.0f}", itemForm.GetDisplayString(), ComparisonOpToString(comparison), numericValue.staticValue);
}

void InventoryCountCondition::DrawEditWidgets(bool& a_dirty)
{
	itemForm.DrawEditWidgets("Item", a_dirty, kItemFormTypes);
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##icOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##icVal", &numericValue.staticValue, 0, 0, "%.0f")) { a_dirty = true; }
}

bool InventoryCountCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !itemForm.cachedForm || !a_refr->inventoryList) return false;
	uint32_t targetID = itemForm.cachedForm->GetFormID();
	int32_t count = 0;
	for (auto& item : a_refr->inventoryList->data) {
		if (item.object && item.object->GetFormID() == targetID) {
			for (auto* stack = item.stackData.get(); stack; stack = stack->nextStack.get()) {
				count += static_cast<int32_t>(stack->GetCount());
			}
		}
	}
	return CompareValues(static_cast<float>(count), comparison, numericValue.GetValue(a_refr));
}

void InventoryCountCondition::InitializeImpl(const nlohmann::json& a_json)
{
	itemForm.Initialize(a_json);
	itemForm.ResolveForm();
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void InventoryCountCondition::SerializeImpl(nlohmann::json& a_json) const
{
	itemForm.Serialize(a_json);
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// EquippedObjectWeight
std::string EquippedObjectWeightCondition::GetParameterString() const
{
	return std::format("eqWeight {} {:.1f}", ComparisonOpToString(comparison), numericValue.staticValue);
}

void EquippedObjectWeightCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##eowOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##eowVal", &numericValue.staticValue, 0, 0, "%.1f")) { a_dirty = true; }
}

bool EquippedObjectWeightCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;
	return CompareValues(actor->equippedWeight, comparison, numericValue.GetValue(a_refr));
}

void EquippedObjectWeightCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void EquippedObjectWeightCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// InventoryWeight
std::string InventoryWeightCondition::GetParameterString() const
{
	return std::format("invWeight {} {:.1f}", ComparisonOpToString(comparison), numericValue.staticValue);
}

void InventoryWeightCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##iwOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##iwVal", &numericValue.staticValue, 0, 0, "%.1f")) { a_dirty = true; }
}

bool InventoryWeightCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	float invWeight = 0.f;
	if (a_refr->inventoryList) {
		invWeight = a_refr->inventoryList->cachedWeight;
	}
	return CompareValues(invWeight, comparison, numericValue.GetValue(a_refr));
}

void InventoryWeightCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void InventoryWeightCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// SubmergeLevel
std::string SubmergeLevelCondition::GetParameterString() const
{
	return std::format("submerge {} {:.2f}", ComparisonOpToString(comparison), numericValue.staticValue);
}

void SubmergeLevelCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##slOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##slVal", &numericValue.staticValue, 0, 0, "%.2f")) { a_dirty = true; }
}

bool SubmergeLevelCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* cell = a_refr->GetParentCell();
	if (!cell) return false;
	// Depth of the reference origin below the cell's water plane, 0 when the
	// cell has no water. Exterior cells that inherit the worldspace default
	// store FLT_MAX here, which is not a usable height, so it also reads as 0.
	float submerge = 0.f;
	if (cell->HasWater() && cell->waterHeight < 1.0e30f) {
		submerge = cell->waterHeight - a_refr->data.location.z;
		if (!(submerge > 0.f)) submerge = 0.f;
	}
	return CompareValues(submerge, comparison, numericValue.GetValue(a_refr));
}

void SubmergeLevelCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void SubmergeLevelCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// HasMagicEffect
namespace
{
	// Walks the typed active effect list. Conditions can be evaluated off the
	// main thread while the engine edits this list, so the walk is guarded:
	// a fault reads as "effect not present" instead of ending the process.
	// Its own function because __try cannot share a frame with objects that
	// need unwinding; only raw pointers and integers live here.
	bool ActiveEffectListHasSetting(const RE::ActiveEffectList* a_list, uint32_t a_targetID)
	{
		if (!a_list) return false;
		__try {
			const auto& effects = a_list->data;
			const auto count = effects.size();
			if (count == 0 || count > 4096) return false;
			const auto* entries = effects.data();
			if (!entries) return false;
			for (uint32_t i = 0; i < count; ++i) {
				const RE::ActiveEffect* ae = entries[i].get();
				if (!ae || !ae->effect) continue;
				const RE::EffectSetting* setting = ae->effect->effectSetting;
				if (setting && setting->GetFormID() == a_targetID) return true;
			}
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return false;
		}
		return false;
	}
}

bool HasMagicEffectCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !form.cachedForm) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor || !actor->currentProcess || !actor->currentProcess->middleHigh) return false;
	return ActiveEffectListHasSetting(&actor->currentProcess->middleHigh->activeEffects, form.cachedForm->GetFormID());
}

void HasMagicEffectCondition::InitializeImpl(const nlohmann::json& a_json) { form.Initialize(a_json); form.ResolveForm(); }
void HasMagicEffectCondition::SerializeImpl(nlohmann::json& a_json) const { form.Serialize(a_json); }

// IsWorn
bool IsWornCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !form.cachedForm || !a_refr->inventoryList) return false;
	uint32_t targetID = form.cachedForm->GetFormID();
	for (auto& item : a_refr->inventoryList->data) {
		if (item.object && item.object->GetFormID() == targetID) {
			for (auto* stack = item.stackData.get(); stack; stack = stack->nextStack.get()) {
				if (stack->IsEquipped()) return true;
			}
		}
	}
	return false;
}

void IsWornCondition::InitializeImpl(const nlohmann::json& a_json) { form.Initialize(a_json); form.ResolveForm(); }
void IsWornCondition::SerializeImpl(nlohmann::json& a_json) const { form.Serialize(a_json); }

// IsWornHasKeyword
void IsWornHasKeywordCondition::DrawEditWidgets(bool& a_dirty)
{
	if (UIFormPicker::DrawKeywordPicker("WornKW", editorID, a_dirty)) {
		if (!editorID.empty()) cachedKeyword = RE::TESForm::GetFormByEditorID<RE::BGSKeyword>(editorID);
	}
}

bool IsWornHasKeywordCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !LateResolveKeyword(cachedKeyword, editorID, "IsWornHasKeyword") ||
		!a_refr->inventoryList) return false;
	for (auto& item : a_refr->inventoryList->data) {
		if (!item.object) continue;
		for (auto* stack = item.stackData.get(); stack; stack = stack->nextStack.get()) {
			if (!stack->IsEquipped()) continue;
			RE::BGSKeywordForm* kwForm = nullptr;
			auto ft = item.object->GetFormType();
			if (ft == RE::ENUM_FORM_ID::kWEAP) {
				kwForm = static_cast<RE::BGSKeywordForm*>(static_cast<RE::TESObjectWEAP*>(item.object));
			} else if (ft == RE::ENUM_FORM_ID::kARMO) {
				kwForm = static_cast<RE::BGSKeywordForm*>(static_cast<RE::TESObjectARMO*>(item.object));
			}
			if (kwForm && kwForm->HasKeyword(cachedKeyword, nullptr)) return true;
		}
	}
	return false;
}

void IsWornHasKeywordCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("editorID")) {
		editorID = a_json["editorID"].get<std::string>();
		cachedKeyword = RE::TESForm::GetFormByEditorID<RE::BGSKeyword>(editorID);
	}
}

void IsWornHasKeywordCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["editorID"] = editorID;
}

// IsDoingFavor - retired, see Conditions.h. One log line per session, the
// first time a config that still names it is parsed.
void IsDoingFavorCondition::InitializeImpl(const nlohmann::json&)
{
	static std::atomic<bool> s_logged{ false };
	if (!s_logged.exchange(true)) {
		logger::warn("[OAR] Condition 'IsDoingFavor' is retired and always evaluates false. Remove it from your configs.");
	}
}

// IdleTime - time since actor last moved (uses packageIdleTimer)
std::string IdleTimeCondition::GetParameterString() const
{
	return std::format("idle {} {:.1f}s", ComparisonOpToString(comparison), numericValue.staticValue);
}

void IdleTimeCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##itOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##itVal", &numericValue.staticValue, 0, 0, "%.1f")) { a_dirty = true; }
}

bool IdleTimeCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor || !actor->currentProcess || !actor->currentProcess->middleHigh) return false;
	float idleTimer = actor->currentProcess->middleHigh->packageIdleTimer;
	return CompareValues(idleTimer, comparison, numericValue.GetValue(a_refr));
}

void IdleTimeCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void IdleTimeCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// CurrentTargetAngle
std::string CurrentTargetAngleCondition::GetParameterString() const
{
	return std::format("tgtAngle {} {:.0f}", ComparisonOpToString(comparison), numericValue.staticValue);
}

void CurrentTargetAngleCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##taOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##taVal", &numericValue.staticValue, 0, 0, "%.0f")) { a_dirty = true; }
}

bool CurrentTargetAngleCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	auto* actor = a_refr->As<RE::Actor>();
	if (!actor || !static_cast<bool>(actor->currentCombatTarget)) return false;
	auto targetPtr = actor->currentCombatTarget.get();
	if (!targetPtr) return false;
	auto& myPos = a_refr->data.location;
	auto& tgtPos = targetPtr->data.location;
	float dx = tgtPos.x - myPos.x;
	float dy = tgtPos.y - myPos.y;
	// Heading is clockwise from +Y, so the bearing is atan2(dx, dy)
	float angleToTarget = std::atan2(dx, dy) * (180.f / 3.14159265f);
	float myHeading = a_refr->data.angle.z * (180.f / 3.14159265f);
	float diff = angleToTarget - myHeading;
	while (diff > 180.f) diff -= 360.f;
	while (diff < -180.f) diff += 360.f;
	float absDiff = std::abs(diff);
	return CompareValues(absDiff, comparison, numericValue.GetValue(a_refr));
}

void CurrentTargetAngleCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void CurrentTargetAngleCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// FallDistance - drop in game units since the highest point of the current fall
std::string FallDistanceCondition::GetParameterString() const
{
	return std::format("fall {} {:.0f}", ComparisonOpToString(comparison), numericValue.staticValue);
}

void FallDistanceCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##fdOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##fdVal", &numericValue.staticValue, 0, 0, "%.0f")) { a_dirty = true; }
}

bool FallDistanceCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;
	const float fallDist = ConditionProbes::GetFallDistance(a_refr->As<RE::Actor>());
	return CompareValues(fallDist, comparison, numericValue.GetValue(a_refr));
}

void FallDistanceCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void FallDistanceCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

// IsQuestStageDone
std::string IsQuestStageDoneCondition::GetParameterString() const
{
	return std::format("{} stage {}", questForm.GetDisplayString(), stage);
}

void IsQuestStageDoneCondition::DrawEditWidgets(bool& a_dirty)
{
	questForm.DrawEditWidgets("Quest", a_dirty, RE::ENUM_FORM_ID::kQUST);
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputInt("Stage##qsd", &stage)) { a_dirty = true; }
}

bool IsQuestStageDoneCondition::EvaluateImpl(RE::TESObjectREFR*, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!questForm.cachedForm) return false;
	auto* quest = questForm.cachedForm->As<RE::TESQuest>();
	if (!quest) return false;
	return quest->currentStage >= static_cast<uint16_t>(stage);
}

void IsQuestStageDoneCondition::InitializeImpl(const nlohmann::json& a_json)
{
	questForm.Initialize(a_json);
	questForm.ResolveForm();
	if (a_json.contains("stage")) stage = a_json["stage"].get<int32_t>();
}

void IsQuestStageDoneCondition::SerializeImpl(nlohmann::json& a_json) const
{
	questForm.Serialize(a_json);
	a_json["stage"] = stage;
}

// ===== Animation Time Conditions =====

// Duration the clip-time conditions measure against. When the submod being
// evaluated ships its own file for this clip, that file's length is used
// whether or not it is installed yet: a rule such as "remaining > 0.05"
// then means the same thing before the swap, during it and after release.
// Reading the slot alone made the rule see the vanilla clip before the swap
// (a 1.83 s transition with "remaining > 1.0" never installed on a 0.6 s
// sprint loop, 2026-12-13). Without a submod, or when it ships no file for
// the clip, it is the animation in the slot, as before.
static float GetAnimDuration(RE::hkbClipGenerator* a_clipGen, const SubMod* a_subMod)
{
	if (!a_clipGen) return 0.0f;
	if (float own = 0.0f; a_subMod && GetSubModReplacementDuration(a_clipGen, a_subMod, own)) return own;
	auto* anim = a_clipGen->GetAnimation();
	return anim ? anim->duration : 0.0f;
}

bool AnimTimeRemainingCondition::EvaluateImpl(RE::TESObjectREFR*, RE::hkbClipGenerator* a_clipGen, const SubMod* a_parentSubMod) const
{
	if (!a_clipGen) return false;
	float duration = GetAnimDuration(a_clipGen, a_parentSubMod);
	if (duration <= 0.0f) return false;
	float localTime = a_clipGen->GetLocalTime();
	float remaining = duration - localTime;
	float compareVal = numericValue.GetValue(nullptr);
	return CompareValues(remaining, comparison, compareVal);
}

std::string AnimTimeRemainingCondition::GetParameterString() const
{
	return std::format("{} {:.2f}s", ComparisonOpToString(comparison), numericValue.staticValue);
}

void AnimTimeRemainingCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##atrOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(120);
	if (ImGui::InputFloat("Seconds##atr", &numericValue.staticValue, 0.05f, 0.1f, "%.2f")) { a_dirty = true; }
}

void AnimTimeRemainingCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void AnimTimeRemainingCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	nlohmann::json nv; numericValue.Serialize(nv); a_json["numericValue"] = nv;
}

bool AnimTimeElapsedCondition::EvaluateImpl(RE::TESObjectREFR*, RE::hkbClipGenerator* a_clipGen, const SubMod*) const
{
	if (!a_clipGen) return false;
	float localTime = a_clipGen->GetLocalTime();
	float compareVal = numericValue.GetValue(nullptr);
	return CompareValues(localTime, comparison, compareVal);
}

std::string AnimTimeElapsedCondition::GetParameterString() const
{
	return std::format("{} {:.2f}s", ComparisonOpToString(comparison), numericValue.staticValue);
}

void AnimTimeElapsedCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##ateOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(120);
	if (ImGui::InputFloat("Seconds##ate", &numericValue.staticValue, 0.05f, 0.1f, "%.2f")) { a_dirty = true; }
}

void AnimTimeElapsedCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void AnimTimeElapsedCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	nlohmann::json nv; numericValue.Serialize(nv); a_json["numericValue"] = nv;
}

bool AnimProgressCondition::EvaluateImpl(RE::TESObjectREFR*, RE::hkbClipGenerator* a_clipGen, const SubMod* a_parentSubMod) const
{
	if (!a_clipGen) return false;
	float duration = GetAnimDuration(a_clipGen, a_parentSubMod);
	if (duration <= 0.0f) return false;
	float progress = a_clipGen->GetLocalTime() / duration;
	float compareVal = numericValue.GetValue(nullptr);
	return CompareValues(progress, comparison, compareVal);
}

std::string AnimProgressCondition::GetParameterString() const
{
	return std::format("{} {:.0f}%", ComparisonOpToString(comparison), numericValue.staticValue * 100.f);
}

void AnimProgressCondition::DrawEditWidgets(bool& a_dirty)
{
	int compIdx = static_cast<int>(comparison);
	const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##apOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(120);
	if (ImGui::SliderFloat("Progress##ap", &numericValue.staticValue, 0.0f, 1.0f, "%.2f")) { a_dirty = true; }
}

void AnimProgressCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void AnimProgressCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	nlohmann::json nv; numericValue.Serialize(nv); a_json["numericValue"] = nv;
}

// ===== IsPlayingIdleAnimation =====

bool IsPlayingIdleAnimationCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr || !form.cachedForm) return false;

	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;

	auto* process = actor->currentProcess;
	if (!process || !process->middleHigh) return false;

	auto* currentIdle = process->middleHigh->currentIdle;
	if (!currentIdle) return false;

	return currentIdle->GetFormID() == form.cachedForm->GetFormID();
}

void IsPlayingIdleAnimationCondition::InitializeImpl(const nlohmann::json& a_json)
{
	form.Initialize(a_json);
	form.ResolveForm();
}

void IsPlayingIdleAnimationCondition::SerializeImpl(nlohmann::json& a_json) const
{
	form.Serialize(a_json);
}

// ===== IsPlayingAnyIdleAnimation =====

namespace
{
	// True if the idle (or any ancestor in its parent chain) belongs to a
	// flavor idle tree. The engine routes ambient flavor fidgets through the
	// dedicated ActionIdleFlavor default object, but neither the action nor a
	// flavor flag is reachable from the idle form at evaluate time — so this
	// keys off the data convention instead: every vanilla flavor idle tree
	// carries "Flavor" in its editor IDs including the roots (AnimFlavor*,
	// DogIdleFlavorRoot, FurnitureIdleFlavorRoot, ...; verified by scanning
	// Fallout4.esm EDIDs), and mod-added flavor idles parent into those
	// roots to be picked up by the flavor system at all.
	bool IsFlavorIdle(const RE::TESIdleForm* a_idle)
	{
		int guard = 0;  // parent chains are short; cap in case of a data cycle
		for (auto* idle = a_idle; idle && guard < 16; idle = idle->parentIdle, ++guard) {
			if (const char* edid = idle->formEditorID.c_str(); edid && *edid) {
				std::string lower(edid);
				std::ranges::transform(lower, lower.begin(),
					[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				if (lower.find("flavor") != std::string::npos) {
					return true;
				}
			}
		}
		return false;
	}
}

bool IsPlayingAnyIdleAnimationCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;

	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;

	auto* process = actor->currentProcess;
	if (!process || !process->middleHigh) return false;

	// currentIdle is only populated while a real TESIdleForm is being driven
	// through the AI process (PlayIdle / SetupSpecialIdle). Graph-internal
	// states (WPNIdleReady etc.) never set it, which is exactly the
	// distinction this condition exists to make.
	auto* currentIdle = process->middleHigh->currentIdle;
	if (!currentIdle) return false;

	// Ambient flavor fidgets also land in currentIdle; the user-facing
	// contract of this condition is "explicitly played idles only".
	return !IsFlavorIdle(currentIdle);
}

// ===== IsSeamlessInspectPlaying =====

namespace
{
	// SeamlessInspect's configuration: the list of plugin files whose idles
	// are treated as weapon inspects. Same file, same path resolution, and
	// same default as the SeamlessInspect DLL itself (see PluginTemplate/
	// SeamlessInspect-main/src/main.cpp): <gameexe>/Data/F4SE/Plugins/
	// SeamlessInspectMods.txt, one plugin filename per line, falling back to
	// Inspectweapons.esl when the file is missing or empty. Loaded once —
	// SeamlessInspect also only reads it at startup, so live edits are not a
	// scenario to track.
	const std::vector<std::string>& GetInspectPluginNames()
	{
		static const std::vector<std::string> s_names = [] {
			std::vector<std::string> result;
			wchar_t runtimePath[MAX_PATH];
			if (const auto len = ::GetModuleFileNameW(nullptr, runtimePath, MAX_PATH); len > 0 && len < MAX_PATH) {
				std::filesystem::path path(runtimePath);
				path = path.parent_path() / "Data" / "F4SE" / "Plugins" / "SeamlessInspectMods.txt";
				std::ifstream stream(path);
				std::string line;
				while (std::getline(stream, line)) {
					const auto first = line.find_first_not_of(" \t\r\n");
					if (first == std::string::npos) {
						continue;
					}
					const auto last = line.find_last_not_of(" \t\r\n");
					result.emplace_back(line.substr(first, last - first + 1));
				}
			}
			if (result.empty()) {
				result.emplace_back("Inspectweapons.esl");
			}
			logger::info("[OAR] IsSeamlessInspectPlaying: {} inspect plugin name(s) configured, first='{}'",
				result.size(), result.front());
			return result;
		}();
		return s_names;
	}

	// SeamlessInspect's inspect quest: FormID 0x805 in the inspect plugin.
	// The DLL sets it to stage 1 in its SetupSpecialIdle hook when an inspect
	// idle starts and back to 0 on IdleStop — stage 1 IS its own definition
	// of "seamless inspect active". Resolved once on first evaluation (game
	// data is loaded by then); a null result (plugin absent) is cached too.
	RE::TESQuest* GetInspectQuest()
	{
		static RE::TESQuest* s_quest = []() -> RE::TESQuest* {
			auto* dataHandler = RE::TESDataHandler::GetSingleton();
			if (!dataHandler) {
				return nullptr;
			}
			for (const auto& name : GetInspectPluginNames()) {
				if (auto* form = dataHandler->LookupForm(0x805, name)) {
					return form->As<RE::TESQuest>();
				}
			}
			return nullptr;
		}();
		return s_quest;
	}
}

bool IsSeamlessInspectPlayingCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!a_refr) return false;

	auto* actor = a_refr->As<RE::Actor>();
	if (!actor) return false;

	// Primary, per-actor check: the idle currently driven through the AI
	// process originates from one of the configured inspect plugins. This is
	// the same source-file test SeamlessInspect's SetupSpecialIdle hook uses
	// to decide an idle is an inspect.
	if (auto* process = actor->currentProcess; process && process->middleHigh) {
		if (auto* idle = process->middleHigh->currentIdle) {
			if (const auto* files = idle->sourceFiles.array) {
				for (auto* file : *files) {
					if (!file) continue;
					for (const auto& name : GetInspectPluginNames()) {
						if (_stricmp(name.c_str(), file->filename) == 0) {
							return true;
						}
					}
				}
			}
		}
	}

	// Boundary coverage: SeamlessInspect's own state flag. currentIdle can
	// clear a beat before the graph's IdleStop lands, while the quest stays
	// at stage 1 across that whole window. Quest state is global, so it is
	// only honored for the player — the only actor inspects run on.
	if (actor == RE::PlayerCharacter::GetSingleton()) {
		if (auto* quest = GetInspectQuest(); quest && quest->currentStage == 1) {
			return true;
		}
	}

	return false;
}

// =============================================================================
// Detection Conditions
// =============================================================================

namespace
{
	// Validates that a target actor is suitable for detection iteration
	bool ValidateDetectionTarget(RE::Actor* a_actor, RE::Actor* a_target)
	{
		if (!a_target || !a_actor) return false;
		if (a_target == a_actor) return false;
		// Check deleted flag (bit 5) and initially-disabled flag (bit 11)
		uint32_t flags = a_target->GetFormFlags();
		if (flags & ((1u << 5) | (1u << 11))) return false;
		if (a_target->IsDead(false)) return false;
		return true;
	}

	// Core detection loop shared by DetectedBy and Detects
	bool EvaluateDetection(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator* a_clipGen,
		const SubMod* a_sub, const ConditionSet& a_childConditions, bool a_isDetectedBy)
	{
		if (!a_refr) return false;
		auto* actor = a_refr->As<RE::Actor>();
		if (!actor) return false;

		auto* processLists = OAR_RE::ProcessLists::GetSingleton();
		if (!processLists) return false;

		// Collect actors that pass detection check
		auto checkActor = [&](RE::Actor* candidate) -> bool {
			if (!ValidateDetectionTarget(actor, candidate)) return false;

			RE::Actor* detector = a_isDetectedBy ? candidate : actor;
			RE::Actor* detectee = a_isDetectedBy ? actor : candidate;

			if (OAR_RE::RequestDetectionLevel(detector, detectee) <= 0)
				return false;

			// Set thread-local context for child-only conditions
			g_detectionTarget = candidate;
			g_detectionSource = actor;

			// Evaluate child conditions against the candidate
			bool childrenPass = a_childConditions.IsEmpty() ||
				a_childConditions.EvaluateAll(candidate->As<RE::TESObjectREFR>(), a_clipGen, a_sub);

			if (childrenPass) return true;
			return false;
		};

		// Iterate high-process actors
		for (auto& actorHandle : processLists->highActorHandles) {
			if (auto actorPtr = actorHandle.get()) {
				if (auto* target = actorPtr.get()) {
					if (checkActor(target)) {
						g_detectionTarget = nullptr;
						g_detectionSource = nullptr;
						return true;
					}
				}
			}
		}

		// Also check player (not always in high-process list)
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (player && checkActor(player)) {
			g_detectionTarget = nullptr;
			g_detectionSource = nullptr;
			return true;
		}

		g_detectionTarget = nullptr;
		g_detectionSource = nullptr;
		return false;
	}
}

// --- DetectedBy ---

bool DetectedByCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator* a_clipGen, const SubMod* a_sub) const
{
	return EvaluateDetection(a_refr, a_clipGen, a_sub, childConditions, true);
}

void DetectedByCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("conditions") && a_json["conditions"].is_array()) {
		for (const auto& condJson : a_json["conditions"]) {
			if (auto cond = CreateConditionFromJson(condJson)) {
				childConditions.AddCondition(std::move(cond));
			}
		}
	}
}

void DetectedByCondition::SerializeImpl(nlohmann::json& a_json) const
{
	auto& arr = a_json["conditions"];
	arr = nlohmann::json::array();
	for (const auto& cond : childConditions.GetConditions()) {
		nlohmann::json condJson;
		cond->Serialize(condJson);
		arr.push_back(condJson);
	}
}

// --- Detects ---

bool DetectsCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator* a_clipGen, const SubMod* a_sub) const
{
	return EvaluateDetection(a_refr, a_clipGen, a_sub, childConditions, false);
}

void DetectsCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("conditions") && a_json["conditions"].is_array()) {
		for (const auto& condJson : a_json["conditions"]) {
			if (auto cond = CreateConditionFromJson(condJson)) {
				childConditions.AddCondition(std::move(cond));
			}
		}
	}
}

void DetectsCondition::SerializeImpl(nlohmann::json& a_json) const
{
	auto& arr = a_json["conditions"];
	arr = nlohmann::json::array();
	for (const auto& cond : childConditions.GetConditions()) {
		nlohmann::json condJson;
		cond->Serialize(condJson);
		arr.push_back(condJson);
	}
}

// --- DetectionDistance ---

bool DetectionDistanceCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!g_detectionTarget || !g_detectionSource) return false;

	float distSq = OAR_RE::GetSquaredDistance(
		g_detectionSource->data.location,
		g_detectionTarget->data.location);

	float threshold = numericValue.GetValue(a_refr);
	// Compare squared distance against squared threshold to avoid sqrt
	return CompareValues(distSq, comparison, threshold * threshold);
}

void DetectionDistanceCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void DetectionDistanceCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

std::string DetectionDistanceCondition::GetParameterString() const
{
	return std::format("dist {} {}", ComparisonOperatorToString(comparison), numericValue.staticValue);
}

void DetectionDistanceCondition::DrawEditWidgets(bool& a_dirty)
{
	static const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	int compIdx = static_cast<int>(comparison);
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##ddOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##ddVal", &numericValue.staticValue, 0, 0, "%.0f")) { a_dirty = true; }
}

// --- DetectionRelationship ---

bool DetectionRelationshipCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!g_detectionTarget || !g_detectionSource) return false;

	auto* npc1 = g_detectionSource->GetNPC();
	auto* npc2 = g_detectionTarget->GetNPC();
	if (!npc1 || !npc2) return false;

	int32_t rank = OAR_RE::GetRelationshipRank(npc1, npc2);
	return CompareValues(static_cast<float>(rank), comparison, numericValue.GetValue(a_refr));
}

void DetectionRelationshipCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
}

void DetectionRelationshipCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
}

std::string DetectionRelationshipCondition::GetParameterString() const
{
	return std::format("rank {} {}", ComparisonOperatorToString(comparison), numericValue.staticValue);
}

void DetectionRelationshipCondition::DrawEditWidgets(bool& a_dirty)
{
	static const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	int compIdx = static_cast<int>(comparison);
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##drOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##drVal", &numericValue.staticValue, 0, 0, "%.0f")) { a_dirty = true; }
	ImGui::SameLine();
	ImGui::TextDisabled(UICommon::T("(-4=Archnemesis .. +4=Lover)"));
}

// --- DetectionAngle ---

bool DetectionAngleCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (!g_detectionTarget || !g_detectionSource) return false;

	RE::Actor* angleActor = swapActors ? g_detectionTarget : g_detectionSource;
	RE::Actor* targetActor = swapActors ? g_detectionSource : g_detectionTarget;

	// Actor's heading in degrees (data.angle.z is in radians)
	float actorAngle = angleActor->data.angle.z * (180.0f / static_cast<float>(std::numbers::pi));

	// Compute bearing from angleActor to targetActor
	float dx = targetActor->data.location.x - angleActor->data.location.x;
	float dy = targetActor->data.location.y - angleActor->data.location.y;
	float angleToTarget = std::atan2(dx, dy) * (180.0f / static_cast<float>(std::numbers::pi));
	if (angleToTarget < 0) angleToTarget += 360.0f;

	// Normalize actorAngle to 0-360
	if (actorAngle < 0) actorAngle += 360.0f;

	// Handle phase wrapping
	if (std::fabs(actorAngle - angleToTarget) > 180.0f) {
		if (actorAngle < angleToTarget)
			actorAngle += 360.0f;
		else
			angleToTarget += 360.0f;
	}

	bool targetOnRight = (actorAngle - angleToTarget) < 0;

	float relativeAngle = std::fabs(actorAngle - angleToTarget);
	if (relativeAngle > 180.0f) relativeAngle = 360.0f - relativeAngle;

	// Side filtering
	if (limitRight && !targetOnRight) return false;
	if (limitLeft && targetOnRight) return false;

	return CompareValues(relativeAngle, comparison, numericValue.GetValue(a_refr));
}

void DetectionAngleCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("swapActors")) swapActors = a_json["swapActors"].get<bool>();
	if (a_json.contains("comparison")) comparison = static_cast<ComparisonOperator>(a_json["comparison"].get<int32_t>());
	if (a_json.contains("numericValue")) numericValue.Initialize(a_json["numericValue"]);
	if (a_json.contains("limitRight")) limitRight = a_json["limitRight"].get<bool>();
	if (a_json.contains("limitLeft")) limitLeft = a_json["limitLeft"].get<bool>();
}

void DetectionAngleCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["swapActors"] = swapActors;
	a_json["comparison"] = static_cast<int32_t>(comparison);
	numericValue.Serialize(a_json["numericValue"]);
	a_json["limitRight"] = limitRight;
	a_json["limitLeft"] = limitLeft;
}

std::string DetectionAngleCondition::GetParameterString() const
{
	std::string s = std::format("angle {} {}", ComparisonOperatorToString(comparison), numericValue.staticValue);
	if (swapActors) s += " [swapped]";
	if (limitRight) s += " [R]";
	if (limitLeft) s += " [L]";
	return s;
}

void DetectionAngleCondition::DrawEditWidgets(bool& a_dirty)
{
	if (ImGui::Checkbox(UICommon::T("Swap perspective##da"), &swapActors)) a_dirty = true;
	ImGui::SameLine();
	static const char* ops[] = { "==", "!=", ">", ">=", "<", "<=" };
	int compIdx = static_cast<int>(comparison);
	ImGui::SetNextItemWidth(60);
	if (ImGui::Combo("##daOp", &compIdx, ops, 6)) { comparison = static_cast<ComparisonOperator>(compIdx); a_dirty = true; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80);
	if (ImGui::InputFloat("##daVal", &numericValue.staticValue, 0, 0, "%.1f")) { a_dirty = true; }
	if (ImGui::Checkbox(UICommon::T("Right only##da"), &limitRight)) a_dirty = true;
	ImGui::SameLine();
	if (ImGui::Checkbox(UICommon::T("Left only##da"), &limitLeft)) a_dirty = true;
}

// =============================================================================
// Dialogue Condition
// =============================================================================

bool DialogueCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	(void)a_refr;

	// Query current dialogue menu state
	auto* ui = RE::UI::GetSingleton();
	bool menuCurrentlyOpen = ui ? ui->GetMenuOpen(RE::BSFixedString("DialogueMenu")) : false;

	// Edge detection for transient states
	if (menuCurrentlyOpen && !prevMenuOpen) {
		dialogueStartedFlag = true;
		dialogueEndedFlag = false;
	}
	if (!menuCurrentlyOpen && prevMenuOpen) {
		dialogueEndedFlag = true;
		dialogueStartedFlag = false;
		playerChoseFlag = false;
	}
	prevMenuOpen = menuCurrentlyOpen;

	// Check MenuTopicManager for player choosing state
	bool playerCurrentlyChoosing = false;
	if (auto* mtm = OAR_RE::MenuTopicManager::GetSingleton()) {
		// When the menu is open and not shutting down, player is in dialogue.
		// canSkip being false often indicates waiting for player choice.
		playerCurrentlyChoosing = mtm->menuOpen && !mtm->canSkip && !mtm->shutMenu;
	}

	// Evaluate each enabled sub-check
	if (checkDialogueActive && !menuCurrentlyOpen) return false;
	if (checkDialogueStarted && !dialogueStartedFlag) return false;
	if (checkPlayerChoosing && !playerCurrentlyChoosing) return false;
	if (checkPlayerChose && !playerChoseFlag) return false;
	if (checkDialogueEnded && !dialogueEndedFlag) return false;

	// Clear one-shot flags after they've been consumed
	if (checkDialogueStarted && dialogueStartedFlag) dialogueStartedFlag = false;
	if (checkDialogueEnded && dialogueEndedFlag) dialogueEndedFlag = false;

	// At least one sub-check must be enabled for the condition to be meaningful
	return checkDialogueActive || checkDialogueStarted || checkPlayerChoosing ||
		checkPlayerChose || checkDialogueEnded;
}

void DialogueCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("dialogueActive")) checkDialogueActive = a_json["dialogueActive"].get<bool>();
	if (a_json.contains("dialogueStarted")) checkDialogueStarted = a_json["dialogueStarted"].get<bool>();
	if (a_json.contains("playerChoosing")) checkPlayerChoosing = a_json["playerChoosing"].get<bool>();
	if (a_json.contains("playerChose")) checkPlayerChose = a_json["playerChose"].get<bool>();
	if (a_json.contains("dialogueEnded")) checkDialogueEnded = a_json["dialogueEnded"].get<bool>();
}

void DialogueCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["dialogueActive"] = checkDialogueActive;
	a_json["dialogueStarted"] = checkDialogueStarted;
	a_json["playerChoosing"] = checkPlayerChoosing;
	a_json["playerChose"] = checkPlayerChose;
	a_json["dialogueEnded"] = checkDialogueEnded;
}

std::string DialogueCondition::GetParameterString() const
{
	std::string s;
	if (checkDialogueActive) s += "active ";
	if (checkDialogueStarted) s += "started ";
	if (checkPlayerChoosing) s += "choosing ";
	if (checkPlayerChose) s += "chose ";
	if (checkDialogueEnded) s += "ended ";
	if (s.empty()) s = "(none)";
	return s;
}

void DialogueCondition::DrawEditWidgets(bool& a_dirty)
{
	if (ImGui::Checkbox(UICommon::T("Dialogue Active"), &checkDialogueActive)) a_dirty = true;
	if (ImGui::Checkbox(UICommon::T("Dialogue Started (edge)"), &checkDialogueStarted)) a_dirty = true;
	if (ImGui::Checkbox(UICommon::T("Player Choosing"), &checkPlayerChoosing)) a_dirty = true;
	if (ImGui::Checkbox(UICommon::T("Player Chose (edge)"), &checkPlayerChose)) a_dirty = true;
	if (ImGui::Checkbox(UICommon::T("Dialogue Ended (edge)"), &checkDialogueEnded)) a_dirty = true;
}

// =============================================================================
// Math Statement Condition
// =============================================================================

// Simple expression evaluator that handles basic math operators and comparisons.
// Supports: +, -, *, /, >, <, >=, <=, ==, !=, and, or, not
// Variables are resolved via the MathVariable vector.
namespace MathEval
{
	struct Token
	{
		enum class Type { Number, Variable, Op, LParen, RParen, End };
		Type type;
		double value{ 0.0 };
		std::string name;
		char op{ 0 };
	};

	class Tokenizer
	{
	public:
		Tokenizer(const std::string& expr) : src(expr), pos(0) {}

		Token Next()
		{
			SkipWhitespace();
			if (pos >= src.size()) return { Token::Type::End };

			char c = src[pos];

			// Numbers
			if (std::isdigit(c) || (c == '.' && pos + 1 < src.size() && std::isdigit(src[pos + 1]))) {
				return ReadNumber();
			}

			// Identifiers (variables and keywords)
			if (std::isalpha(c) || c == '_') {
				return ReadIdentifier();
			}

			// Two-character operators
			if (pos + 1 < src.size()) {
				std::string two = src.substr(pos, 2);
				if (two == ">=" || two == "<=" || two == "==" || two == "!=") {
					pos += 2;
					return { Token::Type::Op, 0.0, "", two[0] == '>' ? 'G' : two[0] == '<' ? 'L' : two[0] == '=' ? 'E' : 'N' };
				}
			}

			// Single-character operators
			if (c == '+' || c == '-' || c == '*' || c == '/' || c == '>' || c == '<') {
				pos++;
				return { Token::Type::Op, 0.0, "", c };
			}

			if (c == '(') { pos++; return { Token::Type::LParen }; }
			if (c == ')') { pos++; return { Token::Type::RParen }; }

			// Unknown character — skip
			pos++;
			return Next();
		}

	private:
		void SkipWhitespace() { while (pos < src.size() && std::isspace(src[pos])) pos++; }

		Token ReadNumber()
		{
			size_t start = pos;
			while (pos < src.size() && (std::isdigit(src[pos]) || src[pos] == '.')) pos++;
			double val = std::stod(src.substr(start, pos - start));
			return { Token::Type::Number, val };
		}

		Token ReadIdentifier()
		{
			size_t start = pos;
			while (pos < src.size() && (std::isalnum(src[pos]) || src[pos] == '_')) pos++;
			std::string id = src.substr(start, pos - start);

			// Keywords
			if (id == "and") return { Token::Type::Op, 0.0, "", '&' };
			if (id == "or") return { Token::Type::Op, 0.0, "", '|' };
			if (id == "not") return { Token::Type::Op, 0.0, "", '!' };

			return { Token::Type::Variable, 0.0, id };
		}

		std::string src;
		size_t pos;
	};

	// Recursive descent parser with operator precedence
	class Parser
	{
	public:
		Parser(const std::string& expr, const std::unordered_map<std::string, double>& vars)
			: tokenizer(expr), variables(vars)
		{
			current = tokenizer.Next();
		}

		double Parse() { return ParseOr(); }

	private:
		double ParseOr()
		{
			double left = ParseAnd();
			while (current.type == Token::Type::Op && current.op == '|') {
				Advance();
				double right = ParseAnd();
				left = (left != 0.0 || right != 0.0) ? 1.0 : 0.0;
			}
			return left;
		}

		double ParseAnd()
		{
			double left = ParseComparison();
			while (current.type == Token::Type::Op && current.op == '&') {
				Advance();
				double right = ParseComparison();
				left = (left != 0.0 && right != 0.0) ? 1.0 : 0.0;
			}
			return left;
		}

		double ParseComparison()
		{
			double left = ParseAddSub();
			while (current.type == Token::Type::Op &&
				(current.op == '>' || current.op == '<' || current.op == 'G' ||
					current.op == 'L' || current.op == 'E' || current.op == 'N')) {
				char op = current.op;
				Advance();
				double right = ParseAddSub();
				switch (op) {
				case '>': left = left > right ? 1.0 : 0.0; break;
				case '<': left = left < right ? 1.0 : 0.0; break;
				case 'G': left = left >= right ? 1.0 : 0.0; break; // >=
				case 'L': left = left <= right ? 1.0 : 0.0; break; // <=
				case 'E': left = (std::abs(left - right) < 0.0001) ? 1.0 : 0.0; break; // ==
				case 'N': left = (std::abs(left - right) >= 0.0001) ? 1.0 : 0.0; break; // !=
				}
			}
			return left;
		}

		double ParseAddSub()
		{
			double left = ParseMulDiv();
			while (current.type == Token::Type::Op && (current.op == '+' || current.op == '-')) {
				char op = current.op;
				Advance();
				double right = ParseMulDiv();
				left = (op == '+') ? left + right : left - right;
			}
			return left;
		}

		double ParseMulDiv()
		{
			double left = ParseUnary();
			while (current.type == Token::Type::Op && (current.op == '*' || current.op == '/')) {
				char op = current.op;
				Advance();
				double right = ParseUnary();
				if (op == '*') left *= right;
				else left = (right != 0.0) ? left / right : 0.0;
			}
			return left;
		}

		double ParseUnary()
		{
			if (current.type == Token::Type::Op && current.op == '-') {
				Advance();
				return -ParseUnary();
			}
			if (current.type == Token::Type::Op && current.op == '!') {
				Advance();
				return ParseUnary() == 0.0 ? 1.0 : 0.0;
			}
			return ParsePrimary();
		}

		double ParsePrimary()
		{
			if (current.type == Token::Type::Number) {
				double val = current.value;
				Advance();
				return val;
			}
			if (current.type == Token::Type::Variable) {
				std::string name = current.name;
				Advance();
				auto it = variables.find(name);
				return it != variables.end() ? it->second : 0.0;
			}
			if (current.type == Token::Type::LParen) {
				Advance();
				double val = ParseOr();
				if (current.type == Token::Type::RParen) Advance();
				return val;
			}
			return 0.0;
		}

		void Advance() { current = tokenizer.Next(); }

		Tokenizer tokenizer;
		Token current;
		const std::unordered_map<std::string, double>& variables;
	};

	inline double Evaluate(const std::string& expr, const std::unordered_map<std::string, double>& vars)
	{
		Parser parser(expr, vars);
		return parser.Parse();
	}
}

bool MathStatementCondition::EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator*, const SubMod*) const
{
	if (expression.empty()) return false;

	// Build variable map from current values
	std::unordered_map<std::string, double> varMap;
	for (const auto& var : variables) {
		varMap[var.name] = static_cast<double>(var.numericValue.GetValue(a_refr));
	}

	double result = MathEval::Evaluate(expression, varMap);
	return result != 0.0;
}

void MathStatementCondition::InitializeImpl(const nlohmann::json& a_json)
{
	if (a_json.contains("expression")) expression = a_json["expression"].get<std::string>();
	if (a_json.contains("variables") && a_json["variables"].is_array()) {
		for (const auto& varJson : a_json["variables"]) {
			MathVariable mv;
			if (varJson.contains("name")) mv.name = varJson["name"].get<std::string>();
			if (varJson.contains("numericValue")) mv.numericValue.Initialize(varJson["numericValue"]);
			variables.push_back(std::move(mv));
		}
	}
}

void MathStatementCondition::SerializeImpl(nlohmann::json& a_json) const
{
	a_json["expression"] = expression;
	auto& arr = a_json["variables"];
	arr = nlohmann::json::array();
	for (const auto& var : variables) {
		nlohmann::json varJson;
		varJson["name"] = var.name;
		var.numericValue.Serialize(varJson["numericValue"]);
		arr.push_back(varJson);
	}
}

std::string MathStatementCondition::GetParameterString() const
{
	if (expression.empty()) return "(empty expression)";
	return expression;
}

void MathStatementCondition::DrawEditWidgets(bool& a_dirty)
{
	// Expression input
	static char exprBuf[512];
	strncpy_s(exprBuf, expression.c_str(), sizeof(exprBuf) - 1);
	ImGui::Text(UICommon::T("Expression:"));
	ImGui::SetNextItemWidth(-1);
	if (ImGui::InputText("##mathExpr", exprBuf, sizeof(exprBuf))) {
		expression = exprBuf;
		a_dirty = true;
	}

	ImGui::Separator();
	ImGui::Text(UICommon::T("Variables:"));

	// Existing variables
	int removeIdx = -1;
	for (int i = 0; i < static_cast<int>(variables.size()); i++) {
		ImGui::PushID(i);
		auto& var = variables[i];

		static char nameBuf[64];
		strncpy_s(nameBuf, var.name.c_str(), sizeof(nameBuf) - 1);
		ImGui::SetNextItemWidth(80);
		if (ImGui::InputText("##vname", nameBuf, sizeof(nameBuf))) {
			var.name = nameBuf;
			a_dirty = true;
		}
		ImGui::SameLine();
		ImGui::SetNextItemWidth(80);
		if (ImGui::InputFloat("##vval", &var.numericValue.staticValue, 0, 0, "%.2f")) {
			a_dirty = true;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("X##vdel")) {
			removeIdx = i;
			a_dirty = true;
		}
		ImGui::PopID();
	}

	if (removeIdx >= 0) {
		variables.erase(variables.begin() + removeIdx);
	}

	// Add variable button
	if (ImGui::SmallButton(UICommon::T("+ Add Variable"))) {
		MathVariable mv;
		mv.name = std::format("v{}", variables.size());
		variables.push_back(std::move(mv));
		a_dirty = true;
	}
}

// ===== Factory Registration =====

void RegisterAllConditions()
{
	auto* factory = ConditionFactory::GetSingleton();
	factory->Register("IsForm", [] { return std::make_unique<IsFormCondition>(); });
	factory->Register("IsActorBase", [] { return std::make_unique<IsActorBaseCondition>(); });
	factory->Register("IsRace", [] { return std::make_unique<IsRaceCondition>(); });
	factory->Register("IsFemale", [] { return std::make_unique<IsFemaleCondition>(); });
	factory->Register("IsWeaponDrawn", [] { return std::make_unique<IsWeaponDrawnCondition>(); });
	factory->Register("IsInCombat", [] { return std::make_unique<IsInCombatCondition>(); });
	factory->Register("IsSprinting", [] { return std::make_unique<IsSprintingCondition>(); });
	factory->Register("IsFirstPerson", [] { return std::make_unique<IsFirstPersonCondition>(); });
	factory->Register("IsThirdPerson", [] { return std::make_unique<IsThirdPersonCondition>(); });
	factory->Register("IsInAir", [] { return std::make_unique<IsInAirCondition>(); });
	factory->Register("HasKeyword", [] { return std::make_unique<HasKeywordCondition>(); });
	factory->Register("IsInFaction", [] { return std::make_unique<IsInFactionCondition>(); });
	factory->Register("Random", [] { return std::make_unique<RandomCondition>(); });
	factory->Register("Level", [] { return std::make_unique<LevelCondition>(); });
	factory->Register("OR", [] { return std::make_unique<ORCondition>(); });
	factory->Register("AND", [] { return std::make_unique<ANDCondition>(); });
	factory->Register("IsEquippedType", [] { return std::make_unique<IsEquippedTypeCondition>(); });
	factory->Register("IsWeaponType", [] { return std::make_unique<IsWeaponTypeCondition>(); });
	factory->Register("IsInPowerArmor", [] { return std::make_unique<IsInPowerArmorCondition>(); });
	factory->Register("IsSneaking", [] { return std::make_unique<IsSneakingCondition>(); });
	factory->Register("CurrentWeather", [] { return std::make_unique<CurrentWeatherCondition>(); });
	factory->Register("IsADS", [] { return std::make_unique<IsADSCondition>(); });
	factory->Register("CompareActorValue", [] { return std::make_unique<CompareActorValueCondition>(); });
	factory->Register("CurrentMagazineAmmo", [] { return std::make_unique<CurrentMagazineAmmoCondition>(); });
	factory->Register("IsEquippedHasKeyword", [] { return std::make_unique<IsEquippedHasKeywordCondition>(); });
	factory->Register("IsEquipped", [] { return std::make_unique<IsEquippedCondition>(); });
	factory->Register("XOR", [] { return std::make_unique<XORCondition>(); });
	factory->Register("IsChild", [] { return std::make_unique<IsChildCondition>(); });
	factory->Register("IsPlayerTeammate", [] { return std::make_unique<IsPlayerTeammateCondition>(); });
	factory->Register("IsTalking", [] { return std::make_unique<IsTalkingCondition>(); });
	factory->Register("IsAttacking", [] { return std::make_unique<IsAttackingCondition>(); });
	factory->Register("IsReloading", [] { return std::make_unique<IsReloadingCondition>(); });
	factory->Register("IsFiring", [] { return std::make_unique<IsFiringCondition>(); });
	factory->Register("IsDryFiring", [] { return std::make_unique<IsDryFiringCondition>(); });
	factory->Register("IsButtonHeld", [] { return std::make_unique<IsButtonHeldCondition>(); });
	factory->Register("IsBlocking", [] { return std::make_unique<IsBlockingCondition>(); });
	factory->Register("IsRunning", [] { return std::make_unique<IsRunningCondition>(); });
	factory->Register("IsInInterior", [] { return std::make_unique<IsInInteriorCondition>(); });
	factory->Register("IsWorldSpace", [] { return std::make_unique<IsWorldSpaceCondition>(); });
	factory->Register("IsParentCell", [] { return std::make_unique<IsParentCellCondition>(); });
	factory->Register("IsInLocation", [] { return std::make_unique<IsInLocationCondition>(); });
	factory->Register("HasPerk", [] { return std::make_unique<HasPerkCondition>(); });
	factory->Register("HasSpell", [] { return std::make_unique<HasSpellCondition>(); });
	factory->Register("Scale", [] { return std::make_unique<ScaleCondition>(); });
	factory->Register("CurrentGameTime", [] { return std::make_unique<CurrentGameTimeCondition>(); });
	factory->Register("FactionRank", [] { return std::make_unique<FactionRankCondition>(); });
	factory->Register("CrimeGold", [] { return std::make_unique<CrimeGoldCondition>(); });
	factory->Register("LifeState", [] { return std::make_unique<LifeStateCondition>(); });
	factory->Register("SitSleepState", [] { return std::make_unique<SitSleepStateCondition>(); });
	factory->Register("HasTarget", [] { return std::make_unique<HasTargetCondition>(); });
	factory->Register("CurrentTargetDistance", [] { return std::make_unique<CurrentTargetDistanceCondition>(); });
	factory->Register("IsMovementDirection", [] { return std::make_unique<IsMovementDirectionCondition>(); });
	factory->Register("IsCombatState", [] { return std::make_unique<IsCombatStateCondition>(); });
	factory->Register("HasGraphVariable", [] { return std::make_unique<HasGraphVariableCondition>(); });
	factory->Register("IsReplacerEnabled", [] { return std::make_unique<IsReplacerEnabledCondition>(); });
	factory->Register("MovementSpeed", [] { return std::make_unique<MovementSpeedCondition>(); });
	factory->Register("IsSwimming", [] { return std::make_unique<IsSwimmingCondition>(); });
	factory->Register("IsOverEncumbered", [] { return std::make_unique<IsOverEncumberedCondition>(); });
	factory->Register("LocationHasKeyword", [] { return std::make_unique<LocationHasKeywordCondition>(); });
	factory->Register("LocationCleared", [] { return std::make_unique<LocationClearedCondition>(); });
	factory->Register("LightLevel", [] { return std::make_unique<LightLevelCondition>(); });
	factory->Register("SurfaceMaterial", [] { return std::make_unique<SurfaceMaterialCondition>(); });
	factory->Register("MovementSurfaceAngle", [] { return std::make_unique<MovementSurfaceAngleCondition>(); });
	factory->Register("IsOnStairs", [] { return std::make_unique<IsOnStairsCondition>(); });
	factory->Register("WindSpeed", [] { return std::make_unique<WindSpeedCondition>(); });
	factory->Register("WindAngleDifference", [] { return std::make_unique<WindAngleDifferenceCondition>(); });
	factory->Register("IsTrespassing", [] { return std::make_unique<IsTrespassingCondition>(); });
	factory->Register("IsCurrentPackage", [] { return std::make_unique<IsCurrentPackageCondition>(); });
	factory->Register("IsInScene", [] { return std::make_unique<IsInSceneCondition>(); });
	factory->Register("CurrentFurniture", [] { return std::make_unique<CurrentFurnitureCondition>(); });
	factory->Register("TARGET", [] { return std::make_unique<TargetConditionWrapper>(); });
	factory->Register("PLAYER", [] { return std::make_unique<PlayerConditionWrapper>(); });
	factory->Register("IsUnique", [] { return std::make_unique<IsUniqueCondition>(); });
	factory->Register("IsSummoned", [] { return std::make_unique<IsSummonedCondition>(); });
	factory->Register("IsGhost", [] { return std::make_unique<IsGhostCondition>(); });
	factory->Register("IsGreetingPlayer", [] { return std::make_unique<IsGreetingPlayerCondition>(); });
	factory->Register("IsGuard", [] { return std::make_unique<IsGuardCondition>(); });
	factory->Register("Height", [] { return std::make_unique<HeightCondition>(); });
	factory->Register("Weight", [] { return std::make_unique<WeightCondition>(); });
	factory->Register("InventoryCount", [] { return std::make_unique<InventoryCountCondition>(); });
	factory->Register("EquippedObjectWeight", [] { return std::make_unique<EquippedObjectWeightCondition>(); });
	factory->Register("InventoryWeight", [] { return std::make_unique<InventoryWeightCondition>(); });
	factory->Register("SubmergeLevel", [] { return std::make_unique<SubmergeLevelCondition>(); });
	factory->Register("HasMagicEffect", [] { return std::make_unique<HasMagicEffectCondition>(); });
	factory->Register("IsWorn", [] { return std::make_unique<IsWornCondition>(); });
	factory->Register("IsWornHasKeyword", [] { return std::make_unique<IsWornHasKeywordCondition>(); });
	// Retired: parse-only, hidden from the editor, always false.
	factory->RegisterHidden("IsDoingFavor", [] { return std::make_unique<IsDoingFavorCondition>(); });
	factory->Register("IdleTime", [] { return std::make_unique<IdleTimeCondition>(); });
	factory->Register("CurrentTargetAngle", [] { return std::make_unique<CurrentTargetAngleCondition>(); });
	factory->Register("FallDistance", [] { return std::make_unique<FallDistanceCondition>(); });
	factory->Register("IsQuestStageDone", [] { return std::make_unique<IsQuestStageDoneCondition>(); });
	factory->Register("AnimTimeRemaining", [] { return std::make_unique<AnimTimeRemainingCondition>(); });
	factory->Register("AnimTimeElapsed", [] { return std::make_unique<AnimTimeElapsedCondition>(); });
	factory->Register("AnimProgress", [] { return std::make_unique<AnimProgressCondition>(); });
	factory->Register("IsPlayingIdleAnimation", [] { return std::make_unique<IsPlayingIdleAnimationCondition>(); });
	factory->Register("IsPlayingAnyIdleAnimation", [] { return std::make_unique<IsPlayingAnyIdleAnimationCondition>(); });
	factory->Register("IsSeamlessInspectPlaying", [] { return std::make_unique<IsSeamlessInspectPlayingCondition>(); });

	// Detection conditions (ported from Skyrim OAR Detection Conditions plugin)
	factory->Register("DetectedBy", [] { return std::make_unique<DetectedByCondition>(); });
	factory->Register("Detects", [] { return std::make_unique<DetectsCondition>(); });
	factory->Register("DetectionDistance", [] { return std::make_unique<DetectionDistanceCondition>(); });
	factory->Register("DetectionRelationship", [] { return std::make_unique<DetectionRelationshipCondition>(); });
	factory->Register("DetectionAngle", [] { return std::make_unique<DetectionAngleCondition>(); });

	// Dialogue condition (ported from Skyrim OAR Dialogue Conditions plugin)
	factory->Register("Dialogue", [] { return std::make_unique<DialogueCondition>(); });

	// Math condition (ported from Skyrim OAR Math plugin)
	factory->Register("MathStatement", [] { return std::make_unique<MathStatementCondition>(); });

	logger::info("[OAR] Registered {} condition types", factory->GetAllFactories().size());
}

std::unique_ptr<ICondition> CreateConditionFromJson(const nlohmann::json& a_json)
{
	if (!a_json.contains("condition")) {
		logger::warn("[OAR] JSON condition missing 'condition' key");
		return nullptr;
	}

	std::string condName = a_json["condition"].get<std::string>();
	auto condition = ConditionFactory::GetSingleton()->Create(condName);

	if (!condition) {
		logger::warn("[OAR] Unknown condition type: '{}'", condName);
		return nullptr;
	}

	try {
		condition->Initialize(a_json);
	} catch (const std::exception& e) {
		logger::error("[OAR] Failed to initialize condition '{}': {}", condName, e.what());
		return nullptr;
	}

	return condition;
}
