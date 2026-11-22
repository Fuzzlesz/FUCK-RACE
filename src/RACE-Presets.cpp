#include "RACE-Presets.h"

#include "API/FUCK_ModelRender.h"  // the portraits
#include "API/IconsFontAwesome6.h"

#include "RACE-Camera.h"
#include "RACE-Compat.h"
#include "RACE-Settings.h"
#include "RACE-Widget.h"

#include <charconv>
#include <fstream>
#include <thread>

// A .jslot as RaceMenu writes it, only the parts read here. Its other keys are skipped. Not in the anonymous namespace below,
// as glaze can't reflect a type with internal linkage
namespace PresetJson
{
	// Its "type" is only its place in the record's list, not the part's type, so the part's own is used
	struct JslotPart
	{
		std::string formIdentifier;  // the plugin and its local form ID in hex, e.g. "Skyrim.esm|0E4DA0"
	};

	struct JslotTint
	{
		std::uint32_t color = 0;  // ARGB
		int           index = 0;  // its place in the race's list of tint masks
		std::string   texture;
	};

	struct JslotActor
	{
		std::optional<std::uint32_t> hairColor;  // RGB
	};

	struct Jslot
	{
		JslotActor             actor;
		std::vector<JslotPart> headParts;
		std::vector<JslotTint> tintInfo;
	};
}

namespace
{
	// RaceMenu's own folder, as its file dialog has it, from the game's folder
	constexpr const char* kPresetsDir = "Data\\SKSE\\Plugins\\CharGen\\Presets";

	constexpr int   kPortraitSize  = 320;
	constexpr int   kPortraitShown = 256;     // its tooltip's width before the resolution scale, drawn finer than it's shown
	constexpr float kCardSide      = 110.0f;  // at 1080p
	constexpr int   kReadsAFrame   = 4;

	// The copy's steps: RaceMenu's load, then its model's build. Each gives up after a while, so one bad preset can't stall the rest
	constexpr double kStepMax      = 5.0;
	constexpr double kBuildMin     = 0.15;     // a moment for the head to settle once it's there
	constexpr double kBuildMax     = 1.5;      // drawn as it is, should a texture never say it's loaded
	constexpr double kRebuildGap   = 0.05;     // disabled this long before it's enabled again for a new head
	constexpr int    kRebuildsMax  = 3;        // tries at its own head before it's given up on
	constexpr double kClockStepMax = 0.1;      // the most a frame moves the portraits' clock, as the game stands still longer
	constexpr double kLoadHold     = 2.0;      // no new copies this long after a load, see OnAdvanceMovie
	constexpr float  kCopyDepth    = 1000.0f;  // under the player, out of the camera's sight

	// A change of race or sex rebuilds the character, which RaceMenu shows with its loading icon
	constexpr double kSwitchMin        = 0.25;
	constexpr double kFramingSettle    = 0.2;   // the least a load holds the framing, for the head's rebuild to start
	constexpr double kFramingStill     = 0.3;   // the head unmoved this long before the held framing moves onto it, past its posing
	constexpr double kFramingNoRebuild = 1.0;   // given up waiting for the model's rebuild, should a load not need one
	constexpr float  kFramingStillMove = 0.2f;  // a frame's move small enough to count as still
	constexpr double kFramingHoldMax   = 2.0;   // let go regardless after this
	constexpr double kSwitchMax        = 6.0;

	// RaceMenuDefines.ENTRY_TYPE_RACE and ENTRY_TYPE_SLIDER
	constexpr double kEntryRace   = 1.0;
	constexpr double kEntrySlider = 2.0;

	// CharGen.LoadCharacterPresetEx's flag for the face alone, as skee's PresetInterface::ApplyTypes has it
	constexpr std::uint32_t kApplyFace = 0;

	WidgetSettings& Prefs() { return RaceSettings::GetSingleton()->widget; }

	// Whether a change of race or sex is safe in this visit. Outside the new game's character creation it leaves the character's skills,
	// stats, and level as the old race had them, unless ShowRaceMenu NG is there to carry them over, in the pared down menu too. The
	// new game's is the full menu while the game says it's in character creation, as Game.SetInChargen() does with saving off, a start
	// that renames the player included
	bool RaceSexSafe(RE::GFxValue& a_menuInstance)
	{
		if (ShowRaceMenuNGCompat::IsEnabled())
			return true;
		RE::GFxValue limited;
		if (a_menuInstance.GetMember("bLimitedMenu", &limited) && limited.IsBool() && limited.GetBool())
			return false;
		constexpr std::uint8_t kChargenNoSaving = 1 << 0;  // ByCharGenFlag::kDisableSaving
		auto*                  player           = RE::PlayerCharacter::GetSingleton();
		return player && (static_cast<std::uint8_t>(player->GetGameStatsData().byCharGenFlag.underlying()) & kChargenNoSaving) != 0;
	}

	double Since(std::chrono::steady_clock::time_point a_time)
	{
		return std::chrono::duration<double>(std::chrono::steady_clock::now() - a_time).count();
	}

	// Copies are let go of a while after they're done, as RaceMenu queues work on an actor's 3D, e.g. reverting its overlays, which
	// crashes when the 3D's gone by the time it runs
	constexpr auto kLetGoAfter = std::chrono::milliseconds(1500);

	struct Done
	{
		RE::NiPointer<RE::TESObjectREFR>      ref;
		std::chrono::steady_clock::time_point at;
	};

	std::mutex        g_doneLock;
	std::vector<Done> g_done;

	void LetGo(RE::NiPointer<RE::TESObjectREFR> a_ref)
	{
		std::scoped_lock lock(g_doneLock);
		g_done.push_back({ std::move(a_ref), std::chrono::steady_clock::now() });
	}

	// The copies done with long enough ago, or all of them
	void DeleteDone(bool a_all)
	{
		std::vector<Done> due;
		{
			std::scoped_lock lock(g_doneLock);
			const auto       now = std::chrono::steady_clock::now();
			std::erase_if(g_done, [&](Done& a_done) {
				if (!a_all && now - a_done.at < kLetGoAfter)
					return false;
				due.push_back(std::move(a_done));
				return true;
			});
		}
		for (auto& done : due) {
			done.ref->Disable();
			done.ref->SetDelete(true);
		}
	}

	std::string ConfigDir() { return FUCK::PluginSettings().GetConfigDirectory(); }
	std::string FavouritesPath() { return ConfigDir() + "\\presets.ini"; }

