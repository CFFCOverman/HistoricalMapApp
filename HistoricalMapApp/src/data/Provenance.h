#pragma once

// Provenance (M102) — where a record came from, and whether you may edit it.
//
// The app now mixes three grades of data in one globe:
//
//   curated   — the hand-checked .geojson files. Authoritative. Read-only in
//               the app; you edit those in a text editor or a generator script.
//   ingested  — pulled live from Wikipedia/Google or proposed by the LLM and
//               written to assets/data/ingest_*.geojson. Provisional.
//   verified  — an ingested record a human has looked at and blessed.
//
// Only *ingested* records are editable from inside the app. That is the whole
// point of keeping them in separate files: the edit surface is exactly the set
// of records the app itself created, so no in-app action can ever corrupt your
// curated data. `Verified` is the promotion flag — it never deletes or moves
// the record, it just records that a human signed off.

#include <string>

namespace HistoricalMap {

	struct Provenance
	{
		bool        Ingested = false;   // came from the ingest layer
		bool        Verified = false;   // a human has checked it
		std::string Source;             // "wikipedia" | "google" | "ai"
		std::string SourceUrl;          // canonical article, when there is one
		std::string FetchedAt;          // ISO-8601 UTC

		// M105 — per-record permissions. `Owner` is the profile name signed in
		// when the record was written; `Locked` freezes the record against every
		// in-app modification (verify / unverify / remove) until the owner —
		// and only the owner — unlocks it. Records written before M105 carry no
		// owner; they behave as before (anyone may edit or lock them).
		std::string Owner;              // profile name; "" == unowned (pre-M105)
		bool        Locked = false;     // frozen against modification

		// Curated records are not editable in-app; ingested ones are — unless
		// someone locked them.
		bool Editable() const { return Ingested && !Locked; }

		// May `user` flip this record's lock? Owned records answer only to
		// their owner; unowned (legacy) records answer to anyone.
		bool CanToggleLock(const std::string& user) const
		{
			return Ingested && (Owner.empty() || Owner == user);
		}

		// Anything ingested but not yet blessed should be visually distinct.
		bool Provisional() const { return Ingested && !Verified; }

		bool FromAi() const { return Source == "ai"; }
	};

	// Which ingest file a record lives in. Cities/events/persons each have one;
	// policies ride in the events file (they share the schema).
	enum class IngestFile { Cities, Events, Persons };

} // namespace HistoricalMap
