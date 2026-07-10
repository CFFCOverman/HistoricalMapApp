# HistoricalMapApp — 架构总览

一个基于 **Hazel 游戏引擎**(TheCherno fork,OpenGL + ImGui + GLFW)的 C++ 三维历史地图应用:
在地球上渲染随时间变化的文明疆域,叠加事件、人物、城市,并集成维基百科与 LLM(Anthropic Claude),
包括一条"实时时事"管道。全程中英双语,数据全部可离线缓存。

---

## 1. 分层结构

```
App.cpp (入口)
  └─ HistoricalMapApp : Hazel::Application        窗口/图标/防白闪
       └─ HistoricalMapLayer  (core/)             全app的编排中枢(~4000+行)
            ├─ 渲染:   world/  (球体投影、相机、三角化)
            ├─ 数据:   data/   (数据库 + GeoJSON 加载器)
            ├─ 本地化: core/   (Localization / DataLocalization)
            ├─ 网络:   net/    (Http / Wikipedia / Bootstrap / Enrichment)
            ├─ 知识/AI: knowledge/ (相似度 / 离线AI / LLM / 生成 / 时事)
            └─ 媒体:   media/  (音乐)
```

- **引擎地基 Hazel**:提供 `Application`/`Layer` 生命周期、`Renderer2D`、ImGui 层、GLFW 窗口、事件系统。
  (Mono 脚本本项目未用;曾修复其退出时 `ScriptEngine::Shutdown` 在未初始化 Mono 上崩溃的问题。)
- **入口 `App.cpp`**:设为**无边框全屏**、设置**罗盘窗口图标**、进主循环前先用羊皮纸色 clear+swap 一帧(消除启动白闪),再 `PushLayer(HistoricalMapLayer)`。
- **构建系统**:Premake5 + Visual Studio(`.vcxproj`/`.filters`)。Windows 导向(WinHTTP、WinMM)。

---

## 2. 根层 `HistoricalMapLayer` 生命周期

| 阶段 | 职责 |
|---|---|
| `OnAttach` | **极简**:只做必须在第一帧前完成的 ImGui 设置(主题、合并 CJK 字体) |
| `OnUpdate` | 前几帧只清屏 → 触发 `LazyInit()`;之后:相机、播放、清屏、`RenderGlobe()` |
| `LazyInit` | **延迟重加载**(约第3帧):纹理、所有数据库、本地化、后台任务启动、会话恢复 |
| `OnImGuiRender` | 所有 UI 窗口;最后画载入屏叠层 |
| `OnEvent` | 输入分发(ESC 逐层返回菜单等) |
| `OnDetach` | 存会话/笔记、**中止并 join 所有后台线程**(退出不卡死) |

**关键设计:延迟初始化** —— 把重加载移出 `OnAttach`,先渲染载入屏,再于后续帧加载,消除白屏;
渲染/UI/输入在 `!m_Initialized` 时只显示载入屏。

---

## 3. 数据模型与加载器 (`data/`)

- **`RegionDatabase` / `Civilization` / `RegionSnapshot`**:随时间变化的多边形疆域;
  每个 Feature 一个快照,同名合并为一个文明。字段:Summary、WikipediaUrl、Mentions、`EnrichmentAttempted`。
- **`EventDatabase` / `HistoricalEvent`**:点事件(lat/lon + year)。标签:`FromAi`、`Kind`(广义史实类别)、`Current`(时事)。含 `Append`(按名+年去重)、`RemoveCurrent`。
- **`PersonDatabase` / `HistoricalPerson`**:传记(生卒、出生/死亡地、时间线)。标签 `FromAi`,含 `Append`。
- **`CityDatabase` / `PlateDatabase` / `CoastlineLoader` / `NotesStore`**。
- 加载器统一读 **GeoJSON**(用 yaml-cpp 解析,JSON 是 YAML 子集)。

