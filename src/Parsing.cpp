#include "Parsing.h"
#include "ReplacerMods.h"
#include "ReplacementAnimation.h"
#include "Conditions.h"
#include "BaseConditions.h"
#include "OpenAnimationReplacer.h"
#include "Settings.h"
#include "Variants.h"
#include "Utils.h"
#include "BA2Archive.h"
#include "AnimationCache.h"

namespace Parsing
{
	static constexpr std::string_view kOarFolderName = "OpenAnimationReplacer";

	// Running count of submods created purely from an archived config (no loose
	// dir of the same name). Reset at the start of each ParseAllMods; incremented
	// wherever ParseReplacerMod builds an archive-only submod (both the loose pass,
	// for mixed mods, and the archive-only mod pass). Reported in the summary line.
	static int s_archiveOnlySubModCount = 0;

	// Parse JSON from an in-memory string (archived config bytes), mirroring
	// LoadJsonFile's tolerant settings (no exceptions, allow comments). On error
	// returns a null json; callers guard via is_object() in the *FromJson cores.
	static nlohmann::json ParseJsonString(const std::string& a_text, const std::string& a_identity)
	{
		try {
			auto json = nlohmann::json::parse(a_text, nullptr, false, true);
			if (json.is_discarded()) {
				logger::warn("[OAR] Failed to parse archived JSON: '{}'", a_identity);
				return nlohmann::json();
			}
			return json;
		} catch (const std::exception& e) {
			logger::error("[OAR] Error parsing archived JSON '{}': {}", a_identity, e.what());
			return nlohmann::json();
		}
	}

	// Mirrors ExtractAnimSuffix in Hooks.cpp: extracts the cache key from a full normalized path
	static std::string PathToAnimSuffix(const std::string& a_normalizedPath)
	{
		auto lower = a_normalizedPath;
		std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		std::ranges::replace(lower, '/', '\\');

		auto pos = lower.find("animations\\");
		if (pos != std::string::npos) {
			auto suffix = lower.substr(pos + 11);
			auto dot = suffix.rfind('.');
			if (dot != std::string::npos) suffix = suffix.substr(0, dot);
			return suffix;
		}

		auto dot = lower.rfind('.');
		if (dot != std::string::npos) lower = lower.substr(0, dot);
		auto lastSep = lower.rfind('\\');
		if (lastSep != std::string::npos && lastSep > 0) {
			auto prevSep = lower.rfind('\\', lastSep - 1);
			if (prevSep != std::string::npos)
				return lower.substr(prevSep + 1);
		}
		return lower;
	}

	// Accepts the curve name as a string ("linear", "hermiteCubic", ...).
	// Unknown values fall back to the default rather than failing the whole
	// config — a typo should cost the curve, not the submod.
	static BlendCurve ParseBlendCurve(const nlohmann::json& a_value)
	{
		if (!a_value.is_string()) return BlendCurve::kQuadratic;
		auto name = a_value.get<std::string>();
		std::ranges::transform(name, name.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });

		if (name == "linear") return BlendCurve::kLinear;
		if (name == "quadratic" || name == "quad") return BlendCurve::kQuadratic;
		if (name == "cubic") return BlendCurve::kCubic;
		if (name == "hermitecubic" || name == "hermite" || name == "smoothstep")
			return BlendCurve::kHermiteCubic;
		if (name == "sinusoidal" || name == "sine" || name == "sin")
			return BlendCurve::kSinusoidal;
		if (name == "exponential" || name == "expo" || name == "exp")
			return BlendCurve::kExponential;

