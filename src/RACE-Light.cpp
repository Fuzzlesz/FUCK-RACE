#include "RACE-Light.h"
#include "RACE-Widget.h"

#include "API/IconsFontAwesome6.h"

void RaceLightManager::Initialize()
{
	_hasLightStudio = (GetModuleHandleW(L"FUCK-LIGHT.dll") != nullptr);

	SKSE::GetModCallbackEventSource()->AddEventSink(this);

	FUCK::AddMenuListener(this, [](const char* menuName, bool opening, void* userdata) {
		if (std::string_view(menuName) == RE::RaceSexMenu::MENU_NAME) {
			auto mgr = static_cast<RaceLightManager*>(userdata);
			if (opening) {
				mgr->OnRaceMenuOpen();
			} else {
				mgr->OnRaceMenuClose();
			}
		}
	});
}

RE::TESObjectLIGH* RaceLightManager::GetRaceMenuLightBase()
{
	if (!_rmLightBase) {
		if (auto dataHandler = RE::TESDataHandler::GetSingleton()) {
			_rmLightBase = dataHandler->LookupForm<RE::TESObjectLIGH>(0x803, "RaceMenu.esp");
		}
	}
	return _rmLightBase;
}

RE::NiPointLight* RaceLightManager::FindPointLight(RE::NiAVObject* a_node)
{
	if (!a_node)
		return nullptr;

	if (auto light = netimmerse_cast<RE::NiPointLight*>(a_node))
		return light;

	if (auto node = a_node->AsNode()) {
		for (auto& child : node->GetChildren()) {
			if (auto light = FindPointLight(child.get()))
				return light;
		}
	}
	return nullptr;
}

void RaceLightManager::OnRaceMenuOpen()
{
	_isOpen     = false;
	_lightFound = false;
	_rmLightRef.reset();
	_nextLightRef.reset();
	_waitFrom = FUCK::GetTime();

	auto rmLightBase = GetRaceMenuLightBase();

	if (rmLightBase) {
		_radius = rmLightBase->data.radius;
		_fade   = rmLightBase->fade > 0.0f ? rmLightBase->fade : _fade;
		_color  = { rmLightBase->data.color.red, rmLightBase->data.color.green, rmLightBase->data.color.blue, 0 };

		// So RaceMenu's loads dark, until HandOver() turns it on
		rmLightBase->fade = 0.0f;
	}
}

void RaceLightManager::OnRaceMenuClose()
{
	// RaceMenu cleans up its own light. Only remove the fallback we placed.
	RemoveOwnLight();
	if (auto base = GetRaceMenuLightBase())
		base->fade = _fade;
	_nextLightRef.reset();
	_lightFound = false;
	_menuReady  = false;
	_rmLightRef.reset();
}

// RaceMenu's script places its light as the menu opens, so a game busy with scripts can open the menu without one, or get it very late.
// After a moment without it one is placed here, in the same spot, and handed back to RaceMenu's own if that turns up.
// The script starts once the menu says it's ready, which OpenRaceMenu does later than RaceMenu, so the moment is counted from then
void RaceLightManager::OnAdvanceMovie()
{
	constexpr double WAIT_FOR_RACEMENU = 0.5;  // seconds, used for light
	constexpr double WAIT_AT_MOST      = 3.0;  // if the menu never says it's ready, or RaceMenu's light never settles

	const double now = FUCK::GetTime();

	if (!_lightFound || _ownLightRef.get()) {
		HandOver(now);
	}

	if (!_lightFound && now - _waitFrom >= (_menuReady && !_nextLightRef.get() ? WAIT_FOR_RACEMENU : WAIT_AT_MOST)) {
		PlaceOwnLight();
	}
}

// RaceMenu's Light button sends this for its script to toggle the light, which waits behind every other script.
// It's answered here as it's sent, so the light switches at once and the script's toggle lands on a light already switched
RE::BSEventNotifyControl RaceLightManager::ProcessEvent(const SKSE::ModCallbackEvent* a_event, RE::BSTEventSource<SKSE::ModCallbackEvent>*)
{
	if (a_event && a_event->eventName == "RSM_Initialized" && !_menuReady) {
		_menuReady = true;
		_waitFrom  = FUCK::GetTime();
	}
	if (a_event && a_event->eventName == "RSM_ToggleLight") {
		if (auto ref = _rmLightRef.get()) {
			if (a_event->numArg != 0.0f) {
				ref->Enable(false);
			} else {
				ref->Disable();
			}
		}
	}
	return RE::BSEventNotifyControl::kContinue;
}

