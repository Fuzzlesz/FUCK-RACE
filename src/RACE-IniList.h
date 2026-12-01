#pragma once

// A list of names in an ini section, each saved as the value of a repeated "Name" key, e.g. Name = [Author] My Preset.jslot
// A name saved as a key of its own breaks on some names: one starting with [ reads back as a section header, and an =, or a
// leading ; or #, cuts it short. As a value it's kept as written. Call SetMultiKey() on the ini before loading or saving it
namespace IniList
{
	inline constexpr const char* kKey = "Name";

	// Every name in the section, including any an older version saved as keys
	inline std::vector<std::string> Read(const CSimpleIniA& a_ini, const char* a_section)
	{
		std::vector<std::string> names;
		bool                     listed = false;

		CSimpleIniA::TNamesDepend keys;
		a_ini.GetAllKeys(a_section, keys);
		for (const auto& key : keys) {
			if (std::strcmp(key.pItem, kKey) != 0) {
				names.emplace_back(key.pItem);
				continue;
			}
			if (std::exchange(listed, true))
				continue;

			CSimpleIniA::TNamesDepend values;
			a_ini.GetAllValues(a_section, kKey, values);
			for (const auto& value : values)
				names.emplace_back(value.pItem);
		}
		return names;
	}

	template <class Names>
	void Write(CSimpleIniA& a_ini, const char* a_section, const Names& a_names)
	{
		for (const auto& name : a_names)
			a_ini.SetValue(a_section, kKey, name.c_str(), nullptr, false);
	}
}