	std::string Lower(std::string a_text)
	{
		std::ranges::transform(a_text, a_text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return a_text;
	}

	// The preset's portrait, named and foldered as the preset is, e.g. portraits\Nord\Male\Alvor.png, so it's easy to find
	std::string PortraitPath(const std::string& a_rel)
	{
		return std::format("{}\\portraits\\{}", ConfigDir(), fs::path(a_rel).replace_extension(".png").string());
	}

	std::int64_t WriteTime(const fs::path& a_file)
	{
		std::error_code ec;
		const auto      time = fs::last_write_time(a_file, ec);
		return ec ? 0 : static_cast<std::int64_t>(time.time_since_epoch().count());
	}

	bool GetCharGen(RE::GFxMovieView* a_movie, RE::GFxValue& a_out)
	{
		return a_movie && a_movie->GetVariable(&a_out, "_global.skse.plugins.CharGen") && a_out.IsObject();
	}

	// Calls one of RaceMenu's CharGen functions as its own panel does. They return nothing, or false, on success
	bool CallCharGen(RE::GFxMovieView* a_movie, const char* a_fn, const std::string& a_path, RE::GFxValue* a_out)
	{
		RE::GFxValue charGen;
		if (!GetCharGen(a_movie, charGen))
			return false;

		RE::GFxValue args[3];
		a_movie->CreateString(&args[0], a_path.c_str());
		int count = 2;
		if (a_out) {
			args[1] = *a_out;
			args[2] = RE::GFxValue(true);
			count   = 3;
		} else {
			args[1] = RE::GFxValue(true);
		}

		RE::GFxValue result;
		if (!charGen.Invoke(a_fn, &result, args, count))
			return false;
		return !(result.IsBool() && result.GetBool()) && !(result.IsNumber() && result.GetNumber() != 0.0);
	}

	int ArraySize(const RE::GFxValue& a_object, const char* a_member)
	{
		RE::GFxValue array;
		return a_object.GetMember(a_member, &array) && array.IsArray() ? static_cast<int>(array.GetArraySize()) : 0;
	}

	// The game's own menu calls, as RaceMenu's movie makes them
	bool CallGame(RE::GFxMovieView* a_movie, const char* a_method, std::initializer_list<double> a_params)
	{
		RE::GFxValue delegate;
		if (!a_movie->GetVariable(&delegate, "_global.gfx.io.GameDelegate") || !delegate.IsObject())
			return false;

		RE::GFxValue args[2];
		a_movie->CreateString(&args[0], a_method);
		a_movie->CreateArray(&args[1]);
		for (const double param : a_params)
			args[1].PushBack(RE::GFxValue(param));
		return delegate.Invoke("call", nullptr, args, 2);
	}

	using PresetJson::Jslot;
	using PresetJson::JslotPart;

	std::optional<Jslot> ReadJslot(const fs::path& a_file)
	{
		std::ifstream in(a_file, std::ios::binary);
		if (!in)
			return std::nullopt;
		std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

		Jslot preset;
		if (const auto error = glz::read<glz::opts{ .error_on_unknown_keys = false }>(preset, text)) {
			logger::warn("Presets: couldn't read {}: {}", a_file.filename().string(), glz::format_error(error, text));
			return std::nullopt;
		}
		return preset;
	}

	RE::BGSHeadPart* PartOf(const JslotPart& a_part, RE::TESDataHandler* a_dataHandler)
	{
		const auto bar = a_part.formIdentifier.rfind('|');
		if (!a_dataHandler || bar == std::string::npos)
			return nullptr;
		RE::FormID  local = 0;
		const char* first = a_part.formIdentifier.data() + bar + 1;
		const char* last  = a_part.formIdentifier.data() + a_part.formIdentifier.size();
		if (std::from_chars(first, last, local, 16).ec != std::errc{})
			return nullptr;
		return a_dataHandler->LookupForm<RE::BGSHeadPart>(local, a_part.formIdentifier.substr(0, bar));
	}

	// A preset's face tint, slot by slot from its tintInfo
	struct TintLayer
	{
		int                  slot = 0;  // in the race's list of tint masks
		std::string          mask;
		std::array<float, 4> colour{};
	};

	std::vector<TintLayer> TintsOf(const Jslot& a_preset)
	{
		std::vector<TintLayer> out;
		out.reserve(a_preset.tintInfo.size());
		for (const auto& tint : a_preset.tintInfo) {
			const auto argb = tint.color;
			out.push_back({ tint.index, tint.texture,
				{ ((argb >> 16) & 0xFF) / 255.0f, ((argb >> 8) & 0xFF) / 255.0f, (argb & 0xFF) / 255.0f, ((argb >> 24) & 0xFF) / 255.0f } });
		}
		std::ranges::stable_sort(out, {}, &TintLayer::slot);
		return out;
	}

	std::vector<TintLayer> ReadTints(const fs::path& a_file)
	{
		const auto preset = ReadJslot(a_file);
		return preset ? TintsOf(*preset) : std::vector<TintLayer>{};
	}

	// The preset's hair colour, packed as RGB, from its actor block
	std::optional<std::uint32_t> ReadHairColour(const fs::path& a_file)
	{
		const auto preset = ReadJslot(a_file);
		return preset ? preset->actor.hairColor : std::nullopt;
	}

	// The races whose tint masks the preset's tints were made on, from those its parts allow, or every playable one when they
	// don't say. Each slot names its mask, so the race with the most in the same places is who it was made for. Unchanged when
	// none stand out, e.g. human races sharing their masks
	std::vector<RE::TESRace*> RacesByTints(const std::vector<TintLayer>& a_tints, const std::vector<RE::TESRace*>& a_races, int a_sex)
	{
		if (a_tints.empty())
			return a_races;

		std::vector<RE::TESRace*> candidates = a_races;
		if (candidates.empty()) {
			if (auto* dataHandler = RE::TESDataHandler::GetSingleton()) {
				for (auto* race : dataHandler->GetFormArray<RE::TESRace>()) {
					if (race && race->data.flags.any(RE::RACE_DATA::Flag::kPlayable))
						candidates.push_back(race);
				}
			}
		}

		if (candidates.empty())
			return a_races;

		std::vector<std::pair<RE::TESRace*, int>> scored;
		for (auto* race : candidates) {
			auto* assets = race->faceRelatedData[a_sex == 1 ? RE::SEXES::kFemale : RE::SEXES::kMale];
			int   score  = 0;
			for (const auto& tint : a_tints) {
				const auto  slot  = static_cast<std::uint32_t>(tint.slot);
				auto*       asset = assets && assets->tintMasks && slot < assets->tintMasks->size() ? (*assets->tintMasks)[slot] : nullptr;
				const char* name  = asset ? asset->texture.file.textureName.c_str() : nullptr;
				score += name && _stricmp(name, tint.mask.c_str()) == 0 ? 1 : 0;
			}
			scored.emplace_back(race, score);
		}

		const int best = std::ranges::max(scored, {}, &std::pair<RE::TESRace*, int>::second).second;
		if (best == 0 || std::ranges::all_of(scored, [&](const auto& a_entry) { return a_entry.second == best; }))
			return a_races;

		std::vector<RE::TESRace*> out;
		for (const auto& [race, score] : scored) {
			if (score == best)
				out.push_back(race);
		}
		return out;
	}

	// The head parts name who a preset was made for: the face its sex, and the races every part is for, as a face shared by many
	// races is narrowed by eyes or brows made for one. The file's read for it, as RaceMenu's reader only hands back the parts' names
	void ReadBody(const fs::path& a_file, std::vector<RE::TESRace*>& a_races, int& a_sex)
	{
		const auto preset = ReadJslot(a_file);
		if (!preset)
			return;
		const auto tints = TintsOf(*preset);

		const auto racesOf = [](RE::BGSHeadPart* a_part) {
			std::vector<RE::TESRace*> races;
			if (a_part && a_part->validRaces) {
				a_part->validRaces->ForEachForm([&](RE::TESForm* a_form) {
					if (auto* race = a_form ? a_form->As<RE::TESRace>() : nullptr)
						races.push_back(race);
					return RE::BSContainer::ForEachResult::kContinue;
				});
			}
			return races;
		};

		auto*                         dataHandler = RE::TESDataHandler::GetSingleton();
		RE::BGSHeadPart*              face        = nullptr;
		std::vector<RE::BGSHeadPart*> others;
		for (const auto& part : preset->headParts) {
			auto* head = PartOf(part, dataHandler);
			if (head && head->type == RE::BGSHeadPart::HeadPartType::kFace)
				face = head;
			else if (head)
				others.push_back(head);
		}
		if (!face) {
			a_races = RacesByTints(tints, a_races, a_sex);
			return;
		}

		const bool male   = face->flags.all(RE::BGSHeadPart::Flag::kMale);
		const bool female = face->flags.all(RE::BGSHeadPart::Flag::kFemale);
		if (male != female)
			a_sex = female ? 1 : 0;

		// The races whose own default head it is, as a face is made for those, e.g. FemaleHeadHighElf for High Elves, whereas
		// its valid races are a list shared by many
		if (dataHandler) {
			std::vector<RE::TESRace*> owners;
			for (auto* race : dataHandler->GetFormArray<RE::TESRace>()) {
				for (const auto sex : { RE::SEXES::kMale, RE::SEXES::kFemale }) {
					if (a_sex >= 0 && sex != (a_sex == 1 ? RE::SEXES::kFemale : RE::SEXES::kMale))
						continue;
					auto* data = race ? race->faceRelatedData[sex] : nullptr;
					if (data && data->headParts && std::ranges::find(*data->headParts, face) != data->headParts->end() && std::ranges::find(owners, race) == owners.end())
						owners.push_back(race);
				}
			}
			if (!owners.empty()) {
				a_races = RacesByTints(tints, owners, a_sex);  // a default head can be many races', e.g. those made from Nords
				return;
			}
		}

		// Each part keeps only the races it shares, unless none would be left, as some parts list races loosely
		a_races = racesOf(face);
		for (auto* other : others) {
			const auto                theirs = racesOf(other);
			std::vector<RE::TESRace*> shared;
			for (auto* race : a_races) {
				if (std::ranges::find(theirs, race) != theirs.end())
					shared.push_back(race);
			}
			if (!shared.empty())
				a_races = std::move(shared);
		}

		// Parts are often shared by many races, but a race's tint masks are its own
		a_races = RacesByTints(tints, a_races, a_sex);
	}

	// A head part's races best first: playable, then as vampiric as the player is. Its list can start with ones nobody plays,
	// e.g. the elder races
	std::vector<RE::TESRace*> RankRaces(const std::vector<RE::TESRace*>& a_races)
	{
		auto*      player  = RE::PlayerCharacter::GetSingleton();
		auto*      own     = player ? player->GetRace() : nullptr;
		const bool vampire = own && own->HasKeywordString("Vampire");

		auto ranked = a_races;
		(void)std::ranges::stable_partition(ranked, [&](RE::TESRace* a_race) { return a_race->HasKeywordString("Vampire") == vampire; });
		(void)std::ranges::stable_partition(ranked, [](RE::TESRace* a_race) { return a_race->data.flags.any(RE::RACE_DATA::Flag::kPlayable); });
		return ranked;
	}

	// The preset's tint as FUCK lays it over the face: each slot is the race's mask at that place in its list, as a load puts it
	// there. The game's own tint pass isn't used, as a copy made at runtime shares the player's tint and would change their face
	struct FaceTint
	{
		std::vector<std::string>                masks;
		std::vector<FUCK::ModelRenderTintLayer> layers;
	};

	FaceTint TintFor(RE::Actor* a_actor, const std::vector<TintLayer>& a_tints)
	{
		FaceTint out;
		auto*    base   = a_actor ? a_actor->GetActorBase() : nullptr;
		auto*    race   = base ? base->race : nullptr;
		auto*    assets = race ? race->faceRelatedData[base->IsFemale() ? RE::SEXES::kFemale : RE::SEXES::kMale] : nullptr;
		if (!assets || !assets->tintMasks)
			return out;

		// A path as the two lists write it: slashes one way, any case, without the leading textures folder
		const auto fold = [](std::string_view a_path) {
			std::string out(a_path);
			std::ranges::replace(out, '/', '\\');
			std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (out.starts_with("textures\\"))
				out.erase(0, 9);
			return out;
		};

		out.masks.reserve(a_tints.size());
		for (const auto& tint : a_tints) {
			const auto  slot  = static_cast<std::uint32_t>(tint.slot);
			auto*       asset = slot < assets->tintMasks->size() ? (*assets->tintMasks)[slot] : nullptr;
			const char* name  = asset ? asset->texture.file.textureName.c_str() : nullptr;
			if (!name || !*name || tint.colour[3] <= 0.0f)
				continue;
			// Only where the race's mask in that place is the one the preset was made with, as RaceMenu applies it. A preset made
			// with a tint pack this load order hasn't got names masks the race doesn't have there, and the race's own in their
			// place, a war paint, say, would be drawn on the portrait though the preset puts nothing there
			if (!tint.mask.empty() && fold(tint.mask) != fold(name)) {
				continue;
			}
			out.masks.emplace_back(name);

			FUCK::ModelRenderTintLayer layer;
			std::ranges::copy(tint.colour, layer.colour);
			out.layers.push_back(layer);
		}
		for (std::size_t i = 0; i < out.layers.size(); ++i)
			out.layers[i].mask = out.masks[i].c_str();
		return out;
	}

	// The preset's race as RaceMenu lists it, preferring the player's own, then one as vampiric as the player is
	bool ChangeRace(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, const std::vector<RE::TESRace*>& a_races)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* own    = player ? player->GetRace() : nullptr;
		if (!own || std::ranges::find(a_races, own) != a_races.end())
			return false;

		const auto ranked = RankRaces(a_races);

		RE::GFxValue itemList, entries;
		if (!a_menuInstance.GetMember("itemList", &itemList) || !itemList.GetMember("entryList", &entries) || !entries.IsArray())
			return false;

		for (auto* race : ranked) {
			const char* name = race->GetFullName();
			if (!name || !*name)
				continue;

			for (std::uint32_t i = 0; i < entries.GetArraySize(); ++i) {
				RE::GFxValue entry, type, text, raceID;
				if (!entries.GetElement(i, &entry) || !entry.GetMember("type", &type) || !type.IsNumber() || type.GetNumber() != kEntryRace)
					continue;
				if (!entry.GetMember("text", &text) || !text.IsString() || std::string_view(text.GetString()) != name || !entry.GetMember("raceID", &raceID))
					continue;

				// As RaceMenu's own race list does it, less the zoom it asks for
				RE::GFxValue listState, icon;
				if (itemList.GetMember("listState", &listState))
					listState.SetMember("activeEntry", entry);
				itemList.Invoke("requestUpdate", nullptr, nullptr, 0);
				if (a_menuInstance.GetMember("loadingIcon", &icon))
					icon.SetMember("_visible", RE::GFxValue(true));
				if (!CallGame(a_movie, "ChangeRace", { raceID.GetNumber(), -1.0 }))
					return false;
				a_menuInstance.SetMember("bRaceChanging", RE::GFxValue(true));
				logger::info("Presets: switched to {} for the preset", name);
				return true;
			}
		}
		return false;
	}

