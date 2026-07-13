import io, os
ROOT = [os.path.join("/sessions", d, "mnt/Hazel/HistoricalMapApp/src")
        for d in os.listdir("/sessions")
        if os.path.isdir(os.path.join("/sessions", d, "mnt/Hazel/HistoricalMapApp/src"))][0]
print("ROOT =", ROOT)

BUF = {}   # rel -> current content (buffered; flushed only if all pass)
NEWFILES = set()

def _load(rel):
    if rel not in BUF:
        p = os.path.join(ROOT, rel)
        BUF[rel] = io.open(p, encoding="utf-8", newline="").read()
    return BUF[rel]

def edit(rel, old, new, count=1):
    s = _load(rel)
    n = s.count(old)
    assert n == count, f"{rel}: expected {count} got {n} for {old[:55]!r}"
    BUF[rel] = s.replace(old, new)
    print("chk ", rel)

def write_file(rel, content):
    assert rel not in BUF, rel
    BUF[rel] = content
    NEWFILES.add(rel)
    print("chk(new)", rel)

def replace_region(rel, start, end, new):
    s = _load(rel)
    assert s.count(start) == 1, f"{rel}: start x{s.count(start)}"
    i = s.index(start); j = s.index(end, i)
    BUF[rel] = s[:i] + new + s[j:]
    print("chk ", rel)

def _flush():
    for rel, content in BUF.items():
        io.open(os.path.join(ROOT, rel), "w", encoding="utf-8", newline="").write(content)
        print("WROTE", rel)

