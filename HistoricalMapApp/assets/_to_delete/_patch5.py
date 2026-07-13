import io, os
ROOT = [os.path.join("/sessions", d, "mnt/Hazel/HistoricalMapApp/src")
        for d in os.listdir("/sessions")
        if os.path.isdir(os.path.join("/sessions", d, "mnt/Hazel/HistoricalMapApp/src"))][0]
print("ROOT =", ROOT)

BUF = {}
def _load(rel):
    if rel not in BUF:
        BUF[rel] = io.open(os.path.join(ROOT, rel), encoding="utf-8", newline="").read()
    return BUF[rel]
def edit(rel, old, new, count=1):
    s = _load(rel); n = s.count(old)
    assert n == count, f"{rel}: expected {count} got {n} for {old[:55]!r}"
    BUF[rel] = s.replace(old, new); print("chk ", rel)
def flush():
    for rel, c in BUF.items():
        io.open(os.path.join(ROOT, rel), "w", encoding="utf-8", newline="").write(c)
        print("WROTE", rel)

# 1) EventLoader.cpp : round-trip the no-geo flag into HasCoords
edit("data/EventLoader.cpp",
     "\t\t\te.Location.Longitude = coords[0].as<float>();\n"
     "\t\t\te.Location.Latitude  = coords[1].as<float>();",
     "\t\t\te.Location.Longitude = coords[0].as<float>();\n"
     "\t\t\te.Location.Latitude  = coords[1].as<float>();\n"
     "\t\t\te.HasCoords = !PropBool(props, \"nogeo\", false);   // M158: no-geo round-trip")

# 2) SearchIngest.h : forward-declare HistoricalEvent + AppendEvent()
edit("data/SearchIngest.h",
     "\tclass PersonDatabase;",
     "\tclass PersonDatabase;\n\tstruct HistoricalEvent;")
edit("data/SearchIngest.h",
     "\t\tstatic int LoadAll(CityDatabase& cities, EventDatabase& events, PersonDatabase& people);",
     "\t\tstatic int LoadAll(CityDatabase& cities, EventDatabase& events, PersonDatabase& people);\n"
     "\n"
     "\t\t// M158: append one event as a provisional ingest record (idempotent by\n"
     "\t\t// name). Lets Concept-Lens milestones survive restarts - they reload via\n"
     "\t\t// LoadAll. Returns true when a new feature was actually written.\n"
     "\t\tstatic bool AppendEvent(const HistoricalEvent& e);")

# 3) SearchIngest.cpp : include EventDatabase.h + implement AppendEvent
edit("data/SearchIngest.cpp",
     "#include <set>\n#include <sstream>\n\nnamespace HistoricalMap {",
     "#include <set>\n#include <sstream>\n#include <cstdio>\n\n"
     "#include \"EventDatabase.h\"\n\nnamespace HistoricalMap {")

APPEND_IMPL = (
"\t// ------------------------------------------------------------- append (M158)\n"
"\n"
"\tbool SearchIngest::AppendEvent(const HistoricalEvent& e)\n"
"\t{\n"
"\t\tif (e.Name.empty()) return false;\n"
"\n"
"\t\tconst char* path = EventsPath();\n"
"\t\tconst std::string inner = FeaturesInner(ReadFile(path));\n"
"\t\tif (ExistingNames(inner).count(e.Name)) return false;   // idempotent by name\n"
"\n"
"\t\t// Abstract milestones carry no coordinates; write (0,0) + a \"nogeo\" flag so\n"
"\t\t// the loader marks HasCoords=false (no stray pin) instead of skipping them.\n"
"\t\tconst bool nogeo = !e.HasCoords;\n"
"\t\tchar coords[64];\n"
"\t\tstd::snprintf(coords, sizeof(coords), \"[%.5f,%.5f]\",\n"
"\t\t\tnogeo ? 0.0f : e.Location.Longitude,\n"
"\t\t\tnogeo ? 0.0f : e.Location.Latitude);\n"
"\n"
"\t\tstd::string f = \"{\\\"type\\\":\\\"Feature\\\",\\\"geometry\\\":{\\\"type\\\":\\\"Point\\\",\\\"coordinates\\\":\";\n"
"\t\tf += coords;\n"
"\t\tf += \"},\\\"properties\\\":{\";\n"
"\t\tf += \"\\\"name\\\":\\\"\"        + JsonEsc(e.Name) + \"\\\",\";\n"
"\t\tf += \"\\\"description\\\":\\\"\" + JsonEsc(e.Description) + \"\\\",\";\n"
"\t\tf += \"\\\"civ\\\":\\\"\"         + JsonEsc(e.CivName) + \"\\\",\";\n"
"\t\tf += \"\\\"kind\\\":\\\"\"        + JsonEsc(e.Kind.empty() ? std::string(\"event\") : e.Kind) + \"\\\",\";\n"
"\t\tf += \"\\\"year\\\":\"           + std::to_string(e.Year) + \",\";\n"
"\t\tf += \"\\\"ingest\\\":true,\\\"verified\\\":false,\";\n"
"\t\tf += \"\\\"source\\\":\\\"\"      + JsonEsc(e.Prov.Source.empty() ? std::string(\"wikipedia\") : e.Prov.Source) + \"\\\",\";\n"
"\t\tf += \"\\\"sourceUrl\\\":\\\"\"   + JsonEsc(e.Prov.SourceUrl) + \"\\\",\";\n"
"\t\tf += \"\\\"owner\\\":\\\"\\\",\\\"locked\\\":false\";\n"
"\t\tif (nogeo) f += \",\\\"nogeo\\\":true\";\n"
"\t\tf += \"}}\";\n"
"\n"
"\t\tconst std::string features = inner.empty() ? f : (inner + \",\" + f);\n"
"\t\treturn WriteAtomic(path, \"{\\\"type\\\":\\\"FeatureCollection\\\",\\\"features\\\":[\" + features + \"]}\");\n"
"\t}\n"
"\n"
)
edit("data/SearchIngest.cpp",
     "\tint SearchIngest::Count()",
     APPEND_IMPL + "\tint SearchIngest::Count()")

# 4) Actions.cpp : include + persist each ingested lens event
edit("core/Actions.cpp",
     '#include "HistoricalMapLayer.h"',
     '#include "HistoricalMapLayer.h"\n#include "SearchIngest.h"')
edit("core/Actions.cpp",
     "\t\t\t\tm_Events.Append({ e });",
     "\t\t\t\tm_Events.Append({ e });\n"
     "\t\t\t\tSearchIngest::AppendEvent(e);   // M158: persist to the ingest library")

flush()
print("DONE")
