#include "RACE-Camera.h"
#include "RACE-Compat.h"
#include "RACE-Inputs.h"
#include "RACE-Widget.h"

namespace Keys = RACE::Keys;

namespace
{
	constexpr float RIGHT_INSET         = 334.0f;  // from the screen's right edge at 1080p, quickzoom framing.
	constexpr float WIDE_MAX_DEPTH      = 400.0f;  // farther than RaceMenu ever puts its camera from the head, so a head past it is mid-rebuild
	constexpr float FACE_SIZE           = 30.0f;   // the height framed round the head on the Presets tab, in game units

	constexpr float GP_DPAD_MULT        =  0.5f;

	constexpr float DEFAULT_CAMERA_RATE =  5.0f;
	constexpr float MIN_CAMERA_RATE     =  1.0f;
	constexpr float MAX_CAMERA_RATE     = 10.0f;

	float InputAxis(std::uint32_t a_positive, std::uint32_t a_negative)
	{
		return (FUCK::IsInputDown(a_positive) ? 1.0f : 0.0f) - (FUCK::IsInputDown(a_negative) ? 1.0f : 0.0f);
	}

	bool GetMenuMember(const char* a_name, RE::GFxValue& a_out)
	{
		auto widget = RaceWidget::GetSingleton();
		auto movie  = widget->GetCachedMenuMovie();

		RE::GFxValue menuInstance;
		return movie && widget->GetMenuInstance(movie, menuInstance) && menuInstance.GetMember(a_name, &a_out);
	}

	bool GetCameraEditor(RE::GFxValue& a_out) { return GetMenuMember("cameraEditor", a_out); }

	// RaceMenu works out its camera distance from the screen's width, so wider than 16:9 it sits too close, and at 32:9 inside the head.
	// Skyrim keeps the vertical FOV whatever the width, so the 16:9 distance gives the 16:9 framing. Thank you theosw, from Ultrawide Chargen Camera Fix
	float WideScreenScale()
	{
		float horizontal = 0.0f, vertical = 0.0f;
		if (!FUCK::GetCameraFov(horizontal, vertical) || vertical <= 0.0f)
			return 1.0f;

		const float aspect = std::tan(RE::deg_to_rad(horizontal) * 0.5f) / std::tan(RE::deg_to_rad(vertical) * 0.5f);
		return std::max(aspect / (16.0f / 9.0f), 1.0f);
	}

	bool NearlyEqual(const RE::NiPoint3& a_lhs, const RE::NiPoint3& a_rhs)
	{
		return std::abs(a_lhs.x - a_rhs.x) < 0.01f && std::abs(a_lhs.y - a_rhs.y) < 0.01f && std::abs(a_lhs.z - a_rhs.z) < 0.01f;
	}

	// Where RaceMenu's slider list ends on screen, or nothing while it's slid away or a theme leaves it unreadable
	std::optional<float> ReadSliderPanelEdge()
	{
		auto         movie = RaceWidget::GetSingleton()->GetCachedMenuMovie();
		RE::GFxValue itemList, root, bounds, xMax;

		// The slider list itself, as racePanel's bounds also include the hidden category tabs and come out far too wide
		if (movie && GetMenuMember("itemList", itemList) && itemList.IsDisplayObject() && movie->GetVariable(&root, "_root")) {
			itemList.Invoke("getBounds", &bounds, &root, 1);
			if (bounds.IsObject() && bounds.GetMember("xMax", &xMax) && xMax.IsNumber()) {
				const float edge = FUCK::TranslateScaleformToScreen(static_cast<float>(xMax.GetNumber()), 0.0f).x;

				// Ignore anything past mid-screen, as a theme has laid it out unexpectedly, and anything off it, as the list slides away
				if (edge > 0.0f && edge < FUCK::GetDisplaySize().x * 0.5f)
					return edge;
			}
		}
		return std::nullopt;
	}
}

