#include "RACE-Camera.h"
#include "RACE-ColorPicker.h"
#include "RACE-Compat.h"
#include "RACE-Inputs.h"
#include "RACE-OpenRaceMenu.h"
#include "RACE-PartPicker.h"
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

	bool WireframeButtonDown()
	{
		return FUCK::IsInputDown(Keys::kMouse_Right) || FUCK::IsMouseDown(2);
	}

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
		const bool hasList = OpenRaceMenuCompat::IsActive() ? OpenRaceMenuCompat::GetListPanel(movie, itemList) : GetMenuMember("itemList", itemList);
		if (movie && hasList && itemList.IsDisplayObject() && movie->GetVariable(&root, "_root")) {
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
	if (OpenRaceMenuCompat::IsActive()) {
		return OpenRaceMenuCompat::IsMouseOverUI(widget->GetCachedMenuMovie());
	}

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
					// Use the wireframe bounds so the camera lock stays put while the mesh moves inside them
					RE::GFxValue args[3] = { x, y, RE::GFxValue(false) };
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
	opts.client = this;
	opts.flags  = FUCK::CameraSessionFlags::kPresetHotkeys | FUCK::CameraSessionFlags::kResumable;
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
	auto widget = RaceWidget::GetSingleton();
	if (!widget->IsRaceMenuOpen() || widget->IsSystemMenuTakingInput())
		return;

	BeginSessionIfNeeded();
	RestoreNativeView();

	if (_restoreKept)
		ReturnToKeptView();
}

namespace
{
	// How wide the view is on screen, as FOVs compare by
	float ViewWidth()
	{
		float horizontal = 0.0f, vertical = 0.0f;
		return FUCK::GetCameraFov(horizontal, vertical) ? std::tan(RE::deg_to_rad(horizontal) * 0.5f) : 0.0f;
	}
}

void RaceCamera::KeepNativeView()
{
	FUCK::CameraOffsets offsets;
	_keptFov = FUCK::GetCameraOffsets(this, offsets) ? offsets.fov : 0.0f;
	if (_fovEase == 0.0f)  // else opened again on the way back from the last, and what's shown isn't ours yet
		_keptWidth = ViewWidth();
	EaseFov(0.0f);

	RestoreNativeView();
	_restoreKept = false;
	auto* camera = RE::PlayerCamera::GetSingleton();
	if (auto* root = camera ? camera->cameraRoot.get() : nullptr)
		_keptView = MenuView{ root->local.translate, root->local.rotate };
}

void RaceCamera::KeepShownView()
{
	auto* camera = RE::PlayerCamera::GetSingleton();
	auto* root   = camera ? camera->cameraRoot.get() : nullptr;
	if (!root)
		return;
	_returnFrom = MenuView{ root->local.translate, root->local.rotate };

	const float width = ViewWidth();
	_returnWidth.reset();
	if (_keptFov > 0.0f && _keptWidth > 0.0f && width > 0.0f)
		_returnWidth = width / _keptWidth;
}

// On the game's own FOV rather than the camera's offsets, as FUCK eases to those itself, so they'd trail behind the view
void RaceCamera::EaseFov(float a_change)
{
	if (auto* camera = RE::PlayerCamera::GetSingleton())
		camera->GetRuntimeData2().worldFOV += a_change - std::exchange(_fovEase, a_change);
}

void RaceCamera::ReturnToKeptView()
{
	constexpr float RETURN_SECONDS = 0.8f;  // as long as FUCK takes to frame, so it goes back as it came

	_restoreKept = !FUCK::IsCameraSessionActive(this);
	if (_restoreKept)
		return;
	ShowKeptView();
	_keptView.reset();
	_tabViewFrom    = std::exchange(_returnFrom, std::nullopt);
	_tabViewElapsed = 0.0f;
	_tabViewSeconds = RETURN_SECONDS;
}

void RaceCamera::ShowView(const std::optional<MenuView>& a_view) const
{
	auto* camera = RE::PlayerCamera::GetSingleton();
	auto* root   = camera ? camera->cameraRoot.get() : nullptr;
	if (!root || !a_view)
		return;
	root->local.translate = a_view->position;
	root->local.rotate    = a_view->rotation;
	RE::NiUpdateData ctx;
	root->Update(ctx);
}

