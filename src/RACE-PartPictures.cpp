#include "RACE-PartPictures.h"

#include "API/FUCK_ModelRender.h"

#include "RACE-Presets.h"

namespace
{
	constexpr int         kPictureSize = 256;
	constexpr std::size_t kLoadedMax   = 3;
	constexpr auto        kTextureWait = std::chrono::milliseconds(1500);  // drawn as it is after this, should one never load
	constexpr int         kExtraDepth  = 4;

	// One brown for all, so a picture stays right whatever the player's hair colour
	const RE::NiColor kHairColour{ 0.55f, 0.40f, 0.28f };

	std::string PaintsDir() { return FUCK::PluginSettings().GetConfigDirectory() + "\\paints"; }
	std::string PicturesDir() { return FUCK::PluginSettings().GetConfigDirectory() + "\\parts"; }

	// The part's own textures and our hair colour, on a copy of each material, as the loaded model is shared with the game
	void Dress(RE::NiAVObject& a_model, RE::BGSTextureSet* a_textures)
	{
		RE::BSVisit::TraverseScenegraphGeometries(&a_model, [&](RE::BSGeometry* a_geometry) {
			auto* lighting = netimmerse_cast<RE::BSLightingShaderProperty*>(a_geometry->GetGeometryRuntimeData().shaderProperty.get());
			auto* material = lighting ? static_cast<RE::BSLightingShaderMaterialBase*>(lighting->material) : nullptr;
			const bool isHair = material && material->GetFeature() == RE::BSShaderMaterial::Feature::kHairTint;
			if (!material || (!a_textures && !isHair))
				return RE::BSVisit::BSVisitControl::kContinue;

			auto* own = static_cast<RE::BSLightingShaderMaterialBase*>(material->Create());
			if (!own)
				return RE::BSVisit::BSVisitControl::kContinue;
			own->CopyMembers(material);
			if (a_textures) {
				own->ClearTextures();
				own->OnLoadTextureSet(0, a_textures);
			}
			if (isHair)
				static_cast<RE::BSLightingShaderMaterialHairTint*>(own)->tintColor = kHairColour;
			lighting->SetMaterial(own, true);  // copies it
			delete own;
			return RE::BSVisit::BSVisitControl::kContinue;
		});
	}

	// Places the model without the game's own update, which crashes on a shape whose bones aren't all in its NIF
	void Place(RE::NiAVObject& a_object)
	{
		a_object.world = a_object.parent ? a_object.parent->world * a_object.local : a_object.local;
		if (auto* node = a_object.AsNode()) {
			for (auto& child : node->GetChildren()) {
				if (child)
					Place(*child);
			}
		}
	}

	// The part and those that come with it, such as a hairline
	bool AddModel(RE::NiNode& a_root, RE::BGSHeadPart& a_part, int a_depth = 0)
	{
		bool        added = false;
		const char* path  = a_part.GetModel();
		if (path && *path) {
			RE::NiPointer<RE::NiNode> shared;
			const auto                error = RE::BSModelDB::Demand(path, shared, {});
			if (error == RE::BSResource::ErrorCode::kNone && shared) {
				RE::NiPointer<RE::NiObject> copy(shared->Clone());
				if (auto* node = copy ? copy->AsNode() : nullptr) {
					Dress(*node, a_part.textureSet);
					a_root.AttachChild(node, true);
					added = true;
				}
			}
			if (!added)
				logger::warn("Part pictures: couldn't load {}{}", path, error == RE::BSResource::ErrorCode::kNotExist ? ", as it isn't there" : "");
		}
		for (auto* extra : a_part.extraParts) {
			if (extra && a_depth < kExtraDepth)
				added |= AddModel(a_root, *extra, a_depth + 1);
		}
		return added;
	}
}

