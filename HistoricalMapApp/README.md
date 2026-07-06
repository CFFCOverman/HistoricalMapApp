# HistoricalMapApp

**Created by Xuhao Chao & JiaKang Zhang.**

An interactive 3D history globe on the **Hazel** engine (TheCherno). Log in,
spin the planet like Google Earth, click any civilization / event / city
to inspect it, add items to a comparison basket, and watch history unfold
as the year slider auto-advances.

## The final product vision

The user goal, restated:

> A 3D globe you can log into, drag and zoom around, with terrain and
> street views. Cities are pinned; events on those cities filter by
> timeline; as time advances, events change. The app is educational —
> it helps users **compare similarities and differences** between
> historical events. Keywords in the information feed are clickable and
> link to related items across the globe. Think Excel, but a 3D globe
> instead of a spreadsheet, driven by the user's curiosity.

Everything that fits inside a native C++/Hazel app ships here. Everything
that needs a real backend or a real terrain-tile / street-view service
is scaffolded so you can plug the real thing in without changing the
UI code. See **Going full-fidelity** at the bottom for the plug points.

## What ships in this build

### Data
- **13 civilizations** with time-varying polygon borders (multi-snapshot,
  multi-polygon). `assets/data/regions.geojson`.
- **~45 historical events** at real lat/lon with descriptions.
  `assets/data/events.geojson`.
- **30 cities** — ancient and modern hubs, with keywords for cross-linking.
  `assets/data/cities.geojson`.
- **16 person biographies** with full life stories, timelines, and native
  names (Qin Shi Huang 秦始皇, Alexander, Caesar, Augustus, Cyrus, Ashoka,
  Genghis Khan, Confucius, Buddha, Cleopatra, Constantine, Suleiman, Peter
  the Great, Napoleon, Kublai Khan, Gandhi). `assets/data/persons.geojson`.
- **10 continent coastlines** on the globe. `assets/data/coastlines.geojson`.

### The 3D globe (M20)
- Perspective `OrbitCamera` — right-drag orbits, mouse wheel zooms,
  clicking a civ eases the camera in to distance ≈ 130. Camera-facing
  disc behind the sphere occludes back-side geometry.
- All geometry is real 3D world space; Renderer2D projects with the
  perspective matrix.
- Coastlines, graticule, polygon outlines, event pulses, city pins, click
  marker all render as billboards or great-circle arcs.

### Animations
- Smooth ease toward `SetTargetYaw/Pitch/Distance` (exponential curve).
- Idle auto-rotation after 3 seconds of no input (3°/sec).
- Selected civ outline pulses at 3.5 Hz.
- Event markers pulse at 5 Hz brighter as the year approaches.

### Login + local profile (M24)
- On first launch a modal asks for a display name. Skip = "Guest".
- Sign-out button on the Controls window.
- Profile name + Favorites persist to `assets/data/session.yaml`.

### Global search (M22)
- Search box at the top of Controls. Substring-matches across civilization
  names + summaries, event names + descriptions + civ names, and city
  names + descriptions.
- Match rows are clickable — each one flies the camera to the target and
  selects it in the Information window.

### Comparison basket (M23) — "Excel in 3D"
- Any civ, event, or city has an **Add to comparison** button.
- **Show comparison** opens a floating window with a side-by-side table:
  Type, Time, Description, Keywords/Mentions across every item.
- Basket persists across the session (Empty resets it).

### Keyword cross-linking (M22)
- Every civ has a `mentions` array in the GeoJSON; every city has a
  `keywords` array.
- These render as colored chips under the item description. Click a chip
  and:
  - If it matches a civ name → fly-to that civ and select it.
  - Otherwise → drop the keyword into the search box for a full sweep.

### Favorites (M24)
- Favorite / Unfavorite button on the Information window.
- Persists across sessions.

### Two-window UI (M14)
- **Controls** — profile strip, search, comparison shortcut, year slider,
  playback, active civ list.
- **Information** — the selected civ's summary, mention chips, nearby
  events, AI briefing, Wikipedia fetch, comparison / favorite controls.
- **Comparison** — the side-by-side table (M23).
- **City** — dedicated pane when a city is selected.
- **HUD** — big BCE/CE year at top-center.
- Each is a normal ImGui window — freely move / dock / resize.

### Playback (M5)
- Play / Pause / Restart / Loop / Speed (1–500 years/sec). Spacebar toggles.
- Year auto-advances via a fractional accumulator (framerate-independent).

### 45 curated historical events with pulsing markers (M12/M19)
- Live in `assets/data/events.geojson`.
- Panel lists nearby events within ±200 years of the slider.
- Every event row is clickable and jumps to that year.
- Event markers on the globe pulse when within ±50 years of `m_Year`.

### Person biographies (M26)
- Purple diamond markers on the globe at each person's birthplace, shown
  only while that person is alive at the slider year.
