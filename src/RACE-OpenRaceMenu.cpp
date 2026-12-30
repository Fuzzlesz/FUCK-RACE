#include "RACE-OpenRaceMenu.h"

#include "RACE-Camera.h"
#include "RACE-ColorPicker.h"
#include "RACE-Compat.h"
#include "RACE-Inventory.h"
#include "RACE-PartPicker.h"
#include "RACE-Presets.h"
#include "RACE-Settings.h"
#include "RACE-Widget.h"

namespace
{
	std::atomic<bool> g_active{ false };
	std::atomic<bool> g_panelOpen{ false };
	std::atomic<bool> g_partsOpen{ false };
	std::atomic<bool> g_partPicker{ false };
	std::atomic<bool> g_colorOpen{ false };
	std::atomic<bool> g_onPresets{ false };
	std::atomic<bool> g_takesEscape{ false };
	bool              g_keepTab = false;  // while its own load puts the sliders back, which also goes to them

	// Its bridge to the game and to scripts
	bool CallBridge(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, const char* a_method, const char* a_name, std::initializer_list<double> a_params = {})
	{
		RE::GFxValue bridge, args[2];
		if (!a_menu.GetMember("bridge", &bridge) || !bridge.IsObject())
			return false;
		a_movie->CreateString(&args[0], a_name);
		a_movie->CreateArray(&args[1]);
		for (const double param : a_params)
			args[1].PushBack(RE::GFxValue(param));
		return bridge.Invoke(a_method, nullptr, args, 2);
	}

	bool SendEvent(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, const char* a_name, const char* a_text = "", double a_value = 0.0)
	{
		RE::GFxValue bridge, args[3];
		if (!a_menu.GetMember("bridge", &bridge) || !bridge.IsObject())
			return false;
		a_movie->CreateString(&args[0], a_name);
		a_movie->CreateString(&args[1], a_text);
		args[2] = RE::GFxValue(a_value);
		return bridge.Invoke("event", nullptr, args, 3);
	}

	// Calls a method of one of its parts, e.g. its colours
	bool CallPart(RE::GFxValue& a_menu, const char* a_part, const char* a_method, const RE::GFxValue* a_args = nullptr, std::uint32_t a_count = 0)
	{
		RE::GFxValue part;
		return a_menu.GetMember(a_part, &part) && part.IsObject() && part.Invoke(a_method, nullptr, a_args, a_count);
	}

	// Puts ours in place of one of its functions, with the original kept as a_kept
	void Wrap(RE::GFxMovieView* a_movie, RE::GFxValue& a_object, const char* a_method, const char* a_kept, RE::GFxFunctionHandler* a_handler)
	{
		RE::GFxValue handler, original;
		a_movie->CreateFunction(&handler, a_handler);
		if (a_object.GetMember(a_method, &original) && original.IsObject() && a_object.SetMember(a_kept, original))
			a_object.SetMember(a_method, handler);
	}

	// What its part picker is run by, which the paint and texture ones use too
	bool GetPartBrowser(RE::GFxValue& a_menu, RE::GFxValue& a_out)
	{
		return a_menu.GetMember("detailBrowser", &a_out) && a_out.IsObject();
	}

	std::string Text(const RE::GFxValue& a_object, const char* a_name)
	{
		RE::GFxValue value;
		return a_object.GetMember(a_name, &value) && value.IsString() ? value.GetString() : "";
	}

	std::optional<double> Number(const RE::GFxValue& a_object, const char* a_name)
	{
		RE::GFxValue value;
		return a_object.GetMember(a_name, &value) && value.IsNumber() ? std::optional(value.GetNumber()) : std::nullopt;
	}

	bool IsPicking(RE::GFxValue& a_browser)
	{
		const auto kind = Text(a_browser, "kind");
		return kind == "part" || kind == "texture" || kind == "mask";
	}

	// Its paints and masks count from -1, for one that isn't in the list and for none, and ours from 0
	double FirstIndex(RE::GFxValue& a_browser)
	{
		return Text(a_browser, "kind") == "part" ? 0.0 : -1.0;
	}

	bool IsSculpting(RE::GFxValue& a_menu)
	{
		RE::GFxValue sculpt, session;
		return a_menu.GetMember("sculpt", &sculpt) && sculpt.IsObject() && sculpt.GetMember("session", &session) && session.IsBool() && session.GetBool();
	}
}

namespace OpenRaceMenuCompat
{
	bool IsActive() { return g_active; }
	bool IsPanelOpen() { return g_panelOpen; }
	bool IsPartsPanelOpen() { return g_partsOpen; }
	bool IsPartPickerOpen() { return g_partPicker; }
	bool IsColorOpen() { return g_colorOpen; }
	bool IsOnPresetsTab() { return g_onPresets; }
	bool TakesEscape() { return g_takesEscape; }

	bool GetMenu(RE::GFxMovieView* a_movie, RE::GFxValue& a_out)
	{
		return a_movie && a_movie->GetVariable(&a_out, "_root.OpenRaceMenu") && a_out.IsObject();
	}

	bool GetCamera(RE::GFxMovieView* a_movie, RE::GFxValue& a_out)
	{
		RE::GFxValue menu;
		return GetMenu(a_movie, menu) && menu.GetMember("camera", &a_out) && a_out.IsObject();
	}

