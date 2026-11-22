#pragma once

namespace SKEE64Compat
{
	inline bool g_present = false;

	inline bool Detect()
	{
		g_present = (GetModuleHandleW(L"skee64.dll") != nullptr);
		return g_present;
	}

	inline bool IsPresent() { return g_present; }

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
