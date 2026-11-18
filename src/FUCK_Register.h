#pragma once

#include "RACE-Anims.h"
#include "RACE-Camera.h"
#include "RACE-Equip.h"
#include "RACE-Inputs.h"
#include "RACE-Light.h"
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
		if (!a_event)
			return false;

		// Defer Escape handling to the main framework if open.
		if (FUCK::IsMenuOpen())
			return false;

		auto        inputEvents      = static_cast<RE::InputEvent* const*>(a_event);
		static bool s_eatingEscape   = false;
		static bool s_pendingJournal = false;

		// Escape on keyboard, Start on controller. Start is always ours, so the game can't open the journal as well
		const auto isBackOut = [](const RE::ButtonEvent* a_btn) {
			switch (a_btn->GetDevice()) {
			case RE::INPUT_DEVICE::kKeyboard:
				return a_btn->GetIDCode() == RACE::Keys::kKB_Esc;
			case RE::INPUT_DEVICE::kGamepad:
				// The event carries the controller's own button code, not FUCK's kGP_Start
				return a_btn->GetIDCode() == static_cast<uint32_t>(RE::BSWin32GamepadDevice::Key::kStart);
			default:
				return false;
			}
		};

		auto widget    = RaceWidget::GetSingleton();
		bool isRSM     = widget->IsRaceMenuOpen() && !widget->IsFittingRoomOpen() && widget->IsVisible();
		bool isJournal = widget->IsJournalOpen();

		for (auto event = *inputEvents; event; event = event->next) {
			auto btn = event->AsButtonEvent();
			if (!btn || !isBackOut(btn))
				continue;

			// Trap Escape to close panels or open Journal.
			if (btn->IsDown()) {
				if (!s_eatingEscape && isRSM && !isJournal) {
					auto equipMgr = RaceEquipManager::GetSingleton();
					auto lightMgr = RaceLightManager::GetSingleton();

					if (FUCK::IsPopupOpen(nullptr, FUCK::PopupFlags::kAnyPopup)) {
						// Let ImGui handle it.
					} else if (equipMgr->IsWindowOpen() || lightMgr->IsWindowOpen() || widget->HasOpenPanels()) {
						// Close open child panels.
						equipMgr->SetWindowOpen(false);
						lightMgr->SetWindowOpen(false);
						widget->CloseSettings();
					} else {
						// Open Journal on release.
						s_pendingJournal = true;
					}

					s_eatingEscape = true;
					return true;
				}
			} else {
				s_eatingEscape = false;

				if (btn->IsUp() && s_pendingJournal) {
					s_pendingJournal = false;
					if (isRSM && !isJournal) {
						RE::UIMessageQueue::GetSingleton()->AddMessage(RE::JournalMenu::MENU_NAME, RE::UI_MESSAGE_TYPE::kShow, nullptr);
					}
					return true;
				}
			}
		}
		return false;
	}

	void Draw() override
	{
		RaceWidget::GetSingleton()->Draw();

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
		return RaceWidget::GetSingleton()->IsOpen();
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
		return RaceEquipManager::GetSingleton()->IsWindowOpen() && RaceWidget::GetSingleton()->IsVisible();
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
		return RaceLightManager::GetSingleton()->IsWindowOpen() && RaceWidget::GetSingleton()->IsVisible();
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
		// Docked on the left at full height, as wide as RaceMenu's own panel, so a theme that widens it widens this too
		const ImVec2 display = FUCK::GetDisplaySize();
		const float  width   = GetDefaultSize().x;

		// Slides in from the left as it opens, as a menu panel does, easing to a stop
		constexpr double SLIDE_SECONDS = 0.25;
		if (FUCK::IsWindowAppearing())
			_openedAt = FUCK::GetTime();
		const float t     = static_cast<float>(std::clamp((FUCK::GetTime() - _openedAt) / SLIDE_SECONDS, 0.0, 1.0));
		const float eased = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);

		FUCK::SetWindowSize(ImVec2(width, display.y));
		FUCK::SetWindowPos(ImVec2(-width * (1.0f - eased), 0.0f));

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

		// The game keeps the mouse off the window, so the camera can still be turned beside it
		ImVec2 mouse   = FUCK::GetMousePos();
		bool   hovered = mouse.x <= _lastPos.x + _lastSize.x;
		if (!hovered && !FUCK::IsAnyItemActive() && !FUCK::IsPopupOpen(nullptr, FUCK::PopupFlags::kAnyPopup))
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
	static constexpr float MIN_WIDTH = 380.0f;  // at 1080p

	double _openedAt = 0.0;
	ImVec2 _lastPos{};
	ImVec2 _lastSize{};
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
	}
}
