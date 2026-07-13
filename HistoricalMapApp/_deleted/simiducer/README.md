# simiducer/ — Unity Simiducer 引擎的 C++ 端口(A 路径)

把 Unity Simiducer 的 Core(引擎无关的纯逻辑)逐块端口到 Hazel,原地补齐
HistoricalMapApp 的"异同分析器 / AI 可视化"这半。每块保持零 Hazel 依赖,先用 g++ 单测,再接进 app。

## ⚠️ 构建约定(重要)
- **头文件(.h)放这里**(`src/knowledge/simiducer/`),会被 premake 的 `src/**.h` 收进工程,
  但只在被 include 时才编译;都是自包含 STL,单独存在不影响构建。
- **测试(.cpp)一律放 `HistoricalMapApp/tests/simiducer/`(在 src 之外)**。因为 premake
  用 `files{ "src/**.cpp" }` glob,任何 src 下的 .cpp 都会被编进 app —— 测试的 main() 会和
  app 冲突。**src/knowledge/simiducer/ 下永远不要放 .cpp。**
- 改了文件结构后,记得跑 `scripts\Win-GenProjects.bat` 重新生成工程。

## 命令行跑测试(不进 VS 构建)
```
cd HistoricalMapApp
g++ -std=c++17 -O2 -I src/knowledge/simiducer tests/simiducer/SimiducerText_test.cpp -o t1 && ./t1
g++ -std=c++17 -O2 -I src/knowledge/simiducer tests/simiducer/graph_test.cpp        -o t2 && ./t2
```

## 已落地(g++ 全绿)

- **`SimiducerText.h`** —— CJK-aware 分词 + 泛型 TF-IDF。替换三套会丢中文的英文分词器。
  sim(秦始皇,罗马) 从 0 → 0.25。可跨所有元素类,不再只事件×事件。
- **`ConceptGraph.h`**(← GraphModel)—— N 元素 → 概念图 + 度数(R 轴)+ 无向邻接。
- **`Pathfinder.h`**(← Pathfinder)—— 两元素最短连接链(BFS);外加 `SimilarityRelations`:
  用 TF-IDF 给篮子里每对相似度≥阈值的元素连边 —— **无 LLM、中文可用,篮子自动成图可追路径**。

## 接线(修 W5 中文 bug,替换现有三处)
- `SimilarityIndex.h` → 用 `SimiducerText::TfidfIndex`,索引从"只事件"扩到全元素。
- `AIService::RefreshDfCache`(AIService.cpp:169)分词 → `SimiducerText::Tokenize`。
- `HistoricalMapLayer.cpp` 的 `ComposeComparisonAnalysis` 本地 tokenize(~:9173/:9308)→ 同上。

## 待端口(按 SIMIDUCER_REDESIGN.md)
- `ForceLayout.h`(← ForceLayout):确定性布局,把对比篮摆成小星座(可叠 globe 或独立面板)。
- `Compare.h`:结构化异同 schema(P1)+ 维度→球面视觉通道映射(P3)。

映射:BasketItem→Concept(category=A轴,year=T轴);相似度(SimiducerText)+ Wikidata 关系
(P828 因果/P710 参与/P17 国家)→ Relation(有向、带 type、weight)。

> B 路径(Hazel 当数据后端喂 Unity)留到 A 做完再试。
