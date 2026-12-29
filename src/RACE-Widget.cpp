#include "FUCK_Register.h"

#include "API/IconsFontAwesome6.h"

#include "RACE-Anims.h"
#include "RACE-Camera.h"
#include "RACE-ColorPicker.h"
#include "RACE-Compat.h"
#include "RACE-Equip.h"
#include "RACE-Inputs.h"
#include "RACE-Light.h"
#include "RACE-PartPicker.h"
#include "RACE-Presets.h"
#include "RACE-Reference.h"
#include "RACE-Settings.h"
#include "RACE-Widget.h"

namespace
{
	WidgetSettings& Prefs() { return RaceSettings::GetSingleton()->widget; }

	float GamepadEquipIndent(float a_width)
	{
		return FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad && RaceEquipManager::GetSingleton()->HasItems() ?
		           a_width * 0.5f : 0.0f;
	}

	// RaceMenu fades modeSelect out whenever a full-screen panel takes over (name entry, colour field, overlays)
	bool IsModeSelectFaded(const RE::GFxValue& a_menuInstance)
	{
		RE::GFxValue modeSelect;
		if (!a_menuInstance.GetMember("modeSelect", &modeSelect) || !modeSelect.IsDisplayObject())
			return false;

		// If the Alpha flag is set, evaluate the fade. Otherwise, it is 100% visible.
		RE::GFxValue::DisplayInfo dinfo;
		return modeSelect.GetDisplayInfo(&dinfo) &&
		       dinfo.IsFlagSet(RE::GFxValue::DisplayInfo::Flag::kAlpha) && dinfo.GetAlpha() < 50.0;
	}

	// Retain the last valid tab while Scaleform is rebuilding its controls
	int ReadMode(RE::GFxValue& a_menuInstance)
	{
		RE::GFxValue modeSelect, mode;
		if (!a_menuInstance.GetMember("modeSelect", &modeSelect) || !modeSelect.IsObject() ||
			!modeSelect.Invoke("getMode", &mode, nullptr, 0) || !mode.IsNumber())
			return -1;
		return static_cast<int>(mode.GetNumber());
	}

	// RaceMenu's part picker, opened with E over a part's slider in newer RaceMenus, and missing from older ones
	bool IsPartsPanelOpen(const RE::GFxValue& a_menuInstance)
	{
		RE::GFxValue panel, visible;
		return a_menuInstance.GetMember("partsPanel", &panel) && panel.IsDisplayObject() && panel.GetMember("_visible", &visible) &&
		       visible.IsBool() && visible.GetBool();
	}

	// What's done to RaceMenu's own menu in OnAdvanceMovie, as far as it applies to this one
	void InstallOpenRaceMenuHooks(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu)
	{
		RE::GFxValue camera, original;
		if (a_menu.HasMember("FUCK_HooksApplied") || !a_menu.GetMember("camera", &camera) || !camera.IsObject())
			return;

		class ZoomHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params&) override { RaceCamera::GetSingleton()->ToggleQuickZoom(); }
		};
		RE::GFxValue zoom;
		a_movie->CreateFunction(&zoom, new ZoomHandler());
		camera.SetMember("toggleZoom", zoom);

		// Ctrl is FUCK's camera modifier, and Sneak by default, which is the light's key here
		if (camera.GetMember("toggleLight", &original) && original.IsObject()) {
			class LightHandler : public RE::GFxFunctionHandler
			{
			public:
				void Call(Params& a_params) override
				{
					if (FUCK::GetInputDevice() != FUCK::InputDevice::kGamepad && FUCK::IsModifierPressed(FUCK::Modifier::kCtrl))
						return;
					if (a_params.thisPtr)
						a_params.thisPtr->Invoke("FUCK_origToggleLight", a_params.retVal, a_params.args, a_params.argCount);
				}
			};
			camera.SetMember("FUCK_origToggleLight", original);
			RE::GFxValue light;
			a_movie->CreateFunction(&light, new LightHandler());
			camera.SetMember("toggleLight", light);
		}

		// Its camera tab goes to our controls, as RaceMenu's does, without its list of offsets or its own moves
		class CameraRenderHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				RE::GFxValue menu, ui, settings;
				if (a_params.thisPtr && a_params.thisPtr->GetMember("menu", &menu) && menu.GetMember("ui", &ui) && ui.GetMember("settings", &settings))
					settings.SetMember("_visible", RE::GFxValue(false));
			}
		};
		class CameraKeyHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				constexpr std::array KEYS{ "up"sv, "down"sv, "left"sv, "right"sv, "enter"sv, "tab"sv, "gamepad_A"sv, "gamepad_B"sv };

				RE::GFxValue nav;
				const bool   isNav = a_params.argCount > 0 && a_params.args[0].GetMember("navEquivalent", &nav) && nav.IsString() &&
				                   std::ranges::contains(KEYS, std::string_view(nav.GetString()));
				const std::string_view control = a_params.argCount > 1 && a_params.args[1].IsString() ? a_params.args[1].GetString() : "";
				if (a_params.retVal)
					*a_params.retVal = RE::GFxValue(isNav || control == "Activate" || control == "Sprint");
			}
		};
		class CameraResetHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params&) override { RaceCamera::GetSingleton()->ResetOffsets(); }
		};
		class NothingHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params&) override {}
		};
		const auto replace = [&](const char* a_method, RE::GFxFunctionHandler* a_handler) {
			RE::GFxValue function;
			a_movie->CreateFunction(&function, a_handler);
			camera.SetMember(a_method, function);
		};
		replace("render", new CameraRenderHandler());
		replace("handleKey", new CameraKeyHandler());
		replace("reset", new CameraResetHandler());
		replace("zoom", new NothingHandler());

		// Its bottom bar without the light too. The control is what tells it apart, as the text is translated by now
		if (a_menu.GetMember("addHint", &original) && original.IsObject()) {
			class HintHandler : public RE::GFxFunctionHandler
			{
			public:
				void Call(Params& a_params) override
				{
					RE::GFxValue controls, name;
					const bool   isLight = a_params.argCount > 1 && a_params.args && a_params.args[1].IsObject() &&
					                     a_params.args[1].GetMember("controls", &controls) && controls.IsObject() &&
					                     controls.GetMember("name", &name) && name.IsString() && std::string_view(name.GetString()) == "Sneak";
					const bool   isPad = FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad;
					if (isLight && !isPad)
						return;

					// The camera tab's buttons as they are for our controls there, where B no longer goes back
					RE::GFxValue mode, keyCode;
					if (isPad && a_params.thisPtr && a_params.thisPtr->GetMember("mode", &mode) && mode.IsNumber() && mode.GetNumber() == 2.0 &&
						controls.IsObject()) {
						constexpr double PAD_L3 = 272.0, PAD_LB = 274.0, PAD_B = 277.0;

						const std::string_view control = name.IsString() ? name.GetString() : "";
						if (control == "Cancel")
							return;
						const bool isSecondary = controls.GetMember("keyCode", &keyCode) && keyCode.IsNumber() && keyCode.GetNumber() == PAD_L3;
						if (isSecondary || control == "Wait") {
							RE::GFxValue shown;
							a_params.movie->CreateObject(&shown);
							shown.SetMember("keyCode", RE::GFxValue(isSecondary ? PAD_LB : PAD_B));
							a_params.args[1].SetMember("controls", shown);
						}
					}
					if (a_params.thisPtr)
						a_params.thisPtr->Invoke("FUCK_origAddHint", a_params.retVal, a_params.args, a_params.argCount);
				}
			};
			a_menu.SetMember("FUCK_origAddHint", original);
			RE::GFxValue hint;
			a_movie->CreateFunction(&hint, new HintHandler());
			a_menu.SetMember("addHint", hint);
			a_menu.Invoke("bottomHints", nullptr, nullptr, 0);
		}

		// Its race list without the description and skills, and as long as its other lists
		class RaceRowsHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				constexpr double MAX_ROWS = 20.0;

				if (!a_params.thisPtr)
					return;
				if (a_params.retVal && a_params.argCount > 0 && a_params.args[0].IsNumber() && RaceWidget::GetSingleton()->IsRaceStatsHidden() &&
					OpenRaceMenuCompat::IsRaceList(*a_params.thisPtr))
					*a_params.retVal = RE::GFxValue(std::clamp(a_params.args[0].GetNumber(), 1.0, MAX_ROWS));
				else
					a_params.thisPtr->Invoke("FUCK_origRaceRowCount", a_params.retVal, a_params.args, a_params.argCount);
			}
		};
		class RaceDescriptionHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				if (!a_params.thisPtr)
					return;
				if (a_params.argCount > 1 && RaceWidget::GetSingleton()->IsRaceStatsHidden() && OpenRaceMenuCompat::IsRaceList(*a_params.thisPtr)) {
					RE::GFxValue args[2];  // no race, which hides them
					args[0].SetUndefined();
					args[1] = a_params.args[1];
					a_params.thisPtr->Invoke("FUCK_origRenderRaceDescription", a_params.retVal, args, 2);
				} else {
					a_params.thisPtr->Invoke("FUCK_origRenderRaceDescription", a_params.retVal, a_params.args, a_params.argCount);
				}
			}
		};
		const auto wrap = [&](const char* a_method, const char* a_kept, RE::GFxFunctionHandler* a_handler) {
			RE::GFxValue function, kept;
			a_movie->CreateFunction(&function, a_handler);
			if (a_menu.GetMember(a_method, &kept) && kept.IsObject() && a_menu.SetMember(a_kept, kept))
				a_menu.SetMember(a_method, function);
		};
		wrap("raceRowCount", "FUCK_origRaceRowCount", new RaceRowsHandler());
		wrap("renderRaceDescription", "FUCK_origRenderRaceDescription", new RaceDescriptionHandler());
		if (RaceWidget::GetSingleton()->IsRaceStatsHidden())
			a_menu.Invoke("refresh", nullptr, nullptr, 0);

		a_menu.SetMember("FUCK_HooksApplied", RE::GFxValue(true));
	}
}

