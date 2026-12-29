#include "RACE-PartPicker.h"

#include "API/IconsFontAwesome6.h"

#include "RACE-ColorPicker.h"
#include "RACE-Compat.h"
#include "RACE-Inputs.h"
#include "RACE-OpenRaceMenu.h"
#include "RACE-PartPictures.h"
#include "RACE-Settings.h"
#include "RACE-Widget.h"

// Glaze's reflection needs external linkage on MSVC.
namespace PartTagJson
{
	struct TagLabel
	{
		std::string name;
		std::string label;

		// MSVC can instantiate the variant's comparison while compiling Glaze's reader.
		auto operator<=>(const TagLabel&) const = default;
	};

	struct TagLabels
	{
		struct PartType
		{
			std::uint32_t                                    type = 0;
			std::vector<std::variant<std::string, TagLabel>> tags;
		};
		std::vector<PartType> parts;
	};
}

namespace
{
	namespace PanelKeys = RACE::Keys::Panels;

	constexpr double kEntrySlider = 2.0;    // RaceMenuDefines ENTRY_TYPE_SLIDER
	constexpr double kTintHair    = 128.0;  // RaceMenuDefines TINT_TYPE_HAIR

	// In seconds
	constexpr double kPreviewGap   = 0.12;              // between previews, so holding a direction doesn't rebuild the head every frame
	constexpr double kSettle       = 0.25;              // after opening before a press counts, as the one that opened it may still be down
	// Give the picker's quick fade 150 ms before ShowRacePanel brings RaceMenu's panel back. Allow another 600 ms before measuring it
	constexpr double kPickerOut    = 0.15;
	constexpr double kPanelReturns = kPickerOut + 0.6;

	std::string Lower(std::string a_text)
	{
		std::ranges::transform(a_text, a_text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return a_text;
	}

	bool CallGame(RE::GFxMovieView* a_movie, const std::string& a_method, std::initializer_list<double> a_params)
	{
		RE::GFxValue delegate;
		if (!a_movie || !a_movie->GetVariable(&delegate, "_global.gfx.io.GameDelegate") || !delegate.IsObject())
			return false;

		RE::GFxValue args[2];
		a_movie->CreateString(&args[0], a_method.c_str());
		a_movie->CreateArray(&args[1]);
		for (const double param : a_params)
			args[1].PushBack(RE::GFxValue(param));
		return delegate.Invoke("call", nullptr, args, 2);
	}

	constexpr const char* kHiddenClips[] = { "racePanel", "bottomBar", "modeSelect" };

	// Re-hide RaceMenu's clips after each movie update while the picker is open. A later Scaleform fade can set _visible again
	void HoldRaceMenuPanelsHidden(RE::GFxValue& a_menuInstance)
	{
		for (const char* name : kHiddenClips) {
			RE::GFxValue clip, visible;
			if (a_menuInstance.GetMember(name, &clip) && clip.IsDisplayObject() && clip.GetMember("_visible", &visible) && visible.IsBool() &&
				visible.GetBool()) {
				clip.SetMember("_visible", RE::GFxValue(false));
				clip.SetMember("_alpha", RE::GFxValue(0.0));
			}
		}

		// Use itemDescriptor.toggle(false) to stop the part-name fade as RaceMenu normally does. The list can still name the old
		// slider value while the picker previews a different part
		RE::GFxValue descriptor, visible;
		if (a_menuInstance.GetMember("itemDescriptor", &descriptor) && descriptor.IsDisplayObject() && descriptor.GetMember("_visible", &visible) &&
			visible.IsBool() && visible.GetBool()) {
			RE::GFxValue off(false);
			if (!descriptor.Invoke("toggle", nullptr, &off, 1))
				descriptor.SetMember("_visible", off);
		}
	}

	// Use RaceMenu's ShowRacePanel, ShowBottomBar and ShowModeSwitcher to keep Scaleform's input state in step.
	// When hiding, stop their tweens so the clips go away immediately
	void ShowRaceMenuPanels(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, bool a_show)
	{
		RE::GFxValue show(a_show);
		a_menuInstance.Invoke("ShowRacePanel", nullptr, &show, 1);
		a_menuInstance.Invoke("ShowBottomBar", nullptr, &show, 1);
		a_menuInstance.Invoke("ShowModeSwitcher", nullptr, &show, 1);
		if (a_show)
			return;

		RE::GFxValue tweens;
		const bool   haveTweens = a_movie && a_movie->GetVariable(&tweens, "_global.com.greensock.TweenLite") && tweens.IsObject();
		for (const char* name : kHiddenClips) {
			RE::GFxValue clip;
			if (haveTweens && a_menuInstance.GetMember(name, &clip) && clip.IsDisplayObject())
				tweens.Invoke("killTweensOf", nullptr, &clip, 1);
		}
		HoldRaceMenuPanelsHidden(a_menuInstance);
	}

	// The game's race menu, as SKSE lays it out, the same on 1.5.97 and later: seven head part lists, one per kind (hairline, head,
	// eyes, hair, beard, scars, brows), which the vanilla sliders step through, then each race's sliders for each sex
	struct MenuSlider
	{
		float         min;
		float         max;
		float         value;
		float         interval;
		std::uint32_t filterFlag;
		std::uint32_t type;  // 0 a head part, chosen from headParts[index]
		const char*   name;
		char          callback[260];
		std::uint32_t index;
		std::uint32_t id;
		std::uint32_t unk12C;
		std::uint32_t unk130;
		std::uint8_t  unk134;
		std::uint8_t  pad135[3];
	};
	static_assert(sizeof(MenuSlider) == 0x138);
	static_assert(offsetof(MenuSlider, index) == 0x124);

	struct RaceSliders
	{
		RE::TESRace*             race;
		RE::BSTArray<MenuSlider> sliders;
		std::uint32_t            unk20;
		std::uint32_t            pad24;
	};
	static_assert(sizeof(RaceSliders) == 0x28);

	constexpr std::uint32_t  kHeadPartLists  = 7;      // the game's kinds of head part, each with a list
	constexpr std::uint32_t  kKindHair       = 3;
	constexpr std::uint32_t  kKindBeard      = 4;
	constexpr std::uint32_t  kKindBrows      = 6;
	constexpr std::ptrdiff_t kSliderDataAt   = 0x100;  // from the menu's own data, 0x140 in the menu
	constexpr std::ptrdiff_t kRaceIndexAt    = 0x148;  // 0x188 in the menu
	constexpr std::uint32_t  kTypeHeadPart   = 0;
	constexpr std::uint32_t  kSaneListLength = 0x10000;

	// The menu's own data, where the head part lists start
	std::byte* MenuData(RE::RaceSexMenu* a_menu) { return &REL::RelocateMember<std::byte>(a_menu, 0x40, 0x50); }

	// The game's slider behind a slider ID, for the player's sex and race
	const MenuSlider* GameSlider(RE::RaceSexMenu* a_menu, double a_sliderID)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* npc    = player ? player->GetActorBase() : nullptr;
		if (!a_menu || !npc || a_sliderID < 0.0)
			return nullptr;

		auto*       data       = MenuData(a_menu);
		auto*       sliderData = reinterpret_cast<RE::BSTArray<RaceSliders>*>(data + kSliderDataAt);
		const auto  raceIndex  = *reinterpret_cast<const std::uint32_t*>(data + kRaceIndexAt);
		const auto  sliderID   = static_cast<std::uint32_t>(a_sliderID);
		const auto& races      = sliderData[npc->IsFemale() ? 1 : 0];
		if (races.size() > kSaneListLength || raceIndex >= races.size())
			return nullptr;
		const auto& sliders = races[raceIndex].sliders;
		if (sliders.size() > kSaneListLength || sliderID >= sliders.size())
			return nullptr;
		return &sliders[sliderID];
	}

	// The list a slider steps through, and which kind it is, or none when it isn't one of the vanilla head part sliders
	const RE::BSTArray<RE::BGSHeadPart*>* PartList(RE::RaceSexMenu* a_menu, double a_sliderID, std::uint32_t* a_kind = nullptr)
	{
		const auto* slider = GameSlider(a_menu, a_sliderID);
		if (!slider || slider->type != kTypeHeadPart || slider->index >= kHeadPartLists)
			return nullptr;

		const auto* list = &reinterpret_cast<RE::BSTArray<RE::BGSHeadPart*>*>(MenuData(a_menu))[slider->index];
		if (list->empty() || list->size() > kSaneListLength)
			return nullptr;
		if (a_kind)
			*a_kind = slider->index;
		return list;
	}

	// Older RaceMenu builds expose sliders such as Face Part and Mouth Part among their morph sliders.
	// GetSliderData resolves parts starting at step 1. Step 0 is the race's default
	struct RaceMenuParts
	{
		std::vector<std::pair<std::uint32_t, RE::BGSHeadPart*>> parts;                  // original slider step, even when a lookup fails
		RE::BGSHeadPart*                                        defaultPart = nullptr;  // slider value 0
	};

	constexpr std::uint32_t kRaceMenuSliderOffset = 200;  // its morph sliders' indices start here
	constexpr double        kRaceMenuPartSlider   = 2.0;  // GetSliderData's subType for a head part slider

	// RaceMenu's part at a step of one of its sliders, or none
	RE::BGSHeadPart* RaceMenuPartAt(RE::GFxValue& a_charGen, double a_sliderID, double a_step)
	{
		RE::GFxValue args[2]{ RE::GFxValue(a_sliderID), RE::GFxValue(a_step) }, data, subType, formId;
		if (!a_charGen.Invoke("GetSliderData", &data, args, 2) || !data.IsObject() || !data.GetMember("subType", &subType) || !subType.IsNumber() ||
			subType.GetNumber() != kRaceMenuPartSlider || !data.GetMember("formId", &formId) || !formId.IsNumber())
			return nullptr;
		return RE::TESForm::LookupByID<RE::BGSHeadPart>(static_cast<RE::FormID>(formId.GetNumber()));
	}

	// In probe mode, use step 1 to identify a supported slider without reading the whole list
	std::optional<RaceMenuParts> RaceMenuPartList(RE::RaceSexMenu* a_menu, RE::GFxMovieView* a_movie, double a_sliderID, bool a_probe = false)
	{
		const auto*  slider = GameSlider(a_menu, a_sliderID);
		RE::GFxValue charGen;
		if (!slider || !a_movie || slider->index < kRaceMenuSliderOffset || slider->interval != 1.0f || slider->min != 0.0f || slider->max < 1.0f ||
			slider->max > static_cast<float>(kSaneListLength) || !a_movie->GetVariable(&charGen, "_global.skse.plugins.CharGen") || !charGen.IsObject() ||
			!charGen.HasMember("GetSliderData"))
			return std::nullopt;

		RaceMenuParts result;
		auto*         first = RaceMenuPartAt(charGen, a_sliderID, 1.0);
		if (!first)
			return std::nullopt;
		if (a_probe)
			return result;

		const auto steps = static_cast<std::uint32_t>(slider->max);
		result.parts.reserve(steps);
		result.parts.emplace_back(1, first);
		for (std::uint32_t step = 2; step <= steps; ++step) {
			if (auto* part = RaceMenuPartAt(charGen, a_sliderID, step))
				result.parts.emplace_back(step, part);
		}

		// Step 0, the default, which GetSliderData doesn't name: the race's own part of the type, or for a type the game doesn't have,
		// the playable part of it without a model, as RaceMenu takes them
		const auto type   = static_cast<std::uint32_t>(first->type.get());
		auto*      player = RE::PlayerCharacter::GetSingleton();
		auto*      npc    = player ? player->GetActorBase() : nullptr;
		auto*      race   = player ? player->GetRace() : nullptr;
		if (npc && race && type < kHeadPartLists) {
			if (auto* face = race->faceRelatedData[npc->IsFemale() ? RE::SEXES::kFemale : RE::SEXES::kMale]; face && face->headParts) {
				for (auto* part : *face->headParts) {
					if (part && static_cast<std::uint32_t>(part->type.get()) == type)
						result.defaultPart = part;
				}
			}
		} else if (npc && race) {
			using Flag        = RE::BGSHeadPart::Flag;
			const bool female = npc->IsFemale();
			for (auto* part : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::BGSHeadPart>()) {
				const char* model = part ? part->GetModel() : nullptr;
				if (part && static_cast<std::uint32_t>(part->type.get()) == type && (!model || !*model) && part->flags.all(Flag::kPlayable) &&
					!part->flags.any(Flag::kIsExtraPart) && part->flags.all(female ? Flag::kFemale : Flag::kMale) && part->validRaces &&
					part->validRaces->HasForm(race))
					result.defaultPart = part;
			}
		}
		return result;
	}

