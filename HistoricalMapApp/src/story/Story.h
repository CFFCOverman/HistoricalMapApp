#pragma once
// Story — pure data for the geo-temporal "story playback" module.
//
// DECOUPLED: this file depends only on LatLon (a plain lat/lon struct). No
// engine, no ImGui, no app state. Everything downstream (player, generator,
// view) builds on these two structs, so the whole module can be reshaped
// without touching HistoricalMapLayer.
#include <string>
#include <vector>
#include "../world/MapProjection.h"   // HistoricalMap::LatLon

namespace HistoricalMap {
namespace story {

	// One beat = one place-in-time moment in a narrative. The camera flies
	// here and a callout bubble pops out at Loc while this beat is current.
	struct StoryBeat
	{
		LatLon      Loc{ 0.0f, 0.0f };  // where on the globe
		int         Year = 0;           // when (negative = BCE, 0 = unknown)
		std::string Place;              // human-readable place name
		std::string Title;              // short headline
		std::string Text;               // 1-3 sentence body
	};

	// A whole story: an ordered (in time) sequence of beats for one subject.
	struct Story
	{
		std::string            Subject;
		std::vector<StoryBeat> Beats;

		bool   Empty() const { return Beats.empty(); }
		size_t Size()  const { return Beats.size(); }
	};

} // namespace story
} // namespace HistoricalMap
