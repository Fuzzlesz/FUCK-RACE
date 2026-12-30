#include "RACE-ColorPicker.h"
#include "RACE-Inputs.h"
#include "RACE-OpenRaceMenu.h"
#include "RACE-Settings.h"
#include "RACE-Widget.h"

namespace
{
	constexpr double TINT_TYPE_HAIR    = 128.0;  // RaceMenuDefines.TINT_TYPE_HAIR
	constexpr double ENTRY_TYPE_SLIDER = 2.0;    // RaceMenuDefines.ENTRY_TYPE_SLIDER

	constexpr double APPLY_INTERVAL  = 0.1;  // Same pace as RaceMenu's requestUpdate
	constexpr double RESTORE_TIMEOUT = 5.0;  // Gives up on a colour that never lands
	constexpr double SETTLE_TIME     = 0.25;
	constexpr double GUARD_WINDOW    = 2.0;
	constexpr double GUARD_INTERVAL  = 0.2;

	// Replaces an ActionScript function while keeping the original callable
	class WrappedHandler : public RE::GFxFunctionHandler
	{
	public:
		explicit WrappedHandler(std::string a_origName) :
			_origName(std::move(a_origName)) {}

	protected:
		void CallOriginal(Params& a_params) const
		{
			if (a_params.thisPtr) {
				a_params.thisPtr->Invoke(_origName.c_str(), a_params.retVal, a_params.args, a_params.argCount);
			}
		}

	private:
		std::string _origName;
	};

	template <class THandler>
	void WrapMember(RE::GFxMovieView* a_movie, RE::GFxValue& a_object, const char* a_name)
	{
		RE::GFxValue orig;
		if (!a_object.GetMember(a_name, &orig) || !orig.IsObject())
			return;

		std::string origName = std::string("FUCK_orig_") + a_name;
		a_object.SetMember(origName.c_str(), orig);

		RE::GFxValue wrapped;
		a_movie->CreateFunction(&wrapped, new THandler(std::move(origName)));
		a_object.SetMember(a_name, wrapped);
	}

	bool FindOpenField(RE::GFxValue& a_menuInstance, RE::GFxValue& a_colorField)
	{
		RE::GFxValue visible;
		return a_menuInstance.GetMember("colorField", &a_colorField) && a_colorField.IsObject() &&
		       a_colorField.GetMember("_visible", &visible) && visible.IsBool() && visible.GetBool();
	}

	std::uint32_t FieldArgb(double a_rgb, double a_alpha)
	{
		auto rgb   = static_cast<std::uint32_t>(a_rgb) & 0xFFFFFF;
		auto alpha = static_cast<std::uint32_t>(std::clamp(a_alpha, 0.0, 255.0));
		return (alpha << 24) | rgb;
	}

	// AS colours are signed, from its bitwise ops, and RaceMenu's scripts read them back as int
	std::uint32_t ToArgb(double a_value)
	{
		return static_cast<std::uint32_t>(static_cast<std::int64_t>(a_value));
	}

	RE::GFxValue ToNumber(std::uint32_t a_argb)
	{
		return RE::GFxValue(static_cast<double>(static_cast<std::int32_t>(a_argb)));
	}

	std::uint32_t EntryColor(RE::GFxValue& a_entry)
	{
		RE::GFxValue fillColor;
		return a_entry.GetMember("fillColor", &fillColor) && fillColor.IsNumber() ? ToArgb(fillColor.GetNumber()) : 0;
	}

	// Mask alpha is a float, so allow a step of rounding
	bool SameColor(std::uint32_t a_lhs, std::uint32_t a_rhs)
	{
		int alphaDiff = static_cast<int>(a_lhs >> 24) - static_cast<int>(a_rhs >> 24);
		return (a_lhs & 0xFFFFFF) == (a_rhs & 0xFFFFFF) && std::abs(alphaDiff) <= 1;
	}

	// The entry SetSliderColors writes to, so we always agree on the swatch
	bool GetColorEntry(RE::GFxValue& a_menuInstance, double a_tintType, RE::GFxValue& a_entry)
	{
		RE::GFxValue tintType(a_tintType);
		return a_menuInstance.Invoke("GetSliderByType", &a_entry, &tintType, 1) && a_entry.IsObject();
	}

	// RaceMenu's count of the face tints in use, kept as its own colour field keeps it. Overlays have no such limit
	void CountTint(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, double a_tintType, std::uint32_t a_oldAlpha, std::uint32_t a_newAlpha)
	{
		constexpr double FIRST_OVERLAY = 256.0;  // RaceMenuDefines.TINT_TYPE_BODYPAINT

		RE::GFxValue count;
		if (a_tintType >= FIRST_OVERLAY || (a_oldAlpha == 0) == (a_newAlpha == 0) || !a_movie->GetVariable(&count, "_global.tintCount") || !count.IsNumber())
			return;
		a_movie->SetVariable("_global.tintCount", RE::GFxValue(count.GetNumber() + (a_newAlpha ? 1.0 : -1.0)));
		a_menuInstance.Invoke("UpdateTintCount", nullptr, nullptr, 0);
	}

	bool FindSliderByID(RE::GFxValue& a_menuInstance, double a_sliderID, RE::GFxValue& a_entry)
	{
		RE::GFxValue itemList;
		RE::GFxValue entryList;
		if (!a_menuInstance.GetMember("itemList", &itemList) || !itemList.GetMember("entryList", &entryList) || !entryList.IsArray())
			return false;

		for (std::uint32_t i = 0; i < entryList.GetArraySize(); ++i) {
			RE::GFxValue sliderID;
			if (entryList.GetElement(i, &a_entry) && a_entry.IsObject() &&
				a_entry.GetMember("sliderID", &sliderID) && sliderID.IsNumber() && sliderID.GetNumber() == a_sliderID) {
				return true;
			}
		}
		return false;
	}

	enum class SliderState
	{
		kSteady,
		kFresh,
		kMoved
	};

