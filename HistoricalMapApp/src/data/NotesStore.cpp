#include "NotesStore.h"

#include <Hazel/Core/Log.h>
#include <yaml-cpp/yaml.h>

#include <fstream>
#include <sstream>
#include <filesystem>

namespace HistoricalMap {

	bool NotesStore::Load(const std::string& path)
	{
		std::error_code ec;
		if (!std::filesystem::exists(path, ec))
			return false;   // first run — silent

		std::ifstream in(path);
		if (!in) return false;
		std::stringstream ss; ss << in.rdbuf();

		YAML::Node root;
		try { root = YAML::Load(ss.str()); }
		catch (const std::exception& e)
		{
			HZ_WARN("NotesStore: parse error in {}: {}", path, e.what());
			return false;
		}
		if (!root || !root["notes"] || !root["notes"].IsSequence())
			return false;

		m_Notes.clear();
		for (const auto& n : root["notes"])
		{
			Note note;
			try
			{
				if (n["title"])   note.Title   = n["title"].as<std::string>("");
				if (n["text"])    note.Text    = n["text"].as<std::string>("");
				if (n["year"])    note.Year    = n["year"].as<int>(0);
				if (n["context"]) note.Context = n["context"].as<std::string>("");
			}
			catch (...) { continue; }
			m_Notes.push_back(std::move(note));
		}
		HZ_INFO("NotesStore: loaded {} note(s) from {}", m_Notes.size(), path);
		return true;
	}

	bool NotesStore::Save(const std::string& path) const
	{
		YAML::Emitter e;
		e << YAML::BeginMap;
		e << YAML::Key << "notes" << YAML::Value << YAML::BeginSeq;
		for (const auto& n : m_Notes)
		{
			e << YAML::BeginMap;
			e << YAML::Key << "title"   << YAML::Value << n.Title;
			e << YAML::Key << "text"    << YAML::Value << n.Text;
			e << YAML::Key << "year"    << YAML::Value << n.Year;
			e << YAML::Key << "context" << YAML::Value << n.Context;
			e << YAML::EndMap;
		}
		e << YAML::EndSeq;
		e << YAML::EndMap;

		std::ofstream out(path);
		if (!out)
		{
			HZ_WARN("NotesStore: could not open {} for write", path);
			return false;
		}
		out << e.c_str();
		return true;
	}

} // namespace HistoricalMap
