#pragma once

// Lists a slider's head parts by name, with search and a plugin filter, or a warpaint or other paint's textures. Adds Choose Part on
// older RaceMenus and stands in for the panels newer ones have, or for the replacement menu's. The slider's own callback takes each
// part by its original step
class RacePartPicker : public REX::Singleton<RacePartPicker>
{
public:
	// Once per movie: wrap openPartsPanel where available, and add a list listener and a button for the sliders RaceMenu has no panel for
	void InstallHooks(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance);

	// Open the requested picker and send queued previews, Accept or Cancel after RaceMenu advances
	void OnAdvanceMovie(RE::RaceSexMenu* a_menu, RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance);
	void OnRaceMenuClose();

	// In place of the replacement menu's picker (OpenRaceMenuCompat), which has made its list
	void AskForOpen();
	void OnAdvanceOpenMenu(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu);

	// A slider asked for, by a press on RaceMenu's list or on Choose Part, from the movie
	void AskFor(double a_sliderID);

	// A paint's place in RaceMenu's list, by its tint type (RaceMenuDefines) and its number among those
	struct PaintSlot
	{
		double tintType;
		double tintIndex;
	};
	void        AskForPaint(PaintSlot a_slot);

	static std::optional<PaintSlot> GetPaintSlot(const RE::GFxValue& a_entry);
	static bool FindPaint(RE::GFxValue& a_menuInstance, PaintSlot a_slot, RE::GFxValue& a_entry);

	// Add Choose Part after updateBottomBar on older RaceMenu builds, for a supported head-part slider, or Choose Texture for a tint's
	void AddChooseButton(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance);

	bool IsOpen() const;
	bool CanSwitch() const;         // in RaceMenu, its own or ours open, in versions with one of its own
	bool HoldsSliderPanel() const;  // open, or RaceMenu's slider panel still sliding back, so it isn't measured part way
	void Cancel();                  // closed by FUCK, or Esc
	void Draw();

private:
	struct Part
	{
		std::uint32_t            index    = 0;  // its place in the game's list, the slider's position for it
		RE::FormID               formID   = 0;
		RE::FormID               original = 0;  // an Unisexy part's source, when resolved
		std::uint32_t            kind     = 0;
		std::string              name;          // its name, else its editor ID
		std::string              editorID;
		std::string              plugin;        // the plugin that made it
		std::string              search;        // the three, lower case
		std::vector<std::string> tags;
		std::string              favourite;     // its key among the favourites: plugin and editor ID, else name, lower case
		std::string              picturePath;   // its card's, none for a part RaceMenu gives by name alone
		FUCK::Image              picture;
		std::string              texture;       // a paint's, as RaceMenu has it, and its folder as the plugin
		bool                     tint = false;  // it's a face tint's mask, which its picture shows as one
		bool                     crop = false;  // its picture's cut to what's painted, as a body's is mostly empty
	};

	struct PluginFilter
	{
		std::string name;
		bool        on = false;  // none on shows them all, as RaceMenu's filter does
	};

	struct TagFilter
	{
		std::string name;
		std::string label;
		bool        on = false;
	};

	// A slider's parts being gathered
	struct Listing
	{
		std::vector<Part>      parts;
		std::set<std::string>  plugins;
		std::vector<TagFilter> tags;
		std::set<std::string>  tagKeys;
	};
	static void AddPart(Listing& a_listing, std::uint32_t a_index, const RE::BGSHeadPart& a_headPart);
	static void AddPaint(Listing& a_listing, std::uint32_t a_index, const std::string& a_name, const std::string& a_texture, double a_tintType);
	static void AddFilter(RE::GFxMovieView* a_movie, Listing& a_listing, const std::string& a_name, const std::string& a_label);
	static void FinishTags(RE::GFxMovieView* a_movie, Listing& a_listing, bool a_haveNative);
	void        Start(Listing a_listing, const std::string& a_title, double a_at, std::optional<std::uint32_t> a_defaultAt = std::nullopt);