	// Entries are tagged on first sight, so a rebuilt list (menu open, race change, preset load)
	// reads as fresh rather than a user change
	SliderState TrackSlider(RE::GFxValue& a_entry, const char* a_tag, double& a_lastPos)
	{
		RE::GFxValue position;
		if (!a_entry.GetMember("position", &position) || !position.IsNumber())
			return SliderState::kSteady;

		double pos = position.GetNumber();
		if (!a_entry.HasMember(a_tag)) {
			a_entry.SetMember(a_tag, RE::GFxValue(true));
			a_lastPos = pos;
			return SliderState::kFresh;
		}

		return pos == std::exchange(a_lastPos, pos) ? SliderState::kSteady : SliderState::kMoved;
	}

	// One mask per texture, in the order RaceMenu's tint index counts them
	std::vector<RE::TintMask*> GetMasks(RE::TintMask::Type a_type)
	{
		std::vector<RE::TintMask*> masks;
		if (auto player = RE::PlayerCharacter::GetSingleton()) {
			for (auto mask : player->GetPlayerRuntimeData().tintMasks) {
				if (mask && mask->type == a_type) {
					masks.push_back(mask);
				}
			}
		}
		return masks;
	}

	// Only the selected texture's mask should have any alpha. The rest keep whatever colour they
	// last had, and SetSliderColors takes the last visible one
	std::optional<std::uint32_t> GetActiveMask(RE::TintMask::Type a_type, double a_index)
	{
		if (a_index < 0.0)
			return std::nullopt;

		auto masks = GetMasks(a_type);
		auto index = static_cast<std::size_t>(a_index);
		if (index >= masks.size() || masks[index]->alpha <= 0.0f)
			return std::nullopt;

		auto mask  = masks[index];
		auto alpha = static_cast<std::uint32_t>(std::lround(std::clamp(mask->alpha, 0.0f, 1.0f) * 255.0f));
		return (alpha << 24) | (mask->color.red << 16) | (mask->color.green << 8) | mask->color.blue;
	}

	std::uint32_t ToByte(float a_value)
	{
		return static_cast<std::uint32_t>(std::lround(std::clamp(a_value, 0.0f, 1.0f) * 255.0f));
	}

	std::uint32_t PackArgb(const float a_rgba[4])
	{
		return (ToByte(a_rgba[3]) << 24) | (ToByte(a_rgba[0]) << 16) | (ToByte(a_rgba[1]) << 8) | ToByte(a_rgba[2]);
	}

	void UnpackArgb(std::uint32_t a_argb, float a_rgba[4])
	{
		a_rgba[0] = ((a_argb >> 16) & 0xFF) / 255.0f;
		a_rgba[1] = ((a_argb >> 8) & 0xFF) / 255.0f;
		a_rgba[2] = (a_argb & 0xFF) / 255.0f;
		a_rgba[3] = (a_argb >> 24) / 255.0f;
	}

	// Keeps the hue a grey has none of, and the saturation black has none of
	void ToHsva(const float a_rgba[4], float a_hsva[4])
	{
		const float r = a_rgba[0], g = a_rgba[1], b = a_rgba[2];
		const float high  = std::max({ r, g, b });
		const float range = high - std::min({ r, g, b });
		if (range > 0.0f) {
			const float hue = high == r ? (g - b) / range : high == g ? (b - r) / range + 2.0f : (r - g) / range + 4.0f;
			a_hsva[0]       = (hue < 0.0f ? hue + 6.0f : hue) / 6.0f;
		}
		if (high > 0.0f)
			a_hsva[1] = range / high;
		a_hsva[2] = high;
		a_hsva[3] = a_rgba[3];
	}

	void ToRgba(const float a_hsva[4], float a_rgba[4])
	{
		const auto channel = [&](float a_offset) {
			const float k = std::fmod(a_offset + a_hsva[0] * 6.0f, 6.0f);
			return a_hsva[2] * (1.0f - a_hsva[1] * std::clamp(std::min(k, 4.0f - k), 0.0f, 1.0f));
		};
		a_rgba[0] = channel(5.0f);
		a_rgba[1] = channel(3.0f);
		a_rgba[2] = channel(1.0f);
		a_rgba[3] = a_hsva[3];
	}
}

void RaceColorPicker::InstallHooks(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance)
{
	// Once per menu instance, so the last session's state is stale
	_wasFieldOpen  = false;
	_awaitingApply = false;
	for (auto& layer : _tintLayers) {
		layer.Forget();
	}

	// Hook SetSliderColors, the only place RaceMenu copies the game's tints onto the swatches. Set on the instance, so it overrides the class method
	class SliderColorsHandler : public WrappedHandler
	{
	public:
		using WrappedHandler::WrappedHandler;

		void Call(Params& a_params) override
		{
			CallOriginal(a_params);
			if (a_params.thisPtr) {
				RaceColorPicker::GetSingleton()->OnSliderColorsSet(*a_params.thisPtr);
			}
		}
	};

	WrapMember<SliderColorsHandler>(a_movie, a_menuInstance, "SetSliderColors");

	RE::GFxValue colorField;
	if (!a_menuInstance.GetMember("colorField", &colorField) || !colorField.IsObject())
		return;

	// Swallow keys while typing in the picker, or E/Tab would accept/cancel the field
	class InputHandler : public WrappedHandler
	{
	public:
		using WrappedHandler::WrappedHandler;

		void Call(Params& a_params) override
		{
			if (FUCK::IsAnyItemActive()) {
				if (a_params.retVal) {
					*a_params.retVal = RE::GFxValue(true);
				}
				return;
			}
			CallOriginal(a_params);
		}
	};

	// Record accepted colours for the recent row
	class AcceptHandler : public WrappedHandler
	{
	public:
		using WrappedHandler::WrappedHandler;

		void Call(Params& a_params) override
		{
			RE::GFxValue colorSelector;
			RE::GFxValue color;
			RE::GFxValue alpha;
			if (a_params.thisPtr && a_params.thisPtr->GetMember("colorSelector", &colorSelector) &&
				colorSelector.Invoke("getColor", &color, nullptr, 0) && colorSelector.Invoke("getAlpha", &alpha, nullptr, 0) &&
				color.IsNumber() && alpha.IsNumber()) {
				auto             picker = RaceColorPicker::GetSingleton();
				std::scoped_lock lock(picker->_pendingLock);
				picker->_acceptedArgb = FieldArgb(color.GetNumber(), alpha.GetNumber());
			}
			RaceColorPicker::GetSingleton()->_fieldAccepted = true;
			CallOriginal(a_params);
		}
	};

	// RaceMenu's single save/load slot, replaced entirely by our swatches
	class PresetHandler : public WrappedHandler
	{
	public:
		using WrappedHandler::WrappedHandler;

		void Call(Params&) override
		{
			// Block RaceMenu's native system entirely in favour of ours
		}
	};

	WrapMember<InputHandler>(a_movie, colorField, "handleInput");
	WrapMember<AcceptHandler>(a_movie, colorField, "onAccept");
	WrapMember<PresetHandler>(a_movie, colorField, "onLoadColor");
	WrapMember<PresetHandler>(a_movie, colorField, "onSaveColor");
}

