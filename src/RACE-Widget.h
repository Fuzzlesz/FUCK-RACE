#pragma once

class RaceWidget : public REX::Singleton<RaceWidget>
{
public:
	void Initialize();

	bool IsOpen() const;

	void Draw();
	void UpdateState();  // each frame the menu's open, from the widget's window or the one standing in for it
	void DrawMainPanel();
	void DrawSculptPanel();
	void DrawFittingRoomPanel();
	void DrawSettingsPanel(bool a_includeCamera);

	void  DrawIdleSelector(float a_comboWidth, bool& a_requestFocus);
	bool  DrawReferenceSelector(float a_comboWidth, bool* a_requestFocus = nullptr);
	bool  DrawCameraPresets(float a_comboWidth);
	void  DrawPlaybackControls();
	void  DrawToolButtons(float a_comboWidth, float a_rowStartX);
	float ToolsWidth() const;
	void  GatherPlaybackRow(float a_comboWidth, float a_rowStartX);
	void  DrawCameraHelpMarker();
	void  DrawCameraHelpMarkerSpace();
	bool  DrawTuckedCheckbox(const char* a_label, bool* a_value, float a_right, float& a_width);
	void  DrawCameraReset(float a_comboWidth, float a_rowStartX, bool a_isRaceTab, bool a_reserveRow = false);

	void OnAdvanceMovie(RE::RaceSexMenu* a_menu);

	bool IsUIHidden() const { return _uiHidden; }
	bool IsVisible() const { return !IsSystemMenuTakingInput() && !_uiHidden && !_isMenuFaded; }

	// The reference images, which stay up over RaceMenu's part picker too, as a part's picked by looking at them
	bool AreReferencesVisible() const { return !IsSystemMenuTakingInput() && !_uiHidden && (!_isMenuFaded || _isPartsPanelOpen); }

	// The presets panel's checkbox, in the same place on the Presets tab of either menu
	bool IsPresetsToggleShown() const;

	// The color picker's, in the same place while either picker's open. On a gamepad it's under ours while that's on
	bool IsColorsToggleShown() const;

	// The part picker's, in the same place while either picker's open. On a gamepad it's in ours while that's on
	bool IsPartsToggleShown() const;

	// Lock camera controls while the Done confirmation or name entry is up
	bool IsCameraInputLocked() const { return _isConfirmingDone || _isNameEntry; }

	bool              IsActive() const { return _isRaceMenuOpen || (_isFittingRoomOpen && _fittingRoomVisible); }
	bool              IsRaceMenuOpen() const { return _isRaceMenuOpen; }
	bool              IsFittingRoomOpen() const { return _isFittingRoomOpen; }
	bool              IsJournalOpen() const { return _isJournalOpen; }
	bool              IsSystemMenuTakingInput() const;
	RE::GFxMovieView* GetCachedMenuMovie() const { return _cachedRaceMenuMovie; }

	// Widget's starting top-right corner, before the user moves it in FUCK's editor
	static ImVec2 GetDefaultPos();

	// Base size of the widget and its panels, then with the user's resize
	static constexpr float BASE_SCALE = 0.8f;
	static float GetClusterScale();

	// For a panel that takes the pad, the Presets panel and the part picker: called in its window, it takes focus back from the widget
	// once RB is let go, so the pad drives it without RB held
	static void KeepGamepadFocus();

	static bool CanFocusSearch();

	// A search field with its magnifying glass inside at the end, as the Presets panel and the part picker have it. Its tip shows while
	// it's hovered and empty
	static bool SearchBox(const char* a_id, std::string* a_text, float a_width, const char* a_tip,
		ImGuiInputTextFlags a_flags = 0, bool* a_active = nullptr, bool a_focus = false);

	int  GetCurrentMode() const { return _currentMode.load(); }
	bool IsOnSculptTab() const { return GetCurrentMode() == 3; }
	bool IsOnCameraTab() const { return GetCurrentMode() == 2; }
	bool IsOnSlidersTab() const { return GetCurrentMode() == 0; }
	bool IsOnRaceTab() const;

	bool GetMenuInstance(RE::GFxMovieView* a_movie, RE::GFxValue& a_outInstance) const;

	bool IsWireframeFrozen() const { return _freezeWireframe; }
	bool IsRaceStatsHidden() const;

	// RaceMenu's face light, or nothing when its menu doesn't say
	std::optional<bool> IsFaceLightOn() const;
	void                ToggleFaceLight();

	bool HasOpenPanels() const { return _showSettings || _showLightSettings; }
	void CloseSettings();
	void ToggleRaceStats();

private:
	void SaveSettings();
	void ApplyMirrorLock();
	void UpdateNameEntryLock(const RE::GFxValue& a_menuInstance);

	// Shared panel pieces
	bool  UpdateGamepadFocus();
	void  UpdateBackButtonHold();
	void  DrawInlineLightSettings(float a_comboWidth);
	bool  DrawCameraSettings();
	bool  DrawGeneralSettings();

	float  _windowScale = 1.0f;
	ImVec2 _lastLayoutSize{};

	bool _uiHidden    = false;
	bool _isMenuFaded = false;
	bool _isPartsPanelOpen = false;  // RaceMenu's part picker, which fades the menu as its colour field does

	bool              _isRaceMenuOpen      = false;
	bool              _isFittingRoomOpen   = false;
	bool              _fittingRoomVisible  = false;
	bool              _wasActive           = false;
	std::atomic<bool> _isJournalOpen{ false };
	bool              _isConfirmingDone    = false;
	bool              _isNameEntry         = false;
	RE::GFxMovieView* _cachedRaceMenuMovie = nullptr;

	bool _showSettings       = false;
	bool _settingsJustOpened = false;
	bool _showLightSettings  = false;

	bool _freezeWireframe = false;
	std::atomic<bool> _mirrorAsk{ false };

	float _tuckedRowGap = 0.0f;  // the gap FUCK left above a checkbox last frame

	// The sculpt tab's checkboxes, as FUCK laid them out last frame (see DrawTuckedCheckbox)
	float _mirrorRowWidth = 0.0f;
	float _freezeRowWidth = 0.0f;
	float _playbackRowY   = 0.0f;  // the buttons' row on the main tabs, as last drawn

	// The buttons' widths as last drawn, as FUCK sizes its own. Estimated until they've been drawn
	float _playbackW = 0.0f;
	float _gearW     = 0.0f;
	float _lightW    = 0.0f;
	float _inventoryW = 0.0f;

	std::atomic<int> _currentMode{ -1 };  // sampled after RaceMenu advances
	int _lastMode = -1;
};
