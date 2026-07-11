# Simiducer / AI 半 —— 诊断与重做方案

> 针对 `HistoricalMapApp` 的"多元素综合分析 + AI 沟通 + 上球可视化"这半(即异同分析器 Simiducer)。
> 数据摄入 / grounding / globe 渲染那半做得好,不在本文范围。诊断基于通读
> `HistoricalMapLayer.cpp`(10,963 行)+ `AIService.cpp` / `EventAnalysis.cpp` / `LlmAskClient.cpp` /
> `EntityExtractor.cpp` / `WebEntityGraph.cpp` / `SearchHub.cpp`,证据均带行号。

---

## 一、一句话诊断

"综合再分析用户选中的多个元素"今天实际是:一份 **≤4 项、成对展开、纯英文、词袋 TF-IDF** 的
**离线字符串报告**(`ComposeComparisonAnalysis`),当作 **散文**塞进一个 **通用 220 词 chatbot**
(`RunAsk`),其输出只有在模型 **自愿** 吐出一段通用 `[[VIZ]]` 标记块时才上球,而那一步
**丢掉了对比本身的结构**。真正结构化、且连着 globe 的 AI(`EventAnalysis` / Perspectives)只吃
**单个** affair,从未接到多元素对比上。M141 那次重构把专属的 Simiducer 界面溶进了这个聊天框 ——
这就是你不满意的根。

---

## 二、确认的弱点(带证据)

**W1 · 专属界面被重构没了(M141)。** `HistoricalMapLayer.cpp:9957` `// M141: THE ask system
(the Simiducer is gone).`;`:3324` `// Ask AI window (M141) ... replacing the Simiducer.`。对比篮被
改名 "materials",每个收集按钮变成 `+ Ask AI`,对比只在 `m_Basket.size() >= 2` 时把 digest 注入
聊天(`:10013`)。残留不一致:web 命中按钮仍写 "Compare"(`:6841`)但调 `AddToAskBasket`。

**W2 · "N 元素"名不副实:上限 4、内部成对。** `ComposeComparisonAnalysis`(`:9156`):
`:9290` `if (items.size() >= 4) break; // keep the report readable`;`:9332` 双重循环 `for a<b`
产出全对 "A vs B" 文本块。4 个元素 = 6 段独立 A-vs-B,没有跨集合主题、排序、聚类。
`AIService::Ask` 的 compare 路径更是严格 A-vs-B(`AIService.cpp:428`),永远只看两个。

**W3 · 相似度只有事件×事件,且是浅层词袋。** 数值相似度仅当两项都是事件时才算
(`:9395` `if (A.EventIndex >= 0 && B.EventIndex >= 0)`)。人物/文明/城市/web 对只有年份重叠 +
haversine 距离 + token 交集。`SimilarityIndex` 是 name×2/desc×1/civ×1.5 的 TF-IDF 余弦,表达不了
"为什么不同",只有词面重叠。

**W4 · 对比结果零球面几何。** `ComposeComparisonAnalysis` 返回 `std::string`,消费方只有聊天
digest(`:10014`)和 ImGui 文本渲染(`:3362`)。唯一上球通道是模型可选的 `[[VIZ]]`
(`VizToolPrompt :8923` / `ApplyVizDirectives :9055`):**对模型可选**("omit entirely")、
**必须配好 LLM**、marks/links 只带自由文本 note + 颜色,**不编码任何异同结构**;上限 12 marks/8 links。
`ComposeComparisonAnalysis` 里算好的年份重叠/距离/相似度,在上球前全被拍平成散文扔掉。

**W5 · 中文全线断(不止相似度)。** 三处独立 TF-IDF/分词器
(`SimilarityIndex.h:120`、`AIService.cpp:169`、`:9308`)都用 `std::isalnum` 逐字节扫描 —— UTF-8 的
中文字节(≥0x80)不是 isalnum,**每个汉字都 flush 空 buffer,中文贡献零 token**,纯中文条目向量全零、
匹配不到任何东西。更深:所有 grounding 硬编码 `en.wikipedia.org` / `www.wikidata.org`
(`EventAnalysis.cpp:130/151/177`、`EntityExtractor.cpp:222/271`),schema 要求"exact English
Wikipedia title",纯中文议题直接 "No Wikipedia article found"。聊天回复能切中文,但底层结构/可视化
管线是英文 only。

