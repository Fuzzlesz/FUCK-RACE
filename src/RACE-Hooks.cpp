#include "RACE-Anims.h"
#include "RACE-Camera.h"
#include "RACE-Hooks.h"
#include "RACE-Inventory.h"
#include "RACE-Widget.h"

namespace Hooks
{
	struct SetFormEditorID
	{
		static bool thunk(RE::TESIdleForm* a_this, const char* a_str)
		{
			if (!clib_util::string::is_empty(a_str)) {
				if (const std::string_view str(a_str); !str.starts_with("pa_")) {
					RaceAnimManager::GetSingleton()->AddIdle(a_str, a_this);
				}
			}
			return func(a_this, a_str);
		}

		static inline REL::Relocation<decltype(thunk)> func;
		static inline constexpr std::size_t            idx{ 0x33 };
	};

	// Let the movie see the native camera. Only preserve the composed view across updates that run outside the movie
	thread_local bool g_advancingRaceMenu = false;

	struct RaceSexCamera_Update
	{
		static void thunk(RE::RaceSexCamera* a_this)
		{
			if (RaceInventory::IsOpen())
				return;
			func(a_this);
			if (!g_advancingRaceMenu)
				RaceCamera::GetSingleton()->RestoreComposedViewAfterNativeUpdate(a_this->cameraRoot.get());
		}

		static inline REL::Relocation<decltype(thunk)> func;
		static inline constexpr std::size_t            idx{ 0x02 };
	};

	// The Journal can briefly hide and reopen the cursor while it opens the save list over RaceMenu.
	struct CursorMenu_ProcessMessage
	{
		static RE::UI_MESSAGE_RESULTS thunk(RE::CursorMenu* a_this, RE::UIMessage& a_message)
		{
			if (auto ui = RE::UI::GetSingleton();
				a_message.type == RE::UI_MESSAGE_TYPE::kHide &&
				FUCK::GetInputDevice() == FUCK::InputDevice::kMouseKeyboard &&
				 ui &&
				!ui->closingAllMenus &&
				 ui->IsMenuOpen(RE::CursorMenu::MENU_NAME)  &&
				(ui->IsMenuOpen(RE::JournalMenu::MENU_NAME) || RaceInventory::IsOpen()) &&
				 ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME) &&
				!ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME) &&
				!ui->IsMenuOpen(RE::Console::MENU_NAME)) {
				return RE::UI_MESSAGE_RESULTS::kIgnore;
			}
			return func(a_this, a_message);
		}

		static inline REL::Relocation<decltype(thunk)> func;
		static inline constexpr std::size_t            idx{ 0x04 };
	};

	// The mouse and sticks turn and zoom in RaceMenu through this, whichever menu's on top
	struct RaceSexMenu_CanProcess
	{
		static bool thunk(RE::MenuEventHandler* a_this, RE::InputEvent* a_event)
		{
			return !RaceInventory::IsOpen() && func(a_this, a_event);
		}

		static inline REL::Relocation<decltype(thunk)> func;
		static inline constexpr std::size_t            idx{ 0x01 };
	};

	struct RaceSexMenu_AdvanceMovie
	{
		static void thunk(RE::RaceSexMenu* a_this, float a_interval, std::uint32_t a_currentTime)
		{
			// Held still under the inventory, so it doesn't fight over the camera or act on keys meant for the inventory
			if (RaceInventory::IsOpen()) {
				RaceInventory::OnFrame();
				return;
			}

			const bool wasAdvancing = std::exchange(g_advancingRaceMenu, true);
			RaceCamera::GetSingleton()->Revert();

			func(a_this, a_interval, a_currentTime);

			RaceWidget::GetSingleton()->OnAdvanceMovie(a_this);

			RaceCamera::GetSingleton()->Update(a_interval);
			g_advancingRaceMenu = wasAdvancing;
		}

		static inline REL::Relocation<decltype(thunk)> func;
		static inline constexpr std::size_t            idx{ 0x05 };
	};

	void Install()
	{
		stl::write_vfunc<SetFormEditorID>(RE::TESIdleForm::VTABLE[0]);
		stl::write_vfunc<RaceSexMenu_AdvanceMovie>(RE::VTABLE_RaceSexMenu[0]);
		stl::write_vfunc<RaceSexMenu_CanProcess>(RE::VTABLE_RaceSexMenu[1]);
		if (!REL::Module::IsVR())
			stl::write_vfunc<CursorMenu_ProcessMessage>(RE::CursorMenu::VTABLE[0]);
	}

	void InstallLate()
	{
		if (!REL::Module::IsVR())
			stl::write_vfunc<RaceSexCamera_Update>(RE::VTABLE_RaceSexCamera[0]);
	}
}
