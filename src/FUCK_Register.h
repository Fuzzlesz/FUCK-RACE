#pragma once

#include "RACE-Anims.h"
#include "RACE-Camera.h"
#include "RACE-Compat.h"
#include "RACE-Equip.h"
#include "RACE-Inputs.h"
#include "RACE-Light.h"
#include "RACE-OpenRaceMenu.h"
#include "RACE-PartPicker.h"
#include "RACE-Presets.h"
#include "RACE-Reference.h"
#include "RACE-Settings.h"
#include "RACE-Widget.h"

class RaceWidgetWindow : public FUCK::IWindow, public REX::Singleton<RaceWidgetWindow>
{
public:
	const char* Id() const override { return "RACE_Widget"; }
	const char* Title() const override { return "$RACE_Title"_T; }

	bool OnAsyncInput(const void* a_event) override
	{
		if (!a_event || FUCK::IsMenuOpen() || RacePresets::GetSingleton()->IsHeadImportDialogOpen())
			return false;

		struct BackPress
		{
			bool captured = false;
			bool openJournal = false;
		};
		static BackPress keyboard, gamepad;

		auto* widget = RaceWidget::GetSingleton();
		const bool inRaceMenu = widget->IsRaceMenuOpen() && !widget->IsFittingRoomOpen();
		const bool canOpenJournal = inRaceMenu && widget->IsVisible() && !widget->IsJournalOpen();
		auto inputEvents = static_cast<RE::InputEvent* const*>(a_event);
		bool handled = false;

		for (auto event = *inputEvents; event; event = event->next) {
			auto* btn = event->AsButtonEvent();
			if (!btn)
				continue;
			const bool escape = btn->GetDevice() == RE::INPUT_DEVICE::kKeyboard && btn->GetIDCode() == RACE::Keys::kKB_Esc;
			const bool start = btn->GetDevice() == RE::INPUT_DEVICE::kGamepad &&
				btn->GetIDCode() == static_cast<std::uint32_t>(RE::BSWin32GamepadDevice::Key::kStart);
			if (!escape && !start)
				continue;

			auto& press = escape ? keyboard : gamepad;
			if (press.captured) {
				handled = true;
				if (btn->IsUp()) {
					if (press.openJournal && canOpenJournal)
						RE::UIMessageQueue::GetSingleton()->AddMessage(RE::JournalMenu::MENU_NAME, RE::UI_MESSAGE_TYPE::kShow, nullptr);
					press = {};
				}
				continue;
			}
			if (!btn->IsDown() || !inRaceMenu || widget->IsJournalOpen())
				continue;

			// Give Escape to ImGui and keep its release out of the Journal path even after the field loses focus
			const bool pickerEscape = escape && RacePartPicker::GetSingleton()->IsOpen();
			const bool presetEscape = escape && RacePresets::GetSingleton()->IsWindowOpen() && RacePresets::GetSingleton()->IsSearchActive();
			if (pickerEscape || presetEscape || FUCK::IsPopupOpen(nullptr, FUCK::PopupFlags::kAnyPopup)) {
				press.captured = true;
				handled = true;
				continue;
			}
			if (!canOpenJournal)
				continue;

			auto* equip = RaceEquipManager::GetSingleton();
			auto* light = RaceLightManager::GetSingleton();
			const bool hasPanels = equip->IsWindowOpen() || light->IsWindowOpen() || widget->HasOpenPanels();
			if (!hasPanels && escape && OpenRaceMenuCompat::TakesEscape())
				continue;
			if (hasPanels) {
				equip->SetWindowOpen(false);
				light->SetWindowOpen(false);
				widget->CloseSettings();
			} else {
				press.openJournal = true;
			}
			press.captured = true;
			handled = true;
		}
		return handled;
	}