	// Through RaceMenu's own sex slider, as moving it does
	bool ChangeSex(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, int a_sex)
	{
		RE::GFxValue itemList, entries;
		if (!a_menuInstance.GetMember("itemList", &itemList) || !itemList.GetMember("entryList", &entries) || !entries.IsArray())
			return false;

		for (std::uint32_t i = 0; i < entries.GetArraySize(); ++i) {
			RE::GFxValue entry, type, callback, sliderID;
			if (!entries.GetElement(i, &entry) || !entry.GetMember("type", &type) || !type.IsNumber() || type.GetNumber() != kEntrySlider)
				continue;
			if (!entry.GetMember("callbackName", &callback) || !callback.IsString() || Lower(callback.GetString()).find("sex") == std::string::npos)
				continue;
			if (!entry.GetMember("sliderID", &sliderID) || !sliderID.IsNumber())
				return false;

			entry.SetMember("position", RE::GFxValue(static_cast<double>(a_sex)));
			itemList.Invoke("requestUpdate", nullptr, nullptr, 0);
			return CallGame(a_movie, callback.GetString(), { static_cast<double>(a_sex), sliderID.GetNumber() });
		}

		logger::warn("Presets: couldn't find RaceMenu's sex slider, so the preset loads as the current sex");
		return false;
	}

	// RaceMenu's answer to dressing a copy, as its load returns whether it worked, handed on with the job it's for
	class CopyDressed : public RE::BSScript::IStackCallbackFunctor
	{
	public:
		explicit CopyDressed(std::uint32_t a_job) :
			_job(a_job) {}

		void operator()(RE::BSScript::Variable a_result) override
		{
			RacePresets::GetSingleton()->OnDressed(_job, a_result.IsBool() && a_result.GetBool());
		}
		void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

	private:
		std::uint32_t _job;
	};

	// RaceMenu's own load for an actor, taking the preset's name from its folder without the extension
	bool LoadOnto(RE::Actor* a_actor, const std::string& a_rel, RE::BGSColorForm* a_hair, std::uint32_t a_apply, std::uint32_t a_job)
	{
		auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		if (!vm || !a_actor)
			return false;
		const auto name = fs::path(a_rel).replace_extension().string();
		auto*      args = RE::MakeFunctionArguments(std::move(a_actor), RE::BSFixedString(name), std::move(a_hair), std::move(a_apply));
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback(new CopyDressed(a_job));
		return vm->DispatchStaticCall("CharGen", "LoadCharacterPresetEx", args, callback);
	}
}

void RacePresets::Initialize()
{
	LoadFavourites();
}

bool RacePresets::ReplacesPanel() const
{
	return Prefs().replacePresets && SKEE64Compat::IsPresent();
}

bool RacePresets::IsWindowOpen() const
{
	// Out of the console's way, as FUCK's windows draw over the game's menus
	auto* ui = RE::UI::GetSingleton();
	if (ui && ui->IsMenuOpen(RE::Console::MENU_NAME))
		return false;

	auto widget = RaceWidget::GetSingleton();
	return ReplacesPanel() && widget->IsRaceMenuOpen() && !widget->IsFittingRoomOpen() && !widget->IsJournalOpen() && widget->IsVisible() && _lastMode == 1;
}

// --- Race and sex ---

RacePresets::Body RacePresets::BodyOf(const std::string& a_rel)
{
	std::scoped_lock lock(_lock);
	const auto*      entry = Find(a_rel);
	return entry ? Body{ entry->races, entry->sex } : Body{};
}

bool RacePresets::StepSwitch(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, const Body& a_body, Switch& a_switch)
{
	// Waiting out the last change, at least a moment, at most a few seconds: until the player's the sex and race asked for, with a head,
	// and RaceMenu's loading icon gone. Not for RaceMenu's set-up of its sliders after, as its timer runs late, and the load reloads
	// them itself
	if (a_switch.waiting) {
		auto*        player = RE::PlayerCharacter::GetSingleton();
		auto*        npc    = player ? player->GetActorBase() : nullptr;
		RE::GFxValue icon, visible, changing;
		const bool   shown        = a_menuInstance.GetMember("loadingIcon", &icon) && icon.GetMember("_visible", &visible) && visible.GetBool();
		const bool   raceChanging = a_menuInstance.GetMember("bRaceChanging", &changing) && changing.GetBool();
		const bool   sexDone      = a_body.sex < 0 || (npc && npc->IsFemale() == (a_body.sex == 1));
		const bool   raceDone     = !a_switch.raceTried || a_body.races.empty() || (player && std::ranges::find(a_body.races, player->GetRace()) != a_body.races.end());
		const bool   headDone     = player && player->Get3D() && player->GetFaceNodeSkinned();
		const bool   busy         = shown || raceChanging || !sexDone || !raceDone || !headDone;
		const double waited       = Since(a_switch.since);
		if (waited < kSwitchMin || (busy && waited < kSwitchMax))
			return false;
		a_switch.waiting = false;
	}

	auto* player = RE::PlayerCharacter::GetSingleton();
	auto* base   = player ? player->GetActorBase() : nullptr;
	if (!base)
		return true;

	if (!a_switch.sexTried && a_body.sex >= 0 && base->IsFemale() != (a_body.sex == 1)) {
		a_switch.sexTried = true;
		if (ChangeSex(a_movie, a_menuInstance, a_body.sex)) {
			a_switch.waiting = true;
			a_switch.since   = std::chrono::steady_clock::now();
			return false;
		}
	}

	if (!a_switch.raceTried && !a_body.races.empty()) {
		a_switch.raceTried = true;
		if (ChangeRace(a_movie, a_menuInstance, a_body.races)) {
			a_switch.waiting = true;
			a_switch.since   = std::chrono::steady_clock::now();
			return false;
		}
	}
	return true;
}

