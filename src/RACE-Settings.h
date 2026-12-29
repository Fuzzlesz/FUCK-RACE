#pragma once

#include "API/FUCK_ColorPalette.h"

struct WidgetSettings
{
	bool startFrozen         = false;
	bool hideIdles           = false;
	bool disableMirror       = false;
	bool hideRaceStats       = false;
	bool showInFittingRoom   = true;
	bool showAdvanced        = false;
	bool showFov             = false;

	// The presets browser, in place of RaceMenu's own panel
	bool  replacePresets     = true;
	bool  replaceOpenPresets = false;  // and in place of the replacement menu's (OpenRaceMenuCompat)
	bool  replaceOpenColors  = false;  // our color picker and swatches in place of the replacement menu's
	bool  replaceOpenParts   = false;  // and our part picker
	bool  replaceParts       = true;   // our part picker in place of RaceMenu's own, in versions with one
	bool  pairPresetHead     = true;
	bool  matchRaceSex       = true;   // switch to the preset's race and sex before loading it, where that's safe
};

struct ColorSettings
{
	ColorSettings()
	{
		recent.acceptDrops   = false;
		swatches.showAddSlot = true;
	}

	FUCK::ColorPalette recent{ 8, FUCK::ColorPalette::Mode::kRecent };
	FUCK::ColorPalette swatches{ 16, FUCK::ColorPalette::Mode::kFixed };
};

class RaceSettings : public REX::Singleton<RaceSettings>
{
public:
	void Load();
	void Save() const;
	void SaveColors() const;

	WidgetSettings widget;
	ColorSettings  color;
};