	bool IsSliderEntry(RE::GFxValue& a_entry, double* a_sliderID = nullptr)
	{
		RE::GFxValue type, sliderID;
		if (!a_entry.IsObject() || !a_entry.GetMember("type", &type) || !type.IsNumber() || type.GetNumber() != kEntrySlider ||
			!a_entry.GetMember("sliderID", &sliderID) || !sliderID.IsNumber())
			return false;
		if (a_sliderID)
			*a_sliderID = sliderID.GetNumber();
		return true;
	}

	// Put RaceMenu's "$Key" labels through a hidden Scaleform text field so the game translates them as it does for the slider list.
	// FUCK's translator holds its plugins' keys
	std::string TranslateLabel(RE::GFxMovieView* a_movie, const std::string& a_text)
	{
		if (!a_movie || !a_text.starts_with('$'))
			return a_text;

		RE::GFxValue field;
		constexpr auto fieldPath = "_root.FUCK_RACE_translate";
		if (!a_movie->GetVariable(&field, fieldPath) || !field.IsDisplayObject()) {
			RE::GFxValue root, depth;
			if (!a_movie->GetVariable(&root, "_root") || !root.IsDisplayObject() || !root.Invoke("getNextHighestDepth", &depth, nullptr, 0))
				return a_text;
			RE::GFxValue args[6];
			a_movie->CreateString(&args[0], "FUCK_RACE_translate");
			args[1] = depth;
			args[2] = RE::GFxValue(0.0);
			args[3] = RE::GFxValue(0.0);
			args[4] = RE::GFxValue(1.0);
			args[5] = RE::GFxValue(1.0);
			if (!root.Invoke("createTextField", nullptr, args, 6) ||
				!a_movie->GetVariable(&field, fieldPath) || !field.IsDisplayObject())
				return a_text;
			field.SetMember("_visible", RE::GFxValue(false));
		}

		RE::GFxValue text;
		a_movie->CreateString(&text, a_text.c_str());
		field.SetMember("text", text);
		RE::GFxValue translated;
		return field.GetMember("text", &translated) && translated.IsString() && *translated.GetString() ? translated.GetString() : a_text;
	}

	// Prefix of SKEE's v1 FormTag interface, through the one method we call.
	// Keep the virtual slots in the order declared in RaceMenu's IPluginInterface.h.
	namespace RaceMenuTags
	{
		struct PluginInterface
		{
			virtual ~PluginInterface() = default;
			virtual std::uint32_t GetVersion() = 0;
			virtual void Revert() = 0;
		};

		struct InterfaceMap
		{
			virtual PluginInterface* QueryInterface(const char*) = 0;
		};

		struct FormTagInterface : PluginInterface
		{
			struct TagVisitor
			{
				virtual void Visit(const char*) = 0;
			};

			virtual bool AddTag(RE::TESForm*, const char*) = 0;
			virtual bool RemoveTag(RE::TESForm*, const char*) = 0;
			virtual bool HasTags(RE::TESForm*) = 0;
			virtual bool HasTag(RE::TESForm*, const char*) = 0;
			virtual void GetTags(RE::TESForm*, TagVisitor&) = 0;
		};

		FormTagInterface* Get()
		{
			static auto* tags = []() -> FormTagInterface* {
				struct
				{
					InterfaceMap* interfaceMap = nullptr;
				} exchange;
				auto* messaging = SKSE::GetMessagingInterface();
				if (!messaging || !messaging->Dispatch(0x9E3779B9, &exchange, sizeof(exchange), "skee") || !exchange.interfaceMap)
					return nullptr;
				auto* api = exchange.interfaceMap->QueryInterface("FormTag");
				return api && api->GetVersion() == 1 ? static_cast<FormTagInterface*>(api) : nullptr;
			}();
			return tags;
		}
	}

	// RaceMenu's tag packs, for builds that don't return tags from GetSliderPartData.
	using TagAssignments = std::map<std::string, std::variant<std::string, std::vector<std::string>>>;

	template <class T>
	bool ReadTagFile(const std::string& a_path, T& a_data)
	{
		RE::BSResourceNiBinaryStream stream(a_path);
		if (!stream.good() || !stream.stream || stream.stream->totalSize == 0)
			return false;

		std::string text(stream.stream->totalSize, '\0');
		if (!stream.read(text.data(), static_cast<std::uint32_t>(text.size())))
			return false;
		if (text.starts_with("\xEF\xBB\xBF"))
			text.erase(0, 3);
		return !glz::read_jsonc(a_data, text);
	}

	RE::BGSHeadPart* TaggedPart([[maybe_unused]] RE::TESDataHandler& a_data, const std::string& a_identifier)
	{
		const auto bar = a_identifier.find('|');
		if (bar == std::string::npos)
			return RE::TESForm::LookupByEditorID<RE::BGSHeadPart>(a_identifier);

		return SKEE64Compat::FormFromIdentifier<RE::BGSHeadPart>(a_identifier);
	}

	struct PartTagFiles
	{
		std::unordered_map<RE::FormID, std::set<std::string>>                 assignments;
		std::unordered_map<std::string, std::set<std::string>>                editorIDs;
		std::unordered_map<std::uint32_t, std::map<std::string, std::string>> labels;
	};

	const PartTagFiles& GetPartTagFiles()
	{
		// Read through Skyrim's resource system, as RaceMenu does, for loose files and BSAs.
		// A tag pack can be shipped under a different plugin from the parts it tags.
		static const auto files = [] {
			PartTagFiles result;
			auto*        data = RE::TESDataHandler::GetSingleton();
			if (!data)
				return result;

			for (const auto* file : data->files) {
				if (!file)
					continue;
				const auto name = file->GetFilename();
				if (data->LookupLoadedModByName(name) != file && data->LookupLoadedLightModByName(name) != file)
					continue;

				const auto     path = std::format("SKSE\\Plugins\\CharGen\\Tags\\{}\\", name);
				TagAssignments assignments;
				if (ReadTagFile(path + "tags.json", assignments)) {
					for (const auto& [identifier, tags] : assignments) {
						const auto*           part = TaggedPart(*data, identifier);
						std::set<std::string> assigned;
						const auto            add  = [&](const std::string& a_tag) {
							if (!a_tag.empty())
								assigned.insert(Lower(a_tag));
						};
						if (const auto* tag = std::get_if<std::string>(&tags)) {
							add(*tag);
						} else {
							for (const auto& tagName : std::get<std::vector<std::string>>(tags))
								add(tagName);
						}
						if (part) {
							auto& byForm = result.assignments[part->GetFormID()];
							byForm.insert(assigned.begin(), assigned.end());
						}
						// Keep plain EditorIDs available for generated parts even when an original resolved by FormID.
						if (identifier.find('|') == std::string::npos) {
							const auto source     = part ? part->GetFile(0) : nullptr;
							const auto plugin     = source ? source->GetFilename() : name;
							auto&      byEditorID = result.editorIDs[Lower(std::format("{}|{}", plugin, identifier))];
							byEditorID.insert(assigned.begin(), assigned.end());
						}
					}
				}

				PartTagJson::TagLabels labels;
				if (ReadTagFile(path + "parts.json", labels)) {
					for (const auto& group : labels.parts) {
						for (const auto& tag : group.tags) {
							if (const auto* label = std::get_if<PartTagJson::TagLabel>(&tag)) {
								if (!label->name.empty())
									result.labels[group.type][Lower(label->name)] = label->label.empty() ? label->name : label->label;
							} else {
								const auto& tagName = std::get<std::string>(tag);
								if (!tagName.empty())
									result.labels[group.type][Lower(tagName)] = tagName;
							}
						}
					}
				}
			}
			return result;
		}();
		return files;
	}

	constexpr std::string_view kUnisexySuffix = "_Unisexy";

	const RE::TESFile* PartSourceFile(RE::FormID a_id)
	{
		// Unisexy allocates a new form, then gives it a FormID in the source plugin's range.
		// The new form need not have the original plugin's source-file entry.
		auto*      data  = RE::TESDataHandler::GetSingleton();
		const auto index = static_cast<std::uint8_t>(a_id >> 24);
		if (!data || !a_id || index == 0xFF)
			return nullptr;
		if (index == 0xFE)
			return data->LookupLoadedLightModByIndex(static_cast<std::uint16_t>((a_id >> 12) & 0xFFF));
		return data->LookupLoadedModByIndex(index);
	}

	RE::FormID InheritUnisexyTags(const RE::BGSHeadPart& a_part, std::string_view a_editorID, const std::string& a_plugin,
		std::vector<std::string>& a_tags)
	{
		if (a_plugin.empty() || !a_editorID.ends_with(kUnisexySuffix))
			return 0;
		a_editorID.remove_suffix(kUnisexySuffix.size());
		auto*       original = RE::TESForm::LookupByEditorID<RE::BGSHeadPart>(std::string(a_editorID));
		const auto* file     = original ? original->GetFile(0) : nullptr;
		if (!file || _stricmp(std::string_view(file->GetFilename()).data(), a_plugin.c_str()) != 0 || original->type.get() != a_part.type.get())
			return 0;

		if (auto* api = RaceMenuTags::Get()) {
			struct CollectTags : RaceMenuTags::FormTagInterface::TagVisitor
			{
				explicit CollectTags(std::vector<std::string>& a_out) : out(a_out) {}
				void Visit(const char* a_tag) override
				{
					if (a_tag && *a_tag)
						out.push_back(Lower(a_tag));
				}
				std::vector<std::string>& out;
			} visitor(a_tags);
			api->GetTags(original, visitor);
		}
		return original->GetFormID();
	}

	// A part's name without the markup RaceMenu dresses it in, such as the plugin it adds in small coloured text beside names that
	// repeat, which the picker's tooltip has already
	std::string PlainName(std::string a_name)
	{
		if (const auto tag = a_name.find('<'); tag != std::string::npos)
			a_name.erase(tag);
		constexpr std::pair<const char*, const char*> kEntities[] = { { "&lt;", "<" }, { "&gt;", ">" }, { "&quot;", "\"" }, { "&apos;", "'" }, { "&amp;", "&" } };
		for (const auto& [from, to] : kEntities) {
			for (auto at = a_name.find(from); at != std::string::npos; at = a_name.find(from, at + 1))
				a_name.replace(at, std::strlen(from), to);
		}
		while (!a_name.empty() && std::isspace(static_cast<unsigned char>(a_name.back())))
			a_name.pop_back();
		return a_name;
	}

	// One with a colour opens RaceMenu's colour field from the same press, so the picker leaves it be
	bool HasColor(RE::GFxValue& a_entry)
	{
		RE::GFxValue colored;
		return a_entry.HasMember("isColorEnabled") && a_entry.Invoke("isColorEnabled", &colored, nullptr, 0) && colored.IsBool() && colored.GetBool();
	}

	// RaceMenu's entry for a slider, found by its ID, as the list may have been built anew since the picker opened
	bool FindEntry(RE::GFxValue& a_menuInstance, double a_sliderID, RE::GFxValue& a_itemList, RE::GFxValue& a_entry)
	{
		RE::GFxValue entries;
		if (!a_menuInstance.GetMember("itemList", &a_itemList) || !a_itemList.GetMember("entryList", &entries) || !entries.IsArray())
			return false;
		for (std::uint32_t i = 0; i < entries.GetArraySize(); ++i) {
			double sliderID = -1.0;
			if (entries.GetElement(i, &a_entry) && IsSliderEntry(a_entry, &sliderID) && sliderID == a_sliderID)
				return true;
		}
		return false;
	}

	// The slider entry RaceMenu's list has chosen
	bool SelectedEntry(RE::GFxValue& a_menuInstance, RE::GFxValue& a_entry)
	{
		RE::GFxValue itemList, listState;
		return a_menuInstance.GetMember("itemList", &itemList) && itemList.GetMember("listState", &listState) && listState.IsObject() &&
		       listState.GetMember("selectedEntry", &a_entry) && a_entry.IsObject();
	}

	RE::RaceSexMenu* RaceMenu()
	{
		auto* ui = RE::UI::GetSingleton();
		return ui ? ui->GetMenu<RE::RaceSexMenu>().get() : nullptr;
	}

