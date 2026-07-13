import io, glob, os
root = glob.glob("/sessions/*/mnt/Hazel/HistoricalMapApp/src")[0]
rel = "net/HttpsWikipediaClient.cpp"
p = os.path.join(root, rel)
s = io.open(p, encoding="utf-8", newline="").read()

start = "\t\t\t// One round-trip: resolve the query via search AND pull the full"
end   = "\t\t\tHazel::Application::Get().SubmitToMainThread("
assert s.count(start) == 1, f"start count {s.count(start)}"
i = s.index(start); j = s.index(end, i)

NEW = "\n".join([
"\t\t\t// Resolve the article. Prefer an EXACT title match (following",
"\t\t\t// redirects) so an entity name like \"宋朝\" returns the dynasty",
"\t\t\t// article, not a tangential search hit such as a TV drama about it.",
"\t\t\t// Only when there is no exact article do we fall back to fuzzy search.",
"\t\t\tauto tryPath = [&](const std::string& pth) -> bool",
"\t\t\t{",
"\t\t\t\tstd::string body, error;",
"\t\t\t\tif (!HttpsGetToString(host, std::wstring(pth.begin(), pth.end()), body, error))",
"\t\t\t\t{",
"\t\t\t\t\tr.Ok = false;",
"\t\t\t\t\tr.Error = \"Article fetch failed: \" + error;",
"\t\t\t\t\treturn false;",
"\t\t\t\t}",
"\t\t\t\tstd::string text, title;",
"\t\t\t\tif (!ExtractJsonString(body, \"extract\", text) || text.empty())",
"\t\t\t\t\treturn false;   // no article on this path",
"\t\t\t\tconstexpr size_t kMaxChars = 60000;",
"\t\t\t\tif (text.size() > kMaxChars)",
"\t\t\t\t{",
"\t\t\t\t\ttext.resize(kMaxChars);",
"\t\t\t\t\ttext += \"\\n\\n[Article truncated - use 'Open in browser' for the rest.]\";",
"\t\t\t\t}",
"\t\t\t\tr.Ok    = true;",
"\t\t\t\tr.Text  = std::move(text);",
"\t\t\t\tr.Title = ExtractJsonString(body, \"title\", title) ? title : query;",
"\t\t\t\treturn true;",
"\t\t\t};",
"",
"\t\t\t// 1) Exact title (redirects followed) — formatversion=2 flattens to",
"\t\t\t//    query.pages[0].{title, extract}. Missing title => no extract.",
"\t\t\tconst std::string exactPath =",
"\t\t\t\t\"/w/api.php?action=query&prop=extracts&explaintext=1&redirects=1\"",
"\t\t\t\t\"&titles=\" + UrlEncodeSegment(query) +",
"\t\t\t\t\"&format=json&formatversion=2\";",
"\t\t\t// 2) Fuzzy search fallback (best-matching article).",
"\t\t\tconst std::string searchPath =",
"\t\t\t\t\"/w/api.php?action=query&generator=search\"",
"\t\t\t\t\"&gsrsearch=\" + UrlEncodeSegment(query) +",
"\t\t\t\t\"&gsrlimit=1&prop=extracts&explaintext=1&redirects=1\"",
"\t\t\t\t\"&format=json&formatversion=2\";",
"",
"\t\t\tif (!tryPath(exactPath) && !tryPath(searchPath) && r.Error.empty())",
"\t\t\t\tr.Error = \"No article found for '\" + query + \"'.\";",
"",
"",
])

s = s[:i] + NEW + s[j:]
io.open(p, "w", encoding="utf-8", newline="").write(s)
print("OK wrote", rel)