// --- Files ---

void RacePresets::Scan()
{
	std::vector<Entry> found;

	std::error_code ec;
	const fs::path  root{ kPresetsDir };
	if (fs::is_directory(root, ec)) {
		for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
			if (ec)
				break;
			if (!it->is_regular_file(ec) || Lower(it->path().extension().string()) != ".jslot")
				continue;

			// Its last few names, as deep as the walk went. fs::relative resolves the file to where it really is, which under a mod
			// manager is the mod's own folder, so it would climb out of the presets folder to get there
			fs::path rel;
			auto     part = it->path().end();
			for (int i = 0; i <= it.depth() && part != it->path().begin(); ++i)
				--part;
			for (; part != it->path().end(); ++part)
				rel /= *part;

			Entry entry;
			entry.rel         = rel.string();
			entry.name        = it->path().stem().string();
			entry.folder      = fs::path(entry.rel).parent_path().string();
			entry.portrait    = PortraitPath(entry.rel);
			entry.fileTime    = WriteTime(it->path());
			entry.hasPortrait = fs::exists(entry.portrait, ec) && WriteTime(entry.portrait) >= entry.fileTime;  // remade once edited
			found.push_back(std::move(entry));
		}
	}

	// The top folder first, then folders and names as a file list sorts them
	std::ranges::sort(found, [](const Entry& a, const Entry& b) {
		if (a.folder.empty() != b.folder.empty())
			return a.folder.empty();
		if (const int c = _stricmp(a.folder.c_str(), b.folder.c_str()); c != 0)
			return c < 0;
		return _stricmp(a.name.c_str(), b.name.c_str()) < 0;
	});

	std::scoped_lock lock(_lock);

	// What's already loaded and read carries over, where the file hasn't changed
	for (auto& entry : found) {
		if (auto* old = Find(entry.rel); old && old->fileTime == entry.fileTime) {
			entry.image          = std::move(old->image);
			entry.imageAsked     = old->imageAsked;
			entry.portraitFailed = old->portraitFailed;
			entry.read           = old->read;
			entry.mods           = std::move(old->mods);
			entry.missingMods    = std::move(old->missingMods);
			entry.headParts      = old->headParts;
			entry.colours        = old->colours;
			entry.sliders        = old->sliders;
			entry.races          = std::move(old->races);
			entry.sex            = old->sex;
		}
	}
	_entries = std::move(found);
}

void RacePresets::LoadFavourites()
{
	CSimpleIniA ini;
	ini.SetUnicode();
	if (ini.LoadFile(FavouritesPath().c_str()) < 0)
		return;

	CSimpleIniA::TNamesDepend keys;
	ini.GetAllKeys("Favourites", keys);
	for (const auto& key : keys)
		_favourites.insert(Lower(key.pItem));
}

void RacePresets::SaveFavourites() const
{
	CSimpleIniA ini;
	ini.SetUnicode();
	for (const auto& rel : _favourites)
		ini.SetBoolValue("Favourites", rel.c_str(), true);

	std::error_code ec;
	fs::create_directories(ConfigDir(), ec);
	ini.SaveFile(FavouritesPath().c_str());
}

void RacePresets::ToggleFavourite(const std::string& a_rel)
{
	const auto key = Lower(a_rel);
	if (!_favourites.erase(key))
		_favourites.insert(key);
	SaveFavourites();
}

RacePresets::Entry* RacePresets::Find(const std::string& a_rel)
{
	const auto it = std::ranges::find(_entries, a_rel, &Entry::rel);
	return it != _entries.end() ? &*it : nullptr;
}

bool RacePresets::Matches(const Entry& a_entry) const
{
	if (_favouritesOnly && !_favourites.contains(Lower(a_entry.rel)))
		return false;
	return _search.empty() || Lower(a_entry.rel).find(Lower(_search)) != std::string::npos;
}

std::size_t RacePresets::CountMissingPortraits() const
{
	return static_cast<std::size_t>(std::ranges::count_if(_entries, [](const Entry& e) { return !e.hasPortrait && !e.portraitFailed; }));
}

// --- The movie ---

void RacePresets::InstallHooks(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance)
{
	RE::GFxValue presetEditor, showAll;
	if (!a_menuInstance.GetMember("presetEditor", &presetEditor) || !presetEditor.IsObject() || presetEditor.HasMember("FUCK_origShowAll"))
		return;
	if (!presetEditor.GetMember("ShowAll", &showAll) || !showAll.IsObject())
		return;

	// RaceMenu's own panel stays hidden while ours stands in, so its bar and file dialog never come up over the window
	class ShowAllHandler : public RE::GFxFunctionHandler
	{
	public:
		void Call(Params& a_params) override
		{
			if (!a_params.thisPtr)
				return;
			RE::GFxValue show(a_params.argCount > 0 && a_params.args[0].GetBool() && !RacePresets::GetSingleton()->ReplacesPanel());
			a_params.thisPtr->Invoke("FUCK_origShowAll", a_params.retVal, &show, 1);
		}
	};

	presetEditor.SetMember("FUCK_origShowAll", showAll);
	RE::GFxValue handler;
	a_movie->CreateFunction(&handler, new ShowAllHandler());
	presetEditor.SetMember("ShowAll", handler);
}

void RacePresets::OnAdvanceMovie(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, int a_mode)
{
	_lastMode = a_mode;

	// RaceMenu's panel edge, measured while its slider list is on screen, so this panel can match its width, themes included
	if (a_mode == 0)
		RaceCamera::GetSingleton()->MeasureSliderPanelEdge();

	// The setting flipped while on the tab, so RaceMenu's panel comes back or goes
	const bool replace = ReplacesPanel();
	if (replace != _lastReplace) {
		_lastReplace = replace;
		RE::GFxValue presetEditor;
		if (a_mode == 1 && a_menuInstance.GetMember("presetEditor", &presetEditor)) {
			RE::GFxValue show(true);
			presetEditor.Invoke("ShowAll", nullptr, &show, 1);
		}
	}

	const bool open = IsWindowOpen();
	if (open && !_wasOpen) {
		_scanAsk  = true;
		_autoHeld = false;
	}
	_wasOpen = open;

	// Read each update, as the game turns its character creation off on its own time
	_raceSexSafe = RaceSexSafe(a_menuInstance);

	// Made on whichever tab, as nothing on screen changes
	StepPortraits();

	// The face framed while the window's open, as RaceMenu moves its camera for every change of race and sex, and out for one sex and
	// not back for the other
	RaceCamera::GetSingleton()->SetFaceFraming(open);

	if (!open) {
		if (_pendingLoad || _framingHeldUntil >= 0.0)
			RaceCamera::GetSingleton()->HoldFraming(false);
		_pendingLoad.reset();
		_framingHeldUntil = -1.0;
		return;
	}

	bool                       scan = false;
	std::optional<std::string> load, save;
	bool                       remake = false;
	{
		std::scoped_lock lock(_lock);
		scan      = std::exchange(_scanAsk, false);
		load      = std::exchange(_loadAsk, std::nullopt);
		save      = std::exchange(_saveAsk, std::nullopt);
		remake    = std::exchange(_remakeAsk, false);
	}

	if (scan) {
		Scan();
		_autoHeld = false;
	}

	// The framing held from the ask until the new head's built, so the switch and the load show as one move of the camera
	if (load) {
		_pendingLoad = PendingLoad{ *load, _raceSexSafe && Prefs().matchRaceSex ? BodyOf(*load) : Body{}, {} };
		RaceCamera::GetSingleton()->HoldFraming(true);
		_framingHeldUntil = -1.0;
		logger::info("Camera log: load asked for {}", *load);  // temporary
	}
	// No new portrait copies while a load's under way and a while after, as RaceMenu finishes it through its scripts, its hair
	// colour and tints coming late, and at random, while a copy's load has the script engine busy
	if (_pendingLoad) {
		std::scoped_lock lock(_lock);
		_holdCopiesUntil = _clock + kLoadHold;
	}
	// Not while a portrait copy's being dressed or built: RaceMenu's load on the player crashed in the game's race menu with one under
	// way. New ones are held above, so those under way finish in a moment
	const bool copyBusy = std::ranges::any_of(_copies, [](const Copy& a_copy) { return a_copy.step != Step::kIdle && a_copy.step != Step::kDraw; });
	if (_pendingLoad && !copyBusy && StepSwitch(a_movie, a_menuInstance, _pendingLoad->body, _pendingLoad->change)) {
		logger::info("Camera log: switched, loading");  // temporary
		LoadPreset(a_movie, a_menuInstance, _pendingLoad->rel);
		_pendingLoad.reset();
		_framingHeldUntil = _clock + kFramingHoldMax;
		_framingLoadedAt  = _clock;
		_framingStillFor  = 0.0;
		_framingRebuilt   = false;
		auto* player      = RE::PlayerCharacter::GetSingleton();
		_framingModel     = player ? player->Get3D(false) : nullptr;
	}

	// Let go once the model's been rebuilt for the load and its head's held still, posed, so the framing moves onto it once, or
	// after a while regardless. Not on stillness alone, as the head's still in the moment before the rebuild
	if (_framingHeldUntil >= 0.0 && !_pendingLoad) {
		auto*       player = RE::PlayerCharacter::GetSingleton();
		auto*       model  = player ? player->Get3D(false) : nullptr;
		const auto* head   = model ? model->GetObjectByName("NPC Head [Head]") : nullptr;
		const auto  at     = head ? head->world.translate : RE::NiPoint3{};
		_framingRebuilt   |= model != _framingModel || (head && at.GetDistance(_framingHeadAt) >= kFramingStillMove && _clock - _framingLoadedAt >= kFramingSettle);
		_framingStillFor   = head && at.GetDistance(_framingHeadAt) < kFramingStillMove ? _framingStillFor + _clockStep : 0.0;
		_framingHeadAt     = at;
		const double since = _clock - _framingLoadedAt;
		if (((_framingRebuilt || since >= kFramingNoRebuild) && since >= kFramingSettle && _framingStillFor >= kFramingStill) || _clock >= _framingHeldUntil) {
			logger::info("Camera log: letting go {:.2f}s after the load, rebuilt {}", since, _framingRebuilt);  // temporary
			RaceCamera::GetSingleton()->HoldFraming(false);
			_framingHeldUntil = -1.0;
		}
	}

	// A new preset, or one saved over, gets its portrait made like any missing one
	if (save && SavePreset(a_movie, *save)) {
		Scan();
		_autoHeld = false;
	}

	ReadSome(a_movie, kReadsAFrame);

	// Missing portraits made as they're found, on opening and as presets are added. One that couldn't be made isn't missing, so a
	// failure can't start it over and over; Remake tries those again
	if (remake) {
		StartPortraits(true);
	} else if (!_autoHeld && [&] { std::scoped_lock lock(_lock); return !_portraits.running && CountMissingPortraits() > 0; }()) {
		StartPortraits(false);
	}
}

