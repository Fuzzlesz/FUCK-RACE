#pragma once

namespace OpenRaceMenuBackendCompat
{
	inline bool IsPresent() { return GetModuleHandleW(L"OpenRaceMenuBackend.dll") != nullptr; }
}

namespace SKEE64Compat
{
	inline bool g_present = false;

	inline bool Detect()
	{
		g_present = (GetModuleHandleW(L"skee64.dll") != nullptr);
		return g_present;
	}

	inline bool IsPresent() { return g_present; }

	// Prefix of SKEE's v3 NiTransform interface, through the one method we call. Keep the virtual slots in the order declared in
	// RaceMenu's IPluginInterface.h
	namespace detail
	{
		struct PluginInterface
		{
			virtual ~PluginInterface() = default;
			virtual std::uint32_t GetVersion() = 0;
			virtual void Revert() = 0;
		};

		struct InterfaceMap
		{
			virtual PluginInterface* QueryInterface(const char*) = 0;
		};

		struct TransformInterface : PluginInterface
		{
			virtual bool HasNodeTransformPosition(RE::TESObjectREFR*, bool, bool, const char*, const char*) = 0;
			virtual bool HasNodeTransformRotation(RE::TESObjectREFR*, bool, bool, const char*, const char*) = 0;
			virtual bool HasNodeTransformScale(RE::TESObjectREFR*, bool, bool, const char*, const char*) = 0;
			virtual bool HasNodeTransformScaleMode(RE::TESObjectREFR*, bool, bool, const char*, const char*) = 0;
			virtual void AddNodeTransformPosition(RE::TESObjectREFR*, bool, bool, const char*, const char*, void*) = 0;
			virtual void AddNodeTransformRotation(RE::TESObjectREFR*, bool, bool, const char*, const char*, void*) = 0;
			virtual void AddNodeTransformScale(RE::TESObjectREFR*, bool, bool, const char*, const char*, float) = 0;
			virtual void AddNodeTransformScaleMode(RE::TESObjectREFR*, bool, bool, const char*, const char*, std::uint32_t) = 0;
			virtual void GetNodeTransformPosition() = 0;  // slots only, never called, as they return structs by value
			virtual void GetNodeTransformRotation() = 0;
			virtual float GetNodeTransformScale(RE::TESObjectREFR*, bool, bool, const char*, const char*) = 0;
			virtual std::uint32_t GetNodeTransformScaleMode(RE::TESObjectREFR*, bool, bool, const char*, const char*) = 0;
			virtual bool RemoveNodeTransformPosition(RE::TESObjectREFR*, bool, bool, const char*, const char*) = 0;
			virtual bool RemoveNodeTransformRotation(RE::TESObjectREFR*, bool, bool, const char*, const char*) = 0;
			virtual bool RemoveNodeTransformScale(RE::TESObjectREFR*, bool, bool, const char*, const char*) = 0;
			virtual bool RemoveNodeTransformScaleMode(RE::TESObjectREFR*, bool, bool, const char*, const char*) = 0;
			virtual bool RemoveNodeTransform(RE::TESObjectREFR*, bool, bool, const char*, const char*) = 0;
			virtual void RemoveAllReferenceTransforms(RE::TESObjectREFR*) = 0;
		};

		inline TransformInterface* Transforms()
		{
			static auto* transforms = []() -> TransformInterface* {
				struct
				{
					InterfaceMap* interfaceMap = nullptr;
				} exchange;
				auto* messaging = SKSE::GetMessagingInterface();
				if (!messaging || !messaging->Dispatch(0x9E3779B9, &exchange, sizeof(exchange), "skee") || !exchange.interfaceMap)
					return nullptr;
				auto* api = exchange.interfaceMap->QueryInterface("NiTransform");
				return api && api->GetVersion() == 3 ? static_cast<TransformInterface*>(api) : nullptr;
			}();
			return transforms;
		}
	}

