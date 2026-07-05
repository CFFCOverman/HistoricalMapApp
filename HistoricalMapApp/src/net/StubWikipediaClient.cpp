#include "StubWikipediaClient.h"

#include <Hazel/Core/Application.h>

#include <thread>
#include <chrono>
#include <unordered_map>

namespace HistoricalMap {

	// Canned text — keyed by the URL slug we'd otherwise be requesting from
	// the Wikipedia REST API. Edit / extend as you add civilizations to
	// regions.geojson.
	static const std::unordered_map<std::string, std::string>& CannedSummaries()
	{
		static const std::unordered_map<std::string, std::string> kTable = {
			{ "Roman_Empire",
			  "The Roman Empire was the post-Republican state of ancient Rome. As a "
			  "polity, it included large territorial holdings around the Mediterranean "
			  "in Europe, North Africa, and Western Asia, ruled by emperors from "
			  "27 BC until the fall of the Western Empire in AD 476." },
			{ "Han_dynasty",
			  "The Han dynasty was an imperial dynasty of China (202 BC – AD 220), "
			  "established by Liu Bang and ruled by the House of Liu. The dynasty is "
			  "divided into the Western Han (202 BC – 9 AD) and the Eastern Han "
			  "(25 AD – 220 AD), with the brief Xin dynasty in between." },
			{ "Achaemenid_Empire",
			  "The Achaemenid Empire was the ancient Iranian empire founded by Cyrus "
			  "the Great. At its greatest extent the empire stretched from the Balkans "
			  "and Eastern Europe in the west to the Indus Valley in the east, "
			  "spanning some 5.5 million square kilometres." },
			{ "Maurya_Empire",
			  "The Maurya Empire was a geographically extensive Iron Age historical "
			  "power in South Asia (322 – 184 BC). Founded by Chandragupta Maurya, the "
			  "empire reached its zenith under his grandson Ashoka, controlling almost "
			  "all of the Indian subcontinent." },
			{ "Mongol_Empire",
			  "The Mongol Empire was the largest contiguous land empire in history. "
			  "It emerged from the unification of nomadic tribes by Genghis Khan in "
			  "1206 and, at its peak, stretched from the Sea of Japan to parts of "
			  "Eastern Europe, including swaths of Central Asia, the Middle East, and "
			  "most of Siberia and East Asia." },
			{ "Ottoman_Empire",
			  "The Ottoman Empire was a transcontinental Turkic empire that controlled "
			  "much of southeastern Europe, western Asia, and northern Africa between "
			  "the 14th and early 20th centuries. It was founded around 1299 by Osman I "
			  "and was dissolved in 1922." },
			{ "Macedonian_Empire",
			  "The empire of Alexander the Great briefly united Greece, Egypt, the "
			  "former Persian Empire, and reached as far east as the Indus before "
			  "Alexander's death in 323 BC, after which it fractured into the "
			  "successor Hellenistic kingdoms." },
			{ "Byzantine_Empire",
			  "The Byzantine Empire — the surviving eastern half of the Roman Empire "
			  "after the West fell — endured for over a thousand years from 330 AD, "
			  "centered on Constantinople, until its conquest by the Ottomans in 1453." },
			{ "Tang_dynasty",
			  "The Tang dynasty (618–907) is considered a golden age of Chinese "
			  "civilization, with extensive trade along the Silk Road, a flourishing "
			  "of poetry, and military reach into Central Asia." },
			{ "Russian_Empire",
			  "The Russian Empire (1721–1917) was one of history's largest empires, "
			  "stretching across Eastern Europe, the Caucasus, Siberia, and parts of "
			  "Central Asia and North America (Alaska)." },
			{ "British_Empire",
			  "At its 1920 peak the British Empire covered nearly a quarter of the "
			  "world's land surface and ruled roughly a fifth of its population, "
			  "making it the largest empire in history." },
			{ "Qing_dynasty",
			  "The Qing dynasty (1636–1912) was the last imperial dynasty of China, "
			  "founded by the Manchu Aisin Gioro clan. It tripled the size of the "
			  "Ming territory and ruled at the height of imperial Chinese power." },
		};
		return kTable;
	}

	void StubWikipediaClient::FetchSummaryAsync(const std::string& title, Callback callback)
	{
		// Capture by value; detach so we don't need to join.
		std::thread([title, cb = std::move(callback)]() mutable {
			// Simulate network latency so the UI loading state is visible.
			std::this_thread::sleep_for(std::chrono::milliseconds(500));

			WikipediaSummary r;
			const auto& table = CannedSummaries();
			auto it = table.find(title);
			if (it != table.end())
			{
				r.Ok      = true;
				r.Title   = title;
				r.Extract = it->second;
				r.PageUrl = "https://en.wikipedia.org/wiki/" + title;
			}
			else
			{
				r.Ok      = false;
				r.Error   = "Stub client has no canned summary for '" + title +
				            "'. Add it to StubWikipediaClient.cpp, or wire in "
				            "HttpsWikipediaClient.";
			}

			// Hand the result back to the main thread before invoking the
			// caller's callback — ImGui state is only safe to touch from there.
			Hazel::Application::Get().SubmitToMainThread(
				[cb = std::move(cb), r = std::move(r)]() mutable {
					cb(std::move(r));
				});
		}).detach();
	}

} // namespace HistoricalMap
