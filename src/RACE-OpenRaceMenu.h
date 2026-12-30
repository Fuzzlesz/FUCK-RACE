#pragma once

// OpenRaceMenu, a replacement for RaceMenu's menu, which keeps its plugin and script. Everything that knows how it's put together is
// here. a_menu is always its own menu, from GetMenu()
namespace OpenRaceMenuCompat
{
	// As last read by Update(), so safe to ask from anywhere
	bool IsActive();
	bool IsPanelOpen();  // its own presets tab, or anything it opens over its menu, e.g. its colour picker
	bool IsPartsPanelOpen();
	bool IsPartPickerOpen();  // of those, one of head parts rather than textures
	bool IsColorOpen();
	bool IsOnPresetsTab();  // with nothing open over it, whichever browser is up
	bool TakesEscape();     // Esc goes back a step there, so it's only the Journal's from the sliders

	bool GetMenu(RE::GFxMovieView* a_movie, RE::GFxValue& a_out);
	bool GetCamera(RE::GFxMovieView* a_movie, RE::GFxValue& a_out);

	// The tab it's on, numbered as RaceMenu's are, or -1 until it's set up. a_ownPresets when our presets browser stands in for its own
	int  Update(RE::GFxValue& a_menu, bool a_ownPresets);
	void Reset();

	// The menu
	bool IsRaceList(RE::GFxValue& a_menu);  // whether its list is of races, with the description and skills under it
	bool HasOpenDialog(RE::GFxValue& a_menu);
	bool GetListPanel(RE::GFxMovieView* a_movie, RE::GFxValue& a_out);  // what its slider list is drawn on
	bool IsMouseOverUI(RE::GFxMovieView* a_movie);
	void Refresh(RE::GFxMovieView* a_movie);
	void SetStatus(RE::GFxMovieView* a_movie, const std::string& a_text);
	int  StepTab(RE::GFxValue& a_menu, int a_step);  // the tab it lands on, or -1
	void ShowBars(RE::GFxValue& a_menu, bool a_show);

	// The camera and the light
	void                SetZoomed(RE::GFxMovieView* a_movie, bool a_zoomed, bool a_shown);  // Face or Body on its camera tab, a_shown while it's on it
	void                SetSecondary(RE::GFxMovieView* a_movie, bool a_secondary);
	std::optional<bool> IsLightOn(RE::GFxMovieView* a_movie);
	void                ToggleLight(RE::GFxMovieView* a_movie);

	// Race and sex
	bool IsLimited(RE::GFxValue& a_menu);
	bool IsChangingRace(RE::GFxValue& a_menu);
	bool ChangeRace(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, const std::vector<RE::TESRace*>& a_ranked);
	bool ChangeSex(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, int a_sex);

	// Colours. a_picker is its own picker, from GetColorPicker(), once it's loaded
	struct HueSat
	{
		float hue;  // 0 to 1
		float sat;
	};
	void                  ShowColorPicker(RE::GFxValue& a_menu, bool a_show);
	bool                  GetColorPicker(RE::GFxValue& a_menu, RE::GFxValue& a_picker);
	std::optional<double> GetColorTint(RE::GFxValue& a_menu);  // the tint type it's open for
	void                  SetColor(RE::GFxValue& a_picker, const RE::GFxValue& a_color, const std::optional<HueSat>& a_hueSat);
	std::optional<double> GetColor(RE::GFxValue& a_picker);
	std::optional<HueSat> GetHueSat(RE::GFxValue& a_picker);
	void                  CloseColorPicker(RE::GFxValue& a_picker, bool a_accept);

	// Parts. Ours stands in from its slider's button, with its own never loaded, and its dialog still there underneath to preview and close
	struct ListedPart
	{
		std::uint32_t            index;  // the slider's value for it
		RE::FormID               formID;
		std::string              name;
		std::string              plugin;
		std::vector<std::string> tags;
		std::string              texture;  // a paint's or tint's, which has no form
	};
	struct PartList
	{
		std::string                                      title;
		double                                           at = 0.0;  // the slider's value now
		double                                           tintType = 0.0;  // with textures, RaceMenuDefines' type
		std::vector<ListedPart>                          parts;
		std::vector<std::pair<std::string, std::string>> tags;  // each tag's name and label
	};
	std::optional<PartList> GetParts(RE::GFxValue& a_menu);
	bool                    PreviewPart(RE::GFxValue& a_menu, std::uint32_t a_index, bool a_original);  // false once the character's changed
	void                    ClosePartPicker(RE::GFxValue& a_menu, std::uint32_t a_index, bool a_accept);
	void                    ShowOwnPartPicker(RE::GFxValue& a_menu, std::uint32_t a_index);  // back to its own, on the part ours was on
	void                    ReopenPartPicker(RE::GFxValue& a_menu);                          // over to ours, from its own

	// The colour of what's picked there, in either picker. Hair's for hair, beards, and brows
	struct PartColor
	{
		RE::GFxValue  tint;
		double        type;
		double        index;
		std::uint32_t argb;
		std::uint32_t glow;
	};
	std::optional<PartColor> GetPartColor(RE::GFxValue& a_menu);
	void                     SetPartColor(RE::GFxValue& a_menu, const PartColor& a_part, std::uint32_t a_argb, bool a_glow);

	// Presets. A load as its own does it, less its return to the sliders: ApplyPreset(), then FinishPreset() once the character's had a moment
	void ShowPresetBrowser(RE::GFxValue& a_menu, bool a_show);
	bool IsLoadingPreset(RE::GFxValue& a_menu);  // its own browser part way through a race or sex switch, or a load
	bool IsSyncing(RE::GFxValue& a_menu);        // a load applied, by it or by us, with its sliders not back yet
	bool ApplyPreset(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, const std::string& a_path);
	void FinishPreset(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu);

	// Heads. One that doesn't match on its own is matched by hand in its own dialog, as is one picked from its file list, with no path.
	// True once it's imported or the dialog's open, which ReleaseHeadImport() is called after
	bool ImportHead(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, const std::string& a_path);
	void ReleaseHeadImport(RE::GFxMovieView* a_movie);

	void InstallHooks(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu);  // its camera tab, light, bottom bar and race list
	void InstallPresetHooks(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu);
	void InstallColorHooks(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu);
	void InstallPartHooks(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu);
}