- Clicking a marker (or a search result) opens a **Biography** window:
  - Name + native / alternate script (e.g. `秦始皇 (Ying Zheng)`)
  - Lifetime years, affiliated civilization
  - Full paragraph description
  - **Timeline** — full life events; each row is clickable and jumps the
    year slider + flies the camera to the birthplace.
  - Keyword chips for cross-linking to civs.
- Persons appear in the global search alongside civs, events, cities.

### External links — Street View / Wikipedia (M27)
- Info window, City pane, Biography pane each carry:
  - **Open Wikipedia** — launches the browser at `wikipedia.org/wiki/<slug>`
    or the pre-set URL if present.
  - **Open in Google Maps** — opens the city / civ centroid / person
    birthplace on maps.google.com.
  - **Street View** — opens
    `google.com/maps/@?api=1&map_action=pano&viewpoint=<lat>,<lng>` at that
    exact location. Clicking it takes you straight into Google's real
    street-level 360° viewer for that spot — the closest we can get to
    embedded street view without shipping a Chromium webview.
- All done via `OpenUrl(url)` — Windows `start`, macOS `open`, Linux
  `xdg-open`. No embedded webview yet — see "Going full-fidelity" for CEF.

### Async info fetch — LIVE Wikipedia + AI briefing (M13/M29)
- **On Windows the Wikipedia fetch is real**: `HttpsWikipediaClient` hits
  `en.wikipedia.org/api/rest_v1/page/summary/<title>` over WinHTTP (ships
  with the OS — no vendored TLS stack needed). Timeouts and HTTP errors
  surface in the Information window; offline = degraded, not broken.
- On other platforms the offline `StubWikipediaClient` remains the default.
- The AI briefing remains a stub (`StubAIEventClient`).
- Both are `Async` interfaces that return via
  `Application::SubmitToMainThread`, with a token-based stale-result discard.

### Filled empires (M30)
- Every region snapshot is ear-clip triangulated at load
  (`Triangulate.h`, cached in `RegionSnapshot::Triangles`) and rendered as
  a solid tinted polygon — on both the flat map and the 3D globe — via a
  new engine primitive `Renderer2D::DrawTriangle`.

### Event similarity — the comparison engine (M28)
- `SimilarityIndex.h` builds a TF-IDF bag-of-words vector per event
  (name double-weighted) and answers "most similar events" by cosine.
- Click any event (search result, nearby list) → the **Event** window
  opens with details, external links, Add-to-comparison, and the
  **top-5 most similar events across the whole globe and timeline**, each
  with a % score and a clickable fly-to. Hover a match for its description.

### In-app Reader (M32)
- Every civilization, event, city, and person window carries a **Read
  here** button. It fetches the **full Wikipedia article** (plaintext,
  resolved through Wikipedia search — native scripts like 秦始皇 work) over
  WinHTTP and shows it in a scrollable **Reader** window *inside the app* —
  no external browser. "Open in browser" remains as a fallback.
- `WikipediaClient::FetchArticleAsync` + `HttpsWikipediaClient` override;
  articles capped at 60k chars for UI responsiveness.

### Person cross-links (M33)
- Any person mentioned in an event — by name, native script (秦始皇,
  武則天, 鄭和), or distinctive name token ("Caesar", "Alexander") —
  appears as a purple **People** chip under the event. One click opens
  their full **Biography** window: life story, clickable timeline,
  keywords, and now a Read-here full article.
- The civilization Information window lists all its people as chips too.

### Expanded database (M34)
- **93 events** (was 43) — the Qin unification, burning of the books,
  Terracotta Army and the First Emperor's death (all cross-linked to
  秦始皇), Red Cliffs, Wu Zetian's Zhou, Talas, the Yuan founding, Zheng
  He's voyages, Marathon-to-Waterloo European history, the Americas,
  and the twentieth century up to Apollo 11.
- **32 biographies** (was 16) — added Hannibal, Socrates, Aristotle,
  Wu Zetian (武則天), Saladin, Marco Polo, Zheng He (鄭和), Joan of Arc,
  Mehmed II, Leonardo, Columbus, Elizabeth I, Newton, Catherine the
  Great, Lincoln, and Marie Curie — each with a full clickable timeline.

### Every word is a link (M35)
- `DrawLinkedText` lays text out word by word: hover any word — in a civ
  summary, event description, biography, Wikipedia extract, the AI
  briefing, or the Reader article itself — and it underlines; click and
  the Reader opens on that word. Chain from article to article without
  ever leaving the app.

### Data-driven AI briefing (M36)
- `LocalAIEventClient` replaces the canned stub: briefings are now
  synthesised live from the databases — the civilization's summary, all
  of its recorded events, unaffiliated events near the click point, and
  the births/deaths of its people — sorted into a clickable chronicle.
  Works for every civ and improves automatically as data grows. Swap in
  a real LLM later by implementing the same `AIEventClient` interface.

