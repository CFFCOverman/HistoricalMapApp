#include "SearchIngest.h"

#include "CityDatabase.h"
#include "CityLoader.h"
#include "EventDatabase.h"
#include "EventLoader.h"
#include "PersonDatabase.h"
#include "PersonLoader.h"

#include <Hazel/Core/Log.h>
#include <yaml-cpp/yaml.h>   // M142: the pending queue is YAML

#include <chrono>
#include <climits>   // INT_MIN — "year unknown"
#include <cstdio>
#include <cstring>   // std::strlen
#include <ctime>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace HistoricalMap {

	// ---------------------------------------------------------------- helpers

	static std::string JsonEsc(const std::string& s)
	{
		std::string o;
		for (unsigned char c : s)
		{
			if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
			else if (c == '\n') o += "\\n";
			else if (c == '\r') o += "\\r";
			else if (c == '\t') o += "\\t";
			else if (c >= 0x20) o += (char)c;
		}
		return o;
	}

	static std::string ReadFile(const char* path)
	{
		std::ifstream in(path, std::ios::binary);
		if (!in) return {};
		std::stringstream ss;
		ss << in.rdbuf();
		return ss.str();
	}

	// Return the raw text BETWEEN the brackets of "features":[ ... ]. Preserves
	// every property we wrote last time (including provenance the loaders don't
	// parse), so a rewrite never silently drops fields.
	static std::string FeaturesInner(const std::string& doc)
	{
		const size_t key = doc.find("\"features\"");
		if (key == std::string::npos) return {};
		const size_t open = doc.find('[', key);
		if (open == std::string::npos) return {};

		int depth = 0;
		bool inStr = false;
		for (size_t i = open; i < doc.size(); ++i)
		{
			const char c = doc[i];
			if (inStr)
			{
				if (c == '\\') ++i;
				else if (c == '"') inStr = false;
				continue;
			}
			if (c == '"') inStr = true;
			else if (c == '[') ++depth;
			else if (c == ']')
			{
				if (--depth == 0)
				{
					std::string inner = doc.substr(open + 1, i - open - 1);
					// Trim surrounding whitespace so we can test for emptiness.
					size_t a = inner.find_first_not_of(" \t\r\n");
					if (a == std::string::npos) return {};
					size_t b = inner.find_last_not_of(" \t\r\n");
					return inner.substr(a, b - a + 1);
				}
			}
		}
		return {};
	}

	// Every "name":"..." value in a features blob — our dedupe key.
	static std::set<std::string> ExistingNames(const std::string& inner)
	{
		std::set<std::string> names;
		const std::string pat = "\"name\"";
		size_t p = 0;
		while ((p = inner.find(pat, p)) != std::string::npos)
		{
			size_t c = inner.find(':', p + pat.size());
			if (c == std::string::npos) break;
			size_t q = inner.find('"', c);
			if (q == std::string::npos) break;
			std::string v;
			for (size_t i = q + 1; i < inner.size(); ++i)
			{
				if (inner[i] == '\\') { if (i + 1 < inner.size()) { v += inner[++i]; } continue; }
				if (inner[i] == '"') break;
				v += inner[i];
			}
			if (!v.empty()) names.insert(v);
			p = q + 1;
		}
		return names;
	}

	static bool WriteAtomic(const char* path, const std::string& json)
	{
		std::error_code ec;
		std::filesystem::create_directories("assets/data", ec);
		const std::string tmp = std::string(path) + ".tmp";
		{
			std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
			if (!out) { HZ_WARN("SearchIngest: cannot write {}", tmp); return false; }
			out << json;
		}
		std::filesystem::rename(tmp, path, ec);
		if (ec)
		{
			std::filesystem::remove(path, ec);
			std::filesystem::rename(tmp, path, ec);
		}
		return !ec;
	}

	static std::string NowIso8601()
	{
		const auto t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
		std::tm tm{};
#ifdef _WIN32
		gmtime_s(&tm, &t);
#else
		gmtime_r(&t, &tm);
#endif
		char buf[32];
		std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
			tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
		return buf;
	}

	// The provenance block every ingested feature carries. M105 adds the
	// permission stamp: who wrote it, and whether it is frozen.
	static std::string Provenance(const SearchHit& h, const std::string& owner)
	{
		std::string s;
		s += "\"ingest\":true,";
		s += "\"source\":\"" + JsonEsc(h.Provider) + "\",";
		s += "\"sourceUrl\":\"" + JsonEsc(h.Url) + "\",";
		s += "\"fetchedAt\":\"" + NowIso8601() + "\",";
		s += "\"owner\":\"" + JsonEsc(owner) + "\",";
		s += "\"locked\":false,";
		s += "\"verified\":false";
		return s;
	}

	static std::string PointGeometry(float lat, float lon)
	{
		char c[64];
		std::snprintf(c, sizeof(c), "%.4f,%.4f", lon, lat);   // GeoJSON = [lon,lat]
		return std::string("{\"type\":\"Point\",\"coordinates\":[") + c + "]}";
	}

	// ---- per-kind feature emitters. Each mirrors its curated file's schema ---

	static std::string CityFeature(const SearchHit& h, const std::string& owner)
	{
		std::string f = "{\"type\":\"Feature\",\"geometry\":" + PointGeometry(h.Lat, h.Lon) +
			",\"properties\":{\"name\":\"" + JsonEsc(h.Title) + "\",";
		f += "\"description\":\"" + JsonEsc(h.Snippet) + "\",";
		if (h.Year != INT_MIN) f += "\"foundedYear\":" + std::to_string(h.Year) + ",";
		f += "\"keywords\":[],";
		f += Provenance(h, owner) + "}}";
		return f;
	}

	// Policies ride in the events file: they have a year, a place and a summary,
	// which is exactly an event's shape. `kind` keeps them distinguishable —
	// EventDatabase already carries a free-form Kind ("invention", "monument"...).
	static std::string EventFeature(const SearchHit& h, const char* kind, const std::string& owner)
	{
		std::string f = "{\"type\":\"Feature\",\"geometry\":" + PointGeometry(h.Lat, h.Lon) +
			",\"properties\":{\"name\":\"" + JsonEsc(h.Title) + "\",";
		f += "\"description\":\"" + JsonEsc(h.Snippet) + "\",";
		f += "\"civ\":\"\",";
		f += std::string("\"kind\":\"") + kind + "\",";
		f += "\"year\":" + std::to_string(h.Year == INT_MIN ? 0 : h.Year) + ",";
		f += Provenance(h, owner) + "}}";
		return f;
	}

	static std::string PersonFeature(const SearchHit& h, const std::string& owner)
	{
		std::string f = "{\"type\":\"Feature\",\"geometry\":" + PointGeometry(h.Lat, h.Lon) +
			",\"properties\":{\"name\":\"" + JsonEsc(h.Title) + "\",";
		// M143: an organization is a people-kind — same file, tagged so the
		// loader and the UI can tell it apart from an individual.
		if (h.Kind == HitKind::Organization)
			f += "\"kind\":\"organization\",";
		f += "\"description\":\"" + JsonEsc(h.Snippet) + "\",";
		f += "\"civ\":\"\",";
		if (h.Year != INT_MIN) f += "\"birthYear\":" + std::to_string(h.Year) + ",";
		f += "\"wikipedia\":\"" + JsonEsc(h.Url) + "\",";
		f += "\"keywords\":[],";
		f += Provenance(h, owner) + "}}";
		return f;
	}

	// ------------------------------------------------------------------ Save

	// Append `features` to `path`, skipping any whose name is already present.
	static int AppendFeatures(const char* path, const std::vector<std::pair<std::string, std::string>>& named)
	{
		if (named.empty()) return 0;

		const std::string doc   = ReadFile(path);
		std::string       inner = FeaturesInner(doc);
		std::set<std::string> have = ExistingNames(inner);

		int added = 0;
		for (const auto& [name, feature] : named)
		{
			if (have.count(name)) continue;   // idempotent: never duplicate
			have.insert(name);
			if (!inner.empty()) inner += ",";
			inner += feature;
			++added;
		}
		if (added == 0) return 0;

		const std::string json = "{\"type\":\"FeatureCollection\",\"features\":[" + inner + "]}";
		return WriteAtomic(path, json) ? added : 0;
	}

	int SearchIngest::Save(const std::vector<SearchHit>& hits, const std::string& owner)
	{
		std::vector<std::pair<std::string, std::string>> cities, events, people;

		for (const auto& h : hits)
		{
			if (!h.Persistable()) continue;   // article / no coords → reading link only
			switch (h.Kind)
			{
				case HitKind::City:   cities.emplace_back(h.Title, CityFeature(h, owner));            break;
				case HitKind::Event:  events.emplace_back(h.Title, EventFeature(h, "event", owner));  break;
				case HitKind::Policy: events.emplace_back(h.Title, EventFeature(h, "policy", owner)); break;
				case HitKind::Person:
				case HitKind::Organization:   // M143: stored as a people-kind
					people.emplace_back(h.Title, PersonFeature(h, owner));          break;
				// Regions and countries need polygons, which neither Wikipedia's
				// single coordinate nor the model can supply. A point is not a
				// border — we skip them rather than fabricate a shape. (Persistable()
				// already filters these out; the cases are here for exhaustiveness.)
				case HitKind::Region:
				case HitKind::Country:
				case HitKind::Article:
				default: break;
			}
		}

		const int n = AppendFeatures(CitiesPath(),  cities)
		            + AppendFeatures(EventsPath(),  events)
		            + AppendFeatures(PersonsPath(), people);
		if (n > 0) HZ_INFO("SearchIngest: wrote {} new record(s) to the ingest layer.", n);
		return n;
	}

	// ------------------------------------------------------------------ Load

	int SearchIngest::LoadAll(CityDatabase& cities, EventDatabase& events, PersonDatabase& people)
	{
		int total = 0;

		if (std::filesystem::exists(CitiesPath()))
		{
			CityDatabase tmp;
			if (CityLoader::LoadGeoJsonFile(CitiesPath(), tmp))
			{
				// CityDatabase::Add already skips names that exist — curated wins.
				const size_t before = cities.All().size();
				cities.Add(tmp.All());
				total += (int)(cities.All().size() - before);
			}
		}
		if (std::filesystem::exists(EventsPath()))
		{
			EventDatabase tmp;
			if (EventLoader::LoadGeoJsonFile(EventsPath(), tmp))
				total += events.Append(tmp.All());
		}
		if (std::filesystem::exists(PersonsPath()))
		{
			PersonDatabase tmp;
			if (PersonLoader::LoadGeoJsonFile(PersonsPath(), tmp))
				total += people.Append(tmp.All());
		}

		if (total > 0) HZ_INFO("SearchIngest: merged {} ingested record(s).", total);
		return total;
	}

	// ------------------------------------------------- per-record edit surface

	static const char* PathFor(IngestFile f)
	{
		switch (f)
		{
			case IngestFile::Cities:  return SearchIngest::CitiesPath();
			case IngestFile::Events:  return SearchIngest::EventsPath();
			default:                  return SearchIngest::PersonsPath();
		}
	}

	// Split the top-level feature objects of a features blob.
	static std::vector<std::string> SplitFeatures(const std::string& inner)
	{
		std::vector<std::string> out;
		int depth = 0;
		bool inStr = false;
		size_t start = std::string::npos;
		for (size_t i = 0; i < inner.size(); ++i)
		{
			const char c = inner[i];
			if (inStr)
			{
				if (c == '\\') ++i;
				else if (c == '"') inStr = false;
				continue;
			}
			if (c == '"') inStr = true;
			else if (c == '{') { if (depth++ == 0) start = i; }
			else if (c == '}')
			{
				if (--depth == 0 && start != std::string::npos)
					out.push_back(inner.substr(start, i - start + 1));
			}
		}
		return out;
	}

	// The "name" of a single feature object.
	static std::string FeatureName(const std::string& feature)
	{
		std::set<std::string> n = ExistingNames(feature);
		return n.empty() ? std::string() : *n.begin();
	}

	// Rewrite `path`, applying `xform` to the feature whose name matches.
	// Returning an empty string from `xform` deletes that feature.
	template <typename Fn>
	static bool EditFeature(const char* path, const std::string& name, Fn xform)
	{
		const std::string doc = ReadFile(path);
		if (doc.empty()) return false;

		std::vector<std::string> feats = SplitFeatures(FeaturesInner(doc));
		bool hit = false;
		std::string inner;
		for (const auto& f : feats)
		{
			std::string keep = f;
			if (!hit && FeatureName(f) == name)
			{
				hit  = true;
				keep = xform(f);
				if (keep.empty()) continue;   // deleted
			}
			if (!inner.empty()) inner += ",";
			inner += keep;
		}
		if (!hit) return false;

		return WriteAtomic(path, "{\"type\":\"FeatureCollection\",\"features\":[" + inner + "]}");
	}

	// M105: does a single feature object carry the frozen stamp?
	static bool FeatureLocked(const std::string& feature)
	{
		return feature.find("\"locked\":true") != std::string::npos;
	}

	// M105: is the named record locked on disk? Checked by SetVerified/Remove
	// before they rewrite anything, so the lock holds even if a UI path forgets
	// to hide its buttons.
	static bool RecordLocked(const char* path, const std::string& name)
	{
		for (const auto& f : SplitFeatures(FeaturesInner(ReadFile(path))))
			if (FeatureName(f) == name) return FeatureLocked(f);
		return false;
	}

	bool SearchIngest::SetVerified(IngestFile file, const std::string& name, bool verified)
	{
		if (RecordLocked(PathFor(file), name))
		{
			HZ_WARN("SearchIngest: '{}' is locked - verify refused.", name);
			return false;
		}
		const std::string want = verified ? "\"verified\":true" : "\"verified\":false";
		const bool ok = EditFeature(PathFor(file), name, [&](const std::string& f) {
			std::string out = f;
			// The stamp we wrote always contains one of these two literals.
			for (const char* lit : { "\"verified\":false", "\"verified\":true" })
			{
				const size_t p = out.find(lit);
				if (p != std::string::npos) { out.replace(p, std::strlen(lit), want); return out; }
			}
			// Older record with no flag: splice one in before the closing braces.
			const size_t end = out.rfind("}}");
			if (end != std::string::npos) out.insert(end, "," + want);
			return out;
		});
		if (ok) HZ_INFO("SearchIngest: '{}' marked {}.", name, verified ? "verified" : "unverified");
		return ok;
	}

	bool SearchIngest::Remove(IngestFile file, const std::string& name)
	{
		if (RecordLocked(PathFor(file), name))
		{
			HZ_WARN("SearchIngest: '{}' is locked - remove refused.", name);
			return false;
		}
		const bool ok = EditFeature(PathFor(file), name,
			[](const std::string&) { return std::string(); });
		if (ok) HZ_INFO("SearchIngest: '{}' removed from the ingest layer.", name);
		return ok;
	}

	bool SearchIngest::SetLocked(IngestFile file, const std::string& name, bool locked,
	                             const std::string& claimOwner)
	{
		const std::string want = locked ? "\"locked\":true" : "\"locked\":false";
		const bool ok = EditFeature(PathFor(file), name, [&](const std::string& f) {
			std::string out = f;
			bool flagged = false;
			for (const char* lit : { "\"locked\":false", "\"locked\":true" })
			{
				const size_t p = out.find(lit);
				if (p != std::string::npos)
				{
					out.replace(p, std::strlen(lit), want);
					flagged = true;
					break;
				}
			}
			if (!flagged)
			{
				// Pre-M105 record with no flag: splice one in before the braces.
				const size_t end = out.rfind("}}");
				if (end != std::string::npos) out.insert(end, "," + want);
			}
			// Locking an unowned record claims it, so the lock survives a
			// restart with an owner attached (M105).
			if (locked && !claimOwner.empty())
			{
				const size_t emptyOwner = out.find("\"owner\":\"\"");
				if (emptyOwner != std::string::npos)
					out.replace(emptyOwner, std::strlen("\"owner\":\"\""),
						"\"owner\":\"" + JsonEsc(claimOwner) + "\"");
				else if (out.find("\"owner\":") == std::string::npos)
				{
					const size_t end = out.rfind("}}");
					if (end != std::string::npos)
						out.insert(end, ",\"owner\":\"" + JsonEsc(claimOwner) + "\"");
				}
			}
			return out;
		});
		if (ok) HZ_INFO("SearchIngest: '{}' {}.", name, locked ? "locked" : "unlocked");
		return ok;
	}

	int SearchIngest::Count()
	{
		int n = 0;
		for (const char* p : { CitiesPath(), EventsPath(), PersonsPath() })
			n += (int)ExistingNames(FeaturesInner(ReadFile(p))).size();
		return n;
	}

	bool SearchIngest::ClearAll()
	{
		std::error_code ec;
		bool ok = true;
		for (const char* p : { CitiesPath(), EventsPath(), PersonsPath() })
		{
			std::filesystem::remove(p, ec);
			if (ec) ok = false;
		}
		HZ_INFO("SearchIngest: ingest layer cleared (curated data untouched).");
		return ok;
	}

	// ================== M142: the PENDING queue ==============================
	// YAML (yaml-cpp is already linked) because a pending hit may lack
	// coordinates and so cannot be a GeoJSON feature yet. Atomic writes,
	// lenient reads — same contract as every other cache in the app.

	bool SearchIngest::LoadPending(std::vector<SearchHit>& out)
	{
		std::error_code ec;
		if (!std::filesystem::exists(PendingPath(), ec))
			return false;
		std::ifstream in(PendingPath(), std::ios::binary);
		if (!in) return false;
		std::stringstream ss; ss << in.rdbuf();

		YAML::Node root;
		try { root = YAML::Load(ss.str()); }
		catch (const std::exception& e)
		{
			HZ_WARN("SearchIngest: pending parse error: {}", e.what());
			return false;
		}
		const YAML::Node items = root["pending"];
		if (!items || !items.IsSequence()) return false;

		const auto asStr = [](const YAML::Node& n) {
			try { return n ? n.as<std::string>() : std::string{}; } catch (...) { return std::string{}; }
		};
		const auto asInt = [](const YAML::Node& n, int fb) {
			try { return n ? n.as<int>() : fb; } catch (...) { return fb; }
		};
		const auto asFloat = [](const YAML::Node& n, float fb) {
			try { return n ? n.as<float>() : fb; } catch (...) { return fb; }
		};
		const auto asBool = [](const YAML::Node& n, bool fb) {
			try { return n ? n.as<bool>() : fb; } catch (...) { return fb; }
		};

		for (const auto& it : items)
		{
			SearchHit h;
			h.Title = asStr(it["title"]);
			if (h.Title.empty()) continue;
			h.Snippet   = asStr(it["snippet"]);
			h.Url       = asStr(it["url"]);
			h.Provider  = asStr(it["provider"]);
			h.Channel   = asInt(it["channel"], h.Channel);
			h.Kind      = (HitKind)asInt(it["kind"], (int)HitKind::Article);
			h.Year      = asInt(it["year"], INT_MIN);
			h.Lat       = asFloat(it["lat"], 0.0f);
			h.Lon       = asFloat(it["lon"], 0.0f);
			h.HasCoords = asBool(it["hasCoords"], false);
			h.Grounded  = asBool(it["grounded"], false);
			out.push_back(std::move(h));
		}
		return true;
	}

	void SearchIngest::WritePending(const std::vector<SearchHit>& all)
	{
		YAML::Emitter e;
		e << YAML::BeginMap;
		e << YAML::Key << "pending" << YAML::Value << YAML::BeginSeq;
		for (const auto& h : all)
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
			e << YAML::Key << "grounded"  << YAML::Value << h.Grounded;
			e << YAML::EndMap;
		}
		e << YAML::EndSeq;
		e << YAML::EndMap;

		std::error_code ec;
		const std::string tmp = std::string(PendingPath()) + ".tmp";
		{
			std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
			if (!out) { HZ_WARN("SearchIngest: cannot write {}", tmp); return; }
			out << e.c_str();
		}
		std::filesystem::rename(tmp, PendingPath(), ec);
		if (ec)
			HZ_WARN("SearchIngest: pending rename failed: {}", ec.message());
	}

	int SearchIngest::SavePending(const std::vector<SearchHit>& hits)
	{
		std::vector<SearchHit> all;
		LoadPending(all);

		std::set<std::string> known;
		for (const auto& h : all) known.insert(h.Title);

		int added = 0;
		for (const auto& h : hits)
		{
			if (h.Title.empty() || known.count(h.Title)) continue;
			known.insert(h.Title);
			all.push_back(h);
			++added;
		}
		if (added > 0)
		{
			WritePending(all);
			HZ_INFO("SearchIngest: {} hit(s) filed in the pending queue.", added);
		}
		return added;
	}

	int SearchIngest::PendingCount()
	{
		std::vector<SearchHit> all;
		LoadPending(all);
		return (int)all.size();
	}

} // namespace HistoricalMap
