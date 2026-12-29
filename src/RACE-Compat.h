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

	inline bool GetCharGen(RE::GFxMovieView* a_movie, RE::GFxValue& a_out)
	{
		return a_movie && a_movie->GetVariable(&a_out, "_global.skse.plugins.CharGen") && a_out.IsObject();
	}

	// Call CharGen as RaceMenu's panel does. After a successful Invoke, true or a nonzero number means CharGen reported a failure
	inline bool CallCharGen(RE::GFxMovieView* a_movie, const char* a_fn, const std::string& a_path, RE::GFxValue* a_out)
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

	// The native importer expects a source geometry index for each destination mesh, in editor order.
	// Auto-apply only when every morphable mesh has exactly one name and vertex-count match.
	inline bool ImportMatchedHead(RE::GFxMovieView* a_movie, RE::GFxValue& a_destination, RE::GFxValue& a_source)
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