**数据文件(`assets/data/`)**:
```
regions.geojson          25个精选文明(已提交)
regions_world.geojson    ~2473个世界政权(bootstrap生成/已提交)
events / persons / cities / coastlines / plates .geojson
lang_zh.json             数据内容的中文翻译表
regions_enrichment.json  维基简介缓存(未提交)
events_ai / persons_ai / events_current .geojson   AI生成/时事(未提交)
ai_config.json           API密钥(gitignored)
```

---

## 4. 渲染 (`world/`)

- **两套相机**:`OrbitCamera`(球体透视) + `OrthographicCameraController`(平面图)。
- `GlobeView::ToSphere` 经纬度→球面点;`MapProjection` 等距投影;`Triangulate`(ear-clip)填充多边形。
- 事件标记按来源着色:**金色=精选、琥珀=AI历史、红色=时事**。

---

## 5. 数据分层(核心思想)

```
精选(committed) → 世界政权(bootstrap下载) → 维基enrichment(简介/中文/关联)
                → AI生成(LLM: 事件/人物/广义史实) → 时事(维基当前事件+LLM整理)
```
每一层**独立打标签、独立缓存、独立渲染区分、可离线**,curated 永远优先、不被覆盖。

---

## 6. 网络层 (`net/`)

- **`Http`**:全app共享的 WinHTTP **GET/POST**。特性:
  - `HttpAbortSlot`(可从另一线程中止进行中的请求,退出不卡死);
  - 429 `Retry-After` 退避、合规 User-Agent、状态码回传。
- **`WikipediaClient`**(`HttpsWikipediaClient`):摘要/全文;404 时用**搜索兜底**。
- **`WorldDataBootstrap`**:首启后台线程自建世界数据(NASA地形 + historical-basemaps 边界),热加载。
- **`WorldEnrichment`**:批量抓取所有政权的维基**简介+中文+关联**,增量落盘 `regions_enrichment.json`;
  **原子写 + 抢救式读 + 重试退避**;设置里可开关/手动更新。

---

## 7. 知识与 AI (`knowledge/`)

| 模块 | 作用 |
|---|---|
| `SimilarityIndex` | 离线 TF-IDF 相似度(相似事件、对比) |
| `AIService` / `LocalAIEventClient` | **离线**检索式问答/简报(无网可用) |
| `AiConfig` | API密钥/模型加载(环境变量 > `ai_config.json`)+ 保存 |
| `LlmAskClient` | Anthropic Messages API:**异步**(带缓存)+ **同步 `Complete`**;可中止 |
| `AiEventGen` / `AiPersonGen` | 结构化生成事件/人物:严格 JSON prompt + 容错解析 + 校验/坐标贴区域 |
| `CurrentEvents` | 维基"当前事件"门户:近N天页面标题、抓取、结构化 prompt |
| `SearchHub` / `EntityExtractor` | M100/M103/M104:三通道搜索;文章→实体;**Wikidata grounding 漏斗**(类型=P31、坐标=P625、日期=P571/P569/P580/P585)——模型永不供数 |
| `EventAnalysis` | **M106 时事分析循环**:横向(一件事×所有牵涉国家,角色+关联强度0..1)+ 纵向(每国的历史因果链,LLM 只排序、Wikidata 给年份坐标)+ 递归 Deepen(任一节点可作为下一个分析对象);全部节点过 M104 漏斗,可落盘 |
| `WebEntityGraph` | **M107 纯数据 Web 分析(无 AI、无 key)**:维基文章的 wikilink 就是人工实体标注 → 批量 QID → P31/P625/日期分类定位;事件条目自身的 Wikidata 关系直接给出结构——P710 参与方、P17 国家、**P828 起因 / P1542 后果**(=纵向因果链);关联强度 = 提及次数加权(首段×3 + demonym 映射 + 参与方加成),客观可复现。结果与 M106 同构(`AnalysisResult`+Provider 标记),共用 Analysis tab 与 globe 可视化;另供 Reader 实体标注(M107:文中实体按类型着色、点击导航) |