# ==================================================================
# 0) NEW FILE: Console.h  (header-only, decoupled)
# ==================================================================
CONSOLE_H = r'''#pragma once

// Console (M159) - a small, self-contained in-app developer console.
//
// Decoupled on purpose: this class knows nothing about the map, the
// databases, or the app's localization. It owns a command registry, a log,
// and an input line, and renders itself. The owner injects app-specific
// commands via Register() (e.g. "/data"); the built-in "/help" and "/clear"
// need only the console itself.
//
// Header-only so a plain Build picks it up with no project regeneration.

#include <string>
#include <vector>
#include <map>
#include <functional>

#include <imgui.h>

namespace HistoricalMap {

    class Console
    {
    public:
        using Handler = std::function<void(Console&, const std::string& args)>;

        Console()
        {
            Register("/help",  "list commands",  [](Console& c, const std::string&) { c.PrintHelp(); });
            Register("/clear", "clear this log", [](Console& c, const std::string&) { c.Clear(); });
        }

        // Register (or replace) a command. `name` includes the leading '/'.
        void Register(const std::string& name, const std::string& help, Handler fn)
        {
            m_Commands[name] = Command{ help, std::move(fn) };
        }

        void Print(const std::string& line) { m_Log.push_back(line); m_ScrollDown = true; }
        void Clear() { m_Log.clear(); }

        void PrintHelp()
        {
            Print("commands:");
            for (const auto& kv : m_Commands)
                Print("  " + kv.first + (kv.second.Help.empty() ? std::string() : "   " + kv.second.Help));
        }

        bool IsVisible() const { return m_Visible; }
        void SetVisible(bool v) { m_Visible = v; if (v) m_FocusInput = true; }
        void Toggle() { SetVisible(!m_Visible); }

        // Parse one input line ("cmd rest...") and dispatch to its handler.
        void Execute(const std::string& line)
        {
            const std::string s = Trim(line);
            if (s.empty()) return;
            Print("> " + s);

            std::string name = s, args;
            const size_t sp = s.find(' ');
            if (sp != std::string::npos) { name = s.substr(0, sp); args = Trim(s.substr(sp + 1)); }

            auto it = m_Commands.find(name);
            if (it != m_Commands.end()) it->second.Fn(*this, args);
            else Print("unknown command '" + name + "' - try /help");
        }

        // Render the window. `title` and `hint` are supplied by the caller, so
        // the console stays free of the app's localization and hotkey details.
        void Draw(const char* title, const char* hint)
        {
            if (!m_Visible) return;

            // Pin to the main viewport: with multi-viewport enabled a free
            // window detaches into its own OS window while dragging, which
            // stutters. Kept in-window, the title-bar drag stays smooth.
            ImGuiViewport* vp = ImGui::GetMainViewport();
            ImGui::SetNextWindowViewport(vp->ID);
            ImGui::SetNextWindowSize(ImVec2(560.0f, 360.0f), ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowPos(
                ImVec2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.55f),
                ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));

            if (!ImGui::Begin(title, &m_Visible))
            {
                ImGui::End();
                return;
            }

            if (hint && hint[0])
            {
                ImGui::TextDisabled("%s", hint);
                ImGui::Separator();
            }

            const float footer = ImGui::GetFrameHeightWithSpacing() + 6.0f;
            if (ImGui::BeginChild("##consolelog", ImVec2(0.0f, -footer), true,
                                  ImGuiWindowFlags_HorizontalScrollbar))
            {
                for (const auto& l : m_Log)
                    ImGui::TextUnformatted(l.c_str());
                if (m_ScrollDown) { ImGui::SetScrollHereY(1.0f); m_ScrollDown = false; }
            }
            ImGui::EndChild();

            if (m_FocusInput) { ImGui::SetKeyboardFocusHere(); m_FocusInput = false; }
            ImGui::SetNextItemWidth(-1.0f);
            const ImGuiInputTextFlags flags =
                ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackCharFilter;
            auto charFilter = [](ImGuiInputTextCallbackData* d) -> int {
                // Keep the classic toggle key ('`' / '~') out of the input box.
                return (d->EventChar == '`' || d->EventChar == '~') ? 1 : 0;
            };
            if (ImGui::InputText("##consolein", m_Input, sizeof(m_Input), flags, charFilter))
            {
                Execute(m_Input);
                m_Input[0] = '\0';
                ImGui::SetKeyboardFocusHere(-1);   // keep typing without re-clicking
            }

            ImGui::End();
        }

    private:
        struct Command { std::string Help; Handler Fn; };

        static std::string Trim(const std::string& s)
        {
            const size_t a = s.find_first_not_of(" \t\r\n");
            if (a == std::string::npos) return std::string();
            const size_t b = s.find_last_not_of(" \t\r\n");
            return s.substr(a, b - a + 1);
        }

        std::map<std::string, Command> m_Commands;   // ordered -> stable /help listing
        std::vector<std::string>       m_Log;
        char                           m_Input[256] = { 0 };
        bool                           m_Visible    = false;
        bool                           m_ScrollDown = false;
        bool                           m_FocusInput = false;
    };

} // namespace HistoricalMap
'''
write_file("core/Console.h", CONSOLE_H)

# ==================================================================
# 1) HistoricalMapLayer.h : include + swap console members
# ==================================================================
edit("core/HistoricalMapLayer.h",
     '#include "ConceptLens.h"',
     '#include "ConceptLens.h"\n#include "Console.h"')

edit("core/HistoricalMapLayer.h",
     "\t\t// In-app console (M159): the backtick key (`) toggles it; type\n"
     "\t\t// \"/data\" to print current record counts. Log + input are in-memory.\n"
     "\t\tbool                     m_ShowConsole = false;\n"
     "\t\tchar                     m_ConsoleInput[256] = { 0 };\n"
     "\t\tstd::vector<std::string> m_ConsoleLog;\n"
     "\t\tbool                     m_ConsoleScrollToBottom = false;\n"
     "\t\tvoid DrawConsole();\n"
     "\t\tvoid RunConsoleCommand(const std::string& line);",
     "\t\t// In-app console (M159) - decoupled module (see Console.h). A\n"
     "\t\t// rebindable hotkey toggles it; app commands are injected in\n"
     "\t\t// SetupConsoleCommands(). Log/input/registry live in the Console.\n"
     "\t\tConsole m_Console;\n"
     "\t\tint     m_ConsoleHotkey    = Hazel::Key::GraveAccent;  // rebindable in Settings\n"
     "\t\tbool    m_ConsoleRebinding = false;                    // Settings capture flag\n"
     "\t\tvoid SetupConsoleCommands();")

