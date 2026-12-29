#include "RACE-Inventory.h"

#include "RACE-Camera.h"
#include "RACE-Widget.h"

namespace
{
	// The inventory, and a book opened from it
	constexpr std::array MENUS{ RE::InventoryMenu::MENU_NAME, RE::BookMenu::MENU_NAME };

	std::atomic<bool> g_open{ false };
	std::uint32_t     g_closing        = 0;  // counts each open and close, so a close that's been overtaken does nothing
	int               g_reopenFrames   = 0;  // left to wait for the inventory again after a book
	int               g_blockFrames    = 0;  // left to try BlockMagic() for
	bool              g_wasFirstPerson = false;

	// The topmost menu gets the keys, and RaceMenu sits above these, so they're made to open above it
	template <std::size_t N>
	struct Above
	{
		static RE::IMenu* Create()
		{
			auto* menu = create();
			if (menu && RaceWidget::GetSingleton()->IsRaceMenuOpen())
				menu->depthPriority = 4;  // RaceMenu's is 3
			return menu;
		}

		static bool Install()
		{
			auto*      ui = RE::UI::GetSingleton();
			const auto it = ui->menuMap.find(MENUS[N]);
			if (it == ui->menuMap.end() || !it->second.create)
				return false;
			if (it->second.create != Create) {
				create            = it->second.create;
				it->second.create = Create;
			}
			return true;
		}

		static inline RE::UI::Create_t* create = nullptr;
	};

	std::uint32_t Key()
	{
		return RE::ControlMap::GetSingleton()->GetMappedKey(RE::UserEvents::GetSingleton()->quickInventory, RE::INPUT_DEVICE::kKeyboard);
	}

	bool AnyOpen()
	{
		auto* ui = RE::UI::GetSingleton();
		return ui && std::ranges::any_of(MENUS, [&](std::string_view a_name) { return ui->IsMenuOpen(a_name); });
	}

	void SetOpen(bool a_open)
	{
		if (g_open.exchange(a_open) == a_open)
			return;
		if (auto* movie = RaceWidget::GetSingleton()->GetCachedMenuMovie())
			movie->SetVisible(!a_open);
		if (!a_open) {
			auto* view = RaceCamera::GetSingleton();
			view->ReturnToKeptView();
			view->Update(0.0f);  // shown now, so no frame has the game's camera
		}
	}

	// Once whatever had the camera has let it go, which it can do some tasks after the menu closes. Tasks queued by tasks all run in the
	// same frame, so nothing's drawn between
	void Close(std::uint32_t a_closing, bool a_book, int a_tasks = 40)
	{
		SKSE::GetTaskInterface()->AddUITask([=] {
			constexpr int REOPEN_FRAMES = 30;  // the game opens the inventory again after a book, but not at once

			if (a_closing != g_closing)
				return;
			if (a_tasks > 0) {
				Close(a_closing, a_book, a_tasks - 1);
			} else if (a_book) {
				RaceCamera::GetSingleton()->HoldShownView();
				g_reopenFrames = REOPEN_FRAMES;
			} else if (!AnyOpen()) {
				SetOpen(false);
			}
		});
	}

	class NothingHandler : public RE::GFxFunctionHandler
	{
	public:
		void Call(Params&) override {}
	};

	// SkyUI's shortcut from the inventory to the magic menu does nothing here, as that would open behind RaceMenu. False until the menu's
	// set itself up, which takes a few frames
	bool BlockMagic()
	{
		const auto   movie = RE::UI::GetSingleton()->GetMovieView(RE::InventoryMenu::MENU_NAME);
		RE::GFxValue menu, original, nothing;
		if (!movie || !movie->GetVariable(&menu, "_root.Menu_mc") || !menu.IsObject() || !menu.GetMember("openMagicMenu", &original) || !original.IsObject())
			return false;
		movie->CreateFunction(&nothing, new NothingHandler());
		menu.SetMember("openMagicMenu", nothing);
		return true;
	}

	class OpenHandler : public RE::GFxFunctionHandler
	{
	public:
		void Call(Params&) override { RaceInventory::Open(); }
	};
}

namespace RaceInventory
{
	bool IsOpen() { return g_open; }

	void Open()
	{
		SKSE::GetTaskInterface()->AddUITask([] {
			auto* widget = RaceWidget::GetSingleton();
			auto* camera = RE::PlayerCamera::GetSingleton();
			if (!camera || !widget->IsRaceMenuOpen() || widget->IsSystemMenuTakingInput() || widget->IsCameraInputLocked() ||
				!Above<0>::Install())
				return;
			(void)Above<1>::Install();

			// Mods that show the player in the inventory go back to first person after if that's what the game was in, which hides
			// their body in RaceMenu. So it's in third person first, and back in first once RaceMenu closes
			auto* view = RaceCamera::GetSingleton();
			view->KeepNativeView();
			if (camera->IsInFirstPerson()) {
				g_wasFirstPerson = true;
				camera->ForceThirdPerson();
			}
			camera->Update();
			view->ShowKeptView();
			view->Update(0.0f);  // our offsets back on, as the inventory's camera carries on from what's shown

			RE::UIMessageQueue::GetSingleton()->AddMessage(RE::InventoryMenu::MENU_NAME, RE::UI_MESSAGE_TYPE::kShow, nullptr);
		});
	}

