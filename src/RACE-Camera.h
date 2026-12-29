#pragma once

#include "API/FUCK_Camera.h"

// RaceMenu's side of FUCK's camera: its camera tab and rate, Quick Zoom framing and input locks
class RaceCamera :
	public REX::Singleton<RaceCamera>,
	public FUCK::ICameraClient
{
public:
	// Around RaceMenu's movie update, which moves its camera
	void Revert();
	void Update(float a_interval);
	void RestoreComposedViewAfterNativeUpdate(RE::NiNode* a_root);

	void EndSession();
	void ResetOffsets();
	bool ToggleQuickZoom();  // false when it can't, e.g. on the Presets tab

	bool IsCameraModified() { return FUCK::IsCameraModified(this); }

	float GetCameraRate() const { return _cameraRate; }
	bool  GetCurrentFov(float& a_horizontal, float& a_vertical) const { return FUCK::GetCameraFov(a_horizontal, a_vertical); }

	// Where RaceMenu's slider list ends on screen, as last seen there, for framing and the presets panel's width
	float GetSliderPanelEdge() const;
	void  MeasureSliderPanelEdge();

	// The head framed while the Presets window is open, put back as it was when it closes
	void SetFaceFraming(bool a_on);

	// The framing kept still through a preset's load, then moved once onto the new head, as the head's rebuilt in stages
	void HoldFraming(bool a_held);

	// RaceMenu's own view kept from before the inventory opens. It's put back once we have the camera again, eased to from what was shown
	// as the inventory closed (KeepShownView), which HoldShownView() keeps up in the meantime
	void KeepNativeView();
	void ShowKeptView() const { ShowView(_keptView); }
	void KeepShownView();
	void HoldShownView() const { ShowView(_returnFrom); }
	void ReturnToKeptView();

private:
	// ICameraClient
	void OnCameraUpdate(FUCK::CameraControlState& a_state, float a_interval) override;
	bool IsCameraScrollBlocked() override { return _wireframeLock.load(); }
	void OnCameraTakenOver() override { _isTakenOver = true; }

	void BeginSessionIfNeeded();
	void RestoreNativeView();
	void ApplyRaceMenuCamera();
	bool WideScreenPos(const RE::NiNode& a_root, const RE::NiPoint3& a_raceMenuPos, RE::NiPoint3& a_out);
	void ApplyFaceFraming();
	void SyncQuickZoomButton();
	bool GetFramingRect(FUCK::CameraScreenRect& a_out) const;

	bool IsMouseOverWireframe() const;
	void UpdateWireframeLock();
	void SyncCameraTab();
	void DriveCameraTab();
	void SetCameraTabRate(float a_rate);

	static constexpr float TAB_VIEW_SECONDS = 0.24f;

	float _cameraRate      = 5.0f;
	bool  _wasRateUp       = false;
	bool  _wasRateDown     = false;
	std::atomic<bool> _wireframeLock{ false };
	bool _wireframeDragging = false;
	bool _wireframeReleased = false;
	bool  _panelLock       = false;  // over the Presets panel or the part picker, or a menu of theirs, and through a press begun there
	bool  _isTakenOver     = false;  // another plugin took the camera, so don't take it back until RaceMenu reopens
	bool  _wasFramed       = false;

	struct MenuView
	{
		RE::NiPoint3 position;
		RE::NiMatrix3 rotation;
	};

	// Restore the native transform before the next movie update
	MenuView _nativeCameraView;
	MenuView _shownCameraView;
	bool     _cameraCorrected = false;
	void ShowView(const std::optional<MenuView>& a_view) const;
	void EaseFov(float a_change);

	std::optional<MenuView> _keptView;
	std::optional<MenuView> _returnFrom;
	std::optional<float>    _returnWidth;  // and how wide the view was then, against ours
	float                   _keptFov     = 0.0f;
	float                   _keptWidth   = 0.0f;  // and how wide that was on screen
	float                   _fovEase     = 0.0f;  // what EaseFov() has on the game's FOV
	bool                    _restoreKept = false;

	// RaceSexCamera can write after the movie and the framework have settled on a view
	std::optional<MenuView> _composedView;
	std::optional<MenuView> _tabViewFrom;
	std::optional<MenuView> _tabViewUnblended;

	float _tabViewElapsed = 0.0f;
	float _tabViewSeconds = TAB_VIEW_SECONDS;
	
	std::optional<RE::NiPoint3>  _lateNativePosition;
	std::optional<RE::NiMatrix3> _lateNativeRotation;

	struct SliderView
	{
		MenuView view;
		std::optional<float> headHeight;
		const RE::BSFaceGenNiNode* face;  // identity only, to tell the old model from its replacement
	};

	// A sex change keeps the old view, with a one-time height correction after the new head is ready
	const RE::TESRace* _cameraRace = nullptr;
	bool _cameraFemale             = false;
	bool _sliderOriginFemale       = false;

	std::optional<SliderView> _lastSliderView;
	std::optional<SliderView> _sliderOrigin;
	std::optional<MenuView>   _sexSliderCameraView;
	struct RaceViewHandoff
	{
		MenuView from;
		MenuView previousNative;
		MenuView lastNative;

		std::chrono::steady_clock::time_point                startedAt;
		std::chrono::steady_clock::time_point                stillAt;
		std::optional<std::chrono::steady_clock::time_point> easeAt;
	};
	std::optional<RaceViewHandoff> _raceViewHandoff;
	std::optional<MenuView>        _lastNativeSliderView;

	std::chrono::steady_clock::time_point _sliderSexChangedAt;
	std::chrono::steady_clock::time_point _sliderHeadStillAt;
	std::optional<float>                  _sliderHeadHeight;

	// Wider than 16:9: reuse the correction while the base camera stays put
	MenuView _wideCachedBase;
	RE::NiPoint3 _wideCachedPos;
	bool         _wideCached = false;
	RE::NiPoint3 _wideStep;             // the last good step back from RaceMenu's camera
	bool         _wideHasStep = false;

	bool _faceWanted    = false;
	bool _faceFramed    = false;
	bool _framingEyes   = false;
	bool _faceWasFramed = false;  // body framing as it was before the head was
	bool _framingHeld   = false;

	mutable float _sliderEdge = 0.0f;
	mutable bool  _warnedEdge = false;
};
