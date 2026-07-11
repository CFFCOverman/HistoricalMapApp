# HistoricalMapLayer 解耦方案(按 Hazel 规范)

## 问题
`src/core/HistoricalMapLayer.cpp` ≈ **1.1 万行**,一个 god-object 把生命周期、五种信息窗、
设置菜单、搜索/ingest、Analysis、Ask AI、globe 渲染全挤进**一个 translation unit**。
编译慢、易冲突、难测、难维护。刚改信息窗按钮就得在万行里 grep 定位——正是这个味道。

## Hazel 规范参照
- **Hazelnut 的 Panels/ 模式**:编辑器把 UI 拆成独立面板类(`SceneHierarchyPanel`、
  `ContentBrowserPanel`),各自持有 context(`Ref<Scene>`),`EditorLayer` 只编排。
- **模块文件夹**:`src/core / world / data / knowledge / net / media`,premake 的 includedirs
  已把这些目录加进来,所以 quoted include 跨模块可解析。
- **premake glob**:`files{ "src/**.h", "src/**.cpp" }` —— **新增 .cpp 无需改 premake**,
  只要新目录里有 quoted include 需求时,把该目录加进 includedirs 列表。
- 先例:`src/knowledge/simiducer/`(Unity Core 的 C++ 端口)已经是这个模块化写法。

## 阶段一(低风险,先做):god-file 按职责拆成多个 .cpp,同一个类

C++ 允许**同一个类的方法定义分布在多个 .cpp**。把 `HistoricalMapLayer::DrawXxx(...)` 等
方法定义搬到新文件里,**类声明(.h)不动、成员访问不变、行为等价**,premake 自动收录。
风险极低(纯搬运),编译产物等价。建议切分:

```
src/core/
  HistoricalMapLayer.cpp         生命周期:OnAttach/OnUpdate/OnEvent/LazyInit/OnDetach + 顶层编排
  panels/
    Panel_Info.cpp               五种信息窗:civ / event / city / person + 焦点城市/国家小窗
    Panel_Menu.cpp               设置菜单(语言/显示/数据/AI/音轨)
    Panel_Search.cpp             搜索框 + ingest + Save-to-disk
    Panel_Analysis.cpp           Analysis tab / Analyze bracket / viz overlay
    Panel_AskAI.cpp              Ask AI 库窗(收集 + 分析/对话)
  render/
    Render_Globe.cpp             RenderGlobe / 相机 / 标记
```
(都仍是 `HistoricalMapLayer::` 的方法,只是分文件。)迁移做法:一次搬一组方法 → 你 build 一次
→ 绿了再搬下一组。因为我编不了 Hazel,每步靠你的 VS 编译兜底。

## 阶段二(深解耦,后做):Panel 抽成独立类(仿 Hazelnut)

把每个 panel 从"HistoricalMapLayer 的方法"升级成**独立类**,持有一个聚合 context:
```cpp
struct HistoricalMapContext {          // 只读引用 + 少量回调,不暴露 layer 全部私有态
    const RegionDatabase*  Regions;    const EventDatabase* Events;
    const PersonDatabase*  People;     const CityDatabase*  Cities;
    SliceState*            Slice;      /* 选中/年份/导航回调... */
};
class InfoPanel   { public: void OnImGui(HistoricalMapContext&); };
class AnalysisPanel { ... };
class SearchPanel   { ... };
```
`HistoricalMapLayer` 退化成"装配 + 编排":建 context、依次 `panel.OnImGui(ctx)`。
好处:每个 panel 独立、可复用、**可单测**(和我们端口的 SimiducerText/ConceptGraph 一样跑 g++)。
异同分析器(Simiducer 半)自然落成一个 `ComparePanel`,消费 `src/knowledge/simiducer/` 的
`ConceptGraph`/`Pathfinder`/相似度。

## 迁移顺序建议
1. `Panel_Info.cpp`(最大块,也是我们正在改的——先把它搬出去,以后改按钮不用再翻万行)。
2. `Panel_Search.cpp` / `Panel_Analysis.cpp`。
3. `Panel_AskAI.cpp` / `Panel_Menu.cpp` / `Render_Globe.cpp`。
4. 阶段二:择一 panel 试点抽成独立类 + context,验证手感后推广。

## 备注(本次已做)
信息窗按钮改造已按 `INFO_WINDOW_SPEC.md` 落地(civ + event/city/person + 焦点城/国):
`Analyze→Development`、`+ Ask AI→Add to AI library`、删"立即弹窗 Ask AI"与 civ 的
Generate/Favorite/Fetch/Ask-AI-for-events。einf/pinf/web 等**非实体面板**只做了同名标签统一,
其"立即 Ask AI"暂留(不在实体信息窗范围),阶段一搬 Panel 时一并规整。
