#pragma once

#include <Hazel.h>
#include <atomic>
#include <cstdint>
#include <thread>
#include <utility>
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>

#include "RegionDatabase.h"
#include "EventDatabase.h"
#include "MapProjection.h"
#include "WikipediaClient.h"
#include "GlobeView.h"
#include "CoastlineLoader.h"
#include "OrbitCamera.h"
#include "GlobeRenderer.h"
#include "TileGlobe.h"
#include "CityDatabase.h"
#include "CitiesFineLoader.h"
#include "FoundingEnricher.h"
#include "CountryDatabase.h"
#include "AdminDatabase.h"
#include "PersonDatabase.h"
#include "OpenUrl.h"
#include "SimilarityIndex.h"
#include "PlateDatabase.h"
#include "NotesStore.h"
#include "LlmAskClient.h"
#include "ConceptLens.h"
#include "../story/StoryPlayer.h"   // M175: decoupled geo-temporal story module
#include "Console.h"
#include "MusicPlayer.h"
#include "WorldDataBootstrap.h"
#include "WorldEnrichment.h"
#include "SearchHub.h"
#include "SearchIngest.h"
#include "Elements.h"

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

		void RenderGlobe();
		void DrawGlobeLabels();    // city name labels projected onto the globe
		void DrawCountryLabels();  // resident modern-country name labels (teal)
		void DrawGeoLabels();      // continent + ocean names (far-zoom LOD tier)
		void DrawAdminLabels();    // province/state names (mid-zoom LOD tier)
		int  CityMinScore() const;   // min city "score" to show, by zoom level
		// LOD cross-fade: 1 inside [lo,hi], fading to 0 across `fade` on each
		// side (0 beyond). Lets the active tier read solid while neighbours ghost.
		static float TierAlpha(float dist, float lo, float hi, float fade);
		static int CityScore(const City& c);   // importance = pop, capitals boosted
		void DrawCountryFacts(const Country& c);   // categorized present-day facts

		// Navigation: replace the current selection, remembering the previous
		// one so the Back button can return. `pushHistory=false` is used when
		// restoring from the history itself.
		void NavigateTo(const Civilization& civ, int year, bool pushHistory = true);
		void NavigateBack();

		// Select an event by index into m_Events.All(): opens the Event window,
		// jumps the year, and flies the globe camera to the event's location.
		void SelectEvent(int eventIndex, bool pushHistory = true);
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

		// Offline digest of the Ask-AI materials bracket: pairwise time
		// overlap, distance, shared themes, similarity scores. It is the
		// grounding context of the Ask AI conversation (M141).
		std::string ComposeComparisonAnalysis() const;

		// M130: the AI's globe tool (an MCP-style single-turn tool call). The
		// model appends [[VIZ]] {"viz":[...]} after its prose; the app resolves
		// every target to REAL coordinates (local DBs first, Wikidata funnel
		// for the misses) and draws marks / links / fly-tos / year jumps.
		struct VizMark
		{
			std::string Target;
			LatLon Loc{ 0.0f, 0.0f };
			bool   HasLoc = false;
			bool   Fly    = false;    // fly the camera when resolved
			float  Size   = 0.6f;     // 0 == invisible (pure fly-to)
			int    Color  = 0;        // 0 gold, 1 blue, 2 red, 3 teal
			std::string Note;
		};
		struct VizLink
		{
			std::string From, To;
			LatLon A{ 0.0f, 0.0f }, B{ 0.0f, 0.0f };
			bool   HasA = false, HasB = false;
			int    Color = 0;
			std::string Note;
		};
		std::vector<VizMark> m_VizMarks;
		std::vector<VizLink> m_VizLinks;
		bool              m_ShowVizOverlay = true;
		std::thread       m_VizThread;          // grounds unresolved targets
		std::atomic<bool> m_VizCancel{ false };
		HttpAbortSlot     m_VizHttp{ nullptr };
		std::string ApplyVizDirectives(std::string text);   // parse + execute
		bool ResolveEntityPoint(const std::string& name, LatLon& out) const;
		void ResolveVizTargets();                // async Wikidata pass
		void ApplyVizCoord(const std::string& title, const LatLon& loc);

	private:
		// Camera: orthographic 2D for flat map, perspective orbit for globe.
		Hazel::OrthographicCameraController m_CameraController;
		OrbitCamera                        m_OrbitCamera;

		// Map quad texture.
		Hazel::Ref<Hazel::Texture2D> m_WorldMapTexture;

		// Terrain base layer (M61): equirectangular earth wrapped onto the
		// globe as textured sphere patches. Overlays draw on top unchanged.
		Hazel::Ref<Hazel::Texture2D> m_EarthTexture;
		Hazel::Ref<Hazel::Texture2D> m_NightTexture;   // M83: city lights (optional)
		Hazel::Ref<Hazel::Texture2D> m_CloudTexture;   // M83: clouds (optional)
		bool m_ShowTerrain = true;
		bool m_ShowCityLabels = true;   // M82: city name labels on the globe
		bool m_ShowCountryLabels = true;   // M88: resident modern-country labels
		bool m_ShowAdminLabels = true;     // M90: province/state labels (mid-zoom)
		std::string m_SelectedCountryName; // M88: country picked by nearest click
		bool m_ShowClouds = true;       // M83: cloud layer toggle

		// M81: textured, per-pixel-lit globe (real Earth photo on a GPU sphere).
		// Falls back to the procedural shaded-ocean globe if the shader/texture
		// can't build. m_UseGpuGlobe lets the user turn the GPU path off from
		// Settings (e.g. on a weak GPU) without touching code.
		GlobeRenderer m_Globe;
		// M163: streamed ESRI satellite-imagery layer (close-zoom detail).
		TileGlobe     m_TileGlobe;
		bool          m_ShowSatellite = false;   // M163 REVERTED: satellite off
		bool m_UseGpuGlobe = true;

		// Self-provisioning world data (M65): downloads terrain + country
		// borders in the background on first launch, hot-loads when ready.
		WorldDataBootstrap m_Bootstrap;

		// World enrichment (M67): once borders exist, fetches Wikipedia
		// summaries (EN + 中文) + related-polity mentions for every
		// uncurated polity, caches them to disk, and hot-applies to the DB.
		WorldEnrichment m_Enrichment;
		// M155: the 3.75MB enrichment cache is PARSED on a worker thread, then
		// APPLIED to the region DB in bounded chunks on the main thread (apply
		// mutates shared state, so it must stay single-threaded). Keeps the
		// loading screen from freezing on the biggest file.
		std::thread                               m_EnrichCacheThread;
		std::atomic<bool>                         m_EnrichCacheReady{ false };
		std::vector<EnrichmentEntry> m_EnrichCache;
		size_t                                    m_EnrichCacheAt = 0;
		bool                                      m_EnrichCacheStarted = false;
		bool                                      m_EnrichCacheDone = false;
		void BeginEnrichmentCacheAsync();
		void PumpEnrichmentCache();

		// M155: regions_world.geojson is 3.1MB and yaml-cpp needs ~13s to parse
		// it (per-coordinate node access). Parse it on a WORKER thread into a
		// temp DB (touches only the file), then Merge into the live DB on the
		// main thread once ready - so the loading screen never blocks on it.
		RegionDatabase      m_RegionWorldTmp;
		std::thread         m_RegionWorldThread;
		std::atomic<bool>   m_RegionWorldReady{ false };
		bool                m_RegionWorldStarted = false;
		bool                m_RegionWorldMerged  = false;
		void BeginRegionWorldAsync();
		void PumpRegionWorld();

		// M161: the ingest layer (search + concept-lens records) is parsed off
		// the main thread and merged on it by PumpIngest, so a growing library
		// never freezes the loading screen.
		CityDatabase        m_IngestCitiesTmp;
		EventDatabase       m_IngestEventsTmp;
		PersonDatabase      m_IngestPeopleTmp;
		std::thread         m_IngestThread;
		std::atomic<bool>   m_IngestReady{ false };
		bool                m_IngestStarted = false;
		bool                m_IngestMerged  = false;
		void BeginIngestAsync();
		void PumpIngest();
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
		int  m_LoadStep     = 0;   // M155: staged loader progress (0..6)
		void LazyInit();

		// M70: window display mode (0 borderless FS / 1 maximized / 2 small).
		int  m_DisplayMode = 0;
		void ApplyDisplayMode(int mode);

		// M71/M75: in-app AI settings page (provider, key, model, base URL).
		int  m_AiProviderIdx   = 0;   // 0 anthropic, 1 openai, 2 openai-compat
		char m_AiKeyBuf[512]   = {};
		char m_AiModelBuf[128] = {};
		char m_AiBaseUrlBuf[512] = {};
		// M121: local small model (Ollama / LM Studio / llama.cpp server).
		bool m_AiUseLocal = false;
		char m_AiLocalEndpointBuf[256] = {};
		char m_AiLocalModelBuf[128]    = {};
		std::vector<std::string> m_LocalModelList;   // fetched from the server
		void OpenAiSettings();          // prefill buffers from current config
		void SaveAiSettings();          // write config + recreate the client
		void TestAiConnection();        // fire a tiny request, report status
		void FetchLocalModels();        // M121: ask the local server for models
		// Apply the on-disk cache, then (if auto-enrich is on, or force=true)
		// kick off the background worker. Idempotent: no-ops if already running
		// or nothing needs enriching.
		void StartEnrichment(bool force = false, bool applyCache = true);

		// Data.
		RegionDatabase m_Regions;
		EventDatabase  m_Events;
		CityDatabase   m_Cities;
		// M162: high-zoom "fine" layer (GeoNames cities1000, ~144k villages).
		// Lazy-loaded the first time the camera zooms in close; drawn only there.
		std::vector<FinePlace> m_FineCities;
		bool m_FineLoaded = false;
		bool m_FineTried  = false;
		// M164: runtime Wikidata founding-year enrichment (background + cache).
		FoundingEnricher m_Enricher;
		bool m_EnrichKicked = false;
		CountryDatabase m_Countries;   // M85: present-day country facts
		AdminDatabase  m_Admin1;       // M90: provinces/states (mid-zoom tier)
		PersonDatabase m_People;
		std::vector<Coastline> m_Coastlines;
		// M80: land fill. Each coastline ring is ear-clipped once (in LazyInit)
		// into a flat triangle list (3 LatLon per tri) so the continents can be
		// filled as shaded land on top of the ocean sphere.
		std::vector<std::vector<LatLon>> m_LandTris;

		// Tectonic plates layer (M39): today's boundaries + deep-time drift.
		std::vector<TectonicPlate> m_Plates;
		bool  m_ShowPlates = false;   // M91: off by default — the plate outlines
		                              // clutter the globe; toggle on in the panel.
		float m_DriftMa    = 0.0f;   // 0 = present day; >0 = Ma ago (ghost layer)

		// M22/M23/M24 UI state — search, comparison basket, login/profile.

		int m_IngestCount = 0;            // records currently in the ingest layer

		// M101 — a remote hit the user opened or compared. m_RemoteHits is wiped
		// by the next query, so anything the Information window or the comparison
		// basket still points at must be copied out and kept alive here.
		std::vector<SearchHit> m_PinnedHits;
		std::string            m_SelectedHitName;   // web entity shown in Information

		void PinHit(const SearchHit& h);            // copy in, de-duped by title

		// M102: badge + edit controls for an ingested record. Draws nothing for
		// curated data — those are read-only in the app by construction.
		// `id` scopes the ImGui widget IDs.
		void DrawProvenance(const Provenance& prov, IngestFile file,
		                    const std::string& name, const char* id);

		// Deletion is DEFERRED to end-of-frame. The info windows hold references
		// into the databases (`const HistoricalEvent& ev = ...`), so erasing the
		// record mid-draw would dangle them. We record the request and apply it
		// once every window has finished drawing.
		struct PendingRemove
		{
			bool        Active = false;
			IngestFile  File   = IngestFile::Cities;
			std::string Name;
		};
		PendingRemove m_PendingRemove;
		void ApplyPendingRemove();

		// M102: AI key prompt. Ticking the AI channel with no key configured
		// opens this instead of silently doing nothing.
		// NOTE: distinct from m_AiKeyBuf above, which belongs to the Settings
		// page and may hold a key the user is mid-edit. This modal must not
		// clobber it.
		bool m_ShowAiKeyModal   = false;
		char m_AiKeyModalBuf[512] = {};
		void DrawAiKeyModal();
		// Rebuild the LLM client + search hub after the key changes.
		void ReloadAiClients();

		// M103 — entity extraction from the article currently in the Reader.
		// The LLM picks the entities; Wikidata supplies every fact.
		void ExtractFromReader();

		// M104: run the current remote hits through the Wikidata grounding pass,
		// then optionally persist. `thenSave` mirrors the "Save to disk" tick.
		void GroundRemoteHits(bool thenSave);
		// Persist whatever in m_RemoteHits is currently persistable.
		void SaveRemoteHits();

		// M106 — the current-affairs analysis loop (see EventAnalysis.h).
		// Horizontal: countries involved in one affair, with strength + role.
		// Vertical: each country's historical cause-and-effect chain into it.
		// Every grounded node inherits Save-to-disk, so analysis feeds the
		// ingest layer and the ingest layer feeds the next analysis — the loop.
		bool        m_AnalysisBusy = false;
		std::string m_AnalysisStatus;
		char        m_AnalysisTopicBuf[256] = {};
		int         m_ChainCountryIdx = -1;   // whose chain is in flight (-1 none)
		std::vector<int> m_ChainQueue;        // pending "Trace all" chain jobs
		uint64_t    m_AnalysisGen = 0;        // stale-callback discard (like tokens)
		bool        m_ShowAnalysisViz  = true; // arcs + rings on the globe
		// M122: how the analysis is presented — 0 relation arcs (classic),
		// 1 camps (two-sided confrontation heat), 2 measures (the two sides'
		// dated actions in parallel columns, trade-war style).
		int         m_AnalysisViewMode = 0;
		// -1 = horizontal arcs; -2 = the affair's own Wikidata causal chain
		// (M107); >= 0 = that country's chain.
		int         m_AnalysisChainSel = -1;
		void RunAnalysis(const std::string& topic);
		void RunChainFor(int countryIdx);     // vertical pass for one country

		// M136: the Analyze BRACKET — the analysis engine's Simiducer-style
		// collection. Every "Analyze" click (Information window, studybar,
		// Deepen) files its topic here (deduped), opens the standalone
		// Analysis window, and each entry keeps its finished result, so
		// flipping between collected analyses is instant and nothing is
		// lost when a new topic is analyzed.
		int  m_AnalyzeSel = -1;         // bracket entry m_AnalysisResult belongs to
		void StashCurrentAnalysis();    // save m_AnalysisResult into its entry
		// M138: the bracket REMEMBERS — topics and finished results persist
		// to assets/data/analysis_history.yaml (loaded in LazyInit, written
		// after every finished analysis / chain batch, on removals, on exit).
		// M139: the YAML emit + disk write run on their own worker thread —
		// a large history was hitching the UI on every completion.
		void SaveAnalyzeBracket();
		void LoadAnalyzeBracket();
		std::thread m_HistThread;   // reaped before each save and in OnDetach
		// M137: the bracket is its OWN window, separate from the Analysis
		// (result) window — collection on one surface, information on the
		// other, like the Simiducer's basket-vs-answer split.
		bool m_ShowAnalyzeBracket = false;

		// M142: ambient HORIZONTAL / VERTICAL relations of the current
		// selection — the data layer's own association, no analysis run
		// needed. Horizontal = same-era neighbours across the four
		// categories (civilization / city / person / event), weighted by
		// time + distance (+ TF-IDF similarity for events). Vertical = the
		// element's own timeline: what led up to it and what followed.
		// Shown in the Information window; drawn on the globe as category-
		// coloured spokes + a gold time chain.
		struct ElemRef
		{
			ElementCategory Cat = ElementCategory::Unclassified;
			std::string Name;
			int         Year = INT_MIN;
			LatLon      Loc{ 0.0f, 0.0f };
			bool        HasLoc = false;
			int         EventIndex = -1;   // when Cat == Event
			float       Weight = 0.0f;
		};
		std::vector<ElemRef> m_RelHorizontal;   // same era, all categories
		std::vector<ElemRef> m_RelBefore;       // vertical: leading up to it
		std::vector<ElemRef> m_RelAfter;        // vertical: following it
		std::string m_RelKey;                   // focus fingerprint (rebuild gate)
		LatLon      m_RelFocusLoc{ 0.0f, 0.0f };
		bool        m_RelFocusHasLoc = false;
		bool        m_ShowRelViz = true;
		void RefreshElementRelations();         // rebuild when the focus changed
		void NavigateToElem(const ElemRef& e);  // click a relation row

		// M127: two-sided evidence — the affair's "left vs right", split
		// along the user's intent, every claim grounded via Wikidata.
		bool        m_PerspBusy    = false;
		bool        m_ShowPersp    = false;   // the Perspectives window
		bool        m_ShowAnalysisWin = false; // M134: the Analysis window
		bool        m_ShowPerspViz = true;    // evidence rings/arcs on the globe
		char        m_PerspIntentBuf[192] = {};
		std::string m_PerspTopic;             // last judged topic (re-judge)
		std::string m_PerspStatus;
		void RunPerspectives(const std::string& topic);
		void PumpChainQueue();                // start the next queued chain, if any
		void DrawAnalysisInfo();              // M108: result body, in Information
		// M114: compact person card, rendered in the Information window when a
		// person is the active selection (the Biography window stays richer).
		void DrawPersonInfo(const HistoricalPerson& p);
		// M115: compact event card, rendered in the Information window when an
		// event is selected and no higher layer (civ/country/city/person) is.
		void DrawEventInfoCard(const HistoricalEvent& ev);

		// M108 — the analysis result as the ACTIVE SELECTION: shown in the
		// Information window like any civ / hit. (M112: the Analysis tab is
		// gone; the Information window is the only result surface.)
		bool m_AnalysisSelected = false;
		void SelectAnalysis(bool pushHistory = true);   // clears peers, selects the analysis

		// M107 — the pure-data Web pipeline (wikilinks + Wikidata claims; see
		// WebEntityGraph.h). Needs no API key; results land in the SAME
		// m_AnalysisResult and the same globe overlay.
		int  m_AnalysisSource = 1;            // 0 = Web data (no AI), 1 = AI judgement (default: the deep answer needs the LLM)
		void RunWebAnalysis(const std::string& topic);
		// Route a topic to the selected pipeline (Deepen buttons use this).
		void RunAnalysisDispatch(const std::string& topic, bool autoFile = false);

		// M107 — Reader entity annotation: the web pipeline run over the open
		// article; recognized entity phrases are coloured by kind inside
		// DrawLinkedText and click-navigate to the entity.
		struct ReaderEntity
		{
			SearchHit                Hit;
			std::vector<std::string> Tokens;   // lowercase title tokens
		};
		std::vector<ReaderEntity> m_ReaderEntities;
		// first lowercase token → indices into m_ReaderEntities (longest first)
		std::unordered_map<std::string, std::vector<int>> m_ReaderEntityIndex;
		bool        m_AnnotateBusy = false;
		std::string m_AnnotateStatus;
		std::string m_AnnotatedTitle;         // which article the index belongs to
		void AnnotateReader();                // run the web pipeline on the Reader article
		void ClearReaderEntities();

		// Fire the Web/AI channels for the current query. No-op when neither is
		// ticked, or when the query is unchanged and results are already in hand.
		void RunRemoteSearch(const std::string& query);
		// Draw the remote (Web/AI) result rows beneath the local matches.
		void DrawRemoteResults();
		// Jump the globe to a hit and select it if it maps to a real entity.
		void NavigateToHit(const SearchHit& h);
		// M101: `Web` covers any remote hit (Wikipedia / Google / AI). It is
		// resolved out of m_PinnedHits rather than the databases, because a web
		// result need not exist locally — that is the whole point of the channel.
		enum class BasketKind { Civ, Evt, Cty, Cnt, Per, Web };
		struct BasketItem
		{
			BasketKind  Kind;
			std::string Name;
		};
		std::vector<BasketItem> m_Basket;
		// M141: every "+ Ask AI" goes through here — dedup by kind+name and
		// pop the Ask AI window so the user sees the collection grow.
		void AddToAskBasket(BasketItem item);
		// M142: the deep answer behind 发展 / 询问AI — one rich LLM answer that
		// connects the subject's key related elements. It writes no data: the
		// elements and relations already live on disk and in the app.
		void RunDeepDive(const std::string& subject);
		std::string m_ProfileName;
		bool        m_ShowLoginModal = true;

		// External info sources. Defaults = offline stubs.
		Hazel::Scope<WikipediaClient> m_Wiki;

		// M71: real-LLM (Anthropic) Ask AI. Null/unconfigured → Ask AI falls
		// back to the offline AIService. Answer = offline retrieval (EventRefs +
		// context) grounded prose from the model.
		Hazel::Scope<LlmAskClient>    m_LlmAsk;
		// Run an Ask-AI query: offline retrieval now, then (if configured) an
		// async grounded LLM answer that replaces the prose when it lands.
		// (Ask-AI async state lives next to the other FetchState members below.)
		void RunAsk(const std::string& query);

		// UI / interaction state.
		int          m_Year       = 1500;        // current "now" on the timeline
		int          m_YearMin    = -10000;   // M164 Step 3: cover ancient sites (Gobekli Tepe ~-9500)
		int          m_YearMax    =  2025;
		bool         m_ShowOverlays = true;      // draw active-region outlines
		// DB rebuild step 1: strip the map to cities only. When true, the
		// historical semantic layers (regions/civilizations, events, persons)
		// and the search-ingest layer are NOT loaded (dormant, not deleted),
		// their element-list tabs are hidden, and every city shows regardless of
		// the timeline year. Flip to false to restore the full multi-layer app.
		bool         m_Step1CitiesOnly = true;
		char         m_CityFilter[128] = "";   // M162: Cities-list search box
		std::optional<LookupResult> m_Selected;  // last clicked civ + snapshot
		LatLon       m_LastClickLatLon = { 0.0f, 0.0f };
		bool         m_HasLastClick    = false;
		std::string  m_SelectedCityName;   // "" when no city under the click
		std::string  m_SelectedPersonName; // "" when no biography open
		int          m_SelectedEventIndex = -1;  // -1 when no event window open
		std::string  m_LastTopSubject;           // M178: top/bottom (entity/concept) sync

		// Similarity engine (built once after events load).
		SimilarityIndex m_Similarity;

		// Playback state.
		bool         m_Playing       = false;
		float        m_PlaySpeed     = 25.0f;    // years per second
		bool         m_Loop          = true;
		float        m_FractionalYear = 0.0f;    // sub-frame accumulator

		// Fetch UI state (Wikipedia).
		enum class FetchState { Idle, Loading, Loaded, Failed };

		// M143: AI deep answer — ONE grounded explanation that connects the
		// clicked element's key related elements (already in the knowledge
		// base) into a deep, sectioned reading. Uses the kept AI config.
		std::string m_DeepSubject;
		std::string m_DeepAnswer;
		std::string m_DeepError;
		FetchState  m_DeepState = FetchState::Idle;
		uint64_t    m_DeepToken = 0;
		void RunDeepAnswer(const std::string& subject);
		void DrawDeepAnswerInline(const std::string& subject);

		// M144: on-demand Wikipedia body for the info card — the full article
		// fetched once per element (cached), shown collapsed to an intro by
		// default with a "show more" toggle. Replaces the bare one-line snippet.
		std::unordered_map<std::string, std::string> m_WikiBody;     // name -> full text ("" = none)
		std::unordered_set<std::string>              m_WikiPending;  // names being fetched
		std::unordered_set<std::string>              m_WikiExpanded; // names showing full text
		// M164: wiki cache key = name + UI language, so switching zh<->en re-fetches
		// instead of showing the stale cached (wrong-language) article.
		std::string WikiKey(const std::string& name) const;
		void DrawWikiBody(const std::string& name);

		// M150: Concept Lens - turn any concept into a compact structured view
		// (one-line essence + chronological timeline + relation tree). Grounded
		// on the fetched Wikipedia body, AI may add flagged (unverified) facts.
		ConceptGraph m_Concept;
		FetchState   m_ConceptState = FetchState::Idle;
		std::string  m_ConceptError;
		uint64_t     m_ConceptToken = 0;
		bool         m_ShowConcept  = false;
		int          m_ConceptTab   = 0;          // 0 = timeline, 1 = relations
		std::string  m_ConceptPending;            // drill-in target (applied after draw)
		char         m_ConceptInput[128] = { 0 }; // free-text concept box
		// M168: in-lens category focus - re-scope the current geographic subject
		// (m_ConceptBase) by a typed category (e.g. "philosophers").
		char         m_ConceptRefine[128] = { 0 };
		std::string  m_ConceptBase;               // geographic base for refine
		std::string  m_ConceptRefinePending;      // deferred scoped re-run
		std::vector<std::string> m_ConceptHistory; // M177: concept drill-in back-stack
		std::string  m_ConceptBackPending;         // M177: deferred "go back one concept"
		void RunConceptLens(const std::string& subject, bool asBase = true, bool pushHistory = true);
		// M173: Study guide tab - separate deeper AI generation (phased narrative).
		void RunStudy(const std::string& subject);
		std::vector<StudyPhase> m_Study;
		FetchState   m_StudyState   = FetchState::Idle;
		uint64_t     m_StudyToken   = 0;
		std::string  m_StudySubject;   // subject the current m_Study was built for
		// M174: Compare tab - reference-class benchmark (separate AI call).
		void RunCompare(const std::string& subject);
		CompareResult m_Compare;
		FetchState   m_CompareState   = FetchState::Idle;
		uint64_t     m_CompareToken   = 0;
		std::string  m_CompareSubject;

		// M175: geo-temporal story playback (decoupled src/story module). The
		// player owns the beats; these three track the async generation.
		void RunStory(const std::string& subject);
		story::StoryPlayer m_Story;
		FetchState   m_StoryState   = FetchState::Idle;
		uint64_t     m_StoryToken   = 0;
		std::string  m_StorySubject;
		void IngestConceptTimelineToEvents();   // M158: bg wiki-verify timeline -> Events list
		void IngestConceptPeople();             // M166: bg wiki-verify person nouns -> People list
		void IngestConceptCountries();          // M167: bg wiki-verify country nouns -> Countries
		void DrawConceptWindow();

		// M156: a timeline milestone opens a SEPARATE "Info" window (the full
		// name-based tool set), summoned like the first-layer Information window
		// but without disturbing it. Milestones are AI text, so no map/street
		// buttons (they have no coordinates).
		bool        m_ShowMilestoneInfo = false;
		std::string m_MilestoneName;
		std::string m_MilestoneDate;
		std::string m_MilestoneSummary;
		void DrawMilestoneInfoWindow();

		// In-app console (M159) - decoupled module (see Console.h). A
		// rebindable hotkey toggles it; app commands are injected in
		// SetupConsoleCommands(). Log/input/registry live in the Console.
		Console m_Console;
		int     m_ConsoleHotkey    = Hazel::Key::GraveAccent;  // rebindable in Settings
		bool    m_ConsoleRebinding = false;                    // Settings capture flag
		void SetupConsoleCommands();

		// Soundtrack (M43) - backend-agnostic player (see MusicPlayer.h). Same
		// as before: a menu sub-page + a compact bottom-left music bar.
		std::unique_ptr<MusicPlayer> m_Music;
		bool m_ShowMusicBar = true;
		// recursive relation-tree render (expands the edge list from a root)
		void DrawConceptNode(const std::string& name, int depth,
		                     std::vector<std::string>& path);

		// Ask-AI async state (M71): the LLM answer arrives after the offline one.
		FetchState            m_AskState = FetchState::Idle;
		std::atomic<uint64_t> m_AskToken{ 0 };
		bool                  m_AskFromCache = false;

		// AI country facts (M86): categorized present-day facts, generated on
		// demand and cached in-memory (LlmAskClient disk-caches the raw reply).
		std::atomic<uint64_t> m_FactsToken{ 0 };

		// AI-settings "Test connection" state (M71).
		FetchState            m_AiTestState = FetchState::Idle;
		std::string           m_AiTestMsg;
		std::atomic<uint64_t> m_AiTestToken{ 0 };

		// M121: local-model list fetch state (Settings page picker).
		FetchState            m_LocalModelsState = FetchState::Idle;
		std::string           m_LocalModelsMsg;

		// M142: the AI TIDY pass — the classification pipeline's janitor.
		// Everything acquired that could not be persisted sits in the pending
		// queue (SearchIngest::PendingPath); this pass grounds each item via
		// the Wikidata funnel, lets the AI pick a CATEGORY for what the
		// ontology couldn't type (judgement only — facts stay Wikidata's),
		// and promotes whatever became persistable into the four category
		// files. Standard background-task quartet.
		std::thread        m_TidyThread;
		std::atomic<bool>  m_TidyCancel{ false };
		HttpAbortSlot      m_TidyHttp{ nullptr };
		FetchState         m_TidyState = FetchState::Idle;
		std::string        m_TidyMsg;
		int                m_PendingCount = 0;   // queue size (Settings/Data)
		void RunTidyUp();
		void StopTidyUp();

		// M129/M141: m_CmpSig fingerprints the materials bracket — when it
		// changes, the Ask AI conversation starts a fresh thread.
		std::string           m_CmpSig;

		// M135/M141: Ask AI is a CONVERSATION. The AI keeps the thread
		// over the chosen materials — follow-up questions carry the whole
		// transcript — and every reply may redraw the globe ([[VIZ]]), so
		// dialogue and visualization advance together. A basket change starts
		// a fresh thread (the materials ARE the subject).
		struct CmpChatMsg
		{
			bool        FromUser = false;
			std::string Text;
		};
		std::vector<CmpChatMsg> m_CmpChat;
		// Stale-callback discard: a cleared / restarted conversation must not
		// receive the reply of the one it replaced (same token pattern as the
		// other async paths).
		std::atomic<uint64_t>   m_CmpToken{ 0 };

		// AI event generation (M72): generate structured events for a civ, then
		// validate + place them against the region data, merge, and persist.
		FetchState            m_GenState = FetchState::Idle;
		std::atomic<uint64_t> m_GenToken{ 0 };
		std::string           m_GenMsg;
		std::string           m_GenCiv;   // which civ the current job is for
		void GenerateEventsFor(const Civilization& civ);
		void WriteAiEventsFile() const;   // persist FromAi events to events_ai.geojson

		// AI person generation (M73), mirroring the event path.
		FetchState            m_GenPState = FetchState::Idle;
		std::atomic<uint64_t> m_GenPToken{ 0 };
		std::string           m_GenPMsg;
		std::string           m_GenPCiv;
		void GeneratePersonsFor(const Civilization& civ);
		void WriteAiPersonsFile() const;  // persist FromAi people to persons_ai.geojson

		// Current-events pipeline (M74): fetch Wikipedia Current Events → LLM
		// structuring → globe, on its own background thread.
		std::thread           m_CurEvThread;
		std::atomic<bool>     m_CurEvCancel{ false };
		HttpAbortSlot         m_CurEvHttp{ nullptr };
		FetchState            m_CurEvState = FetchState::Idle;
		std::atomic<uint64_t> m_CurEvToken{ 0 };
		std::string           m_CurEvMsg;
		void FetchCurrentEvents();        // start the pipeline
		void StopCurrentEvents();         // abort + join (shutdown / restart)
		void WriteCurrentEventsFile() const;

		// AI event briefing state (parallel to Wikipedia).
		std::atomic<uint64_t> m_AIToken{ 0 };

		// Ask AI → Notes: the user's own thoughts appended to the saved
		// conversation (M60/M141).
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
		bool      m_ShowAskAI = false;
		char      m_AskAIBuf[256] = {};

		// M154: single info surface. Whatever the user explicitly clicks OWNS
		// the Information window (no second pop-up). InfoFocus records what was
		// clicked; Auto = a bare map click, let the abstraction priority decide.
		enum class InfoFocus { Auto, Civ, Event, Person, City };
		InfoFocus m_InfoFocus = InfoFocus::Auto;

		// Spatial popup (M51): windows opened by a globe click cascade from
		// the clicked screen point.
		bool  m_PlaceAtClick = false;
		float m_ClickScreenX = 0.0f, m_ClickScreenY = 0.0f;

		// Anchored windows (M54): info windows dock to fixed on-screen slots
		// so they can never be dragged out of the app. Persisted.
		bool m_AnchorWindows = true;

		// M143: People tab kind filter — 0 all, 1 individuals only, 2 orgs only.
		int  m_PeopleKindFilter = 0;

		// Relation-network tuning (M55/M56). M133: the standalone Event tree
		// window is gone — the studybar button runs the ANALYSIS engine now.
		int  m_ChronicleTol   = 100;   // ± years around the current year
		int  m_ChronicleView  = 1;     // 0 = drill-down tree, 1 = network
		int  m_RelFocus       = 3;     // 0 empires, 1 people, 2 events, 3 everything

		// Game menu (M42) — ESC-toggled, WoW-style. Also opened by the
		// bottom-right launcher button. Root page is buttons-only; Settings
		// and Soundtrack are detail pages you click into (M47).
		enum class MenuPage {
			Root, Settings, Soundtrack,
			// Settings sub-pages (M68): each category gets its own screen.
			SettingsLanguage, SettingsDisplay, SettingsData, SettingsAI
		};
		bool     m_ShowGameMenu = false;
		MenuPage m_MenuPage     = MenuPage::Root;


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

		// Navigation history (Back button). M117: the stack can restore ANY
		// selection kind the Information window shows - not only civilizations.
		// One entry = one "what was selected + which year" snapshot.
		struct NavEntry
		{
			enum class Target { None, Civ, Person, Event, City, Country, Hit, Analysis };
			Target      Kind = Target::None;
			std::string Name;          // civ / person / city / country / hit / event name
			std::string Aux;           // Country entries: the city that came with it
			int         EventIndex = -1;
			int         Year = 0;
		};
		std::vector<NavEntry> m_NavHistory;
		NavEntry CaptureNav() const;   // M117: snapshot the current selection
		void     PushNav();            // M117: push snapshot (skips None + duplicates)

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
