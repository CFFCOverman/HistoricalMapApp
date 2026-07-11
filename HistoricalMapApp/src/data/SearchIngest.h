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

	class SearchIngest
	{
	public:
		static const char* CitiesPath()  { return "assets/data/ingest_cities.geojson"; }
		static const char* EventsPath()  { return "assets/data/ingest_events.geojson"; }
		static const char* PersonsPath() { return "assets/data/ingest_persons.geojson"; }

		// Merge the ingest files into the live databases. Call once at startup,
		// AFTER the curated files are loaded so curated names win on collision.
		// Returns the number of records added. Missing files are not an error.
		static int LoadAll(CityDatabase& cities, EventDatabase& events, PersonDatabase& people);

		// Append every persistable hit to the right file, skipping names already
		// on disk. Returns how many were newly written. Non-persistable hits
		// (unclassified, or with no coordinates) are silently ignored — they are
		// reading links, not data points.
		//
		// M105: `owner` is stamped onto every record written (the profile name
		// signed in at save time). Empty is allowed — the record is then
		// "unowned" and anyone may later lock or edit it.
		static int Save(const std::vector<SearchHit>& hits, const std::string& owner = {});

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

		// ---- M142: the PENDING queue ---------------------------------------
		// Everything acquired is archived. A hit that cannot be persisted yet
		// (unclassified kind, or no coordinates) is FILED here instead of
		// dropped; the AI tidy pass later classifies + grounds these and
		// promotes them into the four category files. YAML because a pending
		// hit may have no coordinates, so it cannot be a GeoJSON feature yet.

		static const char* PendingPath() { return "assets/data/ingest_pending.yaml"; }

		// Append hits to the queue, de-duplicated by title (against the queue
		// AND idempotently across calls). Returns how many were newly filed.
		static int  SavePending(const std::vector<SearchHit>& hits);

		// Read the whole queue. Missing file → false (empty queue, first run).
		static bool LoadPending(std::vector<SearchHit>& out);

		// Overwrite the queue (the tidy pass writes back what it kept).
		static void WritePending(const std::vector<SearchHit>& all);

		static int  PendingCount();

		// How many records each ingest file currently holds (for the Settings
		// page and the "clear" confirmation).
		static int Count();

		// Delete all three ingest files. Used by "Clear ingested data".
		// The curated datasets are never touched.
		static bool ClearAll();
	};

} // namespace HistoricalMap