### AI comparison analysis (M37)
- The Comparison window's **Analyze similarities & differences** button
  produces a pairwise report over the basket: contemporaneity or time
  gap, geographic proximity (haversine), shared themes (token
  intersection), distinctive themes per item, and TF-IDF text-similarity
  scores for event pairs. The report itself is linked text — click any
  term to read about it.

### Presentation polish (M38)
- **Launches maximized** (glfwMaximizeWindow at startup).
- **Deep-space navy ImGui theme** — rounded, translucent panels with blue
  accents (`ApplyFancyTheme`).
- **Starfield**: 220 twinkling stars billboarded on a distant sphere.
- **Atmosphere glow**: two soft camera-facing rings hug the globe's
  silhouette; the clear color in globe mode is deep space.
- Fix: clicking a word inside the Reader no longer asserts — the click
  is dispatched after the text loop finishes (the article body was being
  replaced while still being iterated).

### Timeline ribbon (M31)
- A draggable strip under the year slider spanning the full −3000…2025
  range. Every event is a tick tinted by its civilization; millennium
  gridlines are labeled; the current year is a bright cursor.
- Click or drag anywhere on it to scrub time; hover to preview the events
  under the mouse.

## Controls

| Input | Action |
|---|---|
| Right-drag (globe mode) | Orbit the camera around the planet |
| Mouse wheel | Zoom in / out (distance 110–800) |
| Left click on globe | Pick a civilization + nearest city; fly camera in |
| Left click in panels | Select from lists, chips, rows |
| Search box | Filter civs / events / cities by substring |
| Add to comparison | Basket the current civ / event / city |
| Space | Play / pause the year slider |
| Play / Pause / Restart | Year auto-advance controls |
| Auto-rotate checkbox | Idle drift when no input |
| Reset orientation | Eases camera back to default pose |
| 3D globe view checkbox | Toggle 3D perspective vs. flat equirectangular |

## Build

Full instructions live in the earlier README versions and in the source
tree. Short form:
1. Clone TheCherno/Hazel, run `scripts\Setup.bat`.
2. Drop this folder in as a sibling of `Sandbox/`, add
   `include "HistoricalMapApp"` to the root `premake5.lua`.
3. Copy Hazel's shaders + fonts into `HistoricalMapApp/assets/`.
4. Regenerate + build in Visual Studio. Set HistoricalMapApp as startup.

## Source tree

```
HistoricalMapApp/
├── premake5.lua
├── assets/
│   ├── shaders/            ← copy from Hazel
│   ├── fonts/              ← copy from Hazel
│   ├── textures/world_map.png   ← optional; only used in flat mode
│   └── data/
│       ├── regions.geojson       ← civilizations + polygon snapshots
│       ├── events.geojson        ← ~45 historical events
│       ├── cities.geojson        ← 30 city hubs
│       ├── coastlines.geojson    ← continent outlines
│       └── session.yaml          ← auto-generated user session + profile
└── src/
    ├── App.cpp                    ← entry point + working-dir probe
    ├── HistoricalMapLayer.h/.cpp  ← the whole scene
    ├── OrbitCamera.h/.cpp         ← perspective orbit camera
    ├── GlobeView.h                ← lat/lon → 3D sphere + slerp
    ├── MapProjection.h            ← flat equirectangular math
    ├── Polygon.h                  ← point-in-polygon + bbox
    ├── RegionDatabase.h/.cpp      ← Civilization / Snapshot / lookup
    ├── RegionLoader.h/.cpp        ← GeoJSON reader
    ├── EventDatabase.h            ← events + nearby lookup
    ├── EventLoader.h/.cpp
    ├── CityDatabase.h             ← cities + nearest lookup
    ├── CityLoader.h/.cpp
    ├── PersonDatabase.h           ← persons + biography + nearest lookup
    ├── PersonLoader.h/.cpp
    ├── OpenUrl.h                  ← cross-platform launch-URL-in-browser
    ├── CoastlineLoader.h/.cpp
    ├── WikipediaClient.h/.cpp     ← async info interface
    ├── StubWikipediaClient.h/.cpp
    ├── AIEventClient.h            ← async AI briefing interface
    ├── StubAIEventClient.h/.cpp
    ├── SessionState.h/.cpp        ← save/load year + profile
    └── YearFormat.h               ← BCE/CE formatter
```

## Going full-fidelity

The ambitious version of the product needs three external systems this
codebase deliberately does not include. Each has a clean plug point.

### 1. Real user accounts

Today: `m_ShowLoginModal` collects a display name; it saves to
`session.yaml`. There's no password, no server.

