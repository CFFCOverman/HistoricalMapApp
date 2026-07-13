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

H="core/HistoricalMapLayer.h"; C="core/HistoricalMapLayer.cpp"

# --- header: include, MenuPage::Soundtrack, members ---
rep(H, '#include "Console.h"', '#include "Console.h"\n#include "MusicPlayer.h"')
rep(H, "\t\t\tRoot, Settings,", "\t\t\tRoot, Settings, Soundtrack,")
rep(H,
"\t\tvoid SetupConsoleCommands();",
"\t\tvoid SetupConsoleCommands();\n"
"\n"
"\t\t// Soundtrack (M43) - backend-agnostic player (see MusicPlayer.h). Same\n"
"\t\t// as before: a menu sub-page + a compact bottom-left music bar.\n"
"\t\tstd::unique_ptr<MusicPlayer> m_Music;\n"
"\t\tbool m_ShowMusicBar = true;")

# --- OnAttach: create player + scan folder ---
rep(C,
"\t\t\t\t18.0f, &cfg, kLatinPlus);\n\t\t}\n\t}",
"\t\t\t\t18.0f, &cfg, kLatinPlus);\n\t\t}\n"
"\n"
"\t\t// Soundtrack (M43): create the player and scan assets/music once.\n"
"\t\tm_Music = MusicPlayer::Create();\n"
"\t\tm_Music->ScanFolder(kMusicFolder);\n"
"\t}")

# --- OnDetach: stop playback ---
rep(C,
"\t\tif (m_IngestThread.joinable()) m_IngestThread.join();",
"\t\tif (m_IngestThread.joinable()) m_IngestThread.join();\n"
"\t\tif (m_Music) m_Music->Stop();   // M43: stop MCI playback on shutdown")

# --- OnUpdate: poll for end-of-track ---
rep(C,
"\t\tPumpIngest();            // M161: merge the async-parsed ingest layer",
"\t\tPumpIngest();            // M161: merge the async-parsed ingest layer\n"
"\t\tif (m_Music) m_Music->Update();   // M43: auto-advance at end of track")

# --- Game Menu root: Soundtrack button ---
rep(C,
"\t\t\t\tif (ImGui::Button(T(\"Settings\"), ImVec2(-1.0f, 0.0f)))\n"
"\t\t\t\t\tm_MenuPage = MenuPage::Settings;",
"\t\t\t\tif (ImGui::Button(T(\"Settings\"), ImVec2(-1.0f, 0.0f)))\n"
"\t\t\t\t\tm_MenuPage = MenuPage::Settings;\n"
"\t\t\t\tif (ImGui::Button(T(\"Soundtrack\"), ImVec2(-1.0f, 0.0f)))\n"
"\t\t\t\t\tm_MenuPage = MenuPage::Soundtrack;")

