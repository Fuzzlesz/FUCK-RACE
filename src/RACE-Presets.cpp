#include "RACE-Presets.h"

#include "API/FUCK_ModelRender.h"  // the portraits
#include "API/IconsFontAwesome6.h"

#include "RACE-Camera.h"
#include "RACE-Compat.h"
#include "RACE-IniList.h"
#include "RACE-Inputs.h"
#include "RACE-PartPicker.h"
#include "RACE-Settings.h"
#include "RACE-Widget.h"

// The Recycle Bin, for deleting presets. Last, so its macros reach none of the headers above
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <Windows.h>
#include <shellapi.h>
#ifdef small
#	undef small
#endif
#ifdef GetObject
#	undef GetObject
#endif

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
		std::optional<std::uint32_t> hairColor;    // RGB
		std::optional<std::string>   headTexture;  // its complexion's texture set, as "Plugin.esm|0E4DA0"
	};

	struct JslotMod
	{
		std::string name;
	};

	struct Jslot
	{
		JslotActor               actor;
		std::vector<JslotPart>   headParts;
		std::vector<JslotTint>   tintInfo;
		std::vector<JslotMod>    mods;      // older presets list plugin objects
		std::vector<std::string> modNames;  // the plugins it uses, as RaceMenu lists them
	};
}

namespace
{
	namespace PanelKeys = RACE::Keys::Panels;

	// RaceMenu's own folder, as its file dialog has it, from the game's folder
	constexpr const char* kPresetsDir = "Data\\SKSE\\Plugins\\CharGen\\Presets";

	constexpr const char* kCharGenDir = "Data\\SKSE\\Plugins\\CharGen";
	constexpr int         kSculptMode = 3;
	constexpr ImVec4      kNoteGood{ 0.45f, 0.90f, 0.55f, 1.0f };

	std::string PairedHeadPath(const std::string& a_rel)
	{
		auto nif = fs::path(a_rel).replace_extension(".nif");
		// Prefer a NIF bundled with the preset, then a matching CharGen export.
		for (const auto& path : { fs::path(kPresetsDir) / nif, fs::path(kCharGenDir) / nif, fs::path(kCharGenDir) / nif.filename() }) {
			std::error_code error;
			if (fs::is_regular_file(path, error))
				return path.string();
		}
		return {};
	}

	constexpr REL::RelocationID kNiStreamCtor{ 68971, 70324 };
	constexpr REL::RelocationID kBSStreamDtor{ 13007, 13169 };

	struct SculptStreamFunctions
	{
		RE::NiStream* (*construct)(RE::NiStream*) = nullptr;
		void (*destroy)(RE::NiStream*)            = nullptr;
	};

	SculptStreamFunctions FindSculptStreamFunctions()
	{
		if (REL::Module::IsVR())
			return {};

		// Check for the exact IDs before calling through them.
#if __has_include("REL/Offset2ID.h")
		const REL::Offset2ID ids;
#else
		const REL::IDDatabase::Offset2ID ids;
#endif
		const auto find = [&](std::uint64_t a_id) {
			return std::ranges::find_if(ids, [=](const auto& a_entry) { return a_entry.id == a_id; });
		};
		const auto ctor = find(kNiStreamCtor.id());
		const auto dtor = find(kBSStreamDtor.id());
		if (ctor == ids.end() || dtor == ids.end())
			return {};

		const auto base = REL::Module::get().base();
		return {
			reinterpret_cast<decltype(SculptStreamFunctions::construct)>(base + ctor->offset),
			reinterpret_cast<decltype(SculptStreamFunctions::destroy)>(base + dtor->offset)
		};
	}

	__declspec(noinline) bool LoadSculptSEH(RE::NiStream* a_stream, RE::NiBinaryStream* a_file, bool* a_faulted)
	{
		__try {
			return a_stream->Load1(a_file);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			*a_faulted = true;
			return false;
		}
	}

	RE::NiPointer<RE::NiNode> LoadPairedHead(const char* a_path)
	{
		static const auto      streamFunctions = FindSculptStreamFunctions();
		static std::atomic_bool faulted{ false };
		if (!streamFunctions.construct || faulted.load(std::memory_order_relaxed)) {
			logger::warn("Presets: can't load sculpt export {} on this session's NIF loader", a_path);
			return {};
		}

		RE::BSResourceNiBinaryStream file(a_path);
		if (!file.good()) {
			logger::warn("Presets: couldn't open sculpt export {}", a_path);
			return {};
		}

		auto  storage = std::make_unique<std::byte[]>(sizeof(RE::BSStream));
		auto* stream  = reinterpret_cast<RE::NiStream*>(storage.get());
		streamFunctions.construct(stream);
		*reinterpret_cast<std::uintptr_t*>(stream) = REL::Relocation<std::uintptr_t>{ RE::VTABLE_BSStream[0] }.address();

		RE::NiPointer<RE::NiNode> root;
		bool parseFaulted = false;
		if (LoadSculptSEH(stream, &file, &parseFaulted)) {
			for (const auto& object : stream->topObjects) {
				if (auto* node = object ? object->AsNode() : nullptr) {
					root.reset(node);
					break;
				}
			}
		}
		if (parseFaulted) {
			// The parser didn't finish linking the stream. Its destructor can fault on the partial tree.
			(void)storage.release();
			faulted.store(true, std::memory_order_relaxed);
		} else {
			stream->iStr = nullptr;
			stream->oStr = nullptr;
			streamFunctions.destroy(stream);
		}
		if (!root)
			logger::warn("Presets: couldn't read sculpt export {}", a_path);
		return root;
	}

	constexpr int kPortraitSize  = 320;
	constexpr int kPortraitShown = 256;  // its tooltip's width before the resolution scale, drawn finer than it's shown

	// The presets are read a little a frame, once the tab's been open a moment, and a host's as soon as it's shown
	constexpr double kReadsAfter = 1.0;  // seconds on the tab
	constexpr auto kReadFor = std::chrono::milliseconds(2);
	constexpr auto kHostReadFor = std::chrono::milliseconds(4);

	// How long a preset message stays up, and how a failure is coloured
	constexpr double kNoteSeconds = 4.0;
	constexpr ImVec4 kNoteBad{ 0.95f, 0.45f, 0.35f, 1.0f };

	// The copy's steps: RaceMenu's load, then its model's build. Each gives up after a while, so one bad preset can't stall the rest
	constexpr double kStepMax      = 5.0;
	constexpr double kBuildMin     = 0.15;     // a moment for the head to settle once it's there
	constexpr double kBuildMax     = 1.5;      // drawn as it is, should a texture never say it's loaded
	constexpr double kBuildMinErin = 1.25;     // ErinRace's own pass on a head: registered 0.5 s after it's built, then its tints and maps
	constexpr double kErinSkinAt   = 0.6;      // an Erin's skin given once ErinRace has registered it, which happens 0.5 s after its head
	constexpr double kErinSkinWait = 0.6;      // then drawn this long after, once ErinRace has laid the skin on its head
	constexpr double kRebuildGap   = 0.05;     // disabled this long before it's enabled again for a new head
	constexpr int    kRebuildsMax  = 3;        // tries at its own head before it's given up on
	constexpr double kClockStepMax = 0.1;      // the most a frame moves the portraits' clock, as the game stands still longer
	constexpr double kLoadHold     = 2.0;      // no new copies this long after a load, see OnAdvanceMovie
	constexpr float  kCopyDepth    = 1000.0f;  // under the player, out of the camera's sight

	// A change of race or sex rebuilds the character, which RaceMenu shows with its loading icon
	constexpr double kSwitchMin = 0.25;
	constexpr double kGuardFor  = 4.0;   // how long a load that switched race or sex is watched for another landing on top of it
	constexpr double kSwitchMax = 6.0;

	// The camera's framing held through a load, until the new head's built and posed
	constexpr double kFramingSettle    = 0.2;   // the least a load holds the framing, for the head's rebuild to start
	constexpr double kFramingStill     = 0.3;   // the head unmoved this long before the held framing moves onto it, past its posing
	constexpr double kFramingNoRebuild = 1.0;   // given up waiting for the model's rebuild, should a load not need one
	constexpr float  kFramingStillMove = 0.2f;  // a frame's move small enough to count as still
	constexpr double kFramingHoldMax   = 2.0;   // let go regardless after this

	// RaceMenuDefines.ENTRY_TYPE_RACE and ENTRY_TYPE_SLIDER
	constexpr double kEntryRace   = 1.0;
	constexpr double kEntrySlider = 2.0;

	// CharGen.LoadCharacterPresetEx's flag for the face alone, as skee's PresetInterface::ApplyTypes has it
	constexpr std::uint32_t kApplyFace = 0;

	WidgetSettings& Prefs() { return RaceSettings::GetSingleton()->widget; }

	// Allow race and sex changes with ShowRaceMenu NG, which preserves skills, stats and level, or in the full menu while
	// ByCharGenFlag::kDisableSaving is set. Game.SetInChargen() sets that flag when the start disables saving
	bool RaceSexSafe(RE::GFxValue& a_menuInstance)
	{
		if (ShowRaceMenuNGCompat::IsEnabled())
			return true;
		RE::GFxValue model, limited;
		const bool   haveLimited = OpenRaceMenuCompat::IsActive() ?
		                               a_menuInstance.GetMember("model", &model) && model.IsObject() && model.GetMember("limited", &limited) :
		                               a_menuInstance.GetMember("bLimitedMenu", &limited);
		if (haveLimited && limited.IsBool() && limited.GetBool())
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

	// Our records are never saved, so a copy that ends up in a save points at an ID the load can give to another record, and is rebuilt
	// from that one, which crashes. A copy let go of points at the player's record instead
	void ForgetRecord(RE::TESObjectREFR* a_ref)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* own    = player ? player->GetActorBase() : nullptr;
		if (a_ref && own)
			a_ref->data.objectReference = own;
	}

	// Give each retired copy its own grace period, even if RaceMenu closed and reopened
	void DeleteDone()
	{
		std::vector<Done> due;
		{
			std::scoped_lock lock(g_doneLock);
			const auto       now = std::chrono::steady_clock::now();
			std::erase_if(g_done, [&](Done& a_done) {
				if (now - a_done.at < kLetGoAfter)
					return false;
				due.push_back(std::move(a_done));
				return true;
			});
		}
		for (auto& done : due) {
			done.ref->Disable();
			ForgetRecord(done.ref.get());
			done.ref->SetDelete(true);
		}
	}

	std::string ConfigDir() { return FUCK::PluginSettings().GetConfigDirectory(); }
	std::string FavouritesPath() { return ConfigDir() + "\\presets.ini"; }

	// FUCK keeps the favourites, in this plugin's favourites.json, each preset's path from the presets folder, lowercased
	constexpr const char* kFavouritesList = "Presets";
	std::string InFlightPath() { return ConfigDir() + "\\PortraitsInProgress.txt"; }

	// Allow subfolders, but keep the name relative to the presets folder. Windows trims trailing dots and spaces
	bool ValidPresetName(std::string_view a_name)
	{
		if (a_name.empty() || a_name.find_first_of(":*?\"<>|") != std::string_view::npos ||
			std::ranges::any_of(a_name, [](unsigned char c) { return c < 32; }))
			return false;

		while (true) {
			const auto end  = a_name.find_first_of("/\\");
			const auto part = a_name.substr(0, end);
			if (part.empty() || part.back() == '.' || part.back() == ' ')
				return false;
			if (end == std::string_view::npos)
				return part.size() != 6 || _strnicmp(part.data(), ".jslot", part.size()) != 0;
			a_name.remove_prefix(end + 1);
		}
	}

	std::string Lower(std::string a_text)
	{
		std::ranges::transform(a_text, a_text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return a_text;
	}

	// The validated name as RaceMenu takes it, with Windows separators and a .jslot suffix
	std::optional<std::string> PresetRelPath(std::string_view a_name)
	{
		if (!ValidPresetName(a_name))
			return std::nullopt;

		std::string rel(a_name);
		std::ranges::replace(rel, '/', '\\');
		if (Lower(fs::path(rel).extension().string()) != ".jslot")
			rel += ".jslot";
		return rel;
	}

	// Named as RaceMenu's own default is, e.g. Preset_12-28-2026_14-28-5
	std::string DefaultPresetName()
	{
		const auto now = std::time(nullptr);
		std::tm    local{};
		localtime_s(&local, &now);
		return std::format("Preset_{}-{}-{}_{}-{}-{}", local.tm_mon + 1, local.tm_mday, local.tm_year + 1900, local.tm_hour, local.tm_min, local.tm_sec);
	}

	// The preset's portrait, named and foldered as the preset is, e.g. portraits\Nord\Male\Alvor.png, so it's easy to find
	std::string PortraitPath(const std::string& a_rel)
	{
		return std::format("{}\\portraits\\{}", ConfigDir(), fs::path(a_rel).replace_extension(".png").string());
	}

	// Raised whenever a change here or in FUCK's renderer changes how a portrait comes out, so those made before are made again. A
	// portrait older than the version's first start counts as missing. That time is kept in presets.ini once portraits are first
	// made on the new version, not before, so nothing's written for someone who never makes any, and a run cut short carries on
	// where it stopped rather than starting over
	constexpr int kPortraitVersion = 2;

	// Portraits written before this, in file time, are made again. Read by the scan on its own thread
	std::atomic<std::int64_t> g_portraitsStaleBefore{ 0 };

	std::int64_t WriteTime(const fs::path& a_file)
	{
		std::error_code ec;
		const auto      time = fs::last_write_time(a_file, ec);
		return ec ? 0 : static_cast<std::int64_t>(time.time_since_epoch().count());
	}

	bool CharacterReady(RE::GFxValue& a_menuInstance, RE::PlayerCharacter* a_player)
	{
		if (!a_player || !a_player->Get3D() || !a_player->GetFaceNodeSkinned())
			return false;

		RE::GFxValue icon, visible, changing;
		const bool shown = a_menuInstance.GetMember("loadingIcon", &icon) && (icon.IsObject() || icon.IsDisplayObject()) &&
		                   icon.GetMember("_visible", &visible) && visible.IsBool() && visible.GetBool();
		const bool changingRace = a_menuInstance.GetMember(OpenRaceMenuCompat::IsActive() ? "pendingRace" : "bRaceChanging", &changing) && changing.IsBool() && changing.GetBool();
		return !shown && !changingRace;
	}

	bool GetCharGen(RE::GFxMovieView* a_movie, RE::GFxValue& a_out)
	{
		return a_movie && a_movie->GetVariable(&a_out, "_global.skse.plugins.CharGen") && a_out.IsObject();
	}

	// Call CharGen as RaceMenu's panel does. After a successful Invoke, true or a nonzero number means CharGen reported a failure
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
		return a_dataHandler ? SKEE64Compat::FormFromIdentifier<RE::BGSHeadPart>(a_part.formIdentifier) : nullptr;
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

	// Whether an actor is of one of ErinRace's races, which ErinRace finishes the head of on its own after the game builds it
	bool IsErinRace(RE::Actor* a_actor)
	{
		auto* base = a_actor ? a_actor->GetActorBase() : nullptr;
		auto* file = base && base->race ? base->race->GetFile(0) : nullptr;
		return file && _stricmp(file->GetFilename().data(), "ErinRace.esm") == 0;
	}

	// ErinRace's complexion number for the skin a preset was made with, or -1 when it isn't an ErinRace skin. ErinRace keeps an Erin's
	// skin per actor and lays it on the head itself, so a copy RaceMenu dresses gets the preset's complexion but registers with no skin
	// of ErinRace's (-1), drawing the race's default face: on a stylised skin a rounded button of a nose where the preset has a point.
	// Its skins are the race's complexion list in order, which is how ErinRace numbers them, e.g. ComplexionSet*13 is female 8
	int ErinSkinFor(RE::Actor* a_actor, const fs::path& a_file)
	{
		const auto preset = ReadJslot(a_file);
		auto*      base   = a_actor ? a_actor->GetActorBase() : nullptr;
		auto*      race   = base ? base->race : nullptr;
		if (!preset || !preset->actor.headTexture || !race)
			return -1;
		const auto& id  = *preset->actor.headTexture;
		const auto  bar = id.rfind('|');
		if (bar == std::string::npos || _stricmp(id.substr(0, bar).c_str(), "ErinRace.esm") != 0)
			return -1;
		RE::FormID local = 0;
		if (std::from_chars(id.data() + bar + 1, id.data() + id.size(), local, 16).ec != std::errc{})
			return -1;
		auto* handler = RE::TESDataHandler::GetSingleton();
		auto* set     = handler ? handler->LookupForm<RE::BGSTextureSet>(local, id.substr(0, bar)) : nullptr;
		auto* assets  = race->faceRelatedData[base->IsFemale() ? RE::SEXES::kFemale : RE::SEXES::kMale];
		if (!set || !assets || !assets->faceDetailsTextureSets)
			return -1;
		const auto& list = *assets->faceDetailsTextureSets;
		for (std::uint32_t i = 0; i < list.size(); ++i) {
			if (list[i] == set)
				return static_cast<int>(i);
		}
		return -1;
	}

	// ErinRace's skin for an actor, then its update, which lays it on the head, as its own skin selector does
	class ErinSkinSet : public RE::BSScript::IStackCallbackFunctor
	{
	public:
		explicit ErinSkinSet(RE::ActorHandle a_actor) :
			_actor(a_actor) {}

		void operator()(RE::BSScript::Variable) override
		{
			auto  actor = _actor.get();
			auto* vm    = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!actor || !vm)
				return;
			auto* args = RE::MakeFunctionArguments(actor.get());
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
			vm->DispatchStaticCall("ErinRace", "UpdateSkin", args, none);
		}
		void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

	private:
		RE::ActorHandle _actor;
	};

	bool SendErinSkin(RE::Actor* a_actor, int a_skin)
	{
		auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		if (!vm || !a_actor)
			return false;
		auto* args = RE::MakeFunctionArguments(std::move(a_actor), std::move(a_skin));
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> then(new ErinSkinSet(a_actor->GetHandle()));
		return vm->DispatchStaticCall("ErinRace", "SetSkinByComplexionNumber", args, then);
	}

	// The hair a preset gives, by its head parts
	RE::BGSHeadPart* HairOf(const fs::path& a_file)
	{
		const auto preset  = ReadJslot(a_file);
		auto*      handler = RE::TESDataHandler::GetSingleton();
		if (!preset || !handler)
			return nullptr;
		for (const auto& part : preset->headParts) {
			auto* form = PartOf(part, handler);
			if (form && form->type == RE::BGSHeadPart::HeadPartType::kHair)
				return form;
		}
		return nullptr;
	}

