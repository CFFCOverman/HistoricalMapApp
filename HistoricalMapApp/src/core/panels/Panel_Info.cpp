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
#include "StubAIEventClient.h"
#include "LocalAIEventClient.h"
#include "YearFormat.h"
#include "SessionState.h"
#include "AnalysisHistory.h"
#include "Localization.h"
#include "DataLocalization.h"
#include "LoadingScreen.h"
#include "AiEventGen.h"
#include "AiPersonGen.h"
#include "AiCountryFacts.h"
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

		// M118: context bar - this event inside its civilization's era. Moved
		// here from the old standalone Event window so nothing is lost when
		// that window yields to this card.
		if (!ev.CivName.empty())
			for (const auto& c : m_Regions.All())
				if (c.Name == ev.CivName)
				{
					std::vector<std::pair<int, std::string>> ticks;
					for (const auto& e2 : m_Events.All())
						if (e2.CivName == c.Name)
							ticks.push_back({ e2.Year, LD(e2.Name) });
					DrawEntityTimeline("##einftl", c.FirstYear(), c.LastYear(), ticks);
					break;
				}

		if (!ev.Description.empty())
		{
			ImGui::Separator();
			DrawLinkedText(LD(ev.Description), "einfdesc");
		}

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
		if (ImGui::SmallButton(T("Ask AI##einf")))     RunDeepDive(ev.Name, BasketKind::Evt, true);
		ImGui::SameLine();
		{
			const bool anBusy = m_AnalysisBusy;   // M138: snapshot (see ##civ)
			if (anBusy) UiBeginDisabled();        // M137: visible, disabled
			if (ImGui::SmallButton(T("Development##einf")) && !anBusy)
				RunDeepDive(ev.Name, BasketKind::Evt, false);
			if (anBusy) UiEndDisabled();
		}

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
		ImGui::SameLine();
		{
			bool inBasket = false;
			for (const auto& b : m_Basket)
				if (b.Kind == BasketKind::Evt && b.Name == ev.Name) { inBasket = true; break; }
			if (inBasket) ImGui::TextDisabled(T("(in AI library)"));
			else if (ImGui::SmallButton(T("Add to AI library##einf")))
				RunDeepDive(ev.Name, BasketKind::Evt, true);
		}

		DrawProvenance(ev.Prov, IngestFile::Events, ev.Name, "einf");

		// M118: most similar events (TF-IDF cosine), clickable - previously
		// only the standalone Event window had this list.
		{
			const int evIdx = (int)(&ev - m_Events.All().data());
			if (evIdx >= 0 && evIdx < (int)m_Events.All().size())
			{
				ImGui::Separator();
				ImGui::Text(T("Most similar events:"));
				const auto similar = m_Similarity.TopSimilar(evIdx, 5);
				if (similar.empty())
					ImGui::TextDisabled(T("(no strong matches in the database)"));
				for (size_t i = 0; i < similar.size(); ++i)
				{
					const auto& m = similar[i];
					const HistoricalEvent& se = m_Events.All()[m.EventIndex];
					char row[320];
					std::snprintf(row, sizeof(row), "%3.0f%%  %s  (%s)##einfsim%zu",
						m.Score * 100.0f, LD(se.Name).c_str(), FormatYear(se.Year).c_str(), i);
					if (ImGui::Selectable(row))
					{
						SelectEvent(m.EventIndex);
						break;   // selection changed; similar[] is now stale
					}
					if (ImGui::IsItemHovered() && !se.Description.empty())
						ImGui::SetTooltip("%s", LD(se.Description).c_str());
				}
			}
		}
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

		// Lifespan bar with life-event ticks (scrubbable).
		{
			std::vector<std::pair<int, std::string>> ticks;
			for (const auto& le : p.Timeline)
				ticks.push_back({ le.Year, le.Text });
			DrawEntityTimeline("##pinfotl", p.BirthYear, p.DeathYear, ticks);
		}

		if (!p.Description.empty())
		{
			ImGui::Separator();
			DrawLinkedText(p.Description, "pinfodesc");
		}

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
		if (ImGui::SmallButton(T("Ask AI##pinf")))     RunDeepDive(p.Name, BasketKind::Per, true);
		ImGui::SameLine();
		{
			const bool anBusy = m_AnalysisBusy;   // M138: snapshot (see ##civ)
			if (anBusy) UiBeginDisabled();        // M137: visible, disabled
			if (ImGui::SmallButton(T("Development##pinf")) && !anBusy)
				RunDeepDive(p.Name, BasketKind::Per, false);
			if (anBusy) UiEndDisabled();
		}
		ImGui::SameLine();
		{
			// M119: people can enter the comparison basket too - person vs
			// person, or person vs event, both compare cleanly now.
			bool inB = false;
			for (const auto& b : m_Basket)
				if (b.Kind == BasketKind::Per && b.Name == p.Name) { inB = true; break; }
			if (inB) ImGui::TextDisabled(T("(in AI library)"));
			else if (ImGui::SmallButton(T("Add to AI library##pinf")))
				RunDeepDive(p.Name, BasketKind::Per, true);
		}

		// M102/M105: ingested people are editable here too.
		DrawProvenance(p.Prov, IngestFile::Persons, p.Name, "pinf");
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
			if (ImGui::Selectable(T("Ask AI")))
			{
				OpenAskAI(m_LinkSelPhrase);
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

		ImGui::TextDisabled("%s", T("Approximate reference values; AI can add depth."));

		// --- AI enrichment (M86): deeper categorized facts on demand. ---------
		const bool haveFacts = m_CountryFactsCache.count(c.Name) != 0;
		const bool busy = (m_FactsState == FetchState::Loading && m_FactsCountry == c.Name);

		if (m_LlmAsk && m_LlmAsk->Configured())
		{
			if (busy)
				ImGui::TextDisabled("%s", T("Generating deeper facts..."));
			else if (ImGui::SmallButton(haveFacts ? T("Regenerate with AI##cf")
			                                       : T("Generate deeper facts (AI)##cf")))
				GenerateCountryFacts(c);
			if (m_FactsState == FetchState::Failed && m_FactsCountry == c.Name)
				ImGui::TextDisabled("%s", T("AI request failed."));
		}

		auto it = m_CountryFactsCache.find(c.Name);
		if (it != m_CountryFactsCache.end() && !it->second.empty())
		{
			ImGui::Spacing();
			// Group by category, in a stable order.
			const char* order[] = { "Geography", "Politics", "Culture", "Economy", "History", "Other" };
			for (const char* cat : order)
			{
				bool header = false;
				for (const auto& f : it->second)
				{
					if (f.Category != cat) continue;
					if (!header) { ImGui::TextDisabled("%s (AI)", T(cat)); header = true; }
					ImGui::Bullet();
					ImGui::TextWrapped("%s", LD(f.Text).c_str());
				}
			}
			ImGui::TextDisabled("%s", T("AI-generated; verify important details."));
		}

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
				if (m_LlmAsk && m_LlmAsk->Configured())
				{
					if (ImGui::SmallButton(T("Fetch current world events##cev")))
						FetchCurrentEvents();
					ImGui::TextDisabled("%s", T("(pulls today's events from Wikipedia)"));
				}
				else
					ImGui::TextDisabled("%s", T("Configure AI in Settings to fetch current events."));
			}
			else
			{
				ImGui::TextDisabled("%s", T("No recent events for this country."));
			}
		}
	}

	void HistoricalMapLayer::DrawRemoteResults()
	{
		if (m_RemoteHits.empty() && !m_SearchBusy) return;

		ImGui::Text(T("Results (web / AI):"));

		// M104: one button processes every row — whatever channel it came from —
		// into the app's entity model, using Wikidata for type/place/date.
		if (!m_RemoteHits.empty())
		{
			ImGui::SameLine();
			if (m_GroundBusy)
			{
				ImGui::TextDisabled(T("grounding..."));
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Stop##gr")) && m_Extractor)
				{
					m_Extractor->Stop();
					m_GroundBusy = false;
				}
			}
			else
			{
				int ungrounded = 0;
				for (const auto& h : m_RemoteHits) if (!h.Grounded) ++ungrounded;
				if (ungrounded > 0 && ImGui::SmallButton(T("Process into app")))
					GroundRemoteHits(m_SearchAutoSave);
				else if (ungrounded == 0)
					ImGui::TextDisabled(T("(all grounded)"));
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip(T("Resolve every result against Wikidata:\n"
					                    "type from P31, coordinates from P625, date from P571/P569/P580.\n"
					                    "AI rows lose any coordinate Wikidata cannot confirm."));
			}
		}

		if (ImGui::BeginChild("##remotehits", ImVec2(0.0f, 160.0f), true))
		{
			if (m_SearchBusy && m_RemoteHits.empty())
				ImGui::TextDisabled(T("querying..."));

			int i = 0;
			for (auto& h : m_RemoteHits)
			{
				ImGui::PushID(i++);

				// Channel badge: colour tells you at a glance whether this line
				// came off a real article or out of a language model.
				const bool isAi = (h.Channel & Channel_Ai) != 0;
				const ImVec4 badge = isAi ? ImVec4(0.85f, 0.65f, 1.0f, 1.0f)    // violet = AI
				                          : ImVec4(0.45f, 0.85f, 0.95f, 1.0f);  // cyan   = web
				ImGui::TextColored(badge, "%s", isAi ? "AI" : (h.Provider == "google" ? "GG" : "WK"));
				ImGui::SameLine();

				std::string label = h.Title;
				label += "  [";
				label += HitKindName(h.Kind);
				label += "]";
				if (h.Grounded)        label += "*";   // type came from Wikidata P31
				if (h.Year != INT_MIN) label += "  (" + FormatYear(h.Year) + ")";
				if (!h.HasCoords)      label += "  " + std::string(T("(no location)"));
				if (h.Saved)           label += "  [saved]";
				label += "##rh";

				if (ImGui::Selectable(label.c_str())) NavigateToHit(h);
				if (ImGui::IsItemHovered() && !h.Snippet.empty())
				{
					ImGui::BeginTooltip();
					ImGui::PushTextWrapPos(420.0f);
					ImGui::TextUnformatted(h.Snippet.c_str());
					if (isAi)
						ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.4f, 1.0f),
							T("\nAI-generated. Coordinates and dates may be wrong."));
					ImGui::PopTextWrapPos();
					ImGui::EndTooltip();
				}

				ImGui::Indent(24.0f);
				// Read mode straight off the result row — no need to select first.
				if (ImGui::SmallButton(T("Read"))) OpenReader(h.Title);
				ImGui::SameLine();
				// M108: search and analysis meet here — one click hands any
				// result to the analysis pipeline (whichever source is picked).
				{
					const bool anBusy = m_AnalysisBusy;   // M138: snapshot (see ##civ)
					if (anBusy) UiBeginDisabled();        // M137: visible, disabled
					if (ImGui::SmallButton(T("Analyze")) && !anBusy)
					{
						RunAnalysisDispatch(h.Title);
					}
					if (anBusy) UiEndDisabled();
				}
				ImGui::SameLine();

				bool inBasket = false;
				for (const auto& b : m_Basket)
					if (b.Kind == BasketKind::Web && b.Name == h.Title) { inBasket = true; break; }
				if (inBasket)
					ImGui::TextDisabled(T("(compared)"));
				else if (ImGui::SmallButton(T("Compare")))
				{
					PinHit(h);   // survive the next query
					AddToAskBasket({ BasketKind::Web, h.Title });
				}
				ImGui::SameLine();

				if (!h.Url.empty())
				{
					if (ImGui::SmallButton(T("Open source"))) OpenUrl(h.Url);
					ImGui::SameLine();
				}
				if (h.Persistable() && !h.Saved)
				{
					if (ImGui::SmallButton(T("Save")))
					{
						std::vector<SearchHit> one{ h };   // M108: through the gate
						const SaveOutcome o = SaveHitsChecked(one);
						h.Saved = one[0].Saved;
						if (o.Conflicts > 0)
							m_SearchStatus = SaveOutcomeText(o);
					}
				}
				else if (h.Saved)
				{
					ImGui::TextDisabled(T("saved"));
				}
				else
				{
					// Be explicit about *why* a row can't be stored — otherwise a
					// missing Save button reads as a bug.
					ImGui::TextDisabled("(%s)", T(h.UnpersistableReason()));
				}
				ImGui::Unindent(24.0f);
				ImGui::PopID();
			}
		}
		ImGui::EndChild();

		if (m_IngestCount > 0)
			ImGui::TextDisabled(T("Ingest layer: %d record(s)"), m_IngestCount);
	}

	// A remote hit gets the same treatment as any curated entity: a typed
	// header, kind-specific facts, the in-app Reader, Ask AI, and the comparison
	// basket. The one thing it does NOT get is a claim of authority — the
	// provenance line says exactly where the text came from.
	void HistoricalMapLayer::DrawWebHitInfo(const SearchHit& h)
	{
		const bool isAi = (h.Channel & Channel_Ai) != 0;

		// Header: colour-coded by channel, same palette as the results list.
		ImGui::PushStyleColor(ImGuiCol_Text, isAi ? ImVec4(0.85f, 0.65f, 1.00f, 1.0f)
		                                          : ImVec4(0.45f, 0.85f, 0.95f, 1.0f));
		ImGui::TextWrapped("%s", h.Title.c_str());
		ImGui::PopStyleColor();

		// Provenance, always. The user must never have to guess.
		if (h.Grounded)
			ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.55f, 1.0f),
				T("grounded on Wikidata (%s)"), h.Provider.c_str());
		else if (isAi)
			ImGui::TextDisabled(T("AI-generated - coordinates unverified"));
		else
			ImGui::TextDisabled(T("Live from %s - not in your local data"), h.Provider.c_str());

		// Kind-specific facts. This is the "processing" step: a raw article
		// becomes a country / policy / person / event with typed fields.
		switch (h.Kind)
		{
			case HitKind::Country:
				ImGui::TextDisabled(T("Present-day country (borders not imported)"));
				break;
			case HitKind::Region:
				ImGui::TextDisabled(T("Historical polity (borders not imported)"));
				if (h.Year != INT_MIN)
					ImGui::TextDisabled(T("Attested %s"), FormatYear(h.Year).c_str());
				break;
			case HitKind::Policy:
				ImGui::TextDisabled(T("Policy / treaty / charter"));
				if (h.Year != INT_MIN)
					ImGui::TextDisabled(T("Enacted %s"), FormatYear(h.Year).c_str());
				break;
			case HitKind::Person:
				ImGui::TextDisabled(T("Person"));
				if (h.Year != INT_MIN)
					ImGui::TextDisabled(T("Born %s"), FormatYear(h.Year).c_str());
				break;
			case HitKind::Event:
				ImGui::TextDisabled(T("Event"));
				if (h.Year != INT_MIN)
					ImGui::TextDisabled(T("Occurred %s"), FormatYear(h.Year).c_str());
				break;
			case HitKind::City:
				ImGui::TextDisabled(T("City"));
				if (h.Year != INT_MIN)
					ImGui::TextDisabled(T("Founded %s"), FormatYear(h.Year).c_str());
				break;
			default:
				ImGui::TextDisabled(T("Article (unclassified)"));
				break;
		}

		if (h.HasCoords)
			ImGui::TextDisabled(T("Location %.2f, %.2f"), h.Lat, h.Lon);
		else
			ImGui::TextDisabled(T("No coordinates - cannot be placed on the globe"));

		if (!h.Snippet.empty())
		{
			ImGui::Separator();
			DrawLinkedText(h.Snippet, "webhit");
		}

		ImGui::Separator();

		// Read mode: pull the full article into the in-app Reader. Works for any
		// title (OpenReader resolves it through Wikipedia's search), so even a
		// Google or AI hit can be read here — it just may find nothing.
		if (ImGui::SmallButton(T("Read here##web"))) OpenReader(h.Title);
		ImGui::SameLine();
		if (ImGui::SmallButton(T("Ask AI##web")))    RunDeepDive(h.Title, BasketKind::Web, true);
		ImGui::SameLine();
		{
			const bool anBusy = m_AnalysisBusy;   // M138: snapshot (see ##civ)
			if (anBusy) UiBeginDisabled();        // M137: visible, disabled
			if (ImGui::SmallButton(T("Development##web")) && !anBusy)
			{
				// M108/M142: promote this entity to the full deep dive.
				RunDeepDive(h.Title, BasketKind::Web, false);
			}
			if (anBusy) UiEndDisabled();
		}
		if (!h.Url.empty())
		{
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Open source##web"))) OpenUrl(h.Url);
		}

		// Comparison — the whole point of the request: web entities sit in the
		// same basket as curated ones.
		bool inB = false;
		for (const auto& b : m_Basket)
			if (b.Kind == BasketKind::Web && b.Name == h.Title) { inB = true; break; }
		if (inB) ImGui::TextDisabled(T("(in AI library)"));
		else if (ImGui::SmallButton(T("Add to AI library##web")))
		{
			PinHit(h);
			RunDeepDive(h.Title, BasketKind::Web, true);
		}

		if (h.Persistable())
		{
			ImGui::SameLine();
			const bool saved = h.Saved;
			if (saved) ImGui::TextDisabled(T("(saved)"));
			else if (ImGui::SmallButton(T("Save to disk##web")))
			{
				std::vector<SearchHit> one{ h };   // M108: through the gate
				const SaveOutcome o = SaveHitsChecked(one);
				if (one[0].Saved)
				{
					for (auto& p : m_PinnedHits) if (p.Title == h.Title) p.Saved = true;
					for (auto& r : m_RemoteHits) if (r.Title == h.Title) r.Saved = true;
				}
				if (o.Conflicts > 0)
					m_SearchStatus = SaveOutcomeText(o);
			}
		}
		else
		{
			ImGui::TextDisabled("(%s)", T(h.UnpersistableReason()));
			// An ungrounded AI row is one click away from being usable.
			if (!h.Grounded && m_Extractor && !m_GroundBusy)
			{
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Ground it##web")))
				{
					// Ground just this one, in the shared list if present.
					bool inList = false;
					for (const auto& r : m_RemoteHits) if (r.Title == h.Title) { inList = true; break; }
					if (!inList) m_RemoteHits.push_back(h);
					GroundRemoteHits(false);
				}
			}
		}
	}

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
					// Only tick the box if the key actually took effect.
					m_SearchAi = m_SearchHub && m_SearchHub->AiAvailable();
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
				m_SearchAi       = false;
				m_ShowAiKeyModal = false;
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
	}

	// M108: the analysis result, rendered inside the Information window.
	void HistoricalMapLayer::DrawAnalysisInfo()
	{
		AnalysisResult& R = m_AnalysisResult;
		if (!R.Ok) return;

		// --- the affair ---------------------------------------------------
		ImGui::Separator();
		ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.40f, 1.0f), "%s", R.Topic.c_str());
		if (R.Year != INT_MIN)
		{
			ImGui::SameLine();
			ImGui::TextDisabled("(%s)", FormatYear(R.Year).c_str());
		}
		// M124: the affair itself can enter the Simiducer — pinned as a
		// grounded hit, so it compares like any other entity.
		ImGui::SameLine();
		{
			bool inB = false;
			for (const auto& b : m_Basket)
				if (b.Name == R.Topic) { inB = true; break; }
			if (inB)
				ImGui::TextDisabled(T("(in AI library)"));
			else if (ImGui::SmallButton(T("Add to AI library##antop")))
			{
				SearchHit th;
				th.Kind    = HitKind::Event;
				th.Title   = R.Topic;
				th.Snippet = R.Summary;
				th.Year    = R.Year;
				if (R.HasEpicenter)
				{
					th.Lat = R.Epicenter.Latitude;
					th.Lon = R.Epicenter.Longitude;
					th.HasCoords = true;
				}
				th.Provider = R.Provider;
				PinHit(th);
				const BasketKind bk =
					FindEventIndex(R.Topic, R.Year == INT_MIN ? 0 : R.Year) >= 0
						? BasketKind::Evt : BasketKind::Web;
				AddToAskBasket({ bk, R.Topic });
			}
		}
		// (M128: the standalone Left-vs-right button is gone — Ask AI routes
		// to the perspectives pass when the QUESTION calls for it.)

		// Provenance of the whole analysis — the user must never guess.
		if (!R.Provider.empty())
			ImGui::TextDisabled(T("source: %s"), R.Provider.c_str());
		// M141: the short gist reads as a lead paragraph…
		if (!R.Summary.empty())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.80f, 0.82f, 0.86f, 1.0f));
			ImGui::TextWrapped("%s", R.Summary.c_str());
			ImGui::PopStyleColor();
		}
		// …then the rich "Development" narrative — split into sections. A short
		// line ending in ':' becomes a coloured heading; every other line runs
		// through DrawLinkedText, so each named entity is clickable (opens in
		// the Reader) exactly like the elements landed on the globe.
		if (!R.Development.empty())
		{
			ImGui::Separator();
			std::string line;
			int devLine = 0;
			auto flushLine = [&]()
			{
				while (!line.empty() && line.back() == '\r') line.pop_back();
				const size_t a = line.find_first_not_of(" \t");
				if (a == std::string::npos) { ImGui::Spacing(); line.clear(); return; }
				const std::string trimmed = line.substr(a);
				const bool heading = trimmed.size() <= 42 && trimmed.back() == ':' &&
				                     trimmed.find(". ") == std::string::npos;
				if (heading)
				{
					ImGui::Spacing();
					ImGui::TextColored(ImVec4(0.95f, 0.75f, 0.45f, 1.0f), "%s", trimmed.c_str());
				}
				else
				{
					char lid[24];
					std::snprintf(lid, sizeof(lid), "dev%d", devLine);
					DrawLinkedText(line, lid);
				}
				++devLine;
				line.clear();
			};
			for (char ch : R.Development)
			{
				if (ch == '\n') flushLine();
				else             line += ch;
			}
			if (!line.empty()) flushLine();
		}

		ImGui::Checkbox(T("Show on globe"), &m_ShowAnalysisViz);
		if (m_ShowAnalysisViz && m_AnalysisChainSel != -1)
		{
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Show all arcs##an")))
				m_AnalysisChainSel = -1;
		}

		// M122: presentation mode. Arcs = the classic relation web; Camps =
		// two-sided confrontation heat (wars, standoffs); Measures = the two
		// sides' dated actions in parallel columns (trade wars, sanctions).
		ImGui::RadioButton(T("Arcs##anvm"),     &m_AnalysisViewMode, 0);
		ImGui::SameLine();
		ImGui::RadioButton(T("Camps##anvm"),    &m_AnalysisViewMode, 1);
		ImGui::SameLine();
		ImGui::RadioButton(T("Measures##anvm"), &m_AnalysisViewMode, 2);

		if (m_AnalysisViewMode == 1 && !R.Countries.empty())
		{
			// Seed camps once: the two strongest countries become the poles.
			bool anyCamp = false;
			for (const auto& cc : R.Countries) if (cc.Camp != 0) { anyCamp = true; break; }
			if (!anyCamp && R.Countries.size() >= 2)
			{
				int a = -1, b = -1;
				for (int i = 0; i < (int)R.Countries.size(); ++i)
				{
					if (a < 0 || R.Countries[i].Strength > R.Countries[a].Strength) { b = a; a = i; }
					else if (b < 0 || R.Countries[i].Strength > R.Countries[b].Strength) b = i;
				}
				if (a >= 0) R.Countries[a].Camp = 1;
				if (b >= 0) R.Countries[b].Camp = 2;
			}

			// The balance of forces: total strength per camp, side by side.
			float sa = 0.0f, sb = 0.0f;
			std::string na, nb;
			for (const auto& cc : R.Countries)
			{
				if (cc.Camp == 1) { sa += cc.Strength; if (na.empty()) na = cc.Name; }
				if (cc.Camp == 2) { sb += cc.Strength; if (nb.empty()) nb = cc.Name; }
			}
			const float tot = (sa + sb) > 0.001f ? (sa + sb) : 1.0f;
			char ovA[128], ovB[128];
			std::snprintf(ovA, sizeof(ovA), "%s  %.0f%%", na.c_str(), 100.0f * sa / tot);
			std::snprintf(ovB, sizeof(ovB), "%s  %.0f%%", nb.c_str(), 100.0f * sb / tot);
			ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.85f, 0.30f, 0.25f, 1.0f));
			ImGui::ProgressBar(sa / tot, ImVec2(-1.0f, 0.0f), ovA);
			ImGui::PopStyleColor();
			ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.30f, 0.50f, 0.90f, 1.0f));
			ImGui::ProgressBar(sb / tot, ImVec2(-1.0f, 0.0f), ovB);
			ImGui::PopStyleColor();
			ImGui::TextDisabled("%s", T("(click a country's camp button below to reassign)"));
		}

		if (m_AnalysisViewMode == 2)
		{
			// M122: measures view — every dated node the analysis surfaced,
			// attributed to the side whose lead country it names.
			std::string leadA, leadB;
			for (const auto& cc : R.Countries)
			{
				if (cc.Camp == 1 && leadA.empty()) leadA = cc.Name;
				if (cc.Camp == 2 && leadB.empty()) leadB = cc.Name;
			}
			if ((leadA.empty() || leadB.empty()) && R.Countries.size() >= 2)
			{
				int a = -1, b = -1;
				for (int i = 0; i < (int)R.Countries.size(); ++i)
				{
					if (a < 0 || R.Countries[i].Strength > R.Countries[a].Strength) { b = a; a = i; }
					else if (b < 0 || R.Countries[i].Strength > R.Countries[b].Strength) b = i;
				}
				if (leadA.empty() && a >= 0) leadA = R.Countries[a].Name;
				if (leadB.empty() && b >= 0) leadB = R.Countries[b].Name;
			}

			struct MRow { const SearchHit* Hit; const char* Why; int Side; };
			std::vector<MRow> rows;
			auto sideOf = [&](const SearchHit& hh) -> int
			{
				const std::string blob = hh.Title + " " + hh.Snippet;
				const bool inA = !leadA.empty() && blob.find(leadA) != std::string::npos;
				const bool inB = !leadB.empty() && blob.find(leadB) != std::string::npos;
				if (inA && !inB) return 1;
				if (inB && !inA) return 2;
				return 0;
			};
			for (const auto& n : R.TopicChain)   rows.push_back({ &n.Hit, n.Link.c_str(),    sideOf(n.Hit) });
			for (const auto& n : R.TopicEffects) rows.push_back({ &n.Hit, n.Link.c_str(),    sideOf(n.Hit) });
			for (const auto& hh : R.Related)     rows.push_back({ &hh,    hh.Snippet.c_str(), sideOf(hh) });
			std::stable_sort(rows.begin(), rows.end(),
				[](const MRow& x, const MRow& y)
				{
					const int xy = x.Hit->Year == INT_MIN ? INT_MAX : x.Hit->Year;
					const int yy = y.Hit->Year == INT_MIN ? INT_MAX : y.Hit->Year;
					return xy < yy;
				});

			ImGui::Separator();
			ImGui::Text(T("Measures side-by-side"));
			ImGui::Columns(2, "##anmeasures", true);
			ImGui::TextColored(ImVec4(0.85f, 0.30f, 0.25f, 1.0f), "%s", LD(leadA).c_str());
			ImGui::NextColumn();
			ImGui::TextColored(ImVec4(0.30f, 0.50f, 0.90f, 1.0f), "%s", LD(leadB).c_str());
			ImGui::NextColumn();
			ImGui::Separator();
			int mi = 0;
			for (const auto& r2 : rows)
			{
				if (r2.Side == 0) continue;
				if (r2.Side == 2) ImGui::NextColumn();   // right column
				std::string lbl = r2.Hit->Title;
				if (r2.Hit->Year != INT_MIN) lbl = FormatYear(r2.Hit->Year) + "  " + lbl;
				lbl += "##mr" + std::to_string(mi++);
				if (ImGui::Selectable(lbl.c_str()))
				{
					ImGui::Columns(1);
					NavigateToHit(*r2.Hit);
					return;   // selection changed; the analysis window rebuilds next frame
				}
				if (ImGui::IsItemHovered() && r2.Why && r2.Why[0])
				{
					ImGui::BeginTooltip();
					ImGui::PushTextWrapPos(420.0f);
					ImGui::TextUnformatted(r2.Why);
					ImGui::PopTextWrapPos();
					ImGui::EndTooltip();
				}
				if (r2.Side == 2) ImGui::NextColumn();   // back to left
				else              { ImGui::NextColumn(); ImGui::NextColumn(); }
			}
			ImGui::Columns(1);
			// The unattributed remainder, so nothing silently disappears.
			bool anyShared = false;
			for (const auto& r2 : rows) if (r2.Side == 0) { anyShared = true; break; }
			if (anyShared)
			{
				ImGui::TextDisabled("%s", T("Shared / unattributed:"));
				for (const auto& r2 : rows)
				{
					if (r2.Side != 0) continue;
					std::string lbl = "  " + r2.Hit->Title;
					if (r2.Hit->Year != INT_MIN) lbl += "  (" + FormatYear(r2.Hit->Year) + ")";
					lbl += "##mrs" + std::to_string(mi++);
					if (ImGui::Selectable(lbl.c_str()))
					{
						NavigateToHit(*r2.Hit);
						return;
					}
				}
			}
		}

		// --- M114: the affair as a TIMELINE ----------------------------------
		// Everything dated that the analysis surfaced — causes, the affair
		// itself, effects, related events/policies — merged into one
		// chronological flow. A scrub bar on top, a clickable sequence below:
		// this is the "how did it unfold" view.
		{
			struct TLNode
			{
				int              Year;
				int              Kind;   // 0 cause, 1 the affair, 2 effect, 3 related
				const SearchHit* Hit;    // null for the affair itself
				const char*      Why;
			};
			std::vector<TLNode> tl;
			for (const auto& n : R.TopicChain)
				if (n.Hit.Year != INT_MIN)
					tl.push_back({ n.Hit.Year, 0, &n.Hit, n.Link.c_str() });
			if (R.Year != INT_MIN)
				tl.push_back({ R.Year, 1, nullptr, "" });
			for (const auto& n : R.TopicEffects)
				if (n.Hit.Year != INT_MIN)
					tl.push_back({ n.Hit.Year, 2, &n.Hit, n.Link.c_str() });
			for (const auto& h : R.Related)
				if (h.Year != INT_MIN)
					tl.push_back({ h.Year, 3, &h, h.Snippet.c_str() });

			if (tl.size() >= 2)
			{
				std::stable_sort(tl.begin(), tl.end(),
					[](const TLNode& a, const TLNode& b) { return a.Year < b.Year; });

				ImGui::Separator();
				ImGui::Text(T("Timeline"));
				ImGui::SameLine();
				ImGui::TextDisabled(T("(%zu dated nodes - click to fly there)"), tl.size());

				// Scrub bar across the whole span, every node a tick.
				{
					std::vector<std::pair<int, std::string>> ticks;
					for (const auto& n : tl)
						ticks.push_back({ n.Year, n.Hit ? n.Hit->Title : R.Topic });
					DrawEntityTimeline("##antl", tl.front().Year, tl.back().Year, ticks);
				}

				// The chronological flow, colour-coded by role.
				static const ImVec4 kTlCol[4] = {
					ImVec4(0.95f, 0.75f, 0.35f, 1.0f),   // cause  — gold
					ImVec4(0.95f, 0.40f, 0.30f, 1.0f),   // affair — red
					ImVec4(0.95f, 0.50f, 0.25f, 1.0f),   // effect — orange
					ImVec4(0.35f, 0.90f, 0.80f, 1.0f),   // related— teal
				};
				for (int k = 0; k < (int)tl.size(); ++k)
				{
					const TLNode& n = tl[k];
					ImGui::PushID(k);
					ImGui::ColorButton("##tld", kTlCol[n.Kind],
						ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoBorder,
						ImVec2(9, 9));
					ImGui::SameLine();
					ImGui::TextDisabled("%s", FormatYear(n.Year).c_str());
					ImGui::SameLine();

					std::string lbl = n.Hit ? n.Hit->Title : R.Topic;
					if (n.Kind == 1) lbl += "  " + std::string(T("(the affair)"));
					lbl += "##tln";
					if (ImGui::Selectable(lbl.c_str(), n.Kind == 1))
					{
						if (n.Hit)
						{
							NavigateToHit(*n.Hit);
						}
						else
						{
							// The affair row: jump time + camera, keep the
							// analysis in the Information window.
							m_Year = glm::clamp(n.Year, m_YearMin, m_YearMax);
							if (R.HasEpicenter)
							{
								m_OrbitCamera.SetTargetYaw(R.Epicenter.Longitude);
								m_OrbitCamera.SetTargetPitch(glm::clamp(R.Epicenter.Latitude, -75.0f, 75.0f));
								m_OrbitCamera.SetTargetDistance(200.0f);
							}
						}
					}
					if (ImGui::IsItemHovered() && n.Why && n.Why[0])
					{
						ImGui::BeginTooltip();
						ImGui::PushTextWrapPos(420.0f);
						ImGui::TextUnformatted(n.Why);
						ImGui::PopTextWrapPos();
						ImGui::EndTooltip();
					}
					ImGui::PopID();
				}
			}
		}

		// --- M107: the affair's own causal chain, from the knowledge graph ---
		if (!R.TopicChain.empty() || !R.TopicEffects.empty())
		{
			ImGui::Separator();
			ImGui::Text(T("Causes & effects (Wikidata)"));
			ImGui::SameLine();
			if (m_AnalysisChainSel == -2)
				ImGui::TextDisabled(T("(chain on globe)"));
			else if (ImGui::SmallButton(T("Show chain on globe##antc")))
				m_AnalysisChainSel = -2;

			auto chainList = [&](const char* head, std::vector<AnalysisChainNode>& nodes, const char* idTag)
			{
				if (nodes.empty()) return;
				ImGui::TextDisabled("%s", head);
				ImGui::Indent(14.0f);
				for (int k = 0; k < (int)nodes.size(); ++k)
				{
					AnalysisChainNode& n = nodes[k];
					ImGui::PushID(idTag);
					ImGui::PushID(k);

					std::string lbl = n.Hit.Title;
					if (n.Hit.Year != INT_MIN) lbl += "  (" + FormatYear(n.Hit.Year) + ")";
					if (!n.Hit.HasCoords)      lbl += "  " + std::string(T("(no location)"));
					if (n.Hit.Saved)           lbl += "  [saved]";
					lbl += "##tcn";
				// M124: buttons first — see the hit-row note above.
					if (!m_AnalysisBusy)
					{
						if (ImGui::SmallButton(T("Deepen##tcn")))
							RunAnalysisDispatch(n.Hit.Title);
						ImGui::SameLine();
					}
					if (!m_SearchAutoSave && n.Hit.Persistable() && !n.Hit.Saved)
					{
						if (ImGui::SmallButton(T("Save##tcn")))
						{
							std::vector<SearchHit> one{ n.Hit };
							SaveHitsChecked(one);   // M108
							n.Hit.Saved = one[0].Saved;
						}
						ImGui::SameLine();
					}
					if (ImGui::Selectable(lbl.c_str()))
						NavigateToHit(n.Hit);
					if (ImGui::IsItemHovered() && !n.Link.empty())
						ImGui::SetTooltip("%s", n.Link.c_str());
					ImGui::PopID();
					ImGui::PopID();
				}
				ImGui::Unindent(14.0f);
			};
			chainList(T("Leading up to it:"),  R.TopicChain,   "antcc");
			chainList(T("Flowing out of it:"), R.TopicEffects, "antce");
		}
		else if (R.Provider == "wikipedia+wikidata")
		{
			ImGui::TextDisabled(T("(the knowledge graph has no cause/effect claims here -\n"
			                      "switch to AI judgement to trace chains per country)"));
		}

		// --- horizontal: countries -----------------------------------------
		ImGui::Separator();
		ImGui::Text(T("Countries (%zu)"), R.Countries.size());
		bool anyUntraced = false;
		for (const auto& c : R.Countries) if (!c.ChainDone) { anyUntraced = true; break; }
		if (anyUntraced && !m_AnalysisBusy)
		{
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Trace all histories##an")))
			{
				m_ChainQueue.clear();
				for (int i = 0; i < (int)R.Countries.size(); ++i)
					if (!R.Countries[i].ChainDone) m_ChainQueue.push_back(i);
				PumpChainQueue();
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip(T("Runs the vertical pass for every country, one at a\ntime (each is one LLM call + Wikidata lookups)."));
		}

		for (int i = 0; i < (int)R.Countries.size(); ++i)
		{
			AnalysisCountry& c = R.Countries[i];
			ImGui::PushID(i);

			// Strength bar doubles as the header: colour runs teal → red.
			const ImVec4 bar{ 0.25f + 0.65f * c.Strength, 0.55f - 0.25f * c.Strength,
			                  0.55f - 0.35f * c.Strength, 1.0f };
			ImGui::PushStyleColor(ImGuiCol_PlotHistogram, bar);
			char overlay[160];
			std::snprintf(overlay, sizeof(overlay), "%s  %.0f%%", c.Name.c_str(), c.Strength * 100.0f);
			ImGui::ProgressBar(c.Strength, ImVec2(-1.0f, 0.0f), overlay);
			ImGui::PopStyleColor();
			if (ImGui::IsItemHovered() && !c.Role.empty())
				ImGui::SetTooltip("%s", c.Role.c_str());

			if (!c.Role.empty())
				ImGui::TextDisabled("  %s", c.Role.c_str());

			// M122: camp assignment — one click cycles neutral → A → B.
			if (m_AnalysisViewMode == 1)
			{
				static const char* kCampLbl[3] = { "Neutral", "Camp A", "Camp B" };
				static const ImVec4 kCampCol[3] = {
					ImVec4(0.45f, 0.45f, 0.45f, 1.0f),
					ImVec4(0.70f, 0.25f, 0.20f, 1.0f),
					ImVec4(0.22f, 0.38f, 0.70f, 1.0f),
				};
				ImGui::PushStyleColor(ImGuiCol_Button, kCampCol[c.Camp]);
				if (ImGui::SmallButton((std::string(T(kCampLbl[c.Camp])) + "##camp").c_str()))
					c.Camp = (c.Camp + 1) % 3;
				ImGui::PopStyleColor();
				ImGui::SameLine();
			}

			if (c.HasLocation)
			{
				if (ImGui::SmallButton(T("Fly to##anc")))
				{
					m_OrbitCamera.SetTargetYaw(c.Location.Longitude);
					m_OrbitCamera.SetTargetPitch(glm::clamp(c.Location.Latitude, -75.0f, 75.0f));
					m_OrbitCamera.SetTargetDistance(170.0f);
				}
				ImGui::SameLine();
			}
			if (!c.ChainDone)
			{
				if (!m_AnalysisBusy && ImGui::SmallButton(T("Trace history##anc")))
					RunChainFor(i);
			}
			else if (!c.ChainError.empty())
			{
				ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.45f, 1.0f), "%s", c.ChainError.c_str());
				ImGui::SameLine();
				if (!m_AnalysisBusy && ImGui::SmallButton(T("Retry##anc")))
				{
					c.ChainDone = false;
					RunChainFor(i);
				}
			}
			else if (!c.Chain.empty())
			{
				if (m_AnalysisChainSel == i)
				{
					ImGui::TextDisabled(T("(chain on globe)"));
				}
				else if (ImGui::SmallButton(T("Show chain on globe##anc")))
				{
					m_AnalysisChainSel = i;
				}

				// The vertical chain, oldest first.
				ImGui::Indent(14.0f);
				for (int k = 0; k < (int)c.Chain.size(); ++k)
				{
					AnalysisChainNode& n = c.Chain[k];
					ImGui::PushID(k);

					std::string lbl = std::to_string(k + 1) + ". " + n.Hit.Title;
					if (n.Hit.Year != INT_MIN) lbl += "  (" + FormatYear(n.Hit.Year) + ")";
					if (!n.Hit.HasCoords)      lbl += "  " + std::string(T("(no location)"));
					if (n.Hit.Saved)           lbl += "  [saved]";
					lbl += "##cn";
				// M124: buttons first — see the hit-row note above. The
					// recursion step: any node can become the next topic.
					if (!m_AnalysisBusy)
					{
						if (ImGui::SmallButton(T("Deepen##cn")))
							RunAnalysisDispatch(n.Hit.Title);
						if (ImGui::IsItemHovered())
							ImGui::SetTooltip(T("Analyze THIS node as its own affair -\nthe loop that keeps digging."));
						ImGui::SameLine();
					}
					if (!m_SearchAutoSave && n.Hit.Persistable() && !n.Hit.Saved)
					{
						if (ImGui::SmallButton(T("Save##cn")))
						{
							std::vector<SearchHit> one{ n.Hit };
							SaveHitsChecked(one);   // M108
							n.Hit.Saved = one[0].Saved;
						}
						ImGui::SameLine();
					}
					if (ImGui::Selectable(lbl.c_str()))
						NavigateToHit(n.Hit);
					if (ImGui::IsItemHovered() && !n.Link.empty())
						ImGui::SetTooltip("%s", n.Link.c_str());

					if (!n.Link.empty())
						ImGui::TextDisabled("     -> %s", n.Link.c_str());
					ImGui::PopID();
				}
				ImGui::Unindent(14.0f);
			}
			ImGui::Spacing();
			ImGui::PopID();
		}

		// --- horizontal: people + related entities --------------------------
		auto hitList = [&](const char* title, std::vector<SearchHit>& hits, const char* idTag)
		{
			if (hits.empty()) return;
			ImGui::Separator();
			ImGui::Text("%s (%zu)", title, hits.size());
			if (!m_SearchAutoSave)
			{
				int savable = 0;
				for (const auto& h : hits) if (h.Persistable() && !h.Saved) ++savable;
				if (savable > 0)
				{
					ImGui::SameLine();
					const std::string lbl = std::string(T("Save all")) + "##" + idTag;
					if (ImGui::SmallButton(lbl.c_str()))
						SaveHitsChecked(hits);   // M108
				}
			}
			int i = 0;
			for (auto& h : hits)
			{
				ImGui::PushID(idTag);
				ImGui::PushID(i++);
				std::string lbl = h.Title;
				lbl += "  [";
				lbl += HitKindName(h.Kind);
				lbl += "]";
				if (h.Year != INT_MIN) lbl += "  (" + FormatYear(h.Year) + ")";
				if (h.Saved)           lbl += "  [saved]";
				lbl += "##anh";
				// M124: the add-button comes FIRST on the row so it owns its
				// click — a full-width Selectable under a SameLine button
				// swallowed the first press (it jumped instead of adding).
				// Click the name to fly there; click "+ Simiducer" to add.
				{
					bool inB = false;
					for (const auto& b : m_Basket)
						if (b.Name == h.Title) { inB = true; break; }
					if (inB)
						ImGui::TextDisabled(T("(in AI library)"));
					else if (ImGui::SmallButton(T("Add to AI library##anhc")))
					{
						PinHit(h);   // stays resolvable after results change
						BasketKind bk = BasketKind::Web;
						if (h.Kind == HitKind::Person)
						{
							for (const auto& pr : m_People.All())
								if (pr.Name == h.Title) { bk = BasketKind::Per; break; }
						}
						else if (h.Kind == HitKind::Event || h.Kind == HitKind::Policy)
						{
							if (FindEventIndex(h.Title, h.Year == INT_MIN ? 0 : h.Year) >= 0)
								bk = BasketKind::Evt;
						}
						AddToAskBasket({ bk, h.Title });
					}
					ImGui::SameLine();
				}
				if (ImGui::Selectable(lbl.c_str()))
					NavigateToHit(h);
				if (ImGui::IsItemHovered() && !h.Snippet.empty())
					ImGui::SetTooltip("%s", h.Snippet.c_str());
				ImGui::PopID();
				ImGui::PopID();
			}
		};
		hitList(T("Key people"), R.People,  "anp");
		hitList(T("Related events & policies"), R.Related, "anr");

		ImGui::Separator();
		ImGui::TextDisabled(T("Tip: tick 'Save to disk' above and every grounded node\n"
		                      "lands in the ingest layer - each analysis feeds the next."));
	}

} // namespace HistoricalMap