	void Reset()
	{
		g_active      = false;
		g_panelOpen   = false;
		g_partsOpen   = false;
		g_partPicker  = false;
		g_colorOpen   = false;
		g_onPresets   = false;
		g_takesEscape = false;
	}

	int Update(RE::GFxValue& a_menu, bool a_ownPresets)
	{
		g_active = true;

		RE::GFxValue ready, mode;
		if (!a_menu.GetMember("ready", &ready) || !ready.IsBool() || !ready.GetBool() ||
			!a_menu.GetMember("mode", &mode) || !mode.IsNumber())
			return -1;
		const int tab = static_cast<int>(mode.GetNumber());

		RE::GFxValue modal, kind;
		const bool   hasModal = a_menu.GetMember("modal", &modal) && modal.IsObject();
		const std::string_view opened = hasModal && modal.GetMember("kind", &kind) && kind.IsString() ? kind.GetString() : "";
		g_partsOpen = opened == "details";
		RE::GFxValue browser;
		g_partPicker = g_partsOpen && GetPartBrowser(a_menu, browser) && IsPicking(browser);
		g_colorOpen = opened == "color";
		g_onPresets = tab == 1 && !hasModal;
		g_panelOpen = hasModal || (tab == 1 && !a_ownPresets);

		// A colour's own page, a level below the list
		RE::GFxValue list, depth, active;
		const bool   inSubPage = a_menu.GetMember("leftList", &list) && list.IsObject() &&
		                       list.GetMember("depth", &depth) && depth.IsNumber() && depth.GetNumber() > 0.0 &&
		                       list.Invoke("active", &active, nullptr, 0) && active.IsBool() && active.GetBool();
		g_takesEscape = g_panelOpen || (tab != 0 && !(tab == 1 && a_ownPresets)) || inSubPage;
		return tab;
	}

	// --- The menu ---

	bool IsRaceList(RE::GFxValue& a_menu)
	{
		RE::GFxValue model, category;
		return a_menu.GetMember("model", &model) && model.IsObject() && model.GetMember("category", &category) && category.IsString() &&
		       std::string_view(category.GetString()) == "race";
	}

	bool HasOpenDialog(RE::GFxValue& a_menu)
	{
		RE::GFxValue modal;
		return a_menu.GetMember("modal", &modal) && modal.IsObject();
	}

	bool GetListPanel(RE::GFxMovieView* a_movie, RE::GFxValue& a_out)
	{
		RE::GFxValue menu, ui, settings;
		return GetMenu(a_movie, menu) && menu.GetMember("ui", &ui) && ui.GetMember("settings", &settings) && settings.IsObject() && settings.GetMember("background", &a_out);
	}

	bool IsMouseOverUI(RE::GFxMovieView* a_movie)
	{
		RE::GFxValue menu, root, args[2], blocked;
		if (!GetMenu(a_movie, menu) || !a_movie->GetVariable(&root, "_root"))
			return false;
		root.GetMember("_xmouse", &args[0]);
		root.GetMember("_ymouse", &args[1]);
		return menu.Invoke("blocksCharacterLook", &blocked, args, 2) && blocked.IsBool() && blocked.GetBool();
	}

	void Refresh(RE::GFxMovieView* a_movie)
	{
		RE::GFxValue menu;
		if (GetMenu(a_movie, menu))
			menu.Invoke("refresh", nullptr, nullptr, 0);
	}

	void SetStatus(RE::GFxMovieView* a_movie, const std::string& a_text)
	{
		RE::GFxValue menu, text;
		if (!GetMenu(a_movie, menu))
			return;
		a_movie->CreateString(&text, a_text.c_str());
		menu.Invoke("status", nullptr, &text, 1);
	}

	int StepTab(RE::GFxValue& a_menu, int a_step)
	{
		RE::GFxValue step(static_cast<double>(a_step)), mode;
		return a_menu.Invoke("switchMode", nullptr, &step, 1) && a_menu.GetMember("mode", &mode) && mode.IsNumber() ? static_cast<int>(mode.GetNumber()) : -1;
	}

	void ShowBars(RE::GFxValue& a_menu, bool a_show)
	{
		RE::GFxValue ui, part;
		if (!a_menu.GetMember("ui", &ui))
			return;
		for (const char* name : { "bottom", "identity" }) {
			if (ui.GetMember(name, &part) && part.IsDisplayObject())
				part.SetMember("_visible", RE::GFxValue(a_show));
		}
	}

	// --- The camera and the light ---

	void SetZoomed(RE::GFxMovieView* a_movie, bool a_zoomed, bool a_shown)
	{
		RE::GFxValue camera;
		if (!GetCamera(a_movie, camera))
			return;
		camera.SetMember("zoomed", RE::GFxValue(a_zoomed));
		if (a_shown)
			camera.Invoke("render", nullptr, nullptr, 0);
	}

	void SetSecondary(RE::GFxMovieView* a_movie, bool a_secondary)
	{
		RE::GFxValue menu, camera, secondary;
		if (GetMenu(a_movie, menu) && GetCamera(a_movie, camera) && camera.GetMember("secondary", &secondary) &&
			(secondary.IsBool() && secondary.GetBool()) != a_secondary) {
			camera.SetMember("secondary", RE::GFxValue(a_secondary));
			menu.Invoke("bottomHints", nullptr, nullptr, 0);
		}
	}

