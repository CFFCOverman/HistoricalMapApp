import io, glob, os, re
root = glob.glob("/sessions/*/mnt/Hazel/HistoricalMapApp/src")[0]
BUF = {}
def load(rel):
    if rel not in BUF: BUF[rel]=io.open(os.path.join(root,rel),encoding="utf-8",newline="").read()
    return BUF[rel]
def rep(rel, old, new, count=1):
    s=load(rel); n=s.count(old)
    assert n==count, f"{rel}: expected {count} got {n} for {old[:45]!r}"
    BUF[rel]=s.replace(old,new); print("chk", rel)
def resub(rel, pat, repl, count):
    s=load(rel); new,k=re.subn(pat,repl,s)
    assert k==count, f"{rel}: regex expected {count} got {k}"
    BUF[rel]=new; print("chk-re", rel)

# 1) drop the fuzzy-search fallback in FetchArticleAsync (exact title only)
rep("net/HttpsWikipediaClient.cpp",
"\t\t\t// 2) Fuzzy search fallback (best-matching article).\n"
"\t\t\tconst std::string searchPath =\n"
"\t\t\t\t\"/w/api.php?action=query&generator=search\"\n"
"\t\t\t\t\"&gsrsearch=\" + UrlEncodeSegment(query) +\n"
"\t\t\t\t\"&gsrlimit=1&prop=extracts&explaintext=1&redirects=1\"\n"
"\t\t\t\t\"&format=json&formatversion=2\";\n"
"\n"
"\t\t\tif (!tryPath(exactPath) && !tryPath(searchPath) && r.Error.empty())\n"
"\t\t\t\tr.Error = \"No article found for '\" + query + \"'.\";",
"\t\t\t// No fuzzy-search fallback: a query with no exact article reports\n"
"\t\t\t// \"not found\" rather than risk a tangential wrong page.\n"
"\t\t\tif (!tryPath(exactPath) && r.Error.empty())\n"
"\t\t\t\tr.Error = \"No article found for '\" + query + \"'.\";")

# 2) DrawWikiBody: show a visible "no article" message instead of a silent return
rep("core/panels/Panel_Info.cpp",
"\t\tif (full.empty()) return;   // no article — the short description stands",
"\t\tif (full.empty()) { ImGui::TextDisabled(\"%s\", T(\"No Wikipedia article found.\")); return; }")

# 3) localization: Chinese for the new message (next to "fetching Wikipedia...")
resub("core/Localization.cpp",
      r'(\{ "fetching Wikipedia\.\.\.",\s*"[^"]*" \},)',
      r'\1\n\t\t\t{ "No Wikipedia article found.", "维基百科没有该条目。" },',
      1)

for rel,c in BUF.items():
    io.open(os.path.join(root,rel),"w",encoding="utf-8",newline="").write(c); print("WROTE",rel)
print("DONE")
