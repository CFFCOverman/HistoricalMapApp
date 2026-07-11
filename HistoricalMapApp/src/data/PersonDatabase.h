#pragma once

// HistoricalPerson — a first-class biography. People are the entities users
// most naturally ask about ("who was 秦始皇?"). Each carries a description,
// their lifetime, birth/death coordinates, and a timeline of life events.
// Keywords are used by the global search + comparison cross-links.

#include <string>
#include <vector>
#include <cmath>

#include "MapProjection.h"
#include "Provenance.h"

namespace HistoricalMap {

	struct LifeEvent
	{
		int         Year = 0;   // astronomical
		std::string Text;
	};

	// M143: people are actors with a lifespan at a place. So are ORGANIZATIONS
	// (the Church, the Hanseatic League, the East India Company, a guild, a
	// university) — a founded→dissolved span, a headquarters, an affiliation.
	// Rather than open a fifth top-level category, an organization rides the
	// Person abstraction as a sub-kind: same storage, same globe placement,
	// same relations, same Ask AI — distinguished only by Kind. The four
	// canonical categories (M142) stay four; organizations are people-kind.
	enum class PersonKind
	{
		Individual,
		Organization,
	};

	struct HistoricalPerson
	{
		Provenance  Prov;           // M102: curated / ingested / verified
		PersonKind  Kind = PersonKind::Individual;   // M143
		std::string Name;           // primary display name (e.g. "Qin Shi Huang")
		std::string AlternateName;  // native / other-script name (e.g. "秦始皇")
		int         BirthYear = 0;  // organizations: founded year
		int         DeathYear = 0;  // organizations: dissolved year (0 = ongoing)
		LatLon      BirthPlace{ 0.0f, 0.0f };
		LatLon      DeathPlace{ 0.0f, 0.0f };
		std::string CivName;        // affiliated civilization for chip navigation
		std::string Description;    // 2-3 paragraphs summarising the life
		std::vector<LifeEvent>    Timeline;
		std::vector<std::string>  Keywords;
		std::string WikipediaUrl;
		bool        FromAi = false;   // M73: LLM-generated, not curated

		bool AliveAt(int year) const
		{
			return year >= BirthYear && year <= DeathYear;
		}
	};

	class PersonDatabase
	{
	public:
		void Set(std::vector<HistoricalPerson> people) { m_People = std::move(people); }
		const std::vector<HistoricalPerson>& All() const { return m_People; }
		bool Empty() const { return m_People.empty(); }

		// M102: in-app edit surface for ingested records (verify / remove).
		HistoricalPerson* FindMutable(const std::string& name)
		{
			for (auto& p : m_People)
				if (p.Name == name) return &p;
			return nullptr;
		}

		bool RemoveByName(const std::string& name)
		{
			for (size_t i = 0; i < m_People.size(); ++i)
				if (m_People[i].Name == name) { m_People.erase(m_People.begin() + (long)i); return true; }
			return false;
		}

		// M73: append people (AI batch or overlay file), de-duped by name.
		int Append(const std::vector<HistoricalPerson>& more)
		{
			int added = 0;
			for (const auto& p : more)
			{
				bool dup = false;
				for (const auto& have : m_People)
					if (have.Name == p.Name) { dup = true; break; }
				if (!dup) { m_People.push_back(p); ++added; }
			}
			return added;
		}

		// Nearest person marker to a click. Uses birthplace as the pin.
		const HistoricalPerson* Nearest(const LatLon& p, float maxRadiusDeg = 6.0f) const
		{
			const HistoricalPerson* best = nullptr;
			float bestD2 = maxRadiusDeg * maxRadiusDeg;
			for (const auto& pr : m_People)
			{
				const float dLat = pr.BirthPlace.Latitude  - p.Latitude;
				const float dLon = pr.BirthPlace.Longitude - p.Longitude;
				const float d2 = dLat * dLat + dLon * dLon;
				if (d2 < bestD2) { bestD2 = d2; best = &pr; }
			}
			return best;
		}

	private:
		std::vector<HistoricalPerson> m_People;
	};

} // namespace HistoricalMap