	std::optional<bool> IsLightOn(RE::GFxMovieView* a_movie)
	{
		RE::GFxValue camera, isOn;
		if (!GetCamera(a_movie, camera) || !camera.GetMember("light", &isOn) || !isOn.IsBool())
			return std::nullopt;
		return isOn.GetBool();
	}

	void ToggleLight(RE::GFxMovieView* a_movie)
	{
		RE::GFxValue camera;
		if (GetCamera(a_movie, camera))
			camera.Invoke("toggleLight", nullptr, nullptr, 0);
	}

	// --- Race and sex ---

	bool IsLimited(RE::GFxValue& a_menu)
	{
		RE::GFxValue model, limited;
		return a_menu.GetMember("model", &model) && model.IsObject() && model.GetMember("limited", &limited) && limited.IsBool() && limited.GetBool();
	}

	bool IsChangingRace(RE::GFxValue& a_menu)
	{
		RE::GFxValue changing;
		return a_menu.GetMember("pendingRace", &changing) && changing.IsBool() && changing.GetBool();
	}

	bool ChangeRace(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, const std::vector<RE::TESRace*>& a_ranked)
	{
		RE::GFxValue model, races;
		if (!a_menu.GetMember("model", &model) || !model.IsObject() || !model.GetMember("races", &races) || !races.IsArray())
			return false;

		for (const auto* race : a_ranked) {
			for (std::uint32_t i = 0; i < races.GetArraySize(); ++i) {
				RE::GFxValue entry, form, index;
				if (!races.GetElement(i, &entry) || !entry.GetMember("formId", &form) || !form.IsNumber() ||
					static_cast<RE::FormID>(form.GetNumber()) != race->formID || !entry.GetMember("index", &index) || !index.IsNumber())
					continue;

				CallPart(a_menu, "colors", "clearTextureColors");
				if (!CallBridge(a_movie, a_menu, "game", "ChangeRace", { index.GetNumber(), -1.0 }))
					return false;
				a_menu.SetMember("pendingRace", RE::GFxValue(true));
				for (std::uint32_t j = 0; j < races.GetArraySize(); ++j) {
					RE::GFxValue other;
					if (races.GetElement(j, &other))
						other.SetMember("active", RE::GFxValue(j == i));
				}
				return true;
			}
		}
		return false;
	}

	bool ChangeSex(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, int a_sex)
	{
		RE::GFxValue presets, application, slider, callback, id;
		if (!a_menu.GetMember("presets", &presets) || !presets.IsObject() ||
			!presets.GetMember("application", &application) || !application.IsObject() ||
			!application.Invoke("sexSlider", &slider, nullptr, 0) || !slider.IsObject() ||
			!slider.GetMember("callback", &callback) || !callback.IsString() || !slider.GetMember("id", &id) || !id.IsNumber())
			return false;

		return CallBridge(a_movie, a_menu, "game", callback.GetString(), { static_cast<double>(a_sex), id.GetNumber() }) &&
		       SendEvent(a_movie, a_menu, "RSM_SliderChange", callback.GetString(), a_sex);
	}

	// --- Colours ---

	void ShowColorPicker(RE::GFxValue& a_menu, bool a_show)
	{
		RE::GFxValue ui, host;
		if (a_menu.GetMember("ui", &ui) && ui.GetMember("colorPickerHost", &host) && host.IsDisplayObject())
			host.SetMember("_visible", RE::GFxValue(a_show));
	}

	bool GetColorPicker(RE::GFxValue& a_menu, RE::GFxValue& a_picker)
	{
		// A movie of its own, loaded each time
		RE::GFxValue colors, ready;
		return a_menu.GetMember("colors", &colors) && colors.IsObject() && colors.Invoke("pickerView", &a_picker, nullptr, 0) && a_picker.IsObject() &&
		       a_picker.GetMember("ready", &ready) && ready.IsBool() && ready.GetBool();
	}

	std::optional<double> GetColorTint(RE::GFxValue& a_menu)
	{
		RE::GFxValue colors, tint, type;
		if (!a_menu.GetMember("colors", &colors) || !colors.IsObject() || !colors.GetMember("pickerTint", &tint) || !tint.IsObject() ||
			!tint.GetMember("type", &type) || !type.IsNumber())
			return std::nullopt;
		return type.GetNumber();
	}

	void SetColor(RE::GFxValue& a_picker, const RE::GFxValue& a_color, const std::optional<HueSat>& a_hueSat)
	{
		RE::GFxValue args[2] = { a_color, RE::GFxValue(false) };
		a_picker.Invoke("setColor", nullptr, args, 2);
		// It works these out from the colour, so ours go in after, for its changed() to draw
		if (a_hueSat) {
			a_picker.SetMember("hue", RE::GFxValue(a_hueSat->hue * 360.0));
			a_picker.SetMember("sat", RE::GFxValue(static_cast<double>(a_hueSat->sat)));
		}
		a_picker.Invoke("changed", nullptr, nullptr, 0);
	}

	std::optional<double> GetColor(RE::GFxValue& a_picker)
	{
		RE::GFxValue color;
		if (!a_picker.GetMember("color", &color) || !color.IsNumber())
			return std::nullopt;
		return color.GetNumber();
	}

	std::optional<HueSat> GetHueSat(RE::GFxValue& a_picker)
	{
		RE::GFxValue hue, sat;
		if (!a_picker.GetMember("hue", &hue) || !hue.IsNumber() || !a_picker.GetMember("sat", &sat) || !sat.IsNumber())
			return std::nullopt;
		return HueSat{ static_cast<float>(hue.GetNumber() / 360.0), static_cast<float>(sat.GetNumber()) };
	}