void RaceCamera::RestoreNativeView()
{
	// Check the composed view before FUCK takes off its offsets. A newer engine write takes precedence over the saved native value
	auto*      camera              = RE::PlayerCamera::GetSingleton();
	auto*      root                = camera ? camera->cameraRoot.get() : nullptr;
	const auto latePosition        = std::exchange(_lateNativePosition, std::nullopt);
	const auto lateRotation        = std::exchange(_lateNativeRotation, std::nullopt);
	const bool restoreLatePosition = root && _composedView && latePosition &&
	                                 NearlyEqual(root->local.translate, _composedView->position);
	const bool restoreLateRotation = root && _composedView && lateRotation &&
	                                 root->local.rotate == _composedView->rotation;

	// Unblend our tab ease first, so FUCK can recognise and undo the transform it applied.
	const auto unblended       = std::exchange(_tabViewUnblended, std::nullopt);
	const bool unblendPosition = root && _composedView && unblended &&
	                             NearlyEqual(root->local.translate, _composedView->position);
	const bool unblendRotation = root && _composedView && unblended &&
	                             root->local.rotate == _composedView->rotation;
	if (unblendPosition)
		root->local.translate = unblended->position;
	if (unblendRotation)
		root->local.rotate = unblended->rotation;
	FUCK::RevertCamera(this);

	// Undo our correction component by component. RaceMenu may already have moved or turned the camera in its input handler
	const bool corrected = std::exchange(_cameraCorrected, false);
	if (!root)
		return;

	const bool restorePosition = restoreLatePosition || (corrected && NearlyEqual(root->local.translate, _shownCameraView.position) &&
															!NearlyEqual(_nativeCameraView.position, _shownCameraView.position));
	const bool restoreRotation = restoreLateRotation || (corrected && root->local.rotate == _shownCameraView.rotation &&
															!(_nativeCameraView.rotation == _shownCameraView.rotation));
	if (restorePosition)
		root->local.translate = restoreLatePosition ? *latePosition : _nativeCameraView.position;
	if (restoreRotation)
		root->local.rotate = restoreLateRotation ? *lateRotation : _nativeCameraView.rotation;
	if (restorePosition || restoreRotation || unblendPosition || unblendRotation) {
		RE::NiUpdateData ctx;
		root->Update(ctx);
	}
}

namespace
{
	// Blend the camera axes and square them up again so the transition keeps a valid rotation
	RE::NiMatrix3 BlendCameraRotation(const RE::NiMatrix3& a_from, const RE::NiMatrix3& a_to, float a_amount)
	{
		const auto axis = [](const RE::NiMatrix3& a_matrix, int a_column) {
			return RE::NiPoint3{ a_matrix.entry[0][a_column], a_matrix.entry[1][a_column], a_matrix.entry[2][a_column] };
		};
		const auto blend = [&](int a_column) {
			const auto from = axis(a_from, a_column);
			return from + (axis(a_to, a_column) - from) * a_amount;
		};
		auto forward = blend(1);
		if (forward.Dot(forward) < 0.0001f)
			return a_from;
		forward.Unitize();

		auto right = blend(0);
		right      = right - forward * right.Dot(forward);
		if (right.Dot(right) < 0.0001f)
			return a_from;
		right.Unitize();
		const std::array axes{ right, forward, right.Cross(forward) };

		RE::NiMatrix3 result;
		for (int i = 0; i < 3; ++i) {
			const auto& v      = axes[i];
			result.entry[0][i] = v.x;
			result.entry[1][i] = v.y;
			result.entry[2][i] = v.z;
		}
		return result;
	}

	RE::NiAVObject* PlayerHead()
	{
		auto model = RE::PlayerCharacter::GetSingleton()->Get3D(false);
		return model ? model->GetObjectByName("NPC Head [Head]") : nullptr;
	}
}