**AI 的统一原则:RAG grounding**——先检索真实资料(维基/本地库/文明疆域),
LLM 只**整理/连接/解读**,禁止编造具体史实;结果**落盘缓存、可离线**;AI 内容带"引用前请核实"标注。

**三通道分层(M107 后)**:Local = 已落盘的数据;Web = **纯数据自动结构化**(wikilink+Wikidata,
全部 Grounded、无需 key);AI = 可选的判断层(角色描述、摘要、图谱缺 P828/P1542 时的逐国因果链)。
Analysis tab 顶部单选切换来源,结果标注 Provider("wikipedia+wikidata" / "ai+wikidata")。

**Ask AI**:离线检索先秒回 → LLM 基于上下文给更好的 prose(相关事件链接保留)→ 落盘缓存。

---

## 8. 跨领域的统一模式

- **后台任务四件套**:独立线程 + `HttpAbortSlot` 可中止 HTTP + `SubmitToMainThread` 回主线程 + token 丢弃陈旧回调。
  (Bootstrap / Enrichment / LLM / CurrentEvents 全部如此。)
- **持久化**:一切结果落盘(GeoJSON/JSON,原子写),启动合并加载,离线可用。
- **双语**:UI 用 `T()`,数据内容用 `LD()`,运行期可注入抓取到的中文。
- **会话状态**:年份、相机、语言、显示模式、自动更新开关、Save-to-disk 开关(M105)等持久化到 `session.yaml`。
- **权限模型(M105)**:每条 ingest 记录带 `owner`(写入时登录的 Profile 名)+ `locked`。
  勾选 "Save to disk" **立即**把已搜到的可落盘结果写入 ingest 层(追溯生效),且开关跨会话记忆。
  锁定后 verify/remove 在 UI 隐藏、`SearchIngest` 磁盘层双重拒绝;仅 owner(或无主记录任何人)可解锁;锁定无主记录即认领。curated 文件永远只读。
- **时间轴动态**:`YearMax = max(2025, 当前年)`,时事落在时间轴末端。

---

## 9. UI(都在 `OnImGuiRender`)

信息窗、事件/传记/城市窗、Ask AI、In-app Reader(维基全文)、笔记、对比篮、关系网络、
时间轴 ribbon + 实体时间轴、游戏菜单(设置分层子页:**语言/显示/数据/AI** + 音轨)、
载入屏、bootstrap/enrichment 进度叠层。

**Controls 窗口 tab(M105/M106)**:Civilizations / Cities / **People**(当年在世,可按文明过滤)/
**Events**(±N年窗口,可按文明过滤)/ **Analysis**(时事分析入口)。

**Analysis tab(M106)工作流**:输入题目或"分析选中事件" → 横向结果(国家强度条、关键人物、
相关事件政策)→ 逐国 "Trace history" 或 "Trace all"(队列逐个跑)→ 因果链节点可点击导航、
可 **Deepen**(递归分析)、可保存;globe 上:震中红色双环、事件↔国家大圆弧(颜色/透明度=强度,
青→红)、选中国家时金色因果链按时间顺序连线并汇入震中。勾着 Save to disk 时每一步的
grounded 节点自动落盘 → **分析产生数据,数据喂下一次分析**。

---

## 10. 关键健壮性修复(踩过的坑)

- 延迟初始化消除**启动白屏**;构造期预绘制消除**瞬间白闪**。
- **退出卡死**根因链:HTTP `join` 卡在超时 → 改可中止 HTTP;暴露出 Mono 未初始化崩溃 → 加 `s_Data` 空指针守卫。
- 自动更新开关切换崩溃:`std::thread` 覆盖 joinable 线程 → 先 join 旧线程。
- Enrichment 缓存被截断 → 原子写 + 逐行抢救解析。