	bool CanListLegacyParts(RE::GFxMovieView* a_movie, RE::GFxValue& a_entry, double a_sliderID)
	{
		auto* menu = RaceMenu();
		return !HasColor(a_entry) && (PartList(menu, a_sliderID) || RaceMenuPartList(menu, a_movie, a_sliderID, true).has_value());
	}

	// RaceMenu's own parts panel, in newer RaceMenus, or its makeupPanel
	bool IsRaceMenuPanelOpen(RE::GFxValue& a_menuInstance, const char* a_name = "partsPanel")
	{
		RE::GFxValue panel, visible;
		return a_menuInstance.GetMember(a_name, &panel) && panel.IsDisplayObject() && panel.GetMember("_visible", &visible) &&
		       visible.IsBool() && visible.GetBool();
	}

	std::string GetText(const RE::GFxValue& a_object, const char* a_name)
	{
		RE::GFxValue value;
		return a_object.GetMember(a_name, &value) && value.IsString() ? value.GetString() : "";
	}

	// A texture's file name without its folders or extension, as RaceMenu shows it in its list
	std::string FileStem(const std::string& a_texture)
	{
		const auto at   = a_texture.find_last_of("\\/");
		const auto name = at == std::string::npos ? a_texture : a_texture.substr(at + 1);
		return name.substr(0, name.rfind('.'));
	}

	// The type of face tint whose textures a slider steps through, by RaceMenuDefines: its War Paint and Dirt sliders, whose colours
	// have a slider each. The others have their colour on the same row
	std::optional<double> TintSliderType(RE::GFxValue& a_entry)
	{
		double sliderID = -1.0;
		if (!IsSliderEntry(a_entry, &sliderID))
			return std::nullopt;
		return sliderID == 7.0 ? std::optional(7.0) : sliderID == 4.0 ? std::optional(14.0) : std::nullopt;
	}

	const std::string kNoGroup = "##all";  // the one group the list has without plugin headers

	// Text cut short with "..." to fit, a whole UTF-8 character at a time, and whether it was
	std::string FitText(std::string a_text, float a_room, bool* a_cut = nullptr)
	{
		const bool cut = FUCK::CalcTextSize(a_text.c_str()).x > a_room;
		if (a_cut)
			*a_cut = cut;
		if (!cut)
			return a_text;
		while (!a_text.empty() && FUCK::CalcTextSize((a_text + "...").c_str()).x > a_room) {
			while (!a_text.empty() && (static_cast<unsigned char>(a_text.back()) & 0xC0) == 0x80)
				a_text.pop_back();
			if (!a_text.empty())
				a_text.pop_back();
		}
		return a_text + "...";
	}

	std::string PartsIniPath() { return FUCK::PluginSettings().GetConfigDirectory() + "\\parts.ini"; }

	// FUCK keeps the favourites, in this plugin's favourites.json, as each part's lowercased plugin|editor ID
	constexpr const char* kFavouritesList = "Parts";

	// Raised whenever a change here or in FUCK's renderer changes how a part's picture comes out, so they're made again
	constexpr int kPictureVersion = 1;
}

void RacePartPicker::InstallHooks(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance)
{
	{
		std::scoped_lock lock(_lock);
		_enabled = true;
	}
	if (a_menuInstance.HasMember("FUCK_origUpdateBottomBar") || a_menuInstance.HasMember("FUCK_origOpenPartsPanel"))
		return;

	// Its paints' textures, from a press on the list and from Choose Texture, in every version
	RE::GFxValue openMakeupPanel;
	if (a_menuInstance.GetMember("openMakeupPanel", &openMakeupPanel) && openMakeupPanel.IsObject()) {
		class OpenMakeupHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				if (!a_params.thisPtr)
					return;
				RE::GFxValue list;
				if (RaceSettings::GetSingleton()->widget.replaceParts && a_params.argCount > 0 && a_params.args) {
					auto& entry = a_params.args[0];
					if (const auto slot = RacePartPicker::GetPaintSlot(entry); slot && entry.Invoke("GetTextureList", &list, a_params.thisPtr, 1) && list.IsArray()) {
						RacePartPicker::GetSingleton()->AskForPaint(*slot);
						return;
					}
				}
				a_params.thisPtr->Invoke("FUCK_origOpenMakeupPanel", a_params.retVal, a_params.args, a_params.argCount);
			}
		};

		a_menuInstance.SetMember("FUCK_origOpenMakeupPanel", openMakeupPanel);
		RE::GFxValue wrapped;
		a_movie->CreateFunction(&wrapped, new OpenMakeupHandler());
		a_menuInstance.SetMember("openMakeupPanel", wrapped);
	}

	// Newer RaceMenus open their own parts panel from a press on the list and from their Choose Part, both through openPartsPanel. Their
	// part sliders come here instead, and anything the picker can't list goes on to theirs
	RE::GFxValue openPartsPanel;
	if (a_menuInstance.GetMember("openPartsPanel", &openPartsPanel) && openPartsPanel.IsObject()) {
		class OpenPanelHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				if (!a_params.thisPtr)
					return;
				// Any part slider, the vanilla ones' parts read from the game and RaceMenu's own, such as Face Part, from RaceMenu
				double sliderID = -1.0;
				if (RaceSettings::GetSingleton()->widget.replaceParts && a_params.argCount > 0 && a_params.args && IsSliderEntry(a_params.args[0], &sliderID) &&
					(PartList(RaceMenu(), sliderID) || a_params.args[0].HasMember("GetSliderPartData"))) {
					RacePartPicker::GetSingleton()->AskFor(sliderID);
					return;
				}
				a_params.thisPtr->Invoke("FUCK_origOpenPartsPanel", a_params.retVal, a_params.args, a_params.argCount);
			}
		};

		a_menuInstance.SetMember("FUCK_origOpenPartsPanel", openPartsPanel);
		RE::GFxValue wrapped;
		a_movie->CreateFunction(&wrapped, new OpenPanelHandler());
		a_menuInstance.SetMember("openPartsPanel", wrapped);
		std::scoped_lock lock(_lock);
		_hasOwn = true;
	}

	RE::GFxValue itemList;
	if (!a_menuInstance.GetMember("itemList", &itemList) || !itemList.IsObject())
		return;

	// A listener of our own beside RaceMenu's, for the sliders it does nothing for on a press (CanChoose). The list calls each
	// listener's function by name
	class PressHandler : public RE::GFxFunctionHandler
	{
	public:
		void Call(Params& a_params) override
		{
			RE::GFxValue index, entry;
			if (a_params.argCount == 0 || !a_params.args || !a_params.args[0].GetMember("index", &index) || !index.IsNumber() || index.GetNumber() < 0.0)
				return;

			// The entry pressed, from the event where the list sends it, else from the list by its index, as RaceMenu's own handler reads it
			if (!a_params.args[0].GetMember("entry", &entry) || !entry.IsObject()) {
				RE::GFxValue menuInstance, itemList, entries;
				auto         widget = RaceWidget::GetSingleton();
				if (!widget->GetMenuInstance(widget->GetCachedMenuMovie(), menuInstance) || !menuInstance.GetMember("itemList", &itemList) ||
					!itemList.GetMember("entryList", &entries) || !entries.IsArray() || !entries.GetElement(static_cast<std::uint32_t>(index.GetNumber()), &entry))
					return;
			}

			double sliderID = -1.0;
			auto*  movie    = RaceWidget::GetSingleton()->GetCachedMenuMovie();
			if (IsSliderEntry(entry, &sliderID) && RacePartPicker::GetSingleton()->CanChoose(movie, entry, sliderID))
				RacePartPicker::GetSingleton()->AskFor(sliderID);
		}
	};

	RE::GFxValue listener, handler;
	a_movie->CreateObject(&listener);
	a_movie->CreateFunction(&handler, new PressHandler());
	listener.SetMember("FUCK_onPartPress", handler);

	RE::GFxValue args[3];
	a_movie->CreateString(&args[0], "itemPress");
	args[1] = listener;
	a_movie->CreateString(&args[2], "FUCK_onPartPress");
	itemList.Invoke("addEventListener", nullptr, args, 3);

	// Choose Part or Choose Texture on the bottom bar for those, as newer RaceMenus add theirs, after RaceMenu's own buttons. It's
	// rebuilt on every change of slider
	class BottomBarHandler : public RE::GFxFunctionHandler
	{
	public:
		void Call(Params& a_params) override
		{
			if (!a_params.thisPtr)
				return;
			a_params.thisPtr->Invoke("FUCK_origUpdateBottomBar", a_params.retVal, a_params.args, a_params.argCount);
			// Params exposes a GFxMovie. Use the cached GFxMovieView for AddChooseButton
			RacePartPicker::GetSingleton()->AddChooseButton(RaceWidget::GetSingleton()->GetCachedMenuMovie(), *a_params.thisPtr);
		}
	};

	RE::GFxValue updateBottomBar;
	if (a_menuInstance.GetMember("updateBottomBar", &updateBottomBar) && updateBottomBar.IsObject()) {
		a_menuInstance.SetMember("FUCK_origUpdateBottomBar", updateBottomBar);
		RE::GFxValue wrapped;
		a_movie->CreateFunction(&wrapped, new BottomBarHandler());
		a_menuInstance.SetMember("updateBottomBar", wrapped);
		a_menuInstance.Invoke("updateBottomBar", nullptr, nullptr, 0);
	}
}

bool RacePartPicker::CanChoose(RE::GFxMovieView* a_movie, RE::GFxValue& a_entry, double a_sliderID) const
{
	if (TintSliderType(a_entry))
		return RaceSettings::GetSingleton()->widget.replaceParts;
	{
		std::scoped_lock lock(_lock);
		if (_hasOwn)
			return false;
	}
	return CanListLegacyParts(a_movie, a_entry, a_sliderID);
}

void RacePartPicker::AddChooseButton(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance)
{
	RE::GFxValue entry, navPanel, control;
	double       sliderID = -1.0;
	if (!a_movie || !SelectedEntry(a_menuInstance, entry) || !IsSliderEntry(entry, &sliderID) || !CanChoose(a_movie, entry, sliderID))
		return;
	if (!a_menuInstance.GetMember("navPanel", &navPanel) || !navPanel.IsObject() || !a_menuInstance.GetMember("_activateControl", &control))
		return;

	// The activate key RaceMenu shows for Change Race and Choose Color, E or the pad's A, which a press on the list already is
	class ClickHandler : public RE::GFxFunctionHandler
	{
	public:
		void Call(Params&) override
		{
			RE::GFxValue menuInstance, entry;
			double       sliderID = -1.0;
			auto         widget   = RaceWidget::GetSingleton();
			if (widget->GetMenuInstance(widget->GetCachedMenuMovie(), menuInstance) && SelectedEntry(menuInstance, entry) && IsSliderEntry(entry, &sliderID))
				RacePartPicker::GetSingleton()->AskFor(sliderID);
		}
	};

	RE::GFxValue init, text;
	a_movie->CreateObject(&init);
	a_movie->CreateString(&text, TintSliderType(entry) ? "$Choose Texture" : "$RACE_PartsTitle"_T);
	init.SetMember("text", text);
	init.SetMember("controls", control);

	RE::GFxValue button;
	if (navPanel.Invoke("addButton", &button, &init, 1) && button.IsObject()) {
		RE::GFxValue listener, handler, args[3];
		a_movie->CreateObject(&listener);
		a_movie->CreateFunction(&handler, new ClickHandler());
		listener.SetMember("FUCK_onChoosePart", handler);
		a_movie->CreateString(&args[0], "click");
		args[1] = listener;
		a_movie->CreateString(&args[2], "FUCK_onChoosePart");
		button.Invoke("addEventListener", nullptr, args, 3);
	}
	RE::GFxValue update(true);
	navPanel.Invoke("updateButtons", nullptr, &update, 1);
}

void RacePartPicker::AskFor(double a_sliderID)
{
	std::scoped_lock lock(_lock);
	if (_enabled && !_open)
		_askFor = a_sliderID;
}

