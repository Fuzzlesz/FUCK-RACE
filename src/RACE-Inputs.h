#pragma once

namespace RACE::Keys
{
	// Gamepad and mouse codes come from FUCK's API, so they always match what FUCK reports
	using namespace FUCK::Keys;

	// Keyboard keys are their scan codes, the same in FUCK and SKSE
	inline constexpr uint32_t kKB_W   = static_cast<uint32_t>(RE::BSWin32KeyboardDevice::Key::kW);
	inline constexpr uint32_t kKB_A   = static_cast<uint32_t>(RE::BSWin32KeyboardDevice::Key::kA);
	inline constexpr uint32_t kKB_S   = static_cast<uint32_t>(RE::BSWin32KeyboardDevice::Key::kS);
	inline constexpr uint32_t kKB_D   = static_cast<uint32_t>(RE::BSWin32KeyboardDevice::Key::kD);
	inline constexpr uint32_t kKB_E   = static_cast<uint32_t>(RE::BSWin32KeyboardDevice::Key::kE);
	inline constexpr uint32_t kKB_Tab = static_cast<uint32_t>(RE::BSWin32KeyboardDevice::Key::kTab);
	inline constexpr uint32_t kKB_F11 = static_cast<uint32_t>(RE::BSWin32KeyboardDevice::Key::kF11);
	inline constexpr uint32_t kKB_Esc = static_cast<uint32_t>(RE::BSWin32KeyboardDevice::Key::kEscape);

	namespace Panels
	{
		using Keyboard = RE::BSWin32KeyboardDevice::Key;

		struct Shortcut
		{
			uint32_t keyboard;
			uint32_t gamepad;
			ImGuiKey keyboardEvent;
			ImGuiKey gamepadEvent;
		};

		// Fixed shortcuts for the hints and their input checks
		inline constexpr Shortcut kAccept          { kKB_E,                                     kGP_A,  ImGuiKey_E,       ImGuiKey_GamepadFaceDown };
		inline constexpr Shortcut kCancel          { kKB_Tab,                                   kGP_B,  ImGuiKey_Tab,     ImGuiKey_GamepadFaceRight };
		inline constexpr Shortcut kCompare         { static_cast<uint32_t>(Keyboard::kLeftAlt), kGP_L3, ImGuiKey_LeftAlt, ImGuiKey_GamepadL3 };
		inline constexpr Shortcut kRandom          { static_cast<uint32_t>(Keyboard::kF3),      kGP_LB, ImGuiKey_F3,      ImGuiKey_GamepadL1 };
		inline constexpr Shortcut kImportHead      { static_cast<uint32_t>(Keyboard::kF9),      kGP_L3, ImGuiKey_F9,      ImGuiKey_GamepadL3 };
		inline constexpr Shortcut kRemakePortraits { static_cast<uint32_t>(Keyboard::kR),       kGP_R3, ImGuiKey_R,       ImGuiKey_GamepadR3 };

		inline bool DrawShortcutButton(const char* a_label, const Shortcut& a_key, float a_scale = 1.0f)
		{
			const bool pad = FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad;
			if (a_scale != 1.0f)
				FUCK::PushFont(nullptr, FUCK::GetTextLineHeight() * a_scale);
			ImVec2     size{};
			const auto icon    = FUCK::GetIconForKey(pad ? a_key.gamepad : a_key.keyboard, &size);
			const bool pressed = icon ? FUCK::ButtonIconWithLabel(a_label, icon, size, false, false) : FUCK::Button(a_label);
			if (a_scale != 1.0f)
				FUCK::PopFont();
			return pressed;
		}

		inline bool HasPanelPadFocus()
		{
			return FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad &&
			       FUCK::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
			       !FUCK::IsPopupOpen(nullptr, FUCK::PopupFlags::kAnyPopup) &&
			       !FUCK::IsInputDown(kGP_RB) && !FUCK::IsInputDown(kGP_LT) && !FUCK::IsInputDown(kGP_RT);
		}

		inline constexpr ImGuiKey kSearchEvent  = ImGuiKey_Space;
		inline constexpr ImGuiKey kContextEvent = ImGuiKey_GamepadFaceLeft;

		inline constexpr uint32_t kLeaveGrid = static_cast<uint32_t>(Keyboard::kBackspace);

		// Keep these keys with Presets when the pointer is outside the window
		inline constexpr uint32_t kPresetKeyboardInput[]{
			static_cast<uint32_t>(Keyboard::kSpacebar), kRemakePortraits.keyboard, kRandom.keyboard, kImportHead.keyboard,
			kKB_W, kKB_A, kKB_S, kKB_D, kAccept.keyboard, kLeaveGrid,
			static_cast<uint32_t>(Keyboard::kUp), static_cast<uint32_t>(Keyboard::kDown),
			static_cast<uint32_t>(Keyboard::kLeft), static_cast<uint32_t>(Keyboard::kRight),
			static_cast<uint32_t>(Keyboard::kEnter), static_cast<uint32_t>(Keyboard::kKP_Enter)
		};
	}
}