void RaceColorPicker::OnAdvanceMovie(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance)
{
	std::optional<std::uint32_t> argb;
	{
		std::scoped_lock lock(_pendingLock);
		argb = std::exchange(_pendingArgb, std::nullopt);
	}

	// A change queued after the field closed is dropped, so it can't preview over an accept/cancel
	RE::GFxValue colorField;
	bool         fieldOpen = FindOpenField(a_menuInstance, colorField);
	if (fieldOpen) {
		DisableHairAlpha(colorField);

		RE::GFxValue presetPanel;
		if (colorField.GetMember("presetPanel", &presetPanel) && presetPanel.IsObject()) {
			presetPanel.SetMember("_visible", RE::GFxValue(false));
		}
		if (argb) {
			SendColor(a_movie, colorField, *argb);
		}
	}

	ApplyWhileBusy(a_menuInstance);

	// With no field open, a change made while a part's picked goes to the part's colour
	UpdatePartColor(a_movie, a_menuInstance, fieldOpen ? std::nullopt : argb);

	UpdateGlow(a_menuInstance, fieldOpen);

	// Whatever the field left on a layer's entry (accept or cancel) becomes its colour
	if (_wasFieldOpen && !fieldOpen) {
		RememberFieldColor(a_menuInstance);
	}
	_wasFieldOpen = fieldOpen;

	if (RaceWidget::GetSingleton()->IsOnSlidersTab()) {
		for (auto& layer : _tintLayers) {
			SyncTintLayer(a_menuInstance, layer, fieldOpen);
		}
	}
}

bool RaceColorPicker::GetOpenField(RE::GFxValue& a_colorField) const
{
	auto widget = RaceWidget::GetSingleton();
	auto movie  = widget->GetCachedMenuMovie();

	RE::GFxValue menuInstance;
	return movie && widget->GetMenuInstance(movie, menuInstance) && FindOpenField(menuInstance, a_colorField);
}

std::vector<std::string> RaceColorPicker::TintTextures(double a_tintType)
{
	std::vector<std::string> textures;
	for (const auto* mask : GetMasks(static_cast<RE::TintMask::Type>(static_cast<std::uint32_t>(a_tintType)))) {
		const char* path = mask->texture ? mask->texture->textureName.c_str() : nullptr;
		textures.emplace_back(path ? path : "");
	}
	return textures;
}

void RaceColorPicker::SetPartTint(std::optional<double> a_tintType, double a_paintIndex)
{
	_partIndex = a_tintType ? a_paintIndex : -1.0;
	_partTint  = a_tintType.value_or(-1.0);
}

void RaceColorPicker::UpdatePartColor(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, std::optional<std::uint32_t> a_argb)
{
	const double tint = _partTint.load();
	if (tint < 0.0) {
		// The last colour sent while picking goes in recent, as an accepted one from the field does
		if (auto sent = std::exchange(_partSent, std::nullopt)) {
			std::scoped_lock lock(_pendingLock);
			_acceptedArgb = sent;
		}
		_partQueued.reset();
		return;
	}

	const double paint = _partIndex.load();
	RE::GFxValue entry;
	if (paint >= 0.0 ? !RacePartPicker::FindPaint(a_menuInstance, { tint, paint }, entry) : !GetColorEntry(a_menuInstance, tint, entry))
		return;

	// Sent as RaceMenu's update timer sends its field's, at its pace, the latest one waiting
	if (a_argb)
		_partQueued = a_argb;
	const double now = FUCK::GetTime();
	if (_partQueued && now - _partLastSend >= APPLY_INTERVAL) {
		const auto color = ToNumber(*_partQueued);
		if (tint != TINT_TYPE_HAIR)
			CountTint(a_movie, a_menuInstance, tint, EntryColor(entry) >> 24, *_partQueued >> 24);
		if (paint >= 0.0) {
			RE::GFxValue args[3] = { RE::GFxValue(tint), RE::GFxValue(paint), color };
			entry.SetMember("fillColor", color);
			a_menuInstance.Invoke("SendPlayerTint", nullptr, args, 3);
			if (RE::GFxValue itemList; a_menuInstance.GetMember("itemList", &itemList))
				itemList.Invoke("requestUpdate", nullptr, nullptr, 0);
		} else {
			RE::GFxValue args[2] = { entry, color };
			entry.SetMember("fillColor", color);
			a_menuInstance.Invoke("SendPlayerTintBySlider", nullptr, args, 2);

			// A slider's tint keeps it for the next texture, as with one from the field
			for (auto& layer : _tintLayers) {
				if (layer.tintType == tint) {
					layer.color = (*_partQueued >> 24) ? _partQueued : std::nullopt;
					layer.Restore(layer.color ? now + RESTORE_TIMEOUT : 0.0);
				}
			}
		}
		_partSent     = _partQueued;
		_partLastSend = now;
		_partQueued.reset();
	}

	_partArgb = EntryColor(entry);
}