# ==================================================================
# 2) HistoricalMapLayer.cpp
# ==================================================================
# 2a) ConsoleKeyName helper, inserted before the constructor
edit("core/HistoricalMapLayer.cpp",
     "\tHistoricalMapLayer::HistoricalMapLayer()",
     "\t// M159: human-readable name for a key code (console hotkey UI).\n"
     "\tstatic std::string ConsoleKeyName(int k)\n"
     "\t{\n"
     "\t\tif (k == Hazel::Key::Space)       return \"Space\";\n"
     "\t\tif (k == Hazel::Key::GraveAccent) return \"` (backtick)\";\n"
     "\t\tif (k >= Hazel::Key::A  && k <= Hazel::Key::Z)   return std::string(1, (char)('A' + (k - Hazel::Key::A)));\n"
     "\t\tif (k >= Hazel::Key::D0 && k <= Hazel::Key::D9)  return std::string(1, (char)('0' + (k - Hazel::Key::D0)));\n"
     "\t\tif (k >= Hazel::Key::F1 && k <= Hazel::Key::F12) return \"F\" + std::to_string(1 + (k - Hazel::Key::F1));\n"
     "\t\treturn \"Key \" + std::to_string(k);\n"
     "\t}\n"
     "\n"
     "\tHistoricalMapLayer::HistoricalMapLayer()")

# 2b) constructor body: register commands
edit("core/HistoricalMapLayer.cpp",
     "\t\t  m_CameraController(2.0f / 1.0f, /*rotation=*/false)\n\t{}",
     "\t\t  m_CameraController(2.0f / 1.0f, /*rotation=*/false)\n"
     "\t{\n"
     "\t\tSetupConsoleCommands();\n"
     "\t}")

# 2c) OnImGuiRender: draw via the module
edit("core/HistoricalMapLayer.cpp",
     "\t\t// M159: developer console (type \"/data\" for record counts).\n"
     "\t\tDrawConsole();",
     "\t\t// M159: developer console (decoupled - see Console.h).\n"
     "\t\t{\n"
     "\t\t\tconst std::string hint =\n"
     "\t\t\t\tstd::string(T(\"Type /data then Enter.  /help lists commands.  Toggle key: \"))\n"
     "\t\t\t\t+ ConsoleKeyName(m_ConsoleHotkey);\n"
     "\t\t\tm_Console.Draw(T(\"Console\"), hint.c_str());\n"
     "\t\t}")

# 2d) OnKeyPressed: rebind capture at the very top
edit("core/HistoricalMapLayer.cpp",
     "\tbool HistoricalMapLayer::OnKeyPressed(Hazel::KeyPressedEvent& e)\n\t{",
     "\tbool HistoricalMapLayer::OnKeyPressed(Hazel::KeyPressedEvent& e)\n"
     "\t{\n"
     "\t\t// M159: console hotkey rebind - capture the next key. Runs first so\n"
     "\t\t// Escape cancels cleanly instead of falling through to the menu.\n"
     "\t\tif (m_ConsoleRebinding)\n"
     "\t\t{\n"
     "\t\t\tif (e.GetKeyCode() != Hazel::Key::Escape)\n"
     "\t\t\t\tm_ConsoleHotkey = e.GetKeyCode();\n"
     "\t\t\tm_ConsoleRebinding = false;\n"
     "\t\t\treturn true;\n"
     "\t\t}")

