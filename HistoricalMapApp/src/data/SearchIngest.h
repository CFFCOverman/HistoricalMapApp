#pragma once

// SearchIngest (M100) — persistence for the live-search channel.
//
// Design decision: ingested records live in their OWN files, with EXACTLY the
// same schema as the curated ones. That buys three things at once:
//
//   * the existing CityLoader / EventLoader / PersonLoader read them unchanged,
//   * your hand-curated datasets stay pristine — a bad scrape never lands in
//     cities.geojson, and `git diff` on the curated files stays readable,
//   * every ingested node is individually addressable later: each feature
//     carries `source` ("web"/"ai"), `sourceUrl` and `verified:false`, so you
//     can promote, edit, or revoke a single node without touching the rest.
//
//   assets/data/ingest_cities.geojson
//   assets/data/ingest_events.geojson
//   assets/data/ingest_persons.geojson
//
// Writes are atomic (tmp + rename) and idempotent: re-saving a hit whose name
// already exists is a no-op, so "auto-save every result" never duplicates.

#include "SearchHub.h"    // SearchHit
#include "Provenance.h"   // IngestFile

#include <string>
#include <vector>

namespace HistoricalMap {

	class CityDatabase;
	class EventDatabase;
	class PersonDatabase;
	struct HistoricalEvent;
	struct HistoricalPerson;
	struct Country;

	class SearchIngest
	{
	public:
		static const char* CitiesPath()  { return "assets/data/ingest_cities.geojson"; }
		static const char* EventsPath()  { return "assets/data/ingest_events.geojson"; }
		static const char* PersonsPath() { return "assets/data/ingest_persons.geojson"; }
		static const char* CountriesPath() { return "assets/data/ingest_countries.geojson"; }

		// M161: parse the ingest files into the given (temporary) databases,
		// WITHOUT merging - the slow yaml-cpp work, run it on a worker thread.
		// The caller merges the temp DBs into the live ones (curated wins) on
		// the main thread. Missing files are not an error.
		static void ParseAll(CityDatabase& outCities, EventDatabase& outEvents,
		                     PersonDatabase& outPeople);

		// M158: append one event as a provisional ingest record (idempotent by
		// name). Lets Concept-Lens milestones survive restarts - they reload via
		// LoadAll. Returns true when a new feature was actually written.
		static bool AppendEvent(const HistoricalEvent& e);

		// M166: append one person as a provisional ingest record (idempotent by
		// name), mirroring AppendEvent. Lets Concept-Lens person nouns survive
		// restarts. Returns true when a new feature was actually written.
		static bool AppendPerson(const HistoricalPerson& p);

		// M167: append one country/polity as a provisional ingest record
		// (idempotent by name), mirroring AppendEvent/AppendPerson.
		static bool AppendCountry(const Country& c);

		// ---- per-record edit surface (M102) --------------------------------
		// These only ever touch the ingest files. A curated record is not in
		// them, so it cannot be reached — that is the safety property.

		// Flip a single record's `verified` flag. Returns false if not found,
		// and refuses (returns false) when the record is locked (M105).
		static bool SetVerified(IngestFile file, const std::string& name, bool verified);

		// Drop a single record from its ingest file. Returns false if not found,
		// and refuses when the record is locked (M105).
		static bool Remove(IngestFile file, const std::string& name);

		// M105: lock / unlock a single record. The lock is enforced both here
		// (SetVerified / Remove refuse on a locked record) and in the UI (the
		// controls disappear). WHO may call this is the caller's job to decide —
		// the layer only offers the button to the record's owner.
		//
		// `claimOwner`: when locking a record that has no owner yet (pre-M105),
		// stamp this profile name onto it, so the lock has an owner to answer
		// to after a restart. Ignored when unlocking or already owned.
		static bool SetLocked(IngestFile file, const std::string& name, bool locked,
		                      const std::string& claimOwner = {});

		// How many records each ingest file currently holds (for the Settings
		// page and the "clear" confirmation).
		static int Count();

	};

} // namespace HistoricalMap
