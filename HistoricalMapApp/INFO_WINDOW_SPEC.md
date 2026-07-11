# Info 窗口按钮 —— 目标设计(spec,稍后实现)

> 用户口述、Claude 整理。作用范围:文明 / 事件 / 人物 / 城市 四种信息窗**统一**成同一套按钮。
> 现状行号基于 `src/core/HistoricalMapLayer.cpp`(文明窗最全)。**本文只是设计,尚未实现。**

## 一、目标按钮集(从 10 个精简到 5 个)

| 目标按钮 | 由现在的什么变来 | 说明 |
|---|---|---|
| **Read here** | 保留(`Read here##civ` :2611) | 阅读模式(OpenReader),不变。 |
| **Development**(原 Analyze) | 改造 `Analyze##civ`(:2621)+ **吸收** `Generate events/people (AI)`(:2642/:2655) | 核心功能,见下。 |
| **Add to AI library**(原 + Ask AI) | 语义改造 `+ Ask AI##addciv`(:2837) | 只收集进 AI 库,**不立即 ask**;分析/对话在库里做,见下。 |
| **Open Wikipedia** | 保留(:2629) | 不变。 |
| **Open in Google Maps** | 保留(:2632) | 不变。 |

## 二、删除 / 合并

- ❌ **Ask AI for events here, then**(:2767)—— 直接删,没用。
- ❌ **Generate events (AI)** / **Generate people (AI)**(:2642/:2655)—— 不再是独立按钮,**并入 Development**(Development 过程里 AI 顺带生成相关人物/事件)。
- ❌ **Favorite**(:2852)—— 别处已有,信息窗不需要。
- ❌ **Fetch from Wikipedia**(:2863)—— 别处已有(且选中时已自动抓摘要),信息窗不需要。

## 三、Development(原 Analyze)—— 这半的核心

点击后,对当前这个主信息(文明/事件/人物/城市)做一次"发展性"分析:

1. **Wiki + AI 互相弥补**:维基给事实底料,AI 补全/连接/解读,共同形成这条主信息的
   **概括(summary)** 与 **发展(development,即它如何演变/前因后果)**。
   (对应诊断里 EventAnalysis 的纵向因果链 + 摘要,但入口从"单 affair"变成"信息窗里这一项"。)
2. **产出 data 元素点并归类**:把分析中冒出的实体抽象成 data 元素,按四类
   (Civilization / City / Person / Event,见 `Elements.h`)**归类**。
3. **上球可点**:这些元素点落到 globe 上,**可点击**(点进去又是一个可 Development 的主信息 → 递归)。
4. **Save to disk = 分层落盘门(见第五节,已定)**。

## 四、Add to AI library(原 + Ask AI)—— 收集,不即问

- 点它 = 把这条信息**加进 AI 库**(原对比篮),**不会立刻 ask AI**。
- 真正的分析与对话发生在**打开 "Ask AI 库"之后**:那时 AI 才对库里所有信息做分析,并提供
  **有上下文的对话式问答**。
- 即:按钮只管"攒料",AI 的分析/对话是库视图里的独立动作。(纠正现在"+ Ask AI 即弹对话窗"的耦合。)

## 五、Save to disk —— 分层落盘门(已定)

不做"单一人工授权"(瓶颈 + 只管谁能写、不管写得对不对)。改成**两层 + 自动把门 + 人工兜底**,
全部扩展现有 `Provenance`(curated > verified > ingested + Owner/Locked)与 `Elements.h`
(Unclassified→pending)模型,不推翻重来。

**判定流程:**

1. **进个人库(无门)**:勾了 Save to disk,元素**先无条件写入当前 Profile 的个人库**。
   闭环自由生长,风险为零(只是你自己的)。
2. **novelty 判定(用端口的 SimiducerText)**:算新元素与**同类**已有元素的 TF-IDF 相似度。
   - **高匹配 → merge**:并入那个已有元素(追加 mention / 来源 / 关系边),强化节点,**不是丢弃**。
   - **低匹配 → 新建**元素。
3. **晋升共享/权威库 = 三信号自动门**(都过 → 自动晋升):
   - **Grounded**:过 Wikidata 漏斗(有 QID + 坐标 + 日期),非模型凭空;
   - **Novel**:第 2 步判为真新增;
   - **Corroborated**:多个独立 Profile / 多次分析产出同一元素(众数背书)。
4. **只过一部分 → 待审队列**(即现有 `Unclassified→pending`),此时**人工兜底**:被授予
   **策展人/审核者角色**的用户对队列做 `Verified`(复用现有 Provenance.Verified 签字位)。
   —— 用户原"给权限"的想法,落成"共享层的策展人角色",而非每条卡人。
5. **curated 文件永远只读**,不受影响。

一句话:Save to disk → 先进个人库;高匹配 merge、低匹配新建;Grounded && Novel && Corroborated
→ 自动进共享库;否则进待审队列等策展人 Verified。

## 六、实现时的落点(备忘)

- 五个信息窗的按钮块:文明 ~2610、城市 ~3050、事件 ~3146、人物 ~3790,以及"焦点城市/国家"小窗
  ~2923/2954。统一成第一节的 5 按钮。
- Development 复用现有 `EventAnalysis`(纵向因果链)+ `Elements.h`(四类归类)+ ingest 落盘 +
  arc/pin 上球。
- Save-to-disk 分层门:novelty/merge 用刚端口的 `SimiducerText`/`ConceptGraph`;个人库/共享库 =
  给 ingest 记录加一层 scope(personal / shared)叠在现有 Owner/Verified 之上;Grounded 复用
  现有 Wikidata 漏斗;Corroborated 需记录"同一元素被几个 owner 独立写过"。
- "Ask AI 库"视图 = 现有 Ask AI 窗改造:去掉"一加就问",改成库列表 + 显式"分析/对话"。
