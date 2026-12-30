#pragma once

#include "RACE-OpenRaceMenu.h"
#include "RACE-PartPicker.h"

namespace FUCK
{
	class ColorPalette;
}

class RaceColorPicker : public REX::Singleton<RaceColorPicker>
{
public:
	void InstallHooks(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance);
	void OnAdvanceMovie(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance);

	void CommitRecent();

	bool IsFieldOpen() const;
	void Draw(float a_width);

	// The textures of the player's face tints of a type, in the order their slider steps through
	static std::vector<std::string> TintTextures(double a_tintType);

	// While a part's picked, in RaceMenu's own parts panel or ours, the colour that tints it, set each movie update: hair's for hair,
	// beards, and brows, or the slot's own for a paint, by its index. The widget shows it in place of the field's, sent straight to RaceMenu as no field is open
	void SetPartTint(std::optional<double> a_tintType, double a_paintIndex = -1.0);
	bool HasPartColor() const { return _partTint.load() >= 0.0; }
	void DrawPartColor(float a_width);

	// The replacement menu's picker (OpenRaceMenuCompat). It stays open but hidden while ours stands in, so its own preview, accept,
	// and cancel still do the work
	void OnAdvanceOpenMenu(RE::GFxValue& a_menu);
	void Answer(bool a_accept) { _openAsk = a_accept ? OpenAsk::kAccept : OpenAsk::kCancel; }
	void KeepRecent(double a_color);  // one accepted there, whichever picker it came from
	bool IsStandingIn() const { return _standingIn; }
	void DrawOpenColor(float a_width);

private:
	bool GetOpenField(RE::GFxValue& a_colorField) const;
	void SyncFromField(RE::GFxValue& a_colorSelector);
	void DisableHairAlpha(RE::GFxValue& a_colorField);
	void SendColor(RE::GFxMovieView* a_movie, RE::GFxValue& a_colorField, std::uint32_t a_argb);
	void ApplyWhileBusy(RE::GFxValue& a_menuInstance);

	void QueueColor(std::uint32_t a_argb);
	void UpdateOpenPartColor(RE::GFxValue& a_menu, std::optional<std::uint32_t> a_argb);  // the replacement menu's
	void UpdatePartColor(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, std::optional<std::uint32_t> a_argb);
	void DrawPalette(FUCK::ColorPalette& a_palette, const char* a_id, const char* a_title, bool a_noAlpha, bool a_glow = false);

	// An overlay's glow, under its colour, while its texture's picked or RaceMenu's field has its colour
	void UpdateGlow(RE::GFxValue& a_menuInstance, bool a_fieldOpen);
	void QueueGlow();
	void DrawGlow();

	using HueSat = OpenRaceMenuCompat::HueSat;

	float                        _rgba[4]{ 1.0f, 1.0f, 1.0f, 1.0f };
	std::optional<std::uint32_t> _lastArgb;

	std::mutex                   _pendingLock;
	std::optional<std::uint32_t> _pendingArgb;
	std::optional<HueSat>        _pendingHueSat;  // sent with it, as black, white and greys don't hold theirs
	std::optional<std::uint32_t> _acceptedArgb;

	bool   _awaitingApply = false;
	double _lastApply     = 0.0;

	std::atomic<double>          _partTint{ -1.0 };   // the part colour's tint type, or none
	std::atomic<double>          _partIndex{ -1.0 };  // the paint's slot, or none for a slider's tint
	std::atomic<std::uint32_t>   _partArgb{ 0 };      // as RaceMenu has it, for drawing
	std::optional<std::uint32_t> _partQueued;         // waiting out the pace RaceMenu sends at
	std::optional<std::uint32_t> _partSent;           // the last sent, kept in recent as the picker closes
	double                       _partLastSend = 0.0;

	std::atomic<bool>                        _glowShown{ false };
	std::atomic<std::uint32_t>               _glowArgb{ 0 };          // as RaceMenu has it, for drawing
	float                                    _glowRgba[4]{ 0.0f, 0.0f, 0.0f, 1.0f };
	std::optional<std::uint32_t>             _glowLast;
	std::optional<std::uint32_t>             _pendingGlow;            // under _pendingLock
	std::optional<std::uint32_t>             _glowQueued;
	double                                   _glowLastSend = 0.0;
	std::optional<RacePartPicker::PaintSlot> _glowField;              // the overlay RaceMenu's field is open for
	std::uint32_t                            _glowBefore = 0;         // to go back to, should it be cancelled
	std::atomic<bool>                        _fieldAccepted{ false };

	enum class OpenAsk
	{
		kNone,
		kAccept,
		kCancel
	};

	std::atomic<bool>            _standingIn{ false };
	std::atomic<std::uint32_t>   _openArgb{ 0 };
	std::atomic<bool>            _openNoAlpha{ false };
	std::atomic<OpenAsk>         _openAsk{ OpenAsk::kNone };
	std::optional<std::uint32_t> _openQueued;
	std::optional<HueSat>        _openQueuedHueSat;
	std::atomic<HueSat>          _openHueSat{};          // the menu's own, for drawing
	std::atomic<bool>            _openFresh{ false };    // just opened, so ours starts from its hue
	float                        _hsva[4]{ 0.0f, 0.0f, 1.0f, 1.0f };
	double                       _openLastSend  = 0.0;
	float                        _openHintScale = 1.0f;

	// A tint chosen by one slider and coloured by another. Changing texture applies the game's
	// default colour, so we resend ours and keep the swatch on it
	struct TintLayer
	{
		double             tintType;
		double             sliderID;
		RE::TintMask::Type maskType;
		const char*        indexTag;
		const char*        colorTag;

		double                       lastIndex    = 0.0;
		double                       lastColorPos = 0.0;
		std::optional<std::uint32_t> color;
		double                       restoreUntil = 0.0;  // Set while our colour is on its way, as the game's mask is stale until it lands
		double                       matchedSince = 0.0;
		double                       guardUntil   = 0.0;
		double                       lastGuard    = 0.0;

		void Restore(double a_until)
		{
			restoreUntil = a_until;
			matchedSince = 0.0;
		}
		void Forget()
		{
			color.reset();
			restoreUntil = 0.0;
			guardUntil   = 0.0;
		}
	};

	void OnSliderColorsSet(RE::GFxValue& a_menuInstance);
	void SyncTintLayer(RE::GFxValue& a_menuInstance, TintLayer& a_layer, bool a_fieldOpen);
	void FollowGame(TintLayer& a_layer, double a_now);
	void SendLayerColor(RE::GFxValue& a_menuInstance, const TintLayer& a_layer, double a_index, std::uint32_t a_argb);
	void ClearStrayMasks(RE::GFxValue& a_menuInstance, const TintLayer& a_layer);
	void SetLayerColor(RE::GFxValue& a_menuInstance, RE::GFxValue& a_colorEntry, std::uint32_t a_argb);
	void RememberFieldColor(RE::GFxValue& a_menuInstance);

	// RaceMenuDefines TINT_TYPE_WARPAINT / STATIC_SLIDER_WARPAINT, TINT_TYPE_DIRT / STATIC_SLIDER_DIRT
	std::array<TintLayer, 2> _tintLayers{ {
		{ 7.0, 7.0, RE::TintMask::Type::kWarPaint, "FUCK_seenWarpaint", "FUCK_seenWarpaintColor" },
		{ 14.0, 4.0, RE::TintMask::Type::kDirt, "FUCK_seenDirt", "FUCK_seenDirtColor" },
	} };
	bool                     _wasFieldOpen = false;
};