Full-fidelity: replace the login modal with an OAuth flow (Google, Apple)
or a REST call to your own auth service. Store the token in a
`ProfileService` class; expose `GetDisplayName()` / `GetToken()`. The
comparison basket and favorites would then round-trip to your server so
the user can pick up on any device.

*Plug point:* `HistoricalMapLayer::OnImGuiRender()`, the `if
(m_ShowLoginModal)` block, plus `SessionState::ProfileName`.

### 2. Real terrain

Today: the globe is a graticule + coastlines + a solid dark back disc.

Full-fidelity: for a Google-Earth-style planet you need:
- A globe **mesh** (icosphere with ~10k triangles).
- A **height/normal texture** (SRTM DEM or Blue Marble Next Generation).
- A **shader** that samples the height map to displace vertices and does
  Phong lighting.
- **Tiled LOD** for zoomed-in views — as you fly in, load
  higher-resolution terrain tiles for the region on-screen.

None of that is a small drop-in; it's a multi-week task in its own right.
`OrbitCamera` and the picking math are already correct for a real sphere,
so the camera code doesn't change.

*Plug point:* the `RenderGlobe()` function replaces its current wireframe
with a `Renderer3D::DrawMesh(globeMesh, terrainMaterial)` call.

### 3. Street view / live imagery

Today: **Street View button opens the user's browser** at the exact
lat/lon in Google's real Street View viewer (via
`google.com/maps/@?api=1&map_action=pano&viewpoint=<lat>,<lng>`). Same
interaction model as clicking a pin in Google Maps.

Full-fidelity (in-app viewer): two viable paths:
- **Embed a webview** using Chromium Embedded Framework (CEF). When the
  user clicks a city, open a docked panel that loads Google Street View
  or Mapillary at that lat/lon.
- **Bake tiles offline** — download the tiles you care about into
  `assets/streetview/<lat>_<lon>/` and stitch them into a small
  360° viewer.

The city info window is already the natural home for this feature; add a
"Street View" button next to "Add to comparison".

*Plug point:* the `if (!m_SelectedCityName.empty())` block near the
bottom of `OnImGuiRender`.

## Roadmap items — status

1. ~~**Filled polygons**~~ — **DONE (M30)**: `Triangulate.h` ear-clipper +
   `Renderer2D::DrawTriangle`; empires are solid tinted regions on both views.
2. ~~**Live Wikipedia**~~ — **DONE (M29)** on Windows via
   `HttpsWikipediaClient` (WinHTTP + Wikipedia REST summary endpoint).
3. ~~**Timeline scrubbing ribbon**~~ — **DONE (M31)**: draggable ribbon with
   per-event ticks in the Controls window.
4. ~~**Similarity search**~~ — **DONE (M28)**: `SimilarityIndex.h` TF-IDF +
   cosine, surfaced in the Event window as clickable top-5 matches.
5. **Editor mode inside Hazelnut** — still open: drag polygons and event
   pins visually.
6. **Event narratives** — still open: longer-form article per event (the
   live client can fetch any title; needs a per-event `wikipedia` property
   in `events.geojson`).

### Tectonic plates — two layers (M39)
- **Layer 1, NOW**: today's 10 major plate boundaries (Pacific, North &
  South American, Eurasian, African, Indo-Australian, Antarctic, Nazca,
  Arabian, Caribbean) as bright per-plate outlines on globe and flat map.
  `assets/data/plates.geojson`, loaded by `PlateLoader`.
- **Layer 2, PAST**: a "million years ago" slider rewinds each plate along
  its present-day GPS drift vector. The rewound plate renders as a tinted
  translucent ghost fill with a dimmer outline, and a gold motion trail
  connects past centroid → present centroid, so past-vs-now is unmistakable.
- Why not the historical year slider? Plates move centimetres per year —
  over the app's ±5000-year timeline that's metres, invisible at globe
  scale. The UI explains this; the deep-time slider (0–200 Ma) is the
  honest way to align tectonics with time. Linear extrapolation is a
  labeled classroom simplification, not real paleogeography.

## Putting this repo under Git

The `.gitignore` is set up so a fresh clone builds cleanly:

- **Committed**: all sources (`Hazel/src`, `HistoricalMapApp/src`,
  `Hazelnut`, `Sandbox`), premake scripts, `assets/data/*.geojson`,
  shaders, fonts, docs.
- **Ignored (generated)**: `bin/`, `bin-int/`, `.vs/`, all `.sln` /
  `.vcxproj*` files (recreate with `scripts\Win-GenProjects.bat`),
  shader caches (`assets/cache/`), logs, `imgui.ini`, and your personal
  `session.yaml`.
- **Sub-libraries (git submodules, see `.gitmodules`)**: spdlog, GLFW,
  imgui, glm, yaml-cpp, ImGuizmo, Box2D, msdf-atlas-gen live under
  `Hazel/vendor/` as submodule references, not copied source. After
  cloning: `git submodule update --init --recursive` (or run
  `scripts\Setup.bat`, which also fetches the Vulkan SDK — itself
  ignored, never committed).