void RaceWidget::Initialize()
{
	FittingRoomCompat::Detect();

	RaceReferenceManager::GetSingleton()->ScanReferences();

	static FUCK::MenuEventListener listener([](const char* menuName, bool opening) {
		auto             widget = RaceWidget::GetSingleton();
		std::string_view name(menuName);

		if (name == RE::RaceSexMenu::MENU_NAME) {
			widget->_isRaceMenuOpen = opening;
			FeetOfSkyrimCompat::Hold(opening);
			if (opening) {
				widget->_wasActive = true;
				if (auto ui = RE::UI::GetSingleton()) {
					if (auto menu = ui->GetMenu(RE::RaceSexMenu::MENU_NAME)) {
						widget->_cachedRaceMenuMovie = menu->uiMovie.get();
					}
				}
			} else {
				RaceCamera::GetSingleton()->EndSession();
				widget->_cachedRaceMenuMovie = nullptr;
				widget->_currentMode         = -1;
				widget->_mirrorAsk           = false;
				RacePresets::GetSingleton()->OnRaceMenuClose();
				RacePartPicker::GetSingleton()->OnRaceMenuClose();
				OpenRaceMenuCompat::Reset();
			}
		} else if (name == RE::JournalMenu::MENU_NAME) {
			widget->_isJournalOpen = opening;
			if (opening && widget->_isRaceMenuOpen) {
				if (auto ui = RE::UI::GetSingleton()) {
					if (auto jMenuObj = ui->GetMenu(RE::JournalMenu::MENU_NAME); jMenuObj && jMenuObj->uiMovie) {
						if (RE::GFxValue jMenu; jMenuObj->uiMovie->GetVariable(&jMenu, "_root.QuestJournalFader.Menu_mc")) {
							RE::GFxValue args[2]{ RE::GFxValue(2), RE::GFxValue(false) };
							jMenu.Invoke("RestoreSavedSettings", nullptr, args, 2);
						}
					}
				}
			}
		}
	});

	if (FittingRoomCompat::IsPresent()) {
		static FUCK::WindowEventListener winListener([](const char* pluginName, const char* windowId, bool opening) {
			auto widget = RaceWidget::GetSingleton();
			if (std::string_view(pluginName) == "Fitting Room" && std::string_view(windowId) == "OutfitSlotsEditor") {
				widget->_isFittingRoomOpen = opening;
				if (opening) {
					// Latch the setting for this session, so toggling it inside the
					// Fitting Room takes effect next time instead of hiding the widget mid-use
					widget->_fittingRoomVisible = Prefs().showInFittingRoom;

					if (widget->_fittingRoomVisible) {
						widget->_wasActive = true;
						if (Prefs().startFrozen && !widget->_isRaceMenuOpen) {
							RaceAnimManager::GetSingleton()->SetPlayerFrozen(true);
						}
					}
				}
			}
		});
	}
}

ImVec2 RaceWidget::GetDefaultPos()
{
	constexpr float DEFAULT_INSET_X = 7.0f;    // from the screen's right edge, at 1080p
	constexpr float DEFAULT_Y       = 100.0f;  // from the screen's top edge, at 1080p

	// Top-right corner, as the window is right-anchored
	return { FUCK::GetDisplaySize().x - FUCK::Scale(DEFAULT_INSET_X), FUCK::Scale(DEFAULT_Y) };
}

float RaceWidget::GetClusterScale()
{
	// Cached from the widget's own window, so the Equip and Light windows can match it
	constexpr float BASE_SCALE = 0.8f;
	return BASE_SCALE * GetSingleton()->_windowScale;
}

bool RaceWidget::GetMenuInstance(RE::GFxMovieView* a_movie, RE::GFxValue& a_outInstance) const
{
	if (!a_movie)
		return false;

	static const char* s_menuPath = nullptr;

	if (!s_menuPath) {
		if (a_movie->GetVariable(&a_outInstance, "_root.RaceSexMenuBaseInstance.RaceSexPanelsInstance")) {
			s_menuPath = "_root.RaceSexMenuBaseInstance.RaceSexPanelsInstance";
			return true;
		}
		if (a_movie->GetVariable(&a_outInstance, "root1.Menu_mc")) {
			s_menuPath = "root1.Menu_mc";
			return true;
		}
		return false;
	}

	return a_movie->GetVariable(&a_outInstance, s_menuPath);
}