void RacePartPicker::AddPart(Listing& a_listing, std::uint32_t a_index, const RE::BGSHeadPart& a_headPart)
{
	const char* edid = a_headPart.GetFormEditorID();
	const char* full = a_headPart.GetFullName();
	Part        part;
	part.index    = a_index;
	part.editorID = edid ? edid : "";
	part.name     = full && *full ? full : part.editorID;
	if (part.name.empty())
		part.name = std::format("{:08X}", a_headPart.GetFormID());
	part.formID = a_headPart.GetFormID();
	const auto* file = part.editorID.ends_with(kUnisexySuffix) ? PartSourceFile(part.formID) : nullptr;
	if (!file)
		file = a_headPart.GetFile(0);
	if (file)
		part.plugin = std::string(file->GetFilename());
	part.kind      = static_cast<std::uint32_t>(a_headPart.type.get());
	part.original  = InheritUnisexyTags(a_headPart, part.editorID, part.plugin, part.tags);
	part.search    = Lower(std::format("{}\n{}\n{}", part.name, part.editorID, part.plugin));
	part.favourite = Lower(std::format("{}|{}", part.plugin, part.editorID.empty() ? part.name : part.editorID));

	part.picturePath = RacePartPictures::PathFor(part.plugin, part.editorID.empty() ? part.name : part.editorID);
	if (!part.plugin.empty())
		a_listing.plugins.insert(part.plugin);
	a_listing.parts.push_back(std::move(part));
}

void RacePartPicker::AskForPaint(PaintSlot a_slot)
{
	std::scoped_lock lock(_lock);
	if (_enabled && !_open)
		_askForPaint = a_slot;
}

// The slot of one of RaceMenu's paints, from its entry
std::optional<RacePartPicker::PaintSlot> RacePartPicker::GetPaintSlot(const RE::GFxValue& a_entry)
{
	RE::GFxValue type, index;
	if (!a_entry.IsObject() || !a_entry.GetMember("tintType", &type) || !type.IsNumber() || !a_entry.GetMember("tintIndex", &index) || !index.IsNumber())
		return std::nullopt;
	return PaintSlot{ type.GetNumber(), index.GetNumber() };
}

bool RacePartPicker::FindPaint(RE::GFxValue& a_menuInstance, PaintSlot a_slot, RE::GFxValue& a_entry)
{
	RE::GFxValue itemList, entries;
	if (!a_menuInstance.GetMember("itemList", &itemList) || !itemList.GetMember("entryList", &entries) || !entries.IsArray())
		return false;
	for (std::uint32_t i = 0; i < entries.GetArraySize(); ++i) {
		if (!entries.GetElement(i, &a_entry))
			continue;
		if (const auto slot = GetPaintSlot(a_entry); slot && slot->tintType == a_slot.tintType && slot->tintIndex == a_slot.tintIndex)
			return true;
	}
	return false;
}

void RacePartPicker::AddPaint(Listing& a_listing, std::uint32_t a_index, const std::string& a_name, const std::string& a_texture, double a_tintType)
{
	constexpr double kFirstOverlay = 256.0;  // RaceMenuDefines TINT_TYPE_BODYPAINT, with hands and feet after it
	constexpr double kFacePaint    = 259.0;

	const auto path   = RacePartPictures::TexturePath(a_texture);
	const auto folder = path.substr(0, path.find_last_of('\\'));

	Part part;
	part.index       = a_index;
	part.name        = a_name.empty() ? FileStem(path) : a_name;
	part.plugin      = folder.substr(folder.find_last_of('\\') + 1);
	part.texture     = a_texture;
	part.search      = Lower(std::format("{}\n{}", part.name, path));
	part.favourite   = Lower(path);
	part.picturePath = RacePartPictures::PaintPathFor(a_tintType, a_texture);
	part.tint        = a_tintType < kFirstOverlay;
	part.crop        = a_tintType >= kFirstOverlay && a_tintType < kFacePaint;
	a_listing.plugins.insert(part.plugin);
	a_listing.parts.push_back(std::move(part));
}

void RacePartPicker::AddFilter(RE::GFxMovieView* a_movie, Listing& a_listing, const std::string& a_name, const std::string& a_label)
{
	if (a_name.empty() || std::ranges::any_of(a_listing.plugins, [&](const std::string& a_plugin) {
			return _stricmp(a_plugin.c_str(), a_name.c_str()) == 0;
		}))
		return;
	auto key = Lower(a_name);
	if (!a_listing.tagKeys.insert(key).second)
		return;
	const auto translated = TranslateLabel(a_movie, a_label);
	a_listing.tags.push_back({ std::move(key), translated.empty() || translated.starts_with('$') ? a_name : translated });
}

void RacePartPicker::FinishTags(RE::GFxMovieView* a_movie, Listing& a_listing, bool a_haveNative)
{
	auto& parts = a_listing.parts;
	auto& tags  = a_listing.tags;

	// Older RaceMenu builds may have no native tag data. Also fill in untagged Unisexy copies.
	for (auto& part : parts) {
		const bool copy = part.editorID.ends_with(kUnisexySuffix);
		if (!part.formID || !part.tags.empty() || (a_haveNative && !copy))
			continue;

		const auto& files          = GetPartTagFiles();
		const auto  addAssignments = [&](const auto& a_map, const auto& a_key) {
			if (const auto found = a_map.find(a_key); found != a_map.end()) {
				for (const auto& tag : found->second) {
					if (std::ranges::find(part.tags, tag) == part.tags.end())
						part.tags.push_back(tag);
				}
			}
		};
		addAssignments(files.assignments, part.formID);
		if (part.original)
			addAssignments(files.assignments, part.original);
		if (!part.plugin.empty() && !part.editorID.empty()) {
			const auto prefix   = Lower(part.plugin) + '|';
			auto       editorID = Lower(part.editorID);
			addAssignments(files.editorIDs, prefix + editorID);
			if (copy) {
				editorID.resize(editorID.size() - kUnisexySuffix.size());
				addAssignments(files.editorIDs, prefix + editorID);
			}
		}
		if (const auto labels = files.labels.find(part.kind); labels != files.labels.end()) {
			for (const auto& tag : part.tags) {
				if (const auto label = labels->second.find(tag); label != labels->second.end())
					AddFilter(a_movie, a_listing, tag, label->second);
			}
		}
	}

	// Unisexy's copies, which come from any plugin. After the rest, as a part with a tag already isn't looked up
	for (auto& part : parts) {
		if (part.editorID.ends_with(kUnisexySuffix)) {
			part.tags.emplace_back("unisexy");
			AddFilter(a_movie, a_listing, "Unisexy", "Unisexy");
		}
	}

	// A tag pack can declare categories for parts absent from this race or sex's list.
	std::set<std::string> usedTags;
	for (const auto& part : parts) {
		for (const auto& tag : part.tags) {
			usedTags.insert(tag);
			if (!a_listing.tagKeys.contains(tag))
				AddFilter(a_movie, a_listing, tag, tag);
		}
	}
	std::erase_if(tags, [&](const TagFilter& a_tag) { return !usedTags.contains(a_tag.name); });

	// Order hair rows once, before applying search, favourites or plugin grouping. Keep the game's slider index on each row.
	if (std::ranges::all_of(parts, [](const Part& a_part) { return a_part.kind == kKindHair; })) {
		std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) {
			return _stricmp(a.name.c_str(), b.name.c_str()) < 0;
		});
	}
}

void RacePartPicker::Start(Listing a_listing, const std::string& a_title, double a_at, std::optional<std::uint32_t> a_defaultAt)
{
	_paint.reset();
	_tint.reset();
	_first    = 0.0;
	_title    = a_title;
	_parts    = std::move(a_listing.parts);
	_tags     = std::move(a_listing.tags);
	_tagsOpen = false;
	_plugins.clear();
	for (const auto& name : a_listing.plugins)
		_plugins.push_back({ name, false });
	std::ranges::sort(_plugins, [](const PluginFilter& a, const PluginFilter& b) {
		return _stricmp(a.name.c_str(), b.name.c_str()) < 0;
	});
	_initial    = static_cast<std::uint32_t>(std::max(0.0, std::round(a_at)));
	_initialRow = _initial == 0 ? a_defaultAt.value_or(_initial) : _initial;
	_selected   = _initialRow;
	_sent       = _initial;
	_navFocus.reset();
	_previewAsk.reset();
	_acceptAsk.reset();
	_cancelAsk = false;
	_search.clear();
	_searchActive     = false;
	_scrollToSelected = true;
	_keepInView       = false;
	_comparing        = false;
	_picturesAsked    = false;
	if (!std::exchange(_favouritesLoaded, true))
		LoadFavourites();
	_openedAt = FUCK::GetTime();
	_open     = true;
}

bool RacePartPicker::Open(RE::RaceSexMenu* a_menu, RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, double a_sliderID)
{
	RE::GFxValue itemList, entry, callback;
	if (a_movie && FindEntry(a_menuInstance, a_sliderID, itemList, entry) && TintSliderType(entry)) {
		if (!OpenTint(a_movie, entry, a_sliderID))
			return false;
		ShowRaceMenuPanels(a_movie, a_menuInstance, false);
		return true;
	}
	if (!a_movie || !FindEntry(a_menuInstance, a_sliderID, itemList, entry) || HasColor(entry) || !entry.GetMember("callbackName", &callback) ||
		!callback.IsString())
		return false;

	std::uint32_t         kind = 0;
	const auto*           list = PartList(a_menu, a_sliderID, &kind);
	const auto            ours = list ? std::nullopt : RaceMenuPartList(a_menu, a_movie, a_sliderID);
	Listing               listing;
	auto&                 parts   = listing.parts;
	auto&                 plugins = listing.plugins;

	const auto addPart = [&](std::uint32_t a_index, RE::BGSHeadPart* a_headPart) { AddPart(listing, a_index, *a_headPart); };

	// Step 0 is the race's default. If the list has the same part further down, show only that row
	std::optional<std::uint32_t> defaultAt;
	if (ours) {
		if (ours->defaultPart) {
			const auto inList = std::ranges::find_if(ours->parts, [&](const auto& a_part) { return a_part.second == ours->defaultPart; });
			if (inList != ours->parts.end())
				defaultAt = inList->first;
			else
				addPart(0, ours->defaultPart);
		}
		for (const auto& [step, part] : ours->parts)
			addPart(step, part);
	}

	// For RaceMenu-defined sliders such as Face Part, newer builds can supply each part's step, name and plugin through GetSliderPartData
	RE::GFxValue partData, partList, charGen, id(a_sliderID);
	const auto getParts = [&](RE::GFxValue& a_source) {
		return a_source.HasMember("GetSliderPartData") && a_source.Invoke("GetSliderPartData", &partData, &id, 1) &&
			partData.IsObject() && partData.GetMember("parts", &partList) && partList.IsArray() && partList.GetArraySize() > 0;
	};
	const bool haveParts = getParts(entry) ||
		(a_movie->GetVariable(&charGen, "_global.skse.plugins.CharGen") && charGen.IsObject() && getParts(charGen));
	if (!list && !ours) {
		if (!haveParts)
			return false;
		for (std::uint32_t i = 0; i < partList.GetArraySize(); ++i) {
			RE::GFxValue item, index, name, source;
			if (!partList.GetElement(i, &item) || !item.IsObject() || !item.GetMember("index", &index) || !index.IsNumber())
				continue;
			Part part;
			part.index  = static_cast<std::uint32_t>(std::max(0.0, index.GetNumber()));
			part.name   = item.GetMember("name", &name) && name.IsString() ? PlainName(TranslateLabel(a_movie, name.GetString())) : "";
			part.plugin = item.GetMember("source", &source) && source.IsString() ? source.GetString() : "";
			if (part.name.empty())
				part.name = std::to_string(part.index);
			part.search    = Lower(std::format("{}\n{}", part.name, part.plugin));
			part.favourite = Lower(std::format("{}|{}", part.plugin, part.name));
			if (!part.plugin.empty())
				plugins.insert(part.plugin);
			parts.push_back(std::move(part));
		}
	}

	for (std::uint32_t i = 0; list && i < list->size(); ++i) {
		if (auto* headPart = (*list)[i])
			addPart(i, headPart);
	}
	if (parts.empty())
		return false;

	// RaceMenu already resolves mod tag files to the actual parts on this slider.
	const auto addFilter = [&](const std::string& a_name, const std::string& a_label) { AddFilter(a_movie, listing, a_name, a_label); };
	bool haveNativeTags = false;
	if (haveParts) {
		std::unordered_map<std::uint32_t, Part*> byStep;
		for (auto& part : parts)
			byStep.emplace(part.index, &part);
		for (std::uint32_t i = 0; i < partList.GetArraySize(); ++i) {
			RE::GFxValue item, index, source, names;
			if (!partList.GetElement(i, &item) || !item.IsObject() || !item.GetMember("index", &index) || !index.IsNumber() ||
				!item.GetMember("tags", &names) || !names.IsArray())
				continue;
			const auto step = index.GetNumber();
			if (!(step >= 0.0 && step < kSaneListLength) || std::trunc(step) != step)
				continue;
			// The native array for custom parts starts at 0. Their slider starts at 1, with 0 reserved for its default.
			const auto part = byStep.find(static_cast<std::uint32_t>(step) + (ours ? 1 : 0));
			if (part == byStep.end())
				continue;
			if (item.GetMember("source", &source) && source.IsString() && !part->second->plugin.empty() &&
				_stricmp(source.GetString(), part->second->plugin.c_str()) != 0)
				continue;
			for (std::uint32_t j = 0; j < names.GetArraySize(); ++j) {
				RE::GFxValue name;
				if (names.GetElement(j, &name) && name.IsString() && *name.GetString() &&
					!std::ranges::any_of(plugins, [&](const std::string& plugin) { return _stricmp(plugin.c_str(), name.GetString()) == 0; })) {
					haveNativeTags = true;
					auto key = Lower(name.GetString());
					if (std::ranges::find(part->second->tags, key) == part->second->tags.end())
						part->second->tags.push_back(std::move(key));
				}
			}
		}
		// Keep RaceMenu's labels and order for the tags used by this slider's parts.
		RE::GFxValue definitions;
		if (partData.GetMember("tags", &definitions) && definitions.IsArray()) {
			for (std::uint32_t i = 0; i < definitions.GetArraySize(); ++i) {
				RE::GFxValue item, name, label;
				if (!definitions.GetElement(i, &item) || !item.IsObject() || !item.GetMember("name", &name) || !name.IsString())
					continue;
				addFilter(name.GetString(), item.GetMember("label", &label) && label.IsString() ? label.GetString() : name.GetString());
			}
		}
	}

	RE::GFxValue position, text;
	const double at    = entry.GetMember("position", &position) && position.IsNumber() ? position.GetNumber() : 0.0;
	const auto   title = entry.GetMember("text", &text) && text.IsString() ? PlainName(TranslateLabel(a_movie, text.GetString())) : "";

	FinishTags(a_movie, listing, haveNativeTags);
	{
		std::scoped_lock lock(_lock);
		Start(std::move(listing), title, at, defaultAt);
		_callback = callback.GetString();
		_sliderID = a_sliderID;
		_kind     = kind;
	}

	// Out of the way, as RaceMenu's own panels put them, so the list doesn't show through and its tabs can't be stepped beneath
	ShowRaceMenuPanels(a_movie, a_menuInstance, false);
	return true;
}

