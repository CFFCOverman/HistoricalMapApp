// Standalone unit test for SimiducerText.h — CJK-aware tokenizer + TF-IDF.
#include "SimiducerText.h"
#include <cstdio>
#include <string>

using namespace HistoricalMap::SimiducerText;

static int g_fail = 0;
static void check(bool cond, const char* label)
{
	std::printf("  %s  %s\n", cond ? "PASS" : "FAIL", label);
	if (!cond) g_fail++;
}
static bool has(const std::vector<std::string>& v, const std::string& t)
{
	for (auto& x : v) if (x == t) return true;
	return false;
}

int main()
{
	std::printf("== SimiducerText 测试 ==\n\n[1] 分词\n");
	auto q = Tokenize(u8"秦始皇");
	check(has(q, u8"秦始") && has(q, u8"始皇"), "中文产出重叠 bigram(秦始/始皇)");

	auto e = Tokenize("AI and GPT-3");
	check(has(e, "ai") && has(e, "gpt") && !has(e, "and"), "英文分词 + 去停用词(ai/gpt,去 and)");

	auto mix = Tokenize(u8"Transformer 注意力机制");
	check(has(mix, "transformer") && has(mix, u8"注意") && has(mix, u8"意力"), "中英混排都出词");

	// 关键回归:纯中文文档不能是空向量(旧 bug 的核心)
	std::printf("\n[2] 纯中文相似度(旧 bug 回归)\n");
	std::vector<std::string> docs = {
		u8"秦始皇 统一 中国 建立 中央集权 郡县制",   // 0
		u8"罗马 帝国 凯撒 建立 中央集权 行省制",       // 1  与0共享 建立/中央集权
		u8"光合作用 叶绿体 氧气 二氧化碳",             // 2  无关中文
		"Photosynthesis chloroplast produces oxygen"    // 3  英文
	};
	TfidfIndex idx;
	idx.Build(docs);
	check(idx.Size() == 4, "索引 4 文档");

	float s01 = idx.Similarity(0, 1);
	float s02 = idx.Similarity(0, 2);
	float s03 = idx.Similarity(0, 3);
	std::printf("    sim(秦,罗马)=%.3f  sim(秦,光合)=%.3f  sim(秦,英文)=%.3f\n", s01, s02, s03);
	check(s01 > 0.0f, "秦↔罗马 相似度 > 0(中文不再匹配不到!)");
	check(s01 > s02, "共享概念的两条 > 无关中文");
	check(s02 == 0.0f || s02 < s01, "无关中文低分");
	check(s03 == 0.0f, "中文题材与英文题材 0 分");

	std::printf("\n[3] 英文仍可用 + 边界\n");
	std::vector<std::string> en = {
		"Roman Empire founded by Augustus centralized power",
		"Han Dynasty centralized imperial bureaucracy power",
		"quantum entanglement particle physics"
	};
	TfidfIndex ei; ei.Build(en);
	check(ei.Similarity(0, 1) > 0.0f, "英文共享词 > 0(power/centralized)");
	check(ei.Similarity(0, 2) == 0.0f, "英文无关 = 0");
	check(idx.Similarity(0, 0) > 0.99f, "自相似 ≈ 1");

	// 加权字段:标题权重更高
	std::printf("\n[4] 加权字段 + TopSimilar\n");
	std::vector<std::vector<Field>> wdocs = {
		{ {u8"图灵机", 2.0f}, {u8"可计算性 抽象 模型", 1.0f} },
		{ {u8"图灵测试", 2.0f}, {u8"机器 智能 对话", 1.0f} },
		{ {u8"叶绿体", 2.0f}, {u8"光合 作用", 1.0f} },
	};
	TfidfIndex wi; wi.Build(wdocs);
	auto top = wi.TopSimilar(0, 2);
	check(!top.empty() && top[0].Index == 1, "图灵机 的最相似是 图灵测试");

	std::printf("\n");
	if (g_fail == 0) { std::printf("== 全部通过 (CJK bug 已修) ==\n"); return 0; }
	std::printf("== 失败 %d 项 ==\n", g_fail); return 1;
}
