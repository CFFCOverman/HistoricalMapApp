import io, os
ROOT = [os.path.join("/sessions", d, "mnt/Hazel/HistoricalMapApp/src")
        for d in os.listdir("/sessions")
        if os.path.isdir(os.path.join("/sessions", d, "mnt/Hazel/HistoricalMapApp/src"))][0]
print("ROOT =", ROOT)

def edit(rel, old, new, count=1):
    p = os.path.join(ROOT, rel)
    s = io.open(p, encoding="utf-8", newline="").read()
    n = s.count(old)
    assert n == count, f"{rel}: expected {count} got {n} for {old[:55]!r}"
    io.open(p, "w", encoding="utf-8", newline="").write(s.replace(old, new))
    print("OK  ", rel)

# --- A) header: console state + method decls ---
edit("core/HistoricalMapLayer.h",
     "\t\tvoid DrawMilestoneInfoWindow();",
     "\t\tvoid DrawMilestoneInfoWindow();\n"
     "\n"
     "\t\t// In-app console (M159): the backtick key (`) toggles it; type\n"
     "\t\t// \"/data\" to print current record counts. Log + input are in-memory.\n"
     "\t\tbool                     m_ShowConsole = false;\n"
     "\t\tchar                     m_ConsoleInput[256] = { 0 };\n"
     "\t\tstd::vector<std::string> m_ConsoleLog;\n"
     "\t\tbool                     m_ConsoleScrollToBottom = false;\n"
     "\t\tvoid DrawConsole();\n"
     "\t\tvoid RunConsoleCommand(const std::string& line);")

# --- B) OnImGuiRender: draw the console ---
edit("core/HistoricalMapLayer.cpp",
     "\t\tDrawMilestoneInfoWindow();",
     "\t\tDrawMilestoneInfoWindow();\n"
     "\t\t// M159: developer console (type \"/data\" for record counts).\n"
     "\t\tDrawConsole();")

# --- C) OnKeyPressed: backtick toggles the console ---
edit("core/HistoricalMapLayer.cpp",
     "\t\t// Don't steal other keys while an ImGui text input has focus.\n"
     "\t\tif (ImGui::GetIO().WantCaptureKeyboard)",
     "\t\t// Backtick (`) toggles the developer console (M159). Allowed even\n"
     "\t\t// while the console's own input is focused, so the same key closes it.\n"
     "\t\tif (e.GetKeyCode() == Hazel::Key::GraveAccent &&\n"
     "\t\t    (m_ShowConsole || !ImGui::GetIO().WantCaptureKeyboard))\n"
     "\t\t{\n"
     "\t\t\tm_ShowConsole = !m_ShowConsole;\n"
     "\t\t\treturn false;\n"
     "\t\t}\n"
     "\n"
     "\t\t// Don't steal other keys while an ImGui text input has focus.\n"
     "\t\tif (ImGui::GetIO().WantCaptureKeyboard)")