		logger::warn("[OAR] Unknown blendCurve '{}' — using quadratic", name);
		return BlendCurve::kQuadratic;
	}

	static std::filesystem::path ExtractPathAfterMeshes(const std::filesystem::path& a_fullPath)
	{
		auto pathStr = a_fullPath.string();
		std::string lower = pathStr;
		std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

		for (auto sep : { "meshes\\", "meshes/" }) {
			auto pos = lower.rfind(sep);
			if (pos != std::string::npos) {
				auto after = pathStr.substr(pos + strlen(sep));
				if (!after.empty()) return std::filesystem::path(after);
			}
		}

		return a_fullPath.filename();
	}

	static void ScanDirectoryForOAR(const std::filesystem::path& a_searchRoot,
		const std::filesystem::path& a_meshesBase, int& a_modCount, int& a_subModCount, int& a_animCount,
		const OAR::BA2::Index* a_archiveIndex)
	{
		if (!std::filesystem::exists(a_searchRoot)) return;

		try {
			for (auto& entry : std::filesystem::recursive_directory_iterator(a_searchRoot,
				std::filesystem::directory_options::skip_permission_denied))
			{
				if (!entry.is_directory()) continue;
				if (entry.path().filename().string() != kOarFolderName) continue;

				auto meshesPrefix = ExtractPathAfterMeshes(entry.path().parent_path());

				for (auto& modEntry : std::filesystem::directory_iterator(entry.path(),
					std::filesystem::directory_options::skip_permission_denied))
				{
					if (!modEntry.is_directory()) continue;

					try {
						auto mod = ParseReplacerMod(modEntry.path(), meshesPrefix, a_archiveIndex);
						if (mod) {
							for (const auto& sub : mod->GetSubMods()) {
								a_subModCount++;
								a_animCount += static_cast<int>(sub->GetReplacementAnimations().size());
							}
							a_modCount++;
							OpenAnimationReplacer::GetSingleton()->AddReplacerMod(std::move(mod));
						}
					} catch (const std::exception& e) {
						logger::error("[OAR] Error parsing mod at '{}': {}", modEntry.path().string(), e.what());
					}
				}
			}
		} catch (const std::filesystem::filesystem_error& e) {
			logger::error("[OAR] Filesystem error scanning '{}': {}", a_searchRoot.string(), e.what());
		}
	}

	// Collects the lowercased stems (filename without extension) of every plugin active
	// in the current load order, including light (ESL) plugins. The BA2 index uses this
	// set to skip archives whose owning plugin is not loaded - archives the game's own
	// resource layer never registers. Reading TESDataHandler's compiled file collection
	// is a settled-data-structure lookup; unlike probing the resource manager it does not
	// race the startup BA2 registration this parse runs alongside. Returns an empty set
	// when the data handler is unavailable, which leaves the index ungated (legacy scan).
	static std::unordered_set<std::string> CollectRegisteredArchiveOwners()
	{
		std::unordered_set<std::string> owners;

		auto* dataHandler = RE::TESDataHandler::GetSingleton();
		if (!dataHandler) {
			return owners;
		}

		auto addStem = [&owners](const char* a_fileName) {
			if (!a_fileName || a_fileName[0] == '\0') {
				return;
			}
			std::string stem(a_fileName);
			if (const auto dot = stem.find_last_of('.'); dot != std::string::npos) {
				stem.erase(dot);
			}
			std::ranges::transform(stem, stem.begin(), [](unsigned char c) {
				return static_cast<char>(std::tolower(c));
			});
			if (!stem.empty()) {
				owners.insert(std::move(stem));
			}
		};

		for (auto* file : dataHandler->compiledFileCollection.files) {
			if (file) {
				addStem(file->filename);
			}
		}
		for (auto* file : dataHandler->compiledFileCollection.smallFiles) {
			if (file) {
				addStem(file->filename);
			}
		}

		return owners;
	}

	// Tactical Reload layout, read where the weapon mod put it: a WPNReloadReserve.hkx (some packs:
	// WPNReloadTactical.hkx) beside a WPNReload.hkx becomes a replacement of that reload while the player's
	// magazine is not empty. One built-in sub-mod per file: the hooks and the animation cache identify a
	// replacement by its sub-mod in several places, and both views share a suffix. Candidate selection ties
	// each file to the reload beside it (Hooks.cpp, ReserveReloadMatch); the conditions here only say when. Converted OAR packs keep winning through their higher priority.
	// Limit: only the same-folder pair is handled; a weapon whose reserve reload lives in another of its
	// subgraph folders is not found.
	static void AddReserveReloadMod(const std::filesystem::path& a_meshesPath, const OAR::BA2::Index& a_archiveIndex,
		int& a_modCount, int& a_subModCount, int& a_animCount)
	{
		if (!Settings::GetSingleton()->bAutoReserveReloads) return;

		static constexpr std::string_view kLeaves[] = { "\\wpnreloadreserve.hkx", "\\wpnreloadtactical.hkx" };
		static constexpr std::string_view kMeshes = "meshes\\";
		struct Source
		{
			int rank;                    // loose before archived, Reserve before Tactical
			std::filesystem::path disk;  // empty when archived
			std::string dataRel;         // "meshes\actors\...\wpnreloadreserve.hkx", lowercase
		};
		std::map<std::string, Source> found;  // reload it replaces (after Meshes\, lowercase) -> reserve file

		auto consider = [&](const std::string& a_dataRel, const std::filesystem::path& a_disk) {
			for (int leaf = 0; leaf < 2; ++leaf) {
				if (!a_dataRel.ends_with(kLeaves[leaf])) continue;
				if (!a_dataRel.starts_with("meshes\\actors\\") ||
					a_dataRel.find("\\animations\\") == std::string::npos ||
					a_dataRel.find("\\openanimationreplacer\\") != std::string::npos) return;
				auto original = a_dataRel.substr(kMeshes.size(), a_dataRel.size() - kMeshes.size() - kLeaves[leaf].size());
				original += "\\wpnreload.hkx";
				const int rank = (a_disk.empty() ? 2 : 0) + leaf;
				auto [it, inserted] = found.try_emplace(std::move(original), Source{ rank, a_disk, a_dataRel });
				if (!inserted && rank < it->second.rank) it->second = Source{ rank, a_disk, a_dataRel };
				return;
			}
		};

		try {
			const auto actorsPath = a_meshesPath / "actors";
			if (std::filesystem::exists(actorsPath)) {
				for (auto& entry : std::filesystem::recursive_directory_iterator(actorsPath,
					std::filesystem::directory_options::skip_permission_denied))
				{
					if (!entry.is_regular_file()) continue;
					consider(Utils::NormalizePath(std::filesystem::path("meshes") / ExtractPathAfterMeshes(entry.path())),
						entry.path());
				}
			}
		} catch (const std::filesystem::filesystem_error& e) {
			logger::error("[OAR] Reserve reloads: filesystem error scanning loose files: {}", e.what());
		}
		for (const auto& entry : a_archiveIndex.GetEntries()) {
			consider(entry.path, {});
		}
		if (found.empty()) return;

		static const nlohmann::json kConfig = nlohmann::json::parse(R"({
			"description": "Built-in: plays the weapon mod's own WPNReloadReserve / WPNReloadTactical while the magazine is not empty.",
			"interruptible": false, "replaceOnLoop": false, "replaceOnEcho": true,
			"playOnceFullBody": true, "replaceAnnotations": true,
			"conditions": [
				{ "condition": "IsForm", "Form": { "pluginName": "Fallout4.esm", "formID": "0x14" } },
				{ "condition": "CurrentMagazineAmmo", "comparison": 2,
				  "numericValue": { "type": "Static", "value": 0.0 } }
			]
		})");
		// Below any pack a user installs (the converter writes 3000, a bare folder is 0).
		static constexpr int32_t kPriority = -100000;

		const auto modPath = a_meshesPath.parent_path() / "F4SE" / "Plugins" / "OpenAnimationReplacer" / "Reserve Reloads";
		auto mod = std::make_unique<ReplacerMod>("Reserve reloads (automatic)", modPath);
		auto* oar = OpenAnimationReplacer::GetSingleton();

		// What the in-game editor saved from any of the built-in sub-mods applies to all of them.
		nlohmann::json savedConfig, savedUser;
		try {
			if (std::filesystem::exists(modPath / "config.json")) savedConfig = LoadJsonFile(modPath / "config.json");
			if (std::filesystem::exists(modPath / "user.json")) savedUser = LoadJsonFile(modPath / "user.json");
		} catch (const std::exception& e) {
			logger::error("[OAR] Reserve reloads: saved settings ignored: {}", e.what());
			savedConfig = savedUser = nlohmann::json{};
		}

		for (auto& [original, source] : found) {
			// "actors\character\_1stperson\animations\scar\wpnreload.hkx" -> "character\_1stperson: scar"
			const auto rootEnd = original.find("\\animations\\");
			const auto folderStart = rootEnd + 12;
			const std::string name = original.substr(7, rootEnd - 7) + ": " +
				original.substr(folderStart, original.rfind('\\') - folderStart);

			auto owned = std::make_unique<SubMod>(name, kPriority, modPath);
			ParseSubModConfigFromJson(owned.get(), kConfig);
			if (savedConfig.is_object()) {
				owned->hasConfig = true;
				ParseSubModConfigFromJson(owned.get(), savedConfig);
				owned->SetName(name);
			}
			if (savedUser.is_object()) {
				owned->hasUserConfig = true;
				ParseUserConfigFromJson(owned.get(), savedUser);
			}
			owned->builtInReserveReload = true;
			auto* subMod = owned.get();
			mod->AddSubMod(std::move(owned));
			++a_subModCount;

			const std::string replacementPath = source.dataRel.substr(source.dataRel.find("animations\\"));
			auto replacement = std::make_unique<ReplacementAnimation>(original, replacementPath, -1, subMod);

			ReplacementAnimFileInfo fileInfo;
			fileInfo.originalPath = original;
			fileInfo.replacementPath = replacementPath;
			fileInfo.absoluteDiskPath = source.disk.string();
			fileInfo.archiveResource = source.disk.empty();
			if (fileInfo.archiveResource) fileInfo.resourcePath = source.dataRel;
			fileInfo.parentSubMod = subMod;
			fileInfo.replacementAnim = replacement.get();
			oar->AddReplacementFileInfo(original, fileInfo);

			subMod->AddReplacementAnimation(replacement.get());
			oar->AddOwnedAnimation(std::move(replacement));
			oar->loadingParsedAnims.fetch_add(1);
			++a_animCount;
		}

		logger::info("[OAR] Reserve reloads: {} found beside a WPNReload; they play while the magazine is not empty",
			found.size());
		mod->SortSubMods();
		++a_modCount;
		oar->AddReplacerMod(std::move(mod));
	}

	void ParseAllMods()
	{
		RegisterAllConditions();

		auto* oar = OpenAnimationReplacer::GetSingleton();
		oar->isLoading.store(true);
		oar->loadingPhase.store(OpenAnimationReplacer::LoadingPhase::kParsing);
		oar->loadingParsedAnims.store(0);
		oar->loadingLoadedAnims.store(0);
		oar->loadingComplete.store(false);

		auto meshesPath = std::filesystem::current_path() / "Data" / "Meshes";

		// No loose Meshes folder is not the end: packs and reserve reloads can
		// sit entirely in BA2 archives. The loose scans below skip themselves.
		if (!std::filesystem::exists(meshesPath)) {
			logger::info("[OAR] No loose Meshes directory at '{}'; archives only", meshesPath.string());
		}

		// OAR configuration remains loose, but replacement HKX may be supplied
		// by the game's resource layer. Index General BA2 paths once per parse so
		// each submod can merge its loose and archived files without scanning all
		// archives repeatedly. Gate the index by the load order so archives owned by
		// disabled plugins (present on disk but never registered by the game) are
		// excluded instead of producing dead entries or silent wrong-file fallbacks.
		auto registeredOwners = CollectRegisteredArchiveOwners();
		logger::info("[OAR] {} plugin(s) in load order gate BA2 indexing", registeredOwners.size());
		auto archiveIndex = OAR::BA2::Index::Build(meshesPath.parent_path(), registeredOwners);

		int modCount = 0;
		int subModCount = 0;
		int animCount = 0;
		s_archiveOnlySubModCount = 0;

		auto start = std::chrono::high_resolution_clock::now();

		auto actorsPath = meshesPath / "actors";
		if (std::filesystem::exists(actorsPath)) {
			try {
				for (auto& raceDir : std::filesystem::directory_iterator(actorsPath,
					std::filesystem::directory_options::skip_permission_denied))
				{
					if (!raceDir.is_directory()) continue;

					// Search the complete race root once. This discovers conventional
					// Actors/<race>/Animations and _1stPerson layouts, plus packages that
					// intentionally place OpenAnimationReplacer directly beneath the race.
					// A single recursive pass also avoids discovering deeper layouts twice.
					ScanDirectoryForOAR(
						raceDir.path(), meshesPath, modCount, subModCount, animCount, &archiveIndex);
				}
			} catch (const std::filesystem::filesystem_error& e) {
				logger::error("[OAR] Filesystem error scanning actors: {}", e.what());
			}
		}

		if (modCount == 0) {
			logger::info("[OAR] No mods found via targeted scan, falling back to full Meshes scan");
			ScanDirectoryForOAR(meshesPath, meshesPath, modCount, subModCount, animCount, &archiveIndex);
		}

		// Archive-only mod discovery. The loose passes above already picked up any
		// mod whose OpenAnimationReplacer\<Mod> directory exists loose (including
		// its archive-only submods, via ParseReplacerMod). What remains are mods
		// packaged ENTIRELY inside a BA2 - no loose directory anywhere - which the
		// filesystem scan can never see. Enumerate them from the index and build
		// each with the archive-capable ParseReplacerMod. LOOSE wins: any mod with
		// a loose directory is skipped here.
		{
			static constexpr std::string_view kMarker = "\\openanimationreplacer\\";
			static constexpr std::size_t kMeshesLen = 7;  // "meshes\"

			std::set<std::string> archiveModPrefixes;  // "meshes\...\openanimationreplacer\<mod>"
			for (const auto& cfgPath : archiveIndex.GetOARSubModConfigPaths()) {
				const auto oarPos = cfgPath.find(kMarker);
				if (oarPos == std::string::npos) continue;
				const auto modStart = oarPos + kMarker.size();
				const auto modEnd = cfgPath.find('\\', modStart);
				if (modEnd == std::string::npos) continue;
				archiveModPrefixes.insert(cfgPath.substr(0, modEnd));
			}

			int archiveModCount = 0;
			for (const auto& modPrefix : archiveModPrefixes) {
				const auto oarPos = modPrefix.find(kMarker);
				if (oarPos == std::string::npos) continue;

				const std::string meshesRel =
					(oarPos > kMeshesLen) ? modPrefix.substr(kMeshesLen, oarPos - kMeshesLen) : std::string{};
				const std::string modName = modPrefix.substr(oarPos + kMarker.size());

				// LOOSE wins: if the mod's directory exists loose (case-insensitive
				// on Windows), the loose pass already built it and its submods.
				std::filesystem::path looseModPath = meshesPath;
				if (!meshesRel.empty()) looseModPath /= meshesRel;
				looseModPath /= "OpenAnimationReplacer";
				looseModPath /= modName;
				if (std::filesystem::exists(looseModPath)) continue;

				try {
					auto mod = ParseReplacerMod(std::filesystem::path(modPrefix),
						std::filesystem::path(meshesRel), &archiveIndex);
					if (mod && !mod->GetSubMods().empty()) {
						for (const auto& sub : mod->GetSubMods()) {
							subModCount++;
							animCount += static_cast<int>(sub->GetReplacementAnimations().size());
						}
						modCount++;
						archiveModCount++;
						mod->SetArchiveMod(true);
						OpenAnimationReplacer::GetSingleton()->AddReplacerMod(std::move(mod));
					}
				} catch (const std::exception& e) {
					logger::error("[OAR] Error parsing archive-only mod '{}': {}", modPrefix, e.what());
				}
			}

			if (archiveModCount > 0 || s_archiveOnlySubModCount > 0) {
				logger::info("[OAR] Discovered {} archive-only submod(s) from BA2 ({} fully-archived mod(s))",
					s_archiveOnlySubModCount, archiveModCount);
			}
		}

		AddReserveReloadMod(meshesPath, archiveIndex, modCount, subModCount, animCount);

		auto elapsed = std::chrono::high_resolution_clock::now() - start;
		auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();

		oar->loadingTotalAnims.store(animCount);
		oar->loadingParsedAnims.store(animCount);
		oar->loadingPhase.store(OpenAnimationReplacer::LoadingPhase::kLoading);

		logger::info("[OAR] Parsed {} mods, {} submods, {} replacement animations in {}ms",
			modCount, subModCount, animCount, ms);
	}

	std::unique_ptr<ReplacerMod> ParseReplacerMod(const std::filesystem::path& a_modPath,
		const std::filesystem::path& a_meshesPrefix,
		const OAR::BA2::Index* a_archiveIndex)
	{
		auto modName = a_modPath.filename().string();
		auto mod = std::make_unique<ReplacerMod>(modName, a_modPath);

		const bool looseModDir = std::filesystem::exists(a_modPath);

		// This mod's archive prefix ("meshes\...\openanimationreplacer\<mod>\"),
		// lowercased to match the BA2 index. Empty when no index is available.
		std::string modArchivePrefix;
		if (a_archiveIndex) {
			modArchivePrefix = Utils::NormalizePath(
				std::filesystem::path("meshes") / ExtractPathAfterMeshes(a_modPath));
			if (!modArchivePrefix.ends_with('\\')) modArchivePrefix.push_back('\\');
		}

		// Mod-level config: loose wins; otherwise read it from inside the BA2.
		auto configPath = a_modPath / "config.json";
		if (std::filesystem::exists(configPath)) {
			mod->hasConfig = true;
			ParseModConfig(mod.get(), configPath);
		} else if (a_archiveIndex && !modArchivePrefix.empty()) {
			const std::string archiveConfig = modArchivePrefix + "config.json";
			if (a_archiveIndex->Contains(archiveConfig)) {
				std::string text;
				if (AnimationCache::ReadArchiveTextFile(archiveConfig, text)) {
					mod->hasConfig = true;
					ParseModConfigFromJson(mod.get(), ParseJsonString(text, archiveConfig));
				}
			}
		}

		// Loose submods (today's behavior). Track their names (lowercased) so the
		// archive pass below can skip any submod that already exists loose.
		std::unordered_set<std::string> looseSubModNames;
		if (looseModDir) {
			for (auto& subEntry : std::filesystem::directory_iterator(a_modPath,
				std::filesystem::directory_options::skip_permission_denied))
			{
				if (!subEntry.is_directory()) continue;

				try {
					auto subMod = ParseSubMod(subEntry.path(), a_meshesPrefix, mod.get(), a_archiveIndex);
					if (subMod) {
						auto lname = subEntry.path().filename().string();
						std::ranges::transform(lname, lname.begin(),
							[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
						looseSubModNames.insert(std::move(lname));
						mod->AddSubMod(std::move(subMod));
					}
				} catch (const std::exception& e) {
					logger::error("[OAR] Error parsing submod at '{}': {}", subEntry.path().string(), e.what());
				}
			}
		}

		// Archive-only submods: any archived "<mod>\<submod>\config.json" whose
		// submod folder is not present loose. LOOSE wins on conflict.
		if (a_archiveIndex && !modArchivePrefix.empty()) {
			for (const auto& cfgPath : a_archiveIndex->GetOARSubModConfigPaths()) {
				if (!cfgPath.starts_with(modArchivePrefix)) continue;

				const auto rest = cfgPath.substr(modArchivePrefix.size());  // <submod>\config.json
				const auto slash = rest.find('\\');
				if (slash == std::string::npos) continue;
				const std::string subName = rest.substr(0, slash);
				// Only accept a config directly under the submod folder (reject a
				// stray deeper config.json that GetOARSubModConfigPaths may include).
				if (rest != subName + "\\config.json") continue;
				if (looseSubModNames.contains(subName)) continue;  // loose already built it

				// Virtual submod path = the archived config path minus "\config.json".
				const std::filesystem::path virtualSubPath = std::filesystem::path(cfgPath).parent_path();
				try {
					auto subMod = ParseSubMod(virtualSubPath, a_meshesPrefix, mod.get(), a_archiveIndex);
					if (subMod) {
						mod->AddSubMod(std::move(subMod));
						++s_archiveOnlySubModCount;
					}
				} catch (const std::exception& e) {
					logger::error("[OAR] Error parsing archived submod '{}': {}", cfgPath, e.what());
				}
			}
		}

		mod->SortSubMods();
		return mod;
	}

	std::unique_ptr<SubMod> ParseSubMod(const std::filesystem::path& a_subModPath,
		const std::filesystem::path& a_meshesPrefix, ReplacerMod* a_parentMod,
		const OAR::BA2::Index* a_archiveIndex)
	{
		auto subModName = a_subModPath.filename().string();

		int32_t priority = 0;
		try {
			priority = std::stoi(subModName);
		} catch (...) {}

		auto subMod = std::make_unique<SubMod>(subModName, priority, a_subModPath);

		// Archive prefix for this submod (used for both archived config lookup and
		// the archived HKX merge below). meshesPrefix-relative reconstruction so it
		// matches the (lowercased, backslash) paths stored in the BA2 index. Works
		// for a virtual (archive-only) a_subModPath too — ExtractPathAfterMeshes is
		// purely string-based.
		std::string subModPrefix;
		if (a_archiveIndex) {
			subModPrefix = Utils::NormalizePath(
				std::filesystem::path("meshes") / ExtractPathAfterMeshes(a_subModPath));
			if (!subModPrefix.ends_with('\\')) subModPrefix.push_back('\\');
		}

		// config.json: loose wins; otherwise read it from inside the BA2.
		auto configPath = a_subModPath / "config.json";
		if (std::filesystem::exists(configPath)) {
			subMod->hasConfig = true;
			ParseSubModConfig(subMod.get(), configPath);
		} else if (a_archiveIndex && !subModPrefix.empty()) {
			const std::string archiveConfig = subModPrefix + "config.json";
			if (a_archiveIndex->Contains(archiveConfig)) {
				std::string text;
				if (AnimationCache::ReadArchiveTextFile(archiveConfig, text)) {
					subMod->hasConfig = true;
					ParseSubModConfigFromJson(subMod.get(), ParseJsonString(text, archiveConfig));
				}
			}
		}

		// user.json: loose wins; otherwise read it from inside the BA2.
		auto userPath = a_subModPath / "user.json";
		if (std::filesystem::exists(userPath)) {
			ParseUserConfig(subMod.get(), userPath);
			subMod->hasUserConfig = true;
		} else if (a_archiveIndex && !subModPrefix.empty()) {
			const std::string archiveUser = subModPrefix + "user.json";
			if (a_archiveIndex->Contains(archiveUser)) {
				std::string text;
				if (AnimationCache::ReadArchiveTextFile(archiveUser, text)) {
					ParseUserConfigFromJson(subMod.get(), ParseJsonString(text, archiveUser));
					subMod->hasUserConfig = true;
				}
			}
		}

		struct HkxFileEntry {
			std::filesystem::path diskPath;
			std::string resourcePath;       // Data-relative path for BA2 resources
			bool archiveResource{ false };
			std::filesystem::path relativePath;  // relative to submod
			std::string filename;
			std::string stem;
			std::string baseKey;  // lowercase dir\baseStem (variant suffix stripped)
			int variantIndex;     // -1 = not a variant candidate, 0+ = variant N
			bool isBase;          // true if no _N suffix detected
		};

		// First pass: collect all .hkx files. Loose files win over an archived
		// file with the same relative path, matching the game's resource order.
		std::vector<HkxFileEntry> allFiles;
		std::unordered_set<std::string> baseKeys;  // keys that have a base file (no _N suffix)
		std::unordered_set<std::string> seenRelativePaths;

		auto addFile = [&](const std::filesystem::path& a_relativePath,
			const std::filesystem::path& a_diskPath, std::string a_resourcePath,
			bool a_archiveResource) {
			auto ext = a_relativePath.extension().string();
			std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (ext != ".hkx") return;

			auto relativePath = a_relativePath.lexically_normal();
			auto normalizedRelative = Utils::NormalizePath(relativePath);
			if (!seenRelativePaths.insert(normalizedRelative).second) return;

			std::string stem = relativePath.stem().string();
			std::string relDir = relativePath.parent_path().string();

			// Try to detect _N variant suffix
			int variantIdx = -1;
			std::string baseStem = stem;
			bool isBase = true;
			{
				auto underscorePos = stem.rfind('_');
				if (underscorePos != std::string::npos && underscorePos + 1 < stem.size()) {
					auto numPart = stem.substr(underscorePos + 1);
					bool allDigits = !numPart.empty() && std::all_of(numPart.begin(), numPart.end(), ::isdigit);
					if (allDigits) {
						variantIdx = std::stoi(numPart);
						baseStem = stem.substr(0, underscorePos);
						isBase = false;
					}
				}
			}

			// Construct base key: relDir\baseStem (normalized, lowercase)
			std::string baseKey;
			if (!relDir.empty() && relDir != ".") {
				baseKey = relDir + "\\" + baseStem;
			} else {
				baseKey = baseStem;
			}
			std::ranges::transform(baseKey, baseKey.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			std::ranges::replace(baseKey, '/', '\\');

			if (isBase) baseKeys.insert(baseKey);

			HkxFileEntry hfe;
			hfe.diskPath = a_diskPath;
			hfe.resourcePath = std::move(a_resourcePath);
			hfe.archiveResource = a_archiveResource;
			hfe.relativePath = relativePath;
			hfe.filename = relativePath.filename().string();
			hfe.stem = stem;
			hfe.baseKey = baseKey;
			hfe.variantIndex = variantIdx;
			hfe.isBase = isBase;
			allFiles.push_back(std::move(hfe));
		};

		// An archive-only submod has no loose directory; guard so the walk does
		// not throw. The archived HKX merge below still attaches its animations.
		if (std::filesystem::exists(a_subModPath)) {
			for (auto& fileEntry : std::filesystem::recursive_directory_iterator(a_subModPath,
				std::filesystem::directory_options::skip_permission_denied))
			{
				if (!fileEntry.is_regular_file()) continue;
				addFile(std::filesystem::relative(fileEntry.path(), a_subModPath), fileEntry.path(), {}, false);
			}
		}

		if (a_archiveIndex && !subModPrefix.empty()) {
			for (const auto& archiveEntry : a_archiveIndex->GetEntriesUnderPrefix(subModPrefix)) {
				auto relativeString = archiveEntry.path.substr(subModPrefix.size());
				if (relativeString.empty()) continue;
				// config.json / user.json are also indexed now; addFile's .hkx ext
				// check rejects them, so passing them through is harmless.
				addFile(std::filesystem::path(relativeString), {}, archiveEntry.path, true);
			}
		}

		// Second pass: group files — only treat _N files as variants if a base exists
		std::map<std::string, std::vector<HkxFileEntry*>> variantGroups;
		std::vector<HkxFileEntry*> standaloneFiles;

		for (auto& f : allFiles) {
			if (f.isBase) {
				// This is a base file, always part of its own group
				variantGroups[f.baseKey].push_back(&f);
			} else {
				// This has _N suffix — only group it if a matching base exists
				if (baseKeys.count(f.baseKey)) {
					variantGroups[f.baseKey].push_back(&f);
				} else {
					// No matching base → treat as standalone
					standaloneFiles.push_back(&f);
				}
			}
		}

		auto sourcePathFor = [](const HkxFileEntry* a_file) {
			return a_file->archiveResource ? std::filesystem::path(a_file->resourcePath) : a_file->diskPath;
		};

		auto normalizedReplacementFor = [&](const HkxFileEntry* a_file) {
			auto afterMeshes = ExtractPathAfterMeshes(sourcePathFor(a_file));
			auto afterMeshesStr = afterMeshes.string();
			std::string normalizedReplacement;
			auto lowerAfter = afterMeshesStr;
			std::ranges::transform(lowerAfter, lowerAfter.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			auto animPos = lowerAfter.find("animations\\");
			if (animPos == std::string::npos) animPos = lowerAfter.find("animations/");
			if (animPos != std::string::npos) {
				normalizedReplacement = afterMeshesStr.substr(animPos);
			} else {
				normalizedReplacement = afterMeshesStr;
			}
			std::ranges::replace(normalizedReplacement, '/', '\\');
			return normalizedReplacement;
		};

		// Helper lambda to register a single file as a ReplacementAnimation.
		auto registerSingleFile = [&](HkxFileEntry* f) {
			auto originalPath = a_meshesPrefix / f->relativePath;
			auto normalizedOriginal = Utils::NormalizePath(originalPath);
			auto normalizedReplacement = normalizedReplacementFor(f);

			auto replacement = std::make_unique<ReplacementAnimation>(
				normalizedOriginal, normalizedReplacement, -1, subMod.get());

			ReplacementAnimFileInfo fileInfo;
			fileInfo.originalPath = normalizedOriginal;
			fileInfo.replacementPath = normalizedReplacement;
			fileInfo.absoluteDiskPath = f->archiveResource ? std::string{} : f->diskPath.string();
			fileInfo.resourcePath = f->resourcePath;
			fileInfo.archiveResource = f->archiveResource;
			fileInfo.parentSubMod = subMod.get();
			fileInfo.replacementAnim = replacement.get();
			OpenAnimationReplacer::GetSingleton()->AddReplacementFileInfo(normalizedOriginal, fileInfo);

			subMod->AddReplacementAnimation(replacement.get());
			OpenAnimationReplacer::GetSingleton()->AddOwnedAnimation(std::move(replacement));
			OpenAnimationReplacer::GetSingleton()->loadingParsedAnims.fetch_add(1);
		};

		// Register standalone files (no variant grouping)
		for (auto* f : standaloneFiles) {
			registerSingleFile(f);
		}

		// Third pass: register each variant group
		for (auto& [baseKey, files] : variantGroups) {
			if (files.size() == 1) {
				// Single file in group (just the base, no variants found)
				registerSingleFile(files[0]);
				continue;
			}

			// Sort: base (isBase=true or variantIndex=-1 meaning no suffix) first, then by variant index
			std::ranges::sort(files, [](const HkxFileEntry* a, const HkxFileEntry* b) {
				if (a->isBase != b->isBase) return a->isBase;  // base first
				return a->variantIndex < b->variantIndex;
			});

			auto* baseFile = files[0];

			// Compute normalizedOriginal from the base file's actual path
			auto originalPath = a_meshesPrefix / baseFile->relativePath;
			auto normalizedOriginal = Utils::NormalizePath(originalPath);

			// Compute normalizedReplacement for the base file.
			auto normalizedReplacement = normalizedReplacementFor(baseFile);

			auto replacement = std::make_unique<ReplacementAnimation>(
				normalizedOriginal, normalizedReplacement, -1, subMod.get());

			// Create variants for all files in the group
			auto variants = std::make_unique<Variants>();

			for (size_t i = 0; i < files.size(); ++i) {
				auto* f = files[i];

				// Compute a unique cache path for this variant
				// Base (index 0) uses normalizedOriginal, variants get "__v{N}" appended
				std::string variantCachePath;
				if (i == 0) {
					variantCachePath = normalizedOriginal;
				} else {
					auto dotPos = normalizedOriginal.rfind('.');
					std::string noExt = (dotPos != std::string::npos) ? normalizedOriginal.substr(0, dotPos) : normalizedOriginal;
					variantCachePath = noExt + "__v" + std::to_string(f->variantIndex) + ".hkx";
				}

				VariantEntry entry;
				entry.filename = f->filename;
				entry.cacheSuffix = PathToAnimSuffix(variantCachePath);
				entry.weight = 1.0f;
				entry.bindingIndex = static_cast<int16_t>(i);
				variants->AddVariant(std::move(entry));

				// Register each variant file with the cache system
				ReplacementAnimFileInfo fileInfo;
				fileInfo.originalPath = variantCachePath;
				fileInfo.replacementPath = normalizedReplacement;
				fileInfo.absoluteDiskPath = f->archiveResource ? std::string{} : f->diskPath.string();
				fileInfo.resourcePath = f->resourcePath;
				fileInfo.archiveResource = f->archiveResource;
				fileInfo.parentSubMod = subMod.get();
				fileInfo.replacementAnim = replacement.get();
				OpenAnimationReplacer::GetSingleton()->AddReplacementFileInfo(variantCachePath, fileInfo);
			}

			// Apply variant config from SubMod (parsed from JSON)
			variants->SetMode(subMod->variantMode);
			if (!subMod->variantWeights.empty()) {
				for (auto& ve : variants->GetEntriesMutable()) {
					auto it = subMod->variantWeights.find(ve.filename);
					if (it != subMod->variantWeights.end()) {
						ve.weight = it->second;
					}
				}
			}

			replacement->SetVariants(std::move(variants));

			if (Settings::GetSingleton()->bVerboseLogging) {
				OAR_VLOG("[OAR-Variants] Grouped {} variants for '{}' in submod '{}' (mode={})",
					files.size(), normalizedOriginal, subMod->GetName(),
					subMod->variantMode == VariantMode::kSequential ? "sequential" : "random");
			}

			subMod->AddReplacementAnimation(replacement.get());
			OpenAnimationReplacer::GetSingleton()->AddOwnedAnimation(std::move(replacement));
			OpenAnimationReplacer::GetSingleton()->loadingParsedAnims.fetch_add(1);
		}

		return subMod;
	}

	void ParseModConfig(ReplacerMod* a_mod, const std::filesystem::path& a_configPath)
	{
		ParseModConfigFromJson(a_mod, LoadJsonFile(a_configPath));
	}

	void ParseModConfigFromJson(ReplacerMod* a_mod, const nlohmann::json& json)
	{
		if (!json.is_object()) return;

		if (json.contains("name")) a_mod->SetName(json["name"].get<std::string>());
		if (json.contains("author")) a_mod->SetAuthor(json["author"].get<std::string>());
		if (json.contains("description")) a_mod->SetDescription(json["description"].get<std::string>());
	}

	void ParseSubModConfig(SubMod* a_subMod, const std::filesystem::path& a_configPath)
	{
		ParseSubModConfigFromJson(a_subMod, LoadJsonFile(a_configPath));
	}

	void ParseSubModConfigFromJson(SubMod* a_subMod, const nlohmann::json& json)
	{
		if (!json.is_object()) return;

		if (json.contains("name")) a_subMod->SetName(json["name"].get<std::string>());
		if (json.contains("description")) a_subMod->SetDescription(json["description"].get<std::string>());
		if (json.contains("priority")) a_subMod->SetPriority(json["priority"].get<int32_t>());
		if (json.contains("disabled")) a_subMod->SetDisabled(json["disabled"].get<bool>());
		if (json.contains("interruptible")) a_subMod->SetInterruptible(json["interruptible"].get<bool>());
		if (json.contains("replaceOnLoop")) a_subMod->SetReplaceOnLoop(json["replaceOnLoop"].get<bool>());
		if (json.contains("replaceOnEcho")) a_subMod->SetReplaceOnEcho(json["replaceOnEcho"].get<bool>());
		if (json.contains("keepRandomResultsOnLoop")) a_subMod->SetKeepRandomResultsOnLoop(json["keepRandomResultsOnLoop"].get<bool>());
		if (json.contains("shareRandomResults")) a_subMod->SetShareRandomResults(json["shareRandomResults"].get<bool>());
		if (json.contains("replaceAnnotations")) a_subMod->SetReplaceAnnotations(json["replaceAnnotations"].get<bool>());
		if (json.contains("preserveExtractedMotion")) a_subMod->SetPreserveExtractedMotion(json["preserveExtractedMotion"].get<bool>());
		if (json.contains("exposeAnnotations")) a_subMod->SetExposeAnnotations(json["exposeAnnotations"].get<bool>());

		// "suppressAnnotations": true mutes ALL annotations of the replacement
		// file; an array of strings mutes only those (case-insensitive, full
		// text — e.g. "WeaponFire" or "SoundPlay.WPNRifleFire").
		if (json.contains("suppressAnnotations")) {
			const auto& sa = json["suppressAnnotations"];
			if (sa.is_boolean()) {
				a_subMod->suppressAllAnnotations = sa.get<bool>();
			} else if (sa.is_array()) {
				a_subMod->suppressAllAnnotations = false;
				a_subMod->suppressedAnnotations.clear();
				for (const auto& e : sa) {
					if (e.is_string()) a_subMod->suppressedAnnotations.push_back(e.get<std::string>());
				}
			}
			if (a_subMod->suppressAllAnnotations || !a_subMod->suppressedAnnotations.empty()) {
				logger::info("[OAR] SubMod '{}' suppresses annotations: {}",
					a_subMod->GetName(),
					a_subMod->suppressAllAnnotations ? "ALL"
						: fmt::format("{} entries", a_subMod->suppressedAnnotations.size()));
			}
		}

		if (json.contains("customBlendTimeOnInterrupt"))
			a_subMod->customBlendTimeOnInterrupt = json["customBlendTimeOnInterrupt"].get<float>();
		if (json.contains("customBlendOutTime"))
			a_subMod->customBlendOutTime = json["customBlendOutTime"].get<float>();
		if (json.contains("blendCurve"))
			a_subMod->blendCurve = ParseBlendCurve(json["blendCurve"]);
		if (json.contains("customBlendTimeOnLoop"))
			a_subMod->customBlendTimeOnLoop = json["customBlendTimeOnLoop"].get<float>();
		if (json.contains("customBlendTimeOnEcho"))
			a_subMod->customBlendTimeOnEcho = json["customBlendTimeOnEcho"].get<float>();
		if (json.contains("deactivationDelay"))
			a_subMod->deactivationDelay = json["deactivationDelay"].get<float>();
		if (json.contains("playOnceFullBody"))
			a_subMod->playOnceFullBody = json["playOnceFullBody"].get<bool>();
		if (json.contains("endClipIfShorter"))
			a_subMod->endClipIfShorter = json["endClipIfShorter"].get<bool>();
		if (json.contains("disableIdleStop"))
			a_subMod->disableIdleStop = json["disableIdleStop"].get<bool>();
		if (json.contains("suppressIdleStopSounds"))
			a_subMod->suppressIdleStopSounds = json["suppressIdleStopSounds"].get<bool>();
		if (json.contains("leafMatching"))
			a_subMod->leafMatching = json["leafMatching"].get<bool>();
		if (json.contains("eventsOnStart") && json["eventsOnStart"].is_array())
			a_subMod->eventsOnStart = json["eventsOnStart"].get<std::vector<std::string>>();
		if (json.contains("eventsOnEnd") && json["eventsOnEnd"].is_array())
			a_subMod->eventsOnEnd = json["eventsOnEnd"].get<std::vector<std::string>>();

		if (json.contains("requiredProjectName"))
			a_subMod->requiredProjectName = json["requiredProjectName"].get<std::string>();
		if (json.contains("overrideAnimationsFolder"))
			a_subMod->overrideAnimationsFolder = json["overrideAnimationsFolder"].get<std::string>();

	// Variant animation configuration
	if (json.contains("variants") && json["variants"].is_object()) {
		auto& vj = json["variants"];
		if (vj.contains("enabled"))
			a_subMod->variantsEnabled = vj["enabled"].get<bool>();
		if (vj.contains("mode")) {
			std::string modeStr = vj["mode"].get<std::string>();
			if (modeStr == "sequential")
				a_subMod->variantMode = VariantMode::kSequential;
			else
				a_subMod->variantMode = VariantMode::kRandom;
		}
		if (vj.contains("rerollPolicy")) {
			std::string policyStr = vj["rerollPolicy"].get<std::string>();
			if (policyStr == "whileActive")
				a_subMod->variantRerollPolicy = VariantRerollPolicy::kWhileActive;
			else
				a_subMod->variantRerollPolicy = VariantRerollPolicy::kOnEachPlay;
		}
		if (vj.contains("weights") && vj["weights"].is_object()) {
			for (auto& [filename, weight] : vj["weights"].items()) {
				if (weight.is_number())
					a_subMod->variantWeights[filename] = weight.get<float>();
			}
		}
	}

	if (json.contains("conditions") && json["conditions"].is_array()) {
		auto condSet = std::make_unique<ConditionSet>();
		for (const auto& condJson : json["conditions"]) {
			auto cond = CreateConditionFromJson(condJson);
			if (cond) condSet->AddCondition(std::move(cond));
		}
		a_subMod->SetConditionSet(std::move(condSet));
	}

	// Partial body animation layering configuration
		if (json.contains("trackFilter") && json["trackFilter"].is_object()) {
			auto& tf = json["trackFilter"];
			a_subMod->trackFilter.enabled = tf.value("enabled", false);
			if (tf.contains("mode")) {
				std::string mode = tf["mode"].get<std::string>();
				if (mode == "override")
					a_subMod->trackFilter.mode = SubMod::TrackFilter::Mode::Override;
				else
					a_subMod->trackFilter.mode = SubMod::TrackFilter::Mode::Additive;
			}
			a_subMod->trackFilter.weight = tf.value("weight", 1.0f);
			a_subMod->trackFilter.blendInTime = tf.value("blendInTime", 0.0f);
			a_subMod->trackFilter.blendOutTime = tf.value("blendOutTime", 0.0f);
			a_subMod->trackFilter.blendOutAtEnd = tf.value("blendOutAtEnd", false);
			a_subMod->trackFilter.sampleFrame = tf.value("sampleFrame", -1.0f);
			a_subMod->trackFilter.syncToSourceCycle = tf.value("syncToSourceCycle", false);
			if (tf.contains("loopSourcePrefixes") && tf["loopSourcePrefixes"].is_array()) {
				for (const auto& prefix : tf["loopSourcePrefixes"]) {
					if (prefix.is_string())
						a_subMod->trackFilter.loopSourcePrefixes.push_back(prefix.get<std::string>());
				}
			}
			a_subMod->trackFilter.modelSpaceAnchor = tf.value("modelSpaceAnchor", false);
			a_subMod->trackFilter.nativeIdlePlayback = tf.value("nativeIdlePlayback", false);
			a_subMod->trackFilter.triggerOnlySpecialIdle = tf.value("triggerOnlySpecialIdle", false);
			a_subMod->trackFilter.skipAdditiveNonSourceFirstPerson =
				tf.value("skipAdditiveNonSourceFirstPerson", true);
			a_subMod->trackFilter.skipAdditiveNonSourceThirdPerson =
				tf.value("skipAdditiveNonSourceThirdPerson", true);
			a_subMod->trackFilter.includeChildren = tf.value("includeChildren", true);
			if (tf.contains("bones") && tf["bones"].is_array()) {
				for (const auto& b : tf["bones"]) {
					a_subMod->trackFilter.boneNames.push_back(b.get<std::string>());
				}
			}
			a_subMod->trackFilter.excludeChildren = tf.value("excludeChildren", true);
			if (tf.contains("excludeBones") && tf["excludeBones"].is_array()) {
				for (const auto& b : tf["excludeBones"]) {
					a_subMod->trackFilter.excludeBoneNames.push_back(b.get<std::string>());
				}
			}
			if (tf.contains("freezeBones") && tf["freezeBones"].is_array()) {
				for (const auto& b : tf["freezeBones"]) {
					a_subMod->trackFilter.freezeBoneNames.push_back(b.get<std::string>());
				}
			}
			if (a_subMod->trackFilter.enabled) {
				logger::info("[OAR] SubMod '{}' has trackFilter: mode={} weight={:.2f} bones={} exclude={} freeze={}",
					a_subMod->GetName(),
					a_subMod->trackFilter.mode == SubMod::TrackFilter::Mode::Override ? "override" : "additive",
					a_subMod->trackFilter.weight,
					a_subMod->trackFilter.boneNames.size(),
					a_subMod->trackFilter.excludeBoneNames.size(),
					a_subMod->trackFilter.freezeBoneNames.size());
			}
		}
	}

	void ParseUserConfig(SubMod* a_subMod, const std::filesystem::path& a_userConfigPath)
	{
		ParseUserConfigFromJson(a_subMod, LoadJsonFile(a_userConfigPath));
	}

	void ParseUserConfigFromJson(SubMod* a_subMod, const nlohmann::json& json)
	{
		if (!json.is_object()) return;

		if (json.contains("priority")) a_subMod->SetPriority(json["priority"].get<int32_t>());
		if (json.contains("disabled")) a_subMod->SetDisabled(json["disabled"].get<bool>());
		if (json.contains("interruptible")) a_subMod->SetInterruptible(json["interruptible"].get<bool>());
		if (json.contains("replaceOnLoop")) a_subMod->SetReplaceOnLoop(json["replaceOnLoop"].get<bool>());
		if (json.contains("replaceOnEcho")) a_subMod->SetReplaceOnEcho(json["replaceOnEcho"].get<bool>());
		if (json.contains("replaceAnnotations")) a_subMod->SetReplaceAnnotations(json["replaceAnnotations"].get<bool>());
		if (json.contains("preserveExtractedMotion")) a_subMod->SetPreserveExtractedMotion(json["preserveExtractedMotion"].get<bool>());
		if (json.contains("exposeAnnotations")) a_subMod->SetExposeAnnotations(json["exposeAnnotations"].get<bool>());
		if (json.contains("suppressAnnotations")) {
			const auto& sa = json["suppressAnnotations"];
			if (sa.is_boolean()) {
				a_subMod->suppressAllAnnotations = sa.get<bool>();
			} else if (sa.is_array()) {
				a_subMod->suppressAllAnnotations = false;
				a_subMod->suppressedAnnotations.clear();
				for (const auto& e : sa) {
					if (e.is_string()) a_subMod->suppressedAnnotations.push_back(e.get<std::string>());
				}
			}
		}
		if (json.contains("deactivationDelay"))
			a_subMod->deactivationDelay = json["deactivationDelay"].get<float>();
		if (json.contains("playOnceFullBody"))
			a_subMod->playOnceFullBody = json["playOnceFullBody"].get<bool>();
		if (json.contains("endClipIfShorter"))
			a_subMod->endClipIfShorter = json["endClipIfShorter"].get<bool>();
		if (json.contains("disableIdleStop"))
			a_subMod->disableIdleStop = json["disableIdleStop"].get<bool>();
		if (json.contains("suppressIdleStopSounds"))
			a_subMod->suppressIdleStopSounds = json["suppressIdleStopSounds"].get<bool>();
		if (json.contains("leafMatching"))
			a_subMod->leafMatching = json["leafMatching"].get<bool>();
		if (json.contains("blendCurve"))
			a_subMod->blendCurve = ParseBlendCurve(json["blendCurve"]);
		if (json.contains("eventsOnStart") && json["eventsOnStart"].is_array())
			a_subMod->eventsOnStart = json["eventsOnStart"].get<std::vector<std::string>>();
		if (json.contains("eventsOnEnd") && json["eventsOnEnd"].is_array())
			a_subMod->eventsOnEnd = json["eventsOnEnd"].get<std::vector<std::string>>();

	// Variant animation configuration (user override)
	if (json.contains("variants") && json["variants"].is_object()) {
		auto& vj = json["variants"];
		if (vj.contains("enabled"))
			a_subMod->variantsEnabled = vj["enabled"].get<bool>();
		if (vj.contains("mode")) {
			std::string modeStr = vj["mode"].get<std::string>();
			if (modeStr == "sequential")
				a_subMod->variantMode = VariantMode::kSequential;
			else
				a_subMod->variantMode = VariantMode::kRandom;
		}
		if (vj.contains("rerollPolicy")) {
			std::string policyStr = vj["rerollPolicy"].get<std::string>();
			if (policyStr == "whileActive")
				a_subMod->variantRerollPolicy = VariantRerollPolicy::kWhileActive;
			else
				a_subMod->variantRerollPolicy = VariantRerollPolicy::kOnEachPlay;
		}
		if (vj.contains("weights") && vj["weights"].is_object()) {
			for (auto& [filename, weight] : vj["weights"].items()) {
				if (weight.is_number())
					a_subMod->variantWeights[filename] = weight.get<float>();
			}
		}
	}

		if (json.contains("conditions") && json["conditions"].is_array()) {
			auto condSet = std::make_unique<ConditionSet>();
			for (const auto& condJson : json["conditions"]) {
				auto cond = CreateConditionFromJson(condJson);
				if (cond) condSet->AddCondition(std::move(cond));
			}
			a_subMod->SetConditionSet(std::move(condSet));
		}
	}

	nlohmann::json LoadJsonFile(const std::filesystem::path& a_path)
	{
		try {
			std::ifstream file(a_path);
			if (!file.is_open()) {
				logger::warn("[OAR] Failed to open JSON file: {}", a_path.string());
				return nlohmann::json();
			}
			return nlohmann::json::parse(file, nullptr, false, true);
		} catch (const std::exception& e) {
			logger::error("[OAR] Error parsing JSON '{}': {}", a_path.string(), e.what());
			return nlohmann::json();
		}
	}

	void SaveJsonFile(const std::filesystem::path& a_path, const nlohmann::json& a_json)
	{
		try {
			std::filesystem::create_directories(a_path.parent_path());
			std::ofstream file(a_path);
			if (!file.is_open()) {
				logger::error("[OAR] Failed to open JSON file for writing: {}", a_path.string());
				return;
			}
			file << a_json.dump(4);
			logger::info("[OAR] Saved config to '{}'", a_path.string());
		} catch (const std::exception& e) {
			logger::error("[OAR] Error saving JSON '{}': {}", a_path.string(), e.what());
		}
	}
}
