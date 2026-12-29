#pragma once

#include <future>

// Whether a model's diffuse and normal textures are there to be drawn
bool TexturesReady(RE::NiAVObject* a_model);

// RaceMenu's Presets tab as a FUCK window: cards with portraits, folders, search, and favourites, in place of RaceMenu's own panel
class RacePresets : public REX::Singleton<RacePresets>
{
public:
	void Initialize();

	// RaceMenu's movie update, where everything that touches the movie happens: the panel swap, preset reads, loads, saves, and portraits
	void InstallHooks(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance);
	void OnAdvanceMovie(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, int a_mode);
	void OnRaceMenuClose();
	void OnSaveGame();

	// Whether RaceMenu's panel is ours, so its ShowAll stays hidden
	bool ReplacesPanel() const;

	bool IsWindowOpen() const;
	bool IsSearchActive() const { return _searchActive.load(); }
	bool IsHeadImportDialogOpen() const { return _headImportDialogOpen.load(); }
	bool IsOnTab() const;     // on RaceMenu's Presets tab, which the window replaces, before it's shown
	bool IsSettling() const;  // RaceMenu's own panels still going, so the window passes the input on
	void DrawWindow();

	// Fitting Room hosts the browser with search, filters, favourites and existing portraits. The host handles selection and load.
	// a_selected and both callbacks use a path under the presets folder without .jslot
	using HostPick = void (*)(const char* a_stem);
	void DrawHosted(float a_height, HostPick a_select, HostPick a_load, const char* a_selected);

	// RaceMenu's answer to dressing the copy, and FUCK's to drawing it, from their own threads. A late answer for an earlier
	// preset is ignored, as its job has moved on
	void OnDressed(std::uint32_t a_job, bool a_ok);
	void OnDrawn(std::uint32_t a_job, bool a_ok);

private:
	struct Entry
	{
		std::string  rel;                     // from the presets folder, e.g. "Nord\\Female\\Nord_Female_01.jslot"
		std::string  name;                    // the file's name without .jslot
		std::string  folder;                  // rel's folder, "" at the top
		std::string  pairedHead;              // a matching exported NIF, from the game folder
		std::string  portrait;                // where its portrait is, or would be
		std::int64_t fileTime       = 0;      // when the preset last changed, so a portrait older than it is made again
		std::int64_t headTime       = 0;      // the paired export's write time
		bool         hasPortrait    = false;
		bool         portraitFailed = false;
		bool         damaged        = false;  // the file can't be read: empty, or not a preset. Also set for a broken morph below
		std::string  brokenMorph;             // a head part's morph file that isn't a FaceGen morph, which would crash the game on a load
		bool         crashed        = false;  // the game went down while its portrait was being made, so portraits skip it until it's retried
		bool         bodyRead       = false;  // its race and sex read from the file, as a host does without RaceMenu's reader

		FUCK::Image image;
		bool        imageAsked = false;

		// From RaceMenu's own reader, filled in a few a frame
		bool                     read      = false;
		std::vector<std::string> mods;
		std::vector<std::string> missingMods;
		std::vector<std::pair<std::string, bool>> parts;  // its head parts, or the plugin for one that's missing, and whether each is loaded
		int                      headParts = 0;
		int                      colours   = 0;
		int                      sliders   = 0;

		// Who it was made for, from its head parts: the races they're for, and its sex (-1 either)
		std::vector<RE::TESRace*> races;
		int                       sex = -1;
	};

	// The race and sex to switch to before a load, as RaceMenu applies a preset to whatever's in front of it
	struct Body
	{
		std::vector<RE::TESRace*> races;
		int                       sex = -1;
	};

	enum class SwitchResult
	{
		kWaiting,
		kReady,
		kFailed
	};

	// Switching over, a step a frame: sex, then race, each once, each waiting out RaceMenu's rebuild
	struct Switch
	{
		bool                                  sexTried  = false;
		bool                                  raceTried = false;
		bool                                  waiting   = false;
		bool                                  switched  = false;  // the race or sex was changed for it
		std::chrono::steady_clock::time_point since;
	};