	// A form from a RaceMenu identifier, "Plugin.esp|0E4DA0", the ID after the bar in hex, a "0x" allowed. RaceMenu writes a light
	// plugin's form with its light index in the ID too, e.g. TheEyesOfBeauty.esp|18E87B for its 87B, so the ID is cut to what the
	// plugin's own forms use before it's looked up, as RaceMenu reads it. Uncut, the lookup added the index twice and found nothing:
	// a preset's light plugin eyes and hair weren't counted, matched to a race, or put back on the player
	template <class T>
	T* FormFromIdentifier(std::string_view a_identifier)
	{
		const auto bar     = a_identifier.rfind('|');
		auto*      handler = RE::TESDataHandler::GetSingleton();
		if (bar == std::string_view::npos || !handler)
			return nullptr;
		const auto  plugin = a_identifier.substr(0, bar);
		const char* first  = a_identifier.data() + bar + 1;
		const char* last   = a_identifier.data() + a_identifier.size();
		if (last - first >= 2 && first[0] == '0' && (first[1] == 'x' || first[1] == 'X'))
			first += 2;
		RE::FormID local  = 0;
		const auto result = std::from_chars(first, last, local, 16);
		if (result.ec != std::errc{} || result.ptr != last)
			return nullptr;
		const auto* file = handler->LookupModByName(plugin);
		if (!file)
			return nullptr;
		local &= file->IsLight() ? 0xFFFu : 0xFFFFFFu;
		return handler->LookupForm<T>(local, plugin);
	}

	// Forgets an actor's node transforms: its scales, moves and turns from presets and sliders. RaceMenu's preset load forgets them too
	// but leaves the skeleton as they made it, as NiOverride only resets a node it still has a transform for, so a preset without a head
	// scale kept the last one's, e.g. an Erin's large head on a human. Forgotten before a race or sex switch, the skeleton that switch
	// builds comes out plain, and the preset then lays on its own
	inline bool ClearTransforms(RE::TESObjectREFR* a_ref)
	{
		auto* transforms = detail::Transforms();
		if (!transforms || !a_ref)
			return false;
		transforms->RemoveAllReferenceTransforms(a_ref);
		return true;
	}

	inline void OnModeChanged(int a_currentMode, int a_previousMode, RE::GFxValue& menuInstance)
	{
		bool isGamepad = (FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad);

		if (a_currentMode == 0) {
			if (!isGamepad) {
				RE::GFxValue undefinedVal;
				undefinedVal.SetUndefined();
				menuInstance.SetMember("_lightControl", undefinedVal);
			}
		} else if (a_previousMode == 0) {
			RE::GFxValue platformVal, ps3Val;
			menuInstance.GetMember("_platform", &platformVal);
			menuInstance.GetMember("_bPS3Switch", &ps3Val);

			RE::GFxValue args[2] = { platformVal, ps3Val };
			menuInstance.Invoke("SetPlatform", nullptr, args, 2);
		}
	}
}

// Menu Studio's settings popup, which opens over the Fitting Room where the widget sits. Found by name each time, as Menu Studio
// may load after us, and an older one without the export just never reports it open
namespace MenuStudioCompat
{
	inline bool IsSettingsOpen()
	{
		using Fn            = bool (*)();
		static HMODULE dll  = nullptr;
		static Fn      open = nullptr;
		if (!dll) {
			dll = GetModuleHandleW(L"MenuStudio.dll");
			if (dll)
				open = reinterpret_cast<Fn>(GetProcAddress(dll, "MenuStudio_IsSettingsOpen"));
		}
		return open && open();
	}
}

// ShowRaceMenu NG, which carries the character's skills, stats, and level over a change of race in RaceMenu, so a change of race or
// sex is safe outside the new game's character creation. Loaded and switched on, as its own ini can turn it off
namespace ShowRaceMenuNGCompat
{
	inline bool g_enabled = false;

	inline bool Detect()
	{
		g_enabled = false;
		if (!GetModuleHandleW(L"ShowRaceMenu-NG.dll"))
			return false;
		CSimpleIniA ini;
		ini.SetUnicode();
		const bool read = ini.LoadFile("Data\\SKSE\\Plugins\\ShowRaceMenu-NG.ini") >= 0;
		g_enabled       = !read || ini.GetBoolValue("General", "bEnabled", true);
		return g_enabled;
	}

	inline bool IsEnabled() { return g_enabled; }
}

// A replacement for RaceMenu's menu, which keeps its plugin and script. Found by what's in the movie, and read as the menu advances
namespace OpenRaceMenuCompat
{
	inline std::atomic<bool> g_active{ false };
	inline std::atomic<bool> g_panelOpen{ false };
	inline std::atomic<bool> g_partsOpen{ false };
	inline std::atomic<bool> g_colorOpen{ false };
	inline std::atomic<bool> g_onPresets{ false };
	inline bool              g_keepTab = false;  // while its own load puts the sliders back, which also goes to them
	inline std::atomic<bool> g_takesEscape{ false };

