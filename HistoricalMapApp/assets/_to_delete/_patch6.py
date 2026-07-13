import io, glob, os
root = glob.glob("/sessions/*/mnt/Hazel/HistoricalMapApp/src")[0]
print("ROOT =", root)
BUF = {}
def load(rel):
    if rel not in BUF: BUF[rel]=io.open(os.path.join(root,rel),encoding="utf-8",newline="").read()
    return BUF[rel]
def rep(rel, old, new, count=1):
    s=load(rel); n=s.count(old)
    assert n==count, f"{rel}: expected {count} got {n} for {old[:50]!r}"
    BUF[rel]=s.replace(old,new); print("chk", rel)

SH="data/SearchIngest.h"; SC="data/SearchIngest.cpp"
H="core/HistoricalMapLayer.h"; C="core/HistoricalMapLayer.cpp"; A="core/Actions.cpp"

# E1: SearchIngest.h  LoadAll decl -> ParseAll decl
rep(SH,
"\t\t// Merge the ingest files into the live databases. Call once at startup,\n"
"\t\t// AFTER the curated files are loaded so curated names win on collision.\n"
"\t\t// Returns the number of records added. Missing files are not an error.\n"
"\t\tstatic int LoadAll(CityDatabase& cities, EventDatabase& events, PersonDatabase& people);",
"\t\t// M161: parse the ingest files into the given (temporary) databases,\n"
"\t\t// WITHOUT merging - the slow yaml-cpp work, run it on a worker thread.\n"
"\t\t// The caller merges the temp DBs into the live ones (curated wins) on\n"
"\t\t// the main thread. Missing files are not an error.\n"
"\t\tstatic void ParseAll(CityDatabase& outCities, EventDatabase& outEvents,\n"
"\t\t                     PersonDatabase& outPeople);")

# E2: SearchIngest.cpp  LoadAll def -> ParseAll def  (note the em-dash in the old comment)
rep(SC,
"\tint SearchIngest::LoadAll(CityDatabase& cities, EventDatabase& events, PersonDatabase& people)\n"
"\t{\n"
"\t\tint total = 0;\n"
"\n"
"\t\tif (std::filesystem::exists(CitiesPath()))\n"
"\t\t{\n"
"\t\t\tCityDatabase tmp;\n"
"\t\t\tif (CityLoader::LoadGeoJsonFile(CitiesPath(), tmp))\n"
"\t\t\t{\n"
"\t\t\t\t// CityDatabase::Add already skips names that exist — curated wins.\n"
"\t\t\t\tconst size_t before = cities.All().size();\n"
"\t\t\t\tcities.Add(tmp.All());\n"
"\t\t\t\ttotal += (int)(cities.All().size() - before);\n"
"\t\t\t}\n"
"\t\t}\n"
"\t\tif (std::filesystem::exists(EventsPath()))\n"
"\t\t{\n"
"\t\t\tEventDatabase tmp;\n"
"\t\t\tif (EventLoader::LoadGeoJsonFile(EventsPath(), tmp))\n"
"\t\t\t\ttotal += events.Append(tmp.All());\n"
"\t\t}\n"
"\t\tif (std::filesystem::exists(PersonsPath()))\n"
"\t\t{\n"
"\t\t\tPersonDatabase tmp;\n"
"\t\t\tif (PersonLoader::LoadGeoJsonFile(PersonsPath(), tmp))\n"
"\t\t\t\ttotal += people.Append(tmp.All());\n"
"\t\t}\n"
"\n"
"\t\tif (total > 0) HZ_INFO(\"SearchIngest: merged {} ingested record(s).\", total);\n"
"\t\treturn total;\n"
"\t}",
"\tvoid SearchIngest::ParseAll(CityDatabase& outCities, EventDatabase& outEvents,\n"
"\t                            PersonDatabase& outPeople)\n"
"\t{\n"
"\t\tif (std::filesystem::exists(CitiesPath()))\n"
"\t\t\tCityLoader::LoadGeoJsonFile(CitiesPath(), outCities);\n"
"\t\tif (std::filesystem::exists(EventsPath()))\n"
"\t\t\tEventLoader::LoadGeoJsonFile(EventsPath(), outEvents);\n"
"\t\tif (std::filesystem::exists(PersonsPath()))\n"
"\t\t\tPersonLoader::LoadGeoJsonFile(PersonsPath(), outPeople);\n"
"\t}")

