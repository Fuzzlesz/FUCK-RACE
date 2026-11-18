#include "FUCK_Register.h"

#include "RACE-Camera.h"
#include "RACE-Compat.h"
#include "RACE-Settings.h"
#include "RACE-Widget.h"

void RaceWidget::SaveSettings()
{
	RaceSettings::GetSingleton()->Save();
}

void RaceWidget::CloseSettings()
{
	_showSettings      = false;
	_showLightSettings = false;
}

void RaceWidget::DrawSettingsPanel(bool a_includeCamera)
{
	auto& prefs = RaceSettings::GetSingleton()->widget;

	// Pad the top of the Fitting Room panel, the only one drawn without camera settings
	if (!a_includeCamera) {
		FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(5.0f)));
	}

	if (a_includeCamera) {
		FUCK::SeparatorText("$RACE_Settings"_T);
	} else {
		FUCK::Separator();
	}

	float       panelScale   = 0.9f;
	float       clusterScale = GetClusterScale() * panelScale;
	const float panelWidth   = FUCK::GetContentRegionAvail().x;

	FUCK::PushScale(clusterScale);
	FUCK::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(FUCK::Scale(2.0f), FUCK::Scale(4.0f) * panelScale));

	// The column and its padding no wider than the panel, as the combos stretch to the column's edge and the window would cut
	// off their outline past it
	const float cellPad       = FUCK::GetStyleVarVec(ImGuiStyleVar_CellPadding).x;
	const float settingsWidth = std::max(1.0f, std::min(FUCK::Scale(440.0f * clusterScale), panelWidth - cellPad * 2.0f));

	// RB is held to keep gamepad focus on the widget, so stop it also acting as ImGui's
	// x10 "tweak fast" modifier, which would make every d-pad press skip ten steps
	FUCK::PushGamepadTweakFastDisabled();

	if (FUCK::BeginTable("SettingsWidthLocker", 1, FUCK::TableFlags::kSizingFixedFit, ImVec2(settingsWidth + cellPad * 2.0f, 0.0f))) {
		// Unclipped, as a combo's black outline is drawn outside its frame and the cell would cut it off
		FUCK::TableSetupColumn("SettingsCol", FUCK::TableColumnFlags::kWidthFixed | FUCK::TableColumnFlags::kNoClip, settingsWidth);
		FUCK::TableNextRow();
		FUCK::TableNextColumn();

		FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(2.0f)));

		bool changed = false;

		changed |= DrawGeneralSettings();

		// The camera settings, under Show Advanced, as most never change them
		if (a_includeCamera) {
			changed |= FUCK::Checkbox("$RACE_ShowAdvanced"_T, &prefs.showAdvanced, true, true);
			if (prefs.showAdvanced) {
				changed |= DrawCameraSettings();
			}
			FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(4.0f)));
		}

		// Consume the flag even when the camera tabs aren't drawn, so it can't go stale
		_settingsJustOpened = false;

		if (changed) {
			SaveSettings();
		}

		FUCK::EndTable();
	}

	FUCK::PopGamepadTweakFastDisabled();

	FUCK::PopStyleVar(1);
	FUCK::PopScale();
}

bool RaceWidget::DrawCameraSettings()
{
	auto& prefs   = RaceSettings::GetSingleton()->widget;
	bool  changed = false;

	// FUCK saves its own camera settings, so only our own changes are reported. Its toggles, then Show FOV, then its speeds
	FUCK::DrawCameraSettings(FUCK::CameraSettingsFlags::kNone);

	changed |= FUCK::Checkbox("$RACE_ShowFov"_T, &prefs.showFov, true, true);

	auto flags = FUCK::CameraSettingsFlags::kSpeeds | FUCK::CameraSettingsFlags::kNoToggles;
	if (_settingsJustOpened) {
		flags = flags | FUCK::CameraSettingsFlags::kSelectDeviceTab;
	}
	FUCK::DrawCameraSettings(flags);

	return changed;
}

bool RaceWidget::DrawGeneralSettings()
{
	auto& prefs   = RaceSettings::GetSingleton()->widget;
	bool  changed = false;

	changed |= FUCK::Checkbox("$RACE_HideIdles"_T, &prefs.hideIdles, true, true);
	changed |= FUCK::Checkbox("$RACE_StartFrozen"_T, &prefs.startFrozen, true, true);

	if (FittingRoomCompat::IsPresent()) {
		changed |= FUCK::Checkbox("$RACE_ShowInFittingRoom"_T, &prefs.showInFittingRoom, true, true);
	}

	if (SKEE64Compat::IsPresent()) {
		changed |= FUCK::Checkbox("$RACE_ReplacePresets"_T, &prefs.replacePresets, true, true);
		if (prefs.replacePresets) {
			const char* modes[] = { "$RACE_PortraitsAsk"_T, "$RACE_PortraitsAuto"_T, "$RACE_PortraitsNever"_T };
			changed |= FUCK::Combo("$RACE_PortraitMode"_T, &prefs.portraitMode, modes, IM_ARRAYSIZE(modes));
		}
	}

	FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(4.0f)));

	return changed;
}
