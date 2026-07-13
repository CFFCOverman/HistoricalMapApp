#pragma once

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