void RaceColorPicker::DrawPartColor(float a_width)
{
	bool hasPending;
	{
		std::scoped_lock lock(_pendingLock);
		hasPending = _pendingArgb.has_value();
	}

	// Read back only on outside changes, so our own edits aren't rounded every frame or undone before they're sent. Hair has no alpha
	const bool          noAlpha = _partTint.load() == TINT_TYPE_HAIR;
	const std::uint32_t argb    = _partArgb.load() | (noAlpha ? 0xFF000000 : 0);
	if (!hasPending && _lastArgb != argb) {
		UnpackArgb(argb, _rgba);
		_lastArgb = argb;
	}

	if (FUCK::BeginTable("PartColourWidthLocker", 1, FUCK::TableFlags::kSizingFixedFit, ImVec2(a_width, 0.0f))) {
		FUCK::TableSetupColumn("ColourCol", FUCK::TableColumnFlags::kWidthFixed, a_width);
		FUCK::TableNextRow();
		FUCK::TableNextColumn();

		FUCK::SeparatorText("$RACE_Color"_T);

		FUCK::SetNextItemWidth(-1.0f);
		const float before[4]{ _rgba[0], _rgba[1], _rgba[2], _rgba[3] };
		if (FUCK::ColorEdit4("##RacePartColor", _rgba, noAlpha ? ImGuiColorEditFlags_NoAlpha : ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf)) {
			// An empty paint slot has no alpha, so a colour chosen for one is shown at once
			if (noAlpha || (before[3] == 0.0f && _rgba[3] == 0.0f && !std::equal(before, before + 3, _rgba)))
				_rgba[3] = 1.0f;
			QueueColor(PackArgb(_rgba));
		}

		auto& colors = RaceSettings::GetSingleton()->color;
		DrawPalette(colors.swatches, "##PartSwatches", "$RACE_ColorSwatches"_T, noAlpha);
		if (!colors.recent.Empty())
			DrawPalette(colors.recent, "##PartRecent", "$RACE_ColorRecent"_T, noAlpha);
		DrawGlow();

		FUCK::EndTable();
	}
}

void RaceColorPicker::KeepRecent(double a_color)
{
	std::scoped_lock lock(_pendingLock);
	_acceptedArgb = ToArgb(a_color);
}

void RaceColorPicker::OnAdvanceOpenMenu(RE::GFxValue& a_menu)
{
	std::optional<std::uint32_t> argb;
	std::optional<HueSat>        hueSat;
	{
		std::scoped_lock lock(_pendingLock);
		argb   = std::exchange(_pendingArgb, std::nullopt);
		hueSat = std::exchange(_pendingHueSat, std::nullopt);
	}
	const auto ask = _openAsk.exchange(OpenAsk::kNone);

	const bool open  = OpenRaceMenuCompat::IsColorOpen();
	const bool stand = open && RaceSettings::GetSingleton()->widget.replaceOpenColors;

	if (open)
		OpenRaceMenuCompat::ShowColorPicker(a_menu, !stand);

	RE::GFxValue picker;
	const bool   wasStandingIn = _standingIn;
	_standingIn                = stand && OpenRaceMenuCompat::GetColorPicker(a_menu, picker);
	if (!_standingIn) {
		_openQueued.reset();
		UpdateOpenPartColor(a_menu, open ? std::nullopt : argb);
		return;
	}

	_openNoAlpha = OpenRaceMenuCompat::GetColorTint(a_menu) == TINT_TYPE_HAIR;

	// Paced, as its own timer for a preview that comes too soon stalls while our picker's in use
	if (argb) {
		_openQueued       = argb;
		_openQueuedHueSat = hueSat;
	}
	const double now = FUCK::GetTime();
	if (_openQueued && (ask == OpenAsk::kAccept || now - _openLastSend >= APPLY_INTERVAL)) {
		OpenRaceMenuCompat::SetColor(picker, ToNumber(*_openQueued), _openQueuedHueSat);
		_openLastSend = now;
		_openQueued.reset();
	}

	if (_openQueued)
		_openArgb = *_openQueued;
	else if (const auto color = OpenRaceMenuCompat::GetColor(picker))
		_openArgb = ToArgb(*color);

	if (!wasStandingIn) {
		if (const auto own = OpenRaceMenuCompat::GetHueSat(picker))
			_openHueSat = *own;
		_openFresh = true;
	}

	if (ask != OpenAsk::kNone) {
		OpenRaceMenuCompat::CloseColorPicker(picker, ask == OpenAsk::kAccept);
		_standingIn = false;
	}
}

void RaceColorPicker::UpdateOpenPartColor(RE::GFxValue& a_menu, std::optional<std::uint32_t> a_argb)
{
	constexpr double FIRST_OVERLAY = 256.0;  // RaceMenuDefines.TINT_TYPE_BODYPAINT

	std::optional<std::uint32_t> glow;
	{
		std::scoped_lock lock(_pendingLock);
		glow = std::exchange(_pendingGlow, std::nullopt);
	}

	const auto part = OpenRaceMenuCompat::GetPartColor(a_menu);
	if (!part) {
		SetPartTint(std::nullopt);
		_glowShown = false;
		_partQueued.reset();
		_glowQueued.reset();
		if (auto sent = std::exchange(_partSent, std::nullopt)) {
			std::scoped_lock lock(_pendingLock);
			_acceptedArgb = sent;
		}
		return;
	}

	if (a_argb)
		_partQueued = a_argb;
	if (glow)
		_glowQueued = glow;
	const double now  = FUCK::GetTime();
	auto         argb = part->argb;
	if (_partQueued && now - _partLastSend >= APPLY_INTERVAL) {
		OpenRaceMenuCompat::SetPartColor(a_menu, *part, *_partQueued, false);
		argb          = *_partQueued;
		_partSent     = _partQueued;
		_partLastSend = now;
		_partQueued.reset();
	}
	if (_glowQueued && now - _glowLastSend >= APPLY_INTERVAL) {
		OpenRaceMenuCompat::SetPartColor(a_menu, *part, *_glowQueued, true);
		_glowLastSend = now;
		_glowArgb     = *_glowQueued;
		_glowQueued.reset();
	} else {
		_glowArgb = _glowQueued.value_or(part->glow);
	}

	_partArgb  = _partQueued.value_or(argb);
	_glowShown = part->type >= FIRST_OVERLAY;
	SetPartTint(part->type, part->index);
}