	void Draw() override
	{
		auto* widget = RaceWidget::GetSingleton();
		const bool fittingRoom = widget->IsFittingRoomOpen() && !widget->IsRaceMenuOpen();
		// Fitting Room uses Tab to go back. The widget still accepts mouse and gamepad navigation.
		if (fittingRoom)
			FUCK::PushItemFlag(FUCK::ItemFlags::kNoTabStop, true);
		widget->Draw();
		if (fittingRoom)
			FUCK::PopItemFlag();

		// Detect click outside to close the inline settings panel
		bool isMouseDown = FUCK::IsInputDown(RACE::Keys::kMouse_Left) || FUCK::IsInputDown(RACE::Keys::kMouse_Right);
		bool clicked = isMouseDown && !_wasMouseDown;
		_wasMouseDown = isMouseDown;

		if (clicked && !FUCK::IsPopupOpen(nullptr, FUCK::PopupFlags::kAnyPopup)) {
			ImVec2 mouse = FUCK::GetMousePos();
			bool inBounds = mouse.x >= _lastPos.x && mouse.x <= _lastPos.x + _lastSize.x &&
			                mouse.y >= _lastPos.y && mouse.y <= _lastPos.y + _lastSize.y;
			if (!inBounds) {
				RaceWidget::GetSingleton()->CloseSettings();
			}
		}

		_lastPos  = FUCK::GetWindowPos();
		_lastSize = FUCK::GetWindowSize();
	}

	bool IsOpen() const override
	{
		// Not on the Presets tab, where RacePresetsToggleWindow stands in for it
		return RaceWidget::GetSingleton()->IsOpen() && !RaceWidget::GetSingleton()->IsPresetsToggleShown() &&
		       !RacePresets::GetSingleton()->IsHeadImportDialogOpen();
	}

	void SetOpen(bool /*a_open*/) override {}

	FUCK::WindowFlags GetFlags() const override
	{
		FUCK::WindowFlags flags =
			FUCK::WindowFlags::kNoDecoration    |
			FUCK::WindowFlags::kNoBackground    |
			FUCK::WindowFlags::kIgnoreUserScale |
			FUCK::WindowFlags::kAutoResize      |
			FUCK::WindowFlags::kNoResize        |
			FUCK::WindowFlags::kEditable        |
			FUCK::WindowFlags::kScalable        |
			FUCK::WindowFlags::kAnchorRight     ;

		if (RaceWidget::GetSingleton()->IsFittingRoomOpen() && !RaceWidget::GetSingleton()->IsRaceMenuOpen())
			flags = flags | FUCK::WindowFlags::kNoFocusOnAppearing;

		if (!FUCK::IsMenuOpen()) {
			ImVec2 mouse   = FUCK::GetMousePos();
			bool   hovered = mouse.x >= _lastPos.x && mouse.x <= _lastPos.x + _lastSize.x &&
			               mouse.y >= _lastPos.y && mouse.y <= _lastPos.y + _lastSize.y;

			bool isPopupOpen = FUCK::IsPopupOpen(nullptr, FUCK::PopupFlags::kAnyPopup);
			bool isVisible   = RaceWidget::GetSingleton()->IsVisible();

			// FUCK holds RaceMenu's input itself while the camera's controls are held, so only the widget's own use matters here.
			// While the UI is hidden it's all RaceMenu's, so the name can be typed
			if (!isVisible || (!hovered && !FUCK::IsAnyItemActive() && !isPopupOpen)) {
				flags = flags | FUCK::WindowFlags::kPassInputToGame;
			}
		}

		return flags;
	}

	ImVec2 GetDefaultPos() const override { return RaceWidget::GetDefaultPos(); }

private:
	ImVec2 _lastPos{};
	ImVec2 _lastSize{};
	bool _wasMouseDown = false;
};

class RaceEquipWindow : public FUCK::IWindow, public REX::Singleton<RaceEquipWindow>
{
public:
	const char* Id() const override { return "RACE_Equip"; }
	const char* Title() const override { return "$RACE_EquipTitle"_T; }

	void Draw() override
	{
		auto manager = RaceEquipManager::GetSingleton();
		ImVec2 spawnPos;
		if (manager->ConsumeSpawnRequest(spawnPos)) {
			FUCK::SetWindowPos(spawnPos, ImGuiCond_Always);
			FUCK::SetWindowFocus();
		}

		manager->DrawWindow();

		_lastPos  = FUCK::GetWindowPos();
		_lastSize = FUCK::GetWindowSize();
	}