void RaceWidget::OnAdvanceMovie(RE::RaceSexMenu* a_menu)
{
	// Check for Done's confirmation box
	auto ui           = RE::UI::GetSingleton();
	_isConfirmingDone = ui && ui->IsMenuOpen(RE::MessageBoxMenu::MENU_NAME);

	RaceLightManager::GetSingleton()->OnAdvanceMovie();

	if (OpenRaceMenuBackendCompat::IsPresent())
		return;

	if (a_menu && a_menu->uiMovie) {
		RE::GFxValue menuInstance;
		if (GetMenuInstance(a_menu->uiMovie.get(), menuInstance)) {
			UpdateNameEntryLock(menuInstance);

			RE::GFxValue openRaceMenu;
			const bool   isOpenRaceMenu = OpenRaceMenuCompat::GetMenu(a_menu->uiMovie.get(), openRaceMenu);

			const int mode = isOpenRaceMenu ? OpenRaceMenuCompat::Update(openRaceMenu, Prefs().replaceOpenPresets) : ReadMode(menuInstance);
			if (mode >= 0) {
				const int previousMode = _currentMode.exchange(mode);
				if (mode == 3 && previousMode != 3)
					_mirrorAsk = true;
			}
			const int currentMode = GetCurrentMode();

			if (isOpenRaceMenu) {
				if (mode >= 0) {
					InstallOpenRaceMenuHooks(a_menu->uiMovie.get(), openRaceMenu);
					if (SKEE64Compat::IsPresent()) {
						RacePresets::GetSingleton()->InstallHooks(a_menu->uiMovie.get(), openRaceMenu);
						RacePresets::GetSingleton()->OnAdvanceMovie(a_menu->uiMovie.get(), openRaceMenu, currentMode);
						RaceColorPicker::GetSingleton()->InstallOpenHooks(a_menu->uiMovie.get(), openRaceMenu);
						RaceColorPicker::GetSingleton()->OnAdvanceOpenMenu(openRaceMenu);
					}
				}
				return;
			}

			if (SKEE64Compat::IsPresent()) {
				if (!menuInstance.HasMember("FUCK_HooksApplied")) {
					// Hijack Quick Zoom
					class ZoomHandler : public RE::GFxFunctionHandler
					{
					public:
						void Call(Params& a_params) override
						{
							if (RaceCamera::GetSingleton()->ToggleQuickZoom() && a_params.thisPtr) {
								RE::GFxValue bPlayerZoom;
								if (a_params.thisPtr->GetMember("bPlayerZoom", &bPlayerZoom)) {
									a_params.thisPtr->SetMember("bPlayerZoom", RE::GFxValue(!bPlayerZoom.GetBool()));
								}
								a_params.thisPtr->Invoke("updateBottomBar", nullptr, nullptr, 0);
							}
						}
					};
					RE::GFxValue zoomFunc;
					a_menu->uiMovie->CreateFunction(&zoomFunc, new ZoomHandler());
					menuInstance.SetMember("onZoomClicked", zoomFunc);

					// Neuter Camera Editor Input
					class CameraEditorInputHandler : public RE::GFxFunctionHandler
					{
					public:
						void Call(Params& a_params) override
						{
							if (a_params.retVal) {
								*a_params.retVal = RE::GFxValue(false);
							}
						}
					};
					RE::GFxValue cameraEditor;
					if (menuInstance.GetMember("cameraEditor", &cameraEditor) && cameraEditor.IsObject()) {
						RE::GFxValue dummyFunc;
						a_menu->uiMovie->CreateFunction(&dummyFunc, new CameraEditorInputHandler());
						cameraEditor.SetMember("handleInput", dummyFunc);

						// Sync initial movement rate to FUCK framework on load
						cameraEditor.SetMember("movementRate", RE::GFxValue(RaceCamera::GetSingleton()->GetCameraRate()));
					}

					// Intercept ShowRaceDescription to collapse stats and extend the list
					RE::GFxValue origShowRaceDesc;
					if (menuInstance.GetMember("ShowRaceDescription", &origShowRaceDesc) && origShowRaceDesc.IsObject()) {
						menuInstance.SetMember("FUCK_origShowRaceDescription", origShowRaceDesc);

						class ShowRaceDescHandler : public RE::GFxFunctionHandler
						{
						public:
							void Call(Params& a_params) override
							{
								if (a_params.argCount > 0 && a_params.thisPtr) {
									bool show = a_params.args[0].GetBool();
									if (RaceWidget::GetSingleton()->IsRaceStatsHidden()) {
										show = false;
									}
									RE::GFxValue arg(show);
									a_params.thisPtr->Invoke("FUCK_origShowRaceDescription", a_params.retVal, &arg, 1);
								}
							}
						};

						RE::GFxValue newShowRaceDesc;
						a_menu->uiMovie->CreateFunction(&newShowRaceDesc, new ShowRaceDescHandler());
						menuInstance.SetMember("ShowRaceDescription", newShowRaceDesc);
					}

					RaceColorPicker::GetSingleton()->InstallHooks(a_menu->uiMovie.get(), menuInstance);
					RacePresets::GetSingleton()->InstallHooks(a_menu->uiMovie.get(), menuInstance);
					RacePartPicker::GetSingleton()->InstallHooks(a_menu->uiMovie.get(), menuInstance);

					menuInstance.SetMember("FUCK_HooksApplied", RE::GFxValue(true));
				}

				RaceColorPicker::GetSingleton()->OnAdvanceMovie(a_menu->uiMovie.get(), menuInstance);
				RacePresets::GetSingleton()->OnAdvanceMovie(a_menu->uiMovie.get(), menuInstance, currentMode);
				RacePartPicker::GetSingleton()->OnAdvanceMovie(a_menu, a_menu->uiMovie.get(), menuInstance);

				if (currentMode == 3 && !IsJournalOpen()) {
					RE::GFxValue vertexEditor;
					if (menuInstance.GetMember("vertexEditor", &vertexEditor) && vertexEditor.IsObject()) {
						// Mark the foreground clip so the handler is installed only once for each wireframe
						RE::GFxValue wireframeDisplay, foreground, original;
						if (vertexEditor.GetMember("wireframeDisplay", &wireframeDisplay) &&
							wireframeDisplay.GetMember("foreground", &foreground) && foreground.IsObject() &&
							!foreground.HasMember("FUCK_origBeginRotateMesh") &&
							foreground.GetMember("beginRotateMesh", &original) && original.IsObject()) {
							class BeginRotateHandler : public RE::GFxFunctionHandler
							{
							public:
								void Call(Params& a_params) override
								{
									if (!RaceWidget::GetSingleton()->IsWireframeFrozen() && a_params.thisPtr)
										a_params.thisPtr->Invoke("FUCK_origBeginRotateMesh", a_params.retVal, a_params.args, a_params.argCount);
								}
							};

							if (foreground.SetMember("FUCK_origBeginRotateMesh", original)) {
								RE::GFxValue handler;
								a_menu->uiMovie->CreateFunction(&handler, new BeginRotateHandler());
								foreground.SetMember("beginRotateMesh", handler);
								foreground.SetMember("onPressAux", handler);
							}
						}
					}
					if (_mirrorAsk.exchange(false))
						ApplyMirrorLock();
				}
			}

			// Leaves RaceMenu's light toggle out of the bottom bar on mouse and keyboard, as Ctrl is FUCK's camera modifier.
			// Skipped as it's added, so every theme lays out the rest as normal
			RE::GFxValue navPanel;
			if (menuInstance.GetMember("navPanel", &navPanel) && navPanel.IsObject() && !navPanel.HasMember("FUCK_origAddButton")) {
				RE::GFxValue origAddButton;
				if (navPanel.GetMember("addButton", &origAddButton) && origAddButton.IsObject()) {
					class AddButtonHandler : public RE::GFxFunctionHandler
					{
					public:
						void Call(Params& a_params) override
						{
							if (!a_params.thisPtr || a_params.argCount < 1 || !a_params.args)
								return;

							// RaceMenu then adds a click listener to the button it's given, which does nothing when there's none
							RE::GFxValue text;
							const bool   isLight = a_params.args[0].GetMember("text", &text) && text.IsString() && std::string_view(text.GetString()).starts_with("$Light");
							if (isLight && FUCK::GetInputDevice() != FUCK::InputDevice::kGamepad)
								return;

							a_params.thisPtr->Invoke("FUCK_origAddButton", a_params.retVal, a_params.args, a_params.argCount);
						}
					};

					navPanel.SetMember("FUCK_origAddButton", origAddButton);

					RE::GFxValue addButton;
					a_menu->uiMovie->CreateFunction(&addButton, new AddButtonHandler());
					navPanel.SetMember("addButton", addButton);

					// The bar is already built, so build it again without the light. RaceMenu rebuilds it itself when the device changes
					menuInstance.Invoke("updateBottomBar", nullptr, nullptr, 0);
				}
			}

			// Its key too, Sneak (Ctrl), on every tab. Given a control no key matches, as RaceMenu sets it again on a change of device
			if (FUCK::GetInputDevice() != FUCK::InputDevice::kGamepad) {
				RE::GFxValue lightControl, keyCode;
				if (menuInstance.GetMember("_lightControl", &lightControl) && lightControl.IsObject() && lightControl.GetMember("keyCode", &keyCode) &&
					!keyCode.IsUndefined()) {
					RE::GFxValue none;
					a_menu->uiMovie->CreateObject(&none);
					menuInstance.SetMember("_lightControl", none);
				}
			}
		}
	}
}

void RaceWidget::UpdateNameEntryLock(const RE::GFxValue& a_menuInstance)
{
	RE::GFxValue textEntry, isVisible;
	bool         isEntryShown = a_menuInstance.GetMember("textEntry", &textEntry) && textEntry.IsObject() &&
	                    textEntry.GetMember("_visible", &isVisible) && isVisible.GetBool();

	if (isEntryShown) {
		_isNameEntry = true;
	} else if (_isNameEntry) {
		// Keep the lock until modeSelect fades back in, as accepting a name hides the field a moment before the menu closes
		_isNameEntry = IsModeSelectFaded(a_menuInstance);
	}
}

bool RaceWidget::IsSystemMenuTakingInput() const
{
	if (_isJournalOpen)
		return true;

	// The Journal can leave the stack before RaceMenu closes during a load.
	auto ui = RE::UI::GetSingleton();
	return ui && (ui->closingAllMenus || ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME));
}

