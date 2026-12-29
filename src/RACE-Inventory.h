#pragma once

// The game's inventory opened over RaceMenu, which is hidden and held still until it's closed, as it is for a book read from there
namespace RaceInventory
{
	bool IsOpen();
	void Open();

	void OnMenu(std::string_view a_name, bool a_opening);
	void OnFrame();  // while it's open
	void OnRaceMenuClose();

	// A button for it at the end of a bottom bar, for mouse and keyboard. HookBar() adds it each time a menu of RaceMenu's builds its bar
	void HookBar(RE::GFxMovieView* a_movie, RE::GFxValue& a_menu);
	void AddToBar(RE::GFxMovie* a_movie, RE::GFxValue& a_menu, RE::GFxValue& a_panel, bool a_shown);
}
