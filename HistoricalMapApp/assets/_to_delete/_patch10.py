import io, glob, os
root = glob.glob("/sessions/*/mnt/Hazel/HistoricalMapApp/src")[0]
rel = "net/HttpsWikipediaClient.cpp"
p = os.path.join(root, rel)
s = io.open(p, encoding="utf-8", newline="").read()

# 1) fix the now-stale path-1 comment (ASCII substring only, avoids the arrow char)
old_c = "fall through to search."
assert s.count(old_c) == 1, f"comment count {s.count(old_c)}"
s = s.replace(old_c, "not found (no fuzzy fallback).")

# 2) remove the entire path-2 fuzzy-search fallback; report not-found instead
start = "\t\t\t// 2) Search fallback: resolve the best-matching article and pull its"
end   = "\t\t\tsubmit(std::move(r));"
assert s.count(start) == 1, f"start count {s.count(start)}"
i = s.index(start); j = s.index(end, i)
NEW = "\n".join([
"\t\t\t// No exact-title article - report \"not found\". No fuzzy search: the",
"\t\t\t// caller (the Concept-Lens ingest) treats a miss as \"skip\", so only an",
"\t\t\t// exact page-title match ever succeeds - search the event's own name,",
"\t\t\t// persist it if that page exists, otherwise nothing.",
"\t\t\tif (r.Error.empty())",
"\t\t\t\tr.Error = \"No article found for '\" + title + \"'.\";",
"", "",
])
s = s[:i] + NEW + s[j:]

io.open(p, "w", encoding="utf-8", newline="").write(s)
print("OK wrote", rel)