bool RaceWidget::IsPresetsToggleShown() const
{
	return _isRaceMenuOpen && !_isFittingRoomOpen && !IsSystemMenuTakingInput() && !_uiHidden && OpenRaceMenuCompat::IsOnPresetsTab() &&
	       !(Prefs().replaceOpenPresets && FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad);
}

bool RaceWidget::IsColorsToggleShown() const
{
	return _isRaceMenuOpen && !_isFittingRoomOpen && !IsSystemMenuTakingInput() && !_uiHidden && SKEE64Compat::IsPresent() &&
	       OpenRaceMenuCompat::IsColorOpen() && !(Prefs().replaceOpenColors && FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad);
}

bool RaceWidget::IsOpen() const
{
	bool isActive = IsActive();

	if (!isActive && _wasActive) {
		auto* self        = const_cast<RaceWidget*>(this);
		auto  animManager = RaceAnimManager::GetSingleton();

		animManager->InvalidateIdles();
		self->_lastLayoutSize    = {};
		self->_lastMode          = -1;
		self->_uiHidden          = false;
		self->_showSettings      = false;
		self->_showLightSettings = false;
		self->_isNameEntry       = false;
		self->_wasActive         = false;

		if (animManager->IsFrozen()) {
			animManager->SetPlayerFrozen(false);
		}

		RaceEquipManager::GetSingleton()->RestoreEquipped();
		RaceEquipManager::GetSingleton()->Clear();

		RaceLightManager::GetSingleton()->SetWindowOpen(false);
		RaceReferenceManager::GetSingleton()->CloseAllWindows();
	}

	// Steps aside for Menu Studio's settings in the Fitting Room, where the two would overlap. Only hidden, so the session carries on
	const bool stepAside = _isFittingRoomOpen && !_isRaceMenuOpen && MenuStudioCompat::IsSettingsOpen();
	return isActive && !IsSystemMenuTakingInput() && !stepAside;
}

bool RaceWidget::IsOnRaceTab() const
{
	if (GetCurrentMode() != 0 || !_cachedRaceMenuMovie)
		return false;

	RE::GFxValue menuInstance;
	if (OpenRaceMenuCompat::IsActive())
		return OpenRaceMenuCompat::GetMenu(_cachedRaceMenuMovie, menuInstance) && OpenRaceMenuCompat::IsRaceList(menuInstance);
	if (GetMenuInstance(_cachedRaceMenuMovie, menuInstance)) {
		RE::GFxValue categoryList, selectedEntry, filterFlag;
		if (menuInstance.GetMember("categoryList", &categoryList) &&
			categoryList.GetMember("selectedEntry", &selectedEntry) &&
			selectedEntry.GetMember("flag", &filterFlag) &&
			filterFlag.IsNumber()) {
			return static_cast<int>(filterFlag.GetNumber()) == 2;  // CATEGORY_RACE
		}
	}
	return false;
}

void RaceWidget::Draw()
{
	_windowScale = FUCK::GetWindowScale();

	if (_isRaceMenuOpen && OpenRaceMenuBackendCompat::IsPresent()) {
		FUCK::PushFontScaled(FUCK::GetFont(FUCK::Font::kLarge), 1.5f * GetClusterScale());
		FUCK::TextColored(ImVec4(1.0f, 0.1f, 0.1f, 1.0f), "%s", "$RACE_BackendNotSupported"_T);
		FUCK::PopFont();
		return;
	}

	RaceColorPicker::GetSingleton()->CommitRecent();

	int currentMode = GetCurrentMode();

	auto animManager = RaceAnimManager::GetSingleton();
	if (!animManager->AreIdlesValid()) {
		animManager->UpdateValidIdles();
	}

	RE::GFxValue menuInstance;
	bool         hasMenu = _cachedRaceMenuMovie && GetMenuInstance(_cachedRaceMenuMovie, menuInstance);

	// Stay up for our picker while RaceMenu's colour field fades modeSelect out, and for the part's colour while a part's picked, in
	// RaceMenu's parts panel or ours
	bool showColor = RaceColorPicker::GetSingleton()->IsFieldOpen();
	bool partColor = !showColor && RaceColorPicker::GetSingleton()->HasPartColor();

	const bool openColor = OpenRaceMenuCompat::IsActive() && RaceColorPicker::GetSingleton()->IsStandingIn();

	if (OpenRaceMenuCompat::IsActive()) {
		_isMenuFaded      = OpenRaceMenuCompat::IsPanelOpen() && !openColor;
		_isPartsPanelOpen = OpenRaceMenuCompat::IsPartsPanelOpen();
	} else {
		_isMenuFaded      = hasMenu && !showColor && !partColor && IsModeSelectFaded(menuInstance);
		_isPartsPanelOpen = _isMenuFaded && (IsPartsPanelOpen(menuInstance) || RacePartPicker::GetSingleton()->IsOpen());
	}

	if (currentMode != _lastMode) {
		if (hasMenu && !OpenRaceMenuCompat::IsActive()) {
			SKEE64Compat::OnModeChanged(currentMode, _lastMode, menuInstance);
		}
		if (_lastMode == -1 && Prefs().startFrozen) {
			animManager->SetPlayerFrozen(true);
		}

		_lastMode = currentMode;
	}

	static bool s_f11Pressed = false;
	static bool s_l3Pressed  = false;
	static bool s_r3Pressed  = false;

	bool f11Down = FUCK::IsInputDown(RACE::Keys::kKB_F11);
	bool l3Down  = FUCK::IsInputDown(RACE::Keys::kGP_L3);
	bool r3Down  = FUCK::IsInputDown(RACE::Keys::kGP_R3);
	bool rbDown  = FUCK::IsInputDown(RACE::Keys::kGP_RB);

	bool toggleTriggered = (f11Down && !s_f11Pressed && FUCK::IsModifierPressed(FUCK::Modifier::kShift)) ||
	                       (rbDown && l3Down && !s_l3Pressed);

	if (rbDown && r3Down && !s_r3Pressed) {
		if (auto menuControls = RE::MenuControls::GetSingleton()) {
			menuControls->QueueScreenshot();
		}
	}

	if (toggleTriggered) {
		_uiHidden = !_uiHidden;
		if (hasMenu) {
			RE::GFxValue root;
			if (_cachedRaceMenuMovie->GetVariable(&root, "_root")) {
				root.SetMember("_visible", RE::GFxValue(!_uiHidden));
			}
		}
	}
	s_f11Pressed = f11Down;
	s_l3Pressed  = l3Down;
	s_r3Pressed  = r3Down;

	if (!IsVisible()) {
		// Keep the right anchor in place while RaceMenu fades out its sliders and prepares the picker
		if (_isMenuFaded)
			FUCK::Dummy(_lastLayoutSize);
		return;
	}

	if (animManager->IsFrozen()) {
		auto player = RE::PlayerCharacter::GetSingleton();
		if (player && player->GetActorRuntimeData().boolFlags.all(RE::Actor::BOOL_FLAGS::kShouldAnimGraphUpdate)) {
			animManager->SetPlayerFrozen(false);
		}
	}

	bool isGamepad = FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad;
	auto eqManager = RaceEquipManager::GetSingleton();
	eqManager->Update();

	auto lightManager = RaceLightManager::GetSingleton();
	lightManager->Update();

	float clusterScale = GetClusterScale();
	float baseWidth    = FUCK::Scale(360.0f * clusterScale);

	FUCK::PushScale(clusterScale);

	FUCK::BeginGroup();

	float pad = FUCK::Scale(15.0f);

	FUCK::Dummy(ImVec2(0.0f, pad));

	FUCK::Indent(pad);
	FUCK::BeginGroup();
	if (_isFittingRoomOpen) {
		DrawFittingRoomPanel();
	} else if (showColor || partColor || openColor) {
		// RB held gives the pad to the colour panel, as it does the main one. Only the window, as focusing the colour field would start
		// typing into its first channel
		(void)UpdateGamepadFocus();
		const float equipIndent = GamepadEquipIndent(baseWidth);
		if (equipIndent > 0.0f)
			FUCK::Indent(equipIndent);
		if (openColor)
			RaceColorPicker::GetSingleton()->DrawOpenColor(baseWidth);
		else
			showColor ? RaceColorPicker::GetSingleton()->Draw(baseWidth) : RaceColorPicker::GetSingleton()->DrawPartColor(baseWidth);
		DrawCameraHelpMarkerSpace();
		if (equipIndent > 0.0f)
			FUCK::Unindent(equipIndent);
	} else if (currentMode == 3) {
		if (!isGamepad) {
			DrawSculptPanel();
		}
	} else {
		DrawMainPanel();
	}
	FUCK::EndGroup();
	FUCK::Unindent(pad);

	FUCK::Dummy(ImVec2(0.0f, pad));

	FUCK::EndGroup();
	_lastLayoutSize = FUCK::GetItemRectSize();

	FUCK::PopScale();
}

