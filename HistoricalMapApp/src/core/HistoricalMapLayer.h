#pragma once

#include <Hazel.h>
#include <atomic>
#include <cstdint>
#include <utility>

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
#include "AIService.h"
#include "WorldDataBootstrap.h"
#include "WorldEnrichment.h"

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

		// Mini timeline for one entity (civ / person): lifespan bar with a
		// progress fill up to the current year, tick marks with tooltips,
		// click/drag to scrub within the entity's range (M53).
		void DrawEntityTimeline(const char* id, int y0, int y1,
			const std::vector<std::pair<int, std::string>>& ticks);

		// Relationship network for the current timeline scope (M56): empires,
		// people, and events as nodes on concentric rings; edges show
		// mentions, affiliation, ownership, and similarity. Scope follows
		// m_RelFocus; hover highlights, click navigates.
		void DrawRelationNetwork();

		// In-app Reader: fetch the full Wikipedia article for `query` and show
		// it in the Reader window (no external browser). Navigating to a new
		// article pushes the current one onto the back stack (M58).
		void OpenReader(const std::string& query, bool pushHistory = true);

		// Step back to the previously read article (Reader back stack).
		void ReaderBack();

		// Ask AI window: run `query` through the AIService and show it.
		void OpenAskAI(const std::string& query);

		// Create a note from a selected phrase and open the Notes window.
		void AddNoteFromSelection(const std::string& phrase);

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

		// Terrain base layer (M61): equirectangular earth wrapped onto the
		// globe as textured sphere patches. Overlays draw on top unchanged.
		Hazel::Ref<Hazel::Texture2D> m_EarthTexture;
		bool m_ShowTerrain = true;

		// Self-provisioning world data (M65): downloads terrain + country
		// borders in the background on first launch, hot-loads when ready.
		WorldDataBootstrap m_Bootstrap;

		// World enrichment (M67): once borders exist, fetches Wikipedia
		// summaries (EN + 中文) + related-polity mentions for every
		// uncurated polity, caches them to disk, and hot-applies to the DB.
		WorldEnrichment m_Enrichment;
		// M67: auto-fetch descriptions in the background (user setting).
		bool m_AutoEnrich = true;

		// M69: antique-cartography loading splash shown while world data
		// provisions on launch, then fades out. See LoadingScreen.h.
		bool  m_ShowLoading     = true;
		float m_LoadingTime     = 0.0f;   // seconds since it appeared
		float m_LoadingProgress = 0.0f;   // eased 0..1
		float m_LoadingFade     = 1.0f;   // 1 → 0 during dismissal
		void  DrawLoadingOverlay();       // updates timing + draws; clears m_ShowLoading when done

		// Deferred init (M69): OnAttach is now empty; all heavy asset/data
		// loading happens in LazyInit(), run on the 2nd frame so the loading
		// screen paints first. Rendering/UI are gated on m_Initialized.
		bool m_Initialized  = false;
		int  m_PrimeFrames  = 0;
		void LazyInit();

		// M70: window display mode (0 borderless FS / 1 maximized / 2 small).
		int  m_DisplayMode = 0;
		void ApplyDisplayMode(int mode);
		// Apply the on-disk cache, then (if auto-enrich is on, or force=true)
		// kick off the background worker. Idempotent: no-ops if already running
		// or nothing needs enriching.
		void StartEnrichment(bool force = false);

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
		// Simiducer → Notes: the user's own thoughts appended to the saved
		// analysis (M60).
		char m_CmpNoteBuf[512] = {};

		// Phrase-selection state for DrawLinkedText (M40/M49): drag selects
		// (persistent highlight); left-click on the selection confirms the
		// search; right-click opens Search / Add to notes / Ask AI.
		std::string m_LinkSelId;             // widget that owns the selection
		int         m_LinkSelAnchor = -1;    // word index where press started
		int         m_LinkSelEnd    = -1;    // word index currently hovered
		bool        m_LinkSelDragging     = false;
		bool        m_LinkSelHasSelection = false;  // persists after release
		std::string m_LinkSelPhrase;                // the selected phrase

		// Ask AI (M50) — app-wide offline AI facade.
		AIService m_AIService;
		bool      m_ShowAskAI = false;
		char      m_AskAIBuf[256] = {};
		AIAnswer  m_AskAIAnswer;

		// Spatial popup (M51): windows opened by a globe click cascade from
		// the clicked screen point.
		bool  m_PlaceAtClick = false;
		float m_ClickScreenX = 0.0f, m_ClickScreenY = 0.0f;

		// Anchored windows (M54): info windows dock to fixed on-screen slots
		// so they can never be dragged out of the app. Persisted.
		bool m_AnchorWindows = true;

		// Event tree / relation network (M55/M56): what is happening at the
		// current year and how it all connects.
		bool m_ShowChronicle  = false;
		int  m_ChronicleTol   = 100;   // ± years around the current year
		int  m_ChronicleView  = 1;     // 0 = drill-down tree, 1 = network
		int  m_RelFocus       = 3;     // 0 empires, 1 people, 2 events, 3 everything

		// Game menu (M42) — ESC-toggled, WoW-style. Also opened by the
		// bottom-right launcher button. Root page is buttons-only; Settings
		// and Soundtrack are detail pages you click into (M47).
		enum class MenuPage {
			Root, Settings, Soundtrack,
			// Settings sub-pages (M68): each category gets its own screen.
			SettingsLanguage, SettingsDisplay, SettingsData
		};
		bool     m_ShowGameMenu = false;
		MenuPage m_MenuPage     = MenuPage::Root;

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
		std::vector<std::string> m_ReaderHistory;   // back stack (M58)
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