	bool Open(RE::RaceSexMenu* a_menu, RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, double a_sliderID);
	bool OpenPaint(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, PaintSlot a_slot);
	bool OpenTint(RE::GFxMovieView* a_movie, RE::GFxValue& a_entry, double a_sliderID);         // a slider's face tints, as War Paint has
	bool CanChoose(RE::GFxMovieView* a_movie, RE::GFxValue& a_entry, double a_sliderID) const;  // by a press on it, where RaceMenu has nothing for one
	bool HasOther() const { return !_tint && (_hasOwn || _paint); }                             // RaceMenu has a panel of its own for what's open
	void Send(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, std::uint32_t a_index);  // tells the game
	void Close();  // RaceMenu's panels come back in the movie update, once the picker's faded out
	void Accept(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, std::uint32_t a_index);
	void ReportPartColor(RE::RaceSexMenu* a_menu, RE::GFxValue& a_menuInstance, bool a_open);

	// Favourite parts, kept across games in parts.ini
	void LoadFavourites();
	void SaveFavourites() const;

	// Shared between drawing and the movie update. Recursive, as FUCK may close the window, a cancel, from within its own draw
	mutable std::recursive_mutex _lock;

	bool                     _enabled = false;  // RaceMenu has no picker of its own
	std::optional<double>    _askFor;           // the slider asked for
	std::optional<PaintSlot> _askForPaint;      // or the paint
	bool                  _openAsk    = false;  // the replacement menu's
	bool                  _standingIn = false;  // open for it
	bool                  _openFailed = false;  // left to its own till that closes
	bool                  _hasOwn     = false;  // RaceMenu has a panel to go back to
	bool                  _replacing  = true;   // the setting, as last seen
	std::atomic<bool>     _ownOpen{ false };

	// The slider open, and its parts
	bool                      _open       = false;
	std::string               _title;             // the slider's own name, as RaceMenu shows it
	std::vector<Part>         _parts;
	std::vector<TagFilter>    _tags;
	std::vector<PluginFilter> _plugins;           // those with a part here, sorted
	std::optional<PaintSlot>  _paint;             // RaceMenu's paint it's open for, in place of a slider
	std::optional<double>     _tint;              // or the type of the face tints a slider steps through
	double                    _first      = 0.0;  // the slider's value for the first part, -1 where it has none
	std::string               _callback;          // the slider's
	double                    _sliderID   = 0.0;
	std::uint32_t             _kind       = 0;    // which of the game's lists, e.g. 3 for hair
	std::uint32_t             _initial    = 0;    // the slider's value at open, used for Compare and Cancel
	std::uint32_t             _initialRow = 0;    // the row marked as the starting part when step 0 has a duplicate
	std::uint32_t             _selected   = 0;
	std::uint32_t             _sent       = 0;    // what the game was last told

	// Asked for by the window, sent in the movie update
	std::optional<std::uint32_t> _previewAsk;
	std::optional<std::uint32_t> _acceptAsk;
	std::optional<std::uint32_t> _navFocus;           // the row the keys or the pad were on last frame
	bool                         _cancelAsk = false;
	double                       _lastSend  = 0.0;

	// The window
	std::string       _search;
	std::atomic<bool> _searchActive{ false };
	bool              _scrollToSelected = false;
	bool              _comparing        = false;  // the part it opened on shown while Alt or the pad's X is held
	bool              _randomAsk        = false;
	float             _hintScale        = 1.0f;   // the hints' size, under 1 when a theme's font is too wide for them (DrawHintBar)
	bool              _favouritesOnly   = false;
	bool              _tagsOpen         = false;
	bool              _pluginHeaders    = false;  // the list grouped under a header for each plugin, kept in parts.ini
	bool              _cards            = false;  // pictures in place of names, kept there too
	int               _cardColumns      = 3;      // cards a row, 2 to 6
	bool              _picturesAsked    = false;  // this list's, all of them
	bool              _keepInView       = false;  // the list scrolls to the chosen part, without taking the focus
	float             _footerHeight     = 0.0f;
	float             _picturesWidth    = 0.0f;   // the pictures checkbox's, to line it up on the right
	double            _openedAt         = 0.0;
	double            _closedAt         = -1.0;
	bool              _panelsBackAsk    = false;  // RaceMenu's panels to come back, once the picker's faded out

	std::set<std::string>       _favourites;
	std::map<std::string, bool> _pluginOpen;                // each plugin's header in the list, open until folded
	bool                        _favouritesLoaded = false;
};