void RacePresets::OnRaceMenuClose()
{
	std::scoped_lock lock(_lock);
	StopPortraits();

	// What's left is deleted once RaceMenu's work on it has run, on the game's thread, as the movie updates have stopped
	std::thread([] {
		std::this_thread::sleep_for(kLetGoAfter);
		if (auto* tasks = SKSE::GetTaskInterface())
			tasks->AddTask([] { DeleteDone(true); });
	}).detach();

	for (auto& entry : _entries) {
		entry.image.Reset();
		entry.imageAsked = false;
	}
	_lastMode = -1;
	_wasOpen  = false;
}

void RacePresets::ReadSome(RE::GFxMovieView* a_movie, int a_count)
{
	std::vector<std::string> todo;
	{
		std::scoped_lock lock(_lock);
		for (const auto& entry : _entries) {
			if (!entry.read && static_cast<int>(todo.size()) < a_count)
				todo.push_back(entry.rel);
		}
	}

	for (const auto& rel : todo) {
		RE::GFxValue out;
		a_movie->CreateObject(&out);
		const bool ok = CallCharGen(a_movie, "ReadPreset", std::format("{}\\{}", kPresetsDir, rel), &out);

		std::vector<RE::TESRace*> races;
		int                       sex = -1;
		ReadBody(fs::path(kPresetsDir) / rel, races, sex);

		std::vector<std::string> mods, missing;
		if (ok) {
			RE::GFxValue array;
			if (out.GetMember("mods", &array) && array.IsArray()) {
				for (std::uint32_t i = 0; i < array.GetArraySize(); ++i) {
					RE::GFxValue mod, name, index;
					if (!array.GetElement(i, &mod) || !mod.GetMember("name", &name) || !name.IsString())
						continue;
					mods.emplace_back(name.GetString());
					// skee marks a plugin that isn't loaded with index 255
					if (mod.GetMember("loadedIndex", &index) && index.IsNumber() && index.GetNumber() == 255.0)
						missing.emplace_back(name.GetString());
				}
			}
		}

		std::scoped_lock lock(_lock);
		if (auto* entry = Find(rel)) {
			entry->read        = true;
			entry->mods        = std::move(mods);
			entry->missingMods = std::move(missing);
			entry->headParts   = ok ? ArraySize(out, "headParts") : 0;
			entry->colours     = ok ? ArraySize(out, "tints") : 0;
			entry->sliders     = ok ? ArraySize(out, "morphs") : 0;
			entry->races       = std::move(races);
			entry->sex         = sex;
		}
	}
}

namespace
{
	void SendModEvent(const char* a_name, const std::string& a_text = {})
	{
		SKSE::ModCallbackEvent event{ a_name, RE::BSFixedString(a_text), 0.0f, nullptr };
		if (auto* source = SKSE::GetModCallbackEventSource())
			source->SendEvent(&event);
	}

	// The preset's tints and hair colour on the player, as RaceMenu's scripts would put them a half second on at best, and seconds on
	// with Papyrus busy. Its load sets the tints too, but its slider reload sets the race's back
	void ApplyLook(const fs::path& a_file)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* base   = player ? player->GetActorBase() : nullptr;
		const auto preset = ReadJslot(a_file);
		if (!base || !preset)
			return;

		auto& masks = player->GetPlayerRuntimeData().tintMasks;
		for (const auto& tint : preset->tintInfo) {
			auto* mask = tint.index >= 0 && static_cast<std::uint32_t>(tint.index) < masks.size() ? masks[tint.index] : nullptr;
			if (!mask)
				continue;
			mask->color.red   = static_cast<std::uint8_t>((tint.color >> 16) & 0xFF);
			mask->color.green = static_cast<std::uint8_t>((tint.color >> 8) & 0xFF);
			mask->color.blue  = static_cast<std::uint8_t>(tint.color & 0xFF);
			mask->alpha       = ((tint.color >> 24) & 0xFF) / 255.0f;
			if (mask->alpha > 0.0f && mask->texture)
				mask->texture->textureName = tint.texture;  // as RaceMenu's load does, only for the layers that show
		}
		player->UpdateSkinColor();

		// The hair colour on RaceMenu's own colour form when the player wears it, else on one of ours until its script puts its own on
		if (const auto colour = preset->actor.hairColor; colour && base->headRelatedData) {
			auto*      current  = base->headRelatedData->hairColor;
			const auto* file    = current ? current->GetFile(0) : nullptr;
			const bool  theirs  = file && Lower(std::string(file->GetFilename())).starts_with("racemenu");
			static RE::BGSColorForm* own = [] {
				auto* colors = RE::IFormFactory::GetConcreteFormFactoryByType<RE::BGSColorForm>();
				return colors ? colors->Create() : nullptr;
			}();
			if (auto* form = theirs ? current : own) {
				form->color.red   = static_cast<std::uint8_t>((*colour >> 16) & 0xFF);
				form->color.green = static_cast<std::uint8_t>((*colour >> 8) & 0xFF);
				form->color.blue  = static_cast<std::uint8_t>(*colour & 0xFF);
				form->color.alpha = 0xFF;
				base->headRelatedData->hairColor = form;
			}
			SendModEvent("RSM_HairColorChange", std::to_string(*colour));
		}
	}
}

bool RacePresets::LoadFile(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, const std::string& a_dataPath)
{
	// RaceMenu's own load, applying the whole preset to the player through skee
	RE::GFxValue data;
	a_movie->CreateObject(&data);
	if (!CallCharGen(a_movie, "LoadPreset", a_dataPath, &data))
		return false;

	// RaceMenu's follow-up done here rather than by its own, which has its scripts save the tints, then half a second on, on its timer,
	// reloads the sliders and has them load the tints back. Its timer runs late, and its scripts later still with Papyrus busy, so the
	// tints from before could be saved and put back over the preset's. Its sculpt history dropped, as it does
	RE::GFxValue vertexEditor;
	if (a_menuInstance.GetMember("vertexEditor", &vertexEditor))
		vertexEditor.Invoke("unloadAssets", nullptr, nullptr, 0);

	// The sliders reloaded now, which also rebuilds the model, then the preset's tints and hair colour put on, as the reload sets the
	// race's. Its scripts then save those and load them back, which refreshes the makeup lists and the face's tint
	RE::GFxValue charGen;
	if (GetCharGen(a_movie, charGen))
		charGen.Invoke("ReloadSliders", nullptr, nullptr, 0);
	ApplyLook(a_dataPath);
	SendModEvent("RSM_RequestTintSave");
	SendModEvent("RSM_RequestTintLoad");
	return true;
}