bool RacePartPicker::OpenPaint(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, PaintSlot a_slot)
{
	RE::GFxValue entry, list;
	if (!a_movie || !FindPaint(a_menuInstance, a_slot, entry) || !entry.Invoke("GetTextureList", &list, &a_menuInstance, 1) || !list.IsArray())
		return false;

	const auto                   current    = GetText(entry, "texture");
	const auto                   currentKey = Lower(RacePartPictures::TexturePath(current));
	std::optional<std::uint32_t> at;
	Listing                      listing;
	const std::uint32_t          count = list.GetArraySize();
	for (std::uint32_t i = 0; i < count; ++i) {
		RE::GFxValue item;
		if (!list.GetElement(i, &item) || !item.IsObject())
			continue;
		const auto texture = GetText(item, "texture");
		if (texture.empty())
			continue;
		AddPaint(listing, i, PlainName(TranslateLabel(a_movie, GetText(item, "text"))), texture, a_slot.tintType);
		if (!at && listing.parts.back().favourite == currentKey)
			at = i;
	}
	if (listing.parts.empty())
		return false;

	// The one it has already, should no mod list it any more, to compare with and go back to
	if (!at) {
		at = count;
		AddPaint(listing, count, GetText(entry, "text"), current, a_slot.tintType);
	}

	// By name, as RaceMenu sorts them, after the default, which is none
	std::ranges::stable_sort(listing.parts, [](const Part& a, const Part& b) {
		const bool defaultA = _stricmp(FileStem(a.texture).c_str(), "default") == 0;
		const bool defaultB = _stricmp(FileStem(b.texture).c_str(), "default") == 0;
		return defaultA != defaultB ? defaultA : _stricmp(a.name.c_str(), b.name.c_str()) < 0;
	});

	const auto title = TranslateLabel(a_movie, "$Choose Texture");
	{
		std::scoped_lock lock(_lock);
		Start(std::move(listing), title.starts_with('$') ? "" : title, *at);
		_paint = a_slot;
		_kind  = 0;
	}
	ShowRaceMenuPanels(a_movie, a_menuInstance, false);
	return true;
}

bool RacePartPicker::OpenTint(RE::GFxMovieView* a_movie, RE::GFxValue& a_entry, double a_sliderID)
{
	const auto number = [&](const char* a_name) {
		RE::GFxValue value;
		return a_entry.GetMember(a_name, &value) && value.IsNumber() ? value.GetNumber() : 0.0;
	};
	const double type     = TintSliderType(a_entry).value_or(0.0);
	const double first    = std::min(number("sliderMin"), 0.0);
	const double last     = number("sliderMax");
	const auto   offset   = static_cast<std::uint32_t>(-first);
	const auto   textures = RaceColorPicker::TintTextures(type);

	Listing listing;
	if (offset) {
		const auto none = TranslateLabel(a_movie, "$None");
		Part       part;
		part.name      = none.starts_with('$') ? "None" : none;
		part.search    = Lower(part.name);
		part.favourite = "none";
		listing.parts.push_back(std::move(part));
	}
	for (std::uint32_t i = 0; i < textures.size() && i <= last; ++i) {
		if (!textures[i].empty())
			AddPaint(listing, i + offset, "", textures[i], type);
	}
	if (listing.parts.size() <= (offset ? 1u : 0u))
		return false;

	const auto title = PlainName(TranslateLabel(a_movie, GetText(a_entry, "text")));

	std::scoped_lock lock(_lock);
	Start(std::move(listing), title, number("position") - first);
	_tint     = type;
	_first    = first;
	_callback = GetText(a_entry, "callbackName");
	_sliderID = a_sliderID;
	_kind     = 0;
	return true;
}

void RacePartPicker::Send(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, std::uint32_t a_index)
{
	std::optional<PaintSlot> paint;
	std::string              callback, texture;
	double                   sliderID = 0.0, value = 0.0;
	bool                     tint     = false;
	{
		std::scoped_lock lock(_lock);
		paint    = _paint;
		tint     = _tint.has_value();
		value    = a_index + _first;
		callback = _callback;
		sliderID = _sliderID;
		if (const auto it = std::ranges::find(_parts, a_index, &Part::index); it != _parts.end())
			texture = it->texture;
	}
	if (!paint) {
		CallGame(a_movie, callback, { value, sliderID });

		// A tint's slider moves with it, as RaceMenu sends its colour by where that is
		RE::GFxValue itemList, entry;
		if (tint && FindEntry(a_menuInstance, sliderID, itemList, entry))
			entry.SetMember("position", RE::GFxValue(value));
		return;
	}
	RE::GFxValue args[3]{ RE::GFxValue(paint->tintType), RE::GFxValue(paint->tintIndex) };
	a_movie->CreateString(&args[2], texture.c_str());
	a_menuInstance.Invoke("SendPlayerTexture", nullptr, args, 3);
}

void RacePartPicker::Close()
{
	std::scoped_lock lock(_lock);
	_open          = false;
	_searchActive  = false;
	_closedAt      = FUCK::GetTime();
	_panelsBackAsk = true;  // once the picker's faded out, in the movie update
	RacePartPictures::GetSingleton()->Stop();
}

void RacePartPicker::Accept(RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance, std::uint32_t a_index)
{
	std::optional<PaintSlot> paint;
	std::string              texture;
	double                   sliderID = 0.0, value = 0.0;
	bool                     send     = false;
	{
		std::scoped_lock lock(_lock);
		paint    = _paint;
		sliderID = _sliderID;
		send     = _sent != a_index;
		value    = a_index + _first;
		if (const auto it = std::ranges::find(_parts, a_index, &Part::index); it != _parts.end())
			texture = it->texture;
	}

	// The slider moved to it, as RaceMenu's own panel does, and the game told if a preview hadn't already
	RE::GFxValue itemList, entry;
	if (paint) {
		if (FindPaint(a_menuInstance, *paint, entry) && a_menuInstance.GetMember("itemList", &itemList)) {
			RE::GFxValue name, path;
			a_movie->CreateString(&name, FileStem(texture).c_str());
			a_movie->CreateString(&path, texture.c_str());
			entry.SetMember("text", name);
			entry.SetMember("texture", path);
			itemList.Invoke("requestUpdate", nullptr, nullptr, 0);
		}
	} else if (FindEntry(a_menuInstance, sliderID, itemList, entry)) {
		entry.SetMember("position", RE::GFxValue(value));
		itemList.Invoke("requestUpdate", nullptr, nullptr, 0);
	}
	if (send)
		Send(a_movie, a_menuInstance, a_index);
	Close();
}

void RacePartPicker::ReportPartColor(RE::RaceSexMenu* a_menu, RE::GFxValue& a_menuInstance, bool a_open)
{
	// A paint's own or a tint's, where RaceMenu would let its colour be chosen
	if (a_open) {
		std::unique_lock lock(_lock);
		if (const auto paint = _paint) {
			lock.unlock();
			RE::GFxValue entry, enabled;
			const bool   colored = FindPaint(a_menuInstance, *paint, entry) && entry.Invoke("isColorEnabled", &enabled, nullptr, 0) && enabled.IsBool() && enabled.GetBool();
			RaceColorPicker::GetSingleton()->SetPartTint(colored ? std::optional(paint->tintType) : std::nullopt, paint->tintIndex);
			return;
		}
		if (const auto tint = _tint) {
			const double sliderID = _sliderID;
			lock.unlock();
			// None has no colour to give. RaceMenu lets it be chosen on the colour's own slider
			RE::GFxValue itemList, entry, position, entries;
			bool         colored = false;
			if (FindEntry(a_menuInstance, sliderID, itemList, entry) && entry.GetMember("position", &position) && position.IsNumber() &&
				position.GetNumber() >= 0.0 && itemList.GetMember("entryList", &entries) && entries.IsArray()) {
				for (std::uint32_t i = 0; !colored && i < entries.GetArraySize(); ++i) {
					RE::GFxValue type;
					colored = entries.GetElement(i, &entry) && IsSliderEntry(entry) && entry.GetMember("tintType", &type) && type.IsNumber() &&
					          type.GetNumber() == *tint && HasColor(entry);
				}
			}
			RaceColorPicker::GetSingleton()->SetPartTint(colored ? tint : std::nullopt);
			return;
		}
	}

	// Hair's colour while hair, a beard, or brows are picked, here or in RaceMenu's own panel, as the game tints all three with it
	std::optional<std::uint32_t> kind;
	if (a_open) {
		std::scoped_lock lock(_lock);
		kind = _kind;
	} else if (IsRaceMenuPanelOpen(a_menuInstance)) {
		RE::GFxValue  entry;
		double        sliderID = -1.0;
		std::uint32_t found    = 0;
		if (SelectedEntry(a_menuInstance, entry) && IsSliderEntry(entry, &sliderID) && PartList(a_menu, sliderID, &found))
			kind = found;
	}

	const bool hairy = kind && (*kind == kKindHair || *kind == kKindBeard || *kind == kKindBrows);
	RaceColorPicker::GetSingleton()->SetPartTint(hairy ? std::optional(kTintHair) : std::nullopt);
}