	// A colour form set to a colour packed as RGB, opaque
	void SetColour(RE::BGSColorForm* a_form, std::uint32_t a_rgb)
	{
		a_form->color.red   = static_cast<std::uint8_t>((a_rgb >> 16) & 0xFF);
		a_form->color.green = static_cast<std::uint8_t>((a_rgb >> 8) & 0xFF);
		a_form->color.blue  = static_cast<std::uint8_t>(a_rgb & 0xFF);
		a_form->color.alpha = 0xFF;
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

	// The races a preset could be for, likeliest first, as a race mod can reuse another race's head and masks so the head alone can't
	// tell them apart: a race from a plugin the preset uses, then one from the head's own plugin, then one from the game's own files
	void PreferRaces(std::vector<RE::TESRace*>& a_races, RE::BGSHeadPart* a_face, const std::vector<std::string>& a_mods)
	{
		const auto fileOf = [](RE::TESForm* a_form) -> std::string_view {
			auto* file = a_form ? a_form->GetFile(0) : nullptr;
			return file ? file->GetFilename() : std::string_view{};
		};
		const auto same = [](std::string_view a, std::string_view b) { return !a.empty() && a.size() == b.size() && _strnicmp(a.data(), b.data(), a.size()) == 0; };
		static constexpr std::string_view kGameFiles[] = { "Skyrim.esm", "Update.esm", "Dawnguard.esm", "HearthFires.esm", "Dragonborn.esm" };

		const auto faceFile = fileOf(a_face);
		const auto score    = [&](RE::TESRace* a_race) {
			const auto file = fileOf(a_race);
			if (std::ranges::any_of(a_mods, [&](const std::string& a_mod) { return same(file, a_mod); }) &&
				std::ranges::none_of(kGameFiles, [&](std::string_view a_game) { return same(file, a_game); }))
				return 0;
			if (same(file, faceFile))
				return 1;
			if (std::ranges::any_of(kGameFiles, [&](std::string_view a_game) { return same(file, a_game); }))
				return 2;
			return 3;
		};
		std::ranges::stable_sort(a_races, [&](RE::TESRace* a, RE::TESRace* b) { return score(a) < score(b); });
	}

	// A head part's morph file that isn't a FaceGen morph, as the game's file system resolves it, else "". One crashes the game while
	// the head is built, on the player as on a portrait's copy, e.g. a BodySlide body morph built to the head's own .tri path
	std::string BrokenMorphOf(RE::BGSHeadPart* a_part, int a_depth = 0)
	{
		static std::mutex                                   lock;
		static std::unordered_map<std::string, bool>        checked;  // by path, lowercased: whether it's a FaceGen morph
		if (!a_part || a_depth > 4)
			return {};
		for (auto& morph : a_part->morphs) {
			const char* model = morph.GetModel();
			if (!model || !*model)
				continue;
			const auto key = Lower(model);
			bool       good;
			{
				std::scoped_lock guard(lock);
				const auto       found = checked.find(key);
				if (found == checked.end()) {
					// A missing file the game skips, so only one that's there and isn't a FaceGen morph counts
					RE::BSResourceNiBinaryStream stream(std::format("Meshes\\{}", model));
					char                         magic[8]{};
					good = !stream.good() || !stream.read(magic, 8) || std::string_view(magic, 5) == "FRTRI";
					checked.emplace(key, good);
				} else {
					good = found->second;
				}
			}
			if (!good)
				return model;
		}
		for (auto* extra : a_part->extraParts) {
			if (auto broken = BrokenMorphOf(extra, a_depth + 1); !broken.empty())
				return broken;
		}
		return {};
	}

	// Read the .jslot for race and sex clues, since RaceMenu's preset reader only gives us the names of the parts.
	// Eyes or brows can narrow down the races when several share a face. Return false if the .jslot can't be read
	bool ReadBody(const fs::path& a_file, std::vector<RE::TESRace*>& a_races, int& a_sex,
		std::vector<std::string>* a_mods = nullptr, std::vector<std::string>* a_missing = nullptr, std::string* a_brokenMorph = nullptr,
		std::vector<std::pair<std::string, bool>>* a_parts = nullptr)
	{
		const auto preset = ReadJslot(a_file);
		if (!preset)
			return false;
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
		if (a_mods && a_missing) {
			const auto addMod = [&](const std::string& name) {
				if (name.empty() || std::ranges::any_of(*a_mods, [&](const auto& mod) { return _stricmp(mod.c_str(), name.c_str()) == 0; }))
					return;
				a_mods->push_back(name);
				if (dataHandler && !dataHandler->LookupLoadedModByName(name) && !dataHandler->LookupLoadedLightModByName(name))
					a_missing->push_back(name);
			};
			for (const auto& name : preset->modNames)
				addMod(name);
			for (const auto& mod : preset->mods)
				addMod(mod.name);
			for (const auto& part : preset->headParts) {
				if (const auto bar = part.formIdentifier.rfind('|'); bar != std::string::npos)
					addMod(part.formIdentifier.substr(0, bar));
			}
		}
		RE::BGSHeadPart*              face        = nullptr;
		std::vector<RE::BGSHeadPart*> others;
		for (const auto& part : preset->headParts) {
			auto* head = PartOf(part, dataHandler);
			if (head && head->type == RE::BGSHeadPart::HeadPartType::kFace)
				face = head;
			else if (head)
				others.push_back(head);
			if (a_brokenMorph && a_brokenMorph->empty())
				*a_brokenMorph = BrokenMorphOf(head);

			if (a_parts && head) {
				const char* name = head->GetFullName();
				if (!name || !*name)
					name = head->GetFormEditorID();
				if (name && *name)
					a_parts->emplace_back(name, true);
			} else if (a_parts) {
				// A missing part has no name to show, so the plugin it needs is shown, once for all its parts
				const auto plugin = part.formIdentifier.substr(0, part.formIdentifier.rfind('|'));
				if (!plugin.empty() && std::ranges::none_of(*a_parts, [&](const auto& a_part) { return !a_part.second && _stricmp(a_part.first.c_str(), plugin.c_str()) == 0; }))
					a_parts->emplace_back(plugin, false);
			}
		}
		if (a_parts && a_missing) {
			for (const auto& mod : *a_missing) {
				if (std::ranges::none_of(*a_parts, [&](const auto& a_part) { return !a_part.second && _stricmp(a_part.first.c_str(), mod.c_str()) == 0; }))
					a_parts->emplace_back(mod, false);
			}
		}

		// The sex by the face, else by the most of the other parts made for one, as a head mod's face can be marked for neither or
		// both, else by its masks' file names, which RaceMenu's own are named for
		const auto sexOf = [](RE::BGSHeadPart* a_part) {
			const bool male   = a_part->flags.all(RE::BGSHeadPart::Flag::kMale);
			const bool female = a_part->flags.all(RE::BGSHeadPart::Flag::kFemale);
			return male == female ? -1 : (female ? 1 : 0);
		};
		if (face)
			a_sex = sexOf(face);
		if (a_sex < 0) {
			int votes[2] = { 0, 0 };
			for (auto* part : others) {
				if (const int sex = sexOf(part); sex >= 0)
					++votes[sex];
			}
			if (votes[0] != votes[1])
				a_sex = votes[1] > votes[0] ? 1 : 0;
		}
		if (a_sex < 0) {
			int votes[2] = { 0, 0 };
			for (const auto& tint : preset->tintInfo) {
				const auto name = Lower(fs::path(tint.texture).filename().string());
				if (name.find("female") != std::string::npos)
					++votes[1];
				else if (name.find("male") != std::string::npos)
					++votes[0];
			}
			if (votes[0] != votes[1])
				a_sex = votes[1] > votes[0] ? 1 : 0;
		}

		if (!face) {
			a_races = RacesByTints(tints, a_races, a_sex);
			return true;
		}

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
				PreferRaces(a_races, face, preset->modNames);
				return true;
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
		PreferRaces(a_races, face, preset->modNames);
		return true;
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
			// If the preset names a mask, draw it only when the race has that mask in the same slot. A missing tint pack can leave
			// a different mask there, such as a war paint the preset never used
			if (!tint.mask.empty() && fold(tint.mask) != fold(name))
				continue;
			out.masks.emplace_back(name);

			FUCK::ModelRenderTintLayer layer;
			std::ranges::copy(tint.colour, layer.colour);
			out.layers.push_back(layer);
		}
		for (std::size_t i = 0; i < out.layers.size(); ++i)
			out.layers[i].mask = out.masks[i].c_str();
		return out;
	}

	bool ChangeOpenRace(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, const std::vector<RE::TESRace*>& a_ranked)
	{
		RE::GFxValue model, races;
		if (!a_menu.GetMember("model", &model) || !model.IsObject() || !model.GetMember("races", &races) || !races.IsArray())
			return false;

		for (const auto* race : a_ranked) {
			for (std::uint32_t i = 0; i < races.GetArraySize(); ++i) {
				RE::GFxValue entry, form, index;
				if (!races.GetElement(i, &entry) || !entry.GetMember("formId", &form) || !form.IsNumber() ||
					static_cast<RE::FormID>(form.GetNumber()) != race->formID || !entry.GetMember("index", &index) || !index.IsNumber())
					continue;

				OpenRaceMenuCompat::CallPart(a_menu, "colors", "clearTextureColors");
				if (!OpenRaceMenuCompat::CallBridge(a_movie, a_menu, "game", "ChangeRace", { index.GetNumber(), -1.0 }))
					return false;
				a_menu.SetMember("pendingRace", RE::GFxValue(true));
				for (std::uint32_t j = 0; j < races.GetArraySize(); ++j) {
					RE::GFxValue other;
					if (races.GetElement(j, &other))
						other.SetMember("active", RE::GFxValue(j == i));
				}
				return true;
			}
		}
		return false;
	}

	bool ChangeOpenSex(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, int a_sex)
	{
		RE::GFxValue presets, application, slider, callback, id;
		if (!a_menu.GetMember("presets", &presets) || !presets.IsObject() ||
			!presets.GetMember("application", &application) || !application.IsObject() ||
			!application.Invoke("sexSlider", &slider, nullptr, 0) || !slider.IsObject() ||
			!slider.GetMember("callback", &callback) || !callback.IsString() || !slider.GetMember("id", &id) || !id.IsNumber())
			return false;

		return OpenRaceMenuCompat::CallBridge(a_movie, a_menu, "game", callback.GetString(), { static_cast<double>(a_sex), id.GetNumber() }) &&
		       OpenRaceMenuCompat::SendEvent(a_movie, a_menu, "RSM_SliderChange", callback.GetString(), a_sex);
	}

	// The preset's race as RaceMenu lists it, preferring the player's own, then one as vampiric as the player is
	bool ChangeRace(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, const std::vector<RE::TESRace*>& a_races)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* own    = player ? player->GetRace() : nullptr;
		if (!own || std::ranges::find(a_races, own) != a_races.end())
			return false;

		const auto ranked = RankRaces(a_races);
		if (OpenRaceMenuCompat::IsActive())
			return ChangeOpenRace(a_movie, a_menuInstance, ranked);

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
				if (!entry.GetMember("text", &text) || !text.IsString() || std::string_view(text.GetString()) != name ||
					!entry.GetMember("raceID", &raceID) || !raceID.IsNumber())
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
				return true;
			}
		}
		return false;
	}

	// Through RaceMenu's own sex slider, as moving it does
	bool ChangeSex(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, int a_sex)
	{
		if (OpenRaceMenuCompat::IsActive())
			return ChangeOpenSex(a_movie, a_menuInstance, a_sex);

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
	ReadInFlight();
}

bool RacePresets::ReplacesPanel() const
{
	return SKEE64Compat::IsPresent() && (OpenRaceMenuCompat::IsActive() ? Prefs().replaceOpenPresets : Prefs().replacePresets);
}

namespace
{
	// The presets window can slide in after 250 ms on the tab. Pass input through for about 533 ms from tab entry
	// so RaceMenu's fade-out has time to run
	constexpr double kRaceMenuOut = 0.5 + 2.0 / 60.0;
	constexpr double kWindowIn   = 0.25;

	double SteadySeconds()
	{
		return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}
}

namespace
{
	// Shows or hides RaceMenu's presets panel at once. Its own fade freezes partway while the mouse is over one of our windows, as that
	// pauses the menu
	void ShowPresetEditor(RE::GFxMovieView* a_movie, RE::GFxValue& a_editor, bool a_show)
	{
		RE::GFxValue show(true);  // our handler on it turns this off while ours stands in
		a_editor.Invoke("ShowAll", nullptr, &show, 1);

		RE::GFxValue tweens;
		if (!a_movie->GetVariable(&tweens, "_global.com.greensock.TweenLite") || !tweens.IsObject())
			return;

		const auto finish = [&](RE::GFxValue& a_clip, const char* a_axis, const char* a_place) {
			if (!a_clip.IsDisplayObject())
				return;
			tweens.Invoke("killTweensOf", nullptr, &a_clip, 1);
			RE::GFxValue place;
			if (a_axis && a_editor.GetMember(a_place, &place) && place.IsNumber())
				a_clip.SetMember(a_axis, place);
			a_clip.SetMember("_alpha", RE::GFxValue(a_show ? 100.0 : 0.0));
			a_clip.SetMember("_visible", RE::GFxValue(a_show));
		};
		RE::GFxValue panel, bar;
		a_editor.GetMember("presetPanel", &panel);
		a_editor.GetMember("bottomBar", &bar);
		finish(panel, "_x", a_show ? "_panelX" : "ITEMLIST_HIDDEN_X");
		finish(bar, "_y", a_show ? "BOTTOMBAR_SHOWN_Y" : "BOTTOMBAR_HIDDEN_Y");
		finish(a_editor, nullptr, nullptr);
	}
}

bool RacePresets::IsOnTab() const
{
	// Out of the console's way, as FUCK's windows draw over the game's menus
	auto* ui = RE::UI::GetSingleton();
	if (ui && ui->IsMenuOpen(RE::Console::MENU_NAME))
		return false;

	auto widget = RaceWidget::GetSingleton();
	return ReplacesPanel() && widget->IsRaceMenuOpen() && !widget->IsFittingRoomOpen() && !widget->IsJournalOpen() && widget->IsVisible() && _lastMode == 1;
}

bool RacePresets::IsWindowOpen() const
{
	// Begin the overlay partway through the panel fade. Passing quickly through the tab skips the overlay
	return IsOnTab() && !IsHeadImportDialogOpen() && SteadySeconds() - _onTabAt.load() >= kWindowIn;
}

bool RacePresets::IsSettling() const
{
	// Keep the movie advancing during the fade-out, since taking input can freeze RaceMenu's panels mid-tween
	return IsOnTab() && SteadySeconds() - _onTabAt.load() < kRaceMenuOut;
}

// --- Race and sex ---

RacePresets::Body RacePresets::BodyOf(const std::string& a_rel)
{
	std::scoped_lock lock(_lock);
	const auto*      entry = Find(a_rel);
	return entry ? Body{ entry->races, entry->sex } : Body{};
}

RacePresets::SwitchResult RacePresets::StepSwitch(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, const Body& a_body, Switch& a_switch)
{
	// Give each switch at least 250 ms. Wait for the requested race and sex, a skinned head, and RaceMenu's loading flags to clear.
	// After 6 s, a settled character can still take the preset. Leave a rebuild in progress alone. RaceMenu reloads the sliders after the loadedPreset event
	auto* player = RE::PlayerCharacter::GetSingleton();
	auto* base   = player ? player->GetActorBase() : nullptr;
	const bool busy = !CharacterReady(a_menuInstance, player);
	if (busy && !a_switch.waiting) {
		// A manual slider change can already be rebuilding the head when the preset is chosen.
		a_switch.waiting = true;
		a_switch.since   = std::chrono::steady_clock::now();
	}
	if (a_switch.waiting) {
		const bool sexDone  = !a_switch.sexTried || a_body.sex < 0 || (base && base->IsFemale() == (a_body.sex == 1));
		const bool raceDone = !a_switch.raceTried || a_body.races.empty() || (player && std::ranges::find(a_body.races, player->GetRace()) != a_body.races.end());
		const double waited = Since(a_switch.since);
		if (waited < kSwitchMin || ((busy || !sexDone || !raceDone) && waited < kSwitchMax))
			return SwitchResult::kWaiting;
		if (busy)
			return SwitchResult::kFailed;
		if (!sexDone || !raceDone)
			logger::warn("Presets: RaceMenu settled on a different race or sex than requested");
		a_switch.waiting = false;
	}

	if (!base)
		return SwitchResult::kFailed;

	if (!a_switch.sexTried && a_body.sex >= 0 && base->IsFemale() != (a_body.sex == 1)) {
		a_switch.sexTried = true;
		// The last preset's transforms forgotten first, so the body the switch builds doesn't keep them. The load would drop them anyway
		SKEE64Compat::ClearTransforms(player);
		if (ChangeSex(a_movie, a_menuInstance, a_body.sex)) {
			a_switch.switched = true;
			a_switch.waiting  = true;
			a_switch.since   = std::chrono::steady_clock::now();
			return SwitchResult::kWaiting;
		}
		logger::warn("Presets: couldn't switch to the preset's sex, keeping the current sex");
	}

	if (!a_switch.raceTried && !a_body.races.empty()) {
		a_switch.raceTried = true;
		if (std::ranges::find(a_body.races, player->GetRace()) == a_body.races.end()) {
			SKEE64Compat::ClearTransforms(player);
			if (ChangeRace(a_movie, a_menuInstance, a_body.races)) {
				a_switch.switched = true;
				a_switch.waiting  = true;
				a_switch.since   = std::chrono::steady_clock::now();
				return SwitchResult::kWaiting;
			}
			logger::warn("Presets: couldn't switch to a race for the preset, keeping the current race");
		}
	}
	return SwitchResult::kReady;
}

// --- Files ---

std::vector<RacePresets::Entry> RacePresets::ScanFiles(const fs::path& a_portraits)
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

			// Build the preset path from the directory walk. fs::relative can resolve a link into the mod's own folder,
			// outside the presets tree the game sees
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
			entry.pairedHead  = PairedHeadPath(entry.rel);
			entry.portrait    = (a_portraits / fs::path(entry.rel).replace_extension(".png")).string();
			entry.fileTime    = WriteTime(it->path());
			entry.headTime    = entry.pairedHead.empty() ? 0 : WriteTime(entry.pairedHead);
			entry.hasPortrait = fs::exists(entry.portrait, ec) && WriteTime(entry.portrait) >=
			                    (std::max)({ entry.fileTime, entry.pairedHead.empty() ? 0 : entry.headTime, g_portraitsStaleBefore.load() });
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

	return found;
}

void RacePresets::MergeScan(std::vector<Entry> a_found)
{
	std::unordered_map<std::string_view, Entry*> previous;
	previous.reserve(_entries.size());
	for (auto& entry : _entries)
		previous.emplace(entry.rel, &entry);

	// What's already loaded and read carries over, where the file hasn't changed
	for (auto& entry : a_found) {
		entry.crashed = _crashed.contains(Lower(entry.rel));
		const auto it = previous.find(entry.rel);
		if (it != previous.end() && it->second->fileTime == entry.fileTime) {
			auto*      old      = it->second;
			const bool sameHead = old->pairedHead == entry.pairedHead && old->headTime == entry.headTime;
			if (!sameHead) {
				entry.hasPortrait = false;
			} else if (entry.hasPortrait) {
				entry.image      = std::move(old->image);
				entry.imageAsked = old->imageAsked;
			}
			entry.portraitFailed = old->portraitFailed && sameHead;
			entry.read           = old->read;
			entry.bodyRead       = old->bodyRead;
			entry.mods           = std::move(old->mods);
			entry.missingMods    = std::move(old->missingMods);
			entry.parts          = std::move(old->parts);
			entry.headParts      = old->headParts;
			entry.colours        = old->colours;
			entry.sliders        = old->sliders;
			entry.races          = std::move(old->races);
			entry.sex            = old->sex;
			entry.damaged        = old->damaged;
			entry.brokenMorph    = std::move(old->brokenMorph);
		}
	}
	_entries = std::move(a_found);
	_saveDefault.clear();
}