	inline bool IsActive() { return g_active; }

	// Its own presets tab, or anything it opens over its menu, e.g. its color picker
	inline bool IsPanelOpen() { return g_panelOpen; }
	inline bool IsPartsPanelOpen() { return g_partsOpen; }
	inline bool IsColorOpen() { return g_colorOpen; }

	// Its presets tab with nothing open over it, whichever browser is up
	inline bool IsOnPresetsTab() { return g_onPresets; }

	// Esc goes back a step there, so it's only the Journal's from the sliders
	inline bool TakesEscape() { return g_takesEscape; }

	inline bool GetMenu(RE::GFxMovieView* a_movie, RE::GFxValue& a_out)
	{
		return a_movie && a_movie->GetVariable(&a_out, "_root.OpenRaceMenu") && a_out.IsObject();
	}

	inline bool GetCamera(RE::GFxMovieView* a_movie, RE::GFxValue& a_out)
	{
		RE::GFxValue menu;
		return GetMenu(a_movie, menu) && menu.GetMember("camera", &a_out) && a_out.IsObject();
	}

	inline void Reset()
	{
		g_active      = false;
		g_panelOpen   = false;
		g_partsOpen   = false;
		g_colorOpen   = false;
		g_onPresets   = false;
		g_takesEscape = false;
	}

	// Its bridge to the game and to scripts
	inline bool CallBridge(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, const char* a_method, const char* a_name, std::initializer_list<double> a_params = {})
	{
		RE::GFxValue bridge, args[2];
		if (!a_menu.GetMember("bridge", &bridge) || !bridge.IsObject())
			return false;
		a_movie->CreateString(&args[0], a_name);
		a_movie->CreateArray(&args[1]);
		for (const double param : a_params)
			args[1].PushBack(RE::GFxValue(param));
		return bridge.Invoke(a_method, nullptr, args, 2);
	}

	inline bool SendEvent(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, const char* a_name, const char* a_text = "", double a_value = 0.0)
	{
		RE::GFxValue bridge, args[3];
		if (!a_menu.GetMember("bridge", &bridge) || !bridge.IsObject())
			return false;
		a_movie->CreateString(&args[0], a_name);
		a_movie->CreateString(&args[1], a_text);
		args[2] = RE::GFxValue(a_value);
		return bridge.Invoke("event", nullptr, args, 3);
	}

	// Whether its list is of races, with the description and skills under it
	inline bool IsRaceList(RE::GFxValue& a_menu)
	{
		RE::GFxValue model, category;
		return a_menu.GetMember("model", &model) && model.IsObject() && model.GetMember("category", &category) && category.IsString() &&
		       std::string_view(category.GetString()) == "race";
	}

	// Calls a method of one of its parts, e.g. its colors
	inline bool CallPart(RE::GFxValue& a_menu, const char* a_part, const char* a_method, const RE::GFxValue* a_args = nullptr, std::uint32_t a_count = 0)
	{
		RE::GFxValue part;
		return a_menu.GetMember(a_part, &part) && part.IsObject() && part.Invoke(a_method, nullptr, a_args, a_count);
	}

	inline void SetStatus(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, const std::string& a_text)
	{
		RE::GFxValue text;
		a_movie->CreateString(&text, a_text.c_str());
		a_menu.Invoke("status", nullptr, &text, 1);
	}

	// Its own browser part way through a race or sex switch, or a load
	inline bool IsLoadingPreset(RE::GFxValue& a_menu)
	{
		RE::GFxValue presets, sync, application, pending;
		return a_menu.GetMember("presets", &presets) && presets.IsObject() &&
		       ((presets.GetMember("sync", &sync) && sync.IsObject()) ||
				   (presets.GetMember("application", &application) && application.IsObject() &&
					   application.GetMember("pending", &pending) && pending.IsObject()));
	}