void RaceWidget::DrawIdleSelector(float a_comboWidth, bool& a_requestFocus)
{
	auto animManager = RaceAnimManager::GetSingleton();

	if (!Prefs().hideIdles) {
		if (a_requestFocus) {
			FUCK::SetKeyboardFocusHere(0);
			a_requestFocus = false;
		}

		FUCK::SetNextItemWidth(a_comboWidth);
		if (FUCK::ComboWithFilter("##RACE_PluginFilter", &animManager->GetSelectedPluginIndex(), animManager->GetPluginNamesCStr().data(), static_cast<int>(animManager->GetPluginNamesCStr().size()), 15))
			animManager->InvalidateIdles();
		FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(2.0f)));

		FUCK::SetNextItemWidth(a_comboWidth);
		if (FUCK::ComboWithFilter("##RACE_Idles", &animManager->GetSelectedIndex(), animManager->GetIdleNames().data(), static_cast<int>(animManager->GetIdleNames().size()), 15)) {
			animManager->PlaySelectedIdle();
		}
		FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(2.0f)));
	}
}

bool RaceWidget::DrawReferenceSelector(float a_comboWidth, bool* a_requestFocus)
{
	auto refManager = RaceReferenceManager::GetSingleton();
	bool isGamepad  = FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad;

	if (!IsOnCameraTab() && !isGamepad && refManager->HasReferences()) {
		if (a_requestFocus && *a_requestFocus) {
			FUCK::SetKeyboardFocusHere(0);
			*a_requestFocus = false;
		}

		FUCK::SetNextItemWidth(a_comboWidth);
		int refIndex = 0;
		if (FUCK::ComboWithFilter("##RACE_RefImage", &refIndex, refManager->GetComboStrings().data(), static_cast<int>(refManager->GetComboStrings().size()), 15)) {
			if (refIndex > 0) {
				refManager->ToggleReference(refIndex - 1);
			}
		}
		return true;
	}
	return false;
}

bool RaceWidget::DrawCameraPresets(float a_comboWidth)
{
	// Takes the reference images' place, as those are hidden on the Camera tab
	if (!IsOnCameraTab())
		return false;

	FUCK::DrawCameraPresets(RaceCamera::GetSingleton(), a_comboWidth);
	return true;
}

void RaceWidget::DrawPlaybackControls()
{
	auto        animManager = RaceAnimManager::GetSingleton();
	bool        isFrozen    = animManager->IsFrozen();
	const char* playIcon    = isFrozen ? ICON_FA_PLAY : ICON_FA_PAUSE;

	const float startX = FUCK::GetCursorScreenPos().x;

	FUCK::PushID("RACE_PlayToggle");
	if (FUCK::Button(playIcon)) {
		if (isFrozen) {
			animManager->TogglePlay();
		} else {
			animManager->SetPlayerFrozen(true);
		}
	}
	if (FUCK::IsItemHovered(0)) {
		FUCK::SetTooltip("$RACE_PlayPauseTooltip"_T);
	}
	FUCK::PopID();

	if (!Prefs().hideIdles && !IsOnSculptTab()) {
		FUCK::SameLine();
		FUCK::PushID("RACE_Replay");
		if (FUCK::Button(ICON_FA_BACKWARD)) {
			animManager->PlaySelectedIdle();
		}
		if (FUCK::IsItemHovered(0)) {
			FUCK::SetTooltip("$RACE_ReplayTooltip"_T);
		}
		FUCK::PopID();
	}

	FUCK::SameLine();
	FUCK::PushID("RACE_StopToggle");
	if (FUCK::Button(ICON_FA_STOP)) {
		animManager->StopCurrentIdle();
	}
	if (FUCK::IsItemHovered(0)) {
		FUCK::SetTooltip("$RACE_StopTooltip"_T);
	}
	FUCK::PopID();

	_playbackW = FUCK::GetItemRectMax().x - startX;
}

void RaceWidget::DrawCameraHelpMarker()
{
	// Pull the help marker inwards
	FUCK::SameLine(0.0f, FUCK::Scale(2.0f));
	FUCK::DrawCameraHelpMarker(FUCK::CameraSessionFlags::kNone, "$RACE_CamTooltip_KBM"_T, "$RACE_CamTooltip_GP"_T);
}

// The help marker's place without it, unseen and unhovered, for panels without the camera controls. Every panel is then as wide,
// so the widget, held by its right edge, doesn't shift between them
void RaceWidget::DrawCameraHelpMarkerSpace()
{
	FUCK::PushStyleVar(ImGuiStyleVar_Alpha, 0.0f);
	FUCK::BeginDisabled();
	DrawCameraHelpMarker();
	FUCK::EndDisabled();
	FUCK::PopStyleVar();
}

// FUCK's button padding, which goes by the font's size (its widget scale, the size over 30)
static float ButtonPad(float a_pad)
{
	return a_pad * FUCK::GetTextLineHeight() / 30.0f;
}

// FUCK's icon button is square, the line's height and its padding either way, unless the icon's wider
static float IconButtonWidth(const char* a_icon)
{
	const ImVec2 size = FUCK::CalcTextSize(a_icon);
	return std::max(size.y, size.x) + ButtonPad(7.0f) * 2.0f;
}

// A checkbox with its label before it, the box's edge at a_right. FUCK lays the label out in its label face with gaps of its own, and
// puts its row gap above it, so it's placed by the width it took and the gap it was given last frame. The gap's taken back, keeping
// the sculpt tab's rows as tall as the other tabs', so the buttons below don't move between them
bool RaceWidget::DrawTuckedCheckbox(const char* a_label, bool* a_value, float a_right, float& a_width)
{
	if (a_width <= 0.0f)
		a_width = FUCK::CalcTextSize(a_label).x + ButtonPad(8.0f) + FUCK::GetFrameHeight();

	FUCK::SetCursorPosY(FUCK::GetCursorPos().y - _tuckedRowGap);
	const float callY = FUCK::GetCursorScreenPos().y;
	FUCK::SetCursorPosX(a_right - a_width);

	const bool changed = FUCK::Checkbox(a_label, a_value, false);

	// The row reaches past the box by FUCK's trailing padding
	_tuckedRowGap = FUCK::GetItemRectMin().y - callY;
	a_width       = FUCK::GetItemRectSize().x - ButtonPad(16.0f);
	return changed;
}

// The tool buttons' row width, from each button's width as last drawn, so the row ends where the combo does the frame a button comes
// or goes (the light when switching between mouse and pad)
float RaceWidget::ToolsWidth() const
{
	const bool isGamepad      = FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad;
	const bool hasLightStudio = !isGamepad && RaceLightManager::GetSingleton()->HasLightStudio() && (_isFittingRoomOpen || !_isRaceMenuOpen);
	const bool hasEquipBtn    = !isGamepad && RaceEquipManager::GetSingleton()->HasItems();
	const bool hasLight       = SKEE64Compat::IsPresent() && !isGamepad && _isRaceMenuOpen && !_isFittingRoomOpen;
	const float spacingX      = FUCK::GetStyleVarVec(ImGuiStyleVar_ItemSpacing).x;

	float width = _gearW > 0.0f ? _gearW : IconButtonWidth(ICON_FA_GEAR);
	if (hasLight || hasLightStudio)
		width += spacingX + (_lightW > 0.0f ? _lightW : IconButtonWidth(ICON_FA_LIGHTBULB));
	if (hasEquipBtn)
		width += spacingX + (_equipW > 0.0f ? _equipW : FUCK::CalcTextSize("$RACE_EquipBtn"_T).x + ButtonPad(8.0f) * 2.0f);
	return width;
}