First push to your own repository:

```bat
git remote rename origin upstream     rem keep TheCherno/Hazel reachable
git remote add origin <your-repo-url>
git add -A
git commit -m "HistoricalMapApp: 3D history globe on Hazel"
git push -u origin master
```

### Per-civilization data tiers (M66)
- **Curated tier** (25 civilizations): hand-written summary, mentions
  chips, Wikipedia URL, Chinese translation, tagged events and people —
  the full experience.
- **World tier** (every bootstrapped polity): name + era + borders from
  the dataset, and everything *behavioral* still works — click/fly-to,
  entity timeline bar, nearby events by geography, Ask AI, Read here.
  When such a polity has no curated summary, the Information window now
  **auto-fetches its Wikipedia summary** on selection (name → title,
  redirects do the rest, follows the UI language) and shows a
  "Community borders (historical-basemaps)" attribution line. So in
  practice every civilization gets a description — curated ones
  instantly, world ones one second after you click (cached per
  selection, offline shows a fetch error instead).
- Promote any world polity to curated by adding a feature with the same
  name to `regions.geojson` (summary/mentions/wikipedia) and a line to
  `lang_zh.json` — the curated entry wins automatically.

### Bulk world enrichment (M67)
- **Every polity, not just the 25.** Once the world borders exist, a
  background job (`net/WorldEnrichment`) fills the description gap for all
  ~2,400 uncurated polities — no clicking required. For each name it
  fetches, in one pass:
  - the **English** Wikipedia intro (summary),
  - the **canonical Wikipedia URL**,
  - the **Chinese** title and intro (via the article's `zh` langlink), so
    the 中文 UI shows a real translation, and
  - **"Related" mention chips**, auto-derived from the other polity names
    that appear in the summary text.
- **Cached once, offline forever.** Results are written incrementally to
  `assets/data/regions_enrichment.json` and applied to the live globe as
  they arrive (the top-left overlay shows "Enriching civilizations… N/M").
  On every later launch the cache is applied instantly with no network,
  and the worker fetches only what's still missing. Interrupting the app
  mid-run just resumes next time; nothing is lost.
- **Curated always wins.** Enrichment only fills *empty* fields, so the 25
  hand-authored civilizations are never overwritten. The file ships with
  ~20 major polities pre-seeded (Minoan, Carthage, Assyria, Maya, Parthia,
  …) so there's rich data on day one even before any fetch. The per-click
  auto-fetch (M66) remains as a fallback for anything not yet enriched.
- Applying works through the existing `LD()` localization path: fetched
  Chinese strings are registered at runtime via
  `DataLocalization::AddRuntime`, so no display code changes.

### Enrichment reliability + controls (M68)
- **Atomic, salvage-safe cache**: `regions_enrichment.json` is written via a
  temp-file rename (a crash can't corrupt it), and if it's ever malformed the
  loader recovers every complete line instead of discarding the file.
- **Rate-limit aware (HTTP 429)**: a compliant User-Agent, a gentler request
  cadence, and per-name retry that honors the server's `Retry-After` — so a
  429 no longer aborts the run or spams errors.
- **404 search fallback**: when a polity's name isn't the exact article title
  ("Mutapa" → "Kingdom of Mutapa"), both the batch worker and the on-click
  fetch fall back to Wikipedia search to resolve the right article. Names with
  genuinely no article are marked "attempted" and never re-fetched (no more
  repeating 404s on every click).
- **Settings → Civilization data**: a completeness bar (with-summary / no-
  article / pending), an **Auto-update from Wikipedia** toggle (persisted; off
  = cached-only, zero network), and **Update now / Stop** buttons with live
  progress. Turning auto-update off is the clean way to avoid 429 entirely
  once you've shipped a filled cache.

### Self-provisioning world data (M65)
- **No manual steps.** On first launch the app detects missing world
  data and downloads it itself on a background thread, with a top-left
  progress overlay: first NASA's Blue Marble terrain
  (`earth_terrain.jpg`), then every historical-basemaps time slice —
  discovered live from the GitHub listing, simplified and converted
  in-engine (`net/WorldDataBootstrap`) — into `regions_world.geojson`.
  Both hot-load into the running app the moment they're ready: the globe
  gains its skin, then the countries pour in, no restart.
- Offline first launch? The app runs normally with curated data and
  retries next launch. Files download once and persist.
- The Python scripts below remain as a manual alternative (e.g. for the
  8K terrain: `python tools\fetch_earth.py --size 8192`).

### Country-level world layer (M63)
- **Every polity in every time slice**, not just curated empires. Run
  once, with internet:

  ```bat
  python tools\fetch_basemaps.py
  ```

  It downloads time-sliced world political boundaries from the open
  **historical-basemaps** dataset (github.com/aourednik/historical-basemaps
  — community-maintained, borders approximate), simplifies the geometry,
  and writes `assets/data/regions_world.geojson`. **By default it takes
  EVERY slice the repository has** (discovered live from the GitHub
  listing, ~120 files; slices wholly before the app's -3000 start are
  skipped automatically — `--min-year` changes that, `--subset` is the
  quick 24-slice mode). The app merges it automatically at startup —
  curated civilizations keep their rich summaries and translations;
  every other country of the era appears with borders, clickable like
  any civ. Expect a noticeable one-time parse at launch with the full
  set (tens of seconds); a binary cache is the planned upgrade if that
  grates. Delete the file to go back to curated-only.
- **Accurate terrain (M64)**: city pins were exact (verified against
  real coordinates, worst error 0.03°) — the bundled base map's
  projection was not. Run `python tools\fetch_earth.py` (`--size 8192`
  for crisp zoom) to install NASA's Blue Marble land_shallow_topo —
  a true equirectangular, public domain — as `earth_terrain.jpg`;
  the app prefers it automatically and everything registers precisely.
- Density guard: with 200+ polities active, the globe draws slim
  outlines and fills only the selected one, keeping the frame rate.
- Licensing note for Steam: verify the dataset's license and credit the
  source before commercial shipping. World country names are English
  (extend `lang_zh.json` to translate any you care about).

### Database completeness pass (M62)
- Coverage audit found real holes (the reported bug: at 1465, Beijing's
  Ming Dynasty didn't exist in the data — only the Ottomans were active).
  **13 civilizations added** with borders, summaries, mentions, and
  Chinese translations: Ancient Egypt, Babylonia (the timeline's first
  3,000 years were empty), Song and Ming (the China gaps), Sasanian and
  Gupta (the 300-600 CE gap), Abbasid Caliphate, Frankish Empire, Delhi
  Sultanate, Mughal Empire, Aztec, Inca, and Spanish Empire (the Americas
  were empty). 25 civilizations total; every century from -3000 to 1947
  now has at least two active. Verified: Beijing falls inside the Ming
  polygon at 1465.

### Module layout (M62)
- `src/` reorganized by module: `core/` (app layer, session,
  localization), `world/` (globe math, cameras, plates), `data/`
  (databases + loaders + notes), `knowledge/` (similarity, AI),
  `net/` (Wikipedia clients), `media/` (music). Premake adds each module
  to the include path, so includes stay short. Re-run
  `scripts\Win-GenProjects.bat` after pulling.

### Terrain base layer (M61)
- The globe is no longer a wireframe: a 2048x1024 equirectangular earth
  texture (`assets/textures/earth_terrain.png`, generated from the
  bundled world map — Google's own tiles cannot legally be shipped) is
  wrapped onto the sphere as 48x24 textured patches via a new engine
  primitive, `Renderer2D::DrawTexturedTriangle` (per-vertex UVs).
- The terrain sits slightly inset (0.995R) so everything historical
  floats above it unchanged: time-varying empire fills and borders,
  coastlines, graticule, plates, pins, pulses. The flat map uses the
  same texture as its base. A **Terrain** checkbox toggles it.
- Upgrade path: swap `earth_terrain.png` for any better equirectangular
  earth (e.g. NASA Blue Marble, public domain) — no code changes.

### Study toolbar + Simiducer (M60)
- The four study tools moved out of Controls onto a translucent
  **bottom-center toolbar**: Simiducer (with basket count), Notes,
  Ask AI, Event tree. The music bar moved to the bottom-left corner;
  the Menu launcher stays bottom-right.
- The Comparison window is now the **Simiducer** (异同分析器): it carries
  the basket count + Empty control, and a new **Add to notes** flow —
  one click saves the basket line-up and the AI similarities/differences
  analysis (generated automatically if you hadn't run it) into a note,
  with a "Your thoughts..." field so your own take is appended under
  "My thoughts:". The note opens immediately for further editing.

### AI everywhere + smart AI bullets (M59)
- **Ask AI** buttons now sit in every context window — Information (civ),
  Event, Biography, City, and the Reader header — each pre-querying its
  subject. Together with the Controls button and the right-click menu,
  the AI is one click away from anywhere in the app.
- AI-briefing bullets in the Information window now resolve to real
  entities on click: an event bullet opens the full Event window
  (fly-to included), a birth/death bullet opens that person's Biography,
  and only unresolvable bullets fall back to the old year-jump.

### Reader back stack (M58)
- Reading trails are remembered: clicking a word inside an article pushes
  the current article onto a back stack (up to 32 deep). **ESC steps back
  through the trail first** — article by article — and only closes the
  Reader once the trail is exhausted. A "<- Back (history: n)" control in
  the Reader header does the same by mouse.

### ESC everywhere (M57)
- Fixed: ESC went dead whenever an ImGui window had focus (the engine's
  ImGuiLayer was swallowing keyboard events before they reached the app).
  Event blocking is now off; our handlers guard themselves.
- ESC now walks back one layer at a time, game-style: menu sub-page →
  menu root → close menu; otherwise it closes the topmost open thing —
  credits, text selection, Reader, Ask AI, Event, Biography, City,
  Notes, Event tree, Comparison — and only opens the Game Menu when
  nothing is left to close.

### Relationship network (M56)
- The Event tree window now defaults to a **Network** view: everything in
  the current timeline scope drawn as a living relationship graph.
  Active empires sit on the inner ring (map-colored, white-ringed),
  living people on the middle ring (purple), current events on the outer
  ring (gold). Edges show the connections: cyan = empire mentions empire,
  purple = person belongs to empire, gold = event belongs to empire,
  green = events are similar, pink = person appears in event.
- A **Focus** selector sets the goal: Empires (geopolitics only), People
  (who serves whom), Events (what belongs where + similarity web), or
  Everything. Hover a node to light up only its connections and see its
  dates; click to fly there / open the biography / open the event.
  Scrub the year and the whole network reshapes.
- The drill-down **Tree** view remains one radio-click away.

### Event tree (M55)
- The **Event tree** window (button in Controls) shows the current
  timeline slice as a tree: each active civilization → its events within
  a ±range slider → and inside each event, its relationships: the top-3
  most similar events anywhere in history (with % scores) and the people
  involved. Civ headers are tinted with the civ's map color and count
  what's inside; "People alive" lists living figures per civ; a final
  node collects unaffiliated events. Every row is clickable — events fly
  the globe, people open their Biography.

### Entity timeline bars (M53)
- When focused on one empire, person, or event, a mini timeline bar shows
  that entity's own life: the Information window draws the civilization's
  full era with every event and birth as gold ticks and a progress fill
  up to "now"; the Biography window draws birth → death with life events
  as ticks; the Event window shows where the event sits inside its
  civilization's era. Drag any bar to scrub the year within that
  entity's range; hover ticks for names.

### Anchored windows (M54)
- **Anchor windows** (Settings, on by default, persisted): Information,
  Event, City, and Biography dock to fixed slots along the right side of
  the screen — always inside the app, never lost off-screen, never
  overlapping. Turn it off to return to the click-point cascade.

### CJK-aware linked text (M52)
- Linked text now tokenizes Chinese character-by-character: 中文 wraps at
  any character (no more overflowing rows), and drag-select works
  per-character — sweep 秦→始→皇 and the phrase joins as "秦始皇"
  (no spaces), exactly right for the zh Wikipedia search. Spacing follows
  the source text: real spaces render as word gaps, adjacent CJK
  characters sit flush. Full-width punctuation (，。！) is stripped from
  selection ends. Note: very long Chinese Reader articles draw one item
  per character, which costs more per frame than English.

### Selection with confirm + context menu (M49)
- Drag across words → the phrase stays highlighted (no auto-jump).
  **Left-click the highlight to confirm** the Reader search, or
  **right-click** for a menu: Search / Add to notes / Ask AI.
  Right-clicking any single word selects it and opens the same menu.
  A plain single-word click still searches immediately.

### App-wide AI (M50)
- `AIService` is one AI facade for the whole app: the **Ask AI** window
  (button in Controls, item in the right-click menu) answers free-form
  questions by scoring every event, person, civilization, and city
  against the query (CJK-aware), composing an answer with clickable
  event jumps, and suggesting similar events via the TF-IDF index.
- How the AI works today: deterministic offline retrieval + templates —
  SimilarityIndex (TF-IDF cosine), LocalAIEventClient (civ briefings),
  AIService (free queries). No network, no LLM. `AIService.h` documents
  the exact upgrade path: keep this class as the retrieval half of a RAG
  pipeline and POST query+context to an LLM endpoint in a RemoteAIService.

### Spatial popups (M51)
- Clicking a spot on the globe pops the Information / City / Biography
  windows in a cascade **from the clicked screen point** (clamped to the
  screen), matching the mental model "I clicked here, tell me about here."
- Keyword chips that don't match a civilization now open the in-app
  Reader (Wikipedia-style, close to return to the globe) instead of
  silently filling the search box.

### Phrase selection (M40)
- In any linked text (descriptions, Reader articles, analyses): press on a
  word and release to search it; press and **drag across several words**
  to select a phrase — highlighted live in cyan — and the whole phrase is
  searched in the Reader on release.

### Soundtrack (M43)
- A **Soundtrack** section in Controls plays comforting study music:
  prev / play-pause / next / stop, volume, auto-next, and a track list.
  Drop any `.mp3` / `.wav` / `.wma` into `assets/music/` and hit Rescan.
  Ships with a generated 72-second ambient pad (`Ambient_Study.wav`).
- **Designed for later development**: the UI talks only to the abstract
  `MusicPlayer` interface (`MusicPlayer.h`). Today's backend is Windows
  MCI (no vendored audio library); a Spotify/Apple Music controller, an
  HTTP streaming backend, or extra local folders can be added by
  implementing the same interface and changing one line in
  `MusicPlayer::Create()`.

### Notes (M44)
- A **Notes** window (button next to Show comparison): every note
  captures the year and current selection as context, so notes double
  as bookmarks — **Jump to year** rewinds the timeline to where the
  thought happened. Create / edit / delete; persisted to
  `assets/data/notes.yaml` (user data, gitignored).

### Game Menu (M42/M46)
- Press **ESC** (or click the **Menu** button pinned to the bottom-right
  corner) to open a WoW-style centered game menu: Return to Game,
  Settings (language), the **Soundtrack player** (controls, volume,
  auto-next, track list), a **Credits** button, Sign out, and Exit Game.
  ESC closes it again.
- **Music bar**: a "Show music bar" toggle puts a compact translucent
  player (prev / play-pause / next, track name, volume) at the
  bottom-center of the screen, so the music is one click away while the
  menu is closed.
- **Credits** opens a WoW-style auto-scrolling credits roll (created by
  Xuhao Chao, engine, libraries, thanks) — looping until closed.

### Language: English / 中文 (M41)
- **Settings** (collapsing section in Controls) has a Language combo:
  English or 中文, persisted in `session.yaml`.
- In Chinese, the entire UI chrome — window titles, buttons, labels,
  hints — renders in Chinese via `Localization.h/.cpp` (`T()` lookup;
  window identity preserved with `###` IDs, `##` suffixes handled).
- CJK glyphs are merged into the font atlas at startup from Microsoft
  YaHei (fallback SimHei/SimSun), so 秦始皇 / 武則天 / 中文 UI all render
  in every language. MSVC compiles with `/utf-8` (set in premake).
- **Data content is translated too (M48)**: `assets/data/lang_zh.json`
  holds 270 translations — every event name and description, every
  civilization name and summary, every city name and description — keyed
  on the exact English strings in the geojson files. `DataLocalization`
  loads it at startup; the `LD()` helper localizes at display time, so
  the language switch is instant and untranslated strings fall back to
  English gracefully. Extend the JSON as you extend the data.
- **Menu is fully click-through (M47)**: the ESC menu root shows only
  buttons — Settings and Soundtrack are sub-pages with a Back button
  (ESC from a sub-page steps back first, then closes).
- **Drag-select fixed (M47)**: windows now move only from their title
  bar, so press-dragging across words in any linked text selects the
  phrase (live cyan highlight) and searches it on release.
- **The Reader follows the language (M45)**: `WikiLang()` maps the UI
  language to a Wikipedia subdomain — 中文 fetches articles from
  zh.wikipedia.org, English from en.wikipedia.org. The full-article
  Reader, the summary fetch, and every "Open Wikipedia" browser link all
  route through it, so switching language switches the article source
  instantly (in-flight fetches keep the language they started with).
- Data content (event/person descriptions in the geojson files) stays in
  its source language — translate the data files, not the code, to
  localize content.

## Workspace layout

The Premake workspace is now named **HistoricalMapApp** — your product is
the top-level thing; Hazel, Hazelnut and Sandbox are the engine and tools
under it. After regenerating, open **`HistoricalMapApp.sln`** (delete the
old `Hazel.sln`; it's stale and gitignored). F5 launches the globe
directly — HistoricalMapApp is the startup project, grouped under "App"
in the Solution Explorer.

The on-disk layout (`<repo>/HistoricalMapApp` next to `<repo>/Hazel`) is
the standard pattern for Hazel apps and is fine to keep. The alternative —
your app as the repo root with the engine as a `Hazel/` submodule — is
cleaner only once the engine is consumed as a true dependency; not worth
the churn now.

## After pulling these changes

Re-run `scripts\Win-GenProjects.bat` before building — there are new
source files (`HttpsWikipediaClient.h/.cpp`, `Triangulate.h`,
`SimilarityIndex.h`) and a new Windows link dependency (`winhttp.lib`),
both picked up from the premake files. The engine itself gained
`Renderer2D::DrawTriangle`, so Hazel rebuilds too.

## Credits

Created by **Xuhao Chao** and **JiaKang Zhang**. Built on the Hazel engine by TheCherno
(Apache-2.0). Article text fetched from Wikipedia (CC BY-SA 4.0,
attributed in-app). Open Sans font (SIL OFL 1.1). Historical data is
hand-curated seed content — swap for Natural Earth (borders), Running
Reality (time-varying borders), or Wikipedia (events) at scale.