# --- Game Menu: Soundtrack sub-page (inserted before the menu's ImGui::End) ---
SOUND_PAGE = (
"\t\t\telse if (m_MenuPage == MenuPage::Soundtrack)\n"
"\t\t\t{\n"
"\t\t\t\tif (ImGui::Button(T(\"<- Back\"), ImVec2(-1.0f, 0.0f)))\n"
"\t\t\t\t\tm_MenuPage = MenuPage::Root;\n"
"\t\t\t\tImGui::Separator();\n"
"\t\t\t\tImGui::TextDisabled(\"%s\", T(\"Soundtrack\"));\n"
"\t\t\t\tif (m_Music)\n"
"\t\t\t\t{\n"
"\t\t\t\t\tconst auto& tracks = m_Music->Tracks();\n"
"\t\t\t\t\tif (tracks.empty())\n"
"\t\t\t\t\t{\n"
"\t\t\t\t\t\tImGui::TextDisabled(\"%s\", T(\"Put .mp3 / .wav files into assets/music\"));\n"
"\t\t\t\t\t\tif (ImGui::SmallButton(T(\"Rescan\")))\n"
"\t\t\t\t\t\t\tm_Music->ScanFolder(kMusicFolder);\n"
"\t\t\t\t\t}\n"
"\t\t\t\t\telse\n"
"\t\t\t\t\t{\n"
"\t\t\t\t\t\tconst int cur = m_Music->CurrentTrack();\n"
"\t\t\t\t\t\tif (cur >= 0)\n"
"\t\t\t\t\t\t\tImGui::TextWrapped(\"%s %s\", m_Music->IsPlaying() ? \">\" : \"||\",\n"
"\t\t\t\t\t\t\t\ttracks[cur].Name.c_str());\n"
"\t\t\t\t\t\telse\n"
"\t\t\t\t\t\t\tImGui::TextDisabled(\"%s\", T(\"(nothing playing)\"));\n"
"\n"
"\t\t\t\t\t\tif (ImGui::SmallButton(\"|<##mus\")) m_Music->Prev();\n"
"\t\t\t\t\t\tImGui::SameLine();\n"
"\t\t\t\t\t\tif (ImGui::SmallButton(m_Music->IsPlaying() ? T(\"Pause##mus\") : T(\"Play##mus\")))\n"
"\t\t\t\t\t\t\tm_Music->TogglePause();\n"
"\t\t\t\t\t\tImGui::SameLine();\n"
"\t\t\t\t\t\tif (ImGui::SmallButton(\">|##mus\")) m_Music->Next();\n"
"\t\t\t\t\t\tImGui::SameLine();\n"
"\t\t\t\t\t\tif (ImGui::SmallButton(T(\"Stop##mus\"))) m_Music->Stop();\n"
"\n"
"\t\t\t\t\t\tfloat vol = m_Music->GetVolume();\n"
"\t\t\t\t\t\tImGui::PushItemWidth(-1.0f);\n"
"\t\t\t\t\t\tif (ImGui::SliderFloat(\"##vol\", &vol, 0.0f, 1.0f, \"%.2f\"))\n"
"\t\t\t\t\t\t\tm_Music->SetVolume(vol);\n"
"\t\t\t\t\t\tImGui::PopItemWidth();\n"
"\n"
"\t\t\t\t\t\tbool autoNext = m_Music->GetAutoNext();\n"
"\t\t\t\t\t\tif (ImGui::Checkbox(T(\"Auto-next\"), &autoNext))\n"
"\t\t\t\t\t\t\tm_Music->SetAutoNext(autoNext);\n"
"\n"
"\t\t\t\t\t\tif (tracks.size() > 1 &&\n"
"\t\t\t\t\t\t    ImGui::BeginChild(\"##tracklist\", ImVec2(0.0f, 90.0f), true))\n"
"\t\t\t\t\t\t{\n"
"\t\t\t\t\t\t\tfor (int i = 0; i < (int)tracks.size(); ++i)\n"
"\t\t\t\t\t\t\t{\n"
"\t\t\t\t\t\t\t\tchar lbl[192];\n"
"\t\t\t\t\t\t\t\tstd::snprintf(lbl, sizeof(lbl), \"%s##trk%d\", tracks[i].Name.c_str(), i);\n"
"\t\t\t\t\t\t\t\tif (ImGui::Selectable(lbl, i == cur))\n"
"\t\t\t\t\t\t\t\t\tm_Music->Play(i);\n"
"\t\t\t\t\t\t\t}\n"
"\t\t\t\t\t\t\tImGui::EndChild();\n"
"\t\t\t\t\t\t}\n"
"\t\t\t\t\t\telse if (tracks.size() > 1)\n"
"\t\t\t\t\t\t\tImGui::EndChild();\n"
"\t\t\t\t\t}\n"
"\t\t\t\t\tImGui::Checkbox(T(\"Show music bar\"), &m_ShowMusicBar);\n"
"\t\t\t\t}\n"
"\t\t\t}\n"
)
rep(C,
"\t\t\t\t\tImGui::TextDisabled(\"%s\", T(\"Set an API key first.\"));\n"
"\t\t\t}\n"
"\n"
"\t\t\tImGui::End();",
"\t\t\t\t\tImGui::TextDisabled(\"%s\", T(\"Set an API key first.\"));\n"
"\t\t\t}\n"
+ SOUND_PAGE +
"\n"
"\t\t\tImGui::End();")