	void CloseColorPicker(RE::GFxValue& a_picker, bool a_accept)
	{
		a_picker.Invoke(a_accept ? "apply" : "cancel", nullptr, nullptr, 0);
	}

	// --- Parts ---

	std::optional<PartList> GetParts(RE::GFxValue& a_menu)
	{
		RE::GFxValue browser, items, tags;
		if (!GetPartBrowser(a_menu, browser) || !browser.GetMember("items", &items) || !items.IsArray())
			return std::nullopt;

		const double first = FirstIndex(browser);
		PartList     list;
		list.title    = Text(browser, "title");
		list.at       = Number(browser, "original").value_or(first) - first;
		list.tintType = Number(browser, "tintType").value_or(0.0);
		for (std::uint32_t i = 0; i < items.GetArraySize(); ++i) {
			RE::GFxValue item, cache, names;
			if (!items.GetElement(i, &item) || !item.IsObject())
				continue;
			const auto index = Number(item, "index");
			if (!index || *index < first)
				continue;
			auto& part = list.parts.emplace_back(static_cast<std::uint32_t>(*index - first), 0, Text(item, "name"), Text(item, "source"));
			if (item.GetMember("cache", &cache) && cache.IsObject()) {
				part.formID  = static_cast<RE::FormID>(Number(cache, "formId").value_or(0.0));
				part.texture = Text(cache, "path");
			}
			if (item.GetMember("tags", &names) && names.IsArray()) {
				for (std::uint32_t j = 0; j < names.GetArraySize(); ++j) {
					if (RE::GFxValue name; names.GetElement(j, &name) && name.IsString())
						part.tags.emplace_back(name.GetString());
				}
			}
		}
		if (list.parts.empty())
			return std::nullopt;
		if (browser.GetMember("tags", &tags) && tags.IsArray()) {
			for (std::uint32_t i = 0; i < tags.GetArraySize(); ++i) {
				if (RE::GFxValue tag; tags.GetElement(i, &tag) && tag.IsObject())
					list.tags.emplace_back(Text(tag, "name"), Text(tag, "label"));
			}
		}
		return list;
	}

	bool PreviewPart(RE::GFxValue& a_menu, std::uint32_t a_index, bool a_original)
	{
		RE::GFxValue browser, shown;
		if (!GetPartBrowser(a_menu, browser))
			return false;
		RE::GFxValue args[2]{ RE::GFxValue(a_index + FirstIndex(browser)), RE::GFxValue(a_original) };
		return browser.Invoke("applyPart", &shown, args, 2) && shown.IsBool() && shown.GetBool();
	}

	void ClosePartPicker(RE::GFxValue& a_menu, std::uint32_t a_index, bool a_accept)
	{
		RE::GFxValue browser, accept(a_accept);
		if (a_accept && GetPartBrowser(a_menu, browser))
			browser.SetMember("selected", RE::GFxValue(a_index + FirstIndex(browser)));
		a_menu.Invoke("closeDialog", nullptr, &accept, 1);  // which applies the one selected, or the original
		ShowBars(a_menu, true);
	}

	void ShowOwnPartPicker(RE::GFxValue& a_menu, std::uint32_t a_index)
	{
		RE::GFxValue browser;
		if (!GetPartBrowser(a_menu, browser))
			return;
		ShowBars(a_menu, true);
		browser.SetMember("selected", RE::GFxValue(a_index + FirstIndex(browser)));
		browser.Invoke("FUCK_origLoad", nullptr, nullptr, 0);
	}

	void ReopenPartPicker(RE::GFxValue& a_menu)
	{
		RE::GFxValue browser, slider;
		if (!GetPartBrowser(a_menu, browser))
			return;
		// Its list of textures stays as it was
		if (Text(browser, "kind") != "part") {
			a_menu.Invoke("closeDialog", nullptr, nullptr, 0);
			browser.Invoke("load", nullptr, nullptr, 0);
			return;
		}
		if (!browser.Invoke("slider", &slider, nullptr, 0) || !slider.IsObject())
			return;
		a_menu.Invoke("closeDialog", nullptr, nullptr, 0);
		browser.Invoke("open", nullptr, &slider, 1);
	}