// Refresh the browser while it slides in. Only the directory walk and file timestamps go to the worker.
void RacePresets::UpdateOpeningScan()
{
	std::scoped_lock lock(_lock);
	if (_openingScan.valid()) {
		if (_openingScan.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
			return;
		auto found = _openingScan.get();
		if (!_scanAsk)
			MergeScan(std::move(found));
	}
	if (_scanAsk) {
		_scanAsk = false;
		_openingScan = std::async(std::launch::async, ScanFiles, fs::path(ConfigDir()) / "portraits");
	}
}

void RacePresets::Scan()
{
	auto found = ScanFiles(fs::path(ConfigDir()) / "portraits");
	std::scoped_lock lock(_lock);
	MergeScan(std::move(found));
	if (_openingScan.valid())
		_scanAsk = true;
}

// The favourites from FUCK, and the rest from presets.ini
void RacePresets::LoadFavourites()
{
	FUCK::ForEachFavourite(kFavouritesList, [&](const char* a_rel) { _favourites.insert(a_rel); });

	CSimpleIniA ini;
	ini.SetUnicode();
	ini.SetMultiKey();
	const bool loaded = ini.LoadFile(FavouritesPath().c_str()) >= 0;

	// Portraits from an older version are made again: from now, the first time this version starts, else from when it first did
	const auto stamp = ini.GetValue("Portraits", "StaleBefore", "0");
	g_portraitsStaleBefore = std::strtoll(stamp ? stamp : "0", nullptr, 10);
	if (ini.GetLongValue("Portraits", "Version", 0) < kPortraitVersion) {
		g_portraitsStaleBefore = static_cast<std::int64_t>(fs::file_time_type::clock::now().time_since_epoch().count());
		_portraitsRestamped    = true;
	}
	if (!loaded)
		return;

	for (const auto& rel : IniList::Read(ini, "PortraitSkips"))
		_crashed.insert(Lower(rel));

	_cardColumns = std::clamp(static_cast<int>(ini.GetLongValue("View", "Columns", 4)), 3, 7);
	_sort        = std::clamp(static_cast<int>(ini.GetLongValue("View", "Sort", kSortName)), static_cast<int>(kSortName), static_cast<int>(kSortSex));
}

// The whole of presets.ini: portraits skipped after a crash, how the cards are shown, and which portraits are out of date. FUCK saves the
// favourites itself
void RacePresets::SaveFavourites() const
{
	CSimpleIniA ini;
	ini.SetUnicode();
	ini.SetMultiKey();
	IniList::Write(ini, "PortraitSkips", _crashed);
	if (_cardColumns != 4)
		ini.SetLongValue("View", "Columns", _cardColumns);
	if (_sort != kSortName)
		ini.SetLongValue("View", "Sort", _sort);
	ini.SetLongValue("Portraits", "Version", kPortraitVersion);
	ini.SetValue("Portraits", "StaleBefore", std::to_string(g_portraitsStaleBefore.load()).c_str());

	std::error_code ec;
	fs::create_directories(ConfigDir(), ec);
	ini.SaveFile(FavouritesPath().c_str());
}

void RacePresets::ToggleFavourite(const std::string& a_rel)
{
	const auto key       = Lower(a_rel);
	const bool favourite = !_favourites.erase(key);
	if (favourite)
		_favourites.insert(key);
	FUCK::SetFavourite(kFavouritesList, key.c_str(), favourite);
}

RacePresets::Entry* RacePresets::Find(const std::string& a_rel)
{
	const auto it = std::ranges::find(_entries, a_rel, &Entry::rel);
	return it != _entries.end() ? &*it : nullptr;
}

// A race as Khajiit, Argonian or of the rest, by its name or that of the race its armour is made for, as a custom race made from
// one of them takes its armour from it
RacePresets::Kind RacePresets::KindOf(RE::TESRace* a_race)
{
	for (auto* race : { a_race, a_race ? a_race->armorParentRace : nullptr }) {
		const char*       edid = race ? race->GetFormEditorID() : nullptr;
		const std::string id   = Lower(edid ? edid : "");
		if (id.find("khajiit") != std::string::npos)
			return Kind::kKhajiit;
		if (id.find("argonian") != std::string::npos)
			return Kind::kArgonian;
	}
	return Kind::kOther;
}

bool RacePresets::SuitsHost(const Entry& a_entry) const
{
	// The player's sex, and Khajiit, Argonian or the rest as they are. One not read yet waits, and one that can't be told shows
	if (!a_entry.bodyRead)
		return false;
	if (a_entry.sex >= 0 && _hostSex >= 0 && a_entry.sex != _hostSex)
		return false;
	return a_entry.races.empty() || !a_entry.races.front() || KindOf(a_entry.races.front()) == _hostKind;
}

bool RacePresets::Matches(const Entry& a_entry) const
{
	if (_hosted && !SuitsHost(a_entry))
		return false;
	if (_favouritesOnly && !_favourites.contains(Lower(a_entry.rel)))
		return false;
	if (!_hosted && _filterSex >= 0 && a_entry.sex != _filterSex)
		return false;

	// By the race it's likeliest for, as one made for a race mod's lookalike lists the original too. For a host, only when a race asked
	// for suits the player, as RaceMenu's choice may be of others
	const bool racesApply = !_filterRaces.empty() &&
	                        (!_hosted || std::ranges::any_of(_filterRaces, [&](RE::TESRace* a_race) { return a_race && KindOf(a_race) == _hostKind; }));
	if (racesApply && (a_entry.races.empty() || !_filterRaces.contains(a_entry.races.front())))
		return false;
	return _search.empty() || Lower(a_entry.rel).find(Lower(_search)) != std::string::npos;
}

std::size_t RacePresets::CountMissingPortraits() const
{
	return static_cast<std::size_t>(std::ranges::count_if(_entries, [](const Entry& e) { return !e.hasPortrait && !e.portraitFailed && !e.crashed && !e.damaged; }));
}

// --- The movie ---

void RacePresets::InstallHooks(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance)
{
	if (OpenRaceMenuCompat::IsActive()) {
		RE::GFxValue browser, open;
		if (!a_menuInstance.GetMember("presetBrowser", &browser) || !browser.IsObject() || browser.HasMember("FUCK_origOpen") ||
			!browser.GetMember("open", &open) || !open.IsObject())
			return;

		// Its browser never loads while ours stands in, as it goes on building previews in the background
		class OpenHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				if (a_params.thisPtr && !RacePresets::GetSingleton()->ReplacesPanel())
					a_params.thisPtr->Invoke("FUCK_origOpen", a_params.retVal, a_params.args, a_params.argCount);
			}
		};

		// Its own loads stay on the tab after
		class ReloadHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				if (!a_params.thisPtr)
					return;
				OpenRaceMenuCompat::g_keepTab = true;
				a_params.thisPtr->Invoke("FUCK_origReloadSliders", a_params.retVal, a_params.args, a_params.argCount);
				OpenRaceMenuCompat::g_keepTab = false;
			}
		};
		class ModeHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				if (a_params.thisPtr && !OpenRaceMenuCompat::g_keepTab)
					a_params.thisPtr->Invoke("FUCK_origSetMode", a_params.retVal, a_params.args, a_params.argCount);
			}
		};

		const auto wrap = [&](RE::GFxValue& a_object, const char* a_method, const char* a_kept, RE::GFxFunctionHandler* a_handler) {
			RE::GFxValue handler, original;
			a_movie->CreateFunction(&handler, a_handler);
			if (a_object.GetMember(a_method, &original) && original.IsObject() && a_object.SetMember(a_kept, original))
				a_object.SetMember(a_method, handler);
		};
		wrap(browser, "open", "FUCK_origOpen", new OpenHandler());
		wrap(a_menuInstance, "setMode", "FUCK_origSetMode", new ModeHandler());
		if (RE::GFxValue presets; a_menuInstance.GetMember("presets", &presets) && presets.IsObject())
			wrap(presets, "reloadSliders", "FUCK_origReloadSliders", new ReloadHandler());
		return;
	}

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

namespace
{
	// The native importer expects a source geometry index for each destination mesh, in editor order.
	// Auto-apply only when every morphable mesh has exactly one name and vertex-count match.
	bool ImportMatchedHead(RE::GFxMovieView* a_movie, RE::GFxValue& a_destination, RE::GFxValue& a_source)
	{
		RE::GFxValue charGen;
		if (!GetCharGen(a_movie, charGen))
			return false;

		RE::GFxValue matches;
		a_movie->CreateArray(&matches);
		std::set<double> used;
		for (std::uint32_t i = 0; i < a_destination.GetArraySize(); ++i) {
			RE::GFxValue mesh, index, name, vertices, morphable;
			if (!a_destination.GetElement(i, &mesh) || !mesh.IsObject() ||
				!mesh.GetMember("meshIndex", &index) || !index.IsNumber() || index.GetNumber() != i ||
				!mesh.GetMember("morphable", &morphable) || !morphable.IsBool())
				return false;
			if (!morphable.GetBool()) {
				matches.PushBack(RE::GFxValue(-1.0));
				continue;
			}
			if (!mesh.GetMember("name", &name) || !name.IsString() || !*name.GetString() ||
				!mesh.GetMember("vertices", &vertices) || !vertices.IsNumber() || vertices.GetNumber() <= 0.0)
				return false;

			std::optional<double> match;
			for (std::uint32_t j = 0; j < a_source.GetArraySize(); ++j) {
				RE::GFxValue part, partName, count, geometry;
				if (!a_source.GetElement(j, &part) || !part.IsObject() ||
					!part.GetMember("name", &partName) || !partName.IsString() ||
					_stricmp(name.GetString(), partName.GetString()) != 0 ||
					!part.GetMember("vertices", &count) || !count.IsNumber() || count.GetNumber() != vertices.GetNumber() ||
					!part.GetMember("gIndex", &geometry) || !geometry.IsNumber())
					continue;
				const double value = geometry.GetNumber();
				if (match || !std::isfinite(value) || value < 0.0 || std::trunc(value) != value)
					return false;
				match = value;
			}
			if (!match || !used.insert(*match).second)
				return false;
			matches.PushBack(RE::GFxValue(*match));
		}
		if (used.empty() || !charGen.Invoke("LoadImportedHead", nullptr, &matches, 1))
			return false;

		charGen.Invoke("ReleaseImportedHead", nullptr, nullptr, 0);
		return true;
	}

	bool HasOpenDialog(RE::GFxValue& a_menu)
	{
		RE::GFxValue modal;
		return a_menu.GetMember("modal", &modal) && modal.IsObject();
	}

	// The replacement menu keeps its sculpting going from its Sculpt tab to this one. Without it the meshes are made for the import alone,
	// and let go of after
	bool IsSculpting(RE::GFxValue& a_menu)
	{
		RE::GFxValue sculpt, session;
		return a_menu.GetMember("sculpt", &sculpt) && sculpt.IsObject() && sculpt.GetMember("session", &session) && session.IsBool() && session.GetBool();
	}

	// A head that doesn't match on its own is matched by hand in the replacement menu's own dialog, as is one picked from its file list, with
	// no path. True once it's imported or its dialog's open
	bool ImportOpenHead(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, const std::string& a_path)
	{
		RE::GFxValue charGen, sculpt, size, width, destination;
		if (!GetCharGen(a_movie, charGen) || !a_menu.GetMember("sculpt", &sculpt) || !sculpt.IsObject())
			return false;

		const bool sculpting = IsSculpting(a_menu);
		const auto finish    = [&](bool a_result) {
			if (!sculpting)
				charGen.Invoke("ReleaseMorphEditor", nullptr, nullptr, 0);
			return a_result;
		};
		if (!sculpting && (!charGen.Invoke("CreateMorphEditor", &size, nullptr, 0) || !size.IsObject() ||
							  !size.GetMember("width", &width) || !width.IsNumber() || width.GetNumber() <= 0.0))
			return finish(false);
		if (!charGen.Invoke("GetMeshes", &destination, nullptr, 0) || !destination.IsArray() || destination.GetArraySize() == 0)
			return finish(false);
		sculpt.SetMember("meshes", destination);

		if (a_path.empty()) {
			sculpt.Invoke("importHead", nullptr, nullptr, 0);
		} else {
			auto file = a_path.substr(sizeof("Data\\") - 1);
			std::ranges::replace(file, '\\', '/');
			RE::GFxValue source, pick, path, name;
			a_movie->CreateString(&path, file.c_str());
			if (charGen.Invoke("ImportHead", &source, &path, 1) && source.IsArray() && ImportMatchedHead(a_movie, destination, source))
				return finish(true);
			charGen.Invoke("ReleaseImportedHead", nullptr, nullptr, 0);

			a_movie->CreateObject(&pick);
			a_movie->CreateString(&name, fs::path(file).filename().string().c_str());
			pick.SetMember("path", path);
			pick.SetMember("name", name);
			sculpt.Invoke("readHead", nullptr, &pick, 1);
		}
		return HasOpenDialog(a_menu) || finish(false);
	}
}

void RacePresets::FinishHeadImport(bool a_keepEditor)
{
	if (_headImportEditor.IsObject()) {
		RE::GFxValue empty;
		_headImportMovie->CreateArray(&empty);
		_headImportEditor.SetMember("_importData", empty);
		if (a_keepEditor) {
			RE::GFxValue charGen;
			if (GetCharGen(_headImportMovie.get(), charGen))
				charGen.Invoke("ReleaseImportedHead", nullptr, nullptr, 0);
		} else {
			_headImportEditor.Invoke("unloadAssets", nullptr, nullptr, 0);
		}
	} else if (RE::GFxValue menu, charGen; _headImportMovie && OpenRaceMenuCompat::GetMenu(_headImportMovie.get(), menu) && !IsSculpting(menu) &&
			   GetCharGen(_headImportMovie.get(), charGen)) {
		charGen.Invoke("ReleaseMorphEditor", nullptr, nullptr, 0);
	}
	_headImportEditor     = RE::GFxValue();
	_headImportMovie      = nullptr;
	_headImportDialogOpen = false;
}

void RacePresets::StartPresetFraming()
{
	_framingTickAt   = std::chrono::steady_clock::now();
	_framingElapsed  = 0.0;
	_framingLoadedAt = _clock;
	_framingStillFor = 0.0;
	_framingRebuilt  = false;
	auto* player     = RE::PlayerCharacter::GetSingleton();
	_framingModel    = player ? player->Get3D(false) : nullptr;
	const auto* head = _framingModel ? _framingModel->GetObjectByName("NPC Head [Head]") : nullptr;
	_framingHeadAt   = head ? head->world.translate : RE::NiPoint3{};
}

// Camera settling is independent of sculpt mesh readiness. Keep following the head while the matcher is open.
void RacePresets::UpdatePresetFraming()
{
	if (_framingElapsed < 0.0)
		return;

	const auto now = std::chrono::steady_clock::now();
	const double step = (std::min)(std::chrono::duration<double>(now - _framingTickAt).count(), kClockStepMax);
	_framingTickAt = now;
	_framingElapsed += step;

	auto* player = RE::PlayerCharacter::GetSingleton();
	auto* model = player ? player->Get3D(false) : nullptr;
	const auto* head = model ? model->GetObjectByName("NPC Head [Head]") : nullptr;
	const auto at = head ? head->world.translate : RE::NiPoint3{};
	const bool still = head && at.GetDistance(_framingHeadAt) < kFramingStillMove;
	_framingRebuilt |= model != _framingModel || (head && !still && _framingElapsed >= kFramingSettle);
	_framingStillFor = still ? _framingStillFor + step : 0.0;
	_framingHeadAt = at;

	if (((_framingRebuilt || _framingElapsed >= kFramingNoRebuild) && _framingElapsed >= kFramingSettle &&
	     _framingStillFor >= kFramingStill) || _framingElapsed >= kFramingHoldMax) {
		RaceCamera::GetSingleton()->HoldFraming(false);
		_framingElapsed = -1.0;
	}
}

bool RacePresets::AdvanceHeadImport(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, int a_mode)
{
	// RaceMenu clears the active dialog before it fades out. Its file chooser opens the matcher at
	// the end of that fade, so wait for the dialog clip to go away before unloading the meshes.
	const bool openRaceMenu  = OpenRaceMenuCompat::IsActive();
	const auto dialogPresent = [&] {
		if (openRaceMenu)
			return HasOpenDialog(a_menuInstance);
		RE::GFxValue dialog;
		return a_movie->GetVariable(&dialog, "_root.dialog") && dialog.IsDisplayObject();
	};

	if (IsHeadImportDialogOpen()) {
		if (dialogPresent())
			return !openRaceMenu;  // its bottom bar's put back for the dialog
		FinishHeadImport(a_mode == kSculptMode);
	}
	if ((!_headImport && _pairedHeadAfterLoad.empty()) || dialogPresent())
		return false;

	if (!_pairedHeadAfterLoad.empty()) {
		// A newer choice supersedes a head that has not yet been imported.
		bool superseded;
		{
			std::scoped_lock lock(_lock);
			superseded = _loadAsk.has_value();
		}
		if (a_mode != 1 || !IsWindowOpen() || !Prefs().pairPresetHead || superseded) {
			_pairedHeadAfterLoad.clear();
		} else if (_framingElapsed < 0.0 || _framingElapsed >= kFramingSettle) {
			if (CharacterReady(a_menuInstance, RE::PlayerCharacter::GetSingleton())) {
				_headImport = std::move(_pairedHeadAfterLoad);
				_pairedHeadAfterLoad.clear();
			} else if (_clock - _framingLoadedAt >= kSwitchMax) {
				_pairedHeadAfterLoad.clear();
				Note("$RACE_PresetImportHeadFailed"_T, true);
			}
		}
	}
	if (!_headImport)
		return false;

	const auto path = std::move(*_headImport);
	_headImport.reset();
	if (a_mode != 1)
		return false;

	if (openRaceMenu) {
		if (!ImportOpenHead(a_movie, a_menuInstance, path)) {
			logger::warn("Presets: could not open the head import");
			Note("$RACE_PresetImportHeadFailed"_T, true);
		} else if (dialogPresent()) {
			_headImportMovie      = RE::GPtr<RE::GFxMovieView>(a_movie);
			_searchActive         = false;
			_headImportDialogOpen = true;
		}
		return false;
	}

	RE::GFxValue editor, wireframe, meshWindow, ready, destination;
	bool opened = false;
	if (a_menuInstance.GetMember("vertexEditor", &editor) && editor.IsObject() &&
		editor.HasMember("unloadAssets") &&
		editor.HasMember(path.empty() ? "onImportHeadClicked" : "onImportFile") &&
		editor.HasMember("onImportDialogClosed") &&
		editor.GetMember("wireframeDisplay", &wireframe) && wireframe.IsObject() &&
		editor.GetMember("meshWindow", &meshWindow) && meshWindow.IsObject()) {
		_headImportMovie  = RE::GPtr<RE::GFxMovieView>(a_movie);
		_headImportEditor = editor;

		// Use Sculpt's own setup and teardown. Its mesh list and importer work while the panel is hidden.
		if (wireframe.Invoke("loadAssets", &ready, nullptr, 0) && ready.IsBool() && ready.GetBool() &&
			meshWindow.Invoke("loadAssets", nullptr, nullptr, 0) &&
			meshWindow.Invoke("GetInternalMeshes", &destination, nullptr, 0) &&
			destination.IsArray() && destination.GetArraySize() > 0) {
			if (path.empty()) {
				opened = editor.Invoke("onImportHeadClicked", nullptr, nullptr, 0) && dialogPresent();
			} else {
				const fs::path file(path);
				RE::GFxValue event, directory, filename, meshes;
				a_movie->CreateObject(&event);
				a_movie->CreateString(&directory, file.parent_path().string().c_str());
				a_movie->CreateString(&filename, file.filename().string().c_str());
				event.SetMember("directoryPath", directory);
				event.SetMember("input", filename);
				if (editor.Invoke("onImportFile", nullptr, &event, 1) &&
					editor.GetMember("_importData", &meshes) && meshes.IsArray() && meshes.GetArraySize() > 0) {
					if (ImportMatchedHead(a_movie, destination, meshes)) {
						FinishHeadImport();
						return false;
					}
					opened = editor.Invoke("onImportDialogClosed", nullptr, nullptr, 0) && dialogPresent();
				}
			}
		}
	}
	if (opened) {
		_searchActive         = false;
		_headImportDialogOpen = true;
		return true;
	}

	FinishHeadImport();
	logger::warn("Presets: could not open the head import");
	Note("$RACE_PresetImportHeadFailed"_T, true);
	return false;
}