	// Portraits are made on stand-ins out of sight, a few at once: copies of the player, made the preset's race and sex, dressed
	// by RaceMenu's own load and drawn off screen by FUCK. The player and the camera are never touched
	enum class Step
	{
		kIdle,
		kDress,
		kBuild,
		kDraw
	};

	struct Copy
	{
		Step                             step     = Step::kIdle;
		std::string                      rel;
		RE::NiPointer<RE::TESObjectREFR> ref;
		RE::BGSColorForm*                hair     = nullptr;  // its own, as RaceMenu's load writes the preset's into it
		double                           since    = 0.0;      // on the portraits' clock
		double                           enableAt = -1.0;     // when it's enabled once dressed, -1 not set yet
		RE::NiPointer<RE::NiAVObject>    settledFace;
		int                              rebuilds = 0;        // times its head came out as the player's and was built again
		bool                             erin       = false;  // an ErinRace race, whose head ErinRace finishes after the game builds it
		int                              erinSkin   = -1;     // ErinRace's complexion number its preset's skin is, -1 none to give
		double                           skinSentAt = -1.0;   // when that was sent to ErinRace, on the portraits' clock, -1 not yet
		// Each answer carries its job ID so an old callback can't write into a reused slot
		std::atomic<std::uint64_t> dressed{ 0 };
		std::atomic<std::uint64_t> drawn{ 0 };
	};

	struct Portraits
	{
		std::chrono::steady_clock::time_point startedAt{};
		bool                     running = false;
		std::vector<std::string> queue;  // rels still to do
		std::size_t              total   = 0;
	};

	// A preset load waiting for portrait copies or a race or sex switch
	struct PendingLoad
	{
		std::string rel;
		Body        body;
		Switch      change;
		bool        applied = false;
		std::chrono::steady_clock::time_point waitingSince{};
	};

	// A load that switched race or sex, watched a moment after it lands, as a race's own default look can land on top of it
	struct LoadGuard
	{
		std::string                           rel;
		RE::BGSHeadPart*                      hair = nullptr;  // the preset's, which the player should still wear
		std::chrono::steady_clock::time_point until;
	};

	// Khajiit, Argonian or the rest, for matching a host's cards to the player
	enum class Kind
	{
		kOther,
		kKhajiit,
		kArgonian
	};

	static void               PairLooseHeads(std::vector<Entry>& a_found);
	static std::vector<Entry> ScanFiles(const std::filesystem::path& a_portraits);
	void MergeScan(std::vector<Entry> a_found);  // called with _lock held
	void UpdateOpeningScan();
	void Scan();
	void LoadFavourites();
	void SaveFavourites() const;
	void ToggleFavourite(const std::string& a_rel);

	void ReadSome(RE::GFxMovieView* a_movie);
	bool ReadBodyOf(const std::string& a_rel);  // its plugins, parts, race and sex. False when it can't be loaded
	SwitchResult StepSwitch(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, const Body& a_body, Switch& a_switch);
	Body BodyOf(const std::string& a_rel);
	SwitchResult StepLoad(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, PendingLoad& a_load);
	SwitchResult StepOpenLoad(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, PendingLoad& a_load);

	bool SavePreset(RE::GFxMovieView* a_movie, const std::string& a_name);

	// A copy beside it, named "Name (2)" and on, with its portrait, giving the copy's path from the presets folder
	std::optional<std::string> DuplicatePreset(const std::string& a_rel);
	// Into the Recycle Bin, so it can be put back, its portrait removed as it's made again if it is
	bool DeletePreset(const std::string& a_rel);
	// To a new name or folder, with its portrait and its place among the favourites, giving its new path from the presets folder
	std::optional<std::string> RenamePreset(const std::string& a_rel, const std::string& a_name);
	// A duplicate or a delete from a card's menu, with a note of what became of it. a_choose picks the copy
	void RunDuplicate(const std::string& a_rel, bool a_choose);
	void RunDelete(const std::string& a_rel);
	// What became of a save, a duplicate, or a delete, in the empty name field for a few seconds
	void Note(std::string a_text, bool a_bad);