	std::optional<PartColor> GetPartColor(RE::GFxValue& a_menu)
	{
		constexpr double TINT_TYPE_HAIR = 128.0;  // RaceMenuDefines.TINT_TYPE_HAIR

		RE::GFxValue browser, colors, slider, tint, editable;
		if (!g_partPicker || !GetPartBrowser(a_menu, browser) || !a_menu.GetMember("colors", &colors) || !colors.IsObject())
			return std::nullopt;

		std::optional<double> type, index;
		const auto            kind = Text(browser, "kind");
		if (kind == "part") {
			// Every part of a slider's the same type, so the first will do
			RE::GFxValue items, item, cache;
			if (!browser.GetMember("items", &items) || !items.IsArray())
				return std::nullopt;
			const RE::BGSHeadPart* headPart = nullptr;
			for (std::uint32_t i = 0; !headPart && i < items.GetArraySize(); ++i) {
				if (items.GetElement(i, &item) && item.IsObject() && item.GetMember("cache", &cache) && cache.IsObject())
					headPart = RE::TESForm::LookupByID<RE::BGSHeadPart>(static_cast<RE::FormID>(Number(cache, "formId").value_or(0.0)));
			}
			using Type = RE::BGSHeadPart::HeadPartType;
			if (!headPart || (headPart->type != Type::kHair && headPart->type != Type::kFacialHair && headPart->type != Type::kEyebrows))
				return std::nullopt;
			type  = TINT_TYPE_HAIR;
			index = 0.0;
		} else if (kind == "texture" && browser.GetMember("tint", &tint) && tint.IsObject()) {
			type  = Number(tint, "type");
			index = Number(tint, "index");
		} else if (kind == "mask" && browser.Invoke("slider", &slider, nullptr, 0) && slider.IsObject()) {
			type  = Number(browser, "tintType");
			index = Number(slider, "value");  // -1 for none, which has no colour
		}
		if (!type || !index || *index < 0.0)
			return std::nullopt;

		// Asked for again each time, as its list's replaced whenever RaceMenu's script answers
		PartColor    part{ {}, *type, *index, 0, 0 };
		RE::GFxValue args[2]{ RE::GFxValue(*type), RE::GFxValue(*index) };
		if (!colors.Invoke("findTint", &part.tint, args, 2) || !part.tint.IsObject() ||
			!colors.Invoke("editable", &editable, &part.tint, 1) || !editable.IsBool() || !editable.GetBool())
			return std::nullopt;
		const auto color = [&](const char* a_name) {
			return static_cast<std::uint32_t>(static_cast<std::int64_t>(Number(part.tint, a_name).value_or(0.0)));
		};
		part.argb = color("color");
		part.glow = color("glow");
		return part;
	}

	void SetPartColor(RE::GFxValue& a_menu, const PartColor& a_part, std::uint32_t a_argb, bool a_glow)
	{
		constexpr double FACE_TINT_TYPES = 15.0;
		constexpr double MAX_TINTS       = 15.0;

		RE::GFxValue colors, count;
		if (!a_menu.GetMember("colors", &colors) || !colors.IsObject())
			return;
		// Its limit on face tints, without its message, which would close the picker
		if (a_part.type < FACE_TINT_TYPES && (a_part.argb >> 24) == 0 && (a_argb >> 24) != 0 &&
			colors.Invoke("tintCount", &count, nullptr, 0) && count.IsNumber() && count.GetNumber() >= MAX_TINTS)
			return;

		RE::GFxValue args[3]{ a_part.tint, RE::GFxValue(static_cast<double>(static_cast<std::int32_t>(a_argb))), RE::GFxValue(a_glow) };
		if (!a_glow)
			colors.Invoke("rememberTextureColor", nullptr, args, 2);  // kept for the next texture, as with one from its own picker
		colors.Invoke("applyTintColor", nullptr, args, 3);
	}

	// --- Presets ---

	void ShowPresetBrowser(RE::GFxValue& a_menu, bool a_show)
	{
		CallPart(a_menu, "presetBrowser", a_show ? "open" : "close");
	}

	bool IsLoadingPreset(RE::GFxValue& a_menu)
	{
		RE::GFxValue presets, sync, application, pending;
		return a_menu.GetMember("presets", &presets) && presets.IsObject() &&
		       ((presets.GetMember("sync", &sync) && sync.IsObject()) ||
				   (presets.GetMember("application", &application) && application.IsObject() &&
					   application.GetMember("pending", &pending) && pending.IsObject()));
	}

	bool IsSyncing(RE::GFxValue& a_menu)
	{
		RE::GFxValue presets, sync;
		return a_menu.GetMember("presets", &presets) && presets.IsObject() && presets.GetMember("sync", &sync) && sync.IsObject();
	}

	bool ApplyPreset(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, const std::string& a_path)
	{
		RE::GFxValue presets, sync, data, name;
		if (!a_menu.GetMember("presets", &presets) || !presets.IsObject())
			return false;

		a_menu.Invoke("flush", nullptr, nullptr, 0);
		CallPart(a_menu, "colors", "clearTextureColors");
		CallPart(a_menu, "sculpt", "leave");
		a_movie->CreateObject(&data);
		if (!SKEE64Compat::CallCharGen(a_movie, "LoadPreset", a_path, &data))
			return false;
		SendEvent(a_movie, a_menu, "RSM_RequestTintSave");

		// Holds off its own loads and saves until the sliders are back
		a_movie->CreateObject(&sync);
		a_movie->CreateString(&name, fs::path(a_path).filename().string().c_str());
		sync.SetMember("name", name);
		sync.SetMember("data", data);
		presets.SetMember("sync", sync);
		return true;
	}

	void FinishPreset(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu)
	{
		RE::GFxValue presets, sync, data;
		if (!a_menu.GetMember("presets", &presets) || !presets.IsObject() || !presets.GetMember("sync", &sync))
			return;
		CallBridge(a_movie, a_menu, "nativeCall", "ReloadSliders");
		SendEvent(a_movie, a_menu, "RSM_RequestTintLoad");
		if (sync.GetMember("data", &data))
			CallPart(a_menu, "colors", "applyPreset", &data, 1);
		presets.Invoke("cancelSync", nullptr, nullptr, 0);
		a_menu.Invoke("publishReadiness", nullptr, nullptr, 0);
	}

	// --- Heads ---