	// The tab it's on, numbered as RaceMenu's are, or -1 until it's set up. a_ownPresets when our presets browser stands in for its own
	inline int Update(RE::GFxValue& a_menu, bool a_ownPresets)
	{
		g_active = true;

		RE::GFxValue ready, mode;
		if (!a_menu.GetMember("ready", &ready) || !ready.IsBool() || !ready.GetBool() ||
			!a_menu.GetMember("mode", &mode) || !mode.IsNumber())
			return -1;
		const int tab = static_cast<int>(mode.GetNumber());

		RE::GFxValue modal, kind;
		const bool   hasModal = a_menu.GetMember("modal", &modal) && modal.IsObject();
		const std::string_view opened = hasModal && modal.GetMember("kind", &kind) && kind.IsString() ? kind.GetString() : "";
		g_partsOpen = opened == "details";
		g_colorOpen = opened == "color";
		g_onPresets = tab == 1 && !hasModal;
		g_panelOpen = hasModal || (tab == 1 && !a_ownPresets);

		// A colour's own page, a level below the list
		RE::GFxValue list, depth, active;
		const bool   inSubPage = a_menu.GetMember("leftList", &list) && list.IsObject() &&
		                       list.GetMember("depth", &depth) && depth.IsNumber() && depth.GetNumber() > 0.0 &&
		                       list.Invoke("active", &active, nullptr, 0) && active.IsBool() && active.GetBool();
		g_takesEscape = g_panelOpen || (tab != 0 && !(tab == 1 && a_ownPresets)) || inSubPage;
		return tab;
	}

	inline bool IsMouseOverUI(RE::GFxMovieView* a_movie)
	{
		RE::GFxValue menu, root, args[2], blocked;
		if (!GetMenu(a_movie, menu) || !a_movie->GetVariable(&root, "_root"))
			return false;
		root.GetMember("_xmouse", &args[0]);
		root.GetMember("_ymouse", &args[1]);
		return menu.Invoke("blocksCharacterLook", &blocked, args, 2) && blocked.IsBool() && blocked.GetBool();
	}
}

namespace FittingRoomCompat
{
	inline bool g_present = false;

	inline bool Detect()
	{
		g_present = (GetModuleHandleW(L"FittingRoom.dll") != nullptr);
		return g_present;
	}

	inline bool IsPresent() { return g_present; }
}

// ErinRace (MuErinRace.dll), which finishes an Erin's head after the game builds it: it registers the actor about half a second
// later, then lays on its own tints and remakes its head parts' normal maps. A portrait drawn before then showed the race's baked
// rounded nose and missed what its tints add, e.g. a stylised nose's tip. SKSE loads plugins by name, so MuErinRace.dll always
// loads after us: it's looked up on first use, which is in game, and kept. Not to be called while plugins are loading
namespace ErinRaceCompat
{
	inline bool IsPresent()
	{
		static const bool present = GetModuleHandleW(L"MuErinRace.dll") != nullptr;
		return present;
	}
}

// Feet of Skyrim plants the feet and moves the hips to match as RaceMenu turns the character, so the face the camera follows bobs.
// Its own switch (FoS::Options' first member, from its PDB) is turned off while RaceMenu's open, on the one build it was read from
namespace FeetOfSkyrimCompat
{
	inline std::uint8_t* g_enabled = nullptr;
	inline std::uint8_t  g_saved   = 1;
	inline bool          g_held    = false;

	inline std::uint8_t* Switch()
	{
		constexpr std::uint32_t  kStamp = 0x6A5971C6;
		constexpr std::uint32_t  kSize  = 0x111000;
		constexpr std::uintptr_t kRva   = 0xFBE40;
		static bool looked = false;
		if (std::exchange(looked, true))
			return g_enabled;
		const HMODULE module = GetModuleHandleW(L"FeetOfSkyrim.dll");
		if (!module)
			return nullptr;
		const auto  base = reinterpret_cast<std::uintptr_t>(module);
		const auto* nt   = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
		if (nt->FileHeader.TimeDateStamp != kStamp || nt->OptionalHeader.SizeOfImage != kSize) {
			logger::info("Feet of Skyrim build {:#010x} isn't the one read, so its foot IK stays on in RaceMenu", nt->FileHeader.TimeDateStamp);
			return nullptr;
		}
		auto* flag = reinterpret_cast<std::uint8_t*>(base + kRva);
		if (*flag > 1) {
			logger::warn("Feet of Skyrim's switch reads {:#x}, not a bool, so it's left alone", *flag);
			return nullptr;
		}
		return g_enabled = flag;
	}

	inline void Hold(bool a_hold)
	{
		auto* flag = Switch();
		if (!flag || a_hold == g_held)
			return;
		if (a_hold)
			g_saved = std::exchange(*flag, std::uint8_t{ 0 });
		else
			*flag = g_saved;
		g_held = a_hold;
	}
}