void RacePartPicker::OnAdvanceMovie(RE::RaceSexMenu* a_menu, RE::GFxMovieView* a_movie, RE::GFxValue& a_menuInstance)
{
	if (RaceWidget::GetSingleton()->IsJournalOpen()) {
		_searchActive = false;
		return;
	}

	std::optional<double>        askFor;
	std::optional<PaintSlot>     askForPaint, paint;
	std::optional<std::uint32_t> preview, accept;
	bool                         cancel = false, open = false, handBack = false;
	{
		std::scoped_lock lock(_lock);
		askFor      = std::exchange(_askFor, std::nullopt);
		askForPaint = std::exchange(_askForPaint, std::nullopt);
		paint       = _paint;
		accept      = std::exchange(_acceptAsk, std::nullopt);
		open        = _open;
		handBack    = open && HasOther() && !RaceSettings::GetSingleton()->widget.replaceParts;
		cancel      = std::exchange(_cancelAsk, false) || handBack;
		if (open && _previewAsk && *_previewAsk != _sent && FUCK::GetTime() - _lastSend >= kPreviewGap)
			preview = std::exchange(_previewAsk, std::nullopt);
	}

	// Turned on while RaceMenu's own is up, which is cancelled for ours
	const bool ownPaints = IsRaceMenuPanelOpen(a_menuInstance, "makeupPanel");
	_ownOpen             = ownPaints || IsRaceMenuPanelOpen(a_menuInstance);
	const bool replacing = RaceSettings::GetSingleton()->widget.replaceParts;
	if (!std::exchange(_replacing, replacing) && replacing && _ownOpen && !open) {
		RE::GFxValue panel, entry;
		double       sliderID = -1.0;
		if (ownPaints) {
			if (a_menuInstance.GetMember("makeupPanel", &panel) && panel.GetMember("entry", &entry)) {
				if (const auto slot = GetPaintSlot(entry); slot && panel.Invoke("onCancel", nullptr, nullptr, 0))
					askForPaint = slot;
			}
		} else if (a_menuInstance.GetMember("partsPanel", &panel) && panel.GetMember("entry", &entry) && IsSliderEntry(entry, &sliderID) &&
			panel.Invoke("onCancel", nullptr, nullptr, 0)) {
			askFor = sliderID;
		}
	}

	// Release _lock before calling the movie, which can call back into the picker
	if (askFor && !open) {
		open = Open(a_menu, a_movie, a_menuInstance, *askFor);

		// Not a slider the picker could list, so RaceMenu's own panel, where there is one
		RE::GFxValue itemList, entry;
		if (!open && a_menuInstance.HasMember("FUCK_origOpenPartsPanel") && FindEntry(a_menuInstance, *askFor, itemList, entry))
			a_menuInstance.Invoke("FUCK_origOpenPartsPanel", nullptr, &entry, 1);
	}

	if (askForPaint && !open) {
		open = OpenPaint(a_movie, a_menuInstance, *askForPaint);
		if (RE::GFxValue entry; !open && FindPaint(a_menuInstance, *askForPaint, entry))
			a_menuInstance.Invoke("FUCK_origOpenMakeupPanel", nullptr, &entry, 1);
	}

	if (open && cancel) {
		double        sliderID = 0.0;
		std::uint32_t initial  = 0, sent = 0;
		{
			std::scoped_lock lock(_lock);
			sliderID = _sliderID;
			initial  = _initial;
			sent     = _sent;
		}
		if (sent != initial)
			Send(a_movie, a_menuInstance, initial);
		Close();
		open = false;

		// Turned off while open, so RaceMenu's own goes up in its place, which hides the same panels
		RE::GFxValue itemList, entry;
		if (handBack && (paint ? FindPaint(a_menuInstance, *paint, entry) : FindEntry(a_menuInstance, sliderID, itemList, entry)) &&
			a_menuInstance.Invoke(paint ? "FUCK_origOpenMakeupPanel" : "FUCK_origOpenPartsPanel", nullptr, &entry, 1)) {
			std::scoped_lock lock(_lock);
			_panelsBackAsk = false;
		}
	} else if (open && accept) {
		Accept(a_movie, a_menuInstance, *accept);
		open = false;
	} else if (open && preview) {
		{
			std::scoped_lock lock(_lock);
			_sent     = *preview;
			_lastSend = FUCK::GetTime();
		}
		Send(a_movie, a_menuInstance, *preview);
	}

	if (open)
		HoldRaceMenuPanelsHidden(a_menuInstance);

	// Restore RaceMenu's panels once the picker has had kPickerOut to fade. Reopening the picker supersedes the restore request
	bool panelsBack = false;
	{
		std::scoped_lock lock(_lock);
		if (_panelsBackAsk && (open || FUCK::GetTime() - _closedAt >= kPickerOut)) {
			panelsBack     = !open;
			_panelsBackAsk = false;
		}
	}
	if (panelsBack)
		ShowRaceMenuPanels(nullptr, a_menuInstance, true);

	ReportPartColor(a_menu, a_menuInstance, open);
}

void RacePartPicker::AskForOpen()
{
	std::scoped_lock lock(_lock);
	_openAsk = true;
}

void RacePartPicker::OnAdvanceOpenMenu(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu)
{
	if (RaceWidget::GetSingleton()->IsJournalOpen()) {
		_searchActive = false;
		return;
	}

	std::optional<std::uint32_t> preview, accept;
	bool                         ask, cancel, handBack, open;
	std::uint32_t                initial = 0, selected = 0;
	{
		std::scoped_lock lock(_lock);
		ask      = std::exchange(_openAsk, false);
		accept   = std::exchange(_acceptAsk, std::nullopt);
		cancel   = std::exchange(_cancelAsk, false);
		open     = _open;
		handBack = open && !RaceSettings::GetSingleton()->widget.replaceOpenParts;
		initial  = _initial;
		selected = _selected;
		if (open && _previewAsk && *_previewAsk != _sent && FUCK::GetTime() - _lastSend >= kPreviewGap)
			preview = std::exchange(_previewAsk, std::nullopt);
	}
	const auto close = [&] {
		std::scoped_lock lock(_lock);
		_open         = false;
		_standingIn   = false;
		_searchActive = false;
		_closedAt     = FUCK::GetTime();
		RacePartPictures::GetSingleton()->Stop();
	};

	if (ask && !open) {
		auto    list = OpenRaceMenuCompat::GetParts(a_menu);
		Listing listing;
		bool    haveTags = false;
		if (list) {
			for (const auto& item : list->parts) {
				if (!item.texture.empty()) {
					AddPaint(listing, item.index, PlainName(TranslateLabel(a_movie, item.name)), item.texture, list->tintType);
				} else if (const auto* headPart = item.formID ? RE::TESForm::LookupByID<RE::BGSHeadPart>(item.formID) : nullptr) {
					AddPart(listing, item.index, *headPart);
				} else {
					Part part;
					part.index     = item.index;
					part.name      = PlainName(TranslateLabel(a_movie, item.name));
					part.plugin    = item.plugin;
					part.search    = Lower(std::format("{}\n{}", part.name, part.plugin));
					part.favourite = Lower(std::format("{}|{}", part.plugin, part.name));
					if (!part.plugin.empty())
						listing.plugins.insert(part.plugin);
					listing.parts.push_back(std::move(part));
				}
				for (const auto& tag : item.tags) {
					auto& tags = listing.parts.back().tags;
					auto  key  = Lower(tag);
					// Each part's plugin is among its tags too, which has a filter of its own
					if (_stricmp(tag.c_str(), item.plugin.c_str()) != 0 && std::ranges::find(tags, key) == tags.end()) {
						haveTags = true;
						tags.push_back(std::move(key));
					}
				}
			}
			for (const auto& [name, label] : list->tags)
				AddFilter(a_movie, listing, name, label.empty() ? name : label);
			FinishTags(a_movie, listing, haveTags);

			std::scoped_lock lock(_lock);
			Start(std::move(listing), PlainName(TranslateLabel(a_movie, list->title)), list->at);
			_standingIn = true;
		} else {
			_openFailed = true;
			OpenRaceMenuCompat::ShowOwnPartPicker(a_menu, 0);
		}
		return;
	}

	if (!OpenRaceMenuCompat::IsPartPickerOpen()) {
		_openFailed = false;
		if (open) {  // closed by the menu itself
			close();
			OpenRaceMenuCompat::ShowBars(a_menu, true);
		}
		return;
	}
	if (!open) {
		// Turned on while its own is up
		if (!_openFailed && RaceSettings::GetSingleton()->widget.replaceOpenParts)
			OpenRaceMenuCompat::ReopenPartPicker(a_menu);
		return;
	}

	if (handBack) {
		close();
		OpenRaceMenuCompat::ShowOwnPartPicker(a_menu, selected);
	} else if (cancel || accept) {
		close();
		OpenRaceMenuCompat::ClosePartPicker(a_menu, accept.value_or(initial), !cancel);
	} else if (preview) {
		{
			std::scoped_lock lock(_lock);
			_sent     = *preview;
			_lastSend = FUCK::GetTime();
		}
		if (!OpenRaceMenuCompat::PreviewPart(a_menu, *preview, *preview == initial)) {
			close();
			OpenRaceMenuCompat::ClosePartPicker(a_menu, initial, false);
		}
	}
}

void RacePartPicker::OnRaceMenuClose()
{
	std::scoped_lock lock(_lock);
	_open         = false;
	_openAsk      = false;
	_standingIn   = false;
	_openFailed   = false;
	_hasOwn       = false;
	_ownOpen      = false;
	_searchActive = false;
	_askFor.reset();
	_askForPaint.reset();
	_paint.reset();
	_tint.reset();
	_previewAsk.reset();
	_acceptAsk.reset();
	_cancelAsk     = false;
	_closedAt      = -1.0;
	_panelsBackAsk = false;
	_parts.clear();
	_plugins.clear();
	RacePartPictures::GetSingleton()->Stop();
	RaceColorPicker::GetSingleton()->SetPartTint(std::nullopt);
}

bool RacePartPicker::IsOpen() const
{
	std::scoped_lock lock(_lock);
	return _open;
}

bool RacePartPicker::CanSwitch() const
{
	std::scoped_lock lock(_lock);
	return _open ? HasOther() : _ownOpen.load();
}

bool RacePartPicker::HoldsSliderPanel() const
{
	std::scoped_lock lock(_lock);
	return _open || (_closedAt >= 0.0 && FUCK::GetTime() - _closedAt < kPanelReturns);
}

void RacePartPicker::Cancel()
{
	std::scoped_lock lock(_lock);
	if (_open)
		_cancelAsk = true;
}

