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
			{ "Loading...",           "加载中..." },
			{ "Wikipedia summary:",   "维基百科摘要：" },
			{ "Fetch failed: %s",     "获取失败：%s" },
			{ "No civilization in the database matches this point at year %d.", "数据库中没有文明在 %d 年覆盖该地点。" },
			{ "Click a civilization on the map (or in the Active list)", "点击地图上的文明（或活跃文明列表）" },
			{ "to see its details.",                                     "查看详细信息。" },

			// --- Comparison window ---
			{ "Basket empty. Click 'Add to comparison' on a",  "对比篮为空。请在文明 / 事件 / 城市上" },
			{ "civilization / event / city to add it here.",   "点击“加入对比”将其添加到这里。" },
			{ "Attribute",           "属性" },
			{ "Type",                "类型" },
			{ "Time",                "时间" },
			{ "Description",         "描述" },
			{ "Keywords / mentions", "关键词 / 关联" },
			{ "Remove",              "移除" },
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