void RaceColorPicker::DrawOpenColor(float a_width)
{
	namespace PanelKeys = RACE::Keys::Panels;

	bool hasPending;
	{
		std::scoped_lock lock(_pendingLock);
		hasPending = _pendingArgb.has_value();
	}

	const bool          noAlpha = _openNoAlpha;
	const std::uint32_t argb    = _openArgb.load() | (noAlpha ? 0xFF000000 : 0);
	const bool          fresh   = _openFresh.exchange(false);
	if (fresh) {
		const HueSat own = _openHueSat;
		_hsva[0]         = own.hue;
		_hsva[1]         = own.sat;
	}
	if (fresh || (!hasPending && _lastArgb != argb)) {
		UnpackArgb(argb, _rgba);
		ToHsva(_rgba, _hsva);
		_lastArgb = argb;
	}

	// Taken before the field's drawn, or the Enter that ends typing would accept too
	const bool wasEditing = FUCK::IsAnyItemActive();

	if (FUCK::BeginTable("OpenColourWidthLocker", 1, FUCK::TableFlags::kSizingFixedFit, ImVec2(a_width, 0.0f))) {
		FUCK::TableSetupColumn("ColourCol", FUCK::TableColumnFlags::kWidthFixed, a_width);
		FUCK::TableNextRow();
		FUCK::TableNextColumn();

		FUCK::SeparatorText("$RACE_Color"_T);

		// Edited as HSV, so its hue can be moved on a grey too
		int flags = ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf | ImGuiColorEditFlags_InputHSV;
		if (noAlpha)
			flags |= ImGuiColorEditFlags_NoAlpha;
		const HueSat before{ _hsva[0], _hsva[1] };
		FUCK::SetNextItemWidth(-1.0f);
		if (FUCK::ColorEdit4("##RaceOpenColor", _hsva, flags)) {
			if (noAlpha)
				_hsva[3] = 1.0f;
			ToRgba(_hsva, _rgba);
			const std::uint32_t edited = PackArgb(_rgba);
			if (_lastArgb != edited || before.hue != _hsva[0] || before.sat != _hsva[1]) {
				_lastArgb = edited;
				std::scoped_lock lock(_pendingLock);
				_pendingArgb   = edited;
				_pendingHueSat = HueSat{ _hsva[0], _hsva[1] };
			}
		}
		const auto drawn = _lastArgb;

		auto& colors = RaceSettings::GetSingleton()->color;
		DrawPalette(colors.swatches, "##OpenSwatches", "$RACE_ColorSwatches"_T, noAlpha);
		if (!colors.recent.Empty())
			DrawPalette(colors.recent, "##OpenRecent", "$RACE_ColorRecent"_T, noAlpha);
		if (_lastArgb != drawn)
			ToHsva(_rgba, _hsva);

		FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(4.0f)));
		const PanelKeys::Hint hints[] = {
			{ "$RACE_PartsAccept"_T, PanelKeys::kAccept },
			{ "$RACE_PartsCancel"_T, PanelKeys::kCancel },
		};
		const auto hinted = PanelKeys::DrawHintBar(hints, a_width, FUCK::Scale(12.0f), _openHintScale);
		if (hinted.clicked == 0)
			_openAsk = OpenAsk::kAccept;
		else if (hinted.clicked == 1)
			_openAsk = OpenAsk::kCancel;

		// RB has the pad here, so the checkbox to go back to the menu's own is too
		if (FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad) {
			auto* settings = RaceSettings::GetSingleton();
			if (FUCK::Checkbox("$RACE_ReplaceOpenColors"_T, &settings->widget.replaceOpenColors, false))
				settings->Save();
		}

		FUCK::EndTable();
	}

	// With the mouse over the widget its keys don't reach the menu, so they're read here
	if (!wasEditing && !FUCK::IsAnyItemActive() && !FUCK::IsPopupOpen(nullptr, FUCK::PopupFlags::kAnyPopup) &&
		FUCK::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows)) {
		if (FUCK::IsKeyPressed(PanelKeys::kAccept.keyboardEvent, false) || FUCK::IsKeyPressed(ImGuiKey_Enter, false))
			_openAsk = OpenAsk::kAccept;
		else if (FUCK::IsKeyPressed(PanelKeys::kCancel.keyboardEvent, false) || FUCK::IsKeyPressed(ImGuiKey_Escape, false))
			_openAsk = OpenAsk::kCancel;
	}
}

bool RaceColorPicker::IsFieldOpen() const
{
	RE::GFxValue colorField;
	return GetOpenField(colorField);
}

void RaceColorPicker::SyncFromField(RE::GFxValue& a_colorSelector)
{
	RE::GFxValue color;
	RE::GFxValue alpha;
	if (!a_colorSelector.Invoke("getColor", &color, nullptr, 0) || !a_colorSelector.Invoke("getAlpha", &alpha, nullptr, 0) ||
		!color.IsNumber() || !alpha.IsNumber()) {
		return;
	}

	std::uint32_t argb = FieldArgb(color.GetNumber(), alpha.GetNumber());

	// Only resync on outside changes, so our own edits aren't rounded to 8 bits every frame
	if (_lastArgb == argb)
		return;

	UnpackArgb(argb, _rgba);
	_lastArgb = argb;
}

void RaceColorPicker::DisableHairAlpha(RE::GFxValue& a_colorField)
{
	// Hair colour has no alpha in game, but RaceMenu still shows the slider for it
	RE::GFxValue noAlpha;
	if (a_colorField.GetMember("bNoAlpha", &noAlpha) && noAlpha.IsBool() && noAlpha.GetBool())
		return;

	RE::GFxValue entry;
	RE::GFxValue tintType;
	if (!a_colorField.GetMember("entry", &entry) || !entry.IsObject() ||
		!entry.GetMember("tintType", &tintType) || !tintType.IsNumber() || tintType.GetNumber() != TINT_TYPE_HAIR) {
		return;
	}

	RE::GFxValue disable(true);
	a_colorField.Invoke("disableAlpha", nullptr, &disable, 1);
	a_colorField.Invoke("updateHexCode", nullptr, nullptr, 0);
}