float RaceCamera::GetSliderPanelEdge() const
{
	constexpr float DEFAULT_EDGE = 439.0f;  // slider list's right edge in default RaceMenu, in stage units

	// Kept from the Sliders tab, as the other tabs slide the list away and a reading mid-slide comes up short
	if (RaceWidget::GetSingleton()->IsOnSlidersTab()) {
		if (const auto edge = ReadSliderPanelEdge())
			_sliderEdge = std::max(_sliderEdge, *edge);
	}
	if (_sliderEdge > 0.0f)
		return _sliderEdge;

	// Translate the width rather than the position, as the panel stays on the screen's left edge while stage x 0 moves inward on ultrawide
	if (!_warnedEdge) {
		_warnedEdge = true;
		logger::warn("RaceMenu's slider list edge couldn't be read, so the default layout's is used");
	}
	return FUCK::TranslateScaleformToScreen(DEFAULT_EDGE, 0.0f).x - FUCK::TranslateScaleformToScreen(0.0f, 0.0f).x;
}

void RaceCamera::MeasureSliderPanelEdge()
{
	if (const auto edge = ReadSliderPanelEdge())
		_sliderEdge = std::max(_sliderEdge, *edge);
}

bool RaceCamera::IsMouseOverWireframe() const
{
	auto widget = RaceWidget::GetSingleton();
	if (!widget->IsVisible() || !widget->IsOnSculptTab()) {
		return false;
	}

	auto movie = widget->GetCachedMenuMovie();
	if (!movie) {
		return false;
	}

	RE::GFxValue menuInstance;
	if (!widget->GetMenuInstance(movie, menuInstance)) {
		return false;
	}

	RE::GFxValue vertexEditor;
	if (menuInstance.GetMember("vertexEditor", &vertexEditor) && vertexEditor.IsObject()) {
		RE::GFxValue wireframeDisplay;
		if (vertexEditor.GetMember("wireframeDisplay", &wireframeDisplay) && wireframeDisplay.IsObject()) {
			RE::GFxValue isVisible;
			if (wireframeDisplay.GetMember("_visible", &isVisible) && isVisible.GetBool()) {
				RE::GFxValue root;
				if (movie->GetVariable(&root, "_root")) {
					RE::GFxValue x, y;
					root.GetMember("_xmouse", &x);
					root.GetMember("_ymouse", &y);
					RE::GFxValue args[3] = { x, y, RE::GFxValue(true) };
					RE::GFxValue hit;
					wireframeDisplay.Invoke("hitTest", &hit, args, 3);
					if (hit.IsBool() && hit.GetBool()) {
						return true;
					}
				}
			}
		}
	}
	return false;
}

void RaceCamera::BeginSessionIfNeeded()
{
	// Paused while another plugin has the camera, e.g. Photo Mode, and FUCK resumes it
	if (_isTakenOver || FUCK::IsCameraSessionActive(this) || FUCK::IsCameraSessionPaused(this))
		return;

	FUCK::CameraSessionOptions opts;
	opts.client  = this;
	opts.flags   = FUCK::CameraSessionFlags::kPresetHotkeys | FUCK::CameraSessionFlags::kResumable;
	FUCK::BeginCameraSession(opts);
}

bool RaceCamera::GetFramingRect(FUCK::CameraScreenRect& a_out) const
{
	// Use a fixed bottom rather than RaceMenu's bottom bar, as UI themes may remove it
	constexpr float FRAME_BOTTOM = -0.8f;  // -1 is the screen bottom, 1 the top

	ImVec2 display = FUCK::GetDisplaySize();
	if (display.x <= 0.0f)
		return false;

	// Centre between the slider list and a fixed right inset
	float left = 0.0f, right = display.x;
	if (!RaceWidget::GetSingleton()->IsUIHidden()) {
		left  = GetSliderPanelEdge();
		right = std::max(display.x - FUCK::Scale(RIGHT_INSET), left + 1.0f);
	}

	a_out.centreX    = (left + right) / display.x - 1.0f;
	a_out.centreY    = (1.0f + FRAME_BOTTOM) * 0.5f;
	a_out.halfHeight = (1.0f - FRAME_BOTTOM) * 0.5f;
	return true;
}

