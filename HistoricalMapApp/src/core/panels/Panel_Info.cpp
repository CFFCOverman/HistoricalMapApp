// Panel_Info.cpp — 从 HistoricalMapLayer.cpp 搬出的信息卡渲染(解耦 阶段一)。
// 仍是 HistoricalMapLayer:: 的方法,只是分到独立 TU;premake 的 src/**.cpp 自动收录。
// 依赖的 UiBeginDisabled/UiEndDisabled 已抽到 UiHelpers.h(共享)。

#include "HistoricalMapLayer.h"
#include "UiHelpers.h"
#include "OpenUrl.h"

#include <imgui.h>
#include <imgui_internal.h>   // PushItemFlag — see UiBeginDisabled below
#include <glm/gtc/matrix_transform.hpp>

#include <Hazel/Renderer/Renderer2D.h>
#include <Hazel/Renderer/RenderCommand.h>
#include <Hazel/Core/Input.h>
#include <Hazel/Core/Application.h>
#include <Hazel/Events/MouseEvent.h>
#include <Hazel/Events/ApplicationEvent.h>
#include <Hazel/Events/KeyEvent.h>

#include <filesystem>
#include <fstream>
#include <cstring>
#include <cctype>
#include <cmath>
#include <algorithm>
#include <unordered_set>

#include "RegionLoader.h"
#include "EventLoader.h"
#include "CityLoader.h"
#include "CountryLoader.h"
#include "AdminLoader.h"
#include "PersonLoader.h"
#include "StubWikipediaClient.h"
#include "HttpsWikipediaClient.h"
#include "YearFormat.h"
#include "SessionState.h"
#include "Localization.h"
#include "DataLocalization.h"
#include "LoadingScreen.h"
#include "CurrentEvents.h"
#include "Http.h"
#include "Triangulate.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>


namespace HistoricalMap {