// With the idle pickers hidden there's nothing above for the row to span, so the playback buttons gather at the right beside the tools
void RaceWidget::GatherPlaybackRow(float a_comboWidth, float a_rowStartX)
{
	if (!Prefs().hideIdles)
		return;

	const float spacingX  = FUCK::GetStyleVarVec(ImGuiStyleVar_ItemSpacing).x;
	const float playbackW = _playbackW > 0.0f ? _playbackW : IconButtonWidth(ICON_FA_PLAY) * 2.0f + spacingX;
	const float rowW      = playbackW + spacingX + ToolsWidth();
	FUCK::SetCursorPosX(std::max(a_rowStartX, a_rowStartX + a_comboWidth - rowW));
}

void RaceWidget::DrawToolButtons(float a_comboWidth, float a_rowStartX)
{
	bool isGamepad    = FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad;
	auto eqManager    = RaceEquipManager::GetSingleton();
	auto lightManager = RaceLightManager::GetSingleton();

	bool hasLightStudio = (!isGamepad && lightManager->HasLightStudio() && (_isFittingRoomOpen || !_isRaceMenuOpen));
	bool hasEquipBtn    = (!isGamepad && eqManager->HasItems());
	bool hasLight       = (SKEE64Compat::IsPresent() && !isGamepad && _isRaceMenuOpen && !_isFittingRoomOpen);

	const float toolsWidth = ToolsWidth();

	FUCK::SameLine();
	float currentX = FUCK::GetCursorPos().x;
	float targetX  = a_rowStartX + a_comboWidth - toolsWidth;

	if (targetX > currentX) {
		FUCK::SetCursorPosX(targetX);
	}

	if (hasEquipBtn) {
		const bool equipClicked = FUCK::Button("$RACE_EquipBtn"_T);
		_equipW                 = FUCK::GetItemRectSize().x;
		if (equipClicked) {
			if (FUCK::GetTime() - eqManager->GetLastCloseTime() > 0.25) {
				eqManager->ToggleWindow();
				if (eqManager->IsWindowOpen()) {
					ImVec2 maxPos = FUCK::GetItemRectMax();
					float  startX = FUCK::GetWindowPos().x + FUCK::Scale(15.0f);
					eqManager->SetSpawnPos(ImVec2(startX, maxPos.y + FUCK::Scale(4.0f)));

					_showSettings      = false;
					_showLightSettings = false;
					lightManager->SetWindowOpen(false);
				}
			}
		}
		FUCK::SameLine();
	}

	bool   openLightKBM = false;
	ImVec2 lightBtnMax;

	if (hasLight) {
		const bool isLightOn = IsFaceLightOn().value_or(false);

		if (isLightOn) {
			FUCK::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.9f, 0.2f, 1.0f));
			FUCK::PushStyleColor(ImGuiCol_TextDisabled, ImVec4(0.8f, 0.7f, 0.15f, 1.0f));
		}

		FUCK::PushID("RACE_LightToggle");
		if (FUCK::Button(ICON_FA_LIGHTBULB)) {
			ToggleFaceLight();
		}

		lightBtnMax = FUCK::GetItemRectMax();
		_lightW     = FUCK::GetItemRectSize().x;

		if (FUCK::IsItemClicked(1)) {
			openLightKBM = true;  // Queue the open request
		}

		if (FUCK::IsItemHovered(0)) {
			FUCK::SetTooltip("$RACE_LightTooltip"_T);
		}

		FUCK::PopID();

		if (isLightOn)
			FUCK::PopStyleColor(2);

		FUCK::SameLine();
	} else if (hasLightStudio) {
		FUCK::PushID("RACE_LightStudioToggle");
		if (FUCK::Button(ICON_FA_LIGHTBULB)) {
			SKSE::GetMessagingInterface()->Dispatch(0x1001, nullptr, 0, "FUCK-LIGHT");
		}
		_lightW = FUCK::GetItemRectSize().x;
		if (FUCK::IsItemHovered(0)) {
			FUCK::SetTooltip("$RACE_LightStudio"_T);
		}
		FUCK::PopID();
		FUCK::SameLine();
	}

	const bool gearClicked = FUCK::Button(ICON_FA_GEAR);
	_gearW                 = FUCK::GetItemRectSize().x;
	if (gearClicked) {
		_showSettings = !_showSettings;
		if (_showSettings) {
			_settingsJustOpened = true;
			_showLightSettings  = false;
			lightManager->SetWindowOpen(false);
			eqManager->SetWindowOpen(false);
		}
	}

	if (openLightKBM) {
		if (FUCK::GetTime() - lightManager->GetLastCloseTime() > 0.25) {
			lightManager->ToggleWindow();
			if (lightManager->IsWindowOpen()) {
				float startX = FUCK::GetWindowPos().x + FUCK::Scale(15.0f);
				lightManager->SetSpawnPos(ImVec2(startX, lightBtnMax.y + FUCK::Scale(4.0f)));

				_showSettings      = false;
				_showLightSettings = false;
				eqManager->SetWindowOpen(false);
			}
		}
	}
}

void RaceWidget::DrawCameraReset(float a_comboWidth, float a_rowStartX, bool a_isRaceTab, bool a_reserveRow)
{
	const bool openMenu = OpenRaceMenuCompat::IsActive();

	// The presets panel checkbox. OpenRaceMenu usually shows it in a separate window (RacePresetsToggleWindow)
	const bool presetsBox = GetCurrentMode() == 1 && !_isFittingRoomOpen && SKEE64Compat::IsPresent() && (!openMenu || !IsPresetsToggleShown());

	bool hasCam       = RaceCamera::GetSingleton()->IsCameraModified();
	bool drawCheckbox = a_isRaceTab || presetsBox;

	float hFov    = 0.0f;
	float vFov    = 0.0f;
	bool  drawFov = Prefs().showAdvanced && Prefs().showFov && !drawCheckbox && RaceCamera::GetSingleton()->GetCurrentFov(hFov, vFov);

	if (!hasCam && !drawCheckbox && !drawFov) {
		if (a_reserveRow) {
			FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(2.0f)));
			FUCK::Dummy(ImVec2(0.0f, FUCK::GetFrameHeight() + FUCK::Scale(6.0f)));
		}
		return;
	}

	FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(2.0f)));

	float rowY = FUCK::GetCursorPos().y;

	if (drawCheckbox) {
		// FUCK leaves a gap above the checkbox but not above the button beside it, so it starts higher by that much
		FUCK::SetCursorPos(ImVec2(a_rowStartX, rowY - _tuckedRowGap));
		const float callY = FUCK::GetCursorScreenPos().y;
		if (presetsBox) {
			if (FUCK::Checkbox("$RACE_ReplacePresets"_T, openMenu ? &Prefs().replaceOpenPresets : &Prefs().replacePresets, false))
				SaveSettings();
		} else if (FUCK::Checkbox("$RACE_HideRaceStats"_T, &Prefs().hideRaceStats, false)) {
			SaveSettings();
			ToggleRaceStats();
		}
		_tuckedRowGap = FUCK::GetItemRectMin().y - callY;
	}

	if (drawFov) {
		float fovOffset = FUCK::GetStyleVarVec(ImGuiStyleVar_FramePadding).y + FUCK::Scale(3.0f);
		FUCK::SetCursorPos(ImVec2(a_rowStartX, rowY + fovOffset));
		FUCK::TextDisabled("%s %.1f\u00B0 x %.1f\u00B0", "$RACE_FOV"_T, hFov, vFov);
	}

	if (drawCheckbox || drawFov) {
		FUCK::SameLine();
		FUCK::SetCursorPosY(rowY);
	}

	if (hasCam) {
		float resetWidth = FUCK::CalcTextSize("$RACE_ResetCam"_T).x + (ButtonPad(8.0f) * 2.0f);

		FUCK::SetCursorPosX(a_rowStartX + a_comboWidth - resetWidth);

		if (FUCK::Button("$RACE_ResetCam"_T)) {
			RaceCamera::GetSingleton()->ResetOffsets();

			// Sync the ActionScript UI toggle so Quick Zoom doesn't require a double-press to re-engage
			RE::GFxValue menuInst;
			if (_cachedRaceMenuMovie && GetMenuInstance(_cachedRaceMenuMovie, menuInst)) {
				RE::GFxValue bPlayerZoom;
				if (menuInst.GetMember("bPlayerZoom", &bPlayerZoom)) {
					menuInst.SetMember("bPlayerZoom", RE::GFxValue(false));
					menuInst.Invoke("updateBottomBar", nullptr, nullptr, 0);
				}
			}
		}
	} else if (drawCheckbox || drawFov) {
		FUCK::Dummy(ImVec2(0.0f, FUCK::GetFrameHeight() + FUCK::Scale(6.0f)));
	}
}