bool RacePresets::LoadPreset(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, const std::string& a_rel)
{
	const auto name = fs::path(a_rel).stem().string();
	const bool ok   = LoadFile(a_movie, a_menuInstance, std::format("{}\\{}", kPresetsDir, a_rel));

	std::scoped_lock lock(_lock);
	_status    = ok ? std::format("{} {}", "$RACE_PresetLoaded"_T, name) : std::format("{} {}", "$RACE_PresetLoadFailed"_T, name);
	_statusBad = !ok;
	if (!ok)
		logger::warn("Presets: couldn't load {}", a_rel);
	return ok;
}

bool RacePresets::SavePreset(RE::GFxMovieView* a_movie, const std::string& a_name)
{
	auto rel = a_name;
	std::ranges::replace(rel, '/', '\\');
	if (Lower(fs::path(rel).extension().string()) != ".jslot")
		rel += ".jslot";

	std::error_code ec;
	fs::create_directories(fs::path(kPresetsDir) / fs::path(rel).parent_path(), ec);
	const bool ok = CallCharGen(a_movie, "SavePreset", std::format("{}\\{}", kPresetsDir, rel), nullptr);

	std::scoped_lock lock(_lock);
	_status    = ok ? std::format("{} {}", "$RACE_PresetSaved"_T, a_name) : std::format("{} {}", "$RACE_PresetSaveFailed"_T, a_name);
	_statusBad = !ok;
	if (ok) {
		_selected = rel;
		_saveName.clear();
	}
	return ok;
}

// --- Portraits ---

namespace
{

	RE::NiAVObject* FaceOf(RE::TESObjectREFR* a_ref)
	{
		auto* actor = a_ref ? a_ref->As<RE::Actor>() : nullptr;
		return actor && actor->Get3D() ? actor->GetFaceNodeSkinned() : nullptr;
	}

	// Whether the head built is the record's: its face part is among the shapes. A copy first shows a head of the player's parts it
	// was made from, and its own replaces it a moment later
	bool HeadIsOwn(RE::Actor* a_actor, RE::NiAVObject* a_face)
	{
		auto*       npc  = a_actor ? a_actor->GetActorBase() : nullptr;
		const char* want = nullptr;
		for (std::int8_t i = 0; npc && npc->headParts && i < npc->numHeadParts; ++i) {
			if (auto* part = npc->headParts[i]; part && part->type == RE::BGSHeadPart::HeadPartType::kFace)
				want = part->GetFormEditorID();
		}
		if (!want || !*want)
			return true;

		bool found = false;
		RE::BSVisit::TraverseScenegraphGeometries(a_face, [&](RE::BSGeometry* a_geometry) {
			found = _stricmp(a_geometry->name.c_str(), want) == 0;
			return found ? RE::BSVisit::BSVisitControl::kStop : RE::BSVisit::BSVisitControl::kContinue;
		});
		return found;
	}

