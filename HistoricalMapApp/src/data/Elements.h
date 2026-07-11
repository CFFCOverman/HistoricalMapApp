#pragma once

// Elements (M142) — the FOUR canonical data categories of the app.
//
// Everything the app acquires — from the curated files, from Wikipedia, or
// from the AI — is ultimately an ELEMENT of exactly one category:
//
//     Civilization   |   City   |   Person   |   Event
//
// on the time scale, placed on the globe, and related to its neighbours
// horizontally (same era) and vertically (before / after in time).
//
// A hit that cannot be placed in a category yet is UNCLASSIFIED: it is filed
// in the pending queue (SearchIngest::SavePending) rather than dropped, and
// the AI tidy pass later classifies + grounds it and promotes it into its
// category file. Nothing acquired is ever silently lost.

#include "SearchHub.h"   // SearchHit / HitKind

namespace HistoricalMap {

	enum class ElementCategory
	{
		Civilization,
		City,
		Person,
		Event,
		Unclassified,
	};

	inline const char* ElementCategoryName(ElementCategory c)
	{
		switch (c)
		{
			case ElementCategory::Civilization: return "civilization";
			case ElementCategory::City:         return "city";
			case ElementCategory::Person:       return "person";
			case ElementCategory::Event:        return "event";
			default:                            return "unclassified";
		}
	}

	// Collapse the finer-grained HitKind onto the four categories.
	//   Policy (treaty / act / edict)     → Event  (a dated happening)
	//   Region / Country (any polity)     → Civilization
	//   Organization (M143)               → Person (an actor with a lifespan)
	//   Article (couldn't classify)       → Unclassified → pending queue
	inline ElementCategory CategoryOfHit(const SearchHit& h)
	{
		switch (h.Kind)
		{
			case HitKind::City:         return ElementCategory::City;
			case HitKind::Person:
			case HitKind::Organization: return ElementCategory::Person;
			case HitKind::Event:
			case HitKind::Policy:       return ElementCategory::Event;
			case HitKind::Region:
			case HitKind::Country:      return ElementCategory::Civilization;
			default:                    return ElementCategory::Unclassified;
		}
	}

} // namespace HistoricalMap