void RaceCamera::ApplyRaceMenuCamera()
{
	auto* camera = RE::PlayerCamera::GetSingleton();
	auto* player = RE::PlayerCharacter::GetSingleton();
	auto* base   = player ? player->GetActorBase() : nullptr;
	auto* root   = camera ? camera->cameraRoot.get() : nullptr;
	if (!root || !base)
		return;

	using Clock            = std::chrono::steady_clock;
	const auto     now     = Clock::now();
	const auto*    race    = player->GetRace();
	const bool     female  = base->IsFemale();
	const bool     sliders = RaceWidget::GetSingleton()->IsOnSlidersTab();
	const MenuView native{ root->local.translate, root->local.rotate };

	if (race != _cameraRace || (!sliders && female != _cameraFemale)) {
		// The first race change after a sex switch has a saved slider view to give back
		if (sliders && race != _cameraRace && _sexSliderCameraView) {
			// Start from the last corrected view, including its widescreen correction
			const auto& saved  = *_sexSliderCameraView;
			const bool  cached = _wideCached && NearlyEqual(_wideCachedBase.position, saved.position) &&
			                    _wideCachedBase.rotation == saved.rotation;
			const MenuView from{ cached ? _wideCachedPos : saved.position, saved.rotation };
			_raceViewHandoff = RaceViewHandoff{ from, _lastNativeSliderView.value_or(native), native, now, now, std::nullopt };
		} else {
			_raceViewHandoff.reset();
		}
		_sliderOrigin.reset();
		_lastSliderView.reset();
		_sexSliderCameraView.reset();
		_sliderHeadHeight.reset();
		_sliderSexChangedAt = {};
		_wideCached         = false;
		_wideHasStep        = false;
	} else if (sliders && female != _cameraFemale && _lastSliderView) {
		_raceViewHandoff.reset();
		if (!_sliderOrigin) {
			_sliderOrigin       = _lastSliderView;
			_sliderOriginFemale = _cameraFemale;
		}
		_sexSliderCameraView = _sliderOrigin->view;
		_sliderSexChangedAt  = female != _sliderOriginFemale ? now : Clock::time_point{};
		_sliderHeadHeight.reset();
	}
	_cameraRace   = race;
	_cameraFemale = female;

	// The actor's sex can change before the skinned head lands. Let the head settle, then move the saved view by the height delta once
	const auto* face       = sliders ? player->GetFaceNodeSkinned() : nullptr;
	const auto* head       = face ? PlayerHead() : nullptr;
	const auto  headHeight = head && std::isfinite(head->world.translate.z) ?
	                             std::optional<float>(head->world.translate.z) :
	                             std::nullopt;
	if (sliders && _sliderOrigin && _sliderSexChangedAt != Clock::time_point{}) {
		using namespace std::chrono_literals;
		if (headHeight) {
			if (!_sliderHeadHeight || std::abs(*headHeight - *_sliderHeadHeight) > 0.5f) {
				_sliderHeadHeight  = headHeight;
				_sliderHeadStillAt = now;
			}
			const auto elapsed = now - _sliderSexChangedAt;
			if (_sliderOrigin->headHeight && elapsed >= 250ms && now - _sliderHeadStillAt >= 100ms &&
				(face != _sliderOrigin->face || elapsed >= 1s)) {
				const float delta = *headHeight - *_sliderOrigin->headHeight;
				if (std::abs(delta) <= 25.0f) {
					_sexSliderCameraView->position.z += delta;
					_wideCached = false;
				}
				_sliderSexChangedAt = {};
			}
		} else {
			_sliderHeadHeight.reset();
		}
		if (_sliderSexChangedAt != Clock::time_point{} && now - _sliderSexChangedAt >= 2s)
			_sliderSexChangedAt = {};
	}

	// Keep the native aim as well as the position. RaceMenu can tilt down after a sex change, which preserving the position alone leaves visible
	if (sliders)
		_lastNativeSliderView = native;
	else
		_lastNativeSliderView.reset();

	const MenuView baseView = sliders ? _sexSliderCameraView.value_or(native) : native;
	if (sliders && (headHeight || !_lastSliderView))
		_lastSliderView = SliderView{ baseView, headHeight, face };

	MenuView shown     = baseView;
	root->local.rotate = shown.rotation;
	(void)WideScreenPos(*root, baseView.position, shown.position);

	if (!sliders) {
		_raceViewHandoff.reset();
	} else if (_raceViewHandoff) {
		using namespace std::chrono_literals;
		auto& handoff = *_raceViewHandoff;
		if (!handoff.easeAt) {
			if (!NearlyEqual(native.position, handoff.lastNative.position) || !(native.rotation == handoff.lastNative.rotation)) {
				handoff.lastNative = native;
				handoff.stillAt    = now;
			}

			// RaceMenu can report the new race before its camera leaves the previous sex-change view
			const bool reaimed = !NearlyEqual(native.position, handoff.previousNative.position) ||
			                     !(native.rotation == handoff.previousNative.rotation);
			const auto elapsed = now - handoff.startedAt;
			if ((reaimed && elapsed >= 150ms && now - handoff.stillAt >= 100ms && headHeight) || elapsed >= 750ms)
				handoff.easeAt = now;
		}
		if (!handoff.easeAt) {
			shown = handoff.from;
		} else {
			const float progress = std::chrono::duration<float>(now - *handoff.easeAt).count() / 0.25f;
			if (progress >= 1.0f) {
				_raceViewHandoff.reset();
			} else {
				const float t  = progress * progress * (3.0f - 2.0f * progress);
				shown.position = handoff.from.position + (shown.position - handoff.from.position) * t;
				shown.rotation = BlendCameraRotation(handoff.from.rotation, shown.rotation, t);
			}
		}
	}
	root->local.rotate = shown.rotation;
	if (NearlyEqual(shown.position, native.position) && shown.rotation == native.rotation)
		return;

	root->local.translate = shown.position;
	RE::NiUpdateData ctx;
	root->Update(ctx);

	_nativeCameraView = native;
	_shownCameraView  = shown;
	_cameraCorrected  = true;
}