	bool IsOpen() const override
	{
		return RaceEquipManager::GetSingleton()->IsWindowOpen() && RaceWidget::GetSingleton()->IsVisible() &&
		       !RacePresets::GetSingleton()->IsHeadImportDialogOpen();
	}

	void SetOpen(bool a_open) override
	{
		RaceEquipManager::GetSingleton()->SetWindowOpen(a_open);
	}

	FUCK::WindowFlags GetFlags() const override
	{
		FUCK::WindowFlags flags =
			FUCK::WindowFlags::kNoDecoration        |
			FUCK::WindowFlags::kAutoResize          |
			FUCK::WindowFlags::kNoResize            |
			FUCK::WindowFlags::kCustomPosition      |
			FUCK::WindowFlags::kNoMove              |
			FUCK::WindowFlags::kIgnoreUserScale     |
			FUCK::WindowFlags::kCloseOnClickOutside ;

		ImVec2 mouse   = FUCK::GetMousePos();
		bool   hovered = mouse.x >= _lastPos.x && mouse.x <= _lastPos.x + _lastSize.x &&
		               mouse.y >= _lastPos.y && mouse.y <= _lastPos.y + _lastSize.y;

		bool isPopupOpen = FUCK::IsPopupOpen(nullptr, FUCK::PopupFlags::kAnyPopup);
		bool isVisible   = RaceWidget::GetSingleton()->IsVisible();

		if (!isVisible) {
			flags = flags | FUCK::WindowFlags::kPassInputToGame;
		} else if (!hovered && !FUCK::IsAnyItemActive() && !isPopupOpen) {
			flags = flags | FUCK::WindowFlags::kPassInputToGame;
		}

		return flags;
	}

	ImVec2 GetDefaultSize() const override
	{
		return FUCK::Scale(250.0f, 350.0f);
	}

private:
	ImVec2 _lastPos{};
	ImVec2 _lastSize{};
};

class RaceLightWindow : public FUCK::IWindow, public REX::Singleton<RaceLightWindow>
{
public:
	const char* Id() const override { return "RACE_LightSettings"; }
	const char* Title() const override { return "$RACE_LightSettingsTitle"_T; }

	void Draw() override
	{
		auto manager = RaceLightManager::GetSingleton();
		ImVec2 spawnPos;
		if (manager->ConsumeSpawnRequest(spawnPos)) {
			FUCK::SetWindowPos(spawnPos, ImGuiCond_Always);
			FUCK::SetWindowFocus();
		}

		manager->DrawWindow();

		_lastPos  = FUCK::GetWindowPos();
		_lastSize = FUCK::GetWindowSize();
	}

	bool IsOpen() const override
	{
		return RaceLightManager::GetSingleton()->IsWindowOpen() && RaceWidget::GetSingleton()->IsVisible() &&
		       !RacePresets::GetSingleton()->IsHeadImportDialogOpen();
	}

	void SetOpen(bool a_open) override
	{
		RaceLightManager::GetSingleton()->SetWindowOpen(a_open);
	}

	FUCK::WindowFlags GetFlags() const override
	{
		FUCK::WindowFlags flags =
			FUCK::WindowFlags::kNoDecoration        |
			FUCK::WindowFlags::kAutoResize          |
			FUCK::WindowFlags::kNoResize            |
			FUCK::WindowFlags::kCustomPosition      |
			FUCK::WindowFlags::kNoMove              |
			FUCK::WindowFlags::kIgnoreUserScale     |
			FUCK::WindowFlags::kCloseOnClickOutside ;

		ImVec2 mouse   = FUCK::GetMousePos();
		bool   hovered = mouse.x >= _lastPos.x && mouse.x <= _lastPos.x + _lastSize.x &&
		               mouse.y >= _lastPos.y && mouse.y <= _lastPos.y + _lastSize.y;

		bool isPopupOpen = FUCK::IsPopupOpen(nullptr, FUCK::PopupFlags::kAnyPopup);
		bool isVisible   = RaceWidget::GetSingleton()->IsVisible();

		if (!isVisible) {
			flags = flags | FUCK::WindowFlags::kPassInputToGame;
		} else if (!hovered && !FUCK::IsAnyItemActive() && !isPopupOpen) {
			flags = flags | FUCK::WindowFlags::kPassInputToGame;
		}

		return flags;
	}