**W6 · 其它:** 缓存键是 `std::hash` 拼文件名(`LlmAskClient.cpp:108`)—— 碰撞会串档、不可移植、
永不过期(问"俄乌战争"永远拿几个月前的旧答案);`max_tokens:1024` 硬编码(`:155/166/317`)会把
10 国+8 人+8 相关的 JSON 截断,容错解析静默丢尾;grounding 全串行(每题秒到十几秒);手搓 JSON
取"第一个 summary/content"易被散文误配;路由靠关键词子串(`AIService.cpp:317`)而非模型判断。

---

## 三、重做方案(按杠杆从高到低)

### P1 · 给多元素对比一个结构化 LLM schema(最高杠杆)

把 `RunAsk` 的散文对比,换成 **强制 JSON 契约**,让模型按维度产出异同,而不是写小作文。建议契约:

```json
{
  "dimensions": [
    {"axis": "时间", "kind": "difference",
     "note": "秦制中央集权 vs 罗马共和分权,相隔约两百年",
     "members": {"qin": "公元前221统一", "rome": "公元前509共和"}},
    {"axis": "治理形态", "kind": "similarity",
     "note": "都建立了跨地域的官僚/法律体系", "members": {...}}
  ],
  "clusters": [{"label": "帝国建构", "members": ["qin","rome","persia"]}],
  "throughline": "≤40 字总纲:这几项共同回答了什么问题",
  "viz": [
    {"op":"link","a":"qin","b":"rome","axis":"治理形态","kind":"similarity","weight":0.7},
    {"op":"mark","id":"qin","group":"帝国建构"}
  ]
}
```

要点:①**N 元素一次性**(去掉 ≤4、去掉成对展开),让模型跨整个集合找主题/聚类/总纲;
②`viz` 直接由结构产出(见 P3),不再是可选的事后 `[[VIZ]]`;③离线 digest 仍作 RAG 上下文喂进去,
但输出契约化、可机器消费。`PerspectivesSystemPrompt`(`EventAnalysis.cpp:523`)已经证明你能写好
结构化 schema —— 把它从"单议题两分"推广到"多元素多维异同"即可。

### P2 · 一套 CJK-aware、跨所有元素类的相似度(替换三套英文分词器)

- 立即修 bug:分词按 **Unicode code point** 走,中文用 **bi-gram / tri-gram**(汉字 2-gram 是中文检索
  的标准做法),英文仍按词;一处实现,`SimilarityIndex` / `AIService` / `ComposeComparisonAnalysis`
  **共用**(现在是三份各带各的 stopword,都带同一个中文 bug)。
- 覆盖所有元素类:不止事件×事件。给每个 Element(Civ/City/Person/Event)建一份 TF-IDF 向量,
  余弦可跨类比较(文明 vs 事件也能给分)。
- 进阶(可选):有 API key 时用 embedding(本地或云)算语义相似,离线回退到 n-gram TF-IDF ——
  和你现有"离线先答、LLM 增强"的分层完全同构。

### P3 · 对比直接产球面几何(把维度映射到视觉通道)

不再依赖模型自愿吐 `[[VIZ]]`。由 P1 的结构化结果**确定性**生成球面标记:

| 对比结构 | 视觉通道(globe) |
|---|---|
| 元素本体 | 震中/节点环(已 grounded 的真实坐标) |
| 相似维度 similarity | 两节点间**弧**,颜色=该轴,粗细/透明=weight |
| 差异维度 difference | 虚线弧 或 断口,标注该轴 |
| 时间差 | 弧的曲率 / 沿时间轴的偏移(你已有 year ribbon) |
| 聚类 cluster | 同色光晕 / 同一 group 的节点共享色 |
| throughline 总纲 | 顶部一行字 + 所有弧汇聚的重心 |

`EventAnalysis` 的 arc 渲染(震中→国家大圆弧,颜色/透明=强度)已经能画这类东西 —— 复用它,
把"单 affair→国家"换成"元素→元素,按异同轴着色"。

### P4 · 让 Simiducer 有自己的界面(不再是 chatbot 特例)

