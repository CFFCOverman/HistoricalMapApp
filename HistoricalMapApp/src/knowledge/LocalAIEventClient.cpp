#include "LocalAIEventClient.h"

#include <algorithm>
#include <cmath>

namespace HistoricalMap {

	void LocalAIEventClient::FetchAsync(const AIEventQuery& query, Callback callback)
	{
		AIEventResponse r;

		// 1. Anchor on the civilization if we know it.
		const Civilization* civ = nullptr;
		if (m_Regions)
			for (const auto& c : m_Regions->All())
				if (c.Name == query.CivName) { civ = &c; break; }

		if (!civ && query.CivName.empty())
		{
			r.Ok    = false;
			r.Error = "No civilization selected to brief on.";
			callback(std::move(r));
			return;
		}

		// 2. Collect bullets: the civ's own recorded events, plus unaffiliated
		//    events near the click point, plus births/deaths of its people.
		std::vector<AIEventBullet> bullets;

		if (m_Events)
		{
			for (const auto& e : m_Events->All())
			{
				const bool ours = !e.CivName.empty() && e.CivName == query.CivName;
				bool nearby = false;
				if (!ours && e.CivName.empty())
				{
					const float dLat = e.Location.Latitude  - query.Latitude;
					const float dLon = e.Location.Longitude - query.Longitude;
					nearby = (dLat * dLat + dLon * dLon) <= 20.0f * 20.0f &&
					         std::abs(e.Year - query.Year) <= 400;
				}
				if (ours || nearby)
					bullets.push_back({ e.Year, e.Name + " - " + e.Description });
			}
		}

		int peopleCount = 0;
		std::string peopleNames;
		if (m_People)
		{
			for (const auto& p : m_People->All())
			{
				if (p.CivName != query.CivName || query.CivName.empty()) continue;
				++peopleCount;
				if (!peopleNames.empty()) peopleNames += ", ";
				peopleNames += p.Name;
				std::string alt = p.AlternateName;
				const size_t paren = alt.find(" (");
				if (paren != std::string::npos) alt.resize(paren);
				const std::string shown = alt.empty() ? p.Name : p.Name + " (" + alt + ")";
				bullets.push_back({ p.BirthYear, "Birth of " + shown + "." });
				bullets.push_back({ p.DeathYear, "Death of " + shown + "." });
			}
		}

		std::sort(bullets.begin(), bullets.end(),
			[](const AIEventBullet& a, const AIEventBullet& b) { return a.Year < b.Year; });
		if (bullets.size() > 24) bullets.resize(24);

		// 3. Compose the framing summary.
		std::string s;
		if (civ)
		{
			s = civ->Summary;
			if (!s.empty() && s.back() != ' ') s += " ";
			s += "Synthesised from the local database: " +
			     std::to_string(bullets.size()) + " chronicle entries";
			if (peopleCount > 0)
				s += "; key figures include " + peopleNames;
			s += ". Click any year below to travel there.";
		}
		else
		{
			s = "No civilization matched '" + query.CivName +
			    "'; showing events near the selected point instead.";
		}

		r.Ok      = true;
		r.Summary = std::move(s);
		r.Events  = std::move(bullets);

		// Already on the main thread and no I/O was involved — invoke directly.
		callback(std::move(r));
	}

} // namespace HistoricalMap