std::string RacePartPictures::PathFor(const std::string& a_plugin, const std::string& a_name)
{
	const auto safe = [](std::string a_text) {
		std::ranges::replace_if(a_text, [](unsigned char c) { return c < 0x20 || std::strchr("\\/:*?\"<>|", c); }, '_');
		return a_text;
	};
	return std::format("{}\\{}\\{}.png", PicturesDir(), safe(a_plugin), safe(a_name));
}

std::string RacePartPictures::TexturePath(const std::string& a_texture)
{
	std::string path = a_texture;
	std::ranges::replace(path, '/', '\\');
	path.erase(0, path.find_first_not_of('\\'));
	if (_strnicmp(path.c_str(), "data\\", 5) == 0)
		path.erase(0, 5);
	return _strnicmp(path.c_str(), "textures\\", 9) == 0 ? path : "textures\\" + path;
}

std::string RacePartPictures::PaintPathFor(double a_tintType, const std::string& a_texture)
{
	// RaceMenuDefines' tint types
	const char* kind = "Face Tints";
	switch (static_cast<int>(a_tintType)) {
	case 7:
		kind = "Warpaints";
		break;
	case 256:
		kind = "Body Paints";
		break;
	case 257:
		kind = "Hand Paints";
		break;
	case 258:
		kind = "Feet Paints";
		break;
	case 259:
		kind = "Face Paints";
		break;
	}

	// In folders as the textures are, so two of one name don't share a picture
	auto path = TexturePath(a_texture).substr(9);
	std::ranges::replace_if(path, [](unsigned char c) { return c < 0x20 || std::strchr("/:*?\"<>|", c); }, '_');
	for (auto at = path.find(".."); at != std::string::npos; at = path.find("..", at))
		path.replace(at, 2, "_");
	if (path.size() > 4 && _stricmp(path.c_str() + path.size() - 4, ".dds") == 0)
		path.resize(path.size() - 4);
	return std::format("{}\\{}\\{}.png", PaintsDir(), kind, path);
}

void RacePartPictures::ClearPaints()
{
	std::error_code ec;
	fs::remove_all(PaintsDir(), ec);
	if (ec)
		logger::warn("Part pictures: couldn't clear {}: {}", PaintsDir(), ec.message());
}

// Where a part's is up to, looked for on disk the first time
RacePartPictures::State& RacePartPictures::Find(const Asked& a_asked, bool& a_isMissing)
{
	const auto [it, isNew] = _states.try_emplace(a_asked.part, State::kWaiting);
	std::error_code ec;
	if (isNew && fs::exists(a_asked.path, ec))
		it->second = State::kReady;
	a_isMissing = isNew && it->second == State::kWaiting;
	if (a_isMissing && Waiting() == 1) {
		_total     = 0;
		_failed    = 0;
		_startedAt = std::chrono::steady_clock::now();
	}
	_total += a_isMissing;
	return it->second;
}

std::size_t RacePartPictures::Waiting() const
{
	return static_cast<std::size_t>(std::ranges::count(_states | std::views::values, State::kWaiting));
}

void RacePartPictures::AskAll(std::vector<Asked> a_parts)
{
	std::scoped_lock lock(_lock);
	std::erase_if(_states, [](const auto& a_state) { return a_state.second == State::kStopped; });
	std::erase_if(a_parts, [&](const Asked& a_asked) {
		bool isMissing = false;
		Find(a_asked, isMissing);
		return !isMissing;
	});
	std::ranges::reverse(a_parts);
	_queue.insert(_queue.begin(), std::make_move_iterator(a_parts.begin()), std::make_move_iterator(a_parts.end()));
}

RacePartPictures::State RacePartPictures::Ask(RE::FormID a_part, const std::string& a_path)
{
	std::scoped_lock lock(_lock);
	Asked asked{ a_part, a_path };
	bool  isMissing = false;
	auto& state     = Find(asked, isMissing);
	if (isMissing) {
		_queue.push_back(std::move(asked));
	} else if (state == State::kWaiting) {
		if (const auto it = std::ranges::find(_queue, a_part, &Asked::part); it != _queue.end())
			std::rotate(it, it + 1, _queue.end());
	}
	return state;
}