bool RaceWidget::CanFocusSearch()
{
	return !FUCK::IsMenuOpen() && !FUCK::IsAnyItemActive() &&
	       !FUCK::IsPopupOpen(nullptr, FUCK::PopupFlags::kAnyPopup) &&
	       !FUCK::IsModifierPressed(FUCK::Modifier::kCtrl) && !FUCK::IsModifierPressed(FUCK::Modifier::kAlt) &&
	       !FUCK::IsModifierPressed(FUCK::Modifier::kShift);
}

bool RaceWidget::SearchBox(const char* a_id, std::string* a_text, float a_width, const char* a_tip,
	ImGuiInputTextFlags a_flags, bool* a_active, bool a_focus)
{
	if (a_focus)
		FUCK::SetKeyboardFocusHere();
	FUCK::SetNextItemWidth(a_width);
	const bool submitted = FUCK::FilterBox(a_id, a_text, a_flags);
	if (a_active)
		*a_active = FUCK::IsItemActive();
	if (a_tip && FUCK::IsItemHovered() && a_text->empty())
		FUCK::SetTooltip(a_tip);
	return submitted;
}

void RaceWidget::KeepGamepadFocus()
{
	// RB held is the widget's, and a popup of the panel's own keeps it
	if (FUCK::GetInputDevice() != FUCK::InputDevice::kGamepad || FUCK::IsInputDown(RACE::Keys::kGP_RB) ||
		FUCK::IsPopupOpen(nullptr, FUCK::PopupFlags::kAnyPopup))
		return;
	if (!FUCK::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
		FUCK::SetWindowFocus();
		FUCK::SetNavCursorVisible(true);
	}
}

bool RaceWidget::UpdateGamepadFocus()
{
	static bool s_wasRbDown  = false;
	static bool s_queueFocus = false;

	bool rbDown = FUCK::IsInputDown(RACE::Keys::kGP_RB);

	if (!rbDown && s_wasRbDown) {
		if (FUCK::IsPopupOpen(nullptr, FUCK::PopupFlags::kAnyPopup)) {
			FUCK::CloseCurrentPopup();
		}
	}

	if (rbDown && !s_wasRbDown) {
		FUCK::SetWindowFocus();
		s_queueFocus = true;
	}
	s_wasRbDown = rbDown;

	bool requestFocus = false;
	if (s_queueFocus && FUCK::IsWindowFocused(0)) {
		requestFocus = true;
		if (FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad) {
			FUCK::SetNavCursorVisible(true);
		}
		s_queueFocus = false;
	}

	return requestFocus;
}

void RaceWidget::UpdateBackButtonHold()
{
	// --- Gamepad Back Button Logic ---
	//     (Toggle Racemenu light / Hold for light settings)
	static float s_backHoldTime             = 0.0f;
	static bool  s_backLongPressedTriggered = false;

	if (FUCK::GetInputDevice() != FUCK::InputDevice::kGamepad) {
		return;
	}

	if (!FUCK::IsInputDown(RACE::Keys::kGP_Back)) {
		s_backHoldTime             = 0.0f;
		s_backLongPressedTriggered = false;
		return;
	}

	s_backHoldTime += FUCK::GetDeltaTime();

	if (s_backHoldTime <= 0.5f || s_backLongPressedTriggered) {
		return;
	}

	_showLightSettings = !_showLightSettings;

	if (_showLightSettings) {
		_showSettings = false;
		RaceEquipManager::GetSingleton()->SetWindowOpen(false);

		if (!IsFaceLightOn().value_or(true)) {
			ToggleFaceLight();
		}
	}

	s_backLongPressedTriggered = true;
}

float RaceWidget::DrawGamepadEquipCombo(float a_comboWidth, bool& a_requestFocus)
{
	const float alignOffset = GamepadEquipIndent(a_comboWidth);
	if (alignOffset <= 0.0f)
		return 0.0f;

	auto*       eqManager  = RaceEquipManager::GetSingleton();
	const float equipWidth = a_comboWidth + alignOffset;

	if (a_requestFocus) {
		FUCK::SetKeyboardFocusHere(0);
		a_requestFocus = false;
	}

	FUCK::SetNextItemWidth(equipWidth);
	int eqIndex = 0;
	if (FUCK::ComboWithFilter("##RACE_Equip", &eqIndex, eqManager->GetComboStrings().data(), static_cast<int>(eqManager->GetComboStrings().size()), 15)) {
		if (eqIndex > 0)
			eqManager->ToggleItem(eqIndex - 1);
	}
	FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(2.0f)));
	FUCK::Indent(alignOffset);

	return alignOffset;
}

void RaceWidget::DrawInlineLightSettings(float a_comboWidth)
{
	FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(5.0f)));

	if (FUCK::BeginTable("LightTopSepLocker", 1, FUCK::TableFlags::kSizingFixedFit, ImVec2(a_comboWidth, 0.0f))) {
		FUCK::TableSetupColumn("SepCol", FUCK::TableColumnFlags::kWidthFixed, a_comboWidth);
		FUCK::TableNextRow();
		FUCK::TableNextColumn();
		FUCK::SeparatorText("$RACE_LightSettingsTitle"_T);
		FUCK::EndTable();
	}

	RaceLightManager::GetSingleton()->DrawInlineSettings();

	FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(5.0f)));

	if (FUCK::BeginTable("LightBottomSepLocker", 1, FUCK::TableFlags::kSizingFixedFit, ImVec2(a_comboWidth, 0.0f))) {
		FUCK::TableSetupColumn("SepCol", FUCK::TableColumnFlags::kWidthFixed, a_comboWidth);
		FUCK::TableNextRow();
		FUCK::TableNextColumn();
		FUCK::Separator();
		FUCK::EndTable();
	}
}

void RaceWidget::DrawMainPanel()
{
	bool  requestFocus = UpdateGamepadFocus();
	bool  isGamepad    = FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad;
	float clusterScale = GetClusterScale();
	float comboWidth   = FUCK::Scale(360.0f * clusterScale);
	bool  isRaceTab    = IsOnRaceTab();

	UpdateBackButtonHold();

	float equipIndent = DrawGamepadEquipCombo(comboWidth, requestFocus);

	DrawIdleSelector(comboWidth, requestFocus);

	if (DrawReferenceSelector(comboWidth, &requestFocus) || DrawCameraPresets(comboWidth)) {
		FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(2.0f)));
	}

	if (requestFocus) {
		FUCK::SetKeyboardFocusHere(0);
		requestFocus = false;
	}

	float rowStartX = FUCK::GetCursorPos().x;

	// Where the buttons sit, for the sculpt tab to put its own in the same place
	_playbackRowY = FUCK::GetCursorPos().y;

	GatherPlaybackRow(comboWidth, rowStartX);
	DrawPlaybackControls();
	DrawToolButtons(comboWidth, rowStartX);
	DrawCameraHelpMarker();
	DrawCameraReset(comboWidth, rowStartX, isRaceTab, _showSettings);

	if (_showSettings) {
		DrawSettingsPanel(true);
	} else if (isGamepad && _showLightSettings) {
		DrawInlineLightSettings(comboWidth);
	}

	if (equipIndent > 0.0f) {
		FUCK::Unindent(equipIndent);
	}
}