# 2e) OnKeyPressed: swap the old backtick toggle for the rebindable one
edit("core/HistoricalMapLayer.cpp",
     "\t\t// Backtick (`) toggles the developer console (M159). Allowed even\n"
     "\t\t// while the console's own input is focused, so the same key closes it.\n"
     "\t\tif (e.GetKeyCode() == Hazel::Key::GraveAccent &&\n"
     "\t\t    (m_ShowConsole || !ImGui::GetIO().WantCaptureKeyboard))\n"
     "\t\t{\n"
     "\t\t\tm_ShowConsole = !m_ShowConsole;\n"
     "\t\t\treturn false;\n"
     "\t\t}",
     "\t\t// Console toggle (M159) on the rebindable hotkey. Allowed even while\n"
     "\t\t// the console's own input is focused, so the same key also closes it.\n"
     "\t\tif (e.GetKeyCode() == m_ConsoleHotkey &&\n"
     "\t\t    (m_Console.IsVisible() || !ImGui::GetIO().WantCaptureKeyboard))\n"
     "\t\t{\n"
     "\t\t\tm_Console.Toggle();\n"
     "\t\t\treturn false;\n"
     "\t\t}")

# 2f) Game Menu root: add a Console entry
edit("core/HistoricalMapLayer.cpp",
     "\t\t\t\tif (ImGui::Button(T(\"Settings\"), ImVec2(-1.0f, 0.0f)))\n"
     "\t\t\t\t\tm_MenuPage = MenuPage::Settings;",
     "\t\t\t\tif (ImGui::Button(T(\"Settings\"), ImVec2(-1.0f, 0.0f)))\n"
     "\t\t\t\t\tm_MenuPage = MenuPage::Settings;\n"
     "\t\t\t\tif (ImGui::Button(T(\"Console\"), ImVec2(-1.0f, 0.0f)))\n"
     "\t\t\t\t{\n"
     "\t\t\t\t\tm_Console.SetVisible(true);\n"
     "\t\t\t\t\tm_ShowGameMenu = false;\n"
     "\t\t\t\t}")

# 2g) Settings > Display: console hotkey rebind widget
edit("core/HistoricalMapLayer.cpp",
     "\t\t\t\tImGui::Checkbox(T(\"Anchor windows\"), &m_AnchorWindows);\n"
     "\t\t\t\tImGui::TextDisabled(\"%s\", T(\"Windows dock to fixed positions on screen.\"));\n"
     "\t\t\t}",
     "\t\t\t\tImGui::Checkbox(T(\"Anchor windows\"), &m_AnchorWindows);\n"
     "\t\t\t\tImGui::TextDisabled(\"%s\", T(\"Windows dock to fixed positions on screen.\"));\n"
     "\n"
     "\t\t\t\tImGui::Separator();\n"
     "\t\t\t\tImGui::TextUnformatted(T(\"Console hotkey\"));\n"
     "\t\t\t\t{\n"
     "\t\t\t\t\tstd::string label = m_ConsoleRebinding\n"
     "\t\t\t\t\t\t? std::string(T(\"Press any key...  (Esc cancels)\"))\n"
     "\t\t\t\t\t\t: ConsoleKeyName(m_ConsoleHotkey);\n"
     "\t\t\t\t\tif (ImGui::Button(label.c_str(), ImVec2(-1.0f, 0.0f)))\n"
     "\t\t\t\t\t\tm_ConsoleRebinding = true;\n"
     "\t\t\t\t}\n"
     "\t\t\t\tImGui::TextDisabled(\"%s\", T(\"Click, then press a key to rebind the console toggle.\"));\n"
     "\t\t\t}")

# 2h) session restore: pull the saved hotkey
edit("core/HistoricalMapLayer.cpp",
     "\t\t\tm_ShowOverlays = saved.ShowOverlays;\n"
     "\t\t\tm_CameraController.SetZoomLevel(saved.CameraZoom);",
     "\t\t\tm_ShowOverlays = saved.ShowOverlays;\n"
     "\t\t\tm_ConsoleHotkey = saved.ConsoleHotkey;\n"
     "\t\t\tm_CameraController.SetZoomLevel(saved.CameraZoom);")

