#include "DataLocalization.h"
#include "Localization.h"

#include <Hazel/Core/Log.h>
#include <yaml-cpp/yaml.h>

#include <fstream>
#include <sstream>
#include <unordered_map>

namespace HistoricalMap {

	static std::unordered_map<std::string, std::string> s_Table;

	namespace DataLocalization
	{
		bool Load(const std::string& path)
		{
			std::ifstream in(path);
			if (!in)
			{
				HZ_WARN("DataLocalization: could not open '{}' — data stays English.", path);
				return false;
			}
			std::stringstream ss; ss << in.rdbuf();

			YAML::Node root;
			try { root = YAML::Load(ss.str()); }   // JSON is a YAML subset
			catch (const std::exception& e)
			{
				HZ_WARN("DataLocalization: parse error in '{}': {}", path, e.what());
				return false;
			}
			if (!root || !root.IsMap()) return false;

			s_Table.clear();
			for (const auto& kv : root)
			{
				try
				{
					s_Table.emplace(kv.first.as<std::string>(),
					                kv.second.as<std::string>());
				}
				catch (...) {}
			}
			HZ_INFO("DataLocalization: {} translation(s) from '{}'", s_Table.size(), path);
			return !s_Table.empty();
		}

		void AddRuntime(const std::string& en, const std::string& zh)
		{
			if (en.empty() || zh.empty() || en == zh) return;
			// Never clobber a curated translation from lang_zh.json.
			s_Table.emplace(en, zh);
		}
	}

	const std::string& LD(const std::string& english)
	{
		if (GetLanguage() == Language::English || s_Table.empty())
			return english;
		auto it = s_Table.find(english);
		return it != s_Table.end() ? it->second : english;
	}

} // namespace HistoricalMap
