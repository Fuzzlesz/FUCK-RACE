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
		inline constexpr Shortcut kRemakePortraits { static_cast<uint32_t>(Keyboard::kP),       kGP_R3, ImGuiKey_P,       ImGuiKey_GamepadR3 };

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

		// One button of a HintBar. A disabled one is drawn greyed and can't be clicked. One whose label changes, e.g. Remake to Stop, keeps
		// room for whichever is wider, so the row doesn't shift or resize as it changes
		struct Hint
		{
			const char*     label;
			const Shortcut& key;
			bool            disabled = false;
			const char*     other    = nullptr;
		};

		// Which of a HintBar's buttons was clicked this frame, and which is held down with the mouse, or -1
		struct HintBarResult
		{
			int clicked = -1;
			int held    = -1;
		};

		// A row of shortcut buttons from the cursor, a_gap apart, shrunk together with their gaps to fit a_room when a theme's font is
		// too wide, down to a_minScale. The row's width is only known once it's drawn, so a_scale keeps the size it came to for the next
		// frame: keep it between frames, starting at 1. The keys themselves are left to the caller, as when they count differs by panel
		inline HintBarResult DrawHintBar(std::span<const Hint> a_hints, float a_room, float a_gap, float& a_scale, float a_minScale = 0.6f)
		{
			HintBarResult result;
			const float   scale  = a_scale;
			const float   startX = FUCK::GetCursorScreenPos().x;
			const float   fontPx = FUCK::GetTextLineHeight();
			if (scale < 1.0f) {
				const auto inner = FUCK::GetStyleVarVec(ImGuiStyleVar_ItemInnerSpacing);
				FUCK::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, ImVec2(inner.x * scale, inner.y));
			}
			for (int i = 0; i < static_cast<int>(a_hints.size()); ++i) {
				const auto& hint = a_hints[i];
				if (i > 0)
					FUCK::SameLine(0.0f, a_gap * scale);
				FUCK::BeginDisabled(hint.disabled);
				if (DrawShortcutButton(hint.label, hint.key, scale) && !hint.disabled)
					result.clicked = i;
				if (FUCK::IsItemActive())
					result.held = i;
				FUCK::EndDisabled();
				if (hint.other) {
					const float extra = FUCK::CalcTextSize(hint.other, nullptr, true).x - FUCK::CalcTextSize(hint.label, nullptr, true).x;
					if (extra > 0.0f) {
						FUCK::SameLine(0.0f, 0.0f);
						FUCK::Dummy(ImVec2(extra * scale, 0.0f));
					}
				}
			}
			if (scale < 1.0f)
				FUCK::PopStyleVar();

			// Next frame's size: the room over the row's width at full size, taken as its width now over its size. What doesn't
			// shrink with it (the buttons' padding) makes that a touch small, so it settles in a frame or two. Fonts are drawn at
			// whole pixel sizes, so the width steps rather than scaling smoothly: rounded down to a whole size, the row settles on
			// the largest that fits rather than going back and forth between one size too wide and one that leaves room
			const float drawn = FUCK::GetItemRectMax().x - startX;
			if (drawn > 0.0f && a_room > 0.0f && fontPx > 0.0f) {
				float fit = a_room * scale / drawn;
				if (fit < 1.0f)
					fit = std::floor(fontPx * fit) / fontPx;
				a_scale = std::clamp(fit, a_minScale, 1.0f);
			}
			return result;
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