	void OnMenu(std::string_view a_name, bool a_opening)
	{
		constexpr int BLOCK_FRAMES = 60;

		if (!RaceWidget::GetSingleton()->IsRaceMenuOpen() || !std::ranges::contains(MENUS, a_name))
			return;
		++g_closing;
		g_reopenFrames = 0;
		if (a_opening) {
			SetOpen(true);
			if (a_name == RE::InventoryMenu::MENU_NAME)
				g_blockFrames = BLOCK_FRAMES;
		} else {
			RaceCamera::GetSingleton()->KeepShownView();
			Close(g_closing, a_name == RE::BookMenu::MENU_NAME);
		}
	}

	void OnFrame()
	{
		if (g_blockFrames > 0 && (--g_blockFrames, BlockMagic()))
			g_blockFrames = 0;
		if (g_reopenFrames > 0 && --g_reopenFrames == 0 && !AnyOpen())
			SetOpen(false);
	}

	void OnRaceMenuClose()
	{
		++g_closing;
		g_open         = false;
		g_reopenFrames = 0;
		g_blockFrames  = 0;
		if (std::exchange(g_wasFirstPerson, false)) {
			SKSE::GetTaskInterface()->AddTask([] {
				if (auto* camera = RE::PlayerCamera::GetSingleton())
					camera->ForceFirstPerson();
			});
		}
	}

	void AddToBar(RE::GFxMovie* a_movie, RE::GFxValue& a_menu, RE::GFxValue& a_panel, bool a_shown)
	{
		constexpr const char* OPEN = "FUCK_openInventory";

		RE::GFxValue listener[3], buttons;
		a_movie->CreateString(&listener[0], "click");
		listener[1] = a_menu;
		a_movie->CreateString(&listener[2], OPEN);

		// The bar's buttons are used again for others as it changes, and keep what they did before
		if (a_panel.GetMember("buttons", &buttons) && buttons.IsArray()) {
			for (std::uint32_t i = 0; i < buttons.GetArraySize(); ++i) {
				RE::GFxValue button;
				if (buttons.GetElement(i, &button) && button.IsObject())
					button.Invoke("removeEventListener", nullptr, listener, 3);
			}
		}

		const auto key = Key();
		if (!a_shown || key == RE::ControlMap::kInvalid)
			return;

		if (!a_menu.HasMember(OPEN)) {
			RE::GFxValue open;
			a_movie->CreateFunction(&open, new OpenHandler());
			a_menu.SetMember(OPEN, open);
		}

		RE::GFxValue data, text, controls, button;
		a_movie->CreateObject(&data);
		a_movie->CreateObject(&controls);
		a_movie->CreateString(&text, "$RACE_Inventory"_T);
		controls.SetMember("keyCode", RE::GFxValue(static_cast<double>(key)));
		data.SetMember("text", text);
		data.SetMember("controls", controls);
		if (!a_panel.Invoke("addButton", &button, &data, 1) || !button.IsObject())
			return;  // the bar's full

		button.Invoke("removeAllEventListeners", nullptr, listener, 1);
		button.SetMember("disabled", RE::GFxValue(false));
		button.Invoke("addEventListener", nullptr, listener, 3);

		RE::GFxValue instant(true);
		a_panel.Invoke("updateButtons", nullptr, &instant, 1);
	}

	void HookBar(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu)
	{
		class BarHandler : public RE::GFxFunctionHandler
		{
		public:
			void Call(Params& a_params) override
			{
				if (!a_params.thisPtr)
					return;
				a_params.thisPtr->Invoke("FUCK_origUpdateBottomBar", a_params.retVal, a_params.args, a_params.argCount);

				RE::GFxValue panel, platform;
				if (a_params.thisPtr->GetMember("navPanel", &panel) && panel.IsObject())
					AddToBar(a_params.movie, *a_params.thisPtr, panel,
						a_params.thisPtr->GetMember("_platform", &platform) && platform.IsNumber() && platform.GetNumber() == 0.0);
			}
		};

		RE::GFxValue original, handler;
		if (a_menu.HasMember("FUCK_origUpdateBottomBar") || !a_menu.GetMember("updateBottomBar", &original) || !original.IsObject())
			return;
		a_menu.SetMember("FUCK_origUpdateBottomBar", original);
		a_movie->CreateFunction(&handler, new BarHandler());
		a_menu.SetMember("updateBottomBar", handler);
		a_menu.Invoke("updateBottomBar", nullptr, nullptr, 0);
	}
}