void RaceCamera::Revert()
{
	// The camera's held where it is behind the system menu, as Update stops applying it, so it doesn't drop back to RaceMenu's view
	if (RaceWidget::GetSingleton()->IsJournalOpen())
		return;

	BeginSessionIfNeeded();
	FUCK::RevertCamera(this);

	// RaceMenu's own camera back too, so RaceMenu and FUCK both work from where RaceMenu put it
	auto root = RE::PlayerCamera::GetSingleton()->cameraRoot.get();
	if (root && _wideShown && NearlyEqual(root->local.translate, _wideShownPos)) {
		root->local.translate = _wideRaceMenuPos;
		RE::NiUpdateData ctx;
		root->Update(ctx);
	}
	_wideShown = false;
}

namespace
{
	RE::NiAVObject* PlayerHead()
	{
		auto model = RE::PlayerCharacter::GetSingleton()->Get3D(false);
		return model ? model->GetObjectByName("NPC Head [Head]") : nullptr;
	}
}

void RaceCamera::ApplyWideScreen()
{
	auto root = RE::PlayerCamera::GetSingleton()->cameraRoot.get();
	if (!root)
		return;

	const RE::NiPoint3 raceMenuPos = root->local.translate;

	RE::NiPoint3 shown;
	if (!WideScreenPos(*root, raceMenuPos, shown))
		return;

	root->local.translate = shown;
	RE::NiUpdateData ctx;
	root->Update(ctx);

	_wideRaceMenuPos = raceMenuPos;
	_wideShownPos    = shown;
	_wideShown       = true;
}

bool RaceCamera::WideScreenPos(const RE::NiNode& a_root, const RE::NiPoint3& a_raceMenuPos, RE::NiPoint3& a_out)
{
	const float scale = WideScreenScale();
	if (scale < 1.01f)
		return false;

	// Worked out again only when RaceMenu moves its camera, so the head's idle sway can't wiggle it
	if (_wideCached && NearlyEqual(a_raceMenuPos, _wideCachedRaceMenuPos)) {
		a_out = _wideCachedPos;
		return true;
	}
	_wideCached = false;

	// Back along the view (the camera looks down its y axis) by however much nearer than 16:9 RaceMenu put it, keeping it centred as it was
	const auto*        head    = PlayerHead();
	const auto&        rotate  = a_root.local.rotate;
	const RE::NiPoint3 forward = { rotate.entry[0][1], rotate.entry[1][1], rotate.entry[2][1] };
	const float        depth   = head ? forward.Dot(head->world.translate - a_raceMenuPos) : 0.0f;

	// A head mid-rebuild would push the camera far out and keep it there, so the last good step's used until it's back in reach
	if (depth < 1.0f || depth > WIDE_MAX_DEPTH) {
		if (!_wideHasStep)
			return false;
		a_out = a_raceMenuPos + _wideStep;
		return true;
	}

	_wideStep              = forward * -((scale - 1.0f) * depth);
	_wideHasStep           = true;
	_wideCachedRaceMenuPos = a_raceMenuPos;
	_wideCachedPos         = a_raceMenuPos + _wideStep;
	_wideCached            = true;
	a_out                  = _wideCachedPos;
	return true;
}

void RaceCamera::SetFaceFraming(bool a_on)
{
	_faceWanted = a_on;
}

void RaceCamera::HoldFraming(bool a_held)
{
	if (a_held == _framingHeld)
		return;
	_framingHeld = a_held;
	FUCK::SetCameraFramingHeld(this, a_held);
}

void RaceCamera::ApplyFaceFraming()
{
	if (_faceWanted == _faceFramed || !FUCK::IsCameraSessionActive(this))
		return;

	FUCK::CameraScreenRect rect;
	if (!GetFramingRect(rect))
		return;

	// The head framed as FUCK frames a body, from where the player stands rather than RaceMenu's camera, so its moves for a change of
	// race or sex don't show, and the head's followed as it changes. Kept at the view RaceMenu had, so opening the tab doesn't move the
	// camera. The framing it had is put back after
	if (_faceWanted) {
		_faceWasFramed = FUCK::IsCameraBodyFramed(this);
		FUCK::SetCameraFramingKeepsView(this, true);
		// Round the eyes, the middle of the head whatever its height, as the head bone sits at its base and a tall head ran off the top.
		// The head bone if a skeleton lacks the eyes'
		auto        model = RE::PlayerCharacter::GetSingleton()->Get3D(false);
		const char* part  = model && model->GetObjectByName("NPCEyeBone") ? "NPCEyeBone" : "NPC Head [Head]";
		FUCK::SetCameraPartFraming(this, part, FACE_SIZE);
		FUCK::SetCameraBodyFraming(this, true, rect);
	} else {
		FUCK::SetCameraFramingKeepsView(this, false);
		FUCK::SetCameraPartFraming(this, nullptr);
		if (!_faceWasFramed)
			FUCK::SetCameraBodyFraming(this, false, rect);
	}
	_faceFramed = _faceWanted;
}