void RaceColorPicker::SendColor(RE::GFxMovieView* a_movie, RE::GFxValue& a_colorField, std::uint32_t a_argb)
{
	RE::GFxValue colorSelector;
	if (!a_colorField.GetMember("colorSelector", &colorSelector) || !colorSelector.IsObject())
		return;

	RE::GFxValue args[2] = { RE::GFxValue(static_cast<double>(a_argb & 0xFFFFFF)), RE::GFxValue(static_cast<double>(a_argb >> 24)) };

	// Same as a native slider change: move the sliders, then send the preview event
	colorSelector.Invoke("setColor", nullptr, args, 2);

	// The handles wait on a timer that stalls while our picker is in use, so we move them here
	for (const char* name : { "hSlider", "sSlider", "vSlider", "aSlider" }) {
		if (RE::GFxValue slider; colorSelector.GetMember(name, &slider) && slider.IsObject())
			slider.Invoke("updateThumb", nullptr, nullptr, 0);
	}

	RE::GFxValue event;
	a_movie->CreateObject(&event);
	event.SetMember("color", args[0]);
	event.SetMember("alpha", args[1]);
	a_colorField.Invoke("onSliderChange", nullptr, &event, 1);

	_awaitingApply = true;
}

void RaceColorPicker::ApplyWhileBusy(RE::GFxValue& a_menuInstance)
{
	if (!_awaitingApply)
		return;

	RE::GFxValue pendingData;
	if (!a_menuInstance.GetMember("_pendingData", &pendingData) || !pendingData.IsObject()) {
		_awaitingApply = false;
		return;
	}

	double now = FUCK::GetTime();
	if (now - _lastApply < APPLY_INTERVAL)
		return;

	// RaceMenu's update timer stalls while our picker is in use, so we apply its pending colour here.
	// Mirrors processDataUpdate, which we can't call as it also clears the timer InitializeSliders shares
	auto member = [&](const char* a_name) {
		RE::GFxValue value;
		pendingData.GetMember(a_name, &value);
		return value;
	};

	RE::GFxValue     type     = member("type");
	std::string_view typeName = type.IsString() ? type.GetString() : "";

	if (typeName == "sliderColor") {
		RE::GFxValue args[2] = { member("slider"), member("argbColor") };
		a_menuInstance.Invoke("SendPlayerTintBySlider", nullptr, args, 2);
	} else if (typeName == "makeupColor") {
		RE::GFxValue args[3] = { member("tintType"), member("tintIndex"), member("argbColor") };
		a_menuInstance.Invoke("SendPlayerTint", nullptr, args, 3);
	} else if (typeName == "glowColor") {
		RE::GFxValue args[3] = { member("tintType"), member("tintIndex"), member("argbColor") };
		a_menuInstance.Invoke("SendPlayerGlow", nullptr, args, 3);
	} else {
		_awaitingApply = false;
		return;
	}

	RE::GFxValue cleared;
	cleared.SetNull();
	a_menuInstance.SetMember("_pendingData", cleared);

	_lastApply     = now;
	_awaitingApply = false;
}

void RaceColorPicker::OnSliderColorsSet(RE::GFxValue& a_menuInstance)
{
	// Replace RaceMenu's swatch colours with ours, as they can be stale or from a stray mask. No redraw needed, SetMakeup does one afterwards
	RE::GFxValue colorField;
	bool         fieldOpen = FindOpenField(a_menuInstance, colorField);
	double       now       = FUCK::GetTime();

	for (auto& layer : _tintLayers) {
		RE::GFxValue colorEntry;
		if (!GetColorEntry(a_menuInstance, layer.tintType, colorEntry))
			continue;

		// Untagged means a rebuilt list our state doesn't describe, so leave RaceMenu's colour
		if (!colorEntry.HasMember(layer.colorTag)) {
			layer.Forget();
			continue;
		}

		if (!fieldOpen) {
			FollowGame(layer, now);
		}
		if (layer.color) {
			colorEntry.SetMember("fillColor", ToNumber(*layer.color));
		}
	}
}

void RaceColorPicker::SyncTintLayer(RE::GFxValue& a_menuInstance, TintLayer& a_layer, bool a_fieldOpen)
{
	RE::GFxValue colorEntry;
	RE::GFxValue indexEntry;
	if (!GetColorEntry(a_menuInstance, a_layer.tintType, colorEntry) ||
		!FindSliderByID(a_menuInstance, a_layer.sliderID, indexEntry)) {
		return;
	}

	double now = FUCK::GetTime();

	auto colorSlider = TrackSlider(colorEntry, a_layer.colorTag, a_layer.lastColorPos);
	if (colorSlider == SliderState::kFresh) {
		a_layer.Forget();  // A rebuilt list belongs to a different face
	} else if (colorSlider == SliderState::kMoved) {
		a_layer.restoreUntil = 0.0;  // Preset colours are the game's to pick
	}

	if (TrackSlider(indexEntry, a_layer.indexTag, a_layer.lastIndex) == SliderState::kMoved && a_layer.color) {
		if (a_layer.lastIndex >= 0.0) {  // -1 is none
			SendLayerColor(a_menuInstance, a_layer, a_layer.lastIndex, *a_layer.color);
			a_layer.Restore(now + RESTORE_TIMEOUT);
		} else {
			a_layer.restoreUntil = 0.0;
		}
		a_layer.guardUntil = now + GUARD_WINDOW;
	}

	// A colour can land after the slider has moved past its texture, switching that one back on
	if (now < a_layer.guardUntil && now - a_layer.lastGuard >= GUARD_INTERVAL) {
		a_layer.lastGuard = now;
		ClearStrayMasks(a_menuInstance, a_layer);
	}

	// The field owns the colour while open, and RememberFieldColor takes it on close
	if (a_fieldOpen)
		return;

	FollowGame(a_layer, now);
	if (a_layer.color) {
		SetLayerColor(a_menuInstance, colorEntry, *a_layer.color);
	}
}