void RacePresets::OnAdvanceMovie(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, int a_mode)
{
	if (RaceWidget::GetSingleton()->IsJournalOpen()) {
		_searchActive = false;
		return;
	}

	if (a_mode == 1 && _lastMode != 1)
		_onTabAt = SteadySeconds();
	_lastMode = a_mode;
	UpdatePresetFraming();
	if (AdvanceHeadImport(a_movie, a_menuInstance, a_mode))
		return;

	// RaceMenu's panel edge, measured while its slider list is on screen, so this panel can match its width, themes included. Not while
	// the part picker has it out of the way or it's sliding back, as it would measure part way
	if (a_mode == 0 && !RacePartPicker::GetSingleton()->HoldsSliderPanel())
		RaceCamera::GetSingleton()->MeasureSliderPanelEdge();

	// The setting flipped while on the tab, so RaceMenu's panel comes back or goes
	const bool openRaceMenu = OpenRaceMenuCompat::IsActive();
	const bool replace      = ReplacesPanel();
	if (replace != _lastReplace) {
		_lastReplace = replace;
		RE::GFxValue presetEditor;
		if (openRaceMenu) {
			if (a_mode == 1)
				OpenRaceMenuCompat::CallPart(a_menuInstance, "presetBrowser", replace ? "close" : "open");
		} else if (a_mode == 1 && a_menuInstance.GetMember("presetEditor", &presetEditor)) {
			ShowPresetEditor(a_movie, presetEditor, !replace);
		}
	}

	// LT and RT step RaceMenu's tabs as they would, as this panel holds the pad and RaceMenu doesn't see them, and its Done key, as this
	// panel holds the keyboard under the mouse
	int  tabStep = 0;
	bool done    = false;
	{
		std::scoped_lock lock(_lock);
		tabStep = std::exchange(_tabStepAsk, 0);
		done    = std::exchange(_doneAsk, false);
	}
	if (done)
		a_menuInstance.Invoke(openRaceMenu ? "done" : "onDoneClicked", nullptr, nullptr, 0);
	if (tabStep != 0) {
		RE::GFxValue modeSelect;
		if (openRaceMenu) {
			RE::GFxValue step(static_cast<double>(tabStep)), mode;
			if (a_menuInstance.Invoke("switchMode", nullptr, &step, 1) && a_menuInstance.GetMember("mode", &mode) && mode.IsNumber())
				_lastMode = static_cast<int>(mode.GetNumber());
		} else if (a_menuInstance.GetMember("modeSelect", &modeSelect) && modeSelect.IsObject()) {
			modeSelect.Invoke(tabStep > 0 ? "nextCategory" : "previousCategory", nullptr, nullptr, 0);

			// The widget sampled the old mode before the synthetic tab press.
			RE::GFxValue mode;
			if (modeSelect.Invoke("getMode", &mode, nullptr, 0) && mode.IsNumber()) {
				const int newMode = static_cast<int>(mode.GetNumber());
				if (newMode >= 0) {
					if (newMode == 1 && _lastMode != 1)
						_onTabAt = SteadySeconds();
					_lastMode = newMode;
				}
			}
		}
	}

	const bool open = IsWindowOpen();
	if (open && !_wasOpen) {
		_autoHeld = false;
		std::scoped_lock lock(_lock);
		_scanAsk      = true;
		_tabStepsFrom = -1.0;
	}
	_wasOpen = open;

	// Read each update, as the game turns its character creation off on its own time
	_raceSexSafe = RaceSexSafe(a_menuInstance);

	// Keep portrait jobs moving on any tab. The copies and their renders stay off screen
	StepPortraits();

	// Frame the face while the Presets tab is active, including the fade-in. RaceMenu can move its camera during a race or sex change
	// The replacement menu's own browser gets the same, so its camera moves for a load don't show either
	const bool onTheirs = openRaceMenu && a_mode == 1 && !replace && !RaceWidget::GetSingleton()->IsUIHidden();
	RaceCamera::GetSingleton()->SetFaceFraming(IsOnTab() || onTheirs || a_mode == 3);
	if (const bool loading = onTheirs && OpenRaceMenuCompat::IsLoadingPreset(a_menuInstance); loading != _openLoading) {
		_openLoading = loading;
		if (loading) {
			RaceCamera::GetSingleton()->HoldFraming(true);
			_framingElapsed = -1.0;
		} else if (onTheirs) {
			StartPresetFraming();
		} else {
			RaceCamera::GetSingleton()->HoldFraming(false);
		}
	}

	// Hide racePanel and the bottom bars when RaceMenu shows them again or leaves a fade running after a quick tab change.
	// Skip killTweensOf on a tab-step update so the destination tab's new fade-in can run
	if (openRaceMenu) {
		if (open != _openPartsHidden) {
			_openPartsHidden = open;
			RE::GFxValue ui, part;
			if (a_menuInstance.GetMember("ui", &ui)) {
				for (const char* name : { "bottom", "identity" }) {
					if (ui.GetMember(name, &part) && part.IsDisplayObject())
						part.SetMember("_visible", RE::GFxValue(!open));
				}
			}
		}
	} else if (open && tabStep == 0) {
		RE::GFxValue tweens;
		const bool   haveTweens = a_movie && a_movie->GetVariable(&tweens, "_global.com.greensock.TweenLite") && tweens.IsObject();
		RE::GFxValue clips[5];
		a_menuInstance.GetMember("racePanel", &clips[0]);
		a_menuInstance.GetMember("bottomBar", &clips[1]);
		constexpr const char* kEditors[] = { "presetEditor", "cameraEditor", "vertexEditor" };
		for (std::size_t i = 0; i < std::size(kEditors); ++i) {
			RE::GFxValue editor;
			if (a_menuInstance.GetMember(kEditors[i], &editor) && editor.IsObject())
				editor.GetMember("bottomBar", &clips[i + 2]);
		}
		for (auto& clip : clips) {
			RE::GFxValue visible;
			if (!clip.IsDisplayObject() || !clip.GetMember("_visible", &visible) || !visible.IsBool() || !visible.GetBool())
				continue;
			if (haveTweens)
				tweens.Invoke("killTweensOf", nullptr, &clip, 1);
			clip.SetMember("_visible", RE::GFxValue(false));
			clip.SetMember("_alpha", RE::GFxValue(0.0));
		}
	}

	if (!open) {
		_searchActive = false;
		// Leaving the tab cancels an unstarted load. Finish an already applied preset on this movie
		// so a tab change can't lose its slider and tint updates. Closing RaceMenu clears the request.
		if (_pendingLoad && _pendingLoad->applied) {
			{
				std::scoped_lock lock(_lock);
				_loadAsk.reset();
			}
			const auto result = StepLoad(a_movie, a_menuInstance, *_pendingLoad);
			if (result == SwitchResult::kWaiting)
				return;
			if (result == SwitchResult::kFailed)
				logger::warn("Presets: couldn't finish loading {}", _pendingLoad->rel);
		}
		if (!onTheirs) {
			if (_pendingLoad || _framingElapsed >= 0.0)
				RaceCamera::GetSingleton()->HoldFraming(false);
			_framingElapsed = -1.0;
		}
		_pendingLoad.reset();
		_pairedHeadAfterLoad.clear();
		return;
	}

	UpdateOpeningScan();

	bool                                               scan   = false;
	std::optional<std::string>                         load, save, duplicate, remove, retry;
	std::optional<std::pair<std::string, std::string>> rename;
	bool                                               remake = false, importHead = false;
	{
		std::scoped_lock lock(_lock);
		// A load asked while another is being applied is dropped, not held: held, it ran the moment the first finished, so the player
		// ended up with the next preset over the one chosen, e.g. a stray ask during the long race and sex switch from a new character
		if (!_pendingLoad || !_pendingLoad->applied) {
			load = std::exchange(_loadAsk, std::nullopt);
		} else if (_loadAsk) {
			logger::info("Presets: ignored loading {} while {} is still loading", *_loadAsk, _pendingLoad->rel);
			_loadAsk.reset();
		}
		save       = std::exchange(_saveAsk, std::nullopt);
		remake     = std::exchange(_remakeAsk, false);
		importHead = std::exchange(_importHeadAsk, false);
		duplicate  = std::exchange(_duplicateAsk, std::nullopt);
		remove     = std::exchange(_deleteAsk, std::nullopt);
		retry      = std::exchange(_retryAsk, std::nullopt);
		rename     = std::exchange(_renameAsk, std::nullopt);
	}

	if (rename) {
		if (const auto renamed = RenamePreset(rename->first, rename->second))
			Note(std::format("{} {}", "$RACE_PresetRenamed"_T, fs::path(*renamed).stem().string()), false);
		else
			Note(std::format("{} {}", "$RACE_PresetRenameFailed"_T, fs::path(rename->first).stem().string()), true);
		scan = true;
	}

	// Prioritise the requested card within an existing run. A copy already in flight owns its job.
	if (retry) {
		std::scoped_lock lock(_lock);
		auto* entry = Find(*retry);
		const bool active = std::ranges::any_of(_copies, [&](const Copy& copy) {
			return copy.step != Step::kIdle && copy.rel == *retry;
		});
		if (entry && !entry->damaged && !active) {
			if (_crashed.erase(Lower(*retry)))
				SaveFavourites();
			entry->crashed = false;
			if (_openingScan.valid())
				_scanAsk = true;
			if (!_portraits.running) {
				_portraits.startedAt = std::chrono::steady_clock::now();
				_portraits.running = true;
				KeepPortraitVersion();
			}
			if (const auto queued = std::ranges::find(_portraits.queue, *retry); queued != _portraits.queue.end())
				std::rotate(queued, std::next(queued), _portraits.queue.end());
			else {
				_portraits.queue.push_back(*retry);
				++_portraits.total;
			}
		}
	}

	// From a card's right-click menu. The list's read again after either, the copy chosen
	if (duplicate) {
		RunDuplicate(*duplicate, true);
		scan = true;
	}
	if (remove) {
		RunDelete(*remove);
		scan = true;
	}

	if (scan) {
		Scan();
		_autoHeld = false;
	}

	// One picked before the list got to it is read now, for its race and sex, and as a broken one can crash the game
	const auto unread = [&] {
		std::scoped_lock lock(_lock);
		const auto*      entry = Find(*load);
		return entry && !entry->bodyRead;
	};
	if (load && unread() && !ReadBodyOf(*load))
		load.reset();

	// The framing held from the ask until the new head's built, so the switch and the load show as one move of the camera
	if (load) {
		_loadGuard.reset();
		_pairedHeadAfterLoad.clear();
		_pendingLoad = PendingLoad{ *load, _raceSexSafe && Prefs().matchRaceSex ? BodyOf(*load) : Body{}, {} };
		RaceCamera::GetSingleton()->HoldFraming(true);
		_framingElapsed = -1.0;
	}
	// Keep new copies on hold through the load and for kLoadHold afterwards. A copy's Papyrus work can delay
	// RaceMenu's tint and hair colour updates on the player
	if (_pendingLoad) {
		std::scoped_lock lock(_lock);
		_holdCopiesUntil = _clock + kLoadHold;
	}
	// The preset loaded again, once, if something else's look landed on top of it just after
	if (_loadGuard && !_pendingLoad) {
		auto*       player = RE::PlayerCharacter::GetSingleton();
		auto*       base   = player ? player->GetActorBase() : nullptr;
		auto*       hair   = base ? base->GetCurrentHeadPartByType(RE::BGSHeadPart::HeadPartType::kHair) : nullptr;
		const bool  ready  = CharacterReady(a_menuInstance, player);
		if (std::chrono::steady_clock::now() >= _loadGuard->until) {
			_loadGuard.reset();
		} else if (ready && hair && hair != _loadGuard->hair) {
			logger::info("Presets: another look landed on {} after its race or sex switch, loading it again", _loadGuard->rel);
			_pendingLoad = PendingLoad{ _loadGuard->rel, Body{}, {} };
			_loadGuard.reset();
			std::scoped_lock lock(_lock);
			_holdCopiesUntil = _clock + kLoadHold;
		}
	}

	// Wait for copies to finish dressing and building before loading onto the player. Overlapping those steps crashed RaceMenu.
	// A copy can still finish its off-screen render while the player loads
	const bool copyBusy = std::ranges::any_of(_copies, [](const Copy& a_copy) { return a_copy.step != Step::kIdle && a_copy.step != Step::kDraw; });
	if (_pendingLoad && !copyBusy) {
		const auto result = StepLoad(a_movie, a_menuInstance, *_pendingLoad);
		if (result != SwitchResult::kWaiting) {
			const bool switched = _pendingLoad->change.switched;
			const auto rel      = std::move(_pendingLoad->rel);
			_pendingLoad.reset();
			if (result == SwitchResult::kReady && switched) {
				// A race's own default look can land a moment after the switch, over the preset: ErinRace loads its default preset when
				// the player first becomes an Erin, and it landed after ours. Watched by the hair, which a default preset brings its own of
				if (auto* hair = HairOf(fs::path(kPresetsDir) / rel))
					_loadGuard = LoadGuard{ rel, hair, std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(kGuardFor)) };
			}

			if (result == SwitchResult::kFailed) {
				logger::warn("Presets: couldn't finish loading {}", rel);
				Note(std::format("{} {}", "$RACE_PresetLoadFailed"_T, fs::path(rel).stem().string()), true);
				RaceCamera::GetSingleton()->HoldFraming(false);
			} else {
				if (Prefs().pairPresetHead)
					_pairedHeadAfterLoad = PairedHeadPath(rel);
				StartPresetFraming();
			}
		}
	}

	if (importHead && !_headImport && !_pendingLoad && _pairedHeadAfterLoad.empty())
		_headImport.emplace();

	// A new preset, or one saved over, gets its portrait made like any missing one
	if (save && SavePreset(a_movie, *save)) {
		Scan();
		_autoHeld = false;
	}

	ReadSome(a_movie);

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
	RaceCamera::GetSingleton()->HoldFraming(false);
	FinishHeadImport();

	std::scoped_lock lock(_lock);
	StopPortraits();

	_pendingLoad.reset();
	_loadGuard.reset();
	_loadAsk.reset();
	_headImport.reset();
	_importHeadAsk = false;
	_pairedHeadAfterLoad.clear();
	_searchActive     = false;
	_framingElapsed = -1.0;

	// Movie updates stop on close, so let the copies have their grace period and delete them on the game's thread
	std::thread([] {
		std::this_thread::sleep_for(kLetGoAfter);
		if (auto* tasks = SKSE::GetTaskInterface())
			tasks->AddTask([] { DeleteDone(); });
	}).detach();

	for (auto& entry : _entries) {
		entry.image.Reset();
		entry.imageAsked = false;
	}
	_lastMode        = -1;
	_wasOpen         = false;
	_openPartsHidden = false;
	_openLoading     = false;
}

bool RacePresets::ReadBodyOf(const std::string& a_rel)
{
	std::vector<RE::TESRace*> races;
	int                       sex = -1;
	std::vector<std::string>  mods, missing;
	std::string               broken;
	std::vector<std::pair<std::string, bool>> parts;
	const bool good = ReadBody(fs::path(kPresetsDir) / a_rel, races, sex, &mods, &missing, &broken, &parts) && broken.empty();

	std::scoped_lock lock(_lock);
	if (auto* entry = Find(a_rel)) {
		entry->bodyRead    = true;
		entry->mods        = std::move(mods);
		entry->missingMods = std::move(missing);
		entry->parts       = std::move(parts);
		entry->races       = std::move(races);
		entry->sex         = sex;
		entry->damaged     = !good;
		entry->brokenMorph = std::move(broken);
	}
	return good;
}

void RacePresets::ReadSome(RE::GFxMovieView* a_movie)
{
	// The counts in a card's tooltip are only read once it's hovered, as they take RaceMenu a whole read of the preset
	std::optional<std::string> counts;
	{
		std::scoped_lock lock(_lock);
		counts = std::exchange(_countsAsk, std::nullopt);
	}
	if (counts) {
		RE::GFxValue out;
		a_movie->CreateObject(&out);
		const bool ok = CallCharGen(a_movie, "ReadPreset", std::format("{}\\{}", kPresetsDir, *counts), &out);

		std::scoped_lock lock(_lock);
		if (auto* entry = Find(*counts)) {
			entry->read      = true;
			entry->headParts = ok ? ArraySize(out, "headParts") : 0;
			entry->colours   = ok ? ArraySize(out, "tints") : 0;
			entry->sliders   = ok ? ArraySize(out, "morphs") : 0;
		}
	}

	// The rest once the camera and the panel have settled, a little a frame, as a sculpted preset can be megabytes
	if (SteadySeconds() - _onTabAt.load() < kReadsAfter)
		return;
	const auto until = std::chrono::steady_clock::now() + kReadFor;
	do {
		std::string rel;
		{
			std::scoped_lock lock(_lock);
			const auto       next = std::ranges::find_if(_entries, [](const Entry& a_entry) { return !a_entry.bodyRead; });
			if (next == _entries.end())
				return;
			rel = next->rel;
		}
		ReadBodyOf(rel);
	} while (std::chrono::steady_clock::now() < until);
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
		auto*      player = RE::PlayerCharacter::GetSingleton();
		auto*      base   = player ? player->GetActorBase() : nullptr;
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
			auto*       current = base->headRelatedData->hairColor;
			const auto* file    = current ? current->GetFile(0) : nullptr;
			const bool  theirs  = file && Lower(std::string(file->GetFilename())).starts_with("racemenu");
			static RE::BGSColorForm* own = [] {
				auto* colors = RE::IFormFactory::GetConcreteFormFactoryByType<RE::BGSColorForm>();
				return colors ? colors->Create() : nullptr;
			}();
			if (auto* form = theirs ? current : own) {
				SetColour(form, *colour);
				base->headRelatedData->hairColor = form;
			}
			SendModEvent("RSM_HairColorChange", std::to_string(*colour));
		}
	}
}