	ImVec2 GetDefaultSize() const override
	{
		return FUCK::Scale(250.0f, 350.0f);
	}

private:
	ImVec2 _lastPos{};
	ImVec2 _lastSize{};
};

class RacePresetsWindow : public FUCK::IWindow, public REX::Singleton<RacePresetsWindow>
{
public:
	const char* Id() const override { return "RACE_Presets"; }
	const char* Title() const override { return "$RACE_PresetsTitle"_T; }

	void Draw() override
	{
		if (RaceWidget::GetSingleton()->IsJournalOpen())
			return;

		// Docked on the left at full height, as wide as RaceMenu's own panel, so a theme that widens it widens this too. It slides in
		// from the left as it fades in (kFadeIn), both linear over half a second, as RaceMenu's panels do
		const ImVec2 display = FUCK::GetDisplaySize();
		const float  width   = GetDefaultSize().x;
		if (FUCK::IsWindowAppearing())
			_openedAt = FUCK::GetTime();
		const float t = static_cast<float>(std::clamp((FUCK::GetTime() - _openedAt) / SLIDE_SECONDS, 0.0, 1.0));
		FUCK::SetWindowSize(ImVec2(width, display.y));
		FUCK::SetWindowPos(ImVec2(-width * (1.0f - t), 0.0f));

		RacePresets::GetSingleton()->DrawWindow();

		_lastPos  = FUCK::GetWindowPos();
		_lastSize = FUCK::GetWindowSize();
	}

	bool IsOpen() const override { return RacePresets::GetSingleton()->IsWindowOpen(); }
	void SetOpen(bool) override {}

	FUCK::WindowFlags GetFlags() const override
	{
		FUCK::WindowFlags flags =
			FUCK::WindowFlags::kNoDecoration    |
			FUCK::WindowFlags::kNoMove          |
			FUCK::WindowFlags::kNoResize        |
			FUCK::WindowFlags::kCustomPosition  |
			FUCK::WindowFlags::kIgnoreUserScale ;

		if (RaceWidget::GetSingleton()->IsJournalOpen())
			return flags;

		flags = flags | FUCK::WindowFlags::kFadeIn | FUCK::WindowFlags::kWASDNavigation;

		// Nothing taken while RaceMenu's own panels are still going, so they finish under it
		if (RacePresets::GetSingleton()->IsSettling())
			return flags | FUCK::WindowFlags::kPassInputToGame;

		// The pad is this panel's while it's up, as RaceMenu's own Presets tab takes it, and LT and RT are passed on to RaceMenu's tabs
		if (FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad)
			return flags;

		// The game keeps the mouse off the window, so the camera can still be turned beside it
		ImVec2     mouse   = FUCK::GetMousePos();
		const bool hovered = mouse.x <= _lastPos.x + _lastSize.x;

		// Keep the panel's shortcuts available when the mouse is beside it.
		const bool panelShortcut = RaceWidget::CanFocusSearch() && std::ranges::any_of(RACE::Keys::Panels::kPresetKeyboardInput, [](std::uint32_t a_key) {
			return FUCK::IsInputDown(a_key);
		});
		if (!hovered && !panelShortcut && !FUCK::IsAnyItemActive() && !FUCK::IsPopupOpen(nullptr, FUCK::PopupFlags::kAnyPopup))
			flags = flags | FUCK::WindowFlags::kPassInputToGame;

		return flags;
	}

	// RaceMenu's slider panel's width, with a little room, and never too narrow for the cards
	ImVec2 GetDefaultSize() const override
	{
		const ImVec2 display = FUCK::GetDisplaySize();
		const float  edge    = RaceCamera::GetSingleton()->GetSliderPanelEdge() + FUCK::Scale(16.0f);
		return ImVec2(std::clamp(edge, FUCK::Scale(MIN_WIDTH), display.x * 0.6f), display.y);
	}

private:
	static constexpr float  MIN_WIDTH     = 380.0f;  // at 1080p
	static constexpr double SLIDE_SECONDS = 0.5;     // kFadeIn's

