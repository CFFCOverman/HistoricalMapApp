#pragma once

#include <Hazel.h>
#include <atomic>
#include <cstdint>

#include "RegionDatabase.h"
#include "EventDatabase.h"
#include "MapProjection.h"
#include "WikipediaClient.h"
#include "AIEventClient.h"
#include "GlobeView.h"
#include "CoastlineLoader.h"
#include "OrbitCamera.h"
#include "CityDatabase.h"
#include "PersonDatabase.h"
#include "OpenUrl.h"
#include "SimilarityIndex.h"
#include "PlateDatabase.h"
#include "MusicPlayer.h"
#include "NotesStore.h"

namespace HistoricalMap {

	// Root Layer for the Historical Map app.
	//
	// Responsibilities:
	//   - Load the equirectangular world map texture and render it as a single
	//     Renderer2D quad covering [-180,180] x [-90,90] world units.
	//   - Drive an OrthographicCameraController for pan/zoom.
	//   - On left-click, convert screen → world → lat/lon and ask the
	//     RegionDatabase what (if anything) was clicked at the current Year.
	//   - Render an ImGui side panel with a year slider + info readout.
	//   - Draw quad outlines for regions active at the current year (time filter).
	//   - On demand, fetch a Wikipedia-style summary for the selected civ.
	class HistoricalMapLayer : public Hazel::Layer
	{
	public:
		HistoricalMapLayer();
		virtual ~HistoricalMapLayer() = default;

		virtual void OnAttach() override;
		virtual void OnDetach() override;
		virtual void OnUpdate(Hazel::Timestep ts) override;
		virtual void OnImGuiRender() override;
		virtual void OnEvent(Hazel::Event& e) override;

	private:
		bool OnMouseButtonPressed(Hazel::MouseButtonPressedEvent& e);
		bool OnMouseScrolled(Hazel::MouseScrolledEvent& e);
		bool OnWindowResize(Hazel::WindowResizeEvent& e);
		bool OnKeyPressed(Hazel::KeyPressedEvent& e);

		// Convert current mouse position (window pixels) to map world space.
		glm::vec2 MouseToWorld() const;

		// Kick off an async Wikipedia fetch for the given civ. Token-based
		// stale-result discard keeps a fresh click from being overwritten by
		// a late callback from an earlier one.
		void StartFetch(const Civilization& civ);
		void CancelFetch();   // bumps the token so all in-flight callbacks no-op
		void StartAIBriefing(const Civilization& civ);
		void CancelAIBriefing();
		void RenderGlobe();

		// Navigation: replace the current selection, remembering the previous
		// one so the Back button can return. `pushHistory=false` is used when
		// restoring from the history itself.
		void NavigateTo(const Civilization& civ, int year, bool pushHistory = true);
		void NavigateBack();

		// Select an event by index into m_Events.All(): opens the Event window,
		// jumps the year, and flies the globe camera to the event's location.
		void SelectEvent(int eventIndex);
		int  FindEventIndex(const std::string& name, int year) const;

		// Draggable timeline ribbon with per-event ticks (Controls window).
		void DrawTimelineRibbon();

		// In-app Reader: fetch the full Wikipedia article for `query` and show
		// it in the Reader window (no external browser).
		void OpenReader(const std::string& query);

		// Persons whose name (or native-script alt name) appears in `text`,
		// used to render clickable People chips under events.
		std::vector<const HistoricalPerson*> PersonsMentionedIn(const std::string& text) const;

		// Word-wrapped text where EVERY word is a link: hover underlines it,
		// click opens the in-app Reader for that word. `id` scopes ImGui IDs.
		void DrawLinkedText(const std::string& text, const char* id);

		// Offline "AI" analysis of the comparison basket: pairwise time
		// overlap, distance, shared themes, similarity scores.
		std::string ComposeComparisonAnalysis() const;

	private:
		// Camera: orthographic 2D for flat map, perspective orbit for globe.
		Hazel::OrthographicCameraController m_CameraController;
		OrbitCamera                        m_OrbitCamera;

		// Map quad texture.
		Hazel::Ref<Hazel::Texture2D> m_WorldMapTexture;

		// Data.
		RegionDatabase m_Regions;
		EventDatabase  m_Events;
		CityDatabase   m_Cities;
		PersonDatabase m_People;
		std::vector<Coastline> m_Coastlines;

		// Tectonic plates layer (M39): today's boundaries + deep-time drift.
		std::vector<TectonicPlate> m_Plates;
		bool  m_ShowPlates = true;
		float m_DriftMa    = 0.0f;   // 0 = present day; >0 = Ma ago (ghost layer)