# --- floating music bar (after the study toolbar, before credits) ---
MUSIC_BAR = (
"\n"
"\t\t// ============================================================\n"
"\t\t//  Music bar (M46/M60) - compact player, bottom-left corner.\n"
"\t\t// ============================================================\n"
"\t\tif (m_ShowMusicBar && m_Music && !m_Music->Tracks().empty())\n"
"\t\t{\n"
"\t\t\tconst ImGuiViewport* vp = ImGui::GetMainViewport();\n"
"\t\t\tImGui::SetNextWindowPos(\n"
"\t\t\t\tImVec2(vp->Pos.x + 12.0f, vp->Pos.y + vp->Size.y - 12.0f),\n"
"\t\t\t\tImGuiCond_Always, ImVec2(0.0f, 1.0f));\n"
"\t\t\tImGui::SetNextWindowBgAlpha(0.55f);\n"
"\t\t\tconst ImGuiWindowFlags flags =\n"
"\t\t\t\tImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |\n"
"\t\t\t\tImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |\n"
"\t\t\t\tImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize;\n"
"\t\t\tif (ImGui::Begin(\"##musicbar\", nullptr, flags))\n"
"\t\t\t{\n"
"\t\t\t\tconst auto& tracks = m_Music->Tracks();\n"
"\t\t\t\tconst int cur = m_Music->CurrentTrack();\n"
"\t\t\t\tif (ImGui::SmallButton(\"|<##mb\")) m_Music->Prev();\n"
"\t\t\t\tImGui::SameLine();\n"
"\t\t\t\tif (ImGui::SmallButton(m_Music->IsPlaying() ? \"||##mb\" : \">##mb\"))\n"
"\t\t\t\t\tm_Music->TogglePause();\n"
"\t\t\t\tImGui::SameLine();\n"
"\t\t\t\tif (ImGui::SmallButton(\">|##mb\")) m_Music->Next();\n"
"\t\t\t\tImGui::SameLine();\n"
"\t\t\t\tImGui::TextDisabled(\"%s\",\n"
"\t\t\t\t\tcur >= 0 ? tracks[cur].Name.c_str() : T(\"(nothing playing)\"));\n"
"\t\t\t\tImGui::SameLine();\n"
"\t\t\t\tfloat vol = m_Music->GetVolume();\n"
"\t\t\t\tImGui::PushItemWidth(90.0f);\n"
"\t\t\t\tif (ImGui::SliderFloat(\"##mbvol\", &vol, 0.0f, 1.0f, \"\"))\n"
"\t\t\t\t\tm_Music->SetVolume(vol);\n"
"\t\t\t\tImGui::PopItemWidth();\n"
"\t\t\t}\n"
"\t\t\tImGui::End();\n"
"\t\t}\n"
)
rep(C,
"\t\t\t\tif (ImGui::Button(T(\"Notes\")))\n"
"\t\t\t\t\tm_ShowNotes = !m_ShowNotes;\n"
"\t\t\t}\n"
"\t\t\tImGui::End();\n"
"\t\t}",
"\t\t\t\tif (ImGui::Button(T(\"Notes\")))\n"
"\t\t\t\t\tm_ShowNotes = !m_ShowNotes;\n"
"\t\t\t}\n"
"\t\t\tImGui::End();\n"
"\t\t}\n"
+ MUSIC_BAR)

# --- ESC walk-back: Soundtrack -> Root (same as Settings) ---
rep(C,
"\t\t\t\t\tcase MenuPage::Settings:\n"
"\t\t\t\t\t\tm_MenuPage = MenuPage::Root;        // category → root",
"\t\t\t\t\tcase MenuPage::Settings:\n"
"\t\t\t\t\tcase MenuPage::Soundtrack:\n"
"\t\t\t\t\t\tm_MenuPage = MenuPage::Root;        // category → root")

for rel,c in BUF.items():
    io.open(os.path.join(root,rel),"w",encoding="utf-8",newline="").write(c); print("WROTE",rel)
print("DONE")