	// The portraits being made, in a file that's gone once they're done, so those under way when the game went down are known on
	// the next start and skipped. With the lock held
	void WriteInFlight() const;
	void ReadInFlight();

	void StartPortraits(bool a_remake);
	void KeepPortraitVersion();  // with the lock held
	void StepPortraits();
	void StepCopy(Copy& a_copy);                           // with the lock held
	bool HeadBuilding() const;                             // with the lock held
	void FinishCopy(Copy& a_copy, const char* a_failure);  // with the lock held
	bool PlaceCopy(Copy& a_copy, const Entry& a_entry);
	void RemoveCopy(Copy& a_copy);
	void FinishPortraits(bool a_cancelled);                // with the lock held
	void StopPortraits();                                  // with the lock held

	bool DrawSearchRow(bool a_focusSearch);
	void DrawFilter(float a_top);          // the filter button's popup: sort, sex, and races, beside the panel from a_top down
	bool DrawCards(float a_height, bool a_focus);
	void ApplyCard(const Entry& a_entry);  // with the lock held
	void DrawFooter();
	void FinishHeadImport(bool a_keepEditor = false);
	void UpdatePresetFraming();
	void StartPresetFraming();  // the head's changed, so the camera settles on the new one
	bool AdvanceHeadImport(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, int a_mode);

	Entry*      Find(const std::string& a_rel);
	static Kind KindOf(RE::TESRace* a_race);
	bool        SuitsHost(const Entry& a_entry) const;  // the player's sex and kind of race, for a host's cards
	bool        Matches(const Entry& a_entry) const;
	std::size_t CountMissingPortraits() const;

	mutable std::mutex              _lock;                        // the entries, and the asks below, shared between drawing and the movie update
	std::vector<Entry>              _entries;
	std::future<std::vector<Entry>> _openingScan;
	std::set<std::string>           _favourites;
	std::set<std::string>           _crashed;                     // lower case rels whose portrait the game went down making
	std::optional<LoadGuard>        _loadGuard;
	bool                            _portraitsRestamped = false;  // this start began a new portrait version, saved once portraits are made
	std::string                     _selected;
	std::string                     _search;
	std::atomic<bool>               _searchActive{ false };
	float                           _filterButtonWidth  = 0.0f;
	bool                            _favouritesOnly     = false;

	// How the cards are shown: their size, their order in a folder, and who they're for
	enum Sort : int
	{
		kSortName,
		kSortRace,
		kSortSex
	};
	int                    _cardColumns = 4;   // cards a row, 3 to 7
	int                    _sort        = kSortName;
	int                    _filterSex   = -1;  // -1 either
	std::set<RE::TESRace*> _filterRaces;       // none shows every race
	std::string            _saveName;
	std::string            _saveDefault;       // saved under while the field's empty, and shown in it. Made again once it's emptied
	std::string            _saveNote;          // shown in the empty name field after a save, or a failed load, in place of a line beneath
	bool                   _saveNoteBad = false;
	double                 _saveNoteAt  = 0.0;