	bool ImportHead(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu, const std::string& a_path)
	{
		RE::GFxValue charGen, sculpt, size, width, destination;
		if (!SKEE64Compat::GetCharGen(a_movie, charGen) || !a_menu.GetMember("sculpt", &sculpt) || !sculpt.IsObject())
			return false;

		// Its sculpting keeps the meshes from its Sculpt tab to this one. Without it they're made for the import alone, and let go of after
		const bool sculpting = IsSculpting(a_menu);
		const auto finish    = [&](bool a_result) {
			if (!sculpting)
				charGen.Invoke("ReleaseMorphEditor", nullptr, nullptr, 0);
			return a_result;
		};
		if (!sculpting && (!charGen.Invoke("CreateMorphEditor", &size, nullptr, 0) || !size.IsObject() ||
							  !size.GetMember("width", &width) || !width.IsNumber() || width.GetNumber() <= 0.0))
			return finish(false);
		if (!charGen.Invoke("GetMeshes", &destination, nullptr, 0) || !destination.IsArray() || destination.GetArraySize() == 0)
			return finish(false);
		sculpt.SetMember("meshes", destination);

		if (a_path.empty()) {
			sculpt.Invoke("importHead", nullptr, nullptr, 0);
		} else {
			auto file = a_path.substr(sizeof("Data\\") - 1);
			std::ranges::replace(file, '\\', '/');
			RE::GFxValue source, pick, path, name;
			a_movie->CreateString(&path, file.c_str());
			if (charGen.Invoke("ImportHead", &source, &path, 1) && source.IsArray() && SKEE64Compat::ImportMatchedHead(a_movie, destination, source))
				return finish(true);
			charGen.Invoke("ReleaseImportedHead", nullptr, nullptr, 0);

			a_movie->CreateObject(&pick);
			a_movie->CreateString(&name, fs::path(file).filename().string().c_str());
			pick.SetMember("path", path);
			pick.SetMember("name", name);
			sculpt.Invoke("readHead", nullptr, &pick, 1);
		}
		return HasOpenDialog(a_menu) || finish(false);
	}

	void ReleaseHeadImport(RE::GFxMovieView* a_movie)
	{
		RE::GFxValue menu, charGen;
		if (GetMenu(a_movie, menu) && !IsSculpting(menu) && SKEE64Compat::GetCharGen(a_movie, charGen))
			charGen.Invoke("ReleaseMorphEditor", nullptr, nullptr, 0);
	}

	// --- Hooks ---