void RaceCamera::Update(float a_interval)
{
	auto widget = RaceWidget::GetSingleton();
	if (widget->IsJournalOpen() || widget->IsFittingRoomOpen()) {
		return;
	}

	// Under FUCK's offsets, so they move from the corrected view
	if (FUCK::IsCameraSessionActive(this)) {
		ApplyWideScreen();
		ApplyFaceFraming();
	}

	FUCK::UpdateCamera(this, a_interval);
}

void RaceCamera::OnCameraUpdate(FUCK::CameraControlState& a_state, float)
{
	auto widget = RaceWidget::GetSingleton();

	bool isLocked    = widget->IsCameraInputLocked();
	bool isCameraTab = SKEE64Compat::IsPresent() && widget->IsOnCameraTab();

	if (isLocked) {
		// Wait for the buttons used on the Done prompt or name entry (A/B, E/Tab) to be released, so they don't step the rate afterwards
		_wasRateUp   = true;
		_wasRateDown = true;
	} else {
		UpdateWireframeLock();
		if (isCameraTab) {
			SyncCameraTab();
			DriveCameraTab();
		}
	}

	a_state.inputAllowed   = !isLocked;
	a_state.mouseLocked    = _wireframeLock;
	a_state.gamepadBlocked = widget->IsOnSculptTab();  // Sculpt tab uses the gamepad for its own controls
	a_state.uiShown        = widget->IsVisible();

	SyncQuickZoomButton();
}

void RaceCamera::SyncQuickZoomButton()
{
	// The face's framing isn't Quick Zoom's, so the toggle shows what it was before the Presets tab
	bool framed = _faceFramed ? _faceWasFramed : FUCK::IsCameraBodyFramed(this);
	if (framed == _wasFramed)
		return;

	_wasFramed = framed;

	// Presets can change the framing too, so keep RaceMenu's zoom toggle in step
	auto         widget = RaceWidget::GetSingleton();
	auto         movie  = widget->GetCachedMenuMovie();
	RE::GFxValue menuInstance, bPlayerZoom;
	if (movie && widget->GetMenuInstance(movie, menuInstance) && menuInstance.GetMember("bPlayerZoom", &bPlayerZoom) && bPlayerZoom.GetBool() != framed) {
		menuInstance.SetMember("bPlayerZoom", RE::GFxValue(framed));
		menuInstance.Invoke("updateBottomBar", nullptr, nullptr, 0);
	}
}

void RaceCamera::UpdateWireframeLock()
{
	// The camera leaves the mouse alone over the sculpt wireframe, and through a drag begun there. Set while the mouse is only over it,
	// as FUCK holds a right or middle press back from the game the moment it lands, before this next runs, so a lock set by the press
	// itself came too late for RaceMenu to see the press that turns the head
	bool isInteractDown = FUCK::IsInputDown(Keys::kMouse_Right) || FUCK::IsMouseDown(2);
	if (!isInteractDown) {
		_wireframeLock = IsMouseOverWireframe();
	}
}