RacePartPictures::Progress RacePartPictures::GetProgress() const
{
	std::scoped_lock lock(_lock);
	const auto       waiting = Waiting();
	return waiting ? Progress{ _total - std::min(waiting, _total), _total } : Progress{};
}

void RacePartPictures::Step()
{
	std::scoped_lock lock(_lock);
	const auto       now = std::chrono::steady_clock::now();
	if (_total && Waiting() == 0)
		Finish(false);

	std::erase_if(_loaded, [&](Loaded& a_loaded) {
		if (now - a_loaded.at < kTextureWait && !TexturesReady(a_loaded.model.get()))
			return false;

		FUCK::ModelRenderRequest request;
		request.model       = a_loaded.model.get();
		request.path        = a_loaded.asked.path.c_str();
		request.pixels      = kPictureSize;
		request.supersample = 3;
		request.userdata    = reinterpret_cast<void*>(static_cast<std::uintptr_t>(a_loaded.asked.part));
		request.callback    = [](const char*, bool a_ok, void* a_part) {
			auto*            self = RacePartPictures::GetSingleton();
			std::scoped_lock lock(self->_lock);
			self->Settle(static_cast<RE::FormID>(reinterpret_cast<std::uintptr_t>(a_part)), a_ok);
		};
		if (!FUCK::RenderModel(request))
			Settle(a_loaded.asked.part, false);
		return true;
	});

	// One model an update, so scrolling stays smooth
	if (_queue.empty() || _loaded.size() >= kLoadedMax)
		return;
	auto asked = std::move(_queue.back());
	_queue.pop_back();

	auto*                     part = RE::TESForm::LookupByID<RE::BGSHeadPart>(asked.part);
	RE::NiPointer<RE::NiNode> model(RE::NiNode::Create());
	if (!part || !model || !AddModel(*model, *part)) {
		Settle(asked.part, false);
		return;
	}
	Place(*model);
	_loaded.push_back({ std::move(asked), std::move(model), now });
}

void RacePartPictures::Stop()
{
	std::scoped_lock lock(_lock);
	if (Waiting())
		Finish(true);
	_queue.clear();
	_loaded.clear();
	std::erase_if(_states, [](const auto& a_state) { return a_state.second == State::kWaiting; });
}

void RacePartPictures::Pause()
{
	std::scoped_lock lock(_lock);
	if (Waiting())
		Finish(true);
	_queue.clear();
	_loaded.clear();
	for (auto& state : _states | std::views::values) {
		if (state == State::kWaiting)
			state = State::kStopped;
	}
}

bool RacePartPictures::Clear()
{
	std::scoped_lock lock(_lock);
	_queue.clear();
	_loaded.clear();
	_states.clear();
	std::error_code ec;
	const bool any = fs::exists(PicturesDir(), ec);
	fs::remove_all(PicturesDir(), ec);
	if (ec)
		logger::warn("Part pictures: couldn't clear {}: {}", PicturesDir(), ec.message());
	return any;
}

// A part's picture made or not, unless it's been dropped since
void RacePartPictures::Settle(RE::FormID a_part, bool a_ok)
{
	if (const auto it = _states.find(a_part); it != _states.end())
		it->second = a_ok ? State::kReady : State::kFailed;
	_failed += !a_ok;
}

void RacePartPictures::Finish(bool a_stopped)
{
	const auto left    = Waiting() + _failed;
	const auto made    = _total > left ? _total - left : 0;
	const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - _startedAt).count();
	logger::info("Part pictures: {} after {:.2f} s, {} of {} made ({:.1f} ms each)", a_stopped ? "stopped" : "finished", elapsed, made, _total,
		made ? elapsed * 1000.0 / static_cast<double>(made) : 0.0);
	_total = 0;
}