	double _openedAt = 0.0;
	ImVec2 _lastPos{};
	ImVec2 _lastSize{};
};

// A checkbox by itself on the Presets tab, or above the replacement menu's color picker, to swap the menu's own for ours and back
class RacePresetsToggleWindow : public FUCK::IWindow, public REX::Singleton<RacePresetsToggleWindow>
{
public:
	const char* Id() const override { return "RACE_PresetsToggle"; }
	const char* Title() const override { return "$RACE_ReplacePresets"_T; }

	void Draw() override
	{
		// Its right edge in line with the replacement menu's preset preview, centred between its tabs and the preview
		const float right = FUCK::GetDisplaySize().x - FUCK::Scale(INSET_X);
		_lastSize         = FUCK::GetWindowSize();
		_lastPos          = ImVec2(right - _lastSize.x, FUCK::Scale(CENTRE_Y) - _lastSize.y * 0.5f);
		FUCK::SetWindowPos(_lastPos);

		// RB takes the pad to it, as it does to the widget
		const bool rbDown = FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad && FUCK::IsInputDown(RACE::Keys::kGP_RB);
		if (rbDown && (!_wasRbDown || FUCK::IsWindowAppearing())) {
			FUCK::SetWindowFocus();
			_focusAsk = true;
		}
		_wasRbDown = rbDown;
		if (_focusAsk && FUCK::IsWindowFocused(0)) {
			FUCK::SetKeyboardFocusHere(0);
			FUCK::SetNavCursorVisible(true);
			_focusAsk = false;
		}

		if (RaceWidget::GetSingleton()->IsPresetsToggleShown())
			RaceWidget::GetSingleton()->UpdateState();

		FUCK::PushScale(RaceWidget::BASE_SCALE);
		auto*      settings = RaceSettings::GetSingleton();
		const bool colors   = RaceWidget::GetSingleton()->IsColorsToggleShown();
		bool&      presets  = OpenRaceMenuCompat::IsActive() ? settings->widget.replaceOpenPresets : settings->widget.replacePresets;
		if (colors ? FUCK::Checkbox("$RACE_ReplaceOpenColors"_T, &settings->widget.replaceOpenColors, false, true) :
		             FUCK::Checkbox("$RACE_ReplacePresets"_T, &presets, false, true))
			settings->Save();
		FUCK::PopScale();
	}

	bool IsOpen() const override
	{
		return (RaceWidget::GetSingleton()->IsPresetsToggleShown() || RaceWidget::GetSingleton()->IsColorsToggleShown()) &&
		       !RacePresets::GetSingleton()->IsHeadImportDialogOpen();
	}
	void SetOpen(bool) override {}

	FUCK::WindowFlags GetFlags() const override
	{
		const auto flags = FUCK::WindowFlags::kNoDecoration       |
		                   FUCK::WindowFlags::kNoBackground       |
		                   FUCK::WindowFlags::kAutoResize         |
		                   FUCK::WindowFlags::kNoResize           |
		                   FUCK::WindowFlags::kNoMove             |
		                   FUCK::WindowFlags::kCustomPosition     |
		                   FUCK::WindowFlags::kIgnoreUserScale    |
		                   FUCK::WindowFlags::kNoFocusOnAppearing ;

		// The menu has uses of its own for RB, so it doesn't get the pad while it's held
		if (FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad)
			return FUCK::IsInputDown(RACE::Keys::kGP_RB) ? flags : flags | FUCK::WindowFlags::kPassInputToGame;

		const ImVec2 mouse   = FUCK::GetMousePos();
		const bool   hovered = mouse.x >= _lastPos.x && mouse.x <= _lastPos.x + _lastSize.x &&
		                       mouse.y >= _lastPos.y && mouse.y <= _lastPos.y + _lastSize.y;
		return hovered ? flags : flags | FUCK::WindowFlags::kPassInputToGame;
	}

private:
	static constexpr float INSET_X  = 65.0f;  // from the screen's right edge, at 1080p
	static constexpr float CENTRE_Y = 90.0f;  // from its top edge