// Where RaceMenu's script puts it: 60 units in front of the player, at their height
void RaceLightManager::PlaceOwnLight()
{
	auto player = RE::PlayerCharacter::GetSingleton();
	auto base   = GetRaceMenuLightBase();
	if (!player || !base || !player->GetParentCell()) {
		return;
	}

	base->fade = _fade;
	auto ref   = player->PlaceObjectAtMe(base, false);
	if (!ref) {
		return;
	}

	const float  heading = player->GetAngleZ();
	RE::NiPoint3 pos     = player->GetPosition();
	pos.x += 60.0f * std::sin(heading);
	pos.y += 60.0f * std::cos(heading);
	pos.z += player->GetHeight();
	ref->SetPosition(pos);

	_ownLightRef = ref->GetHandle();
	_rmLightRef  = _ownLightRef;
	_lightFound  = true;
	ApplyToLight();

	logger::info("RaceMenu's light hadn't been placed by its script, so RaceMenu Enhancer placed one");
}

void RaceLightManager::RemoveOwnLight()
{
	if (auto ref = _ownLightRef.get()) {
		ref->Disable();
		ref->SetDelete(true);
	}
	_ownLightRef.reset();
}

RE::NiPointer<RE::TESObjectREFR> RaceLightManager::FindRaceMenuLight()
{
	auto player      = RE::PlayerCharacter::GetSingleton();
	auto rmLightBase = GetRaceMenuLightBase();
	if (!player || !player->GetParentCell() || !rmLightBase) {
		return nullptr;
	}

	const auto ownLight = _ownLightRef.get();
	for (auto& item : player->GetParentCell()->GetRuntimeData().references) {
		if (auto ref = item.get()) {
			if (ref->GetBaseObject() == rmLightBase && !ref->IsDeleted() && !ref->IsDisabled() && ref != ownLight.get()) {
				return RE::NiPointer(ref);
			}
		}
	}
	return nullptr;
}

// RaceMenu's script places its light at the player's feet and then moves it in front, which loads it again, so it's kept dark until
// it has stayed put a moment. If ours is up, the two swap in one frame
void RaceLightManager::HandOver(double a_now)
{
	constexpr double SETTLE = 0.3;

	auto ref = _nextLightRef.get();
	if (!ref || ref->IsDeleted()) {
		ref        = FindRaceMenuLight();
		_nextSince = a_now;
		if (!ref) {
			return;
		}
		_nextLightRef = ref->GetHandle();
	}

	const auto player = RE::PlayerCharacter::GetSingleton();
	const auto light  = ref->Is3DLoaded() ? FindPointLight(ref->Get3D()) : nullptr;
	if (!light || !player || ref->GetPosition().GetDistance(player->GetPosition()) < 1.0f) {
		_nextSince = a_now;
	}
	if (a_now - _nextSince < SETTLE) {
		if (light) {
			light->GetLightRuntimeData().fade = 0.0f;
		}
		return;
	}

	_rmLightRef = ref->GetHandle();
	_nextLightRef.reset();
	_lightFound = true;
	ApplyToLight();
	RemoveOwnLight();
}

void RaceLightManager::ApplyToLight()
{
	auto ref = _rmLightRef.get();
	if (!ref) {
		_lightFound = false;
		return;
	}

	if (auto base = ref->GetBaseObject()->As<RE::TESObjectLIGH>()) {
		base->data.radius      = _radius;
		base->fade             = _fade;
		base->data.color.red   = _color.red;
		base->data.color.green = _color.green;
		base->data.color.blue  = _color.blue;
	}

	if (ref->Is3DLoaded()) {
		if (auto root = ref->Get3D()) {
			if (auto pointLight = FindPointLight(root)) {
				auto& lightData  = pointLight->GetLightRuntimeData();
				lightData.radius = { (float)_radius, (float)_radius, (float)_radius };
				pointLight->SetLightAttenuation((float)_radius);
				lightData.fade    = _fade;
				lightData.diffuse = RE::NiColor(
					_color.red / 255.0f,
					_color.green / 255.0f,
					_color.blue / 255.0f);

				RE::NiUpdateData ctx;
				pointLight->Update(ctx);
			}
		}
	}
}

void RaceLightManager::Update()
{
	if (!RaceWidget::GetSingleton()->IsActive()) {
		return;
	}

	if (_needsUpdate && _lightFound) {
		ApplyToLight();
		_needsUpdate = false;
	}
}

bool RaceLightManager::IsWindowOpen() const
{
	if (!_isOpen)
		return false;
	return RaceWidget::GetSingleton()->IsActive() && !RaceWidget::GetSingleton()->IsJournalOpen();
}

void RaceLightManager::SetWindowOpen(bool a_open)
{
	if (!a_open && _isOpen) {
		_lastCloseTime = FUCK::GetTime();
	}
	_isOpen = a_open;
}

void RaceLightManager::ToggleWindow()
{
	SetWindowOpen(!_isOpen);
}

void RaceLightManager::SetSpawnPos(const ImVec2& a_pos)
{
	_spawnPos        = a_pos;
	_requestSpawnPos = true;
}