	// Whether every shape's textures have arrived, as the game loads them after the model
	bool TexturesReady(RE::NiAVObject* a_face)
	{
		const auto ready = [](RE::NiSourceTexture* a_texture) {
			return !a_texture || a_texture->rendererTexture;
		};
		bool all = true;
		RE::BSVisit::TraverseScenegraphGeometries(a_face, [&](RE::BSGeometry* a_geometry) {
			auto* lighting = netimmerse_cast<RE::BSLightingShaderProperty*>(a_geometry->GetGeometryRuntimeData().shaderProperty.get());
			auto* material = lighting ? static_cast<RE::BSLightingShaderMaterialBase*>(lighting->material) : nullptr;
			if (material && (!ready(material->diffuseTexture.get()) || !ready(material->normalTexture.get()))) {
				all = false;
				return RE::BSVisit::BSVisitControl::kStop;
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		return all;
	}
}

void RacePresets::OnDressed(std::uint32_t a_job, bool a_ok)
{
	for (auto& copy : _copies) {
		if (copy.job == a_job)
			copy.dressed = a_ok ? 1 : -1;
	}
}

void RacePresets::OnDrawn(std::uint32_t a_job, bool a_ok)
{
	for (auto& copy : _copies) {
		if (copy.job == a_job)
			copy.drawn = a_ok ? 1 : -1;
	}
}

namespace
{
	// An empty skin of our own, which a copy wears in place of any body
	RE::TESObjectARMO* BareSkin()
	{
		static RE::TESObjectARMO* bare = [] {
			auto* armours = RE::IFormFactory::GetConcreteFormFactoryByType<RE::TESObjectARMO>();
			return armours ? armours->Create() : nullptr;
		}();
		return bare;
	}

	// A copy kept in the empty skin with no outfit. A distributor (SPID) gives a new actor its skin and outfit as it's placed, after
	// the record was emptied, e.g. Racial Skin Variance's body, and RaceMenu's work on that body's overlays crashed on a copy let go
	// this quickly, more so where the skin's textures are missing
	void KeepBare(RE::Actor* a_actor)
	{
		auto* npc  = a_actor ? a_actor->GetActorBase() : nullptr;
		auto* bare = BareSkin();
		if (!npc || !bare)
			return;
		if (npc->skin != bare) {
			logger::info("Presets: a portrait copy was given the skin {:08X}, put back to none", npc->skin ? npc->skin->GetFormID() : 0u);
			npc->skin = bare;
		}
		npc->defaultOutfit = nullptr;
		npc->sleepOutfit   = nullptr;
	}
}

bool RacePresets::PlaceCopy(Copy& a_copy, const Entry& a_entry)
{
	auto* player = RE::PlayerCharacter::GetSingleton();
	auto* base   = player ? player->GetActorBase() : nullptr;
	auto* npcs   = RE::IFormFactory::GetConcreteFormFactoryByType<RE::TESNPC>();
	auto* colors = RE::IFormFactory::GetConcreteFormFactoryByType<RE::BGSColorForm>();
	if (!base || !npcs || !colors)
		return false;

	// A record and hair colour of its own, as RaceMenu's load writes into both for good, made from the player's then given the
	// preset's race and sex, so the portrait is of who it was made for. New each time, as skee and the game's background head
	// building keep work on a record that outlives its copy, which crashed when a record was used again
	auto* npc  = npcs->Create();
	auto* hair = colors->Create();
	auto* head = static_cast<RE::TESNPC::HeadRelatedData*>(RE::malloc(sizeof(RE::TESNPC::HeadRelatedData)));
	if (!npc || !hair || !head)
		return false;
	npc->Copy(base);

	// Its head built from its own record, as the copy points at the player's for its face and would wear theirs whatever it's dressed in
	npc->faceNPC = nullptr;

	// No body and nothing worn, only the head, which comes from its head parts: an empty skin and no outfits. A portrait doesn't
	// show the body, and RaceMenu queues work on a body's overlays that crashes on a copy built and let go this quickly
	auto* const bare = BareSkin();
	if (bare)
		npc->skin = bare;
	npc->defaultOutfit = nullptr;
	npc->sleepOutfit   = nullptr;

	// The preset's hair colour, set here as RaceMenu's load onto the copy leaves its colour form black. The player's own when the
	// preset has none
	if (const auto colour = ReadHairColour(fs::path(kPresetsDir) / a_entry.rel)) {
		hair->color.red   = static_cast<std::uint8_t>((*colour >> 16) & 0xFF);
		hair->color.green = static_cast<std::uint8_t>((*colour >> 8) & 0xFF);
		hair->color.blue  = static_cast<std::uint8_t>(*colour & 0xFF);
		hair->color.alpha = 0xFF;
	} else if (base->headRelatedData && base->headRelatedData->hairColor) {
		hair->color = base->headRelatedData->hairColor->color;
	}

	// Its hair colour and face texture of its own, as the copy shares the player's, which would be written over otherwise
	head->faceDetails    = base->headRelatedData ? base->headRelatedData->faceDetails : nullptr;
	head->hairColor      = hair;
	npc->headRelatedData = head;

	// The race a load would leave them as: the player's own when the preset's head allows it, as a load keeps it then
	if (std::ranges::find(a_entry.races, base->race) != a_entry.races.end())
		npc->race = base->race;
	else if (const auto ranked = RankRaces(a_entry.races); !ranked.empty())
		npc->race = ranked.front();
	if (a_entry.sex == 1)
		npc->actorData.actorBaseFlags.set(RE::ACTOR_BASE_DATA::Flag::kFemale);
	else if (a_entry.sex == 0)
		npc->actorData.actorBaseFlags.reset(RE::ACTOR_BASE_DATA::Flag::kFemale);

	// Placed disabled, so it's dressed before its model's built: the model's then built once, wearing the preset, as a rebuild
	// afterwards never comes for an actor out of sight
	a_copy.ref  = player->PlaceObjectAtMe(npc, true);
	a_copy.hair = hair;
	auto* actor = a_copy.ref ? a_copy.ref->As<RE::Actor>() : nullptr;
	if (!actor)
		return false;
	KeepBare(actor);
	a_copy.ref->SetPosition(player->GetPosition() - RE::NiPoint3{ 0.0f, 0.0f, kCopyDepth });
	actor->EnableAI(false);
	if (npc->race && actor->GetRace() != npc->race)
		actor->SwitchRace(npc->race, false);

	return true;
}

void RacePresets::RemoveCopy(Copy& a_copy)
{
	if (a_copy.ref)
		LetGo(std::move(a_copy.ref));
	a_copy.hair = nullptr;
	a_copy.rel.clear();
	a_copy.step = Step::kIdle;
	a_copy.job  = ++_lastJob;  // any answer still on its way is for a portrait that's gone
}

void RacePresets::StopPortraits()
{
	for (auto& copy : _copies)
		RemoveCopy(copy);
	_portraits = {};
}

void RacePresets::StartPortraits(bool a_remake)
{
	// One run at a time, as the copies are shared
	std::scoped_lock lock(_lock);
	if (_portraits.running)
		return;
	for (const auto& entry : _entries) {
		if (a_remake || (!entry.hasPortrait && !entry.portraitFailed))
			_portraits.queue.push_back(entry.rel);
	}
	if (_portraits.queue.empty())
		return;

	// Done from the end, so the list fills in from the top
	std::ranges::reverse(_portraits.queue);
	_portraits.total   = _portraits.queue.size();
	_portraits.running = true;
}

void RacePresets::FinishCopy(Copy& a_copy, bool a_made)
{
	if (auto* entry = Find(a_copy.rel)) {
		entry->hasPortrait    = a_made;
		entry->portraitFailed = !a_made;
		entry->image.Reset();
		entry->imageAsked = false;
	}
	if (!a_made)
		logger::warn("Presets: couldn't make a portrait for {} (stuck {})", a_copy.rel, static_cast<int>(a_copy.step));
	RemoveCopy(a_copy);
}

void RacePresets::StepPortraits()
{
	// Held throughout, as the window reads the progress
	std::scoped_lock lock(_lock);
	DeleteDone(false);

	// The clock moves by the frame, at most a little, so a pause in the game isn't counted against a copy
	const auto now = std::chrono::steady_clock::now();
	_clockStep = _clockAt != std::chrono::steady_clock::time_point{} ? (std::min)(std::chrono::duration<double>(now - _clockAt).count(), kClockStepMax) : 0.0;
	_clock += _clockStep;
	_clockAt = now;

	if (std::exchange(_stopAsk, false) && _portraits.running) {
		StopPortraits();
		_autoHeld = true;
	}
	if (!_portraits.running)
		return;

	for (auto& copy : _copies)
		StepCopy(copy);

	if (_portraits.queue.empty() && std::ranges::all_of(_copies, [](const Copy& a_copy) { return a_copy.step == Step::kIdle; }))
		_portraits = {};
}

void RacePresets::StepCopy(Copy& a_copy)
{
	auto next = [&](Step a_step) {
		a_copy.step  = a_step;
		a_copy.since = _clock;
	};
	if (a_copy.step != Step::kIdle && _clock - a_copy.since > kStepMax) {
		FinishCopy(a_copy, false);
		return;
	}

	switch (a_copy.step) {
	case Step::kIdle:
		{
			if (_portraits.queue.empty() || _clock < _holdCopiesUntil)
				break;
			a_copy.rel = _portraits.queue.back();
			_portraits.queue.pop_back();
			a_copy.job       = ++_lastJob;
			a_copy.enableAt  = -1.0;
			a_copy.rebuilds  = 0;
			a_copy.dressed   = 0;
			a_copy.drawn   = 0;
			next(Step::kDress);

			// Its race and sex, should the list not have read it yet
			auto* entry = Find(a_copy.rel);
			if (entry && !entry->read && entry->races.empty() && entry->sex < 0)
				ReadBody(fs::path(kPresetsDir) / entry->rel, entry->races, entry->sex);
			if (!entry || !PlaceCopy(a_copy, *entry)) {
				FinishCopy(a_copy, false);
				break;
			}

			// The face only, as overlays, body morphs, and transforms aren't in a portrait, and each queues more work on the copy
			if (!LoadOnto(a_copy.ref->As<RE::Actor>(), a_copy.rel, a_copy.hair, kApplyFace, a_copy.job))
				FinishCopy(a_copy, false);
			break;
		}
	case Step::kDress:
		{
			const int dressed = a_copy.dressed;
			if (dressed == 0)
				break;
			if (dressed < 0) {
				FinishCopy(a_copy, false);
				break;
			}

			// Dressed, so its model's built now, wearing the preset. At once, unless it's waiting out a rebuild's gap
			if (a_copy.enableAt < 0.0)
				a_copy.enableAt = _clock;
			if (_clock < a_copy.enableAt)
				break;
			// Bare again before its model's built, as a distributor can have dressed it since
			KeepBare(a_copy.ref->As<RE::Actor>());
			a_copy.ref->Enable(false);
			next(Step::kBuild);
			break;
		}
	case Step::kBuild:
		{
			// The model, once it's arrived with its textures
			auto*        face   = FaceOf(a_copy.ref.get());
			const auto*  entry  = Find(a_copy.rel);
			const double waited = _clock - a_copy.since;
			auto*        actor  = a_copy.ref->As<RE::Actor>();
			if (!face || waited < kBuildMin)
				break;
			if (!entry) {
				FinishCopy(a_copy, false);
				break;
			}

			// The player's head, which a copy's first build often wears, so it's built again straight away, as waiting on its own can
			// take seconds. Disabled for a moment, then back through the enable. A rebuild's head gets its time, should it be slow too
			if (!HeadIsOwn(actor, face)) {
				if (a_copy.rebuilds > 0 && waited < kBuildMax)
					break;
				if (++a_copy.rebuilds > kRebuildsMax) {
					FinishCopy(a_copy, false);
					break;
				}
				a_copy.ref->Disable();
				a_copy.enableAt = _clock + kRebuildGap;
				next(Step::kDress);
				break;
			}
			if (waited < kBuildMax && !TexturesReady(face))
				break;

			// Its bones placed from its own pose, as out of sight nothing else updates it, and the face is posed by them
			RE::NiUpdateData update{};
			a_copy.ref->Get3D()->Update(update);

			const auto tint = TintFor(a_copy.ref->As<RE::Actor>(), ReadTints(fs::path(kPresetsDir) / entry->rel));

			FUCK::ModelRenderRequest request;
			request.model         = face;
			request.path          = entry->portrait.c_str();
			request.pixels        = kPortraitSize;
			request.supersample   = 3;  // finer edges on hair and brows
			request.frameFace     = true;  // one size, whatever hangs off the head
			request.faceTint      = tint.layers.data();
			request.faceTintCount = static_cast<std::uint32_t>(tint.layers.size());
			request.userdata      = reinterpret_cast<void*>(static_cast<std::uintptr_t>(a_copy.job.load()));
			request.callback      = [](const char*, bool a_ok, void* a_job) {
				RacePresets::GetSingleton()->OnDrawn(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(a_job)), a_ok);
			};
			if (!FUCK::RenderModel(request)) {
				FinishCopy(a_copy, false);
				break;
			}
			next(Step::kDraw);
			break;
		}
	case Step::kDraw:
		if (const int drawn = a_copy.drawn; drawn != 0)
			FinishCopy(a_copy, drawn > 0);
		break;
	}
}

// --- The window ---

void RacePresets::DrawWindow()
{
	// Text and spacing as RACE's other panels have them, following the widget's own scale. The cards keep their size
	FUCK::PushScale(RaceWidget::GetClusterScale());
	const float line = FUCK::GetFrameHeightWithSpacing();

	FUCK::Header("$RACE_PresetsTitle"_T);

	// Search and the favourites toggle
	{
		std::scoped_lock lock(_lock);
		const char* favLabel = "$RACE_PresetFavourites"_T;
		const float favW     = FUCK::CalcTextSize(favLabel).x + FUCK::GetFrameHeight() + FUCK::GetStyleVarVec(ImGuiStyleVar_ItemSpacing).x * 3.0f;
		FUCK::AlignTextToFramePadding();
		FUCK::TextUnformatted(ICON_FA_MAGNIFYING_GLASS);
		FUCK::SameLine();
		FUCK::SetNextItemWidth(std::max(FUCK::GetFrameHeight() * 4.0f, FUCK::GetContentRegionAvail().x - favW));
		FUCK::InputText("##RACE_PresetSearch", &_search);
		if (FUCK::IsItemHovered() && _search.empty())
			FUCK::SetTooltip("$RACE_PresetSearchTip"_T);
		FUCK::SameLine();
		(void)FUCK::Checkbox(favLabel, &_favouritesOnly, false, false);
	}

	// The cards take what the footer leaves, as it measured last frame
	if (_footerHeight <= 0.0f)
		_footerHeight = line * 7.0f;
	DrawCards(std::max(line * 3.0f, FUCK::GetContentRegionAvail().y - _footerHeight));

	const float top = FUCK::GetCursorScreenPos().y;
	DrawFooter();
	_footerHeight = FUCK::GetCursorScreenPos().y - top;
	FUCK::PopScale();
}

void RacePresets::DrawCards(float a_height)
{
	std::scoped_lock lock(_lock);

	if (_entries.empty()) {
		FUCK::BeginChild("##RACE_PresetCards", ImVec2(0.0f, a_height));
		FUCK::TextDisabledWrapped("$RACE_PresetNone"_T);
		FUCK::EndChild();
		return;
	}

	// The cards that pass the filters, by folder
	std::vector<std::pair<std::string, std::vector<Entry*>>> folders;
	for (auto& entry : _entries) {
		if (!Matches(entry))
			continue;
		if (folders.empty() || folders.back().first != entry.folder)
			folders.emplace_back(entry.folder, std::vector<Entry*>{});
		folders.back().second.push_back(&entry);
	}

	FUCK::BeginStickyList("##RACE_PresetCards", ImVec2(0.0f, a_height));
	if (folders.empty())
		FUCK::TextDisabledWrapped("$RACE_PresetNoMatch"_T);

	const float side = FUCK::Scale(kCardSide);
	for (auto& [folder, cards] : folders) {
		const std::string header = (folder.empty() ? std::string("$RACE_PresetTopFolder"_T) : folder) + "###" + folder;
		if (!FUCK::StickyHeader(header.c_str(), nullptr, static_cast<int>(cards.size()), ImGuiTreeNodeFlags_DefaultOpen))
			continue;

		FUCK::CardGrid(cards.size(), side, 1.0f, true, [&](std::size_t a_index, float a_side) {
			auto& entry = *cards[a_index];

			// Asked for as it comes into view, and kept until RaceMenu closes
			if (entry.hasPortrait && !entry.imageAsked) {
				FUCK::ImageRequest request;
				request.path   = entry.portrait.c_str();
				entry.image    = FUCK::Image::Request(request);
				entry.imageAsked = true;
			}

			const bool        capturing = std::ranges::any_of(_copies, [&](const Copy& a_copy) { return a_copy.step != Step::kIdle && a_copy.rel == entry.rel; });
			const std::string id        = "##" + entry.rel;

			FUCK::CardDesc desc;
			desc.id        = id.c_str();
			desc.name      = entry.name.c_str();
			desc.image     = entry.hasPortrait ? entry.image.operator void*() : nullptr;
			desc.state     = capturing ? FUCK::ImageState::kLoading : FUCK::ImageState::kNone;
			desc.glyph     = entry.hasPortrait ? nullptr : ICON_FA_USER;
			desc.side      = a_side;
			desc.selected  = entry.rel == _selected;
			desc.showStar  = true;
			desc.favourite = _favourites.contains(Lower(entry.rel));
			desc.tooltipPicture = std::round(kPortraitShown * FUCK::GetResolutionScale());  // shown large over its tooltip

			const auto r = FUCK::Card(desc);
			if (r.favouriteAsked)
				ToggleFavourite(entry.rel);
			else if (r.clicked)
				_selected = entry.rel;

			// A preset needing plugins that aren't loaded is marked, as it won't load as it was made
			if (!entry.missingMods.empty()) {
				const float  radius = std::max(3.0f, a_side * 0.05f);
				const ImVec2 centre(r.pictureMax.x - radius * 2.0f, r.pictureMin.y + radius * 2.0f);
				FUCK::DrawCircleFilled(centre, radius + 1.0f, ImVec4(0.0f, 0.0f, 0.0f, 0.6f));
				FUCK::DrawCircleFilled(centre, radius, ImVec4(0.95f, 0.55f, 0.15f, 1.0f));
			}

			if (r.hovered && !r.favouriteAsked) {
				// Its path without the extension, as every preset here is a .jslot
				std::string tip = fs::path(entry.rel).replace_extension().string();
				if (!entry.races.empty() || entry.sex >= 0) {
					tip += "\n";
					if (!entry.races.empty() && entry.races.front()->GetFullName())
						tip += std::format("{} ", entry.races.front()->GetFullName());
					if (entry.sex >= 0)
						tip += entry.sex == 1 ? "$RACE_PresetFemale"_T : "$RACE_PresetMale"_T;
				}
				if (entry.read) {
					tip += std::format("\n{} {}, {} {}, {} {}", entry.mods.size(), "$RACE_PresetPlugins"_T, entry.headParts, "$RACE_PresetParts"_T, entry.sliders, "$RACE_PresetSliders"_T);
					if (!entry.missingMods.empty()) {
						tip += "\n";
						tip += "$RACE_PresetMissing"_T;
						for (const auto& mod : entry.missingMods)
							tip += "\n  " + mod;
					}
				}
				FUCK::SetTooltip(tip.c_str());
			}
		});
	}
	FUCK::EndStickyList();
}

void RacePresets::DrawFooter()
{
	auto& prefs = Prefs();

	std::scoped_lock lock(_lock);
	const bool making = _portraits.running;

	FUCK::Separator();

	// The selected preset, and what loading it means
	const Entry* selected = nullptr;
	if (!_selected.empty()) {
		const auto it = std::ranges::find(_entries, _selected, &Entry::rel);
		selected      = it != _entries.end() ? &*it : nullptr;
	}

	if (selected) {
		FUCK::TextUnformatted(selected->name.c_str());
		if (!selected->missingMods.empty())
			FUCK::TextColored(ImVec4(0.95f, 0.55f, 0.15f, 1.0f), "%s %zu", "$RACE_PresetMissingCount"_T, selected->missingMods.size());
		else if (!selected->folder.empty())
			FUCK::TextDisabled("%s", selected->folder.c_str());
		else
			FUCK::TextDisabled("%s", "$RACE_PresetTopFolder"_T);
	} else {
		FUCK::TextDisabled("%s", "$RACE_PresetPick"_T);
		FUCK::TextUnformatted(" ");
	}

	// Switching to the preset's race and sex first, as RaceMenu loads a preset onto whoever's in front of it. Only where that's safe,
	// else the setting's kept for when it is, and loads leave race and sex alone
	if (_raceSexSafe) {
		if (FUCK::Checkbox("$RACE_PresetMatchBody"_T, &prefs.matchRaceSex, false, false))
			RaceSettings::GetSingleton()->Save();
		if (FUCK::IsItemHovered())
			FUCK::SetTooltip("$RACE_PresetMatchBodyTip"_T);
	}

	FUCK::BeginDisabled(!selected);
	if (FUCK::Button("$RACE_PresetLoad"_T) && selected)
		_loadAsk = selected->rel;
	FUCK::EndDisabled();

	// Portraits: being made, or a button to make them all again
	FUCK::SameLine();
	if (making) {
		const auto done = _portraits.total - _portraits.queue.size();
		FUCK::AlignTextToFramePadding();
		FUCK::TextDisabled("%s %zu / %zu", "$RACE_PortraitsMaking"_T, done, _portraits.total);
		FUCK::SameLine();
		if (FUCK::Button("$RACE_PortraitsStop"_T))
			_stopAsk = true;
	} else if (!_entries.empty()) {
		// All of them again, e.g. after installing mods that change how characters look
		if (FUCK::Button("$RACE_PortraitsRemake"_T))
			_remakeAsk = true;
	}

	// Saves the look as it is, into a folder when the name has one
	const char* saveLabel = "$RACE_PresetSave"_T;
	const float saveW     = FUCK::CalcTextSize(saveLabel).x + FUCK::GetStyleVarVec(ImGuiStyleVar_FramePadding).x * 2.0f + FUCK::GetStyleVarVec(ImGuiStyleVar_ItemSpacing).x;
	FUCK::SetNextItemWidth(std::max(FUCK::GetFrameHeight() * 4.0f, FUCK::GetContentRegionAvail().x - saveW));
	FUCK::InputText("##RACE_PresetSaveName", &_saveName);
	if (FUCK::IsItemHovered() && _saveName.empty())
		FUCK::SetTooltip("$RACE_PresetSaveTip"_T);
	FUCK::SameLine();
	const bool nameOk = _saveName.find_first_not_of(" \t") != std::string::npos && _saveName.find_first_of(":*?\"<>|") == std::string::npos;
	FUCK::BeginDisabled(!nameOk);
	if (FUCK::Button(saveLabel) && nameOk)
		_saveAsk = _saveName;
	FUCK::EndDisabled();

	if (!_status.empty()) {
		if (_statusBad)
			FUCK::TextColored(ImVec4(0.95f, 0.45f, 0.35f, 1.0f), "%s", _status.c_str());
		else
			FUCK::TextDisabled("%s", _status.c_str());
	}
}