void RacePartPicker::Draw()
{
	std::scoped_lock lock(_lock);

	// Tab leaves the search field first, then cancels the picker as in RaceMenu's own panel
	FUCK::PushItemFlag(FUCK::ItemFlags::kNoTabStop, true);

	// The pad drives the list without RB held, as RaceMenu's own panel takes it
	RaceWidget::KeepGamepadFocus();

	const float line    = FUCK::GetFrameHeightWithSpacing();
	const float spacing = FUCK::GetStyleVarVec(ImGuiStyleVar_ItemSpacing).x;
	const bool  settled = FUCK::GetTime() - _openedAt >= kSettle;

	const bool focusSearch = settled && RaceWidget::CanFocusSearch() && FUCK::IsKeyPressed(PanelKeys::kSearchEvent, false);

	const bool        anyOn    = std::ranges::any_of(_plugins, &PluginFilter::on);
	const auto        pluginOn = [&](const std::string& a_plugin) {
		if (!anyOn)
			return true;
		const auto it = std::ranges::find(_plugins, a_plugin, &PluginFilter::name);
		return it != _plugins.end() && it->on;
	};

	// Two columns as RaceMenu's own panel has them: the parts on the left, the plugins they're from on the right
	const ImVec2 avail   = FUCK::GetContentRegionAvail();
	const float  rightW  = std::max(FUCK::Scale(140.0f), avail.x * 0.38f);
	const float  leftW   = std::max(FUCK::Scale(140.0f), avail.x - rightW - spacing);
	if (_footerHeight <= 0.0f)
		_footerHeight = line * 3.6f;
	const float  columnH = std::max(line * 6.0f, avail.y - _footerHeight);  // what's under them as it measured last frame

	// Whether parts show as pictures, and how many a row
	const bool onPad        = FUCK::GetInputDevice() == FUCK::InputDevice::kGamepad;
	const auto drawPictures = [&](bool a_labelLeft) {
		if (!FUCK::Checkbox("$RACE_PartsCards"_T, &_cards, false, a_labelLeft))
			return;
		_keepInView    = true;
		_picturesAsked = false;
		if (!_cards)
			RacePartPictures::GetSingleton()->Stop();
		SaveFavourites();
	};
	const auto drawPerRow = [&](float a_width) {
		std::vector<std::string> sizes;
		for (int columns = 2; columns <= 6; ++columns)
			sizes.push_back(std::format("{} {}", columns, "$RACE_PresetPerRow"_T));
		int at = _cardColumns - 2;
		FUCK::SetNextItemWidth(a_width);
		if (FUCK::EnumStepper("##RACE_PartCardSize", &at, sizes, false)) {
			_cardColumns = std::clamp(at + 2, 2, 6);
			_keepInView  = true;
			SaveFavourites();
		}
		if (FUCK::IsItemHovered())
			FUCK::SetTooltip("$RACE_PresetCardSize"_T);
	};

	std::size_t                  shown              = 0;
	const Part*                  chosenPart         = nullptr;
	std::optional<std::uint32_t> focused;  // the row the keys or the pad are on
	bool                         activeBeforeSearch = false;
	const bool                   tabPressed         = FUCK::IsKeyPressed(PanelKeys::kCancel.keyboardEvent, false);
	bool                         tabLeavesSearch    = false;
	bool                         searchSubmitted    = false;
	bool                         filtersFocused     = false;
	ImGuiID                      partsPane          = 0;
	ImGuiID                      filtersPane        = 0;

	FUCK::BeginChild("##RACE_PartLeft", ImVec2(leftW, columnH), false);
	{
		FUCK::Header(_title.empty() ? "$RACE_PartsTitle"_T : _title.c_str());

		activeBeforeSearch = FUCK::IsAnyItemActive();
		tabLeavesSearch    = tabPressed && _searchActive && activeBeforeSearch;

		// Leave the active ID unsubmitted for this frame so ImGui ends the edit with the filter text intact
		const char* searchId     = tabLeavesSearch ? "##RACE_PartSearchLeave" : "##RACE_PartSearch";
		bool        searchActive = false;
		searchSubmitted = RaceWidget::SearchBox(searchId, &_search, FUCK::GetContentRegionAvail().x, "$RACE_PartsSearchTip"_T,
			ImGuiInputTextFlags_EnterReturnsTrue, &searchActive, focusSearch);
		_searchActive = searchActive;
		const std::string needle = Lower(_search);

		FUCK::BeginDisabled(focusSearch);
		// The parts by plugin, each under a header that folds, as FUCK's sidebar has its groups, in a list whose headers stay put
		FUCK::BeginStickyList("##RACE_PartList", ImVec2(0.0f, 0.0f));
		partsPane = FUCK::BeginNavPane();
		const bool listAppearing = FUCK::IsWindowAppearing();
		// A click ends the wait for the chosen part to show, as the list takes the focus till then
		if (settled && FUCK::IsMouseDown(ImGuiMouseButton_Left))
			_scrollToSelected = false;
		if (searchSubmitted || (_scrollToSelected && !focusSearch && !_searchActive)) {
			FUCK::SetWindowFocus();
			FUCK::SetNavCursorVisible(true);
		}
		FUCK::PushScale(0.9f);  // a little smaller than the panel's text, so more names fit

		const ImVec4 initial = ImVec4(0.98f, 0.86f, 0.35f, 1.0f);  // the part it opened on

		// Group matching parts in the same case-insensitive plugin order as the filters
		std::vector<std::pair<std::string, std::vector<Part*>>> groups;
		std::vector<std::uint32_t>                              visible;
		for (auto& part : _parts) {
			if (part.index == _selected)
				chosenPart = &part;
			const bool matchesTags = std::ranges::all_of(_tags, [&](const TagFilter& tag) {
				return !tag.on || std::ranges::find(part.tags, tag.name) != part.tags.end();
			});
			if (!pluginOn(part.plugin) || !matchesTags || (!needle.empty() && part.search.find(needle) == std::string::npos) ||
				(_favouritesOnly && !_favourites.contains(part.favourite)))
				continue;
			// One group without headers, preserving the parts list's order
			const std::string& key = _pluginHeaders ? part.plugin : kNoGroup;
			auto               it  = std::ranges::find(groups, key, &std::pair<std::string, std::vector<Part*>>::first);
			if (it == groups.end())
				it = groups.insert(groups.end(), { key, {} });
			it->second.push_back(&part);
			visible.push_back(part.index);
		}
		if (_pluginHeaders)
			std::ranges::sort(groups, [](const auto& a, const auto& b) { return _stricmp(a.first.c_str(), b.first.c_str()) < 0; });
		shown = visible.size();
		const bool focusFirst = searchSubmitted && std::ranges::find(visible, _selected) == visible.end();
		bool       focusRow   = searchSubmitted;

		// A part as its picture. The one it opened on is marked by the colour of its name
		const auto DrawCard = [&](Part& a_part, float a_side, bool a_chosen, bool a_start, bool a_favourite) {
			using State = RacePartPictures::State;
			auto state  = State::kFailed;
			if (!a_part.texture.empty()) {
				// A paint's is its texture, loaded and kept by FUCK, on a skin's colour as many are black or white
				if (a_part.picture.GetState() == FUCK::ImageState::kNone) {
					const auto         texture = RacePartPictures::TexturePath(a_part.texture);
					FUCK::ImageRequest request;
					request.path      = texture.c_str();
					request.cachePath = a_part.picturePath.c_str();
					request.maxSize   = 256;
					request.crop      = a_part.crop;
					request.mask      = a_part.tint ? FUCK::ImageMask::kTint : FUCK::ImageMask::kDetect;
					request.backdrop  = ImVec4(0.55f, 0.42f, 0.35f, 1.0f);
					request.urgent    = true;
					a_part.picture    = FUCK::Image::Request(request);
				}
				const auto loaded = a_part.picture.GetState();
				state = loaded == FUCK::ImageState::kReady ? State::kReady : loaded == FUCK::ImageState::kLoading ? State::kWaiting : State::kFailed;
			} else if (a_part.formID && !a_part.picturePath.empty())
				state = RacePartPictures::GetSingleton()->Ask(a_part.formID, a_part.picturePath);
			if (state == State::kReady && a_part.picture.GetState() == FUCK::ImageState::kNone) {
				FUCK::ImageRequest request;
				request.path   = a_part.picturePath.c_str();
				a_part.picture = FUCK::Image::Request(request);
			}

			FUCK::CardDesc desc;
			desc.id        = "##RACE_PartCard";
			desc.name      = a_part.name.c_str();
			desc.image     = state == State::kReady ? a_part.picture.operator void*() : nullptr;
			desc.state     = state == State::kWaiting ? FUCK::ImageState::kLoading : FUCK::ImageState::kNone;
			desc.glyph     = state == State::kFailed ? ICON_FA_BAN : nullptr;
			desc.side      = a_side;
			desc.selected  = a_chosen;
			desc.showStar  = true;
			desc.favourite = a_favourite;
			if (a_start)
				desc.nameColor = initial;
			if (state == State::kReady)
				desc.tooltipPicture = std::round(256.0f * FUCK::GetResolutionScale());
			return FUCK::Card(desc);
		};

		// A part as a card that wide, or as a row when it's 0. Its star is toggled by a click on it or the pad's Y, and in a row the part it
		// opened on is marked by its colour rather than the highlight
		const auto DrawPart = [&](Part* part, float a_side) {
			FUCK::PushID(static_cast<int>(part->index));
			const bool chosen    = part->index == _selected;
			const bool start     = part->index == _initialRow;
			const bool wasFav    = _favourites.contains(part->favourite);
			bool       favourite = wasFav;
			bool       pressed;
			if (a_side > 0.0f) {
				const auto card = DrawCard(*part, a_side, chosen, start, wasFav);
				pressed         = card.clicked;
				favourite       = card.favouriteAsked != wasFav;
			} else {
				if (start)
					FUCK::PushStyleColor(ImGuiCol_Text, initial);
				pressed = FUCK::FavouriteSelectable(part->name.c_str(), chosen && !start, &favourite);
				if (start)
					FUCK::PopStyleColor();
			}
			if (favourite != wasFav) {
				if (favourite)
					_favourites.insert(part->favourite);
				else
					_favourites.erase(part->favourite);
				FUCK::SetFavourite(kFavouritesList, part->favourite.c_str(), favourite);
			}

			// A press on the one chosen takes it, as do E, Enter, the pad's A, and Accept
			if (pressed && settled && !searchSubmitted) {
				if (chosen) {
					_acceptAsk = part->index;
				} else {
					_selected   = part->index;
					_previewAsk = part->index;
				}
			}
			if (FUCK::IsItemFocused())
				focused = part->index;

			// Its name, its editor ID when that differs, and its plugin, or a paint's texture
			if (FUCK::IsItemHovered()) {
				auto tip = part->name;
				if (!part->editorID.empty() && part->editorID != part->name)
					tip += "\n" + part->editorID;
				if (!part->texture.empty())
					tip += "\n" + part->texture;
				else if (!part->plugin.empty())
					tip += "\n" + part->plugin;
				if (start)
					tip = std::format("{}{}{}", tip, tip.empty() ? "" : "\n", "$RACE_PartsStarting"_T);
				if (!tip.empty())
					FUCK::SetTooltip(tip.c_str());
			}
			// The keys and the pad go on from the chosen row, so their highlight and the choice's stay together
			if (chosen && _scrollToSelected && !focusSearch && !_searchActive) {
				if (!FUCK::IsItemFocused())
					FUCK::SetKeyboardFocusHere(-1);
				FUCK::SetScrollHereY(0.5f);
				// On first open the child gets its scroll range and the focus request lands on the next frame
				_scrollToSelected = listAppearing;
			}
			if (chosen && !_cards && std::exchange(_keepInView, false))
				FUCK::SetScrollHereY(0.5f);
			if (focusRow && (chosen || focusFirst)) {
				FUCK::SetKeyboardFocusHere(-1);
				focusRow = false;
			}
			FUCK::PopID();
		};

		const auto DrawParts = [&](const std::vector<Part*>& a_parts) {
			if (!_cards) {
				for (auto* part : a_parts)
					DrawPart(part, 0.0f);
				return;
			}

			// The least width that fits this many a row, measured as CardGrid does
			const auto  gap   = FUCK::GetStyleVarVec(ImGuiStyleVar_ItemSpacing);
			const float avail = FUCK::GetContentRegionAvail().x;
			const float edge  = FUCK::GetWindowPos().x + FUCK::GetWindowSize().x - FUCK::GetCursorScreenPos().x -
			                   FUCK::GetStyleVarVec(ImGuiStyleVar_WindowPadding).x - FUCK::GetStyleVar(ImGuiStyleVar_ScrollbarSize);
			const float width = edge > 0.0f && edge < avail ? edge : avail;
			const float side  = std::max(FUCK::Scale(24.0f), (width + gap.x) / static_cast<float>(_cardColumns) - gap.x - 0.5f);
			FUCK::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap.x, std::max(gap.x, gap.y)));
			const float top = FUCK::GetCursorScreenPos().y;
			FUCK::CardGrid(a_parts.size(), side, 1.0f, true, [&](std::size_t a_index, float a_side) { DrawPart(a_parts[a_index], a_side); });

			// Cards out of view aren't drawn, so the chosen one is scrolled to before it can take the focus. By the rows' height as
			// drawn, as half a pixel out on each adds up over hundreds
			const auto at = std::ranges::find(a_parts, _selected, &Part::index);
			if (at != a_parts.end() && (focusRow || std::exchange(_keepInView, false) || (_scrollToSelected && !focusSearch && !_searchActive))) {
				const auto  columns = static_cast<std::size_t>(_cardColumns);
				const float rowH    = (FUCK::GetCursorScreenPos().y - top) / static_cast<float>((a_parts.size() + columns - 1) / columns);
				const float y       = top - FUCK::GetWindowPos().y + FUCK::GetScrollY() + rowH * static_cast<float>((at - a_parts.begin()) / _cardColumns);
				FUCK::SetScrollY(std::max(0.0f, y - (FUCK::GetWindowSize().y - rowH) * 0.5f));
			}
			FUCK::PopStyleVar();
		};

		// All of this list's made, whatever's filtered out, so they're there by the time they're scrolled to
		if (_cards && !std::exchange(_picturesAsked, true)) {
			std::vector<RacePartPictures::Asked> asked;
			for (const auto& part : _parts) {
				if (part.formID && !part.picturePath.empty())
					asked.push_back({ part.formID, part.picturePath });
			}
			RacePartPictures::GetSingleton()->AskAll(std::move(asked));
		}

		for (auto& [plugin, rows] : groups) {
			if (!_pluginHeaders) {
				DrawParts(rows);
				continue;
			}
			// The chosen part's group opens to show it, once, as the picker opens or a random one's picked
			bool& open = _pluginOpen.try_emplace(plugin, true).first->second;
			if (((_scrollToSelected || searchSubmitted) && std::ranges::any_of(rows, [&](const Part* a_part) { return a_part->index == _selected; })) ||
				(focusRow && focusFirst))
				open = true;
			// FUCK cuts a long name short to clear the count, with the whole of it in a tooltip
			const std::string name = plugin.empty() ? std::string("?") : plugin;
			if (FUCK::StickyHeader(name.c_str(), &open, static_cast<int>(rows.size()), 0))
				DrawParts(rows);
		}

		// Preview where keyboard or pad focus lands, a frame after the press. A click on the row already selects it.
		// Leave the selection alone when a click on the star changes focus
		const bool clicking = FUCK::IsMouseDown(ImGuiMouseButton_Left) || FUCK::IsMouseDown(ImGuiMouseButton_Right);
		if (settled && !focusSearch && !_searchActive && !clicking && focused && focused != _navFocus && *focused != _selected) {
			_selected   = *focused;
			_previewAsk = *focused;
		}
		if (settled || (focused && *focused == _selected))
			_navFocus = focused;

		// Nothing to scroll to, so the list doesn't go on taking the focus
		if (settled && !std::ranges::contains(visible, _selected))
			_scrollToSelected = false;

		// A random one of those showing, other than the one chosen
		if (_randomAsk && settled) {
			std::erase(visible, _selected);
			if (!visible.empty()) {
				static std::mt19937 rng{ std::random_device{}() };
				_selected         = visible[std::uniform_int_distribution<std::size_t>(0, visible.size() - 1)(rng)];
				_previewAsk       = _selected;
				_scrollToSelected = true;
			}
		}
		_randomAsk = false;
		if (shown == 0)
			FUCK::TextDisabled("%s", "$RACE_PartsNoMatch"_T);
		FUCK::PopScale();
		FUCK::EndStickyList();
		FUCK::EndDisabled();
	}
	FUCK::EndChild();

	FUCK::BeginDisabled(focusSearch);
	FUCK::SameLine();

	FUCK::BeginChild("##RACE_PartRight", ImVec2(rightW, columnH), false);
	{
		FUCK::Header("$RACE_PartsFilter"_T);
		FUCK::BeginChild("##RACE_PartPlugins", ImVec2(0.0f, 0.0f), true);
		filtersPane = FUCK::BeginNavPane();
		// A little smaller, so longer plugin names fit the narrow column
		FUCK::PushScale(0.85f);
		(void)FUCK::Checkbox("$RACE_PartsFavourites"_T, &_favouritesOnly, false, false);
		if (FUCK::Checkbox("$RACE_PartsPluginHeaders"_T, &_pluginHeaders, false, false))
			SaveFavourites();
		// The pad stays in here, so the pictures' controls and the checkbox to go back to the menu's own are too
		if (onPad) {
			drawPictures(false);
			if (_cards)
				drawPerRow(FUCK::GetContentRegionAvail().x);
		}
		if ((_standingIn || HasOther()) && onPad) {
			auto* settings = RaceSettings::GetSingleton();
			if (FUCK::Checkbox("$RACE_ReplaceParts"_T, _standingIn ? &settings->widget.replaceOpenParts : &settings->widget.replaceParts, false, false))
				settings->Save();
		}
		if (!_tags.empty()) {
			FUCK::SetNextItemOpen(_tagsOpen);
			_tagsOpen = FUCK::TreeNode("$RACE_PartsTags"_T);
			if (_tagsOpen) {
				for (auto& tag : _tags) {
					FUCK::PushID(tag.name.c_str());
					(void)FUCK::Checkbox(tag.label.c_str(), &tag.on, false, false);
					FUCK::PopID();
				}
				FUCK::TreePop();
			}
		}
		FUCK::Separator();
		const float boxW = FUCK::GetFrameHeight() + FUCK::GetStyleVarVec(ImGuiStyleVar_ItemInnerSpacing).x;
		for (auto& plugin : _plugins) {
			FUCK::PushID(plugin.name.c_str());
			const bool cut = boxW + FUCK::CalcTextSize(plugin.name.c_str()).x > FUCK::GetContentRegionAvail().x;  // its name runs past the column
			(void)FUCK::Checkbox(plugin.name.c_str(), &plugin.on, false, false);
			if (cut && FUCK::IsItemHovered())
				FUCK::SetTooltip(plugin.name.c_str());
			FUCK::PopID();
		}
		filtersFocused = FUCK::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
		FUCK::PopScale();
		FUCK::EndChild();
	}
	FUCK::EndChild();

	const float footerTop = FUCK::GetCursorScreenPos().y;
	if (!onPad) {
		// How many a row on the left, as in Presets, and the checkbox against the right edge, by its width as last drawn less the
		// padding FUCK adds past the box
		const float left        = FUCK::GetCursorScreenPos().x;
		const float widgetScale = FUCK::GetTextLineHeight() / 30.0f;
		if (_picturesWidth <= 0.0f)
			_picturesWidth = FUCK::CalcTextSize("$RACE_PartsCards"_T).x + 8.0f * widgetScale + FUCK::GetFrameHeight();
		if (_cards)
			drawPerRow(std::floor(avail.x * 0.36f));
		else
			FUCK::Dummy(ImVec2(0.0f, 0.0f));
		FUCK::SameLine();
		FUCK::SetCursorScreenPos(ImVec2(left + avail.x - _picturesWidth, FUCK::GetCursorScreenPos().y));
		drawPictures(true);
		_picturesWidth = FUCK::GetItemRectSize().x - 16.0f * widgetScale;
	}

	// How many show, and the chosen part's plugin, under their columns
	FUCK::AlignTextToFramePadding();
	FUCK::TextDisabled("%zu", shown);
	if (const auto pictures = RacePartPictures::GetSingleton()->GetProgress(); pictures.total) {
		FUCK::SameLine(0.0f, spacing * 2.0f);
		FUCK::TextDisabled("%s %zu / %zu", "$RACE_PartsMaking"_T, pictures.done, pictures.total);
	}
	// The plugin against the right edge, reaching back as far as the count, and only cut short past that
	if (chosenPart && !chosenPart->plugin.empty()) {
		const float countEnd = FUCK::GetItemRectMax().x + spacing * 2.0f;
		FUCK::SameLine();
		const float right = FUCK::GetCursorScreenPos().x + FUCK::GetContentRegionAvail().x;
		bool        cut   = false;
		const auto  text  = FitText(chosenPart->plugin, std::max(0.0f, right - countEnd), &cut);
		FUCK::SetCursorScreenPos(ImVec2(right - FUCK::CalcTextSize(text.c_str()).x, FUCK::GetCursorScreenPos().y));
		FUCK::TextDisabled("%s", text.c_str());
		if (cut && FUCK::IsItemHovered())
			FUCK::SetTooltip(chosenPart->plugin.c_str());
	}

	// The hints on one row, an extra gap left at the right
	const bool                   making      = RacePartPictures::GetSingleton()->GetProgress().total > 0;
	const std::string            remakeLabel = std::string(making ? "$RACE_PortraitsStop"_T : "$RACE_PartsRemake"_T) + "###RACE_RemakePictures";
	std::vector<PanelKeys::Hint> hints{
		{ "$RACE_PartsAccept"_T, PanelKeys::kAccept },
		{ "$RACE_PartsCancel"_T, PanelKeys::kCancel },
		{ "$RACE_PartsCompare"_T, PanelKeys::kCompare },
		{ "$RACE_PartsRandom"_T, PanelKeys::kRandom },
	};
	if (_cards)
		hints.push_back({ remakeLabel.c_str(), PanelKeys::kRemakePortraits, false, making ? "$RACE_PartsRemake"_T : "$RACE_PortraitsStop"_T });
	const auto hinted = PanelKeys::DrawHintBar(hints, FUCK::GetContentRegionAvail().x - spacing * 3.0f, spacing * 3.0f, _hintScale);
	_footerHeight = FUCK::GetCursorScreenPos().y - footerTop;
	if (hinted.clicked == 0 && settled && !searchSubmitted)
		_acceptAsk = _selected;
	if (hinted.clicked == 1 && !tabLeavesSearch)
		_cancelAsk = true;
	const bool compareHeld = hinted.held == 2;  // held with the mouse, as with the key
	if (hinted.clicked == 3 && settled)
		_randomAsk = true;
	bool remake = hinted.clicked == 4 && settled;

	if (settled) {
		// Enter and Esc can end an edit in InputText. Leave that press with the field
		const bool editing = focusSearch || searchSubmitted || activeBeforeSearch || FUCK::IsAnyItemActive();
		if (!editing && !filtersFocused && RaceWidget::CanFocusSearch() &&
			(FUCK::IsKeyPressed(PanelKeys::kAccept.keyboardEvent, false) || FUCK::IsKeyPressed(ImGuiKey_Enter, false) ||
			 FUCK::IsKeyPressed(ImGuiKey_KeypadEnter, false)))
			_acceptAsk = _selected;

		// With the field unfocused, Esc clears the search first
		if (!editing && FUCK::IsKeyPressed(ImGuiKey_Escape, false)) {
			if (_search.empty())
				_cancelAsk = true;
			else
				_search.clear();
		}
		if ((tabPressed && !tabLeavesSearch) || FUCK::IsKeyPressed(PanelKeys::kCancel.gamepadEvent, false))
			_cancelAsk = true;

		if (!editing && (FUCK::IsKeyPressed(PanelKeys::kRandom.keyboardEvent, false) ||
		                 (PanelKeys::HasPanelPadFocus() && FUCK::IsKeyPressed(PanelKeys::kRandom.gamepadEvent, false))))
			_randomAsk = true;
		if (_cards && !editing && (FUCK::IsKeyPressed(PanelKeys::kRemakePortraits.keyboardEvent, false) ||
		                           (PanelKeys::HasPanelPadFocus() && FUCK::IsKeyPressed(PanelKeys::kRemakePortraits.gamepadEvent, false))))
			remake = true;

		// The part it opened on while Compare's held, then back to the one chosen
		const bool comparing = compareHeld || FUCK::IsKeyDown(PanelKeys::kCompare.keyboardEvent) ||
		                       (PanelKeys::HasPanelPadFocus() && FUCK::IsKeyDown(PanelKeys::kCompare.gamepadEvent));
		if (comparing != _comparing) {
			_comparing  = comparing;
			_previewAsk = comparing ? _initial : _selected;
		}
	}
	if (remake && making) {
		RacePartPictures::GetSingleton()->Pause();
	} else if (remake) {
		for (auto& part : _parts)
			part.picture = {};
		if (std::ranges::any_of(_parts, [](const Part& a_part) { return !a_part.texture.empty(); }))
			RacePartPictures::ClearPaints();
		else
			RacePartPictures::GetSingleton()->Clear();
		_picturesAsked = false;
	}

	FUCK::EndDisabled();
	if (settled && !focusSearch && !_searchActive && !searchSubmitted)
		FUCK::NavHandoff(partsPane, filtersPane);
	FUCK::PopItemFlag();
}