// As the replacement menu's own load does it, less its return to the sliders
RacePresets::SwitchResult RacePresets::StepOpenLoad(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, PendingLoad& a_load)
{
	constexpr double kReloadAfter = 0.5;

	const auto   path = std::format("{}\\{}", kPresetsDir, a_load.rel);
	RE::GFxValue presets, sync, data;
	if (!a_menu.GetMember("presets", &presets) || !presets.IsObject())
		return SwitchResult::kFailed;
	const bool syncing = presets.GetMember("sync", &sync) && sync.IsObject();

	if (!a_load.applied) {
		const auto result = StepSwitch(a_movie, a_menu, a_load.body, a_load.change);
		if (result != SwitchResult::kReady)
			return result;
		if (syncing) {
			if (a_load.waitingSince == std::chrono::steady_clock::time_point{})
				a_load.waitingSince = std::chrono::steady_clock::now();
			return Since(a_load.waitingSince) < kSwitchMax ? SwitchResult::kWaiting : SwitchResult::kFailed;
		}

		a_menu.Invoke("flush", nullptr, nullptr, 0);
		OpenRaceMenuCompat::CallPart(a_menu, "colors", "clearTextureColors");
		OpenRaceMenuCompat::CallPart(a_menu, "sculpt", "leave");
		a_movie->CreateObject(&data);
		if (!CallCharGen(a_movie, "LoadPreset", path, &data))
			return SwitchResult::kFailed;
		OpenRaceMenuCompat::SendEvent(a_movie, a_menu, "RSM_RequestTintSave");

		// Holds off its own loads and saves until the sliders are back
		RE::GFxValue name;
		a_movie->CreateObject(&sync);
		a_movie->CreateString(&name, fs::path(a_load.rel).filename().string().c_str());
		sync.SetMember("name", name);
		sync.SetMember("data", data);
		presets.SetMember("sync", sync);

		a_load.applied      = true;
		a_load.change.since = std::chrono::steady_clock::now();
		return SwitchResult::kWaiting;
	}

	if (Since(a_load.change.since) < kReloadAfter)
		return SwitchResult::kWaiting;
	if (syncing) {
		OpenRaceMenuCompat::CallBridge(a_movie, a_menu, "nativeCall", "ReloadSliders");
		OpenRaceMenuCompat::SendEvent(a_movie, a_menu, "RSM_RequestTintLoad");
		if (sync.GetMember("data", &data))
			OpenRaceMenuCompat::CallPart(a_menu, "colors", "applyPreset", &data, 1);
		presets.Invoke("cancelSync", nullptr, nullptr, 0);
		a_menu.Invoke("publishReadiness", nullptr, nullptr, 0);
		return SwitchResult::kWaiting;
	}
	if (!CharacterReady(a_menu, RE::PlayerCharacter::GetSingleton()))
		return Since(a_load.change.since) < kSwitchMax ? SwitchResult::kWaiting : SwitchResult::kFailed;
	ApplyLook(path);
	return SwitchResult::kReady;
}

RacePresets::SwitchResult RacePresets::StepLoad(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, PendingLoad& a_load)
{
	if (OpenRaceMenuCompat::IsActive())
		return StepOpenLoad(a_movie, a_menuInstance, a_load);

	const auto path = std::format("{}\\{}", kPresetsDir, a_load.rel);
	if (!a_load.applied) {
		const auto result = StepSwitch(a_movie, a_menuInstance, a_load.body, a_load.change);
		if (result != SwitchResult::kReady)
			return result;

		RE::GFxValue data;
		a_movie->CreateObject(&data);
		RE::GFxValue interval;
		if (a_menuInstance.GetMember("_reloadInterval", &interval) && interval.IsNumber()) {
			if (a_load.waitingSince == std::chrono::steady_clock::time_point{})
				a_load.waitingSince = std::chrono::steady_clock::now();
			return Since(a_load.waitingSince) < kSwitchMax ? SwitchResult::kWaiting : SwitchResult::kFailed;
		}
		if (!CallCharGen(a_movie, "LoadPreset", path, &data))
			return SwitchResult::kFailed;

		// RaceMenu's file picker dispatches this event after CharGen succeeds. Its listener reloads the
		// sliders on the movie's timer and passes the preset name and hair colour through the normal UI path.
		RE::GFxValue editor, event, name, type;
		a_movie->CreateObject(&event);
		a_movie->CreateString(&name, fs::path(a_load.rel).filename().string().c_str());
		a_movie->CreateString(&type, "loadedPreset");
		event.SetMember("type", type);
		event.SetMember("name", name);
		event.SetMember("success", RE::GFxValue(true));
		event.SetMember("data", data);
		if (!a_menuInstance.GetMember("presetEditor", &editor) || !editor.Invoke("dispatchEvent", nullptr, &event, 1))
			return SwitchResult::kFailed;

		a_load.applied = true;
		a_load.change.since = std::chrono::steady_clock::now();
		return SwitchResult::kWaiting;
	}

	RE::GFxValue interval;
	if ((a_menuInstance.GetMember("_reloadInterval", &interval) && interval.IsNumber()) ||
		!CharacterReady(a_menuInstance, RE::PlayerCharacter::GetSingleton()))
		return Since(a_load.change.since) < kSwitchMax ? SwitchResult::kWaiting : SwitchResult::kFailed;
	ApplyLook(path);
	return SwitchResult::kReady;
}

bool RacePresets::SavePreset(RE::GFxMovieView* a_movie, const std::string& a_name)
{
	const auto path = PresetRelPath(a_name);
	if (!path) {
		Note(std::format("{} {}", "$RACE_PresetSaveFailed"_T, a_name), true);
		return false;
	}
	const auto& rel = *path;

	std::error_code ec;
	fs::create_directories(fs::path(kPresetsDir) / fs::path(rel).parent_path(), ec);
	const bool ok = CallCharGen(a_movie, "SavePreset", std::format("{}\\{}", kPresetsDir, rel), nullptr);

	Note(std::format("{} {}", ok ? "$RACE_PresetSaved"_T : "$RACE_PresetSaveFailed"_T, a_name), !ok);

	std::scoped_lock lock(_lock);
	if (ok) {
		_selected = rel;
		_saveName.clear();
		_saveDefault.clear();
	}
	return ok;
}

std::optional<std::string> RacePresets::DuplicatePreset(const std::string& a_rel)
{
	const fs::path rel{ a_rel };
	const fs::path source = fs::path(kPresetsDir) / rel;

	// "Name (2)", or the next number free, counting on from a copy's own number rather than adding another
	std::string stem = rel.stem().string();
	if (const auto open = stem.rfind(" ("); open != std::string::npos && stem.ends_with(')') && open + 2 < stem.size() - 1 &&
		std::ranges::all_of(stem.substr(open + 2, stem.size() - open - 3), [](unsigned char c) { return std::isdigit(c); }))
		stem.erase(open);

	std::error_code ec;
	fs::path        copy;
	for (int n = 2; n < 1000; ++n) {
		const auto candidate = rel.parent_path() / std::format("{} ({}){}", stem, n, rel.extension().string());
		if (!fs::exists(fs::path(kPresetsDir) / candidate, ec)) {
			copy = candidate;
			break;
		}
	}
	if (copy.empty() || !fs::copy_file(source, fs::path(kPresetsDir) / copy, ec) || ec) {
		logger::warn("Presets: couldn't duplicate {}: {}", a_rel, ec.message());
		return std::nullopt;
	}

	// Its portrait too, so it isn't made again. Copied with its time, which stays newer than the copied preset's
	const auto portrait = PortraitPath(a_rel);
	if (fs::exists(portrait, ec)) {
		const fs::path target{ PortraitPath(copy.string()) };
		fs::create_directories(target.parent_path(), ec);
		fs::copy_file(portrait, target, fs::copy_options::overwrite_existing, ec);
	}
	logger::info("Presets: duplicated {} as {}", a_rel, copy.string());
	return copy.string();
}

bool RacePresets::DeletePreset(const std::string& a_rel)
{
	std::error_code ec;
	const auto      path = fs::absolute(fs::path(kPresetsDir) / a_rel, ec);
	if (ec || !fs::exists(path, ec))
		return false;

	// The shell's delete with undo allowed is the Recycle Bin. The list of files ends with a second null
	std::wstring from = path.wstring();
	from.push_back(L'\0');
	SHFILEOPSTRUCTW op{};
	op.wFunc  = FO_DELETE;
	op.pFrom  = from.c_str();
	op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
	if (::SHFileOperationW(&op) != 0 || op.fAnyOperationsAborted || fs::exists(path, ec)) {
		logger::warn("Presets: couldn't move {} to the Recycle Bin", a_rel);
		return false;
	}

	fs::remove(PortraitPath(a_rel), ec);
	{
		std::scoped_lock lock(_lock);
		if (_favourites.erase(Lower(a_rel)))
			FUCK::SetFavourite(kFavouritesList, Lower(a_rel).c_str(), false);
		if (_selected == a_rel)
			_selected.clear();
	}
	logger::info("Presets: moved {} to the Recycle Bin", a_rel);
	return true;
}

void RacePresets::RunDuplicate(const std::string& a_rel, bool a_choose)
{
	const auto copy = DuplicatePreset(a_rel);
	if (!copy) {
		Note(std::format("{} {}", "$RACE_PresetDuplicateFailed"_T, fs::path(a_rel).stem().string()), true);
		return;
	}
	if (a_choose) {
		std::scoped_lock lock(_lock);
		_selected = *copy;
	}
	Note(std::format("{} {}", "$RACE_PresetDuplicated"_T, fs::path(*copy).stem().string()), false);
}

void RacePresets::RunDelete(const std::string& a_rel)
{
	const bool deleted = DeletePreset(a_rel);
	Note(std::format("{} {}", deleted ? "$RACE_PresetDeleted"_T : "$RACE_PresetDeleteFailed"_T, fs::path(a_rel).stem().string()), !deleted);
}

std::optional<std::string> RacePresets::RenamePreset(const std::string& a_rel, const std::string& a_name)
{
	const auto path = PresetRelPath(a_name);
	if (!path)
		return std::nullopt;

	const auto& rel = *path;
	if (rel == a_rel)
		return a_rel;

	std::error_code ec;
	const fs::path  from = fs::path(kPresetsDir) / a_rel;
	const fs::path  to   = fs::path(kPresetsDir) / rel;
	// Taken, unless it's this one with its letters' case changed
	if (fs::exists(to, ec) && Lower(rel) != Lower(a_rel)) {
		logger::warn("Presets: couldn't rename {} to {}, which is taken", a_rel, rel);
		return std::nullopt;
	}
	fs::create_directories(to.parent_path(), ec);
	fs::rename(from, to, ec);
	if (ec) {
		logger::warn("Presets: couldn't rename {} to {}: {}", a_rel, rel, ec.message());
		return std::nullopt;
	}

	// Its portrait along with it, so it isn't made again
	const fs::path portrait{ PortraitPath(a_rel) };
	if (fs::exists(portrait, ec)) {
		const fs::path target{ PortraitPath(rel) };
		fs::create_directories(target.parent_path(), ec);
		fs::rename(portrait, target, ec);
	}

	{
		std::scoped_lock lock(_lock);
		if (_favourites.erase(Lower(a_rel))) {
			_favourites.insert(Lower(rel));
			FUCK::SetFavourite(kFavouritesList, Lower(a_rel).c_str(), false);
			FUCK::SetFavourite(kFavouritesList, Lower(rel).c_str(), true);
		}
		if (_crashed.erase(Lower(a_rel)))
			_crashed.insert(Lower(rel));
		SaveFavourites();
		_selected = rel;
	}
	logger::info("Presets: renamed {} to {}", a_rel, rel);
	return rel;
}