bool RaceCamera::WideScreenPos(const RE::NiNode& a_root, const RE::NiPoint3& a_raceMenuPos, RE::NiPoint3& a_out)
{
	const float scale = WideScreenScale();
	if (scale < 1.01f)
		return false;

	// Worked out again only when RaceMenu moves its camera, so the head's idle sway can't wiggle it
	if (_wideCached && NearlyEqual(a_raceMenuPos, _wideCachedBase.position) && a_root.local.rotate == _wideCachedBase.rotation) {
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

	_wideStep       = forward * -((scale - 1.0f) * depth);
	_wideHasStep    = true;
	_wideCachedBase = { a_raceMenuPos, a_root.local.rotate };
	_wideCachedPos  = a_raceMenuPos + _wideStep;
	_wideCached     = true;
	a_out           = _wideCachedPos;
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
	if ((!_faceWanted && !_faceFramed) || !FUCK::IsCameraSessionActive(this))
		return;

	FUCK::CameraScreenRect rect;
	if (!GetFramingRect(rect))
		return;

	// The head framed as FUCK frames a body, from where the player stands rather than RaceMenu's camera, so its moves for a change of
	// race or sex don't show, and the head's followed as it changes. Kept at the view RaceMenu had, so opening the tab doesn't move the
	// camera. The framing it had is put back after
	if (_faceWanted) {
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* model  = player ? player->Get3D(false) : nullptr;
		if (!model)
			return;
		const bool eyes = model->GetObjectByName("NPCEyeBone") != nullptr;
		if (!eyes && !model->GetObjectByName("NPC Head [Head]"))
			return;
		if (_faceFramed && (_framingHeld || eyes == _framingEyes))
			return;

		if (!_faceFramed) {
			_faceWasFramed = FUCK::IsCameraBodyFramed(this);
			FUCK::SetCameraFramingKeepsView(this, true);
		}
		_framingEyes = eyes;
		FUCK::SetCameraPartFraming(this, eyes ? "NPCEyeBone" : "NPC Head [Head]", FACE_SIZE);
		if (_faceFramed)
			return;
		FUCK::SetCameraBodyFraming(this, true, rect);
	} else {
		FUCK::SetCameraFramingKeepsView(this, true);
		// Clearing the part while the view is kept avoids resetting the orbit, zoom and subject.
		if (!_faceWasFramed)
			FUCK::SetCameraBodyFraming(this, false, rect);
		FUCK::SetCameraPartFraming(this, nullptr);
		FUCK::SetCameraFramingKeepsView(this, false);
		if (_faceWasFramed)
			FUCK::SetCameraPartFraming(this, nullptr);  // Recalculate body framing with the face adjustment gone.
	}
	_faceFramed = _faceWanted;
}

void RaceCamera::RestoreComposedViewAfterNativeUpdate(RE::NiNode* a_root)
{
	const auto* widget = RaceWidget::GetSingleton();
	if (!a_root || !_composedView || !widget->IsRaceMenuOpen() ||
		widget->IsSystemMenuTakingInput() || widget->IsFittingRoomOpen() || !FUCK::IsCameraSessionActive(this))
		return;

	if (!_faceFramed && !_tabViewFrom) {
		if (!widget->IsOnSlidersTab())
			return;
		auto*       player              = RE::PlayerCharacter::GetSingleton();
		const auto* base                = player ? player->GetActorBase() : nullptr;
		const bool  changingTrackedView = _sexSliderCameraView || _raceViewHandoff;
		const bool  changingSex         = base && player->GetRace() == _cameraRace && base->IsFemale() != _cameraFemale;
		if (!changingTrackedView && !changingSex)
			return;
	}

	const auto* camera = RE::PlayerCamera::GetSingleton();
	if (!camera || camera->cameraRoot.get() != a_root)
		return;

	// Keep the pose the framework composed, including the user's offsets. Save the native write for the next movie update
	const auto& shown  = *_composedView;
	const bool  moved  = !NearlyEqual(a_root->local.translate, shown.position);
	const bool  turned = !(a_root->local.rotate == shown.rotation);
	if (moved) {
		_lateNativePosition     = a_root->local.translate;
		a_root->local.translate = shown.position;
	}
	if (turned) {
		_lateNativeRotation  = a_root->local.rotate;
		a_root->local.rotate = shown.rotation;
	}
	if (moved || turned) {
		RE::NiUpdateData ctx;
		a_root->Update(ctx);
	}
}

void RaceCamera::Update(float a_interval)
{
	auto widget = RaceWidget::GetSingleton();
	if (!widget->IsRaceMenuOpen() || widget->IsSystemMenuTakingInput() || widget->IsFittingRoomOpen()) {
		return;
	}

	// Under FUCK's offsets, so they move from the corrected view
	const bool wasFaceFramed = _faceFramed;
	if (FUCK::IsCameraSessionActive(this)) {
		ApplyRaceMenuCamera();
		ApplyFaceFraming();
	}

	EaseFov(0.0f);  // off while FUCK works out its own
	FUCK::UpdateCamera(this, a_interval);

	const auto previous = std::exchange(_composedView, std::nullopt);
	if (!FUCK::IsCameraSessionActive(this)) {
		_tabViewFrom.reset();
		return;
	}

	auto* camera = RE::PlayerCamera::GetSingleton();
	auto* root   = camera ? camera->cameraRoot.get() : nullptr;
	if (!root) {
		_tabViewFrom.reset();
		return;
	}

	const MenuView composed{ root->local.translate, root->local.rotate };
	if (wasFaceFramed != _faceFramed && previous) {
		_tabViewFrom    = previous;
		_tabViewElapsed = 0.0f;
		_tabViewSeconds = TAB_VIEW_SECONDS;
		_returnWidth.reset();
	}

	// RaceMenu can choose a fresh native pose during a tab switch. Ease from the last
	// displayed pose to the destination after the native camera and the framework have both run.
	_composedView = composed;
	if (_tabViewFrom) {
		constexpr float MAX_STEP = 0.05f;  // so a hitch, as when a menu closes, can't skip part of the way

		const float progress = _tabViewElapsed / _tabViewSeconds;
		if (progress >= 1.0f) {
			_tabViewFrom.reset();
			_returnWidth.reset();
		} else {
			const float t         = progress * progress * (3.0f - 2.0f * progress);
			const auto& from      = *_tabViewFrom;
			_tabViewUnblended     = composed;
			root->local.translate = from.position + (composed.position - from.position) * t;
			root->local.rotate    = t == 0.0f ? from.rotation : BlendCameraRotation(from.rotation, composed.rotation, t);
			_composedView         = MenuView{ root->local.translate, root->local.rotate };

			// The FOV back with it. Their size on screen goes by the distance times the width, so blending the width's inverse keeps them
			// from swelling or shrinking on the way
			if (_returnWidth) {
				const float width = 1.0f / std::lerp(1.0f / *_returnWidth, 1.0f, t);
				EaseFov(RE::rad_to_deg(std::atan(std::tan(RE::deg_to_rad(_keptFov) * 0.5f) * width) * 2.0f) - _keptFov);
			}

			RE::NiUpdateData ctx;
			root->Update(ctx);
			_tabViewElapsed += std::clamp(a_interval, 0.0f, MAX_STEP);
		}
	}
}

void RaceCamera::OnCameraUpdate(FUCK::CameraControlState& a_state, float)
{
	auto widget = RaceWidget::GetSingleton();

	bool isLocked    = widget->IsCameraInputLocked();
	bool isCameraTab = SKEE64Compat::IsPresent() && widget->IsOnCameraTab() && !OpenRaceMenuCompat::IsPanelOpen();

	UpdateWireframeLock();
	if (isLocked) {
		// Wait for the buttons used on the Done prompt or name entry (A/B, E/Tab) to be released, so they don't step the rate afterwards
		_wasRateUp   = true;
		_wasRateDown = true;
	} else if (isCameraTab) {
		SyncCameraTab();
		DriveCameraTab();
	}

	a_state.inputAllowed   = !isLocked;
	a_state.mouseLocked    = _wireframeLock.load();
	// The Sculpt tab uses the gamepad for its own controls, as does the part picker for its list. The mouse and keyboard keep the camera
	// beside the picker, as its controls are held behind Ctrl and the middle button, apart from the list's
	a_state.gamepadBlocked = widget->IsOnSculptTab() || RacePartPicker::GetSingleton()->IsOpen() ||
	                         (OpenRaceMenuCompat::IsPanelOpen() && !RaceColorPicker::GetSingleton()->IsStandingIn());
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
	if (OpenRaceMenuCompat::IsActive()) {
		// Only shown on its camera tab, as Body or Face
		OpenRaceMenuCompat::SetZoomed(movie, !framed, widget->IsOnCameraTab());
		return;
	}
	if (movie && widget->GetMenuInstance(movie, menuInstance) && menuInstance.GetMember("bPlayerZoom", &bPlayerZoom) && bPlayerZoom.GetBool() != framed) {
		menuInstance.SetMember("bPlayerZoom", RE::GFxValue(framed));
		menuInstance.Invoke("updateBottomBar", nullptr, nullptr, 0);
	}
}

void RaceCamera::UpdateWireframeLock()
{
	const auto* widget    = RaceWidget::GetSingleton();
	const bool  canBeOver = OpenRaceMenuCompat::IsActive() ? widget->IsOnSculptTab() || OpenRaceMenuCompat::IsPanelOpen() :
	                                                         widget->IsOnSculptTab() && widget->IsVisible();
	if (!canBeOver) {
		_wireframeLock     = false;
		_wireframeDragging = false;
		_wireframeReleased = false;
		return;
	}

	// Sample the hover before a press. Keep that lock through the drag, its release, and the next update
	const bool down = WireframeButtonDown();
	if (down) {
		_wireframeDragging = _wireframeLock.load();
		_wireframeReleased = false;
	} else if (std::exchange(_wireframeDragging, false)) {
		_wireframeReleased = true;
	} else if (!std::exchange(_wireframeReleased, false)) {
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
	const bool   desiredSecondary = isGamepad ? lbDown : altDown;
	RE::GFxValue cameraEditor;
	if (OpenRaceMenuCompat::IsActive()) {
		OpenRaceMenuCompat::SetSecondary(RaceWidget::GetSingleton()->GetCachedMenuMovie(), desiredSecondary);
	} else if (GetCameraEditor(cameraEditor)) {
		RE::GFxValue secVal;
		cameraEditor.GetMember("_secondary", &secVal);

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

		float upDown    = InputAxis(Keys::kGP_Up, Keys::kGP_Down);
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

	// The rate's in RaceMenu's bottom bar, and the replacement menu only has its status line for it
	RE::GFxValue cameraEditor;
	if (OpenRaceMenuCompat::IsActive()) {
		OpenRaceMenuCompat::SetStatus(RaceWidget::GetSingleton()->GetCachedMenuMovie(), std::format("Rate {:.0f}", _cameraRate));
	} else if (GetCameraEditor(cameraEditor)) {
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
	RestoreNativeView();
	FUCK::EndCameraSession(this);
	_isTakenOver     = false;
	_faceWanted      = false;
	_faceFramed      = false;
	_framingHeld     = false;
	_wasFramed       = false;
	_cameraRate      = DEFAULT_CAMERA_RATE;
	_cameraCorrected = false;
	_cameraRace      = nullptr;
	_keptView.reset();
	_returnFrom.reset();
	_returnWidth.reset();
	EaseFov(0.0f);
	_restoreKept = false;
	_composedView.reset();
	_tabViewFrom.reset();
	_tabViewUnblended.reset();
	_lateNativePosition.reset();
	_lateNativeRotation.reset();
	_lastSliderView.reset();
	_sliderOrigin.reset();
	_sliderSexChangedAt = {};
	_sliderHeadHeight.reset();
	_sexSliderCameraView.reset();
	_raceViewHandoff.reset();
	_lastNativeSliderView.reset();
	_wideCached        = false;
	_wideHasStep       = false;
	_wireframeLock     = false;
	_wireframeDragging = false;
	_wireframeReleased = false;
}
