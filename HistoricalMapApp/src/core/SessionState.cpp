#include "SessionState.h"

#include <Hazel/Core/Log.h>
#include <yaml-cpp/yaml.h>

#include <fstream>
#include <sstream>
#include <filesystem>

namespace HistoricalMap {

	bool LoadSession(const std::string& path, SessionState& out)
	{
		std::error_code ec;
		if (!std::filesystem::exists(path, ec))
			return false;  // first run — silent

		std::ifstream in(path);
		if (!in) return false;
		std::stringstream ss; ss << in.rdbuf();

		YAML::Node root;
		try { root = YAML::Load(ss.str()); }
		catch (const std::exception& e)
		{
			HZ_WARN("SessionState: parse error in {} : {}", path, e.what());
			return false;
		}
		if (!root || !root.IsMap()) return false;

		const auto asInt = [](const YAML::Node& n, int fallback) {
			try { return n ? n.as<int>() : fallback; } catch (...) { return fallback; }
		};
		const auto asFloat = [](const YAML::Node& n, float fallback) {
			try { return n ? n.as<float>() : fallback; } catch (...) { return fallback; }
		};
		const auto asBool = [](const YAML::Node& n, bool fallback) {
			try { return n ? n.as<bool>() : fallback; } catch (...) { return fallback; }
		};
		const auto asStr = [](const YAML::Node& n) {
			try { return n ? n.as<std::string>() : std::string{}; } catch (...) { return std::string{}; }
		};

		out.Year         = asInt  (root["year"],         out.Year);
		out.Playing      = asBool (root["playing"],      out.Playing);
		out.Loop         = asBool (root["loop"],         out.Loop);
		out.PlaySpeed    = asFloat(root["playSpeed"],    out.PlaySpeed);
		out.ShowOverlays = asBool (root["showOverlays"], out.ShowOverlays);
		out.CameraX      = asFloat(root["cameraX"],      out.CameraX);
		out.CameraY      = asFloat(root["cameraY"],      out.CameraY);
		out.CameraZoom   = asFloat(root["cameraZoom"],   out.CameraZoom);
		out.SelectedCivName = asStr(root["selectedCiv"]);
		out.ProfileName     = asStr(root["profileName"]);
		out.LanguageIdx     = asInt(root["language"], out.LanguageIdx);
		out.AnchorWindows   = asBool(root["anchorWindows"], out.AnchorWindows);
		out.AutoEnrich      = asBool(root["autoEnrich"], out.AutoEnrich);
		out.DisplayMode     = asInt(root["displayMode"], out.DisplayMode);
		out.SearchAutoSave  = asBool(root["searchAutoSave"], out.SearchAutoSave);
		out.AutoAnalyze     = asBool(root["autoAnalyze"], out.AutoAnalyze);
		if (root["favorites"] && root["favorites"].IsSequence())
		{
			out.Favorites.clear();
			for (const auto& f : root["favorites"])
				try { out.Favorites.push_back(f.as<std::string>()); } catch (...) {}
		}
		return true;
	}

	bool SaveSession(const std::string& path, const SessionState& in)
	{
		YAML::Emitter e;
		e << YAML::BeginMap;
		e << YAML::Key << "year"         << YAML::Value << in.Year;
		e << YAML::Key << "playing"      << YAML::Value << in.Playing;
		e << YAML::Key << "loop"         << YAML::Value << in.Loop;
		e << YAML::Key << "playSpeed"    << YAML::Value << in.PlaySpeed;
		e << YAML::Key << "showOverlays" << YAML::Value << in.ShowOverlays;
		e << YAML::Key << "cameraX"      << YAML::Value << in.CameraX;
		e << YAML::Key << "cameraY"      << YAML::Value << in.CameraY;
		e << YAML::Key << "cameraZoom"   << YAML::Value << in.CameraZoom;
		e << YAML::Key << "selectedCiv"  << YAML::Value << in.SelectedCivName;
		e << YAML::Key << "profileName"  << YAML::Value << in.ProfileName;
		e << YAML::Key << "language"     << YAML::Value << in.LanguageIdx;
		e << YAML::Key << "anchorWindows" << YAML::Value << in.AnchorWindows;
		e << YAML::Key << "autoEnrich"   << YAML::Value << in.AutoEnrich;
		e << YAML::Key << "displayMode"  << YAML::Value << in.DisplayMode;
		e << YAML::Key << "searchAutoSave" << YAML::Value << in.SearchAutoSave;
		e << YAML::Key << "autoAnalyze"  << YAML::Value << in.AutoAnalyze;
		e << YAML::Key << "favorites"    << YAML::Value << YAML::BeginSeq;
		for (const auto& f : in.Favorites) e << f;
		e << YAML::EndSeq;
		e << YAML::EndMap;

		std::ofstream out(path);
		if (!out)
		{
			HZ_WARN("SessionState: could not open {} for write", path);
			return false;
		}
		out << e.c_str();
		return true;
	}

} // namespace HistoricalMap