void RacePresets::Note(std::string a_text, bool a_bad)
{
	std::scoped_lock lock(_lock);
	_saveNote    = std::move(a_text);
	_saveNoteBad = a_bad;
	_saveNoteAt  = FUCK::GetTime();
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

	// Check the face's diffuse and normal textures, which can reach the renderer after the model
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

namespace
{
	enum class PortraitResult : std::uint32_t
	{
		kWaiting,
		kMade,
		kFailed
	};

	std::uint64_t PackPortraitResult(std::uint32_t a_job, PortraitResult a_result)
	{
		return (static_cast<std::uint64_t>(a_job) << 32) | static_cast<std::uint32_t>(a_result);
	}

	PortraitResult ReadPortraitResult(std::uint64_t a_packed)
	{
		return static_cast<PortraitResult>(static_cast<std::uint32_t>(a_packed));  // low 32 bits hold the result
	}

	bool ReportPortraitResult(std::atomic<std::uint64_t>& a_result, std::uint32_t a_job, bool a_ok)
	{
		auto waiting = PackPortraitResult(a_job, PortraitResult::kWaiting);
		return a_result.compare_exchange_strong(waiting, PackPortraitResult(a_job, a_ok ? PortraitResult::kMade : PortraitResult::kFailed));
	}
}

void RacePresets::OnDressed(std::uint32_t a_job, bool a_ok)
{
	for (auto& copy : _copies) {
		if (ReportPortraitResult(copy.dressed, a_job, a_ok))
			break;
	}
}

void RacePresets::OnDrawn(std::uint32_t a_job, bool a_ok)
{
	for (auto& copy : _copies) {
		if (ReportPortraitResult(copy.drawn, a_job, a_ok))
			break;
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
		npc->skin = bare;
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
	if (const auto colour = ReadHairColour(fs::path(kPresetsDir) / a_entry.rel))
		SetColour(hair, *colour);
	else if (base->headRelatedData && base->headRelatedData->hairColor)
		hair->color = base->headRelatedData->hairColor->color;

	// Give the copy its own head data and hair colour form. Carry over the player's face-details pointer as a starting texture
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

	// PlaceObjectAtMe's flag is forcePersist. Keep the copy disabled while RaceMenu dresses it
	a_copy.ref  = player->PlaceObjectAtMe(npc, false);
	a_copy.hair = hair;
	auto* actor = a_copy.ref ? a_copy.ref->As<RE::Actor>() : nullptr;
	if (!actor)
		return false;

	if (!a_copy.ref->IsDisabled())
		a_copy.ref->Disable();

	KeepBare(actor);
	a_copy.ref->SetPosition(player->GetPosition() - RE::NiPoint3{ 0.0f, 0.0f, kCopyDepth });
	actor->EnableAI(false);
	if (npc->race && actor->GetRace() != npc->race)
		actor->SwitchRace(npc->race, false);

	return true;
}

// Copies about as the game saves, mid-portraits or waiting to be let go, are let go of and their records forgotten (ForgetRecord)
void RacePresets::OnSaveGame()
{
	{
		std::scoped_lock lock(_lock);
		StopPortraits();
	}
	std::scoped_lock lock(g_doneLock);
	for (auto& done : g_done)
		ForgetRecord(done.ref.get());
}

void RacePresets::RemoveCopy(Copy& a_copy)
{
	if (a_copy.ref)
		LetGo(std::move(a_copy.ref));
	a_copy.hair = nullptr;
	a_copy.rel.clear();
	a_copy.settledFace.reset();
	a_copy.step    = Step::kIdle;
	a_copy.dressed = 0;  // answers still on their way belong to a portrait that's gone
	a_copy.drawn   = 0;
}

void RacePresets::FinishPortraits(bool a_cancelled)
{
	if (_portraits.running) {
		const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - _portraits.startedAt).count();
		logger::info("Presets: portrait generation {} after {:.2f} s ({} requested)", a_cancelled ? "cancelled" : "finished", elapsed, _portraits.total);
	}
	_portraits = {};
}

void RacePresets::StopPortraits()
{
	for (auto& copy : _copies)
		RemoveCopy(copy);
	FinishPortraits(true);
	WriteInFlight();
}

void RacePresets::WriteInFlight() const
{
	std::error_code ec;
	std::string     text;
	for (const auto& copy : _copies) {
		if (copy.step != Step::kIdle && !copy.rel.empty())
			text += copy.rel + "\n";
	}
	if (text.empty()) {
		fs::remove(InFlightPath(), ec);
		return;
	}
	fs::create_directories(ConfigDir(), ec);
	std::ofstream out(InFlightPath(), std::ios::binary | std::ios::trunc);
	out << text;
}

void RacePresets::ReadInFlight()
{
	// Several are made at once, so which one took the game down isn't known: each is skipped, and can be tried again by hand
	std::ifstream in(InFlightPath(), std::ios::binary);
	if (!in)
		return;
	std::string line;
	bool        any = false;
	while (std::getline(in, line)) {
		while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
			line.pop_back();
		if (!line.empty()) {
			_crashed.insert(Lower(line));
			logger::warn("Presets: portrait unfinished at last shutdown: {}; skipping until retried", line);
			any = true;
		}
	}
	in.close();
	std::error_code ec;
	fs::remove(InFlightPath(), ec);
	if (any)
		SaveFavourites();
}

void RacePresets::StartPortraits(bool a_remake)
{
	// One run at a time, as the copies are shared
	std::scoped_lock lock(_lock);
	if (_portraits.running)
		return;
	// Not one the game went down making, until it's tried again by hand, nor one that can't be read
	for (const auto& entry : _entries) {
		if (!entry.crashed && !entry.damaged && (a_remake || (!entry.hasPortrait && !entry.portraitFailed)))
			_portraits.queue.push_back(entry.rel);
	}
	if (_portraits.queue.empty())
		return;

	// Done from the end, so the list fills in from the top
	std::ranges::reverse(_portraits.queue);
	_portraits.total   = _portraits.queue.size();
	_portraits.startedAt = std::chrono::steady_clock::now();
	_portraits.running = true;
	KeepPortraitVersion();
}

// The portrait version's start written out the first time portraits are made on it, so a later start keeps those made since
void RacePresets::KeepPortraitVersion()
{
	if (!std::exchange(_portraitsRestamped, false))
		return;
	SaveFavourites();
}

void RacePresets::FinishCopy(Copy& a_copy, const char* a_failure)
{
	const bool made = !a_failure;
	if (auto* entry = Find(a_copy.rel)) {
		if (_openingScan.valid())
			_scanAsk = true;
		entry->portraitFailed = !made;
		if (made) {
			entry->hasPortrait = true;
			entry->image.Reset();
			entry->imageAsked = false;
		}
	}
	if (a_failure)
		logger::warn("Presets: couldn't make a portrait for {} ({})", a_copy.rel, a_failure);
	RemoveCopy(a_copy);
	WriteInFlight();
}

void RacePresets::StepPortraits()
{
	// Held throughout, as the window reads the progress
	std::scoped_lock lock(_lock);
	// A copy's head is built on the game's worker threads from models they share, so one is let go only while no head is being built
	if (!HeadBuilding())
		DeleteDone();

	// The clock moves by the frame, at most a little, so a pause in the game isn't counted against a copy
	const auto now = std::chrono::steady_clock::now();
	const double step = _clockAt != std::chrono::steady_clock::time_point{} ? (std::min)(std::chrono::duration<double>(now - _clockAt).count(), kClockStepMax) : 0.0;
	_clock += step;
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
		FinishPortraits(false);
}

// A copy being dressed, or its head being built till its own face is there. Once it is, its settling, texture wait and render overlap
// the next copy's, which is most of what makes a batch quick
bool RacePresets::HeadBuilding() const
{
	return std::ranges::any_of(_copies, [](const Copy& a_copy) { return a_copy.step == Step::kDress || (a_copy.step == Step::kBuild && !a_copy.settledFace); });
}

void RacePresets::StepCopy(Copy& a_copy)
{
	auto next = [&](Step a_step) {
		a_copy.step  = a_step;
		a_copy.since = _clock;
	};
	if (a_copy.step != Step::kIdle && _clock - a_copy.since > kStepMax) {
		FinishCopy(a_copy, a_copy.step == Step::kDress ? "dress timeout" : a_copy.step == Step::kBuild ? "head build timeout" : "render timeout");
		return;
	}

	switch (a_copy.step) {
	case Step::kIdle:
		{
			// The load request is still in _loadAsk when StepPortraits runs. Let active copies finish without starting another
			if (_portraits.queue.empty() || _loadAsk || _pendingLoad || _clock < _holdCopiesUntil)
				break;
			// One head at a time, as two built at once can share a head model one of them is still filling in
			if (HeadBuilding())
				break;
			a_copy.rel = _portraits.queue.back();
			_portraits.queue.pop_back();
			// Zero marks an idle slot, so skip it if the job counter wraps
			if (++_lastJob == 0)
				++_lastJob;
			const auto job  = _lastJob;
			a_copy.enableAt   = -1.0;
			a_copy.rebuilds   = 0;
			a_copy.erin       = false;
			a_copy.erinSkin   = -1;
			a_copy.skinSentAt = -1.0;
			a_copy.settledFace.reset();
			a_copy.dressed  = PackPortraitResult(job, PortraitResult::kWaiting);
			a_copy.drawn    = PackPortraitResult(job, PortraitResult::kWaiting);
			next(Step::kDress);
			WriteInFlight();

			// Its race and sex, should the list not have read it yet
			auto* entry = Find(a_copy.rel);
			if (entry && !entry->bodyRead && entry->races.empty() && entry->sex < 0)
				ReadBody(fs::path(kPresetsDir) / entry->rel, entry->races, entry->sex, nullptr, nullptr, &entry->brokenMorph);
			if (entry && !entry->brokenMorph.empty()) {
				entry->damaged = true;
				FinishCopy(a_copy, std::format("its head's morph file {} isn't a FaceGen morph", entry->brokenMorph).c_str());
				break;
			}
			if (!entry || !PlaceCopy(a_copy, *entry)) {
				FinishCopy(a_copy, entry ? "could not place copy" : "preset missing");
				break;
			}

			// The face only, as overlays, body morphs, and transforms aren't in a portrait, and each queues more work on the copy
			if (!LoadOnto(a_copy.ref->As<RE::Actor>(), a_copy.rel, a_copy.hair, kApplyFace, job))
				FinishCopy(a_copy, "could not start preset load");
			break;
		}
	case Step::kDress:
		{
			const auto dressed = ReadPortraitResult(a_copy.dressed.load());
			if (dressed == PortraitResult::kWaiting)
				break;
			if (dressed == PortraitResult::kFailed) {
				FinishCopy(a_copy, "preset load failed");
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
			// Wait for the face first. Its textures are checked below, up to kBuildMax
			auto*        face   = FaceOf(a_copy.ref.get());
			const double waited = _clock - a_copy.since;
			auto*        actor  = a_copy.ref->As<RE::Actor>();
			if (!face)
				break;

			// If the first build wears the player's head, disable the copy and let kDress enable it again after kRebuildGap.
			// Give each build up to kBuildMax to produce the copy's own head
			if (!HeadIsOwn(actor, face)) {
				if (waited < kBuildMax)
					break;
				// A replaced face may need rebuilding while another copy owns FaceGen.
				if (std::ranges::any_of(_copies, [&](const Copy& other) {
						return &other != &a_copy && (other.step == Step::kDress || (other.step == Step::kBuild && !other.settledFace));
					}) && a_copy.settledFace)
					break;
				if (++a_copy.rebuilds > kRebuildsMax) {
					FinishCopy(a_copy, "head did not match copy");
					break;
				}
				logger::info("Presets: {} came out with another head, building it again ({} of {})", a_copy.rel, a_copy.rebuilds, kRebuildsMax);
				a_copy.settledFace.reset();
				a_copy.ref->Disable();
				a_copy.enableAt = _clock + kRebuildGap;
				next(Step::kDress);
				break;
			}

			if (a_copy.settledFace.get() != face) {
				if (auto* anim = actor->GetFaceGenAnimationData()) {
					anim->ClearExpressionOverride();
					anim->Reset(0.0f, true, true, false, false);
					RE::BSSpinLockGuard guard{ anim->lock };
					for (auto* frame : { &anim->expressionKeyFrame, &anim->modifierKeyFrame, &anim->phenomeKeyFrame,
					         &anim->expression3, &anim->modifier1, &anim->modifier3, &anim->phoneme1, &anim->phoneme3 }) {
						if (frame->values && frame->count) {
							std::fill_n(frame->values, frame->count, 0.0f);
							frame->isUpdated = true;
						}
					}
				}
				a_copy.settledFace = RE::NiPointer<RE::NiAVObject>{ face };
				// The settling and texture waits below count from its own head, not from when it was enabled, as ErinRace's pass does
				a_copy.since       = _clock;
				// Its skin worked out once. Sent once too, as ErinRace laying it on can build the head again, which lands back here
				if (!a_copy.erin && ErinRaceCompat::IsPresent() && IsErinRace(actor)) {
					a_copy.erin = true;
					if (const auto* entry = Find(a_copy.rel))
						a_copy.erinSkin = ErinSkinFor(actor, fs::path(kPresetsDir) / entry->rel);
				}
				RE::NiUpdateData update{};
				a_copy.ref->Get3D()->Update(update);
				break;
			}

			// An Erin's skin, given once ErinRace has registered it, as it registers a copy with none
			if (a_copy.erinSkin >= 0 && a_copy.skinSentAt < 0.0 && waited >= kErinSkinAt) {
				if (SendErinSkin(actor, a_copy.erinSkin))
					a_copy.skinSentAt = _clock;
				else
					a_copy.erinSkin = -1;
				break;
			}

			// ErinRace finishes an Erin's head on its own a moment after the game builds it, its textures loaded or not. Other races
			// are drawn as soon as they're settled
			double settle = a_copy.erin ? kBuildMinErin : kBuildMin;
			if (a_copy.skinSentAt >= 0.0)
				settle = (std::max)(settle, a_copy.skinSentAt - a_copy.since + kErinSkinWait);
			if (waited < settle || (waited < (std::max)(kBuildMax, settle) && !TexturesReady(face)))
				break;
			const auto* entry = Find(a_copy.rel);
			if (!entry) {
				FinishCopy(a_copy, "preset missing");
				break;
			}

			// Its bones placed from its own pose, as out of sight nothing else updates it, and the face is posed by them
			RE::NiUpdateData update{};
			a_copy.ref->Get3D()->Update(update);

			const auto tint = TintFor(a_copy.ref->As<RE::Actor>(), ReadTints(fs::path(kPresetsDir) / entry->rel));

			FUCK::ModelRenderRequest request;
			request.model         = face;
			request.path          = entry->portrait.c_str();
			request.pixels        = kPortraitSize;
			request.supersample   = 3;     // finer edges on hair and brows
			request.frameFace     = true;  // one size, whatever hangs off the head
			request.faceTint      = tint.layers.data();
			request.faceTintCount = static_cast<std::uint32_t>(tint.layers.size());
			RE::NiPointer<RE::NiNode> pairedHead;
			FUCK::ModelRenderGeometrySource geometrySource;
			if (!entry->pairedHead.empty()) {
				// The resource stream starts under Data already.
				pairedHead = LoadPairedHead(entry->pairedHead.c_str() + sizeof("Data\\") - 1);
				if (pairedHead) {
					geometrySource         = { pairedHead.get(), "BSFaceGenNiNodeSkinned", "NPC Head [Head]" };
					request.geometrySource = &geometrySource;
				}
			}
			request.userdata      = reinterpret_cast<void*>(static_cast<std::uintptr_t>(a_copy.drawn.load() >> 32));
			request.callback      = [](const char*, bool a_ok, void* a_job) {
				RacePresets::GetSingleton()->OnDrawn(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(a_job)), a_ok);
			};
			if (!FUCK::RenderModel(request)) {
				FinishCopy(a_copy, "render request rejected");
				break;
			}
			next(Step::kDraw);
			break;
		}
	case Step::kDraw:
		if (const auto drawn = ReadPortraitResult(a_copy.drawn.load()); drawn != PortraitResult::kWaiting)
			FinishCopy(a_copy, drawn == PortraitResult::kMade ? nullptr : "render failed");
		break;
	}
}

// --- The window ---

void RacePresets::DrawWindow()
{
	if (FUCK::IsWindowAppearing()) {
		// The pad starts on the cards. Keyboard focus can still reach them through navigation or by submitting the search.
		_focusCardsOnOpen = FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad;
		if (!_focusCardsOnOpen && FUCK::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
			FUCK::SetNavCursorVisible(false);
		_showCardTips = false;
		_tipMouseAt   = FUCK::GetMousePos();
	}

	// Match the picker list's text size. Cards still fill the panel width.
	constexpr float scale = 0.9f;
	FUCK::PushScale(scale);
	const float line = FUCK::GetFrameHeightWithSpacing();

	// The pad drives the cards without RB held, LT and RT still stepping RaceMenu's tabs
	RaceWidget::KeepGamepadFocus();
	// Give the triggers a moment when the window opens, as the press that switched tabs can reach FUCK a frame later.
	// The release may never reach FUCK, so go by time
	{
		constexpr double kTabStepSettle = 0.15;
		const int        step           = FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad && !FUCK::IsInputDown(RACE::Keys::kGP_RB) ?
		                                  (FUCK::IsKeyPressed(ImGuiKey_GamepadR2, false) ? 1 : FUCK::IsKeyPressed(ImGuiKey_GamepadL2, false) ? -1 : 0) :
		                                  0;
		std::scoped_lock lock(_lock);
		if (_tabStepsFrom < 0.0)
			_tabStepsFrom = FUCK::GetTime() + kTabStepSettle;
		else if (step != 0 && FUCK::GetTime() >= _tabStepsFrom && !IsSettling())  // RaceMenu has them itself till then
			_tabStepAsk = step;
	}

	// Leave room for the checkbox even when the selected preset has no paired head.
	bool hasPairedHead = false;
	{
		std::scoped_lock lock(_lock);
		const auto* selected = Find(_selected);
		hasPairedHead = selected && !selected->pairedHead.empty();
	}
	const float textHeight  = FUCK::GetTextLineHeight();
	const float widgetScale = textHeight / 30.0f;
	const float rowHeight   = std::max({ FUCK::GetFrameHeight(), textHeight + 14.0f * widgetScale, std::round(36.0f * widgetScale) });
	FUCK::Dummy(ImVec2(0.0f, 16.0f * widgetScale));
	const ImVec2 row   = FUCK::GetCursorScreenPos();
	const float  right = row.x + FUCK::GetContentRegionAvail().x;
	FUCK::BeginGroup();
	FUCK::Dummy(ImVec2(0.0f, rowHeight));
	FUCK::SameLine(0.0f, 0.0f);
	FUCK::PushFontScaled(FUCK::GetFont(FUCK::Font::kLarge), scale);
	const float titleY = std::floor(std::max(0.0f, rowHeight - FUCK::GetTextLineHeight()) * 0.5f);
	FUCK::SetCursorScreenPos(ImVec2(row.x, row.y + titleY));
	FUCK::PushStyleColor(ImGuiCol_Text, FUCK::GetThemeColor(FUCK::ThemeColor::kHeaderText));
	FUCK::TextUnformatted("$RACE_PresetsTitle"_T);
	FUCK::PopStyleColor();
	FUCK::PopFont();
	if (hasPairedHead) {
		const char* label = "$RACE_PresetPairHead"_T;
		const float left  = FUCK::GetItemRectMax().x + FUCK::GetStyleVarVec(ImGuiStyleVar_ItemSpacing).x;

		// Reserve the label's width, the gap, and the themed checkbox's default icon width before drawing the row.
		FUCK::PushFont(FUCK::GetFont(FUCK::Font::kLight), textHeight);
		const float labelWidth = FUCK::CalcTextSize(label).x;
		FUCK::PopFont();
		const float gap   = std::max(8.0f * widgetScale, FUCK::GetStyleVarVec(ImGuiStyleVar_ItemInnerSpacing).x);
		const float width = labelWidth + gap + std::round(36.0f * widgetScale);
		const float x     = std::max(std::ceil(left), std::floor(right) - std::ceil(width));
		FUCK::SameLine();
		FUCK::SetCursorScreenPos(ImVec2(x, row.y));
		if (FUCK::Checkbox(label, &Prefs().pairPresetHead, false, true))
			RaceSettings::GetSingleton()->Save();
		if (FUCK::IsItemHovered())
			FUCK::SetTooltip("$RACE_PresetPairHeadTip"_T);
	}
	FUCK::EndGroup();
	FUCK::Separator();

	const bool focusSearch = !IsSettling() && !RacePartPicker::GetSingleton()->IsOpen() &&
	                         RaceWidget::CanFocusSearch() && FUCK::IsKeyPressed(PanelKeys::kSearchEvent, false);
	const bool focusCards = DrawSearchRow(focusSearch);
	if (focusSearch || _searchActive || FUCK::GetInputDevice() != FUCK::InputDevice::kGamepad)
		_focusCardsOnOpen = false;
	FUCK::BeginDisabled(focusSearch);

	// The cards take what the footer leaves, as it measured last frame
	if (_footerHeight <= 0.0f)
		_footerHeight = line * 7.0f;
	if (DrawCards(std::max(line * 3.0f, FUCK::GetContentRegionAvail().y - _footerHeight), focusCards || _focusCardsOnOpen))
		_focusCardsOnOpen = false;

	const float top = FUCK::GetCursorScreenPos().y;
	DrawFooter();
	_footerHeight = FUCK::GetCursorScreenPos().y - top;
	FUCK::EndDisabled();
	FUCK::PopScale();
}

bool RacePresets::DrawSearchRow(bool a_focusSearch)
{
	std::scoped_lock lock(_lock);

	// Favourites on the left, the search, then filter and sort behind a button at the right edge, lit while it narrows the list
	const float  spacing     = FUCK::GetStyleVarVec(ImGuiStyleVar_ItemSpacing).x;
	const float  right       = FUCK::GetCursorScreenPos().x + FUCK::GetContentRegionAvail().x;
	const ImVec2 filterLabel = FUCK::CalcTextSize(ICON_FA_FILTER);
	const float  estimate    = filterLabel.x + FUCK::GetStyleVarVec(ImGuiStyleVar_FramePadding).x * 2.0f;
	const float  filterW     = _filterButtonWidth > 0.0f ? _filterButtonWidth : estimate;
	FUCK::BeginDisabled(a_focusSearch);
	(void)FUCK::Checkbox("$RACE_PresetFavourites"_T, &_favouritesOnly, false, true);
	FUCK::EndDisabled();

	// The field uses the ImGui frame height, while the checkbox and button can be taller.
	const float centreY      = (FUCK::GetItemRectMin().y + FUCK::GetItemRectMax().y) * 0.5f;
	const float widgetScale  = FUCK::GetTextLineHeight() / 30.0f;
	const ImVec2 fieldPad{ FUCK::GetStyleVarVec(ImGuiStyleVar_FramePadding).x, 7.0f * widgetScale };
	FUCK::PushStyleVar(ImGuiStyleVar_FramePadding, fieldPad);
	const float filterHeight = FUCK::GetFrameHeight();
	FUCK::SameLine();
	const float searchX      = FUCK::GetCursorScreenPos().x;
	const float filterX      = std::max(searchX + spacing + 1.0f, right - filterW);
	const float searchW      = filterX - searchX - spacing;
	FUCK::SetCursorScreenPos(ImVec2(searchX, std::floor(centreY - filterHeight * 0.5f)));
	bool        searchActive = false;
	const bool  submitted    = RaceWidget::SearchBox("##RACE_PresetSearch", &_search, searchW, "$RACE_PresetSearchTip"_T,
		ImGuiInputTextFlags_EnterReturnsTrue, &searchActive, a_focusSearch);
	_searchActive = !_hosted && searchActive;
	FUCK::SameLine();
	FUCK::SetCursorScreenPos(ImVec2(filterX, std::floor(centreY - filterHeight * 0.5f)));
	FUCK::BeginDisabled(a_focusSearch);
	const bool filtering = _filterSex >= 0 || !_filterRaces.empty();
	const bool filterPressed = FUCK::Button(ICON_FA_FILTER, filtering);
	if (!a_focusSearch && FUCK::IsItemFocused() && PanelKeys::HasPanelPadFocus() && FUCK::IsKeyPressed(PanelKeys::kContextEvent, false))
		FUCK::OpenPopup("##RACE_PresetFilterMenu");
	else if (filterPressed)
		FUCK::OpenPopup("##RACE_PresetFilter");
	const ImVec2 filterMin = FUCK::GetItemRectMin();
	FUCK::PopStyleVar();
	_filterButtonWidth    = FUCK::GetItemRectMax().x - filterMin.x;
	if (FUCK::IsItemHovered())
		FUCK::SetTooltip("$RACE_PresetFilterTip"_T);

	// A right-click on it clears the filter
	if (FUCK::BeginPopupContextItem("##RACE_PresetFilterMenu")) {
		FUCK::BeginDisabled(!filtering);
		if (FUCK::Selectable("$RACE_PresetFilterClear"_T)) {
			_filterSex = -1;
			_filterRaces.clear();
		}
		FUCK::EndDisabled();
		FUCK::EndPopup();
	}
	FUCK::EndDisabled();
	DrawFilter(filterMin.y);
	return submitted;
}

void RacePresets::DrawHosted(float a_height, HostPick a_select, HostPick a_load, const char* a_selected)
{
	const float line = FUCK::GetFrameHeightWithSpacing();

	_hosted = true;

	// Read again as the host opens it, as RaceMenu's movie update isn't there to ask, then the duplicates and deletes asked for
	const double now  = FUCK::GetTime();
	bool         scan = now - _hostDrawnAt > 1.0;
	if (scan) {
		_showCardTips = false;
		_tipMouseAt   = FUCK::GetMousePos();
	}
	_hostDrawnAt = now;
	std::optional<std::string> duplicate, remove;
	{
		std::scoped_lock lock(_lock);
		scan      = std::exchange(_scanAsk, false) || scan;
		duplicate = std::exchange(_duplicateAsk, std::nullopt);
		remove    = std::exchange(_deleteAsk, std::nullopt);
		_loadAsk.reset();
		_selected = a_selected && *a_selected ? std::string(a_selected) + ".jslot" : std::string();
	}
	// The copy isn't chosen, as the host has the pick
	if (duplicate) {
		RunDuplicate(*duplicate, false);
		scan = true;
	}
	if (remove) {
		RunDelete(*remove);
		scan = true;
	}
	if (scan)
		Scan();

	// The player as the cards are matched to them: their sex, and Khajiit, Argonian or the rest
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* npc    = player ? player->GetActorBase() : nullptr;
		_hostSex     = npc ? (npc->IsFemale() ? 1 : 0) : -1;
		_hostKind    = player ? KindOf(player->GetRace()) : Kind::kOther;
	}

	// Each preset's race and sex from its file, as many as a few milliseconds a frame allow, as a card waits on its own to be matched to
	// the player, and RaceMenu's reader isn't there
	{
		std::scoped_lock lock(_lock);
		const auto until = std::chrono::steady_clock::now() + kHostReadFor;
		for (auto& entry : _entries) {
			if (std::chrono::steady_clock::now() >= until)
				break;
			if (entry.bodyRead)
				continue;
			entry.damaged  = !ReadBody(fs::path(kPresetsDir) / entry.rel, entry.races, entry.sex, &entry.mods, &entry.missingMods, &entry.brokenMorph, &entry.parts) ||
			                 !entry.brokenMorph.empty();
			entry.bodyRead = true;
		}
	}

	FUCK::PushID("##RACE_PresetsHosted");
	FUCK::BeginChild("##RACE_PresetsHostedBox", ImVec2(0.0f, a_height), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
	const bool focusSearch = FUCK::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) &&
	                         RaceWidget::CanFocusSearch() && FUCK::IsKeyPressed(PanelKeys::kSearchEvent, false);
	const bool focusCards = DrawSearchRow(focusSearch);
	FUCK::BeginDisabled(focusSearch);
	if (_footerHeight <= 0.0f)
		_footerHeight = line * 3.0f;
	_hostPicked.reset();
	_hostLoads = false;
	DrawCards(std::max(line * 3.0f, FUCK::GetContentRegionAvail().y - _footerHeight), focusCards);
	const float top = FUCK::GetCursorScreenPos().y;
	DrawFooter();
	_footerHeight = FUCK::GetCursorScreenPos().y - top;
	if (_hostPicked) {
		if (a_select)
			a_select(_hostPicked->c_str());
		if (_hostLoads && a_load)
			a_load(_hostPicked->c_str());
	}
	FUCK::EndDisabled();
	FUCK::EndChild();
	FUCK::PopID();

	_hosted = false;
}

void RacePresets::DrawFilter(float a_top)
{
	// Just outside the panel's right edge, level with the button, so it covers none of the cards
	const float panelRight = FUCK::GetWindowPos().x + FUCK::GetWindowSize().x;
	FUCK::SetNextWindowPos(ImVec2(panelRight + FUCK::GetStyleVarVec(ImGuiStyleVar_ItemSpacing).x, a_top));

	// Smaller than the panel, sized to what's in it from the first frame, with room round the edges
	const float scale = 0.8f;
	FUCK::PushScale(scale);
	const ImVec2 pad = FUCK::GetStyleVarVec(ImGuiStyleVar_WindowPadding);
	FUCK::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad.x * 2.0f, pad.y * 2.0f));
	const bool open = FUCK::BeginPopup("##RACE_PresetFilter", FUCK::WindowFlags::kAutoResize);
	FUCK::PopStyleVar();
	if (!open) {
		FUCK::PopScale();
		return;
	}

	const float spacing = FUCK::GetStyleVarVec(ImGuiStyleVar_ItemSpacing).x;
	const auto  widest  = [](std::initializer_list<const char*> a_labels) {
		float width = 0.0f;
		for (const char* label : a_labels)
			width = std::max(width, FUCK::CalcTextSize(label).x);
		return width;
	};

	// Sort by and sex side by side, each a column of choices
	constexpr std::pair<int, const char*> kSorts[] = { { kSortName, "$RACE_PresetSortName" }, { kSortRace, "$RACE_PresetSortRace" }, { kSortSex, "$RACE_PresetSortSex" } };
	constexpr std::pair<int, const char*> kSexes[] = { { -1, "$RACE_PresetEither" }, { 0, "$RACE_PresetSexMale" }, { 1, "$RACE_PresetSexFemale" } };
	const float sortW = widest({ "$RACE_PresetSortBy"_T, "$RACE_PresetSortName"_T, "$RACE_PresetSortRace"_T, "$RACE_PresetSortSex"_T }) + spacing * 2.0f;
	const float sexW  = widest({ "$RACE_PresetSex"_T, "$RACE_PresetEither"_T, "$RACE_PresetSexMale"_T, "$RACE_PresetSexFemale"_T }) + spacing * 2.0f;

	bool saveView = false;
	FUCK::BeginGroup();
	FUCK::TextDisabled("%s", "$RACE_PresetSortBy"_T);
	for (const auto& [sort, label] : kSorts) {
		if (FUCK::Selectable(FUCK::Translate(label), _sort == sort, ImGuiSelectableFlags_NoAutoClosePopups, ImVec2(sortW, 0.0f))) {
			_sort    = sort;
			saveView = true;
		}
	}
	FUCK::EndGroup();
	// A host shows the player's sex only, so there's no choosing it
	if (!_hosted) {
		FUCK::SameLine(0.0f, spacing * 3.0f);
		FUCK::BeginGroup();
		FUCK::TextDisabled("%s", "$RACE_PresetSex"_T);
		for (const auto& [sex, label] : kSexes) {
			if (FUCK::Selectable(FUCK::Translate(label), _filterSex == sex, ImGuiSelectableFlags_NoAutoClosePopups, ImVec2(sexW, 0.0f)))
				_filterSex = sex;
		}
		FUCK::EndGroup();
	}

	// The races the presets are likeliest for, once each by name, as a race and its vampire share one, in two columns
	std::vector<std::pair<std::string, std::vector<RE::TESRace*>>> races;
	for (const auto& entry : _entries) {
		if (_hosted && !SuitsHost(entry))
			continue;
		for (auto* race : entry.races | std::views::take(1)) {
			const char* name = race ? race->GetFullName() : nullptr;
			if (!name || !*name)
				continue;
			auto it = std::ranges::find_if(races, [&](const auto& a_race) { return _stricmp(a_race.first.c_str(), name) == 0; });
			if (it == races.end())
				races.push_back({ name, { race } });
			else if (std::ranges::find(it->second, race) == it->second.end())
				it->second.push_back(race);
		}
	}
	std::ranges::sort(races, [](const auto& a, const auto& b) { return _stricmp(a.first.c_str(), b.first.c_str()) < 0; });
	if (!races.empty()) {
		FUCK::Separator();
		FUCK::TextDisabled("%s", "$RACE_PresetRaces"_T);
		float nameW = 0.0f;
		for (const auto& race : races)
			nameW = std::max(nameW, FUCK::CalcTextSize(race.first.c_str()).x);
		const float columnW = nameW + FUCK::GetFrameHeight() + spacing * 3.0f;
		const float startX  = FUCK::GetCursorScreenPos().x;
		for (std::size_t i = 0; i < races.size(); ++i) {
			auto& [name, members] = races[i];
			bool  on              = std::ranges::any_of(members, [&](RE::TESRace* a_race) { return _filterRaces.contains(a_race); });
			if (i % 2 == 1) {
				FUCK::SameLine();
				FUCK::SetCursorScreenPos(ImVec2(startX + columnW, FUCK::GetCursorScreenPos().y));
			}
			FUCK::PushID(name.c_str());
			if (FUCK::Checkbox(name.c_str(), &on, false, false)) {
				for (auto* race : members) {
					if (on)
						_filterRaces.insert(race);
					else
						_filterRaces.erase(race);
				}
			}
			FUCK::PopID();
		}
	}

	FUCK::Separator();
	FUCK::BeginDisabled(_filterSex < 0 && _filterRaces.empty());
	if (FUCK::Button("$RACE_PresetFilterClear"_T)) {
		_filterSex = -1;
		_filterRaces.clear();
	}
	FUCK::EndDisabled();

	if (saveView)
		SaveFavourites();
	FUCK::EndPopup();
	FUCK::PopScale();
}