void RaceCamera::SyncCameraTab()
{
	bool isGamepad = FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad;
	bool ctrlDown  = FUCK::IsModifierPressed(FUCK::Modifier::kCtrl);
	bool altDown   = FUCK::IsModifierPressed(FUCK::Modifier::kAlt);
	bool lbDown    = FUCK::IsInputDown(Keys::kGP_LB);

	// Mirror our modifier state onto the Camera Editor's bottom bar toggle
	// (LB on gamepad, Alt on keyboard), so its prompts match what the keys do
	RE::GFxValue cameraEditor;
	if (GetCameraEditor(cameraEditor)) {
		RE::GFxValue secVal;
		cameraEditor.GetMember("_secondary", &secVal);

		bool desiredSecondary = isGamepad ? lbDown : altDown;
		if (secVal.GetBool() != desiredSecondary) {
			cameraEditor.SetMember("_secondary", RE::GFxValue(desiredSecondary));
			cameraEditor.Invoke("updateBottomBar", nullptr, nullptr, 0);
		}
	}

	// Rate multiplier, stepped on key press
	// KBM keys are skipped while Ctrl is held, as E orbits/rolls there, and while typing in the widget
	bool kbmRate  = !ctrlDown && !FUCK::IsAnyItemActive();
	bool rateUp   = FUCK::IsInputDown(Keys::kGP_A) || (kbmRate && FUCK::IsInputDown(Keys::kKB_E));
	bool rateDown = FUCK::IsInputDown(Keys::kGP_B) || (kbmRate && FUCK::IsInputDown(Keys::kKB_Tab));

	if (rateUp && !_wasRateUp) {
		SetCameraTabRate(std::min(MAX_CAMERA_RATE, _cameraRate + 1.0f));
	}
	if (rateDown && !_wasRateDown) {
		SetCameraTabRate(std::max(MIN_CAMERA_RATE, _cameraRate - 1.0f));
	}

	_wasRateUp   = rateUp;
	_wasRateDown = rateDown;
}

void RaceCamera::DriveCameraTab()
{
	float rateMult = _cameraRate / DEFAULT_CAMERA_RATE;

	FUCK::CameraMove move;

	if (FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad) {
		// D-Pad, ignored while RB is held so navigating the widget doesn't move the camera
		if (FUCK::IsInputDown(Keys::kGP_RB))
			return;

		float upDown    = InputAxis(Keys::kGP_Up,    Keys::kGP_Down);
		float rightLeft = InputAxis(Keys::kGP_Right, Keys::kGP_Left);

		if (FUCK::IsInputDown(Keys::kGP_LB)) {
			move.zoom  = upDown;
			move.orbit = rightLeft;
		} else {
			move.panZ = upDown;
			move.panX = rightLeft;
		}

		FUCK::MoveCamera(move, FUCK::InputDevice::kGamepad, rateMult * GP_DPAD_MULT);
		return;
	}

	// WASD without modifiers, left to the shared controls while Ctrl is held, and ignored while typing in the widget
	if (FUCK::IsModifierPressed(FUCK::Modifier::kCtrl) || FUCK::IsAnyItemActive())
		return;

	float ws = InputAxis(Keys::kKB_W, Keys::kKB_S);
	float da = InputAxis(Keys::kKB_D, Keys::kKB_A);

	if (FUCK::IsModifierPressed(FUCK::Modifier::kAlt)) {
		move.zoom  = ws;
		move.orbit = da;
	} else {
		move.panZ = ws;
		move.panX = da;
	}

	FUCK::MoveCamera(move, FUCK::InputDevice::kMouseKeyboard, rateMult);
}

void RaceCamera::SetCameraTabRate(float a_rate)
{
	_cameraRate = a_rate;

	RE::GFxValue cameraEditor;
	if (GetCameraEditor(cameraEditor)) {
		cameraEditor.SetMember("movementRate", RE::GFxValue(_cameraRate));
		cameraEditor.Invoke("updateBottomBar", nullptr, nullptr, 0);
	}
}

bool RaceCamera::ToggleQuickZoom()
{
	// Not while the Presets tab frames the face, as the two would fight over the framing
	if (_faceFramed || _faceWanted)
		return false;

	FUCK::CameraScreenRect rect;
	if (!GetFramingRect(rect))
		return false;

	FUCK::SetCameraBodyFraming(this, !FUCK::IsCameraBodyFramed(this), rect);
	return true;
}

void RaceCamera::ResetOffsets()
{
	FUCK::ResetCamera(this);
	_cameraRate = DEFAULT_CAMERA_RATE;
}

void RaceCamera::EndSession()
{
	FUCK::EndCameraSession(this);
	_isTakenOver = false;
	_faceWanted  = false;
	_faceFramed  = false;
	_framingHeld = false;
	_wasFramed   = false;
	_cameraRate  = DEFAULT_CAMERA_RATE;
}