// The favourites from FUCK, and the view from parts.ini
void RacePartPicker::LoadFavourites()
{
	FUCK::ForEachFavourite(kFavouritesList, [&](const char* a_part) { _favourites.insert(a_part); });

	CSimpleIniA ini;
	ini.SetUnicode();
	if (ini.LoadFile(PartsIniPath().c_str()) >= 0) {
		_pluginHeaders = ini.GetBoolValue("View", "PluginHeaders", false);
		_cards         = ini.GetBoolValue("View", "Cards", false);
		_cardColumns   = std::clamp(static_cast<int>(ini.GetLongValue("View", "Columns", 3)), 2, 6);
	}

	// Pictures from an older version are made again
	if (ini.GetLongValue("Pictures", "Version", 0) < kPictureVersion && RacePartPictures::GetSingleton()->Clear())
		SaveFavourites();
}

// The view, as FUCK saves the favourites itself
void RacePartPicker::SaveFavourites() const
{
	CSimpleIniA ini;
	ini.SetUnicode();
	if (_pluginHeaders)
		ini.SetBoolValue("View", "PluginHeaders", true);
	if (_cards)
		ini.SetBoolValue("View", "Cards", true);
	if (_cardColumns != 3)
		ini.SetLongValue("View", "Columns", _cardColumns);
	ini.SetLongValue("Pictures", "Version", kPictureVersion);
	std::error_code ec;
	fs::create_directories(FUCK::PluginSettings().GetConfigDirectory(), ec);
	ini.SaveFile(PartsIniPath().c_str());
}
