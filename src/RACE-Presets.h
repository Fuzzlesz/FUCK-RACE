#pragma once

// RaceMenu's Presets tab as a FUCK window: cards with portraits, folders, search, and favourites, in place of RaceMenu's own panel
class RacePresets : public REX::Singleton<RacePresets>
{
public:
	void Initialize();

	// RaceMenu's movie update, where everything that touches the movie happens: the panel swap, preset reads, loads, saves, and portraits
	void InstallHooks(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance);
	void OnAdvanceMovie(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, int a_mode);
	void OnRaceMenuClose();

	// Whether RaceMenu's panel is ours, so its ShowAll stays hidden
	bool ReplacesPanel() const;

	bool IsWindowOpen() const;
	void DrawWindow();

	// RaceMenu's answer to dressing the copy, and FUCK's to drawing it, from their own threads. A late answer for an earlier
	// preset is ignored, as its job has moved on
	void OnDressed(std::uint32_t a_job, bool a_ok);
	void OnDrawn(std::uint32_t a_job, bool a_ok);

private:
	struct Entry
	{
		std::string rel;            // from the presets folder, e.g. "Nord\\Female\\Nord_Female_01.jslot"
		std::string name;           // the file's name without .jslot
		std::string folder;         // rel's folder, "" at the top
		std::string portrait;       // where its portrait is, or would be
		std::int64_t fileTime = 0;  // when the preset last changed, so a portrait older than it is made again
		bool        hasPortrait = false;
		bool        portraitFailed = false;

		FUCK::Image image;
		bool        imageAsked = false;

		// From RaceMenu's own reader, filled in a few a frame
		bool                     read = false;
		std::vector<std::string> mods;
		std::vector<std::string> missingMods;
		int                      headParts = 0;
		int                      colours   = 0;
		int                      sliders   = 0;

		// Who it was made for, from its face's head part: the races that head is for, and its sex (-1 either)
		std::vector<RE::TESRace*> races;
		int                       sex = -1;
	};

	// The race and sex to switch to before a load, as RaceMenu applies a preset to whatever's in front of it
	struct Body
	{
		std::vector<RE::TESRace*> races;
		int                       sex = -1;
	};

	// Switching over, a step a frame: sex, then race, each once, each waiting out RaceMenu's rebuild
	struct Switch
	{
		bool                                  sexTried  = false;
		bool                                  raceTried = false;
		bool                                  waiting   = false;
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
		Step                                  step = Step::kIdle;
		std::string                           rel;
		RE::NiPointer<RE::TESObjectREFR>      ref;
		RE::BGSColorForm*                     hair = nullptr;    // its own, as RaceMenu's load writes the preset's into it
		double                                since    = 0.0;    // on the portraits' clock
		double                                enableAt = -1.0;   // when it's enabled once dressed, -1 not set yet
		int                                   rebuilds = 0;      // times its head came out as the player's and was built again
		std::atomic<std::uint32_t>            job{ 0 };          // which preset the answers below are for
		std::atomic<int>                      dressed{ 0 };      // 0 waiting, 1 yes, -1 no
		std::atomic<int>                      drawn{ 0 };
	};

	struct Portraits
	{
		bool                     running = false;
		std::vector<std::string> queue;  // rels still to do
		std::size_t              total = 0;
	};

	// A load waiting on a switch of race or sex
	struct PendingLoad
	{
		std::string rel;
		Body        body;
		Switch      change;
	};

	void Scan();
	void LoadFavourites();
	void SaveFavourites() const;
	void ToggleFavourite(const std::string& a_rel);

	void ReadSome(RE::GFxMovieView* a_movie, int a_count);
	bool StepSwitch(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, const Body& a_body, Switch& a_switch);
	Body BodyOf(const std::string& a_rel);
	bool LoadPreset(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, const std::string& a_rel);
	bool LoadFile(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, const std::string& a_dataPath);

	bool SavePreset(RE::GFxMovieView* a_movie, const std::string& a_name);

	void StartPortraits(bool a_remake);
	void StepPortraits();
	void StepCopy(Copy& a_copy);                   // with the lock held
	void FinishCopy(Copy& a_copy, bool a_made);    // with the lock held
	bool PlaceCopy(Copy& a_copy, const Entry& a_entry);
	void RemoveCopy(Copy& a_copy);
	void StopPortraits();                          // with the lock held

	void DrawCards(float a_height);
	void DrawFooter();

	Entry*       Find(const std::string& a_rel);
	bool         Matches(const Entry& a_entry) const;
	std::size_t  CountMissingPortraits() const;

	mutable std::mutex       _lock;  // the entries, and the asks below, shared between drawing and the movie update
	std::vector<Entry>       _entries;
	std::set<std::string>    _favourites;
	std::string              _selected;
	std::string              _search;
	bool                     _favouritesOnly = false;
	std::string              _saveName;
	std::string              _status;
	bool                     _statusBad = false;

	// Asked for by the window, done in the movie update
	std::optional<std::string> _loadAsk;
	std::optional<std::string> _saveAsk;
	bool                       _remakeAsk    = false;
	bool                       _stopAsk      = false;
	bool                       _scanAsk      = true;

	Portraits                  _portraits;

	// The portraits' clock, in seconds, which stands still while the game does, e.g. alt-tabbed, so no step times out then
	double                                _clock     = 0.0;
	double                                _clockStep = 0.0;  // the last frame's move of it
	std::chrono::steady_clock::time_point _clockAt;
	double                                _holdCopiesUntil = 0.0;  // on that clock, while a load of the player's settles
	std::array<Copy, 4>        _copies;   // most of a portrait is waiting on the game, so several are made at once
	std::atomic<std::uint32_t> _lastJob{ 0 };

	std::optional<PendingLoad> _pendingLoad;
	double                     _framingHeldUntil = -1.0;  // on the portraits' clock, -1 not held or still loading
	double                     _framingLoadedAt  = 0.0;
	double                     _framingStillFor  = 0.0;   // how long the head's been still since the load
	RE::NiPoint3               _framingHeadAt;
	RE::NiAVObject*            _framingModel   = nullptr;  // the model at the load, compared only, to see it rebuilt
	bool                       _framingRebuilt = false;
	bool  _wasOpen       = false;
	bool  _autoHeld      = false;  // stopped by hand, so the missing ones aren't started again until the list is next read
	std::atomic<bool> _raceSexSafe{ false };  // a change of race or sex is safe here: the new game's, or with ShowRaceMenu NG
	int   _lastMode      = -1;
	bool  _lastReplace   = false;
	float _footerHeight  = 0.0f;
};