# 2i) session save: persist the hotkey
edit("core/HistoricalMapLayer.cpp",
     "\t\ts.DisplayMode     = m_DisplayMode;\n\t\tSaveSession(kSessionPath, s);",
     "\t\ts.DisplayMode     = m_DisplayMode;\n"
     "\t\ts.ConsoleHotkey   = m_ConsoleHotkey;\n"
     "\t\tSaveSession(kSessionPath, s);")

# ==================================================================
# 3) SessionState: new persisted field
# ==================================================================
edit("core/SessionState.h",
     "\t\tbool SearchAutoSave = false;\n\t};",
     "\t\tbool SearchAutoSave = false;\n"
     "\n"
     "\t\t// M159: console toggle key (Hazel keycode; 96 = backtick GraveAccent).\n"
     "\t\tint  ConsoleHotkey = 96;\n"
     "\t};")

edit("core/SessionState.cpp",
     "\t\tout.SearchAutoSave  = asBool(root[\"searchAutoSave\"], out.SearchAutoSave);\n\t\treturn true;",
     "\t\tout.SearchAutoSave  = asBool(root[\"searchAutoSave\"], out.SearchAutoSave);\n"
     "\t\tout.ConsoleHotkey   = asInt(root[\"consoleHotkey\"], out.ConsoleHotkey);\n"
     "\t\treturn true;")

edit("core/SessionState.cpp",
     "\t\te << YAML::Key << \"searchAutoSave\" << YAML::Value << in.SearchAutoSave;\n\t\te << YAML::EndMap;",
     "\t\te << YAML::Key << \"searchAutoSave\" << YAML::Value << in.SearchAutoSave;\n"
     "\t\te << YAML::Key << \"consoleHotkey\" << YAML::Value << in.ConsoleHotkey;\n"
     "\t\te << YAML::EndMap;")

# ==================================================================
# 4) Panel_Info.cpp: drop old console defs, add SetupConsoleCommands
# ==================================================================
SETUP = (
"\t// M159: register the console's app-specific commands. Console.h itself\n"
"\t// knows nothing about our databases - \"/data\" is injected here as a\n"
"\t// lambda that reads the live counts. Adding a command later never touches\n"
"\t// the console module or the layer's core loop.\n"
"\tvoid HistoricalMapLayer::SetupConsoleCommands()\n"
"\t{\n"
"\t\tm_Console.Register(\"/data\", \"record counts\",\n"
"\t\t\t[this](Console& c, const std::string&)\n"
"\t\t{\n"
"\t\t\tsize_t aiEv = 0, curEv = 0;\n"
"\t\t\tfor (const auto& e : m_Events.All()) { if (e.FromAi) ++aiEv; if (e.Current) ++curEv; }\n"
"\t\t\tc.Print(\"-- data counts --\");\n"
"\t\t\tc.Print(\"events        : \" + std::to_string(m_Events.All().size())\n"
"\t\t\t        + \"  (ai \" + std::to_string(aiEv) + \", current \" + std::to_string(curEv) + \")\");\n"
"\t\t\tc.Print(\"people        : \" + std::to_string(m_People.All().size()));\n"
"\t\t\tc.Print(\"cities        : \" + std::to_string(m_Cities.All().size()));\n"
"\t\t\tc.Print(\"countries     : \" + std::to_string(m_Countries.All().size()));\n"
"\t\t\tc.Print(\"civilizations : \" + std::to_string(m_Regions.All().size()));\n"
"\t\t});\n"
"\t}\n"
"\n"
"\n"
)
replace_region("core/panels/Panel_Info.cpp",
     "\t// ------------------------------------------------------------------\n"
     "\t//  In-app console (M159) - the backtick key toggles it",
     "} // namespace HistoricalMap",
     SETUP)

_flush()
print("DONE")