bool RaceLightManager::ConsumeSpawnRequest(ImVec2& outPos)
{
	if (_requestSpawnPos) {
		outPos           = _spawnPos;
		_requestSpawnPos = false;
		return true;
	}
	return false;
}

void RaceLightManager::DrawInlineSettings()
{
	if (!_lightFound) {
		FUCK::TextDisabled("$RACE_LightNotSpawned"_T);
		_needsUpdate = true;
		return;
	}

	float clusterScale  = RaceWidget::GetClusterScale();
	float settingsWidth = FUCK::Scale(360.0f * clusterScale);

	// RB is held to keep gamepad focus on the widget, so stop it also acting as ImGui's
	// x10 "tweak fast" modifier, which would make every d-pad press skip ten steps
	FUCK::PushGamepadTweakFastDisabled();

	if (FUCK::BeginTable("LightInlineTable", 2, FUCK::TableFlags::kSizingStretchProp, ImVec2(settingsWidth, 0.0f))) {
		FUCK::TableSetupColumn("Labels", FUCK::TableColumnFlags::kWidthStretch, 0.35f);
		FUCK::TableSetupColumn("Widgets", FUCK::TableColumnFlags::kWidthStretch, 0.65f);

		FUCK::TableNextRow();
		FUCK::TableNextColumn();
		FUCK::AlignTextToFramePadding();
		FUCK::Text("$RACE_LightFade"_T);

		// Sliders are kept to a displayed range of 100 or less, so each d-pad press is exactly one step
		FUCK::TableNextColumn();
		FUCK::SetNextItemWidth(-1.0f);
		if (FUCK::ScaledSliderFloat("##Brightness", &_fade, 0.0f, 10.0f, 10.0f)) {  // 0-100, 0.1 per step
			_needsUpdate = true;
		}

		FUCK::TableNextRow();
		FUCK::TableNextColumn();
		FUCK::AlignTextToFramePadding();
		FUCK::Text("$RACE_LightRadius"_T);

		FUCK::TableNextColumn();
		FUCK::SetNextItemWidth(-1.0f);
		float rad = static_cast<float>(_radius);
		if (FUCK::ScaledSliderFloat("##Radius", &rad, 20.0f, 2000.0f, 0.05f)) {  // 1-100, 20 units per step
			_radius      = static_cast<std::uint32_t>(std::lround(rad));
			_needsUpdate = true;
		}

		FUCK::TableNextRow();
		FUCK::TableNextColumn();
		FUCK::AlignTextToFramePadding();
		FUCK::Text("$RACE_LightColor"_T);

		FUCK::TableNextColumn();
		FUCK::SetNextItemWidth(-1.0f);
		float col[3] = { _color.red / 255.0f, _color.green / 255.0f, _color.blue / 255.0f };
		if (FUCK::ColorEdit3("##ColorPicker", col, ImGuiColorEditFlags_NoLabel)) {
			_color.red   = static_cast<std::uint8_t>(col[0] * 255.0f);
			_color.green = static_cast<std::uint8_t>(col[1] * 255.0f);
			_color.blue  = static_cast<std::uint8_t>(col[2] * 255.0f);
			_needsUpdate = true;
		}

		FUCK::EndTable();
	}

	FUCK::PopGamepadTweakFastDisabled();
}

void RaceLightManager::DrawWindow()
{
	float clusterScale  = RaceWidget::GetClusterScale();
	float expectedWidth = FUCK::Scale(360.0f * clusterScale);

	FUCK::PushScale(clusterScale);

	if (FUCK::BeginTable("LightWidthLocker", 1, FUCK::TableFlags::kSizingFixedFit, ImVec2(expectedWidth, 0.0f))) {
		FUCK::TableSetupColumn("LightCol", FUCK::TableColumnFlags::kWidthFixed, expectedWidth);
		FUCK::TableNextRow();
		FUCK::TableNextColumn();

		FUCK::TextColored(ImVec4(0.5f, 0.8f, 1.0f, 1.0f), "$RACE_LightSettingsTitle"_T);
		FUCK::Separator();
		FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(2.0f)));

		DrawInlineSettings();

		if (HasLightStudio()) {
			FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(8.0f)));
			FUCK::Separator();
			FUCK::Dummy(ImVec2(0.0f, FUCK::Scale(2.0f)));
			if (FUCK::Button(FUCK::IconText(ICON_FA_GEAR, "$RACE_LightStudio"_T))) {
				if (auto widget = RaceWidget::GetSingleton(); widget->IsFaceLightOn().value_or(false)) {
					widget->ToggleFaceLight();
				}

				SKSE::GetMessagingInterface()->Dispatch(0x1001, nullptr, 0, "FUCK-LIGHT");
				_isOpen = false;
			}
		}

		FUCK::EndTable();
	}

	FUCK::PopScale();
}
