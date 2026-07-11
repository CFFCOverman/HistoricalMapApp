// Standalone test for ConceptGraph.h + Pathfinder.h — g++ only, no engine.
#include "Pathfinder.h"
#include <cstdio>
#include <string>

using namespace HistoricalMap::Simiducer;
namespace ST = HistoricalMap::SimiducerText;

static int g_fail = 0;
static void check(bool c, const char* label) { std::printf("  %s  %s\n", c ? "PASS" : "FAIL", label); if (!c) g_fail++; }

static Concept C(const char* id, const char* name, const char* cat, float t) { Concept c; c.Id = id; c.Name = name; c.Category = cat; c.Time = t; return c; }
static Relation R(const char* a, const char* b) { return Relation{ a, b, RelationType::Influences, 1.0f }; }

int main()
{
	std::printf("== ConceptGraph / Pathfinder 测试 ==\n\n[1] 图与度数\n");
	std::vector<Concept> cs = {
		C("turing", "图灵机", "event", 1936),
		C("test",   "图灵测试", "event", 1950),
		C("ml",     "机器学习", "event", 1959),
		C("nn",     "神经网络", "event", 1986),
		C("trans",  "Transformer", "event", 2017),
		C("gpt",    "GPT", "event", 2020),
		C("island", "孤立概念", "event", 2000),   // 不连通
	};
	std::vector<Relation> rs = {
		R("turing","test"), R("test","ml"), R("ml","nn"), R("nn","trans"), R("trans","gpt"),
	};
	ConceptGraph g; g.Build(cs, rs);
	check(g.Count() == 7, "7 概念");
	check(g.Degree("ml") == 2, "机器学习 度数 2(test,nn)");
	check(g.Degree("turing") == 1, "图灵机 度数 1");
	check(g.NormalizedR("ml") > 0.0f && g.NormalizedR("ml") <= 1.0f, "归一化 R 在 (0,1]");
	check(g.Get("gpt") && g.Get("gpt")->Name == "GPT", "按 id 取到 GPT");

	std::printf("\n[2] 最短连接链\n");
	auto path = ShortestPath(g, "turing", "gpt");
	std::string joined;
	for (size_t i = 0; i < path.size(); ++i) { if (i) joined += " -> "; joined += path[i]; }
	std::printf("    %s\n", joined.c_str());
	check(path.size() == 6 && path.front() == "turing" && path.back() == "gpt", "图灵机→GPT 6 跳,端点正确");
	bool adjacent = true;
	for (size_t i = 1; i < path.size(); ++i)
	{
		bool ok = false;
		for (auto& nb : g.Neighbors(path[i - 1])) if (nb == path[i]) { ok = true; break; }
		if (!ok) adjacent = false;
	}
	check(adjacent, "每跳真实相邻");
	check(ShortestPath(g, "turing", "island").empty(), "不连通返回空");
	check(ShortestPath(g, "gpt", "gpt").size() == 1, "自身到自身 = 单点");
	check(ShortestPath(g, "turing", "ghost").empty(), "缺失 id 返回空");

	std::printf("\n[3] 相似度成图(无 LLM,篮子自动可连)\n");
	// 三个概念,doc 决定相似度:0/1 共享中文词,2 无关
	std::vector<Concept> sc = { C("qin","秦始皇","person",-221), C("rome","罗马帝国","civilization",-27), C("photo","光合作用","event",1779) };
	std::vector<std::vector<ST::Field>> docs = {
		{ {u8"秦始皇", 2.0f}, {u8"统一 中国 建立 中央集权", 1.0f} },
		{ {u8"罗马帝国", 2.0f}, {u8"凯撒 建立 中央集权 行省", 1.0f} },
		{ {u8"光合作用", 2.0f}, {u8"叶绿体 氧气", 1.0f} },
	};
	auto simRel = SimilarityRelations(sc, docs, 0.05f);
	bool qinRome = false, qinPhoto = false;
	for (auto& r : simRel) { if ((r.From=="qin"&&r.To=="rome")||(r.From=="rome"&&r.To=="qin")) qinRome = true; if (r.From=="photo"||r.To=="photo") qinPhoto = true; }
	check(qinRome, "秦↔罗马 有相似边(共享 建立/中央集权)");
	check(!qinPhoto, "光合作用 无相似边(无关)");
	ConceptGraph sg; sg.Build(sc, simRel);
	check(ShortestPath(sg, "qin", "rome").size() == 2, "篮子里 秦→罗马 可连");

	std::printf("\n");
	if (g_fail == 0) { std::printf("== 全部通过 ==\n"); return 0; }
	std::printf("== 失败 %d 项 ==\n", g_fail); return 1;
}