bool RacePresets::DrawCards(float a_height, bool a_focus)
{
	std::scoped_lock lock(_lock);

	if (_entries.empty()) {
		FUCK::BeginChild("##RACE_PresetCards", ImVec2(0.0f, a_height));
		if (_hosted || !_openingScan.valid())
			FUCK::TextDisabledWrapped("$RACE_PresetNone"_T);
		FUCK::EndChild();
		return false;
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

	// In a plain box of its own, as the part picker's list is, which trims the outer half of the list's border, so the list lines up
	// with the search field and the footer
	FUCK::BeginChild("##RACE_PresetCardsBox", ImVec2(0.0f, a_height), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
	FUCK::BeginStickyList("##RACE_PresetCards", ImVec2(0.0f, 0.0f));
	const bool gridFocused = FUCK::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
	const bool gridKeys    = gridFocused && !FUCK::IsAnyItemActive() &&
	                         !FUCK::IsPopupOpen(nullptr, FUCK::PopupFlags::kAnyPopup);
	if (gridKeys && FUCK::IsKeyPressed(ImGuiKey_Backspace, false))
		_focusCardSize = true;
	if (!_showCardTips) {
		const ImVec2 mouse = FUCK::GetMousePos();
		if (mouse.x != _tipMouseAt.x || mouse.y != _tipMouseAt.y)
			_showCardTips = true;
		else if (gridKeys && !a_focus) {
			for (const auto key : { ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_LeftArrow, ImGuiKey_RightArrow,
			         ImGuiKey_W, ImGuiKey_A, ImGuiKey_S, ImGuiKey_D, ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadDpadDown,
			         ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickUp, ImGuiKey_GamepadLStickDown,
			         ImGuiKey_GamepadLStickLeft, ImGuiKey_GamepadLStickRight }) {
				if (FUCK::IsKeyPressed(key, false)) {
					_showCardTips = true;
					break;
				}
			}
		}
	}
	if (a_focus) {
		FUCK::SetWindowFocus();
		FUCK::SetNavCursorVisible(true);
	}
	// The Enter that submits the search focuses the cards. A later Enter or E loads a card
	const bool keyboardAccept = gridKeys && !a_focus && (_hosted || !IsSettling()) && FUCK::GetInputDevice() == FUCK::InputDevice::kMouseKeyboard &&
		FUCK::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !FUCK::IsAnyItemActive() &&
		!FUCK::IsPopupOpen(nullptr, FUCK::PopupFlags::kAnyPopup) &&
		!FUCK::IsModifierPressed(FUCK::Modifier::kCtrl) && !FUCK::IsModifierPressed(FUCK::Modifier::kAlt) &&
		(FUCK::IsKeyPressed(PanelKeys::kAccept.keyboardEvent, false) || FUCK::IsKeyPressed(ImGuiKey_Enter, false) ||
		 FUCK::IsKeyPressed(ImGuiKey_KeypadEnter, false));
	const Entry* acceptCard  = nullptr;
	const Entry* focusedCard = nullptr;
	bool         focusCard   = a_focus;
	bool         openMenu    = false;
	const bool   padMenu     = (_hosted || !IsSettling()) && PanelKeys::HasPanelPadFocus() &&
	                           !FUCK::IsAnyItemActive() && FUCK::IsKeyPressed(PanelKeys::kContextEvent, false);
	if (folders.empty())
		FUCK::TextDisabledWrapped("$RACE_PresetNoMatch"_T);

	// The least width that fits the number of cards a row asked for, as CardGrid measures the row, so it lays out that many
	const auto sideFor = [&] {
		const float  spacing  = FUCK::GetStyleVarVec(ImGuiStyleVar_ItemSpacing).x;
		const float  avail    = FUCK::GetContentRegionAvail().x;
		const float  reserved = FUCK::GetWindowPos().x + FUCK::GetWindowSize().x - FUCK::GetCursorScreenPos().x - FUCK::GetStyleVarVec(ImGuiStyleVar_WindowPadding).x -
		                     FUCK::GetStyleVar(ImGuiStyleVar_ScrollbarSize);
		const float width = reserved > 0.0f && reserved < avail ? reserved : avail;
		return std::max(FUCK::Scale(24.0f), (width + spacing) / static_cast<float>(_cardColumns) - spacing - 0.5f);
	};

	// Each folder's cards in the order asked for, by name within it
	const auto byName = [](const Entry* a, const Entry* b) { return _stricmp(a->name.c_str(), b->name.c_str()) < 0; };
	const auto raceOf = [](const Entry* a) -> const char* {
		const char* name = !a->races.empty() && a->races.front() ? a->races.front()->GetFullName() : nullptr;
		return name && *name ? name : nullptr;
	};
	for (auto& [folder, cards] : folders) {
		if (_sort == kSortRace) {
			std::ranges::stable_sort(cards, [&](const Entry* a, const Entry* b) {
				const char* ra = raceOf(a);
				const char* rb = raceOf(b);
				if (!ra != !rb)
					return ra != nullptr;  // unknown last
				if (ra && rb)
					if (const int c = _stricmp(ra, rb); c != 0)
						return c < 0;
				return byName(a, b);
			});
		} else if (_sort == kSortSex) {
			std::ranges::stable_sort(cards, [&](const Entry* a, const Entry* b) {
				const int sa = a->sex < 0 ? 2 : a->sex;
				const int sb = b->sex < 0 ? 2 : b->sex;
				return sa != sb ? sa < sb : byName(a, b);
			});
		}
	}
	for (auto& [folder, cards] : folders) {
		const std::string header = (folder.empty() ? std::string("$RACE_PresetTopFolder"_T) : folder) + "###" + folder;
		if (focusCard && &cards == &folders.front().second)
			FUCK::SetNextItemOpen(true);
		if (!FUCK::StickyHeader(header.c_str(), nullptr, static_cast<int>(cards.size()), ImGuiTreeNodeFlags_DefaultOpen))
			continue;

		const auto gap = FUCK::GetStyleVarVec(ImGuiStyleVar_ItemSpacing);
		FUCK::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap.x, std::max(gap.x, gap.y)));
		FUCK::CardGrid(cards.size(), sideFor(), 1.0f, true, [&](std::size_t a_index, float a_side) {
			auto& entry = *cards[a_index];

			// Asked for as it comes into view, and kept until RaceMenu closes
			if (entry.hasPortrait && !entry.imageAsked) {
				FUCK::ImageRequest request;
				request.path     = entry.portrait.c_str();
				entry.image      = FUCK::Image::Request(request);
				entry.imageAsked = true;
			}

			const bool        capturing = std::ranges::any_of(_copies, [&](const Copy& a_copy) { return a_copy.step != Step::kIdle && a_copy.rel == entry.rel; });
			const std::string id        = "##" + entry.rel;

			FUCK::CardDesc desc;
			desc.id             = id.c_str();
			desc.name           = entry.name.c_str();
			desc.image          = entry.hasPortrait ? entry.image.operator void*() : nullptr;
			desc.state          = capturing ? FUCK::ImageState::kLoading : FUCK::ImageState::kNone;
			desc.glyph          = entry.hasPortrait ? nullptr : ICON_FA_USER;
			desc.side           = a_side;
			desc.selected       = entry.rel == _selected;
			desc.showStar       = true;
			desc.favourite      = _favourites.contains(Lower(entry.rel));
			desc.tooltipPicture = _showCardTips ? std::round(kPortraitShown * FUCK::GetResolutionScale()) : 0.0f;  // shown large over its tooltip

			const auto r       = FUCK::Card(desc);
			const bool focused = FUCK::IsItemFocused();
			if (focusCard) {
				FUCK::SetKeyboardFocusHere(-1);
				focusCard   = false;
				focusedCard = &entry;
			} else if (focused) {
				focusedCard = &entry;
			}
			if (keyboardAccept && (focused || (!acceptCard && entry.rel == _selected)))
				acceptCard = &entry;
			const bool mouseMenu = r.hovered && FUCK::IsMouseClicked(ImGuiMouseButton_Right);
			if (mouseMenu || (focused && padMenu)) {
				// Its menu, opened below, outside the card's own ID
				_menuFor   = entry.rel;
				_menuMouse = mouseMenu ? std::optional{ FUCK::GetMousePos() } : std::nullopt;
				_selected  = entry.rel;
				openMenu   = true;
			} else if (r.favouriteAsked) {
				ToggleFavourite(entry.rel);
			} else if (r.clicked && !keyboardAccept && !a_focus) {
				// The pad's A loads it, as does a second mouse click on the chosen card
				constexpr double  kDoubleClick = 0.35;
				const double      now          = FUCK::GetTime();
				const bool        pad          = FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad;
				const bool        load         = (pad || (entry.rel == _selected && now - _lastClickAt <= kDoubleClick)) && !entry.damaged;
				const std::string stem         = fs::path(entry.rel).replace_extension().string();
				if (_hosted) {
					// Told to the host once the cards are drawn and the lock is let go, as what it does with them is its own
					_hostPicked = stem;
					_hostLoads  = load;
				} else if (load) {
					_loadAsk = entry.rel;
				}
				_selected    = entry.rel;
				_lastClickAt = now;
			}

			// A preset needing plugins that aren't loaded is marked, as it won't load as it was made, and one that can't be read at all
			// more strongly
			if (entry.damaged || !entry.missingMods.empty()) {
				const float  radius = std::max(3.0f, a_side * 0.05f);
				const ImVec2 centre(r.pictureMax.x - radius * 2.0f, r.pictureMin.y + radius * 2.0f);
				FUCK::DrawCircleFilled(centre, radius + 1.0f, ImVec4(0.0f, 0.0f, 0.0f, 0.6f));
				FUCK::DrawCircleFilled(centre, radius, entry.damaged ? ImVec4(0.9f, 0.25f, 0.2f, 1.0f) : ImVec4(0.95f, 0.55f, 0.15f, 1.0f));
			}

			if (_showCardTips && r.hovered && !mouseMenu) {
				// Its path without the extension, as every preset here is a .jslot
				std::string tip = fs::path(entry.rel).replace_extension().string();
				if (!entry.brokenMorph.empty())
					tip += std::format("\n{}\n{}", "$RACE_PresetBrokenMorph"_T, entry.brokenMorph);
				else if (entry.damaged)
					tip += std::format("\n{}", "$RACE_PresetDamaged"_T);
				if (entry.crashed)
					tip += std::format("\n{}", "$RACE_PresetPortraitCrashed"_T);
				if (!entry.races.empty() || entry.sex >= 0) {
					tip += "\n";
					auto*       race = entry.races.empty() ? nullptr : entry.races.front();
					const char* name = race ? race->GetFullName() : nullptr;
					if (name)
						tip += std::format("{} ", name);
					if (entry.sex >= 0)
						tip += entry.sex == 1 ? "$RACE_PresetFemale"_T : "$RACE_PresetMale"_T;
				}
				if (!entry.read && !_hosted)
					_countsAsk = entry.rel;
				if (FUCK::BeginTooltip()) {
					FUCK::TextUnformatted(tip.c_str());

					const float  height = FUCK::GetTextLineHeight();
					const ImVec2 gap    = FUCK::GetStyleVarVec(ImGuiStyleVar_ItemSpacing);
					FUCK::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap.x, gap.y * 0.5f));
					FUCK::PushFont(nullptr, height * 0.8f);
					if (entry.read && entry.bodyRead)
						FUCK::Text("%zu %s, %d %s, %d %s", entry.mods.size(), "$RACE_PresetPlugins"_T, entry.headParts, "$RACE_PresetParts"_T, entry.sliders, "$RACE_PresetSliders"_T);
					if (!entry.pairedHead.empty())
						FUCK::TextColored(kNoteGood, "%s %s", "$RACE_PresetPairedHead"_T, fs::path(entry.pairedHead).filename().string().c_str());
					FUCK::PopFont();

					FUCK::PushFont(nullptr, height * 0.7f);
					for (const auto& [name, loaded] : entry.parts)
						FUCK::TextColored(loaded ? kNoteGood : kNoteBad, "%s", name.c_str());
					FUCK::PopFont();
					FUCK::PopStyleVar();
					FUCK::EndTooltip();
				}
			}
		});
		FUCK::PopStyleVar();
	}
	if (focusCard && !folders.empty())
		FUCK::SetScrollY(0.0f);
	if (acceptCard && !acceptCard->damaged) {
		ApplyCard(*acceptCard);
	} else if (focusedCard && focusedCard->rel != _focusedCard && !openMenu && !_hostPicked &&
		!FUCK::IsMouseDown(ImGuiMouseButton_Left) && !FUCK::IsMouseDown(ImGuiMouseButton_Right) &&
		!FUCK::IsPopupOpen(nullptr, FUCK::PopupFlags::kAnyPopup)) {
		_selected    = focusedCard->rel;
		_lastClickAt = -1.0;
		if (_hosted)
			_hostPicked = fs::path(focusedCard->rel).replace_extension().string();
	}
	_focusedCard = focusedCard ? focusedCard->rel : std::string{};

	// The card menu handles rename, duplicate and Recycle Bin actions
	constexpr const char* kCardMenu = "##RACE_PresetMenu";
	if (openMenu)
		FUCK::OpenPopup(kCardMenu);
	if (_menuMouse && FUCK::IsPopupOpen(kCardMenu)) {
		// Leave room for Skyrim's cursor and let the menu grow toward the middle of the screen. Keep the click point
		// through the popup's first layout, when ImGui measures its size.
		const ImVec2 mouse   = *_menuMouse;
		const ImVec2 display = FUCK::GetDisplaySize();
		const float  gap     = std::max(24.0f, 24.0f * FUCK::GetResolutionScale());
		const bool   left    = mouse.x > display.x * 0.5f;
		const bool   above   = mouse.y > display.y * 0.5f;
		FUCK::SetNextWindowPos(ImVec2(mouse.x + (left ? -gap : gap), mouse.y + (above ? -gap : gap)),
			ImGuiCond_Always, ImVec2(left ? 1.0f : 0.0f, above ? 1.0f : 0.0f));
	}
	if (FUCK::BeginPopup(kCardMenu)) {
		const auto* entry = Find(_menuFor);
		if (!_hosted && FUCK::Selectable("$RACE_PresetRename"_T)) {
			// Its name in the save field, which renames it until it's emptied
			_renameFrom     = _menuFor;
			_saveName       = fs::path(_menuFor).replace_extension().string();
			_focusSaveField = true;
		}
		if (FUCK::Selectable("$RACE_PresetDuplicate"_T))
			_duplicateAsk = _menuFor;
		if (!_hosted && entry && !entry->damaged && FUCK::Selectable("$RACE_PresetPortraitRetry"_T))
			_retryAsk = _menuFor;
		if (FUCK::Selectable("$RACE_PresetDelete"_T))
			_deleteAsk = _menuFor;
		if (FUCK::IsItemHovered())
			FUCK::SetTooltip("$RACE_PresetDeleteTip"_T);
		FUCK::EndPopup();
	}

	FUCK::EndStickyList();
	FUCK::EndChild();
	return a_focus && !focusCard;
}

