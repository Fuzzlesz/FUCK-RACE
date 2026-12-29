#pragma once

// Pictures of head parts for the part picker's cards, each part on its own, face on. Kept as .png files, so each is only made once
class RacePartPictures : public REX::Singleton<RacePartPictures>
{
public:
	enum class State
	{
		kWaiting,
		kReady,    // its file's there
		kFailed,   // nothing to show, e.g. a part without a model
		kStopped,  // not till a list's next asked for
	};

	struct Asked
	{
		RE::FormID  part = 0;
		std::string path;
	};

	// Those being made, 0 of 0 with none
	struct Progress
	{
		std::size_t done  = 0;
		std::size_t total = 0;
	};

	static std::string PathFor(const std::string& a_plugin, const std::string& a_name);

	// A paint or tint's texture as it is, whose copy FUCK keeps as the card's loaded
	static std::string TexturePath(const std::string& a_texture);  // as the game has it, under textures
	static std::string PaintPathFor(double a_tintType, const std::string& a_texture);
	static void        ClearPaints();

	void     AskAll(std::vector<Asked> a_parts);  // a whole list's, in order, those already there left alone
	State    Ask(RE::FormID a_part, const std::string& a_path);  // one in view, which goes ahead of the rest
	Progress GetProgress() const;

	void Step();   // once a movie update, as it loads models
	void Stop();   // drops what hasn't been drawn yet
	void Pause();  // the same, but those in view don't ask again
	bool Clear();  // deletes them all, to be made again. Whether there were any

private:
	struct Loaded
	{
		Asked                                 asked;
		RE::NiPointer<RE::NiNode>             model;
		std::chrono::steady_clock::time_point at;
	};

	State&      Find(const Asked& a_asked, bool& a_isMissing);
	std::size_t Waiting() const;
	void        Settle(RE::FormID a_part, bool a_ok);
	void        Finish(bool a_stopped);

	mutable std::mutex                    _lock;        // the answers come from FUCK's writer thread
	std::unordered_map<RE::FormID, State> _states;
	std::vector<Asked>                    _queue;       // the next one last
	std::vector<Loaded>                   _loaded;      // waiting for their textures
	std::size_t                           _total  = 0;  // asked for since there were last none to make
	std::size_t                           _failed = 0;  // and those that didn't work out
	std::chrono::steady_clock::time_point _startedAt;
};
