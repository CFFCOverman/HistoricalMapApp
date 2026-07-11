#include "AnalysisHistory.h"

#include <Hazel/Core/Log.h>
#include <yaml-cpp/yaml.h>

#include <climits>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace HistoricalMap {

	// ------------------------------------------------------------------
	//  Emit helpers
	// ------------------------------------------------------------------

	static void EmitHit(YAML::Emitter& e, const SearchHit& h)
	{
		e << YAML::BeginMap;
		e << YAML::Key << "title"     << YAML::Value << h.Title;
		e << YAML::Key << "snippet"   << YAML::Value << h.Snippet;
		e << YAML::Key << "url"       << YAML::Value << h.Url;
		e << YAML::Key << "provider"  << YAML::Value << h.Provider;
		e << YAML::Key << "channel"   << YAML::Value << h.Channel;
		e << YAML::Key << "kind"      << YAML::Value << (int)h.Kind;
		e << YAML::Key << "year"      << YAML::Value << h.Year;
		e << YAML::Key << "lat"       << YAML::Value << h.Lat;
		e << YAML::Key << "lon"       << YAML::Value << h.Lon;
		e << YAML::Key << "hasCoords" << YAML::Value << h.HasCoords;
		e << YAML::Key << "saved"     << YAML::Value << h.Saved;
		e << YAML::Key << "grounded"  << YAML::Value << h.Grounded;
		e << YAML::EndMap;
	}

	static void EmitChain(YAML::Emitter& e, const char* key,
	                      const std::vector<AnalysisChainNode>& chain)
	{
		e << YAML::Key << key << YAML::Value << YAML::BeginSeq;
		for (const auto& n : chain)
		{
			e << YAML::BeginMap;
			e << YAML::Key << "link" << YAML::Value << n.Link;
			e << YAML::Key << "hit"  << YAML::Value;
			EmitHit(e, n.Hit);
			e << YAML::EndMap;
		}
		e << YAML::EndSeq;
	}

	static void EmitHits(YAML::Emitter& e, const char* key,
	                     const std::vector<SearchHit>& hits)
	{
		e << YAML::Key << key << YAML::Value << YAML::BeginSeq;
		for (const auto& h : hits)
			EmitHit(e, h);
		e << YAML::EndSeq;
	}

	// ------------------------------------------------------------------
	//  Parse helpers (lenient: any missing/typed-wrong field keeps its
	//  default — one bad entry must never take the whole history down)
	// ------------------------------------------------------------------

	static int AsInt(const YAML::Node& n, int fb)
	{
		try { return n ? n.as<int>() : fb; } catch (...) { return fb; }
	}
	static float AsFloat(const YAML::Node& n, float fb)
	{
		try { return n ? n.as<float>() : fb; } catch (...) { return fb; }
	}
	static bool AsBool(const YAML::Node& n, bool fb)
	{
		try { return n ? n.as<bool>() : fb; } catch (...) { return fb; }
	}
	static std::string AsStr(const YAML::Node& n)
	{
		try { return n ? n.as<std::string>() : std::string{}; } catch (...) { return {}; }
	}

	static SearchHit ParseHit(const YAML::Node& n)
	{
		SearchHit h;
		if (!n || !n.IsMap()) return h;
		h.Title     = AsStr(n["title"]);
		h.Snippet   = AsStr(n["snippet"]);
		h.Url       = AsStr(n["url"]);
		h.Provider  = AsStr(n["provider"]);
		h.Channel   = AsInt(n["channel"], h.Channel);
		h.Kind      = (HitKind)AsInt(n["kind"], (int)h.Kind);
		h.Year      = AsInt(n["year"], INT_MIN);
		h.Lat       = AsFloat(n["lat"], 0.0f);
		h.Lon       = AsFloat(n["lon"], 0.0f);
		h.HasCoords = AsBool(n["hasCoords"], false);
		h.Saved     = AsBool(n["saved"], false);
		h.Grounded  = AsBool(n["grounded"], false);
		return h;
	}

	static std::vector<AnalysisChainNode> ParseChain(const YAML::Node& n)
	{
		std::vector<AnalysisChainNode> out;
		if (!n || !n.IsSequence()) return out;
		for (const auto& c : n)
		{
			AnalysisChainNode node;
			node.Link = AsStr(c["link"]);
			node.Hit  = ParseHit(c["hit"]);
			out.push_back(std::move(node));
		}
		return out;
	}

	static std::vector<SearchHit> ParseHits(const YAML::Node& n)
	{
		std::vector<SearchHit> out;
		if (!n || !n.IsSequence()) return out;
		for (const auto& c : n)
			out.push_back(ParseHit(c));
		return out;
	}

	// ------------------------------------------------------------------
	//  Public API
	// ------------------------------------------------------------------

	bool LoadAnalysisHistory(const std::string& path,
	                         std::vector<AnalysisHistoryEntry>& out)
	{
		std::error_code ec;
		if (!std::filesystem::exists(path, ec))
			return false;   // first run — silent

		std::ifstream in(path, std::ios::binary);
		if (!in) return false;
		std::stringstream ss; ss << in.rdbuf();

		YAML::Node root;
		try { root = YAML::Load(ss.str()); }
		catch (const std::exception& e)
		{
			HZ_WARN("AnalysisHistory: parse error in {} : {}", path, e.what());
			return false;
		}
		const YAML::Node entries = root["entries"];
		if (!entries || !entries.IsSequence()) return false;

		for (const auto& en : entries)
		{
			AnalysisHistoryEntry item;
			item.Topic = AsStr(en["topic"]);
			if (item.Topic.empty()) continue;   // a topic is the minimum

			AnalysisResult& r = item.Result;
			r.Ok           = AsBool(en["ok"], false);
			r.Topic        = AsStr(en["resultTopic"]);
			if (r.Topic.empty()) r.Topic = item.Topic;
			r.Summary      = AsStr(en["summary"]);
			r.Provider     = AsStr(en["provider"]);
			r.Year         = AsInt(en["year"], INT_MIN);
			r.Epicenter.Latitude  = AsFloat(en["epiLat"], 0.0f);
			r.Epicenter.Longitude = AsFloat(en["epiLon"], 0.0f);
			r.HasEpicenter = AsBool(en["hasEpi"], false);

			const YAML::Node cs = en["countries"];
			if (cs && cs.IsSequence())
			{
				for (const auto& cn : cs)
				{
					AnalysisCountry c;
					c.Name        = AsStr(cn["name"]);
					c.Role        = AsStr(cn["role"]);
					c.Strength    = AsFloat(cn["strength"], 0.0f);
					c.Location.Latitude  = AsFloat(cn["lat"], 0.0f);
					c.Location.Longitude = AsFloat(cn["lon"], 0.0f);
					c.HasLocation = AsBool(cn["hasLoc"], false);
					c.Camp        = AsInt(cn["camp"], 0);
					c.ChainDone   = AsBool(cn["chainDone"], false);
					c.ChainError  = AsStr(cn["chainError"]);
					c.Chain       = ParseChain(cn["chain"]);
					r.Countries.push_back(std::move(c));
				}
			}
			r.People       = ParseHits(en["people"]);
			r.Related      = ParseHits(en["related"]);
			r.TopicChain   = ParseChain(en["topicChain"]);
			r.TopicEffects = ParseChain(en["topicEffects"]);

			out.push_back(std::move(item));
		}
		return !out.empty();
	}

	void SaveAnalysisHistory(const std::string& path,
	                         const std::vector<AnalysisHistoryEntry>& in)
	{
		YAML::Emitter e;
		e << YAML::BeginMap;
		e << YAML::Key << "entries" << YAML::Value << YAML::BeginSeq;
		for (const auto& item : in)
		{
			const AnalysisResult& r = item.Result;
			e << YAML::BeginMap;
			e << YAML::Key << "topic"       << YAML::Value << item.Topic;
			e << YAML::Key << "ok"          << YAML::Value << r.Ok;
			e << YAML::Key << "resultTopic" << YAML::Value << r.Topic;
			e << YAML::Key << "summary"     << YAML::Value << r.Summary;
			e << YAML::Key << "provider"    << YAML::Value << r.Provider;
			e << YAML::Key << "year"        << YAML::Value << r.Year;
			e << YAML::Key << "epiLat"      << YAML::Value << r.Epicenter.Latitude;
			e << YAML::Key << "epiLon"      << YAML::Value << r.Epicenter.Longitude;
			e << YAML::Key << "hasEpi"      << YAML::Value << r.HasEpicenter;

			e << YAML::Key << "countries" << YAML::Value << YAML::BeginSeq;
			for (const auto& c : r.Countries)
			{
				e << YAML::BeginMap;
				e << YAML::Key << "name"       << YAML::Value << c.Name;
				e << YAML::Key << "role"       << YAML::Value << c.Role;
				e << YAML::Key << "strength"   << YAML::Value << c.Strength;
				e << YAML::Key << "lat"        << YAML::Value << c.Location.Latitude;
				e << YAML::Key << "lon"        << YAML::Value << c.Location.Longitude;
				e << YAML::Key << "hasLoc"     << YAML::Value << c.HasLocation;
				e << YAML::Key << "camp"       << YAML::Value << c.Camp;
				e << YAML::Key << "chainDone"  << YAML::Value << c.ChainDone;
				e << YAML::Key << "chainError" << YAML::Value << c.ChainError;
				EmitChain(e, "chain", c.Chain);
				e << YAML::EndMap;
			}
			e << YAML::EndSeq;

			EmitHits (e, "people",       r.People);
			EmitHits (e, "related",      r.Related);
			EmitChain(e, "topicChain",   r.TopicChain);
			EmitChain(e, "topicEffects", r.TopicEffects);
			e << YAML::EndMap;
		}
		e << YAML::EndSeq;
		e << YAML::EndMap;

		// Atomic write: tmp + rename, so a crash mid-write can't truncate
		// the history (same pattern as the enrichment cache, M67).
		std::error_code ec;
		const std::filesystem::path p(path);
		if (p.has_parent_path())
			std::filesystem::create_directories(p.parent_path(), ec);
		const std::string tmp = path + ".tmp";
		{
			std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
			if (!out) { HZ_WARN("AnalysisHistory: cannot write {}", tmp); return; }
			out << e.c_str();
		}
		std::filesystem::rename(tmp, path, ec);
		if (ec)
			HZ_WARN("AnalysisHistory: rename to {} failed: {}", path, ec.message());
	}

} // namespace HistoricalMap