	bool   _wasRbDown = false;
	bool   _focusAsk  = false;
	ImVec2 _lastPos{};
	ImVec2 _lastSize{};
};

// The part picker, docked where RaceMenu's slider list is, as the Presets panel is. It takes all input while it's up, as RaceMenu's
// own parts panel does, so the list beneath can't move and Esc doesn't reach RaceMenu
class RacePartPickerWindow : public FUCK::IWindow, public REX::Singleton<RacePartPickerWindow>
{
public:
	const char* Id() const override { return "RACE_PartPicker"; }
	const char* Title() const override { return "$RACE_PartsTitle"_T; }

	void Draw() override
	{
		if (RaceWidget::GetSingleton()->IsJournalOpen())
			return;

		// Fading in and out in place, quickly (kFadeInQuick), as RaceMenu's own parts panel does
		const ImVec2 display = FUCK::GetDisplaySize();
		if (FUCK::IsWindowAppearing())
			FUCK::SetWindowFocus();
		FUCK::SetWindowSize(ImVec2(GetDefaultSize().x, display.y));
		FUCK::SetWindowPos(ImVec2(0.0f, 0.0f));

		RacePartPicker::GetSingleton()->Draw();
	}

	bool IsOpen() const override
	{
		const auto* widget = RaceWidget::GetSingleton();
		return !widget->IsSystemMenuTakingInput() && widget->IsActive() && RacePartPicker::GetSingleton()->IsOpen();
	}

	// Closed by FUCK, it puts the part back as a cancel does
	void SetOpen(bool a_open) override
	{
		if (!a_open && !RaceWidget::GetSingleton()->IsJournalOpen())
			RacePartPicker::GetSingleton()->Cancel();
	}

	FUCK::WindowFlags GetFlags() const override
	{
		const auto flags = FUCK::WindowFlags::kNoDecoration    |
		                   FUCK::WindowFlags::kNoMove          |
		                   FUCK::WindowFlags::kNoResize        |
		                   FUCK::WindowFlags::kCustomPosition  |
		                   FUCK::WindowFlags::kIgnoreUserScale;
		return RaceWidget::GetSingleton()->IsJournalOpen() ?
		           flags :
		           flags | FUCK::WindowFlags::kFadeInQuick | FUCK::WindowFlags::kWASDNavigation | FUCK::WindowFlags::kEActivate;
	}

	// As wide as the Presets panel, RaceMenu's slider panel with a little room
	ImVec2 GetDefaultSize() const override
	{
		const ImVec2 display = FUCK::GetDisplaySize();
		const float  edge    = RaceCamera::GetSingleton()->GetSliderPanelEdge() + FUCK::Scale(16.0f);
		return ImVec2(std::clamp(edge, FUCK::Scale(MIN_WIDTH), display.x * 0.6f), display.y);
	}

private:
	static constexpr float MIN_WIDTH = 380.0f;  // at 1080p
};

namespace FUCK_Register
{
	inline void Install()
	{
		RaceSettings::GetSingleton()->Load();

		RaceAnimManager::GetSingleton()->Initialize();
		RaceEquipManager::GetSingleton()->Initialize();
		RaceLightManager::GetSingleton()->Initialize();
		RaceWidget::GetSingleton()->Initialize();
		RacePresets::GetSingleton()->Initialize();

		FUCK::RegisterWindow(RaceWidgetWindow::GetSingleton());
		FUCK::RegisterWindow(RaceEquipWindow::GetSingleton());
		FUCK::RegisterWindow(RaceLightWindow::GetSingleton());
		FUCK::RegisterWindow(RacePresetsWindow::GetSingleton());
		FUCK::RegisterWindow(RacePresetsToggleWindow::GetSingleton());
		FUCK::RegisterWindow(RacePartPickerWindow::GetSingleton());
	}
}
