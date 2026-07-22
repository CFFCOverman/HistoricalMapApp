#pragma once
// StoryGen — prompt + parser for turning a subject into a Story.
//
// DECOUPLED: pure strings in, a Story out. No LLM client, no threads — the
// host owns the async call and just hands the raw reply to ParseStory().
// Reuses conceptdetail:: JSON helpers from the concept lens (header-only).
#include <string>
#include <cstdio>
#include "Story.h"
#include "../knowledge/ConceptLens.h"   // conceptdetail:: FindString / FindNumber / ExtractArray / SplitObjects

namespace HistoricalMap {
namespace story {

	// System prompt: a narrator that lays a subject out as a geo-temporal path.
	inline std::string StoryGenSystemPrompt(bool zh)
	{
		if (zh)
			return
			"你是一位历史叙事者。把用户给出的主题拆解成一条\"地理-时间线\"故事:"
			"按时间顺序列出关键节点(beat),每个节点发生在地球上一个具体地点。"
			"像镜头一样,从事情的源头开始,一个地方一个地方地推进。"
			"每个节点要有:标题、年份、地名、经纬度、以及一到两句叙述。"
			"经纬度要尽量准确(十进制度,北纬东经为正)。只输出 JSON,不要多余文字。";
		return
			"You are a historical narrator. Turn the user's subject into a "
			"geo-temporal 'story path': an ordered sequence of beats, each "
			"happening at a concrete place on Earth. Move like a camera, from "
			"the origin of the story forward, place by place. Each beat needs a "
			"title, a year, a place name, a decimal latitude/longitude (north "
			"and east positive), and one or two sentences of narration. Output "
			"JSON only, no extra prose.";
	}

	// The exact JSON shape we ask for (kept next to the parser that reads it).
	inline std::string StoryGenResponseFormat()
	{
		return
			"{\n"
			"  \"subject\": \"...\",\n"
			"  \"beats\": [\n"
			"    { \"title\": \"...\", \"year\": -221, \"place\": \"...\",\n"
			"      \"lat\": 34.3, \"lon\": 108.9, \"text\": \"...\" }\n"
			"  ]\n"
			"}";
	}

	inline std::string StoryGenUserPrompt(const std::string& subject, bool zh)
	{
		std::string p;
		if (zh)
			p = "主题:\"" + subject + "\"。给出 8 到 14 个按时间排序的节点,"
			    "覆盖这个主题从起源到结局的地理推进。严格按下面的 JSON 结构:\n";
		else
			p = "Subject: \"" + subject + "\". Give 8 to 14 time-ordered beats "
			    "tracing this subject's geographic progression from origin to "
			    "outcome. Follow this exact JSON shape:\n";
		p += StoryGenResponseFormat();
		return p;
	}

	// Parse a model reply into a Story. Tolerant: skips malformed beats rather
	// than failing the whole parse.
	inline Story ParseStory(const std::string& reply, const std::string& subject)
	{
		using namespace conceptdetail;
		Story s;
		s.Subject = subject;

		std::string beatsArr;
		if (!ExtractArray(reply, "beats", beatsArr))
			return s;

		for (const std::string& obj : SplitObjects(beatsArr))
		{
			StoryBeat b;
			FindString(obj, "title", b.Title);
			FindString(obj, "place", b.Place);
			FindString(obj, "text",  b.Text);

			double y = 0.0, lat = 0.0, lon = 0.0;
			if (FindNumber(obj, "year", y)) b.Year = (int)y;
			FindNumber(obj, "lat", lat);
			FindNumber(obj, "lon", lon);
			b.Loc.Latitude  = (float)lat;
			b.Loc.Longitude = (float)lon;

			// A real beat needs at least a headline or body.
			if (b.Title.empty() && b.Text.empty()) continue;
			s.Beats.push_back(std::move(b));
		}
		return s;
	}

} // namespace story
} // namespace HistoricalMap