	// M115: the event card inside the Information window — shown when the
	// event is the highest available abstraction for the current selection.
	// The dedicated Event window stays; this keeps Information in sync.
	void HistoricalMapLayer::DrawEventInfoCard(const HistoricalEvent& ev)
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.00f, 0.80f, 0.40f, 1.0f));
		ImGui::TextWrapped("%s", LD(ev.Name).c_str());
		ImGui::PopStyleColor();
		ImGui::TextDisabled("%s", FormatYear(ev.Year).c_str());
		if (!ev.Kind.empty() && ev.Kind != "event")
		{
			ImGui::SameLine();
			ImGui::TextColored(ImVec4(0.55f, 0.62f, 0.42f, 1.0f), "[%s]", ev.Kind.c_str());
		}
		if (ev.Current)
			ImGui::TextColored(ImVec4(0.90f, 0.32f, 0.28f, 1.0f), "%s", T("current affairs"));
		if (!ev.CivName.empty())
		{
			ImGui::TextDisabled(T("Civilization: %s"), LD(ev.CivName).c_str());
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Open civilization##einf")))
			{
				for (const auto& c : m_Regions.All())
					if (c.Name == ev.CivName) { NavigateTo(c, ev.Year); break; }
			}
		}
		if (ev.FromAi)
			ImGui::TextColored(ImVec4(0.72f, 0.55f, 0.30f, 1.0f), "%s",
				T("AI-generated - verify before citing."));

		// Show the short stored description ONLY while the full Wikipedia
		// article isn't loaded — otherwise the article (a superset) would
		// repeat the same opening sentences right below it.
		{
			auto __w = m_WikiBody.find(WikiKey(ev.Name));
			const bool wikiReady = (__w != m_WikiBody.end() && !__w->second.empty());
			if (!wikiReady && !ev.Description.empty())
			{
				ImGui::Separator();
				DrawLinkedText(LD(ev.Description), "einfdesc");
			}
		}
		DrawWikiBody(ev.Name);

		// People mentioned — one click to their card (M115: and the People tab
		// mirrors this list while the event stays selected).
		{
			const auto mentioned = PersonsMentionedIn(ev.Name + " " + ev.Description);
			if (!mentioned.empty())
			{
				ImGui::Spacing();
				ImGui::TextDisabled(T("People:"));
				for (size_t i = 0; i < mentioned.size(); ++i)
				{
					const HistoricalPerson* pr = mentioned[i];
					ImGui::SameLine();
					const std::string chip = pr->Name + "##einfp" + std::to_string(i);
					if (ImGui::SmallButton(chip.c_str()))
					{
						PushNav();   // M117
						m_SelectedPersonName = pr->Name;
						m_AnalysisSelected   = false;
					}
				}
			}
		}

		ImGui::Separator();
		if (ImGui::SmallButton(T("Read here##einf")))  OpenReader(ev.Name);
		ImGui::SameLine();
		if (ImGui::SmallButton(T("AI deep answer##einf"))) RunDeepAnswer(ev.Name);
		ImGui::SameLine();
		if (ImGui::SmallButton(T("Concept lens##einf"))) RunConceptLens(ev.Name);

		// M118: external links + comparison basket - the rest of what the old
		// standalone Event window offered.
		if (ImGui::SmallButton(T("Open Wikipedia##einf")))
			OpenUrl(WikipediaSearchUrl(ev.Name));
		ImGui::SameLine();
		if (ImGui::SmallButton(T("Open in Google Maps##einf")))
			OpenUrl(GoogleMapsUrl(ev.Location.Latitude, ev.Location.Longitude));
		ImGui::SameLine();
		if (ImGui::SmallButton(T("Street View##einf")))
			OpenUrl(StreetViewUrl(ev.Location.Latitude, ev.Location.Longitude));

		DrawProvenance(ev.Prov, IngestFile::Events, ev.Name, "einf");
		DrawDeepAnswerInline(ev.Name);


	}

	// M114: the person card inside the Information window. Compact — the
	// Biography window still carries the full life story; this keeps the
	// Information surface in sync with what the user just clicked.
	void HistoricalMapLayer::DrawPersonInfo(const HistoricalPerson& p)
	{
		const bool isOrg = (p.Kind == PersonKind::Organization);   // M143
		ImGui::PushStyleColor(ImGuiCol_Text,
			isOrg ? ImVec4(1.00f, 0.80f, 0.45f, 1.0f)
			      : ImVec4(0.85f, 0.65f, 1.00f, 1.0f));
		ImGui::TextWrapped("%s", p.Name.c_str());
		ImGui::PopStyleColor();
		if (isOrg)
			ImGui::TextDisabled("%s", T("organization"));
		if (!p.AlternateName.empty())
			ImGui::TextDisabled("%s", p.AlternateName.c_str());
		ImGui::TextDisabled(isOrg ? T("founded %s -- %s") : "%s -- %s",
			FormatYear(p.BirthYear).c_str(),
			FormatYear(p.DeathYear).c_str());

		// The abstraction ladder still applies: the person's civilization is
		// one click away, exactly like the civ→country→city chain elsewhere.
		if (!p.CivName.empty())
		{
			ImGui::TextDisabled(T("Affiliated: %s"), LD(p.CivName).c_str());
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Open civilization##pinf")))
			{
				for (const auto& c : m_Regions.All())
					if (c.Name == p.CivName) { NavigateTo(c, m_Year); break; }
			}
		}
		if (p.FromAi)
			ImGui::TextColored(ImVec4(0.72f, 0.55f, 0.30f, 1.0f), "%s",
				T("AI-generated - verify before citing."));

		{
			auto __w = m_WikiBody.find(WikiKey(p.Name));
			const bool wikiReady = (__w != m_WikiBody.end() && !__w->second.empty());
			if (!wikiReady && !p.Description.empty())
			{
				ImGui::Separator();
				DrawLinkedText(p.Description, "pinfodesc");
			}
		}
		DrawWikiBody(p.Name);   // full Wikipedia bio, collapsed by default

		// How many events relate to this person — the Events tab lists them.
		{
			int related = 0;
			for (const auto& e : m_Events.All())
			{
				const bool named = e.Name.find(p.Name) != std::string::npos ||
				                   e.Description.find(p.Name) != std::string::npos;
				const bool lived = e.Year >= p.BirthYear && e.Year <= p.DeathYear &&
				                   !p.CivName.empty() && e.CivName == p.CivName;
				if (named || lived) ++related;
			}
			ImGui::Separator();
			ImGui::TextDisabled(T("Related events: %d - listed in the Events tab"), related);
		}

		ImGui::Separator();
		if (ImGui::SmallButton(T("Read here##pinf")))  OpenReader(p.Name);
		ImGui::SameLine();
		if (ImGui::SmallButton(T("AI deep answer##pinf"))) RunDeepAnswer(p.Name);
		ImGui::SameLine();
		if (ImGui::SmallButton(T("Concept lens##pinf"))) RunConceptLens(p.Name);
		ImGui::SameLine();
		if (ImGui::SmallButton(T("Open Wikipedia##pinf")))
			OpenUrl(WikipediaSearchUrl(p.Name));
		// M160: birthplace-based map links, matching the civ/country cards. Only
		// when the person carries a real birthplace (not the 0,0 default).
		if (p.BirthPlace.Latitude != 0.0f || p.BirthPlace.Longitude != 0.0f)
		{
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Open in Google Maps##pinf")))
				OpenUrl(GoogleMapsUrl(p.BirthPlace.Latitude, p.BirthPlace.Longitude));
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Street View##pinf")))
				OpenUrl(StreetViewUrl(p.BirthPlace.Latitude, p.BirthPlace.Longitude));
		}

		// M102/M105: ingested people are editable here too.
		DrawProvenance(p.Prov, IngestFile::Persons, p.Name, "pinf");
		DrawDeepAnswerInline(p.Name);
	}


	void HistoricalMapLayer::DrawLinkedText(const std::string& text, const char* id)
	{
		// Lay the text out word by word so each word is its own ImGui item.
		// Hover underlines; PRESS on a word and RELEASE on the same word to
		// search it; press-DRAG across several words to select a phrase
		// (highlighted live) and search the whole phrase on release.
		ImGui::PushID(id);
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 3.0f));

		// Stale-drag guard: the owning widget may have been closed while the
		// button was down; if the mouse is already up and no release event is
		// pending this frame, drop the in-progress drag (keep selections).
		if (m_LinkSelDragging && m_LinkSelId == id &&
		    !ImGui::IsMouseDown(0) && !ImGui::IsMouseReleased(0))
		{
			m_LinkSelDragging = false;
			m_LinkSelId.clear();
		}

		const bool mine = (m_LinkSelDragging || m_LinkSelHasSelection) &&
		                  m_LinkSelId == id;
		const int selLo = mine ? std::min(m_LinkSelAnchor, m_LinkSelEnd) : -1;
		const int selHi = mine ? std::max(m_LinkSelAnchor, m_LinkSelEnd) : -1;

		const float rightEdge = ImGui::GetWindowContentRegionMax().x;
		const size_t n = text.size();
		size_t i = 0;
		int wordIdx = 0;
		bool lineStart = true;

		// Words collected this frame while a drag is active, so the phrase
		// can be joined on release. NOTE: never call OpenReader mid-loop —
		// `text` may alias state OpenReader replaces (the Reader's own body).
		std::vector<std::string> dragWords;
		bool pendingConfirm = false;   // left-click on the active selection
		bool pendingMenu    = false;   // right-click → context menu
		std::string pendingWord;       // plain single-word click → search
		int  pendingClickWord = -1;    // word index of that click (M107)

		// M107: entity highlighting. Active only in the Reader body, and only
		// when an annotation index exists. Recognized entity phrases render in
		// their kind's colour; a click on one navigates to the entity instead
		// of searching the word.
		const bool entityMode = (std::strcmp(id, "rdbody") == 0) &&
		                        !m_ReaderEntityIndex.empty();
		int entLeft = 0;    // tokens remaining in the active entity span
		int entIdx  = -1;   // which entity that span belongs to
		std::unordered_map<int, int> entityWords;   // word index → entity index

		auto normTok = [](std::string w)
		{
			while (!w.empty() && (unsigned char)w.front() < 0x80 &&
			       std::ispunct((unsigned char)w.front()))
				w.erase(w.begin());
			while (!w.empty() && (unsigned char)w.back() < 0x80 &&
			       std::ispunct((unsigned char)w.back()))
				w.pop_back();
			for (char& ch : w)
				if ((unsigned char)ch < 0x80) ch = (char)std::tolower((unsigned char)ch);
			return w;
		};
		// Peek the next token after `pos` without rendering — same tokenizer
		// as the main loop. Returns the position AFTER the token, npos at end.
		auto peekTok = [&](size_t pos, std::string& outNorm) -> size_t
		{
			while (pos < text.size() && std::isspace((unsigned char)text[pos])) ++pos;
			if (pos >= text.size()) return std::string::npos;
			size_t q = pos;
			if ((unsigned char)text[pos] < 0x80)
			{
				while (q < text.size() && (unsigned char)text[q] < 0x80 &&
				       !std::isspace((unsigned char)text[q])) ++q;
			}
			else
			{
				const unsigned char c0 = (unsigned char)text[pos];
				const size_t len = (c0 >= 0xF0) ? 4 : (c0 >= 0xE0) ? 3 : 2;
				q = std::min(text.size(), pos + len);
			}
			outNorm = normTok(text.substr(pos, q - pos));
			return q;
		};
		auto entityColor = [](HitKind k) -> ImVec4
		{
			switch (k)
			{
				case HitKind::Person:  return ImVec4(0.85f, 0.65f, 1.00f, 1.0f);   // purple
				case HitKind::Country:
				case HitKind::Region:  return ImVec4(0.35f, 0.90f, 0.80f, 1.0f);   // teal
				case HitKind::Event:   return ImVec4(1.00f, 0.80f, 0.40f, 1.0f);   // gold
				case HitKind::Policy:  return ImVec4(0.95f, 0.60f, 0.30f, 1.0f);   // orange
				case HitKind::City:    return ImVec4(0.45f, 0.85f, 0.95f, 1.0f);   // cyan
				default:               return ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
			}
		};

		while (i < n)
		{
			const char c = text[i];
			if (c == '\n')
			{
				ImGui::NewLine();
				lineStart = true;
				++i;
				continue;
			}
			if (std::isspace((unsigned char)c)) { ++i; continue; }

			// Tokenize: an ASCII word runs to the next whitespace or the
			// start of a multi-byte sequence; a CJK character is ONE token,
			// so Chinese wraps at any character and selects char-by-char
			// (Chinese text has no spaces to split on).
			size_t j = i;
			if ((unsigned char)text[i] < 0x80)
			{
				while (j < n && (unsigned char)text[j] < 0x80 &&
				       !std::isspace((unsigned char)text[j])) ++j;
			}
			else
			{
				const unsigned char c0 = (unsigned char)text[i];
				const size_t len = (c0 >= 0xF0) ? 4 : (c0 >= 0xE0) ? 3 : 2;
				j = std::min(n, i + len);
			}
			const std::string word = text.substr(i, j - i);
			i = j;
			// Was there a real space after this token in the source text?
			const bool srcSpaceAfter =
				(i < n) && text[i] != '\n' && std::isspace((unsigned char)text[i]);

			// M107: does an entity phrase start at this word? Greedy: the
			// longest candidate wins ("United States trade war" over
			// "United States"). Lookahead peeks the source text; it never
			// renders, so layout is unaffected.
			if (entityMode && entLeft == 0)
			{
				const std::string norm = normTok(word);
				auto cand = m_ReaderEntityIndex.find(norm);
				if (cand != m_ReaderEntityIndex.end())
				{
					for (int ci : cand->second)
					{
						const auto& toks = m_ReaderEntities[ci].Tokens;
						bool ok = true;
						size_t pos = i;   // i already sits after the current token
						std::string nx;
						for (size_t t = 1; t < toks.size() && ok; ++t)
						{
							pos = peekTok(pos, nx);
							if (pos == std::string::npos || nx != toks[t]) ok = false;
						}
						if (ok)
						{
							entLeft = (int)toks.size();
							entIdx  = ci;
							break;
						}
					}
				}
			}
			const bool inEntity = entityMode && entLeft > 0 && entIdx >= 0;

			const float w = ImGui::CalcTextSize(word.c_str()).x;
			if (!lineStart && ImGui::GetCursorPosX() + w > rightEdge)
				ImGui::NewLine();

			if (inEntity)
				ImGui::PushStyleColor(ImGuiCol_Text,
					entityColor(m_ReaderEntities[entIdx].Hit.Kind));
			ImGui::TextUnformatted(word.c_str());
			if (inEntity)
			{
				ImGui::PopStyleColor();
				entityWords[wordIdx] = entIdx;
				--entLeft;
			}

			// Selection highlight (uses last frame's range for words already
			// drawn — one frame of lag, visually fine).
			if (mine && wordIdx >= selLo && wordIdx <= selHi)
			{
				const ImVec2 mn = ImGui::GetItemRectMin();
				const ImVec2 mx = ImGui::GetItemRectMax();
				ImGui::GetWindowDrawList()->AddRectFilled(
					mn, mx, IM_COL32(50, 170, 255, 70), 2.0f);
			}
			if (m_LinkSelDragging && m_LinkSelId == id)
				dragWords.push_back(word);

			// Rect-based hover: unlike IsItemHovered(), this keeps working
			// while the mouse button is held mid-drag, which is exactly when
			// we need to extend the selection.
			{
				const ImVec2 mn = ImGui::GetItemRectMin();
				const ImVec2 mx = ImGui::GetItemRectMax();
				const bool overWord =
					ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
					ImGui::IsMouseHoveringRect(mn, mx);
				if (overWord)
				{
					ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
					ImGui::GetWindowDrawList()->AddLine(
						ImVec2(mn.x, mx.y), ImVec2(mx.x, mx.y),
						IM_COL32(120, 180, 255, 220), 1.0f);

					const bool inSelection = m_LinkSelHasSelection &&
						m_LinkSelId == id && wordIdx >= selLo && wordIdx <= selHi;

					if (ImGui::IsMouseClicked(0))
					{
						if (inSelection)
						{
							// Left-click ON the highlighted phrase = confirm.
							pendingConfirm = true;
						}
						else
						{
							// Start a (potential) new selection at this word.
							m_LinkSelHasSelection = false;
							m_LinkSelDragging = true;
							m_LinkSelId     = id;
							m_LinkSelAnchor = wordIdx;
							m_LinkSelEnd    = wordIdx;
						}
					}
					else if (m_LinkSelDragging && m_LinkSelId == id && ImGui::IsMouseDown(0))
					{
						// Extend the selection while dragging.
						m_LinkSelEnd = wordIdx;
					}
					else if (ImGui::IsMouseClicked(1))
					{
						// Right-click: select this word if nothing is
						// selected here, then open the context menu.
						if (!inSelection)
						{
							std::string w = word;
							while (!w.empty() && std::ispunct((unsigned char)w.front()))
								w.erase(w.begin());
							while (!w.empty() && std::ispunct((unsigned char)w.back()))
								w.pop_back();
							m_LinkSelHasSelection = true;
							m_LinkSelDragging = false;
							m_LinkSelId     = id;
							m_LinkSelAnchor = m_LinkSelEnd = wordIdx;
							m_LinkSelPhrase = w;
						}
						pendingMenu = true;
					}
				}
			}

			// Spacing follows the source: a real space renders as a word gap;
			// adjacent CJK characters sit flush (0.5px) so 中文 reads normally.
			ImGui::SameLine(0.0f, srcSpaceAfter ? 4.0f : 0.5f);
			lineStart = false;
			++wordIdx;
		}
		if (!lineStart) ImGui::NewLine();

		// Drag release: a plain click on one word searches immediately; a
		// multi-word drag keeps the selection highlighted, waiting for a
		// confirming left-click or the right-click menu.
		if (m_LinkSelDragging && m_LinkSelId == id && ImGui::IsMouseReleased(0))
		{
			const int lo = std::min(m_LinkSelAnchor, m_LinkSelEnd);
			const int hi = std::max(m_LinkSelAnchor, m_LinkSelEnd);
			std::string phrase;
			for (int k = lo; k <= hi && k < (int)dragWords.size(); ++k)
			{
				// Space only between two ASCII tokens — CJK characters join
				// directly, so selecting 秦+始+皇 searches "秦始皇".
				if (!phrase.empty() && !dragWords[k].empty() &&
				    (unsigned char)phrase.back() < 0x80 &&
				    (unsigned char)dragWords[k].front() < 0x80)
					phrase += ' ';
				phrase += dragWords[k];
			}
			// Strip punctuation from the phrase ends so "(秦始皇)," queries cleanly.
			while (!phrase.empty() && std::ispunct((unsigned char)phrase.front()))
				phrase.erase(phrase.begin());
			while (!phrase.empty() && std::ispunct((unsigned char)phrase.back()))
				phrase.pop_back();
			// Full-width CJK punctuation too (，。！？（）《》…).
			{
				static const char* kCjkPunct[] = {
					"\xEF\xBC\x8C", "\xE3\x80\x82", "\xE3\x80\x81", "\xEF\xBC\x9B",
					"\xEF\xBC\x9A", "\xEF\xBC\x81", "\xEF\xBC\x9F", "\xEF\xBC\x88",
					"\xEF\xBC\x89", "\xE3\x80\x8A", "\xE3\x80\x8B", "\xE2\x80\x9C",
					"\xE2\x80\x9D", "\xE3\x80\x8C", "\xE3\x80\x8D",
				};
				bool again = true;
				while (again && !phrase.empty())
				{
					again = false;
					for (const char* p : kCjkPunct)
					{
						const size_t l = std::strlen(p);
						if (phrase.size() >= l && phrase.compare(0, l, p) == 0)
						{ phrase.erase(0, l); again = true; }
						if (phrase.size() >= l &&
						    phrase.compare(phrase.size() - l, l, p) == 0)
						{ phrase.resize(phrase.size() - l); again = true; }
					}
				}
			}

			m_LinkSelDragging = false;
			if (lo == hi)
			{
				m_LinkSelId.clear();
				m_LinkSelAnchor = m_LinkSelEnd = -1;
				if (!phrase.empty())
				{
					pendingWord      = phrase;
					pendingClickWord = lo;   // M107: entity click check below
				}
			}
			else if (!phrase.empty())
			{
				m_LinkSelHasSelection = true;   // stays highlighted
				m_LinkSelPhrase = phrase;
			}
		}

		// Context menu — scoped to this widget's ID stack.
		if (pendingMenu)
			ImGui::OpenPopup("##linkmenu");
		if (ImGui::BeginPopup("##linkmenu"))
		{
			const std::string preview = m_LinkSelPhrase.size() > 42
				? m_LinkSelPhrase.substr(0, 42) + "..." : m_LinkSelPhrase;
			ImGui::TextDisabled("%s", preview.c_str());
			ImGui::Separator();
			bool done = false;
			if (ImGui::Selectable(T("Search")))
			{
				pendingConfirm = true;
				done = true;
			}
			if (ImGui::Selectable(T("Add to notes")))
			{
				AddNoteFromSelection(m_LinkSelPhrase);
				done = true;
			}
			if (done && !pendingConfirm)
			{
				m_LinkSelHasSelection = false;
				m_LinkSelId.clear();
				m_LinkSelAnchor = m_LinkSelEnd = -1;
			}
			ImGui::EndPopup();
		}

		ImGui::PopStyleVar();
		ImGui::PopID();

		// Deferred dispatch — nothing below reads `text`.
		// M107: a plain click on a recognized entity phrase navigates to that
		// entity (globe + info window) instead of searching the word.
		int entityNav = -1;
		if (pendingClickWord >= 0)
		{
			auto it = entityWords.find(pendingClickWord);
			if (it != entityWords.end()) entityNav = it->second;
		}

		std::string toSearch;
		if (pendingConfirm)
		{
			toSearch = m_LinkSelPhrase;
			m_LinkSelHasSelection = false;
			m_LinkSelId.clear();
			m_LinkSelAnchor = m_LinkSelEnd = -1;
			entityNav = -1;   // an explicit phrase confirm always searches
		}
		if (entityNav >= 0 && entityNav < (int)m_ReaderEntities.size())
			NavigateToHit(m_ReaderEntities[entityNav].Hit);
		else
		{
			if (!pendingWord.empty())
				toSearch = pendingWord;
			if (!toSearch.empty())
				OpenReader(toSearch);
		}
	}

	void HistoricalMapLayer::DrawLoadingOverlay()
	{
		if (!m_ShowLoading) return;

		ImGuiIO& io = ImGui::GetIO();
		m_LoadingTime += io.DeltaTime;

		// The splash covers the synchronous asset/data load (LazyInit). Hold just
		// under full until that finishes, then complete and fade. The background
		// world-data bootstrap keeps its own top-left progress overlay after the
		// splash is gone, so we don't block the app for the whole download.
		const float target = m_Initialized ? 1.0f : 0.85f;
		const float paced  = std::min(target, m_LoadingTime / 1.6f);
		m_LoadingProgress  = std::min(1.0f, std::max(m_LoadingProgress, paced));

		if (m_Initialized && m_LoadingProgress >= 0.999f && m_LoadingTime > 1.2f)
		{
			m_LoadingFade -= io.DeltaTime / 0.6f;
			if (m_LoadingFade <= 0.0f) { m_ShowLoading = false; return; }
		}

		DrawLoadingScreen(m_LoadingTime, m_LoadingProgress, m_LoadingFade,
			"CHRONICLE", "Charting the world as it was");
	}

	// Present-day country facts, grouped by category. Shown in the selection
	// panel when the selected polity's name matches a modern country (M85).
	void HistoricalMapLayer::DrawCountryFacts(const Country& c)
	{
		if (!ImGui::CollapsingHeader(T("Country facts (present day)"),
			ImGuiTreeNodeFlags_DefaultOpen))
			return;

		// Group digits with thousands separators, e.g. 1410000000 -> 1,410,000,000.
		auto human = [](long long n) {
			std::string s = std::to_string(n), out;
			int cnt = 0;
			for (int i = (int)s.size() - 1; i >= 0; --i) {
				out.push_back(s[i]);
				if (++cnt % 3 == 0 && i > 0) out.push_back(',');
			}
			std::reverse(out.begin(), out.end());
			return out;
		};

		ImGui::TextDisabled("%s", T("Geography"));
		if (!c.Capital.empty()) ImGui::BulletText(T("Capital: %s"), LD(c.Capital).c_str());
		if (!c.Region.empty())  ImGui::BulletText(T("Region: %s"),  LD(c.Region).c_str());
		if (c.AreaKm2 > 0)      ImGui::BulletText(T("Area: %s km^2"), human(c.AreaKm2).c_str());

		ImGui::TextDisabled("%s", T("People"));
		if (c.Population > 0)   ImGui::BulletText(T("Population: %s"), human(c.Population).c_str());
		if (!c.Languages.empty()) {
			std::string langs;
			for (size_t i = 0; i < c.Languages.size(); ++i) {
				if (i) langs += ", ";
				langs += LD(c.Languages[i]);
			}
			ImGui::BulletText(T("Languages: %s"), langs.c_str());
		}

		ImGui::TextDisabled("%s", T("Politics & economy"));
		if (!c.Government.empty()) ImGui::BulletText(T("Government: %s"), LD(c.Government).c_str());
		if (!c.Currency.empty())   ImGui::BulletText(T("Currency: %s"),   LD(c.Currency).c_str());

		// --- Recent / ongoing events (M89): current-affairs items from the
		//     Wikipedia Current Events pipeline that are near this country or
		//     mention it by name. This is the "what's happening now" layer that
		//     complements the historical events.
		{
			std::string q = c.Name;
			for (char& ch : q) ch = (char)std::tolower((unsigned char)ch);
			auto mentions = [&](const std::string& s){
				std::string l = s;
				for (char& ch : l) ch = (char)std::tolower((unsigned char)ch);
				return l.find(q) != std::string::npos;
			};

			std::vector<const HistoricalEvent*> hits;
			bool anyCurrent = false;
			for (const auto& e : m_Events.All())
			{
				if (!e.Current) continue;
				anyCurrent = true;
				const float dLat = e.Location.Latitude  - c.Location.Latitude;
				const float dLon = e.Location.Longitude - c.Location.Longitude;
				const bool isNear = (dLat * dLat + dLon * dLon) < (24.0f * 24.0f);
				if (isNear || mentions(e.Name) || mentions(e.Description))
					hits.push_back(&e);
				if (hits.size() >= 8) break;
			}

			ImGui::Spacing();
			ImGui::TextDisabled("%s", T("Recent events"));
			if (!hits.empty())
			{
				for (const HistoricalEvent* e : hits)
				{
					ImGui::Bullet();
					ImGui::TextWrapped("%s", LD(e->Name).c_str());
					if (!e->Description.empty())
						ImGui::TextDisabled("    %s", LD(e->Description).c_str());
				}
			}
			else if (!anyCurrent)
			{
				ImGui::TextDisabled("%s", T("No recent events for this country."));
			}
			else
			{
				ImGui::TextDisabled("%s", T("No recent events for this country."));
			}
		}
	}

	// A remote hit gets the same treatment as any curated entity: a typed
	// header, kind-specific facts, the in-app Reader, Ask AI, and the comparison
	// basket. The one thing it does NOT get is a claim of authority — the
	// provenance line says exactly where the text came from.
	void HistoricalMapLayer::DrawProvenance(const Provenance& prov, IngestFile file,
	                                        const std::string& name, const char* id)
	{
		if (!prov.Ingested) return;   // curated → read-only, no badge

		ImGui::Separator();

		if (prov.Verified)
			ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.55f, 1.0f), T("verified"));
		else if (prov.FromAi())
			ImGui::TextColored(ImVec4(0.85f, 0.65f, 1.00f, 1.0f), T("AI-generated - unverified"));
		else
			ImGui::TextColored(ImVec4(1.00f, 0.80f, 0.40f, 1.0f), T("ingested - unverified"));

		if (!prov.Source.empty())
			ImGui::TextDisabled(T("source: %s"), prov.Source.c_str());
		if (!prov.FetchedAt.empty())
			ImGui::TextDisabled(T("fetched: %s"), prov.FetchedAt.c_str());
		// M105: who wrote this record. Empty = pre-M105 / signed-out save.
		if (!prov.Owner.empty())
			ImGui::TextDisabled(T("owner: %s"), prov.Owner.c_str());

		// M105: patch the LIVE database copy of this record so badge changes
		// take effect the same frame the file is rewritten.
		auto patchLive = [&](auto&& fn)
		{
			switch (file)
			{
				case IngestFile::Cities:
					if (City* c = m_Cities.FindMutable(name)) fn(c->Prov);
					break;
				case IngestFile::Events:
					if (HistoricalEvent* e = m_Events.FindMutable(name)) fn(e->Prov);
					break;
				case IngestFile::Persons:
					if (HistoricalPerson* p = m_People.FindMutable(name)) fn(p->Prov);
					break;
			}
		};

		if (!prov.SourceUrl.empty())
		{
			if (ImGui::SmallButton((std::string(T("Open source##pv")) + id).c_str()))
				OpenUrl(prov.SourceUrl);
			ImGui::SameLine();
		}

		// M105: a locked record shows only its lock state. No verify, no
		// unverify, no remove — for anyone. Only the owner (or anyone, when the
		// record predates ownership) may unlock it.
		if (prov.Locked)
		{
			if (prov.Owner.empty())
				ImGui::TextColored(ImVec4(0.95f, 0.55f, 0.45f, 1.0f), T("locked"));
			else
				ImGui::TextColored(ImVec4(0.95f, 0.55f, 0.45f, 1.0f),
					T("locked by %s"), prov.Owner.c_str());
			if (prov.CanToggleLock(m_ProfileName))
			{
				ImGui::SameLine();
				if (ImGui::SmallButton((std::string(T("Unlock##pv")) + id).c_str()))
				{
					if (SearchIngest::SetLocked(file, name, false))
						patchLive([](Provenance& p) { p.Locked = false; });
				}
			}
			else
			{
				ImGui::SameLine();
				ImGui::TextDisabled(T("(only the owner can unlock)"));
			}
			return;   // frozen: no other controls
		}

		// M105: lock control for unlocked records. Locking claims the record
		// for the current profile if it was unowned, so the lock has an owner
		// to answer to from then on.
		if (prov.CanToggleLock(m_ProfileName))
		{
			if (ImGui::SmallButton((std::string(T("Lock##pv")) + id).c_str()))
			{
				if (SearchIngest::SetLocked(file, name, true, m_ProfileName))
					patchLive([&](Provenance& p) {
						p.Locked = true;
						if (p.Owner.empty()) p.Owner = m_ProfileName;
					});
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip(T("Freeze this record: nobody can verify, edit or\nremove it until you unlock it."));
			ImGui::SameLine();
		}

		if (!prov.Verified)
		{
			if (ImGui::SmallButton((std::string(T("Mark verified##pv")) + id).c_str()))
			{
				if (SearchIngest::SetVerified(file, name, true))
				{
					// Patch the live record too, so the badge flips immediately.
					switch (file)
					{
						case IngestFile::Cities:
							if (City* c = m_Cities.FindMutable(name)) c->Prov.Verified = true;
							break;
						case IngestFile::Events:
							if (HistoricalEvent* e = m_Events.FindMutable(name)) e->Prov.Verified = true;
							break;
						case IngestFile::Persons:
							if (HistoricalPerson* p = m_People.FindMutable(name)) p->Prov.Verified = true;
							break;
					}
				}
			}
			ImGui::SameLine();
		}
		else if (ImGui::SmallButton((std::string(T("Unverify##pv")) + id).c_str()))
		{
			if (SearchIngest::SetVerified(file, name, false))
			{
				switch (file)
				{
					case IngestFile::Cities:
						if (City* c = m_Cities.FindMutable(name)) c->Prov.Verified = false;
						break;
					case IngestFile::Events:
						if (HistoricalEvent* e = m_Events.FindMutable(name)) e->Prov.Verified = false;
						break;
					case IngestFile::Persons:
						if (HistoricalPerson* p = m_People.FindMutable(name)) p->Prov.Verified = false;
						break;
				}
			}
			ImGui::SameLine();
		}

		if (ImGui::SmallButton((std::string(T("Remove##pv")) + id).c_str()))
		{
			// Deferred: `prov`/`name` alias database storage that the erase would
			// invalidate. ApplyPendingRemove() runs after every window is drawn.
			m_PendingRemove = { true, file, name };
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip(T("Deletes this record from the ingest layer.\nYour curated data is not touched."));
	}

	// The AI channel needs a key. Rather than grey the box out forever, ask for
	// one here. The key goes straight to assets/ai_config.json (gitignored) and
	// is never logged — note we print cfg.Ok(), never the key itself.
	void HistoricalMapLayer::DrawAiKeyModal()
	{
		if (!m_ShowAiKeyModal) return;

		ImGui::OpenPopup(T("AI API key"));
		ImVec2 center = ImGui::GetIO().DisplaySize;
		ImGui::SetNextWindowPos(ImVec2(center.x * 0.5f, center.y * 0.5f),
			ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

		if (ImGui::BeginPopupModal(T("AI API key"), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::TextWrapped(T("The AI channel needs an API key."));
			ImGui::TextDisabled(T("Stored in assets/ai_config.json, which is gitignored."));
			ImGui::Separator();

			ImGui::TextDisabled(T("Provider: %s"), LoadAiConfig().Provider.c_str());
			ImGui::PushItemWidth(360.0f);
			ImGui::InputText("##aikeymodal", m_AiKeyModalBuf, sizeof(m_AiKeyModalBuf),
				ImGuiInputTextFlags_Password);
			ImGui::PopItemWidth();
			ImGui::TextDisabled(T("You can also set the HM_AI_API_KEY environment variable."));

			ImGui::Separator();

			const bool hasText = (m_AiKeyModalBuf[0] != '\0');
			if (!hasText) UiBeginDisabled();
			if (ImGui::Button(T("Save and enable")))
			{
				AiConfig cfg = LoadAiConfig();
				cfg.ApiKey = m_AiKeyModalBuf;
				if (SaveAiConfig(cfg))
				{
					ReloadAiClients();
				}
				// Don't leave the key sitting in a UI buffer.
				std::memset(m_AiKeyModalBuf, 0, sizeof(m_AiKeyModalBuf));
				m_ShowAiKeyModal = false;
				ImGui::CloseCurrentPopup();
			}
			if (!hasText) UiEndDisabled();

			ImGui::SameLine();
			if (ImGui::Button(T("Cancel (leave AI off)")))
			{
				std::memset(m_AiKeyModalBuf, 0, sizeof(m_AiKeyModalBuf));
				m_ShowAiKeyModal = false;
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
	}

	// M144: the element's Wikipedia article, fetched once (thread-per-call, so
	// it never blocks the UI) and cached by name. Shown collapsed to an intro
	// by default; "show more" reveals the rest inline. This is what fills the
	// info card for ingested elements that otherwise only carry a one-liner.
	std::string HistoricalMapLayer::WikiKey(const std::string& name) const
	{
		return name + '\x1f' + WikiLang();
	}

	void HistoricalMapLayer::DrawWikiBody(const std::string& name)
	{
		if (name.empty() || !m_Wiki) return;

		// M164: key by (name, language) so a zh<->en switch re-fetches.
		const std::string key = WikiKey(name);

		// Lazy, once-per-(name,language) fetch.
		if (m_WikiBody.find(key) == m_WikiBody.end() &&
		    m_WikiPending.find(key) == m_WikiPending.end())
		{
			m_WikiPending.insert(key);
			m_Wiki->FetchArticleAsync(LD(name), [this, key](WikipediaArticle a)
			{
				m_WikiPending.erase(key);           // callback is on the main thread
				m_WikiBody[key] = a.Ok ? a.Text : std::string();
			});
		}

		auto it = m_WikiBody.find(key);
		if (it == m_WikiBody.end())
		{
			ImGui::TextDisabled("%s", T("fetching Wikipedia..."));
			return;
		}
		const std::string& full = it->second;
		if (full.empty()) { ImGui::TextDisabled("%s", T("No Wikipedia article found.")); return; }

		ImGui::Separator();
		const bool expanded = m_WikiExpanded.count(key) != 0;
		const bool longEnough = full.size() > 500;

		size_t cut = full.size();
		if (!expanded && longEnough)
		{
			cut = 450;
			// extend to the next paragraph break or sentence end (no mid-word cut)
			const size_t nl  = full.find('\n', cut);
			const size_t dot = full.find(". ", cut);
			size_t a = (nl  == std::string::npos) ? full.size() : nl;
			size_t b = (dot == std::string::npos) ? full.size() : dot + 1;
			cut = std::min(a, b);
			if (cut > full.size()) cut = full.size();
		}
		ImGui::TextWrapped("%s", full.substr(0, cut).c_str());
		if (longEnough)
		{
			if (ImGui::SmallButton(expanded ? T("Show less##wk") : T("Show more##wk")))
			{
				if (expanded) m_WikiExpanded.erase(key);
				else          m_WikiExpanded.insert(key);
			}
		}
	}

	// M143: the AI deep answer, rendered INLINE inside the Information window
	// for whichever element it is about (subject match), sectioned; every named
	// entity in the body is clickable.
	void HistoricalMapLayer::DrawDeepAnswerInline(const std::string& subject)
	{
		if (m_DeepState == FetchState::Idle || m_DeepSubject != subject) return;
		ImGui::Separator();
		ImGui::TextColored(ImVec4(0.55f, 0.85f, 1.0f, 1.0f), "%s: %s", T("AI deep answer"), LD(m_DeepSubject).c_str());

		if (m_DeepState == FetchState::Loading)
			ImGui::TextDisabled("%s", T("thinking..."));
		else if (m_DeepState == FetchState::Failed)
			ImGui::TextWrapped("%s", m_DeepError.c_str());
		else if (!m_DeepAnswer.empty())
		{
			std::string line;
			int li = 0;
			auto flush = [&]()
			{
				while (!line.empty() && line.back() == '\r') line.pop_back();
				const size_t a = line.find_first_not_of(" \t");
				if (a == std::string::npos) { ImGui::Spacing(); line.clear(); return; }
				const std::string t = line.substr(a);
				const bool heading = t.size() <= 42 && t.back() == ':' &&
				                     t.find(". ") == std::string::npos;
				if (heading)
				{
					ImGui::Spacing();
					ImGui::TextColored(ImVec4(0.60f, 0.80f, 0.95f, 1.0f), "%s", t.c_str());
				}
				else
				{
					char id[24];
					std::snprintf(id, sizeof(id), "da%d", li);
					DrawLinkedText(line, id);
				}
				++li;
				line.clear();
			};
			for (char ch : m_DeepAnswer) { if (ch == '\n') flush(); else line += ch; }
			if (!line.empty()) flush();
		}
	}


	// ==================================================================
	//  M150: Concept Lens — one concept rendered as essence + timeline +
	//  relation tree. Content comes from RunConceptLens (wiki + AI).
	// ==================================================================
	void HistoricalMapLayer::DrawConceptNode(const std::string& name, int depth,
	                                         std::vector<std::string>& path)
	{
		if (depth > 5) return;
		path.push_back(name);
		int idx = 0;
		for (const auto& e : m_Concept.Edges)
		{
			if (e.From != name) { ++idx; continue; }

			// cycle guard: skip if this child already sits on the branch.
			bool cycle = false;
			for (const auto& pn : path) if (pn == e.To) { cycle = true; break; }

			bool hasKids = false;
			if (!cycle)
				for (const auto& e2 : m_Concept.Edges)
					if (e2.From == e.To) { hasKids = true; break; }

			std::string lbl = LD(e.To);
			if (!e.Rel.empty()) lbl += "  (" + e.Rel + ")";
			lbl += "###cn" + std::to_string(depth) + "_" + std::to_string(idx);

			ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth |
			                           ImGuiTreeNodeFlags_OpenOnArrow;
			if (!hasKids) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_Bullet;

			const bool nodeOpen = ImGui::TreeNodeEx(lbl.c_str(), flags);

			if (e.AiOnly)
			{
				ImGui::SameLine();
				ImGui::TextColored(ImVec4(0.72f, 0.55f, 0.30f, 1.0f), "%s", T("(unverified)"));
			}
			// Drill-in: re-centre the lens on this node (deferred to after draw).
			ImGui::SameLine();
			const std::string dr = std::string(">>##dr") + std::to_string(depth) + "_" + std::to_string(idx);
			if (ImGui::SmallButton(dr.c_str())) m_ConceptPending = e.To;

			if (nodeOpen)
			{
				if (hasKids) DrawConceptNode(e.To, depth + 1, path);
				ImGui::TreePop();
			}
			++idx;
		}
		path.pop_back();
	}

	void HistoricalMapLayer::DrawConceptWindow()
	{
		if (!m_ShowConcept) return;

		// M176: the concept lens now renders as a SECTION at the bottom of the
		// shared Information window (no longer its own floating window). The
		// caller draws it inside Information's Begin/End, guarded by m_ShowConcept,
		// so there is NO ImGui::Begin/End here - only content.

		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.78f, 0.35f, 1.0f));
		ImGui::TextWrapped("%s", LD(m_Concept.Subject).c_str());
		ImGui::PopStyleColor();
		ImGui::SameLine();
		if (!m_ConceptHistory.empty())
		{
			if (ImGui::SmallButton(T("<- Back##conceptnav")))
				m_ConceptBackPending = m_ConceptHistory.back();
			ImGui::SameLine();
		}
		if (ImGui::SmallButton(T("Hide##concept"))) { m_ShowConcept = false; return; }

		if (m_ConceptState == FetchState::Loading)
		{
			ImGui::Separator();
			ImGui::TextDisabled("%s", T("thinking..."));
			return;
		}
		if (m_ConceptState == FetchState::Failed)
		{
			ImGui::Separator();
			ImGui::TextWrapped("%s", m_ConceptError.c_str());
			if (ImGui::SmallButton(T("Retry##concept"))) m_ConceptPending = m_Concept.Subject;
			if (!m_ConceptPending.empty())
			{
				std::string sub = m_ConceptPending; m_ConceptPending.clear();
				RunConceptLens(sub);
			}
			return;
		}
		if (m_ConceptState != FetchState::Loaded) return;

		ImGui::TextDisabled("%s", T("(wiki + AI)"));
		ImGui::BeginChild("##conceptbody", ImVec2(0.0f, 380.0f), false);

		if (!m_Concept.Essence.empty())
		{
			ImGui::Separator();
			ImGui::TextWrapped("%s", m_Concept.Essence.c_str());
		}

		// M168: in-lens category focus. Type a category (e.g. "philosophers",
		// "battles", "inventions") to re-scope the CURRENT geographic subject:
		// the lens regenerates people / events / timeline / relations for that
		// category within the base region, then wiki-verifies each name.
		{
			const std::string base = m_ConceptBase.empty() ? m_Concept.Subject : m_ConceptBase;
			ImGui::Separator();
			ImGui::TextDisabled("%s", T("Focus (category) within this subject:"));
			ImGui::PushItemWidth(-90.0f);
			const bool go = ImGui::InputText("##conceptrefine", m_ConceptRefine,
				sizeof(m_ConceptRefine), ImGuiInputTextFlags_EnterReturnsTrue);
			ImGui::PopItemWidth();
			ImGui::SameLine();
			if ((ImGui::Button(T("Focus##refine")) || go) && m_ConceptRefine[0] != '\0' && !base.empty())
			{
				m_ConceptRefinePending = std::string(m_ConceptRefine) + " in " + base;
				m_ConceptRefine[0] = '\0';
			}
		}

		ImGui::Separator();
		auto tabBtn = [&](const char* label, int which)
		{
			const bool active = (m_ConceptTab == which);
			if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.30f, 0.45f, 0.65f, 1.0f));
			if (ImGui::SmallButton(label)) m_ConceptTab = which;
			if (active) ImGui::PopStyleColor();
		};
		tabBtn(T("Timeline##ctab"), 0);
		ImGui::SameLine();
		tabBtn(T("Relations##ctab"), 1);
		ImGui::SameLine();
		tabBtn(T("Events##ctab"), 2);
		ImGui::SameLine();
		tabBtn(T("People##ctab"), 3);
		ImGui::SameLine();
		tabBtn(T("Countries##ctab"), 4);
		ImGui::SameLine();
		tabBtn(T("Study##ctab"), 5);
		ImGui::SameLine();
		tabBtn(T("Compare##ctab"), 6);
		ImGui::SameLine();
		tabBtn(T("Story##ctab"), 7);
		ImGui::Separator();

		if (m_ConceptTab == 0)
		{
			if (m_Concept.Timeline.empty())
				ImGui::TextDisabled("%s", T("(no timeline)"));
			else
			{
				int y0 = m_Concept.Timeline[0].Year, y1 = y0;
				for (const auto& ms : m_Concept.Timeline)
				{
					if (ms.Year < y0) y0 = ms.Year;
					if (ms.Year > y1) y1 = ms.Year;
				}
				if (y0 == y1) { y0 -= 1; y1 += 1; }
				std::vector<std::pair<int, std::string>> ticks;
				for (const auto& ms : m_Concept.Timeline)
					ticks.push_back({ ms.Year, LD(ms.Title) });
				DrawEntityTimeline("##concepttl", y0, y1, ticks);

				if (ImGui::BeginChild("##conceptlist", ImVec2(0.0f, 0.0f), true))
				{
					for (size_t i = 0; i < m_Concept.Timeline.size(); ++i)
					{
						const auto& ms = m_Concept.Timeline[i];
						const std::string dlbl = ms.Date.empty() ? FormatYear(ms.Year) : ms.Date;
						// Header text, then an "Info" button AFTER it (M156). One
						// button that summons a separate full-toolset Info window
						// for this milestone - instead of cramming every tool into
						// the row. The main Information window is not disturbed.
						ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.60f, 0.82f, 0.98f, 1.0f));
						ImGui::TextUnformatted((dlbl + "  " + ms.Title).c_str());
						ImGui::PopStyleColor();
						ImGui::SameLine();
						const std::string ib = std::string(T("Info")) + "##cmi" + std::to_string(i);
						if (ImGui::SmallButton(ib.c_str()))
						{
							m_Year              = ms.Year;   // fly the globe to this year too
							m_MilestoneName     = ms.Title;
							m_MilestoneDate     = dlbl;
							m_MilestoneSummary  = ms.Summary;
							m_ShowMilestoneInfo = true;
						}
						if (ms.AiOnly)
						{
							ImGui::SameLine();
							ImGui::TextColored(ImVec4(0.72f, 0.55f, 0.30f, 1.0f), "%s", T("(unverified)"));
						}
						if (!ms.Summary.empty())
							ImGui::TextWrapped("%s", ms.Summary.c_str());
						ImGui::Spacing();
					}
				}
				ImGui::EndChild();
			}
		}
		else if (m_ConceptTab == 2)
		{
			// M165: the concise event NOUNS the lens extracted for this subject
			// (separate from the sentence-y timeline milestones). Each was wiki-
			// verified in the background; nouns that hit an exact article are
			// marked [linked] and were ingested into the Controls event list.
			if (m_Concept.Events.empty())
				ImGui::TextDisabled("%s", T("(no events)"));
			else
			{
				if (ImGui::BeginChild("##conceptevents", ImVec2(0.0f, 0.0f), true))
				{
					const auto& all = m_Events.All();
					for (size_t i = 0; i < m_Concept.Events.size(); ++i)
					{
						const auto& ev = m_Concept.Events[i];
						bool linked = false;
						for (int j = 0; j < (int)all.size(); ++j)
							if (all[j].Name == ev.Name) { linked = true; break; }

						// Title line (blue like a timeline milestone; [linked] when the
						// noun hit an exact article and was ingested into the Events list).
						std::string head = FormatYear(ev.Year) + "   " + LD(ev.Name);
						if (linked) head += std::string("  ") + T("[linked]");
						ImGui::PushStyleColor(ImGuiCol_Text, linked
							? ImVec4(0.60f, 0.82f, 0.98f, 1.0f)
							: ImVec4(0.72f, 0.72f, 0.72f, 1.0f));
						ImGui::TextUnformatted(head.c_str());
						ImGui::PopStyleColor();

						if (ev.AiOnly)
						{
							ImGui::SameLine();
							ImGui::TextColored(ImVec4(0.72f, 0.55f, 0.30f, 1.0f), "%s", T("(unverified)"));
						}

						// M165: Info button - opens the SAME milestone-style Info window the
						// timeline uses (name-based: Wikipedia body + Read here / AI deep
						// answer / Concept lens / Open Wikipedia), so every event has an
						// Info view whether or not it was ingested.
						ImGui::SameLine();
						const std::string ib = std::string(T("Info")) + "##cei" + std::to_string(i);
						if (ImGui::SmallButton(ib.c_str()))
						{
							m_Year              = ev.Year;   // fly the globe to this year too
							// M171: open Info on the distilled wiki keyword so the wiki body hits.
							m_MilestoneName     = ev.WikiKey.empty() ? ev.Name : ev.WikiKey;
							m_MilestoneDate     = FormatYear(ev.Year);
							m_MilestoneSummary.clear();
							m_ShowMilestoneInfo = true;
						}
						ImGui::Spacing();
					}
				}
				ImGui::EndChild();
			}
		}
		else if (m_ConceptTab == 3)
		{
			// M166: the concise PERSON nouns the lens extracted. Wiki-verified in
			// the background; the ones that hit an exact article are marked
			// [linked] and were ingested into the Controls People list. Info opens
			// the same name-based window as the timeline / events.
			if (m_Concept.People.empty())
				ImGui::TextDisabled("%s", T("(no people)"));
			else
			{
				if (ImGui::BeginChild("##conceptpeople", ImVec2(0.0f, 0.0f), true))
				{
					const auto& all = m_People.All();
					for (size_t i = 0; i < m_Concept.People.size(); ++i)
					{
						const auto& pn = m_Concept.People[i];
						bool linked = false;
						for (const auto& pr : all)
							if (pr.Name == pn.Name) { linked = true; break; }

						std::string head = LD(pn.Name);
						if (pn.BirthYear)
						{
							head += "  (" + FormatYear(pn.BirthYear);
							if (pn.DeathYear) head += " - " + FormatYear(pn.DeathYear);
							head += ")";
						}
						if (linked) head += std::string("  ") + T("[linked]");
						ImGui::PushStyleColor(ImGuiCol_Text, linked
							? ImVec4(0.85f, 0.70f, 1.00f, 1.0f)
							: ImVec4(0.72f, 0.72f, 0.72f, 1.0f));
						ImGui::TextUnformatted(head.c_str());
						ImGui::PopStyleColor();

						if (pn.AiOnly)
						{
							ImGui::SameLine();
							ImGui::TextColored(ImVec4(0.72f, 0.55f, 0.30f, 1.0f), "%s", T("(unverified)"));
						}

						ImGui::SameLine();
						const std::string ib = std::string(T("Info")) + "##cpi" + std::to_string(i);
						if (ImGui::SmallButton(ib.c_str()))
						{
							if (pn.BirthYear) m_Year = pn.BirthYear;
							m_MilestoneName     = pn.Name;
							m_MilestoneDate     = FormatYear(pn.BirthYear);
							m_MilestoneSummary.clear();
							m_ShowMilestoneInfo = true;
						}
						ImGui::Spacing();
					}
				}
				ImGui::EndChild();
			}
		}
		else if (m_ConceptTab == 4)
		{
			// M167: the country/polity nouns the lens extracted. Wiki-verified;
			// [linked] ones were ingested into the country layer (globe labels).
			if (m_Concept.Countries.empty())
				ImGui::TextDisabled("%s", T("(no countries)"));
			else
			{
				if (ImGui::BeginChild("##conceptcountries", ImVec2(0.0f, 0.0f), true))
				{
					const auto& all = m_Countries.All();
					for (size_t i = 0; i < m_Concept.Countries.size(); ++i)
					{
						const auto& cn = m_Concept.Countries[i];
						bool linked = false;
						for (const auto& co : all)
							if (co.Name == cn.Name) { linked = true; break; }

						std::string head = LD(cn.Name);
						if (linked) head += std::string("  ") + T("[linked]");
						ImGui::PushStyleColor(ImGuiCol_Text, linked
							? ImVec4(0.55f, 0.85f, 0.70f, 1.0f)
							: ImVec4(0.72f, 0.72f, 0.72f, 1.0f));
						ImGui::TextUnformatted(head.c_str());
						ImGui::PopStyleColor();

						if (cn.AiOnly)
						{
							ImGui::SameLine();
							ImGui::TextColored(ImVec4(0.72f, 0.55f, 0.30f, 1.0f), "%s", T("(unverified)"));
						}

						ImGui::SameLine();
						const std::string ib = std::string(T("Info")) + "##cci" + std::to_string(i);
						if (ImGui::SmallButton(ib.c_str()))
						{
							m_MilestoneName     = cn.Name;
							m_MilestoneDate.clear();
							m_MilestoneSummary.clear();
							m_ShowMilestoneInfo = true;
						}
						ImGui::Spacing();
					}
				}
				ImGui::EndChild();
			}
		}
		else if (m_ConceptTab == 5)
		{
			// M173: Study guide - a separate, deeper phased narrative (lazy-generated
			// on its own AI call the first time this tab is opened for a subject).
			if (m_StudySubject != m_Concept.Subject && m_StudyState != FetchState::Loading)
				RunStudy(m_Concept.Subject);

			if (m_StudyState == FetchState::Loading)
				ImGui::TextDisabled("%s", T("studying..."));
			else if (m_StudyState == FetchState::Failed)
			{
				ImGui::TextDisabled("%s", T("(study unavailable - needs AI)"));
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Retry##study"))) m_StudySubject.clear();
			}
			else if (m_Study.empty())
				ImGui::TextDisabled("%s", T("(no study)"));
			else
			{
				if (ImGui::BeginChild("##studyview", ImVec2(0.0f, 0.0f), true))
				{
					for (size_t i = 0; i < m_Study.size(); ++i)
					{
						const auto& ph = m_Study[i];
						std::string hdr = ph.Title;
						if (!ph.Years.empty()) hdr += "  (" + ph.Years + ")";
						hdr += "##sph" + std::to_string(i);
						ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.60f, 0.82f, 0.98f, 1.0f));
						const bool op = ImGui::CollapsingHeader(hdr.c_str(),
							i == 0 ? ImGuiTreeNodeFlags_DefaultOpen : 0);
						ImGui::PopStyleColor();
						if (op)
						{
							ImGui::TextWrapped("%s", ph.Text.c_str());
							ImGui::Spacing();
						}
					}
				}
				ImGui::EndChild();
			}
		}
		else if (m_ConceptTab == 6)
		{
			// M174: reference-class comparison. Lazy; guard against kicking while
			// Study is mid-flight (single LLM slot).
			if (m_CompareSubject != m_Concept.Subject &&
			    m_CompareState != FetchState::Loading &&
			    m_StudyState != FetchState::Loading)
				RunCompare(m_Concept.Subject);

			if (m_CompareState == FetchState::Loading)
				ImGui::TextDisabled("%s", T("comparing..."));
			else if (m_CompareState == FetchState::Failed)
			{
				ImGui::TextDisabled("%s", T("(compare unavailable - needs AI)"));
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Retry##cmp"))) m_CompareSubject.clear();
			}
			else if (m_Compare.ClassName.empty() && m_Compare.Factors.empty())
				ImGui::TextDisabled("%s", T("(no comparison)"));
			else
			{
				if (ImGui::BeginChild("##compareview", ImVec2(0.0f, 0.0f), true))
				{
					if (!m_Compare.ClassName.empty())
					{
						ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.78f, 0.35f, 1.0f));
						ImGui::TextWrapped(T("Class: %s"), m_Compare.ClassName.c_str());
						ImGui::PopStyleColor();
					}
					if (!m_Compare.Cases.empty())
					{
						ImGui::Separator();
						ImGui::TextDisabled("%s", T("Comparable cases (click to open):"));
						for (size_t i = 0; i < m_Compare.Cases.size(); ++i)
						{
							const std::string btn = LD(m_Compare.Cases[i]) + "##cmpc" + std::to_string(i);
							if (ImGui::SmallButton(btn.c_str()))
								m_ConceptPending = m_Compare.Cases[i];   // deferred: open lens on it
							if (i + 1 < m_Compare.Cases.size()) ImGui::SameLine();
						}
					}
					if (!m_Compare.Factors.empty())
					{
						ImGui::Separator();
						ImGui::TextDisabled("%s", T("Factors - this case vs the pattern:"));
						for (const auto& f : m_Compare.Factors)
						{
							ImVec4 col(0.72f, 0.72f, 0.72f, 1.0f);
							if (f.Rating.find("dominant") != std::string::npos) col = ImVec4(0.95f, 0.60f, 0.35f, 1.0f);
							else if (f.Rating.find("present") != std::string::npos) col = ImVec4(0.60f, 0.82f, 0.98f, 1.0f);
							else if (f.Rating.find("absent")  != std::string::npos) col = ImVec4(0.55f, 0.55f, 0.55f, 1.0f);
							ImGui::PushStyleColor(ImGuiCol_Text, col);
							ImGui::TextWrapped("[%s] %s", f.Rating.c_str(), f.Name.c_str());
							ImGui::PopStyleColor();
							if (!f.Note.empty()) ImGui::TextWrapped("    %s", f.Note.c_str());
							ImGui::Spacing();
						}
					}
					if (!m_Compare.Synthesis.empty())
					{
						ImGui::Separator();
						ImGui::TextWrapped("%s", m_Compare.Synthesis.c_str());
					}
				}
				ImGui::EndChild();
			}
		}
		else if (m_ConceptTab == 7)
		{
			// M175: geo-temporal story playback. Lazy-generate on first open for
			// this subject; guard the single LLM slot against Study/Compare.
			if (m_StorySubject != m_Concept.Subject &&
			    m_StoryState   != FetchState::Loading &&
			    m_StudyState   != FetchState::Loading &&
			    m_CompareState != FetchState::Loading)
				RunStory(m_Concept.Subject);

			if (m_StoryState == FetchState::Loading)
				ImGui::TextDisabled("%s", T("building story..."));
			else if (m_StoryState == FetchState::Failed)
			{
				ImGui::TextDisabled("%s", T("(story needs AI)"));
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Retry##story"))) m_StorySubject.clear();
			}
			else if (!m_Story.HasStory())
				ImGui::TextDisabled("%s", T("(no story)"));
			else
			{
				if (ImGui::SmallButton(m_Story.Playing() ? T("Pause##story") : T("Play##story")))
					m_Story.Toggle();
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Prev##story"))) m_Story.Prev();
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Next##story"))) m_Story.Next();
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Restart##story"))) { m_Story.Restart(); m_Story.Play(); }

				ImGui::Text("%d / %d", m_Story.Index() + 1, m_Story.Count());
				ImGui::ProgressBar(m_Story.BeatProgress(), ImVec2(-1.0f, 4.0f), "");
				ImGui::Separator();

				if (ImGui::BeginChild("##storybeats", ImVec2(0.0f, 0.0f), true))
				{
					const auto& st = m_Story.GetStory();
					for (int i = 0; i < (int)st.Beats.size(); ++i)
					{
						const auto& b = st.Beats[i];
						const bool cur = (i == m_Story.Index());
						std::string yr;
						if (b.Year < 0)      yr = std::to_string(-b.Year) + " BCE";
						else if (b.Year > 0) yr = std::to_string(b.Year);
						std::string lbl = (cur ? "> " : "   ") + yr + "  " +
							LD(b.Title) + "##storybeat" + std::to_string(i);
						if (cur) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.82f, 0.35f, 1.0f));
						if (ImGui::Selectable(lbl.c_str(), cur))
						{
							while (m_Story.Index() < i) m_Story.Next();
							while (m_Story.Index() > i) m_Story.Prev();
							m_Story.Pause();
						}
						if (cur) ImGui::PopStyleColor();
						if (cur && !b.Text.empty())
						{
							ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.80f, 0.84f, 0.90f, 1.0f));
							ImGui::TextWrapped("    %s", LD(b.Text).c_str());
							ImGui::PopStyleColor();
						}
					}
				}
				ImGui::EndChild();
			}
		}
		else
		{
			if (m_Concept.Edges.empty())
				ImGui::TextDisabled("%s", T("(no relations)"));
			else
			{
				if (ImGui::BeginChild("##concepttree", ImVec2(0.0f, 0.0f), true))
				{
					std::vector<std::string> path;
					DrawConceptNode(m_Concept.Subject, 0, path);
				}
				ImGui::EndChild();
			}
		}

		ImGui::EndChild();

		// Deferred drill-in (set by a node's ">>" button) — safe now that the
		// draw pass that iterates m_Concept.Edges has finished.
		// M177: go back one concept (pop the back-stack; do NOT re-push).
		if (!m_ConceptBackPending.empty())
		{
			std::string prev = m_ConceptBackPending; m_ConceptBackPending.clear();
			if (!m_ConceptHistory.empty()) m_ConceptHistory.pop_back();
			RunConceptLens(prev, /*asBase=*/true, /*pushHistory=*/false);
		}
		if (!m_ConceptPending.empty())
		{
			std::string sub = m_ConceptPending; m_ConceptPending.clear();
			RunConceptLens(sub);
		}
		// M168: deferred scoped re-run - asBase=false keeps m_ConceptBase fixed so
		// repeated focuses don't stack ("battles in philosophers in ...").
		if (!m_ConceptRefinePending.empty())
		{
			std::string s = m_ConceptRefinePending; m_ConceptRefinePending.clear();
			RunConceptLens(s, /*asBase=*/false);
		}
	}


	// M156: the "Info" window summoned from a concept-timeline milestone. Shows
	// the milestone's text plus the full NAME-based tool set (Read here / AI
	// deep answer / Concept lens / Open Wikipedia) + the Wikipedia body and the
	// inline deep answer. A separate window - it never disturbs the first-layer
	// Information window. No map/street buttons: a milestone has no coordinates.
	void HistoricalMapLayer::DrawMilestoneInfoWindow()
	{
		if (!m_ShowMilestoneInfo) return;

		ImGui::SetNextWindowSize(ImVec2(430.0f, 380.0f), ImGuiCond_FirstUseEver);
		const std::string title = std::string(T("Info")) + ": " +
		                          LD(m_MilestoneName) + "###MilestoneInfo";
		if (!ImGui::Begin(title.c_str(), &m_ShowMilestoneInfo))
		{
			ImGui::End();
			return;
		}

		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.78f, 0.35f, 1.0f));
		ImGui::TextWrapped("%s", LD(m_MilestoneName).c_str());
		ImGui::PopStyleColor();
		ImGui::Separator();
		if (ImGui::SmallButton(T("Read here##mi")))      OpenReader(m_MilestoneName);
		ImGui::SameLine();
		if (ImGui::SmallButton(T("AI deep answer##mi"))) RunDeepAnswer(m_MilestoneName);
		ImGui::SameLine();
		if (ImGui::SmallButton(T("Concept lens##mi")))   RunConceptLens(m_MilestoneName);
		ImGui::SameLine();
		if (ImGui::SmallButton(T("Open Wikipedia##mi")))
			OpenUrl(WikipediaSearchUrl(m_MilestoneName));

		DrawWikiBody(m_MilestoneName);
		DrawDeepAnswerInline(m_MilestoneName);

		ImGui::End();
	}


	// M159: register the console's app-specific commands. Console.h itself
	// knows nothing about our databases - "/data" is injected here as a
	// lambda that reads the live counts. Adding a command later never touches
	// the console module or the layer's core loop.
	void HistoricalMapLayer::SetupConsoleCommands()
	{
		m_Console.Register("/data", "record counts",
			[this](Console& c, const std::string&)
		{
			size_t aiEv = 0, curEv = 0;
			for (const auto& e : m_Events.All()) { if (e.FromAi) ++aiEv; if (e.Current) ++curEv; }
			c.Print("-- data counts --");
			c.Print("events        : " + std::to_string(m_Events.All().size())
			        + "  (ai " + std::to_string(aiEv) + ", current " + std::to_string(curEv) + ")");
			c.Print("people        : " + std::to_string(m_People.All().size()));
			c.Print("cities        : " + std::to_string(m_Cities.All().size()));
			c.Print("countries     : " + std::to_string(m_Countries.All().size()));
			c.Print("civilizations : " + std::to_string(m_Regions.All().size()));
		});
	}


} // namespace HistoricalMap