	void InstallHooks(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu)
	{
		RE::GFxValue camera, original;
		if (a_menu.HasMember("FUCK_HooksApplied") || !a_menu.GetMember("camera", &camera) || !camera.IsObject())
			return;

		class ZoomHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params&) override { RaceCamera::GetSingleton()->ToggleQuickZoom(); }
		};
		RE::GFxValue zoom;
		a_movie->CreateFunction(&zoom, new ZoomHandler());
		camera.SetMember("toggleZoom", zoom);

		// Ctrl is FUCK's camera modifier, and Sneak by default, which is the light's key here
		if (camera.GetMember("toggleLight", &original) && original.IsObject()) {
			class LightHandler : public RE::GFxFunctionHandler
			{
			public:
				void Call(Params& a_params) override
				{
					if (FUCK::GetInputDevice() != FUCK::InputDevice::kGamepad && FUCK::IsModifierPressed(FUCK::Modifier::kCtrl))
						return;
					if (a_params.thisPtr)
						a_params.thisPtr->Invoke("FUCK_origToggleLight", a_params.retVal, a_params.args, a_params.argCount);
				}
			};
			camera.SetMember("FUCK_origToggleLight", original);
			RE::GFxValue light;
			a_movie->CreateFunction(&light, new LightHandler());
			camera.SetMember("toggleLight", light);
		}

		// Its camera tab goes to our controls, as RaceMenu's does, without its list of offsets or its own moves
		class CameraRenderHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				RE::GFxValue menu, ui, settings;
				if (a_params.thisPtr && a_params.thisPtr->GetMember("menu", &menu) && menu.GetMember("ui", &ui) && ui.GetMember("settings", &settings))
					settings.SetMember("_visible", RE::GFxValue(false));
			}
		};
		class CameraKeyHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				constexpr std::array KEYS{ "up"sv, "down"sv, "left"sv, "right"sv, "enter"sv, "tab"sv, "gamepad_A"sv, "gamepad_B"sv };

				RE::GFxValue nav;
				const bool   isNav = a_params.argCount > 0 && a_params.args[0].GetMember("navEquivalent", &nav) && nav.IsString() &&
				                   std::ranges::contains(KEYS, std::string_view(nav.GetString()));
				const std::string_view control = a_params.argCount > 1 && a_params.args[1].IsString() ? a_params.args[1].GetString() : "";
				if (a_params.retVal)
					*a_params.retVal = RE::GFxValue(isNav || control == "Activate" || control == "Sprint");
			}
		};
		class CameraResetHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params&) override { RaceCamera::GetSingleton()->ResetOffsets(); }
		};
		class NothingHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params&) override {}
		};
		const auto replace = [&](const char* a_method, RE::GFxFunctionHandler* a_handler) {
			RE::GFxValue function;
			a_movie->CreateFunction(&function, a_handler);
			camera.SetMember(a_method, function);
		};
		replace("render", new CameraRenderHandler());
		replace("handleKey", new CameraKeyHandler());
		replace("reset", new CameraResetHandler());
		replace("zoom", new NothingHandler());

		// The inventory's button on its Sliders and Camera tabs
		class BottomHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				if (!a_params.thisPtr)
					return;
				a_params.thisPtr->Invoke("FUCK_origBottomHints", a_params.retVal, a_params.args, a_params.argCount);

				RE::GFxValue ui, bottom, panel, platform, mode;
				if (!a_params.thisPtr->GetMember("ui", &ui) || !ui.GetMember("bottom", &bottom) || !bottom.GetMember("buttonPanel", &panel) || !panel.IsObject())
					return;
				const bool isKeyboard = a_params.thisPtr->GetMember("platform", &platform) && platform.IsNumber() && platform.GetNumber() == 0.0;
				const bool isTab      = a_params.thisPtr->GetMember("mode", &mode) && mode.IsNumber() && (mode.GetNumber() == 0.0 || mode.GetNumber() == 2.0);
				RaceInventory::AddToBar(a_params.movie, *a_params.thisPtr, panel, isKeyboard && isTab && !HasOpenDialog(*a_params.thisPtr));
			}
		};
		Wrap(a_movie, a_menu, "bottomHints", "FUCK_origBottomHints", new BottomHandler());

		// Its bottom bar without the light too. The control is what tells it apart, as the text is translated by now
		if (a_menu.GetMember("addHint", &original) && original.IsObject()) {
			class HintHandler : public RE::GFxFunctionHandler
			{
			public:
				void Call(Params& a_params) override
				{
					RE::GFxValue controls, name;
					const bool   isLight = a_params.argCount > 1 && a_params.args && a_params.args[1].IsObject() &&
					                     a_params.args[1].GetMember("controls", &controls) && controls.IsObject() &&
					                     controls.GetMember("name", &name) && name.IsString() && std::string_view(name.GetString()) == "Sneak";
					const bool   isPad = FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad;
					if (isLight && !isPad)
						return;

					// The camera tab's buttons as they are for our controls there, where B no longer goes back
					RE::GFxValue mode, keyCode;
					if (isPad && a_params.thisPtr && a_params.thisPtr->GetMember("mode", &mode) && mode.IsNumber() && mode.GetNumber() == 2.0 &&
						controls.IsObject()) {
						constexpr double PAD_L3 = 272.0, PAD_LB = 274.0, PAD_B = 277.0;

						const std::string_view control = name.IsString() ? name.GetString() : "";
						if (control == "Cancel")
							return;
						const bool isSecondary = controls.GetMember("keyCode", &keyCode) && keyCode.IsNumber() && keyCode.GetNumber() == PAD_L3;
						if (isSecondary || control == "Wait") {
							RE::GFxValue shown;
							a_params.movie->CreateObject(&shown);
							shown.SetMember("keyCode", RE::GFxValue(isSecondary ? PAD_LB : PAD_B));
							a_params.args[1].SetMember("controls", shown);
						}
					}
					if (a_params.thisPtr)
						a_params.thisPtr->Invoke("FUCK_origAddHint", a_params.retVal, a_params.args, a_params.argCount);
				}
			};
			a_menu.SetMember("FUCK_origAddHint", original);
			RE::GFxValue hint;
			a_movie->CreateFunction(&hint, new HintHandler());
			a_menu.SetMember("addHint", hint);
			a_menu.Invoke("bottomHints", nullptr, nullptr, 0);
		}

		// Its race list without the description and skills, and as long as its other lists
		class RaceRowsHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				constexpr double MAX_ROWS = 20.0;

				if (!a_params.thisPtr)
					return;
				if (a_params.retVal && a_params.argCount > 0 && a_params.args[0].IsNumber() && RaceWidget::GetSingleton()->IsRaceStatsHidden() &&
					IsRaceList(*a_params.thisPtr))
					*a_params.retVal = RE::GFxValue(std::clamp(a_params.args[0].GetNumber(), 1.0, MAX_ROWS));
				else
					a_params.thisPtr->Invoke("FUCK_origRaceRowCount", a_params.retVal, a_params.args, a_params.argCount);
			}
		};
		class RaceDescriptionHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				if (!a_params.thisPtr)
					return;
				if (a_params.argCount > 1 && RaceWidget::GetSingleton()->IsRaceStatsHidden() && IsRaceList(*a_params.thisPtr)) {
					RE::GFxValue args[2];  // no race, which hides them
					args[0].SetUndefined();
					args[1] = a_params.args[1];
					a_params.thisPtr->Invoke("FUCK_origRenderRaceDescription", a_params.retVal, args, 2);
				} else {
					a_params.thisPtr->Invoke("FUCK_origRenderRaceDescription", a_params.retVal, a_params.args, a_params.argCount);
				}
			}
		};
		Wrap(a_movie, a_menu, "raceRowCount", "FUCK_origRaceRowCount", new RaceRowsHandler());
		Wrap(a_movie, a_menu, "renderRaceDescription", "FUCK_origRenderRaceDescription", new RaceDescriptionHandler());
		if (RaceWidget::GetSingleton()->IsRaceStatsHidden())
			a_menu.Invoke("refresh", nullptr, nullptr, 0);

		a_menu.SetMember("FUCK_HooksApplied", RE::GFxValue(true));
	}

	void InstallPresetHooks(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu)
	{
		RE::GFxValue browser, open;
		if (!a_menu.GetMember("presetBrowser", &browser) || !browser.IsObject() || browser.HasMember("FUCK_origOpen") ||
			!browser.GetMember("open", &open) || !open.IsObject())
			return;

		// Its browser never loads while ours stands in, as it goes on building previews in the background
		class OpenHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				if (a_params.thisPtr && !RacePresets::GetSingleton()->ReplacesPanel())
					a_params.thisPtr->Invoke("FUCK_origOpen", a_params.retVal, a_params.args, a_params.argCount);
			}
		};

		// Its own loads stay on the tab after
		class ReloadHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				if (!a_params.thisPtr)
					return;
				g_keepTab = true;
				a_params.thisPtr->Invoke("FUCK_origReloadSliders", a_params.retVal, a_params.args, a_params.argCount);
				g_keepTab = false;
			}
		};
		class ModeHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				if (a_params.thisPtr && !g_keepTab)
					a_params.thisPtr->Invoke("FUCK_origSetMode", a_params.retVal, a_params.args, a_params.argCount);
			}
		};

		Wrap(a_movie, browser, "open", "FUCK_origOpen", new OpenHandler());
		Wrap(a_movie, a_menu, "setMode", "FUCK_origSetMode", new ModeHandler());
		if (RE::GFxValue presets; a_menu.GetMember("presets", &presets) && presets.IsObject())
			Wrap(a_movie, presets, "reloadSliders", "FUCK_origReloadSliders", new ReloadHandler());
	}

	void InstallColorHooks(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu)
	{
		RE::GFxValue colors;
		if (!a_menu.GetMember("colors", &colors) || !colors.IsObject() || colors.HasMember("FUCK_origColorApply"))
			return;

		// While ours stands in, only accept and cancel get through, as its other keys would move sliders that can't be seen
		class InputHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				auto* picker = RaceColorPicker::GetSingleton();
				if (!picker->IsStandingIn()) {
					if (a_params.thisPtr)
						a_params.thisPtr->Invoke("FUCK_origColorInput", a_params.retVal, a_params.args, a_params.argCount);
					return;
				}
				if (a_params.retVal)
					*a_params.retVal = RE::GFxValue(true);
				if (a_params.argCount < 1 || FUCK::IsAnyItemActive())
					return;

				const auto text = [&](const char* a_name, RE::GFxValue& a_value) -> std::string_view {
					return a_params.args[0].GetMember(a_name, &a_value) && a_value.IsString() ? a_value.GetString() : "";
				};
				RE::GFxValue value, nav, control;
				if (text("value", value) != "keyDown")
					return;

				constexpr double KEY_TAB = 9.0, KEY_ENTER = 13.0, KEY_ESC = 27.0;

				const double           code    = a_params.argCount > 1 && a_params.args[1].IsNumber() ? a_params.args[1].GetNumber() : 0.0;
				const std::string_view navName = text("navEquivalent", nav);
				if (code == KEY_TAB || code == KEY_ESC || navName == "tab" || navName == "escape" || navName == "gamepad_B" || navName == "escape-gamepad_B")
					picker->Answer(false);
				else if (code == KEY_ENTER || navName == "enter" || navName == "gamepad_A" || navName == "enter-gamepad_A" ||
				         text("ormControl", control) == "Activate")
					picker->Answer(true);
			}
		};

		// Accepted colours for the recent row, whichever picker they came from
		class ApplyHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				if (a_params.argCount > 0 && a_params.args[0].IsNumber())
					RaceColorPicker::GetSingleton()->KeepRecent(a_params.args[0].GetNumber());
				if (a_params.thisPtr)
					a_params.thisPtr->Invoke("FUCK_origColorApply", a_params.retVal, a_params.args, a_params.argCount);
			}
		};

		Wrap(a_movie, colors, "handleInput", "FUCK_origColorInput", new InputHandler());
		Wrap(a_movie, colors, "onColorApply", "FUCK_origColorApply", new ApplyHandler());
	}

	void InstallPartHooks(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu)
	{
		RE::GFxValue browser;
		if (!GetPartBrowser(a_menu, browser) || browser.HasMember("FUCK_origLoad"))
			return;

		// Its list is made by now. Only its panel's left to load, which would go on building previews behind ours
		class LoadHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				if (!a_params.thisPtr)
					return;
				RE::GFxValue menu, ui, modal, kind;
				if (!RaceSettings::GetSingleton()->widget.replaceOpenParts || !IsPicking(*a_params.thisPtr) ||
					!a_params.thisPtr->GetMember("menu", &menu) || !menu.IsObject() || !menu.GetMember("ui", &ui)) {
					a_params.thisPtr->Invoke("FUCK_origLoad", a_params.retVal, a_params.args, a_params.argCount);
					return;
				}

				a_params.movie->CreateObject(&modal);
				a_params.movie->CreateString(&kind, "details");
				modal.SetMember("kind", kind);
				menu.SetMember("modal", modal);
				for (const char* name : { "settings", "navigation", "details", "dialog" }) {
					if (RE::GFxValue part; ui.GetMember(name, &part) && part.IsDisplayObject())
						part.SetMember("_visible", RE::GFxValue(false));
				}
				ShowBars(menu, false);
				RacePartPicker::GetSingleton()->AskForOpen();
			}
		};

		Wrap(a_movie, browser, "load", "FUCK_origLoad", new LoadHandler());
	}
}