	// Asked for by the window, done in the movie update
	std::optional<std::string>                         _loadAsk;
	std::optional<std::string>                         _saveAsk;
	bool                                               _importHeadAsk  = false;
	bool                                               _remakeAsk      = false;
	int                                                _tabStepAsk     = 0;     // LT or RT, passed on to RaceMenu's tabs while this panel holds the pad
	double                                             _tabStepsFrom   = -1.0;  // LT and RT passed on from then, set as the window first draws
	bool                                               _stopAsk        = false;
	bool                                               _doneAsk        = false; // RaceMenu's Done, its key pressed over this panel
	bool                                               _doneKeyDown    = false; // the key held last frame, so a press counts once
	bool                                               _scanAsk        = true;
	std::optional<std::string>                         _duplicateAsk;
	std::optional<std::string>                         _deleteAsk;
	std::optional<std::string>                         _countsAsk;              // the card hovered, for its tooltip
	std::optional<std::string>                         _retryAsk;               // a portrait skipped after a crash, to try again
	std::optional<std::pair<std::string, std::string>> _renameAsk;              // from, to
	std::optional<std::string>                         _renameFrom;             // the preset being renamed, its name in the save field
	bool                                               _focusSaveField = false;
	std::string                                        _menuFor;                // the preset a card's right-click menu is open for
	std::optional<ImVec2>                              _menuMouse;              // where the card's menu was opened with the mouse

	Portraits _portraits;

	// The portraits' clock, in seconds, which stands still while the game does, e.g. alt-tabbed, so no step times out then
	double                                _clock           = 0.0;
	std::chrono::steady_clock::time_point _clockAt;
	double                                _holdCopiesUntil = 0.0;  // on that clock, while a load of the player's settles
	std::array<Copy, 4>                   _copies;                 // most of a portrait is waiting on the game, so several are made at once
	std::uint32_t                         _lastJob         = 0;

	std::optional<PendingLoad> _pendingLoad;
	std::optional<std::string> _headImport;                  // empty path opens RaceMenu's file chooser
	std::string                _pairedHeadAfterLoad;
	RE::GPtr<RE::GFxMovieView> _headImportMovie;
	RE::GFxValue               _headImportEditor;
	std::atomic<bool>          _headImportDialogOpen{ false };

	std::chrono::steady_clock::time_point _framingTickAt;

	double                     _framingElapsed   = -1.0;     // seconds since the load, -1 outside the camera settling period
	double                     _framingLoadedAt  =  0.0;
	double                     _framingStillFor  =  0.0;     // how long the head's been still since the load
	RE::NiPoint3               _framingHeadAt{};
	RE::NiAVObject*            _framingModel     = nullptr;  // the model at the load, compared only, to see it rebuilt
	bool                       _framingRebuilt   = false;

	bool                _wasOpen           = false;
	double              _lastClickAt       = -1.0;   // the selected card's last click, so a second soon after loads it
	bool                _autoHeld          = false;  // stopped by hand, so the missing ones aren't started again until the list is next read
	std::atomic<bool>   _raceSexSafe{ false };       // a change of race or sex is safe here: the new game's, or with ShowRaceMenu NG
	std::atomic<int>    _lastMode{ -1 };
	std::atomic<double> _onTabAt{ -100.0 };          // when the Presets tab was last stepped onto, steady seconds
	bool                _lastReplace       = false;
	bool                _openLoading       = false;  // the replacement menu's own browser is loading one
	bool                _openPartsHidden   = false;  // the replacement menu's bottom bar, out of the way while the window's up
	float               _footerHeight      = 0.0f;
	float               _matchRaceSexWidth = 0.0f;
	float               _actionScale       = 1.0f;   // the footer's buttons after Apply, under 1 when they don't fit (DrawHintBar)
	bool                _focusCardSize     = false;
	bool                _showCardTips      = false;
	ImVec2              _tipMouseAt{};
	bool                _focusCardsOnOpen  = false;
	std::string         _focusedCard;

	// Drawn by a host rather than over RaceMenu (DrawHosted)
	bool                       _hosted      = false;
	std::optional<std::string> _hostPicked;            // a card clicked this frame, for the host once the cards are drawn
	bool                       _hostLoads   = false;
	int                        _hostSex     = -1;      // the player's, for a host's cards
	Kind                       _hostKind    = Kind::kOther;
	double                     _hostDrawnAt = -100.0;  // its last draw, so a host opening it again reads the list again
};