void RaceColorPicker::FollowGame(TintLayer& a_layer, double a_now)
{
	auto applied = GetActiveMask(a_layer.maskType, a_layer.lastIndex);

	if (a_layer.restoreUntil > 0.0) {
		bool landed = applied && a_layer.color && SameColor(*applied, *a_layer.color);
		if (!landed) {
			a_layer.matchedSince = 0.0;
		} else if (a_layer.matchedSince == 0.0) {
			a_layer.matchedSince = a_now;
		}

		// The game can apply the texture's default a few frames late, so ours has to hold a moment
		if ((!landed || a_now - a_layer.matchedSince < SETTLE_TIME) && a_now < a_layer.restoreUntil)
			return;
		a_layer.restoreUntil = 0.0;
	}

	// Keep our colour while no texture is applied, so the next one picked from the slider gets it rather than the game's default
	if (applied) {
		a_layer.color = applied;
	}
}

void RaceColorPicker::SendLayerColor(RE::GFxValue& a_menuInstance, const TintLayer& a_layer, double a_index, std::uint32_t a_argb)
{
	RE::GFxValue args[3] = { RE::GFxValue(a_layer.tintType), RE::GFxValue(a_index), ToNumber(a_argb) };
	a_menuInstance.Invoke("SendPlayerTint", nullptr, args, 3);
}

void RaceColorPicker::ClearStrayMasks(RE::GFxValue& a_menuInstance, const TintLayer& a_layer)
{
	auto masks    = GetMasks(a_layer.maskType);
	auto selected = a_layer.lastIndex >= 0.0 ? std::optional(static_cast<std::size_t>(a_layer.lastIndex)) : std::nullopt;

	std::optional<std::size_t> firstStray;
	for (std::size_t i = 0; i < masks.size(); ++i) {
		if (i != selected && masks[i]->alpha > 0.0f) {
			masks[i]->alpha = 0.0f;
			firstStray      = firstStray ? firstStray : std::optional(i);
		}
	}
	if (!firstStray)
		return;

	// Cleared masks only show once the face is rebuilt, which sending a colour does. With nothing
	// to resend, a transparent one on a stray does it harmlessly
	if (selected && a_layer.color) {
		SendLayerColor(a_menuInstance, a_layer, a_layer.lastIndex, *a_layer.color);
	} else {
		SendLayerColor(a_menuInstance, a_layer, static_cast<double>(*firstStray), a_layer.color.value_or(0) & 0x00FFFFFF);
	}
}

void RaceColorPicker::SetLayerColor(RE::GFxValue& a_menuInstance, RE::GFxValue& a_colorEntry, std::uint32_t a_argb)
{
	if (EntryColor(a_colorEntry) == a_argb)
		return;

	// No tint count bookkeeping, as RSM_AddTints recounts from the game's masks
	a_colorEntry.SetMember("fillColor", ToNumber(a_argb));

	// Redrawn now, as requestUpdate would wait a frame
	RE::GFxValue itemList;
	if (a_menuInstance.GetMember("itemList", &itemList) && itemList.IsObject()) {
		itemList.Invoke("UpdateList", nullptr, nullptr, 0);
	}
}

void RaceColorPicker::RememberFieldColor(RE::GFxValue& a_menuInstance)
{
	// Colour sliders only, as warpaint makeup entries share the tint type
	RE::GFxValue colorField;
	RE::GFxValue entry;
	RE::GFxValue entryType;
	RE::GFxValue tintType;
	if (!a_menuInstance.GetMember("colorField", &colorField) || !colorField.IsObject() ||
		!colorField.GetMember("entry", &entry) || !entry.IsObject() ||
		!entry.GetMember("type", &entryType) || !entryType.IsNumber() || entryType.GetNumber() != ENTRY_TYPE_SLIDER ||
		!entry.GetMember("tintType", &tintType) || !tintType.IsNumber()) {
		return;
	}

	for (auto& layer : _tintLayers) {
		if (layer.tintType != tintType.GetNumber())
			continue;

		// The game shows the last preview until RaceMenu's update lands
		std::uint32_t argb = EntryColor(entry);
		layer.color        = (argb >> 24) ? std::optional(argb) : std::nullopt;
		layer.Restore(layer.color && layer.lastIndex >= 0.0 ? FUCK::GetTime() + RESTORE_TIMEOUT : 0.0);
	}
}

void RaceColorPicker::CommitRecent()
{
	std::optional<std::uint32_t> argb;
	{
		std::scoped_lock lock(_pendingLock);
		argb = std::exchange(_acceptedArgb, std::nullopt);
	}
	if (!argb)
		return;

	float rgba[4];
	UnpackArgb(*argb, rgba);

	auto settings = RaceSettings::GetSingleton();
	if (settings->color.recent.Push(rgba)) {
		settings->SaveColors();
	}
}

void RaceColorPicker::QueueColor(std::uint32_t a_argb)
{
	// The gradient reports a change every frame it's held, even when the colour hasn't moved
	if (_lastArgb == a_argb)
		return;

	_lastArgb = a_argb;

	std::scoped_lock lock(_pendingLock);
	_pendingArgb = a_argb;
	_pendingHueSat.reset();
}

void RaceColorPicker::DrawPalette(FUCK::ColorPalette& a_palette, const char* a_id, const char* a_title, bool a_noAlpha, bool a_glow)
{
	FUCK::SeparatorText(a_title);

	auto swatchFlags = a_noAlpha ? FUCK::ColorEditFlags::kNoAlpha : FUCK::ColorEditFlags::kNone;
	auto result      = a_palette.Draw(a_id, a_glow ? _glowRgba : _rgba, 0.0f, swatchFlags);

	if (result.picked && a_glow) {
		QueueGlow();
	} else if (result.picked) {
		if (a_noAlpha) {
			_rgba[3] = 1.0f;
		}
		QueueColor(PackArgb(_rgba));
	}
	if (result.changed) {
		RaceSettings::GetSingleton()->SaveColors();
	}
}

