#include "SearchIngest.h"

#include "CityDatabase.h"
#include "CityLoader.h"
#include "EventDatabase.h"
#include "EventLoader.h"
#include "PersonDatabase.h"
#include "PersonLoader.h"
#include "CountryDatabase.h"
#include "CountryLoader.h"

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
#include <cstdio>

#include "EventDatabase.h"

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

	// ------------------------------------------------------------------ Load

	void SearchIngest::ParseAll(CityDatabase& outCities, EventDatabase& outEvents,
	                            PersonDatabase& outPeople)
	{
		if (std::filesystem::exists(CitiesPath()))
			CityLoader::LoadGeoJsonFile(CitiesPath(), outCities);
		if (std::filesystem::exists(EventsPath()))
			EventLoader::LoadGeoJsonFile(EventsPath(), outEvents);
		if (std::filesystem::exists(PersonsPath()))
			PersonLoader::LoadGeoJsonFile(PersonsPath(), outPeople);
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

	// ------------------------------------------------------------- append (M158)

	bool SearchIngest::AppendEvent(const HistoricalEvent& e)
	{
		if (e.Name.empty()) return false;

		const char* path = EventsPath();
		const std::string inner = FeaturesInner(ReadFile(path));
		if (ExistingNames(inner).count(e.Name)) return false;   // idempotent by name

		// Abstract milestones carry no coordinates; write (0,0) + a "nogeo" flag so
		// the loader marks HasCoords=false (no stray pin) instead of skipping them.
		const bool nogeo = !e.HasCoords;
		char coords[64];
		std::snprintf(coords, sizeof(coords), "[%.5f,%.5f]",
			nogeo ? 0.0f : e.Location.Longitude,
			nogeo ? 0.0f : e.Location.Latitude);

		std::string f = "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":";
		f += coords;
		f += "},\"properties\":{";
		f += "\"name\":\""        + JsonEsc(e.Name) + "\",";
		f += "\"description\":\"" + JsonEsc(e.Description) + "\",";
		f += "\"civ\":\""         + JsonEsc(e.CivName) + "\",";
		f += "\"kind\":\""        + JsonEsc(e.Kind.empty() ? std::string("event") : e.Kind) + "\",";
		f += "\"year\":"           + std::to_string(e.Year) + ",";
		f += "\"ingest\":true,\"verified\":false,";
		f += "\"source\":\""      + JsonEsc(e.Prov.Source.empty() ? std::string("wikipedia") : e.Prov.Source) + "\",";
		f += "\"sourceUrl\":\""   + JsonEsc(e.Prov.SourceUrl) + "\",";
		f += "\"owner\":\"\",\"locked\":false";
		if (nogeo) f += ",\"nogeo\":true";
		f += "}}";

		const std::string features = inner.empty() ? f : (inner + "," + f);
		return WriteAtomic(path, "{\"type\":\"FeatureCollection\",\"features\":[" + features + "]}");
	}

	bool SearchIngest::AppendCountry(const Country& c)
	{
		if (c.Name.empty()) return false;

		const char* path = CountriesPath();
		const std::string inner = FeaturesInner(ReadFile(path));
		if (ExistingNames(inner).count(c.Name)) return false;   // idempotent by name

		char coords[64];
		std::snprintf(coords, sizeof(coords), "[%.5f,%.5f]",
			c.Location.Longitude, c.Location.Latitude);

		std::string langs = "[";
		for (size_t i = 0; i < c.Languages.size(); ++i)
		{
			if (i) langs += ",";
			langs += "\""; langs += JsonEsc(c.Languages[i]); langs += "\"";
		}
		langs += "]";

		std::string f = "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":";
		f += coords;
		f += "},\"properties\":{";
		f += "\"name\":\""       + JsonEsc(c.Name) + "\",";
		f += "\"capital\":\""    + JsonEsc(c.Capital) + "\",";
		f += "\"population\":"     + std::to_string(c.Population) + ",";
		f += "\"area_km2\":"       + std::to_string(c.AreaKm2) + ",";
		f += "\"region\":\""     + JsonEsc(c.Region) + "\",";
		f += "\"government\":\""  + JsonEsc(c.Government) + "\",";
		f += "\"currency\":\""    + JsonEsc(c.Currency) + "\",";
		f += "\"languages\":"      + langs + ",";
		f += "\"startYear\":"      + std::to_string(c.StartYear) + ",";
		f += "\"endYear\":"        + std::to_string(c.EndYear) + ",";
		f += "\"ingest\":true,\"verified\":false,\"source\":\"wikipedia\"";
		f += "}}";

		const std::string features = inner.empty() ? f : (inner + "," + f);
		return WriteAtomic(path, "{\"type\":\"FeatureCollection\",\"features\":[" + features + "]}");
	}

	bool SearchIngest::AppendPerson(const HistoricalPerson& p)
	{
		if (p.Name.empty()) return false;

		const char* path = PersonsPath();
		const std::string inner = FeaturesInner(ReadFile(path));
		if (ExistingNames(inner).count(p.Name)) return false;   // idempotent by name

		// People without a resolved birthplace get (0,0); renderer skips (0,0) so
		// there is no stray pin at the origin - they stay list-only.
		char coords[64];
		std::snprintf(coords, sizeof(coords), "[%.5f,%.5f]",
			p.BirthPlace.Longitude, p.BirthPlace.Latitude);

		std::string f = "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":";
		f += coords;
		f += "},\"properties\":{";
		f += "\"name\":\""        + JsonEsc(p.Name) + "\",";
		f += "\"altName\":\""     + JsonEsc(p.AlternateName) + "\",";
		f += "\"birthYear\":"       + std::to_string(p.BirthYear) + ",";
		f += "\"deathYear\":"       + std::to_string(p.DeathYear) + ",";
		f += "\"civ\":\""         + JsonEsc(p.CivName) + "\",";
		f += "\"description\":\"" + JsonEsc(p.Description) + "\",";
		f += "\"kind\":\""        + std::string(p.Kind == PersonKind::Organization ? "organization" : "individual") + "\",";
		f += "\"wikipedia\":\""   + JsonEsc(p.WikipediaUrl) + "\",";
		f += "\"ingest\":true,\"verified\":false,";
		f += "\"source\":\""      + JsonEsc(p.Prov.Source.empty() ? std::string("wikipedia") : p.Prov.Source) + "\",";
		f += "\"sourceUrl\":\""   + JsonEsc(p.Prov.SourceUrl) + "\",";
		f += "\"owner\":\"\",\"locked\":false";
		f += "}}";

		const std::string features = inner.empty() ? f : (inner + "," + f);
		return WriteAtomic(path, "{\"type\":\"FeatureCollection\",\"features\":[" + features + "]}");
	}

	int SearchIngest::Count()
	{
		int n = 0;
		for (const char* p : { CitiesPath(), EventsPath(), PersonsPath(), CountriesPath() })
			n += (int)ExistingNames(FeaturesInner(ReadFile(p))).size();
		return n;
	}
} // namespace HistoricalMap