对比篮 → 一个**专属对比面板**:上半是结构化异同(按维度分组、可点跳转),下半才是可选的追问对话。
现在是反过来的(聊天为主、对比是注入的 digest)。保留 Ask AI,但把"多元素综合分析"从它里面**独立出来**。

### 横切修复(顺手做)

CJK 维基兜底(`zh.wikipedia.org` + Wikidata 中文标签)· 缓存加版本号+TTL(时事类短 TTL)·
`max_tokens` 提到 4096 并对超长 schema 分页 · JSON 解析改成锚定到 ```json 代码块/顶层对象 ·
路由改用模型判断(`AIAnswer` 已有 `SuggestAnalysis/SuggestPerspectives` 字段,让模型填而非关键词猜)。

---

## 四、真正的大招:把 Unity Simiducer 引擎接过来做这半

两个项目是**同一个愿景的两层,且正好互补**:

- **Hazel(HistoricalMapApp)**:Data 半强(摄入/grounding/globe/时间轴),Analysis-Viz 半弱(本文诊断的)。
- **Unity Simiducer**(这几天搭的):Analysis-Viz 半强,但没有真实数据。它的 Core 已经是你这半缺的东西,
  而且 **59 项测试兜底**:`GraphModel`(N 元素图 + 度数)、`Pathfinder`(两元素最短连接链,BFS)、
  `ForceLayout`(确定性布局)、`Slice`(A/T/R 三轴切片 + 焦点 + 时间回放)、`Cinematic`(一键出片)。

**它恰好补齐 P1–P4 的每一条**:N 元素结构化(不是 ≤4 成对)、连接路径(不是词面相似)、
可切片可视化(不是文本块)、确定性(可复现/可出片)。

### 落地三选一

**A(推荐)· C++ 就地端口。** 把 Unity Core 那几百行纯逻辑(全部无 UnityEngine 依赖,本就是可移植设计)
翻成 C++ 放进 `knowledge/`:`GraphModel` / `Pathfinder` / `ForceLayout` / `Slice`。映射关系:
```
BasketItem            → Concept（id/name/domainId=ElementCategory/time/abstraction）
元素类别 Civ/City/... → A 轴（Civilization 最抽象 → Event 最具体）
grounded year         → T 轴
相似度(P2) / Wikidata 关系(P828因果/P710参与/P17国家) → Relation（有向、带 type、weight）
Pathfinder            → "这两个选中元素怎么连起来" 的可视链
ForceLayout           → 把选中元素摆成一张小星座（可叠在 globe 上，或独立面板）
```
保留你满意的 Hazel 主体,只换掉弱的这半。

**B · Hazel 当数据后端,喂 Unity 前端。** Hazel 的摄入/grounding 产出 → 导出成 Simiducer 的
`ConceptPack` JSON → Unity 端渲染。适合你想把可视化整个搬到 Unity 的情况。

**C · 共用 schema 最轻量。** 只定义一个中间格式:Hazel 把当前对比篮导出成 Simiducer ConceptPack
(Element→Concept、相似度/Wikidata 关系→Relation),Unity 那边已经能直接吃这个格式渲染。
先用它验证"结构化对比图"好不好用,再决定 A 还是 B。

**建议顺序**:先 C(一天,验证价值)→ 若成立走 A(把 Core 端口进 Hazel,原地补齐,不动你满意的部分)。

---

## 五、里程碑

1. **修 CJK 分词 bug + 合并三套 tokenizer**(P2 第一步)—— 最小改动,立刻让中文可用。
2. **结构化对比 schema**(P1)—— 把 `RunAsk` 的散文对比换成 JSON 契约。
3. **对比→球面几何**(P3)—— 复用 EventAnalysis 的 arc 渲染,按异同轴着色。
4. **共用 ConceptPack 验证**(大招路径 C)—— 导出对比篮 → Unity 渲染,验证结构化图的价值。
5. **Simiducer 专属面板**(P4)+ 视情况把 Core 端口进 C++(路径 A)。
6. 横切:CJK 维基兜底、缓存版本化、max_tokens、健壮 JSON、模型路由。

---

*诊断证据来自对 knowledge/ 全部实现 + HistoricalMapLayer.cpp 的通读,行号可复查。
Unity Simiducer 侧对应 `Simiducer/Assets/Simiducer/Scripts/Core`(GraphModel/Pathfinder/ForceLayout/Slice/Cinematic)。*