# E3: header async members
rep(H,
"\t\tvoid PumpRegionWorld();",
"\t\tvoid PumpRegionWorld();\n"
"\n"
"\t\t// M161: the ingest layer (search + concept-lens records) is parsed off\n"
"\t\t// the main thread and merged on it by PumpIngest, so a growing library\n"
"\t\t// never freezes the loading screen.\n"
"\t\tCityDatabase        m_IngestCitiesTmp;\n"
"\t\tEventDatabase       m_IngestEventsTmp;\n"
"\t\tPersonDatabase      m_IngestPeopleTmp;\n"
"\t\tstd::thread         m_IngestThread;\n"
"\t\tstd::atomic<bool>   m_IngestReady{ false };\n"
"\t\tbool                m_IngestStarted = false;\n"
"\t\tbool                m_IngestMerged  = false;\n"
"\t\tvoid BeginIngestAsync();\n"
"\t\tvoid PumpIngest();")

# E4: stage 5 — kick async instead of sync LoadAll
rep(C,
"\t\tm_IngestCount = SearchIngest::Count();\n"
"\t\tif (m_IngestCount > 0)\n"
"\t\t\tSearchIngest::LoadAll(m_Cities, m_Events, m_People);",
"\t\tm_IngestCount = SearchIngest::Count();\n"
"\t\tBeginIngestAsync();   // M161: parse the ingest layer off the main thread")

# E5: OnUpdate — pump the ingest merge
rep(C,
"\t\tPumpEnrichmentCache();   // M155: apply the async-parsed enrichment cache",
"\t\tPumpEnrichmentCache();   // M155: apply the async-parsed enrichment cache\n"
"\t\tPumpIngest();            // M161: merge the async-parsed ingest layer")

# E6: OnDetach — join the ingest thread
rep(C,
"\t\tif (m_EnrichCacheThread.joinable()) m_EnrichCacheThread.join();",
"\t\tif (m_EnrichCacheThread.joinable()) m_EnrichCacheThread.join();\n"
"\t\tif (m_IngestThread.joinable()) m_IngestThread.join();")

# E7: Actions.cpp — BeginIngestAsync + PumpIngest definitions (after PumpRegionWorld)
rep(A,
"\t\t// All polities are in now - apply the enrichment cache (descriptions).\n"
"\t\tBeginEnrichmentCacheAsync();\n"
"\t}",
"\t\t// All polities are in now - apply the enrichment cache (descriptions).\n"
"\t\tBeginEnrichmentCacheAsync();\n"
"\t}\n"
"\n"
"\t// M161: parse the ingest layer OFF the main thread (search + concept-lens\n"
"\t// records grow without bound; yaml-cpp is slow, so a big library would\n"
"\t// freeze the loading screen). The parse touches only files + temp DBs; the\n"
"\t// merge into the live DBs happens on the main thread in PumpIngest.\n"
"\tvoid HistoricalMapLayer::BeginIngestAsync()\n"
"\t{\n"
"\t\tif (m_IngestStarted) return;\n"
"\t\tm_IngestStarted = true;\n"
"\t\tif (m_IngestCount <= 0) { m_IngestReady.store(true); return; }\n"
"\t\tm_IngestThread = std::thread([this]\n"
"\t\t{\n"
"\t\t\tSearchIngest::ParseAll(m_IngestCitiesTmp, m_IngestEventsTmp, m_IngestPeopleTmp);\n"
"\t\t\tm_IngestReady.store(true);   // temp DBs published before the flag\n"
"\t\t});\n"
"\t}\n"
"\n"
"\tvoid HistoricalMapLayer::PumpIngest()\n"
"\t{\n"
"\t\tif (!m_IngestStarted || m_IngestMerged) return;\n"
"\t\tif (!m_IngestReady.load()) return;\n"
"\t\tif (m_IngestThread.joinable()) m_IngestThread.join();\n"
"\t\tm_IngestMerged = true;\n"
"\n"
"\t\t// Curated data is already loaded, so Add/Append (which skip existing\n"
"\t\t// names) let curated win any collision - same order as the old sync load.\n"
"\t\tint total = 0;\n"
"\t\tconst size_t cBefore = m_Cities.All().size();\n"
"\t\tm_Cities.Add(m_IngestCitiesTmp.All());\n"
"\t\ttotal += (int)(m_Cities.All().size() - cBefore);\n"
"\t\ttotal += m_Events.Append(m_IngestEventsTmp.All());\n"
"\t\ttotal += m_People.Append(m_IngestPeopleTmp.All());\n"
"\t\tif (total > 0)\n"
"\t\t\tHZ_INFO(\"SearchIngest merged (async): {} record(s).\", total);\n"
"\t}")

for rel,c in BUF.items():
    io.open(os.path.join(root,rel),"w",encoding="utf-8",newline="").write(c); print("WROTE",rel)
print("DONE")