void RaceColorPicker::UpdateGlow(RE::GFxValue& a_menuInstance, bool a_fieldOpen)
{
	constexpr double FIRST_OVERLAY = 256.0;  // RaceMenuDefines.TINT_TYPE_BODYPAINT

	std::optional<std::uint32_t> argb;
	{
		std::scoped_lock lock(_pendingLock);
		argb = std::exchange(_pendingGlow, std::nullopt);
	}

	const auto glowOf = [](RE::GFxValue& a_entry) {
		RE::GFxValue glow;
		return a_entry.GetMember("glowColor", &glow) && glow.IsNumber() ? ToArgb(glow.GetNumber()) : 0xFF000000;
	};
	const auto send = [&](RacePartPicker::PaintSlot a_slot, RE::GFxValue& a_entry, std::uint32_t a_glow) {
		RE::GFxValue args[3] = { RE::GFxValue(a_slot.tintType), RE::GFxValue(a_slot.tintIndex), ToNumber(a_glow) };
		a_entry.SetMember("glowColor", args[2]);
		a_menuInstance.Invoke("SendPlayerGlow", nullptr, args, 3);
	};

	// The overlay whose colour's shown. RaceMenu's field does the glow itself once it's switched over to it
	std::optional<RacePartPicker::PaintSlot> slot;
	RE::GFxValue                             field, entry, mode;
	if (a_fieldOpen) {
		if (a_menuInstance.GetMember("colorField", &field) && field.GetMember("mode", &mode) && mode.IsString() && std::string_view(mode.GetString()) == "tint" &&
			field.GetMember("entry", &entry))
			slot = RacePartPicker::GetPaintSlot(entry);
	} else if (const double paint = _partIndex.load(); paint >= 0.0 && _partTint.load() >= 0.0) {
		slot = RacePartPicker::PaintSlot{ _partTint.load(), paint };
	}
	if (slot && (slot->tintType < FIRST_OVERLAY || !RacePartPicker::FindPaint(a_menuInstance, *slot, entry)))
		slot.reset();

	// One the field's cancel should undo, as its own colour's undone
	if (a_fieldOpen && !_wasFieldOpen) {
		_fieldAccepted = false;
		_glowField     = slot;
		_glowBefore    = slot ? glowOf(entry) : 0;
	} else if (a_fieldOpen && !slot) {
		_glowField.reset();
	} else if (!a_fieldOpen) {
		RE::GFxValue changed;
		if (const auto was = std::exchange(_glowField, std::nullopt); was && !_fieldAccepted && RacePartPicker::FindPaint(a_menuInstance, *was, changed) && glowOf(changed) != _glowBefore)
			send(*was, changed, _glowBefore);
	}

	_glowShown = slot.has_value();
	if (!slot) {
		_glowQueued.reset();
		return;
	}

	if (argb)
		_glowQueued = argb;
	const double now = FUCK::GetTime();
	if (_glowQueued && now - _glowLastSend >= APPLY_INTERVAL) {
		send(*slot, entry, *_glowQueued);
		_glowLastSend = now;
		_glowQueued.reset();
	}
	_glowArgb = _glowQueued.value_or(glowOf(entry));
}

void RaceColorPicker::QueueGlow()
{
	const auto argb = PackArgb(_glowRgba);
	if (_glowLast == argb)
		return;
	_glowLast = argb;

	std::scoped_lock lock(_pendingLock);
	_pendingGlow = argb;
}

void RaceColorPicker::DrawGlow()
{
	if (!_glowShown)
		return;

	bool hasPending;
	{
		std::scoped_lock lock(_pendingLock);
		hasPending = _pendingGlow.has_value();
	}
	if (const auto argb = _glowArgb.load(); !hasPending && _glowLast != argb) {
		UnpackArgb(argb, _glowRgba);
		_glowLast = argb;
	}

	FUCK::SeparatorText("$RACE_Glow"_T);
	FUCK::SetNextItemWidth(-1.0f);
	if (FUCK::ColorEdit4("##RaceGlow", _glowRgba, ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf))
		QueueGlow();
	DrawPalette(RaceSettings::GetSingleton()->color.swatches, "##GlowSwatches", "$RACE_GlowSwatches"_T, false, true);
}

void RaceColorPicker::Draw(float a_width)
{
	RE::GFxValue colorField;
	RE::GFxValue colorSelector;
	if (!GetOpenField(colorField) || !colorField.GetMember("colorSelector", &colorSelector) || !colorSelector.IsObject())
		return;

	bool hasPending;
	{
		std::scoped_lock lock(_pendingLock);
		hasPending = _pendingArgb.has_value();
	}

	// Reading back before our last edit is sent would undo it
	if (!hasPending) {
		SyncFromField(colorSelector);
	}

	RE::GFxValue noAlphaValue;
	bool         noAlpha = colorField.GetMember("bNoAlpha", &noAlphaValue) && noAlphaValue.IsBool() && noAlphaValue.GetBool();

	int flags = ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf;
	if (noAlpha) {
		flags |= ImGuiColorEditFlags_NoAlpha;
	}

	if (FUCK::BeginTable("ColourWidthLocker", 1, FUCK::TableFlags::kSizingFixedFit, ImVec2(a_width, 0.0f))) {
		FUCK::TableSetupColumn("ColourCol", FUCK::TableColumnFlags::kWidthFixed, a_width);
		FUCK::TableNextRow();
		FUCK::TableNextColumn();

		FUCK::SeparatorText("$RACE_Color"_T);

		FUCK::SetNextItemWidth(-1.0f);
		if (FUCK::ColorEdit4("##RaceMenuColor", _rgba, flags)) {
			QueueColor(PackArgb(_rgba));
		}

		auto& colors = RaceSettings::GetSingleton()->color;

		DrawPalette(colors.swatches, "##Swatches", "$RACE_ColorSwatches"_T, noAlpha);

		if (!colors.recent.Empty()) {
			DrawPalette(colors.recent, "##Recent", "$RACE_ColorRecent"_T, noAlpha);
		}
		DrawGlow();

		FUCK::EndTable();
	}
}