# --- D) Panel_Info.cpp: DrawConsole + RunConsoleCommand definitions ---
FUNCS = "\n".join([
"\t// ------------------------------------------------------------------",
"\t//  In-app console (M159) - the backtick key toggles it; type commands",
"\t//  like \"/data\" to print how many records each database holds right",
"\t//  now. Purely diagnostic; the log and input are in-memory only.",
"\t// ------------------------------------------------------------------",
"\tvoid HistoricalMapLayer::RunConsoleCommand(const std::string& line)",
"\t{",
"\t\tauto trim = [](std::string s) -> std::string {",
"\t\t\tconst size_t a = s.find_first_not_of(\" \\t\\r\\n\");",
"\t\t\tif (a == std::string::npos) return std::string();",
"\t\t\tconst size_t b = s.find_last_not_of(\" \\t\\r\\n\");",
"\t\t\treturn s.substr(a, b - a + 1);",
"\t\t};",
"\t\tconst std::string cmd = trim(line);",
"\t\tif (cmd.empty()) return;",
"",
"\t\tm_ConsoleLog.push_back(\"> \" + cmd);",
"\t\tm_ConsoleScrollToBottom = true;",
"",
"\t\tif (cmd == \"/data\")",
"\t\t{",
"\t\t\tsize_t aiEv = 0, curEv = 0;",
"\t\t\tfor (const auto& e : m_Events.All()) { if (e.FromAi) ++aiEv; if (e.Current) ++curEv; }",
"\t\t\tm_ConsoleLog.push_back(\"-- data counts --\");",
"\t\t\tm_ConsoleLog.push_back(\"events        : \" + std::to_string(m_Events.All().size())",
"\t\t\t                       + \"  (ai \" + std::to_string(aiEv)",
"\t\t\t                       + \", current \" + std::to_string(curEv) + \")\");",
"\t\t\tm_ConsoleLog.push_back(\"people        : \" + std::to_string(m_People.All().size()));",
"\t\t\tm_ConsoleLog.push_back(\"cities        : \" + std::to_string(m_Cities.All().size()));",
"\t\t\tm_ConsoleLog.push_back(\"countries     : \" + std::to_string(m_Countries.All().size()));",
"\t\t\tm_ConsoleLog.push_back(\"civilizations : \" + std::to_string(m_Regions.All().size()));",
"\t\t}",
"\t\telse if (cmd == \"/clear\")",
"\t\t{",
"\t\t\tm_ConsoleLog.clear();",
"\t\t}",
"\t\telse if (cmd == \"/help\" || cmd == \"/?\")",
"\t\t{",
"\t\t\tm_ConsoleLog.push_back(\"commands:\");",
"\t\t\tm_ConsoleLog.push_back(\"  /data   record counts (events, people, cities, countries, civs)\");",
"\t\t\tm_ConsoleLog.push_back(\"  /clear  clear this log\");",
"\t\t\tm_ConsoleLog.push_back(\"  /help   this list\");",
"\t\t}",
"\t\telse",
"\t\t{",
"\t\t\tm_ConsoleLog.push_back(\"unknown command '\" + cmd + \"' - try /help\");",
"\t\t}",
"\t}",
"",
"\tvoid HistoricalMapLayer::DrawConsole()",
"\t{",
"\t\tif (!m_ShowConsole) return;",
"",
"\t\tImGui::SetNextWindowSize(ImVec2(540.0f, 340.0f), ImGuiCond_FirstUseEver);",
"\t\tif (!ImGui::Begin(T(\"Console\"), &m_ShowConsole))",
"\t\t{",
"\t\t\tImGui::End();",
"\t\t\treturn;",
"\t\t}",
"",
"\t\tImGui::TextDisabled(\"%s\", T(\"Type /data then Enter.  /help lists commands.  ` closes.\"));",
"\t\tImGui::Separator();",
"",
"\t\tconst float footer = ImGui::GetFrameHeightWithSpacing() + 6.0f;",
"\t\tif (ImGui::BeginChild(\"##consolelog\", ImVec2(0.0f, -footer), true,",
"\t\t                      ImGuiWindowFlags_HorizontalScrollbar))",
"\t\t{",
"\t\t\tfor (const auto& l : m_ConsoleLog)",
"\t\t\t\tImGui::TextUnformatted(l.c_str());",
"\t\t\tif (m_ConsoleScrollToBottom) { ImGui::SetScrollHereY(1.0f); m_ConsoleScrollToBottom = false; }",
"\t\t}",
"\t\tImGui::EndChild();",
"",
"\t\tImGui::SetNextItemWidth(-1.0f);",
"\t\tconst ImGuiInputTextFlags flags =",
"\t\t\tImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackCharFilter;",
"\t\tauto charFilter = [](ImGuiInputTextCallbackData* d) -> int {",
"\t\t\t// Keep the toggle key ('`' / '~') out of the input box.",
"\t\t\treturn (d->EventChar == '`' || d->EventChar == '~') ? 1 : 0;",
"\t\t};",
"\t\tconst bool entered = ImGui::InputText(\"##consolein\", m_ConsoleInput,",
"\t\t                                      sizeof(m_ConsoleInput), flags, charFilter);",
"\t\tif (entered)",
"\t\t{",
"\t\t\tRunConsoleCommand(m_ConsoleInput);",
"\t\t\tm_ConsoleInput[0] = '\\0';",
"\t\t\tImGui::SetKeyboardFocusHere(-1);   // keep typing without re-clicking",
"\t\t}",
"\t\tif (ImGui::IsWindowAppearing())",
"\t\t\tImGui::SetKeyboardFocusHere(-1);",
"",
"\t\tImGui::End();",
"\t}",
"",
"",
])
edit("core/panels/Panel_Info.cpp",
     "} // namespace HistoricalMap",
     FUNCS + "} // namespace HistoricalMap")

print("DONE")