		// M22/M23/M24 UI state — search, comparison basket, login/profile.
		char m_SearchBuffer[128] = {};
		bool m_ShowComparison    = false;
		enum class BasketKind { Civ, Evt, Cty };   // short names to avoid shadowing City / Event types
		struct BasketItem
		{
			BasketKind  Kind;
			std::string Name;
		};
		std::vector<BasketItem> m_Basket;
		std::string m_ProfileName;
		bool        m_ShowLoginModal = true;
		std::vector<std::string> m_Favorites;   // civilization names

		// External info sources. Defaults = offline stubs.
		Hazel::Scope<WikipediaClient> m_Wiki;
		Hazel::Scope<AIEventClient>   m_AI;

		// UI / interaction state.
		int          m_Year       = 1500;        // current "now" on the timeline
		int          m_YearMin    = -3000;
		int          m_YearMax    =  2025;
		bool         m_ShowOverlays = true;      // draw active-region outlines
		std::optional<LookupResult> m_Selected;  // last clicked civ + snapshot
		LatLon       m_LastClickLatLon = { 0.0f, 0.0f };
		bool         m_HasLastClick    = false;
		std::string  m_SelectedCityName;   // "" when no city under the click
		std::string  m_SelectedPersonName; // "" when no biography open
		int          m_SelectedEventIndex = -1;  // -1 when no event window open

		// Similarity engine (built once after events load).
		SimilarityIndex m_Similarity;

		// Playback state.
		bool         m_Playing       = false;
		float        m_PlaySpeed     = 25.0f;    // years per second
		bool         m_Loop          = true;
		float        m_FractionalYear = 0.0f;    // sub-frame accumulator

		// Fetch UI state (Wikipedia).
		enum class FetchState { Idle, Loading, Loaded, Failed };
		FetchState        m_FetchState = FetchState::Idle;
		WikipediaSummary  m_FetchResult;
		std::atomic<uint64_t> m_FetchToken{ 0 };

		// AI event briefing state (parallel to Wikipedia).
		FetchState        m_AIState = FetchState::Idle;
		AIEventResponse   m_AIResult;
		std::atomic<uint64_t> m_AIToken{ 0 };

		// AI comparison analysis text (M37); regenerated on demand.
		std::string m_ComparisonAnalysis;

		// Phrase-selection state for DrawLinkedText (M40): press on a word,
		// drag across neighbours, release to search the whole phrase.
		std::string m_LinkSelId;             // widget that owns the drag
		int         m_LinkSelAnchor = -1;    // word index where press started
		int         m_LinkSelEnd    = -1;    // word index currently hovered
		bool        m_LinkSelDragging = false;

		// Game menu (M42) — ESC-toggled, WoW-style. Also opened by the
		// bottom-right launcher button.
		bool m_ShowGameMenu = false;

		// Soundtrack (M43) — backend-agnostic player (see MusicPlayer.h).
		// Lives in the Game Menu; optional on-screen mini bar (M46).
		std::unique_ptr<MusicPlayer> m_Music;
		bool m_ShowMusicBar = true;

		// Credits roll (M46) — WoW-style auto-scrolling credits window.
		bool  m_ShowCredits   = false;
		float m_CreditsScroll = 0.0f;

		// Notes (M44) — study notes with year/selection context.
		NotesStore m_NotesStore;
		bool m_ShowNotes = false;
		int  m_NoteSel       = -1;   // selected note index
		int  m_NoteLoadedSel = -1;   // note currently loaded into edit buffers
		char m_NoteTitleBuf[128]  = {};
		char m_NoteTextBuf[4096]  = {};

		// In-app Reader state (M32) — full article shown inside the app.
		bool              m_ShowReader = false;
		std::string       m_ReaderQuery;
		FetchState        m_ReaderState = FetchState::Idle;
		WikipediaArticle  m_ReaderResult;
		std::atomic<uint64_t> m_ReaderToken{ 0 };

		// Navigation history (Back button). Entry = (civName, year).
		struct NavEntry { std::string CivName; int Year; };
		std::vector<NavEntry> m_NavHistory;

		// Running clock for animations (pulse, etc.).
		float m_Time = 0.0f;

		// Globe view (M16/M20). Actual orbit state lives in m_OrbitCamera.
		bool  m_GlobeMode     = true;
		bool  m_GlobeDragging = false;  // right-button orbit in progress
		float m_LastMouseX = 0.0f, m_LastMouseY = 0.0f;
		float m_IdleSeconds = 0.0f;     // time since last interactive input
		bool  m_AutoRotate  = true;     // whether idle drift is enabled
	};

} // namespace HistoricalMap
