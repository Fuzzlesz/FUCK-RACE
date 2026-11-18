#pragma once

#include "API/FUCK_ColorPalette.h"

struct WidgetSettings
{
	bool startFrozen       = false;
	bool hideIdles         = false;
	bool disableMirror     = false;
	bool hideRaceStats     = false;
	bool showInFittingRoom = true;
	bool showAdvanced      = false;
	bool showFov           = false;

	// The presets browser, in place of RaceMenu's own panel
	bool  replacePresets = true;
	int   portraitMode   = 0;     // missing portraits: 0 offers to make them, 1 makes them on opening, 2 leaves them
	bool  matchRaceSex   = true;  // switch to the preset's race and sex before loading it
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