void RaceWidget::DrawFittingRoomPanel()
{
	bool  requestFocus = UpdateGamepadFocus();
	float clusterScale = GetClusterScale();
	float comboWidth   = FUCK::Scale(360.0f * clusterScale);

	float equipIndent = DrawGamepadEquipCombo(comboWidth, requestFocus);

	// No idles while a weapon or spell is out, or on its way in or out, as changing the idle then leaves the character broken once
	// Fitting Room closes. Its weapons can be shown drawn
	auto*      player  = RE::PlayerCharacter::GetSingleton();
	const bool readied = player && player->AsActorState()->GetWeaponState() != RE::WEAPON_STATE::kSheathed;

	if (!readied)
		DrawIdleSelector(comboWidth, requestFocus);

	if (requestFocus) {
		FUCK::SetKeyboardFocusHere(0);
		requestFocus = false;
	}

	float rowStartX = FUCK::GetCursorPos().x;

	if (readied) {
		FUCK::Dummy(ImVec2(0.0f, 0.0f));  // the tool buttons go on beside it, against the right as with the playback row
	} else {
		GatherPlaybackRow(comboWidth, rowStartX);
		DrawPlaybackControls();
	}
	DrawToolButtons(comboWidth, rowStartX);

	// Fitting Room moves the camera itself for now, so the camera controls don't apply
	DrawCameraHelpMarkerSpace();

	if (_showSettings) {
		DrawSettingsPanel(false);
	}

	if (equipIndent > 0.0f) {
		FUCK::Unindent(equipIndent);
	}
}

bool RaceWidget::IsRaceStatsHidden() const
{
	return Prefs().hideRaceStats;
}

bool RaceWidget::GetFaceLightOwner(RE::GFxValue& a_out) const
{
	if (OpenRaceMenuCompat::IsActive())
		return OpenRaceMenuCompat::GetCamera(_cachedRaceMenuMovie, a_out);
	return _cachedRaceMenuMovie && GetMenuInstance(_cachedRaceMenuMovie, a_out);
}

std::optional<bool> RaceWidget::IsFaceLightOn() const
{
	RE::GFxValue owner, isOn;
	if (!GetFaceLightOwner(owner) || !owner.GetMember(OpenRaceMenuCompat::IsActive() ? "light" : "bShowLight", &isOn) || !isOn.IsBool())
		return std::nullopt;
	return isOn.GetBool();
}

void RaceWidget::ToggleFaceLight()
{
	RE::GFxValue owner;
	if (GetFaceLightOwner(owner))
		owner.Invoke(OpenRaceMenuCompat::IsActive() ? "toggleLight" : "onLightClicked", nullptr, nullptr, 0);
}

void RaceWidget::ToggleRaceStats()
{
	if (!_cachedRaceMenuMovie)
		return;

	RE::GFxValue menuInstance;
	if (OpenRaceMenuCompat::IsActive()) {
		if (OpenRaceMenuCompat::GetMenu(_cachedRaceMenuMovie, menuInstance))
			menuInstance.Invoke("refresh", nullptr, nullptr, 0);
		return;
	}
	if (GetMenuInstance(_cachedRaceMenuMovie, menuInstance)) {
		RE::GFxValue itemList;
		if (menuInstance.GetMember("itemList", &itemList) && itemList.IsObject()) {
			RE::GFxValue eventObj, selectedIndex;
			_cachedRaceMenuMovie->CreateObject(&eventObj);
			if (itemList.GetMember("selectedIndex", &selectedIndex)) {
				eventObj.SetMember("index", selectedIndex);
				menuInstance.Invoke("onSelectionChange", nullptr, &eventObj, 1);

				itemList.Invoke("validateNow", nullptr, nullptr, 0);
				itemList.Invoke("UpdateList", nullptr, nullptr, 0);
			}
		}
	}
}

void RaceWidget::ApplyMirrorLock()
{
	if (!SKEE64Compat::IsPresent() || !_cachedRaceMenuMovie)
		return;

	double targetValue = Prefs().disableMirror ? 0.0 : 1.0;

	RE::GFxValue charGen;
	bool         hasCharGen = _cachedRaceMenuMovie->GetVariable(&charGen, "_global.skse.plugins.CharGen");

	RE::GFxValue menuInstance;
	if (GetMenuInstance(_cachedRaceMenuMovie, menuInstance)) {
		RE::GFxValue vertexEditor, brushWindow, brushList, entryList, brushesArr;

		if (menuInstance.GetMember("vertexEditor", &vertexEditor) &&
			vertexEditor.GetMember("brushWindow", &brushWindow)) {
			if (brushWindow.GetMember("brushes", &brushesArr) && brushesArr.IsArray()) {
				std::uint32_t count = brushesArr.GetArraySize();
				for (std::uint32_t i = 0; i < count; ++i) {
					RE::GFxValue brush;
					if (brushesArr.GetElement(i, &brush) && brush.IsObject()) {
						RE::GFxValue mirror;
						if (brush.GetMember("mirror", &mirror) && mirror.IsNumber() && mirror.GetNumber() == targetValue)
							continue;
						brush.SetMember("mirror", RE::GFxValue(targetValue));

						if (hasCharGen && charGen.IsObject()) {
							RE::GFxValue typeVal;
							brush.GetMember("type", &typeVal);

							RE::GFxValue args[2] = { typeVal, brush };
							charGen.Invoke("SetBrushData", nullptr, args, 2);
						}
					}
				}
			}

			if (brushWindow.GetMember("brushList", &brushList) &&
				brushList.GetMember("entryList", &entryList) &&
				entryList.IsArray()) {
				std::uint32_t entryCount = entryList.GetArraySize();
				bool          changedUI  = false;

				for (std::uint32_t i = 0; i < entryCount; ++i) {
					RE::GFxValue entry;
					if (entryList.GetElement(i, &entry) && entry.IsObject()) {
						RE::GFxValue textVal, position;
						if (entry.GetMember("text", &textVal) && textVal.IsString()) {
							if (std::string_view(textVal.GetString()) == "$Mirror" &&
								(!entry.GetMember("position", &position) || !position.IsNumber() || position.GetNumber() != targetValue)) {
								entry.SetMember("position", RE::GFxValue(targetValue));

								RE::GFxValue brushRef;
								if (entry.GetMember("brush", &brushRef) && brushRef.IsObject()) {
									brushRef.SetMember("mirror", RE::GFxValue(targetValue));
								}
								changedUI = true;
							}
						}
					}
				}

				if (changedUI) {
					brushList.Invoke("InvalidateData", nullptr, nullptr, 0);
				}
			}
		}
	}
}

void RaceWidget::DrawSculptPanel()
{
	if (!SKEE64Compat::IsPresent())
		return;

	float clusterScale = GetClusterScale();
	float comboWidth   = FUCK::Scale(360.0f * clusterScale);
	float rowStartX    = FUCK::GetCursorPos().x;

	float spacingX = FUCK::GetStyleVarVec(ImGuiStyleVar_ItemSpacing).x;

	bool drewRef = DrawReferenceSelector(comboWidth);
	if (drewRef) {
		FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(4.0f)));
	}

	FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(3.0f)));

	// The boxes centred over the stop button, the last of the row below. FUCK's box is 36 at its widget scale, as a square
	const float stopWidth = IconButtonWidth(ICON_FA_STOP);
	const float boxSize   = std::round(ButtonPad(36.0f));
	const float right     = rowStartX + comboWidth - (stopWidth - boxSize) * 0.5f;
	if (!OpenRaceMenuCompat::IsActive()) {
		if (DrawTuckedCheckbox("$RACE_DisableMirror"_T, &Prefs().disableMirror, right, _mirrorRowWidth)) {
			SaveSettings();
			_mirrorAsk = true;
		}
		DrawTuckedCheckbox("$RACE_FreezeWireframe"_T, &_freezeWireframe, right, _freezeRowWidth);
	}

	if (drewRef) {
		FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(3.0f)));
	}
	FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(5.0f)));

	// Calculate width: Play Btn + Spacing + Stop Btn
	auto        animManager = RaceAnimManager::GetSingleton();
	const char* playIcon    = animManager->IsFrozen() ? ICON_FA_PLAY : ICON_FA_PAUSE;

	float playWidth = IconButtonWidth(playIcon);

	float controlsWidth = playWidth + spacingX + stopWidth;

	// Exactly where the other tabs have them, so they don't move as the tabs change. Only from within a row of there, so a tab with a
	// row more than the others keeps clear of it
	const float rowY = FUCK::GetCursorPos().y;
	if (_playbackRowY > 0.0f && std::abs(rowY - _playbackRowY) < FUCK::GetFrameHeight())
		FUCK::SetCursorPosY(_playbackRowY);

	FUCK::SetCursorPosX(rowStartX + comboWidth - controlsWidth);
	DrawPlaybackControls();

	DrawCameraHelpMarker();

	DrawCameraReset(comboWidth, rowStartX, false);
}