void RacePresets::ApplyCard(const Entry& a_entry)
{
	_selected = a_entry.rel;
	if (_hosted) {
		_hostPicked = fs::path(a_entry.rel).replace_extension().string();
		_hostLoads  = true;
	} else {
		_loadAsk = a_entry.rel;
	}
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

	const ImVec2 pad     = FUCK::GetStyleVarVec(ImGuiStyleVar_FramePadding);
	const float  spacing = FUCK::GetStyleVarVec(ImGuiStyleVar_ItemSpacing).x;
	const auto   buttonW = [&](const char* a_label) { return FUCK::CalcTextSize(a_label).x + pad.x * 2.0f; };
	const float  lineX   = FUCK::GetCursorScreenPos().x;
	const float  lineW   = FUCK::GetContentRegionAvail().x;

	// Text cut short with an ellipsis to fit, a whole UTF-8 character at a time
	const auto Fit = [](std::string a_text, float a_room) {
		if (FUCK::CalcTextSize(a_text.c_str()).x <= a_room)
			return a_text;
		if (FUCK::CalcTextSize("...").x > a_room)
			return std::string{};
		while (!a_text.empty() && FUCK::CalcTextSize((a_text + "...").c_str()).x > a_room) {
			while (!a_text.empty() && (static_cast<unsigned char>(a_text.back()) & 0xC0) == 0x80)
				a_text.pop_back();
			if (!a_text.empty())
				a_text.pop_back();
		}
		return a_text + "...";
	};

	// How many cards a row on the left, then the field to save the look as a preset, its button at the right edge
	const float stepperW = std::floor(lineW * 0.36f);
	{
		std::vector<std::string> sizes;
		for (int columns = 3; columns <= 7; ++columns)
			sizes.push_back(std::format("{} {}", columns, "$RACE_PresetPerRow"_T));
		int at = _cardColumns - 3;
		if (std::exchange(_focusCardSize, false)) {
			FUCK::SetWindowFocus();
			FUCK::SetKeyboardFocusHere();
			FUCK::SetNavCursorVisible(true);
		}
		FUCK::SetNextItemWidth(stepperW);
		if (FUCK::EnumStepper("##RACE_PresetCardSize", &at, sizes, false)) {
			_cardColumns = std::clamp(at + 3, 3, 7);
			SaveFavourites();
		}
		if (FUCK::IsItemHovered())
			FUCK::SetTooltip("$RACE_PresetCardSize"_T);
	}

	const bool padInput  = FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad;
	const auto drawApply = [&] {
		const bool canApply = selected && !selected->damaged && Matches(*selected) && (_hosted || !IsSettling());
		FUCK::BeginDisabled(!canApply);
		if (PanelKeys::DrawShortcutButton("$RACE_PresetApply"_T, PanelKeys::kAccept) && canApply)
			ApplyCard(*selected);
		FUCK::EndDisabled();
	};

	// In the hosted panel, the folder is beside the card size and Apply delegates to the host.
	if (_hosted) {
		FUCK::SameLine();
		FUCK::AlignTextToFramePadding();
		// What became of a duplicate or delete for a few seconds, as there's no save field to show it in
		const float room = std::max(0.0f, lineX + lineW - FUCK::GetCursorScreenPos().x);
		if (!_saveNote.empty() && FUCK::GetTime() - _saveNoteAt <= kNoteSeconds) {
			if (_saveNoteBad)
				FUCK::TextColored(kNoteBad, "%s", Fit(_saveNote, room).c_str());
			else
				FUCK::TextDisabled("%s", Fit(_saveNote, room).c_str());
		} else if (selected) {
			FUCK::TextDisabled("%s", Fit(selected->folder.empty() ? std::string("$RACE_PresetTopFolder"_T) : selected->folder, room).c_str());
		} else {
			FUCK::TextUnformatted(" ");
		}
		drawApply();
		if (std::ranges::none_of(_entries, &Entry::hasPortrait))
			FUCK::TextDisabledWrapped("$RACE_PresetPortraitsInRaceMenu"_T);
		return;
	}
	FUCK::SameLine();

	// Saves the look as it is, into a folder when the name has one. What became of the last save shows in the empty field for a few
	// seconds, so nothing beneath comes and goes. While a preset's being renamed, its name's in the field and the button renames it,
	// until the field's emptied
	if (_renameFrom && (_saveName.empty() || !Find(*_renameFrom)))
		_renameFrom.reset();
	if (_saveDefault.empty())
		_saveDefault = DefaultPresetName();
	const char* saveLabel = _renameFrom ? "$RACE_PresetRenameButton"_T : "$RACE_PresetSave"_T;
	const float saveW     = buttonW(saveLabel) + spacing;
	const float saveTop   = std::floor(FUCK::GetCursorScreenPos().y);
	FUCK::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(pad.x, 7.0f * FUCK::GetTextLineHeight() / 30.0f));
	FUCK::SetCursorScreenPos(ImVec2(FUCK::GetCursorScreenPos().x, saveTop));
	FUCK::BeginGroup();
	if (std::exchange(_focusSaveField, false))
		FUCK::SetKeyboardFocusHere();
	FUCK::SetNextItemWidth(std::max(FUCK::GetFrameHeight() * 3.0f, lineX + lineW - FUCK::GetCursorScreenPos().x - saveW));
	const bool entered = FUCK::InputText("##RACE_PresetSaveName", &_saveName, ImGuiInputTextFlags_EnterReturnsTrue);
	const bool typing  = FUCK::IsItemActive();
	if (FUCK::IsItemHovered() && (_renameFrom || _saveName.empty()))
		FUCK::SetTooltip(_renameFrom ? "$RACE_PresetRenameTip"_T : "$RACE_PresetSaveTip"_T);
	if (typing || !_saveName.empty() || FUCK::GetTime() - _saveNoteAt > kNoteSeconds)
		_saveNote.clear();
	if (_saveName.empty()) {
		const ImVec2      min   = FUCK::GetItemRectMin();
		const ImVec2      max   = FUCK::GetItemRectMax();
		const float       room  = max.x - min.x - pad.x * 2.0f;
		const std::string shown = Fit(_saveNote.empty() ? _saveDefault : _saveNote, room);
		FUCK::SetCursorScreenPos(ImVec2(min.x + pad.x, std::round(min.y + (max.y - min.y - FUCK::GetTextLineHeight()) * 0.5f)));
		if (_saveNoteBad && !_saveNote.empty())
			FUCK::TextColored(kNoteBad, "%s", shown.c_str());
		else
			FUCK::TextDisabled("%s", shown.c_str());
	}
	FUCK::EndGroup();
	FUCK::SameLine();
	FUCK::SetCursorScreenPos(ImVec2(FUCK::GetCursorScreenPos().x, saveTop));
	const bool nameOk = _saveName.empty() ? !_renameFrom : ValidPresetName(_saveName);
	FUCK::BeginDisabled(!nameOk);
	if ((FUCK::Button(saveLabel) || entered) && nameOk) {
		if (_renameFrom) {
			_renameAsk = std::pair{ *_renameFrom, _saveName };
			_renameFrom.reset();
			_saveName.clear();
		} else {
			_saveAsk = _saveName.empty() ? _saveDefault : _saveName;
		}
	}
	FUCK::PopStyleVar();
	const float saveRight = FUCK::GetItemRectMax().x;
	FUCK::EndDisabled();

	// Line the box up with Save. Measure the labelled row as FUCK draws it, minus the padding past the box.
	const char* matchLabel  = "$RACE_PresetMatchBody"_T;
	const float widgetScale = FUCK::GetTextLineHeight() / 30.0f;
	const float matchWidth  = _matchRaceSexWidth > 0.0f ? _matchRaceSexWidth :
		FUCK::CalcTextSize(matchLabel).x + 8.0f * widgetScale + FUCK::GetFrameHeight();
	const float matchX      = std::max(lineX, saveRight - matchWidth);
	const float statusW     = std::max(0.0f, (_raceSexSafe ? matchX - lineX : lineW) - spacing);
	FUCK::AlignTextToFramePadding();
	if (making) {
		const auto done = _portraits.total - _portraits.queue.size();
		const auto text = std::format("{} {} / {}", "$RACE_PortraitsMaking"_T, done, _portraits.total);
		FUCK::TextDisabled("%s", Fit(text, statusW).c_str());
	} else if (selected) {
		const std::string name = Fit(selected->name, std::floor(statusW * 0.55f));
		FUCK::TextUnformatted(name.c_str());
		FUCK::SameLine();
		const float room = std::max(0.0f, statusW - FUCK::CalcTextSize(name.c_str()).x - spacing);
		if (selected->damaged)
			FUCK::TextColored(kNoteBad, "%s", Fit(selected->brokenMorph.empty() ? "$RACE_PresetDamagedShort"_T : "$RACE_PresetBrokenMorphShort"_T, room).c_str());
		else if (!selected->missingMods.empty())
			FUCK::TextColored(kNoteBad, "%s", Fit(std::format("{} {}", "$RACE_PresetMissingCount"_T, selected->missingMods.size()), room).c_str());
		else if (!selected->folder.empty())
			FUCK::TextDisabled("%s", Fit(selected->folder, room).c_str());
		else
			FUCK::TextDisabled("%s", Fit("$RACE_PresetTopFolder"_T, room).c_str());
	} else {
		FUCK::TextUnformatted(" ");
	}
	if (_raceSexSafe) {
		FUCK::SameLine();
		FUCK::SetCursorScreenPos(ImVec2(matchX, FUCK::GetCursorScreenPos().y));
		if (FUCK::Checkbox(matchLabel, &prefs.matchRaceSex, false, true))
			RaceSettings::GetSingleton()->Save();
		_matchRaceSexWidth = FUCK::GetItemRectSize().x - 16.0f * widgetScale;
		if (FUCK::IsItemHovered())
			FUCK::SetTooltip("$RACE_PresetMatchBodyTip"_T);
	}

	const bool shortcuts = !typing && !entered && !IsSettling() && RaceWidget::CanFocusSearch();

	// RaceMenu's Done on its Ready Weapon key, R by default, as on its other tabs. The key is this panel's while the mouse is over it,
	// so it's passed on to RaceMenu then; beside it, RaceMenu has it itself. Not on the bar, as it isn't this panel's
	if (!_hosted && !padInput) {
		auto*      controls = RE::ControlMap::GetSingleton();
		auto*      events   = RE::UserEvents::GetSingleton();
		const auto key      = controls && events ? controls->GetMappedKey(events->readyWeapon, RE::INPUT_DEVICE::kKeyboard) : RE::ControlMap::kInvalid;
		const bool down     = key != RE::ControlMap::kInvalid && FUCK::IsInputDown(key);
		const bool over     = FUCK::GetMousePos().x <= FUCK::GetWindowPos().x + FUCK::GetWindowSize().x;
		if (down && !_doneKeyDown && shortcuts && over)
			_doneAsk = true;
		_doneKeyDown = down;
	}
	// The icon button adds a row gap of its own at the start of a line. Keep the same gap as the row above.
	FUCK::Dummy(ImVec2(0.0f, 0.0f));
	FUCK::SameLine(0.0f, 0.0f);
	drawApply();

	// The rest after Apply, which stays full size, shrunk together to fit what's left of the line, just short of its edge
	const std::string portraitsLabel = std::string(making ? "$RACE_PortraitsStop"_T : "$RACE_PortraitsRemake"_T) + "###RACE_RemakePortraits";
	const PanelKeys::Hint actions[] = {
		{ "$RACE_PartsRandom"_T, PanelKeys::kRandom },
		{ "$RACE_PresetImportHead"_T, PanelKeys::kImportHead },
		{ portraitsLabel.c_str(), PanelKeys::kRemakePortraits, _entries.empty(), making ? "$RACE_PortraitsRemake"_T : "$RACE_PortraitsStop"_T },
	};
	FUCK::SameLine(0.0f, spacing);
	const float room  = lineX + lineW - FUCK::GetCursorScreenPos().x - 4.0f;
	const auto  acted = PanelKeys::DrawHintBar(actions, room, spacing, _actionScale, 0.01f);

	// A button clicked, or its key pressed while the shortcuts count
	const auto asked = [&](int a_index) {
		const auto& key = actions[a_index].key;
		return acted.clicked == a_index ||
		       (!actions[a_index].disabled && shortcuts && (!padInput || PanelKeys::HasPanelPadFocus()) &&
		        FUCK::IsKeyPressed(padInput ? key.gamepadEvent : key.keyboardEvent, false));
	};
	if (asked(0)) {
		std::vector<const Entry*> choices;
		for (const auto& entry : _entries) {
			if (entry.bodyRead && !entry.damaged && entry.missingMods.empty() && entry.rel != _selected && Matches(entry))
				choices.push_back(&entry);
		}
		if (!choices.empty()) {
			static std::mt19937 rng{ std::random_device{}() };
			_selected    = choices[std::uniform_int_distribution<std::size_t>(0, choices.size() - 1)(rng)]->rel;
			_loadAsk     = _selected;
			_lastClickAt = -1.0;
		}
	}


	if (asked(1))
		_importHeadAsk = true;
	if (asked(2)) {
		if (making)
			_stopAsk = true;
		else
			_remakeAsk = true;
	}
}

// For other mods, found by name in this DLL, as Menu Studio's are: Fitting Room draws the presets panel in its RaceMenu presets tab
extern "C"
{
	// Bumped when a function changes how it's called
	__declspec(dllexport) std::uint32_t RaceMenuEnhancer_GetApiVersion() { return 1; }

	// The presets panel, a_height tall, into the window being drawn. a_select and a_load are given a preset's path under
	// SKSE\Plugins\CharGen\Presets without .jslot, as it's picked, and as it's loaded (a double click, or the pad's A). a_selected is
	// the host's pick in the same form, or null
	__declspec(dllexport) void RaceMenuEnhancer_DrawPresets(float a_height, void (*a_select)(const char*), void (*a_load)(const char*),
		const char* a_selected)
	{
		RacePresets::GetSingleton()->DrawHosted(a_height, a_select, a_load, a_selected);
	}
}
