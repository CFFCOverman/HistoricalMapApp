#include "Localization.h"

#include <unordered_map>

// This file MUST be compiled with /utf-8 on MSVC (set in premake5.lua) so
// the Chinese literals reach the renderer as UTF-8 bytes.

namespace HistoricalMap {

	static Language s_Language = Language::English;

	Language GetLanguage() { return s_Language; }
	void     SetLanguage(Language lang) { s_Language = lang; }

	const char* WikiLang()
	{
		return s_Language == Language::Chinese ? "zh" : "en";
	}

	static const std::unordered_map<std::string, std::string>& Table()
	{
		static const std::unordered_map<std::string, std::string> kZh = {
			// --- Window titles ("###" keeps window identity across languages) ---
			{ "Controls",                    "控制面板###Controls" },
			{ "Information",                 "信息###Information" },
			{ "Comparison",                  "对比###Comparison" },
			{ "City",                        "城市###City" },
			{ "Biography",                   "人物传记###Biography" },
			{ "Event",                       "事件###Event" },
			{ "Reader",                      "阅读器###Reader" },
			{ "Welcome to HistoricalMapApp", "欢迎使用历史地图###Welcome" },
			// --- M143: AI deep answer ---
			{ "AI deep answer",              "AI 深答" },
			{ "AI is not set up yet. Open Game Menu -> Settings -> AI and add an API key, or turn on a local model (Ollama / LM Studio).", "AI 还没配置。打开 游戏菜单 → 设置 → AI,填入 API key,或开启本地模型(Ollama / LM Studio)。" },
			{ "thinking...",                 "思考中……" },
			{ "Wikipedia",                   "维基百科" },
			{ "Info",                        "详情" },
			{ "Concept",                     "概念" },
			{ "Concept lens",                "概念可视化" },
			{ "Visualize",                   "可视化" },
			{ "(wiki + AI)",                 "(维基 + AI)" },
			{ "(unverified)",               "(待核实)" },
			{ "(no timeline)",              "(无时间线)" },
			{ "(no relations)",             "(无关联)" },
			{ "AI reply could not be parsed - try again.", "AI 回复无法解析——请重试。" },
			{ "fetching Wikipedia...",       "抓取维基百科……" },
			{ "No Wikipedia article found.", "维基百科没有该条目。" },
			{ "Show more",                   "展开全文" },
			{ "Show less",                   "收起" },
			{ "Click \"AI deep answer\" on any element.", "在任意元素上点「AI 深答」。" },

			// --- Login modal ---
			{ "An interactive 3D history globe.", "一个可交互的3D历史地球仪。" },
			{ "Created by Xuhao Chao",            "作者：Xuhao Chao" },
			{ "Created by Xuhao Chao & JiaKang Zhang", "作者：Xuhao Chao 与 JiaKang Zhang" },
			{ "Pick a name to begin — it's used only to save your", "请输入名字开始——它仅用于在本地" },
			{ "favourites and comparisons locally.",                "保存你的收藏与对比内容。" },
			{ "Enter",  "进入" },
			{ "Skip",   "跳过" },

			// --- Controls: profile / search / basket ---
			{ "Signed in: %s", "已登录：%s" },
			{ "Sign out",      "退出登录" },
			{ "search civilizations / events / cities...", "搜索文明 / 事件 / 城市..." },
			{ "Clear",         "清除" },
			{ "Matches:",      "搜索结果：" },
			{ "(no matches)",  "（无结果）" },
			{ "Show comparison", "显示对比" },
			{ "Hide comparison", "隐藏对比" },
			{ "basket: %zu",   "对比篮：%zu" },
			{ "Empty",         "清空" },

			// --- Controls: time / playback ---
			{ "Year",            "年份" },
			{ "Play",            "播放" },
			{ "Pause",           "暂停" },
			{ "Restart",         "重新开始" },
			{ "Loop",            "循环" },
			{ "Speed (yrs/sec)", "速度（年/秒）" },
			{ "Year: %s",        "年份：%s" },

			// --- Controls: view toggles ---
			{ "Show region overlays",   "显示文明疆域" },
			{ "3D globe view",          "3D地球仪视图" },
			{ "Reset orientation",      "重置视角" },
			{ "Auto-rotate when idle",  "闲置时自动旋转" },
			{ "Right-drag to rotate the globe.", "按住右键拖拽旋转地球。" },

			// --- Tectonic plates ---
			{ "Terrain",               "地形" },
			{ "Tectonic plates",       "构造板块" },
			{ "Show plate boundaries", "显示板块边界" },
			{ "Now",                   "现在" },
			{ "Bright outline = today. Tinted ghost = rewound position;", "亮色轮廓 = 今天的位置。半透明色块 = 回退后的位置；" },
			{ "gold trail shows each plate's path (simplified linear",    "金色轨迹显示板块移动路径（基于现代GPS速度的" },
			{ "drift from present-day GPS velocities).",                  "简化线性漂移模型）。" },
			{ "Drag the slider to rewind continental drift.",             "拖动滑块回放大陆漂移。" },
			{ "(Historical years move plates only metres - that's",       "（历史年份内板块只移动几米——所以这里" },
			{ "why this slider counts in millions of years.)",            "以百万年为单位。）" },

			// --- Controls: active list / misc ---
			{ "Active civilizations: %zu",       "活跃文明：%zu" },
			{ "%zu civilization(s) active",      "%zu 个文明活跃中" },
			{ "Last click: lat %.2f, lon %.2f",  "上次点击：纬度 %.2f，经度 %.2f" },

			// --- Game menu / Settings / About ---
			{ "Preparing world data...", "正在准备世界数据..." },
			{ "Enriching civilizations...", "正在丰富文明资料..." },
			{ "Community borders (historical-basemaps)", "社区边界数据（historical-basemaps），正在自动获取维基百科摘要" },
			{ "No encyclopedia summary available.", "暂无百科简介。" },
			{ "Civilization data", "文明资料完整度" },
			{ "With summary: %d   No article: %d   Pending: %d",
			  "有简介：%d   无词条：%d   待抓取：%d" },
			{ "Auto-update from Wikipedia", "从维基百科自动更新" },
			{ "Off = cached data only (no network, avoids rate limits).",
			  "关闭 = 仅使用已缓存数据（不联网，避免被限流 429）。" },
			{ "Rate-limited by Wikipedia, waiting...", "被维基限流，等待中……" },
			{ "Stop update", "停止更新" },
			{ "Update now", "立即更新" },
			{ "All available data fetched.", "已抓取全部可用数据。" },
			{ "Game Menu",      "游戏菜单###GameMenu" },
			{ "Menu",           "菜单" },
			{ "Return to Game", "返回游戏" },
			{ "Exit Game",      "退出游戏" },
			{ "Settings", "设置" },
			{ "Language", "语言" },
			{ "Display", "显示" },
			{ "Thinking...", "思考中……" },
			{ "AI answer", "AI 回答" },
			{ "AI answer (cached)", "AI 回答（缓存）" },
			{ "Generate events (AI)", "AI 生成事件" },
			{ "Generate people (AI)", "AI 生成人物" },
			{ "Added events:", "已添加事件：" },
			{ "Added people:", "已添加人物：" },
			{ "Current events (from Wikipedia)", "时事（来自维基百科）" },
			{ "Update current events", "更新时事" },
			{ "Fetching + organizing...", "抓取并整理中……" },
			{ "Set an API key first.", "请先设置 API 密钥。" },
			{ "AI-generated - verify before citing.", "AI 生成 · 引用前请核实。" },
			{ "AI (Ask AI)", "AI（智能问答）" },
			{ "Provider", "服务商" },
			{ "OpenAI-compatible", "OpenAI 兼容" },
			{ "API key", "API 密钥" },
			{ "Base URL (full chat/completions endpoint)", "Base URL（完整 chat/completions 端点）" },
			{ "Model", "模型" },
			{ "Save", "保存" },
			{ "Test connection", "测试连接" },
			{ "Connected.", "连接成功。" },
			{ "Failed.", "失败。" },
			{ "HM_AI_API_KEY env var is set; it overrides this.",
			  "已设置环境变量 HM_AI_API_KEY，会覆盖此处。" },
			{ "Saved to assets/ai_config.json (gitignored). No key = offline.",
			  "保存到 assets/ai_config.json（已 gitignore）。不填密钥则离线运行。" },
			{ "Window mode", "窗口模式" },
			{ "Borderless fullscreen", "无边框全屏" },
			{ "Maximized (with title bar)", "最大化（带标题栏）" },
			{ "Windowed", "小窗口" },
			{ "About",    "关于" },
			{ "HistoricalMapApp", "历史地图 HistoricalMapApp" },
			{ "Engine: Hazel (TheCherno, Apache-2.0)",  "引擎：Hazel（TheCherno，Apache-2.0）" },
			{ "Article text: Wikipedia (CC BY-SA 4.0)", "文章内容：维基百科（CC BY-SA 4.0）" },
			{ "Font: Open Sans (SIL OFL 1.1)",          "字体：Open Sans（SIL OFL 1.1）" },
			{ "Historical data: hand-curated seed content", "历史数据：人工整理的种子数据" },
			{ "Event/person descriptions stay in their source language.", "事件与人物的描述保持数据源语言。" },

			// --- Information window ---
			{ "<- Back",        "<- 返回" },
			{ "(history: %zu)", "（历史：%zu）" },
			{ "Snapshot: %s",   "时期：%s" },
			{ "Lifetime: %s",   "存续：%s" },
			{ "Source: %s",     "来源：%s" },
			{ "Read here",           "应用内阅读" },
			{ "Open Wikipedia",      "打开维基百科" },
			{ "Open in Google Maps", "在谷歌地图打开" },
			{ "Street View",         "街景" },
			{ "People:",  "相关人物：" },
			{ "Related:", "相关：" },
			{ "Nearby events (%zu within ±200 years):", "附近事件（±200年内共 %zu 个）：" },
			{ "(none in the local database)",           "（本地数据库无记录）" },
			{ "Ask AI for events here, then",  "询问AI：此地此时发生了什么" },
			{ "AI briefing loading...",        "AI简报加载中..." },
			{ "AI briefing:",                  "AI简报：" },
			{ "AI briefing failed: %s",        "AI简报失败：%s" },
			{ "In comparison basket",          "已在对比篮中" },
			{ "Add to comparison",             "加入对比" },
			{ "Favorite",    "收藏" },
			{ "Unfavorite",  "取消收藏" },
			{ "Fetch from Wikipedia", "从维基百科获取" },
			{ "Development",       "发展" },
			{ "Add to AI library", "加入 AI 库" },
			{ "(in AI library)",   "（已在 AI 库）" },
			{ "Loading...",           "加载中..." },
			{ "Fetch failed: %s",     "获取失败：%s" },
			{ "No civilization in the database matches this point at year %d.", "数据库中没有文明在 %d 年覆盖该地点。" },
			{ "Click a civilization on the map (or in the Active list)", "点击地图上的文明（或活跃文明列表）" },
			{ "to see its details.",                                     "查看详细信息。" },

			// --- Comparison window ---
			{ "Basket empty. Click '+ Simiducer' on a",  "对比篮为空。请在文明 / 事件 / 城市上" },
			{ "civilization / event / city to add it here.",   "点击“加入对比”将其添加到这里。" },
			{ "Attribute",           "属性" },
			{ "Type",                "类型" },
			{ "Time",                "时间" },
			{ "Description",         "描述" },
			{ "Keywords / mentions", "关键词 / 关联" },
			{ "Remove",              "移除" },
			{ "person",              "人物" },
			{ "country",             "国家" },
			{ "web entity",          "网络条目" },
			{ "Compare",             "对比" },
			{ "(in comparison)",     "（已在对比篮）" },
			{ "Comparison (%zu in basket)", "对比（篮中 %zu 项）" },
			{ "Use the Compare buttons to pick two events/people, then compare.", "用各处的“对比”按钮选入两个事件/人物，再进行对比。" },
			{ "Similarities & differences", "相似与不同" },
			{ "Perspectives",        "左右证据###Perspectives" },
			{ "Left vs right",       "左右两面" },
			{ "Intent - how to split it (who benefits? who supports?)", "理解意图——想从哪个角度分两边（谁获益？谁支持？）" },
			{ "supporters vs opponents (default)", "默认：支持方 vs 反对方" },
			{ "Re-judge",            "重新判定" },
			{ "Judge both sides",    "判定两面" },
			{ "Run Analyze on any event, person or search result.", "在任意事件、人物或搜索结果上点“分析”即可。" },
			{ "(offline report - configure AI in Settings for synthesis)", "（离线报告——在设置里配置AI可获得综合判断）" },
			{ "Ask about these materials... (empty = overview)", "对这些材料提问……（留空=综合概述）" },
			// M135: Simiducer conversation
			{ "You:",                "你：" },
			{ "AI:",                 "AI：" },
			{ "Clear chat",          "清空对话" },
			{ "(no local matches - configure AI in Settings for full dialogue)", "（本地无匹配——在设置中配置AI可完整对话）" },
			{ "AI viz on globe",     "AI可视化（地球仪）" },
			{ "Refresh",             "刷新" },
			{ "Judging both sides of: ", "正在判定两方：" },
			{ "intent: %s",          "意图：%s" },
			{ "Click evidence to fly there; gold = left, blue = right.", "点击证据飞到现场；金色=左方，蓝色=右方。" },
			// M143: organizations as a Person sub-kind.
			{ "All",                    "全部" },
			{ "Individuals",            "个人" },
			{ "Organizations",          "组织" },
			{ "[org] ",                 "[组织] " },
			{ "organization",           "组织" },
			{ "founded %s -- %s",       "成立 %s -- %s" },
			// M142: the four-category pipeline + relations + tidy pass.
			{ "Relations",              "关联" },
			{ "Same era (horizontal):", "同时代（横向）：" },
			{ "Timeline (vertical):",   "时间线（纵向）：" },
			{ "- (this) -",             "——（当前元素）——" },
			{ "Element classification", "元素归类" },
			{ "pending: %d",            "待归类：%d" },
			{ "Tidy up (AI)",           "AI 整理" },
			{ "tidying...",             "整理中……" },
			{ "Nothing pending.",       "没有待归类的元素。" },
			{ "tidy: %d promoted, %d already known, %d still pending",
			  "整理：%d 条已归档，%d 条已存在，%d 条仍待处理" },
			{ " filed for tidy-up",     " 条已收入待归类队列" },
			// M141: the Simiducer is gone — Ask AI carries the bracket now.
			{ "+ Ask AI",            "+ 问AI" },
			{ "(in Ask AI)",         "（已在问AI）" },
			{ "materials: %zu",      "材料：%zu" },
			{ "Ask anything - the materials and the database ground the answer.",
			  "随便问——AI 基于收集的材料和本地数据库回答。" },
			{ "Simiducer (%zu in basket)", "异同分析器（篮中 %zu 项）" },
			{ "Use the + Simiducer buttons to pick two events/people, then compare.", "用各处的“+ 异同分析器”按钮选入两个事件/人物，再进行对比。" },
			{ "Use local model (Ollama / LM Studio)", "使用本地模型（Ollama / LM Studio）" },
			{ "Local endpoint",      "本地服务地址" },
			{ "Local model",         "本地模型" },
			{ "Refresh model list",  "刷新模型列表" },
			{ "Installed models (click to select):", "已安装的模型（点击选择）：" },
			{ "No key needed. Install Ollama and run: ollama pull llama3.2", "无需API密钥。安装 Ollama 后运行：ollama pull llama3.2" },
			{ "One-click install / repair local AI", "一键安装 / 修复本地AI" },
			{ "Runs tools/setup_local_ai.ps1 in a console window.", "将在控制台窗口运行 tools/setup_local_ai.ps1。" },
			{ "No key needed. Everything stays on this machine.", "无需API密钥，全部在本机运行。" },
			{ "Local AI ready - %zu model(s) installed.", "本地AI已就绪——已安装 %zu 个模型。" },
			{ "More models: see tools/AI models/README.md", "想添加更多模型：见 tools/AI models/README.md" },
			{ "Arcs",                "弧线" },
			{ "Camps",               "阵营" },
			{ "Measures",            "措施对照" },
			{ "Neutral",             "中立" },
			{ "Camp A",              "阵营A" },
			{ "Camp B",              "阵营B" },
			{ "(click a country's camp button below to reassign)", "（点击下方各国的阵营按钮可重新归类）" },
			{ "Measures side-by-side", "双方措施对照" },
			{ "Shared / unattributed:", "共同 / 未归属：" },
			{ "civilization",        "文明" },
			{ "event",               "事件" },
			{ "city",                "城市" },
			{ "founded %s",          "建于 %s" },
			{ "ancient / unknown",   "古代 / 未知" },
			{ "Analyze similarities & differences", "分析异同（AI）" },
			{ "Clear analysis",      "清除分析" },
			{ "Simiducer",           "异同分析器###Simiducer" },
			{ "Your thoughts...",    "写下你的想法..." },
			{ "My thoughts:",        "我的想法：" },

			// --- City window ---
			{ "Founded %s", "建于 %s" },
			{ "Close",      "关闭" },

			// --- Biography window ---
			{ "Affiliated: %s",         "所属：%s" },
			{ "Timeline:",              "生平年表：" },
			{ "(no timeline entries)",  "（暂无年表）" },
			{ "Birthplace on Maps",     "地图查看出生地" },
			{ "Street View birthplace", "出生地街景" },

			// --- Event window ---
			{ "Civilization: %s",       "文明：%s" },
			{ "Most similar events:",   "最相似事件：" },
			{ "(no strong matches in the database)",   "（数据库中无高相似度事件）" },
			{ "Click a match to fly there and compare.", "点击条目飞往该地进行对比。" },

			// --- Credits roll ---
			{ "Credits",        "制作人员###Credits" },
			{ "Show music bar", "在屏幕上显示音乐栏" },
			{ "A journey through five thousand years", "穿越五千年的旅程" },
			{ "Created by",     "制作" },
			{ "Programming, design & data", "程序、设计与数据" },
			{ "Built with",     "技术支持" },
			{ "Special thanks", "特别感谢" },
			{ "The Hazel community",     "Hazel 社区" },
			{ "Wikipedia contributors",  "维基百科贡献者" },
			{ "and you - the explorer of history", "以及你——历史的探索者" },

			// --- Relation network ---
			{ "Network",    "网络" },
			{ "Tree",       "树状" },
			{ "Empires",    "帝国" },
			{ "People",     "人物" },
			{ "Events",     "事件" },
			{ "Everything", "全部" },
			{ "Lines: mentions / person / event / similar", "连线：提及 / 人物 / 事件 / 相似" },

			// --- Event tree / anchoring ---
			{ "Event tree",          "事件树###EventTree" },
			{ "Range (years)",       "范围（年）" },
			{ "Go to event",         "前往该事件" },
			{ "People alive:",       "在世人物：" },
			{ "Unaffiliated events", "其他事件" },
			{ "Anchor windows",      "固定窗口" },
			{ "Windows dock to fixed positions on screen.", "窗口停靠在屏幕上的固定位置。" },

			// --- Ask AI / selection context menu ---
			{ "Ask AI",          "询问AI###AskAI" },
			{ "Ask",             "提问" },
			{ "Search",          "搜索" },
			{ "Search cities...", "搜索城市…" },
			{ "Satellite (zoom in)", "卫星(近景)" },
			{ "Add to notes",    "添加到笔记" },
			{ "Related events:", "相关事件：" },
			{ "Ask anything about the historical database.", "针对历史数据库提出任何问题。" },

			// --- Soundtrack ---
			{ "Soundtrack",        "背景音乐" },
			{ "Put .mp3 / .wav files into assets/music", "将 .mp3 / .wav 文件放入 assets/music 目录" },
			{ "Rescan",            "重新扫描" },
			{ "(nothing playing)", "（未在播放）" },
			{ "Stop",              "停止" },
			{ "Volume",            "音量" },
			{ "Auto-next",         "自动连播" },

			// --- Notes ---
			{ "Notes",                    "笔记###Notes" },
			{ "New note",                 "新建笔记" },
			{ "(no notes yet)",           "（暂无笔记）" },
			{ "Select or create a note.", "选择或新建一条笔记。" },
			{ "Jump to year",             "跳转到该年份" },
			{ "Delete",                   "删除" },

			// --- Reader window ---
			{ "Search: %s",          "搜索：%s" },
			{ "Open in browser",     "在浏览器打开" },
			{ "Fetching article...", "文章获取中..." },
			{ "Source: Wikipedia (CC BY-SA)", "来源：维基百科（CC BY-SA）" },
			{ "Click 'Read here' on any civilization, event,", "在任意文明、事件、城市或人物上点击" },
			{ "city, or person to load its article.",          "“应用内阅读”即可载入文章。" },

			// --- M105: tabs / permissions ---
			{ "Civilizations",     "文明" },
			{ "Cities",            "城市" },
			{ "Analysis",          "时事分析" },
			{ "Alive: %zu",        "在世：%zu" },
			{ "Events: %zu",       "事件：%zu" },
			{ "(year %d)",         "（%d年）" },
			{ "+/- %d years",      "±%d年" },
			{ "(nobody in the databases is alive this year)", "（数据库中该年份无在世人物）" },
			{ "(no events in this window - widen the year range)", "（该时间窗内无事件——请扩大年份范围）" },
			{ "(select a civilization to also filter by polity)", "（选择一个文明可再按政权过滤）" },
			{ "Save to disk",      "保存到磁盘" },
			{ "owner: %s",         "创建者：%s" },
			{ "locked",            "已锁定" },
			{ "locked by %s",      "已被 %s 锁定" },
			{ "Lock",              "锁定" },
			{ "Unlock",            "解锁" },
			{ "(only the owner can unlock)", "（仅创建者可解锁）" },
			{ "Freeze this record: nobody can verify, edit or\nremove it until you unlock it.",
			  "冻结此记录：在你解锁之前，任何人都不能\n核实、编辑或删除它。" },

			// --- M106: the analysis loop ---
			{ "Pick one affair. Horizontal: every involved country, with strength of involvement. Vertical: each country's historical path into it. Facts come from Wikipedia/Wikidata; the model only judges salience.",
			  "选定一件时事。横向：所有牵涉国家及其关联强度。纵向：每个国家走到这一步的历史脉络。事实全部来自维基百科/维基数据；模型只做重要性判断。" },
			{ "e.g. Russian invasion of Ukraine", "例如：俄罗斯入侵乌克兰" },
			{ "Analyze",           "分析" },
			{ "Analyze selected: ", "分析选中事件：" },
			{ "fetching the article, then judging involvement...", "获取文章，判断牵涉国家..." },
			{ "working... (article -> judgement -> Wikidata grounding)", "分析中...（文章 → 判断 → 维基数据校准）" },
			{ "%zu countries, %zu people, %zu related", "%zu 个国家、%zu 位人物、%zu 个相关条目" },
			{ "(no analysis yet)", "（尚无分析）" },
			{ "Show on globe",     "在地球仪上显示" },
			{ "Show all arcs",     "显示全部连线" },
			{ "Countries (%zu)",   "国家（%zu）" },
			{ "Trace all histories", "追溯全部历史" },
			{ "Runs the vertical pass for every country, one at a\ntime (each is one LLM call + Wikidata lookups).",
			  "依次为每个国家运行纵向分析\n（每个国家一次LLM调用 + 维基数据查询）。" },
			{ "Fly to",            "飞到" },
			{ "Trace history",     "追溯历史" },
			{ "Retry",             "重试" },
			{ "Show chain on globe", "在地球仪上显示因果链" },
			{ "(chain on globe)",  "（因果链已显示）" },
			{ "tracing history: ", "正在追溯历史：" },
			{ "%s: %zu chain node(s)", "%s：%zu 个因果链节点" },
			{ "Deepen",            "深挖" },
			{ "Analyze THIS node as its own affair -\nthe loop that keeps digging.",
			  "把这个节点当作新的分析对象——\n不断深挖的循环。" },
			{ "Save",              "保存" },
			{ "Save all",          "全部保存" },
			{ "Key people",        "关键人物" },
			{ "Related events & policies", "相关事件与政策" },
			{ "Tip: tick 'Save to disk' above and every grounded node\nlands in the ingest layer - each analysis feeds the next.",
			  "提示：勾选上方“保存到磁盘”后，每个校准过的节点\n都会写入数据层——每次分析都在喂养下一次分析。" },
			{ "stopped",           "已停止" },
			{ " saved (unverified)", " 条已保存（未核实）" },
			{ " saved",            " 条已保存" },
			{ " chain node(s) saved (unverified)", " 个因果链节点已保存（未核实）" },

			// --- M107: pure-data web pipeline + Reader annotation ---
			{ "Web data (no AI)",  "网络数据（无AI）" },
			{ "AI judgement",      "AI判断" },
			{ "Entities from the article's wikilinks; types, coordinates\nand dates from Wikidata; involvement strength from mention\ncounts; causal chain from P828/P1542. Works without a key.",
			  "实体来自文章自身的维基链接；类型、坐标、日期来自维基数据；\n关联强度来自提及次数统计；因果链来自 P828/P1542。\n无需 API key。" },
			{ "The model judges who matters and how strongly, and can\ntrace per-country chains. Every fact still comes from\nWikidata. Needs an API key.",
			  "由模型判断谁重要、有多重要，并可逐国追溯因果链。\n所有事实仍来自维基数据。需要 API key。" },
			{ "working... (links -> Wikidata types/claims -> mention counts)",
			  "分析中...（链接 → 维基数据类型/关系 → 提及统计）" },
			{ "reading the article's links + Wikidata claims...",
			  "读取文章链接与维基数据关系..." },
			{ "%zu countries, %zu people, %zu related (data only, no AI)",
			  "%zu 个国家、%zu 位人物、%zu 个相关条目（纯数据，无AI）" },
			{ "source: %s",        "来源：%s" },
			{ "Causes & effects (Wikidata)", "前因与后果（维基数据）" },
			{ "Leading up to it:",  "导向此事：" },
			{ "Flowing out of it:", "由此引发：" },
			{ "(the knowledge graph has no cause/effect claims here -\nswitch to AI judgement to trace chains per country)",
			  "（知识图谱中此条目没有因果关系声明——\n切换到 AI 判断可逐国追溯因果链）" },
			{ "Annotate",          "标注实体" },
			{ "annotating...",     "标注中..." },
			{ "(%zu entities lit)", "（已点亮 %zu 个实体）" },
			{ "Colour every entity this article links to, using\nWikipedia's own links + Wikidata types. Person =\npurple, country = teal, event = gold, policy =\norange, city = cyan. Click one to navigate. No AI.",
			  "用维基百科自身的链接 + 维基数据类型给文中实体着色。\n人物=紫，国家=青，事件=金，政策=橙，城市=蓝。\n点击可导航。不使用 AI。" },
			{ "annotating from Wikipedia links + Wikidata...",
			  "正在从维基链接与维基数据标注..." },
			{ "%zu entities recognized - click any coloured phrase",
			  "识别出 %zu 个实体——点击任意着色词组即可导航" },

			// --- M108: dedup gate + info-window results + tab markers ---
			{ "[new]",              "[新]" },
			{ " already known",     " 条已在库中" },
			{ " conflict(s) - existing data kept", " 条冲突——保留了现有数据" },
			{ "(details in the Information window)", "（详情见信息窗口）" },
			{ "Show in Information window", "在信息窗口中显示" },

			// --- M109: one search box, auto web fallback ---
			{ "Topic: %s",          "题目：%s" },
			{ "Type a topic into the search box above.", "在上方搜索框输入题目。" },
			{ "no local matches - searching the web...", "本地无结果——正在搜索网络..." },

			// --- M136/M137: explicit analysis + the Analyze bracket ---
			{ "Analysis source:",   "分析来源：" },
			{ "bracket: %zu",       "分析篮：%zu" },
			{ " (not run yet)",     "（尚未运行）" },
			{ " (analyzing...)",    "（分析中……）" },
			// (window title: T() strips the ### suffix for lookup and
			// re-appends it, so the value is the bare name)
			{ "Analyze bracket",    "分析篮" },
			{ "Bracket",            "分析篮" },
			{ "Empty. Click Analyze on any event, person,\ncivilization or search result to collect it here.",
			  "空。点击任意事件、人物、文明或搜索结果上的\n“分析”即可收集到这里。" },
			{ "Show analysis",      "显示分析结果" },

			// --- M114: person-centric views + affair timeline ---
			{ "Related to %s",      "与 %s 相关" },
			{ "(all years)",        "（全部年份）" },
			{ "Open civilization",  "打开所属文明" },
			{ "Related events: %d - listed in the Events tab", "相关事件：%d 个——见 Events 标签页" },
			{ "Timeline",           "时间线" },
			{ "(%zu dated nodes - click to fly there)", "（%zu 个有年份的节点——点击飞往）" },
			{ "(the affair)",       "（本事件）" },

			// --- M115: event card + bidirectional people/events + analyze-anything ---
			{ "current affairs",    "时事" },
			{ "Related: %zu",       "相关：%zu" },
			{ "(at year %d)",       "（%d 年）" },
		};
		return kZh;
	}

	const char* T(const char* english)
	{
		if (s_Language == Language::English || !english)
			return english;

		// Ring of buffers so several T() calls can coexist in one statement.
		static thread_local std::string s_Ring[8];
		static thread_local int s_RingIdx = 0;

		std::string key = english;
		std::string suffix;
		const size_t hh = key.find("##");
		if (hh != std::string::npos)
		{
			suffix = key.substr(hh);
			key.resize(hh);
		}

		const auto& table = Table();
		auto it = table.find(key);
		if (it == table.end())
			return english;   // untranslated — pass through

		std::string& buf = s_Ring[s_RingIdx++ & 7];
		buf = it->second + suffix;
		return buf.c_str();
	}

} // namespace HistoricalMap
