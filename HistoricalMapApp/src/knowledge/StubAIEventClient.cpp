#include "StubAIEventClient.h"

#include <Hazel/Core/Application.h>

#include <thread>
#include <chrono>
#include <unordered_map>
#include <algorithm>
#include <cmath>

namespace HistoricalMap {

	struct CivBriefing
	{
		std::string Summary;
		std::vector<AIEventBullet> Bullets;
	};

	static const std::unordered_map<std::string, CivBriefing>& Briefings()
	{
		static const std::unordered_map<std::string, CivBriefing> kTable = {
			{ "Roman Empire", {
				"The Roman state evolved from a small Italic city-state into a Mediterranean-wide empire whose institutions, language and law shaped Europe for over a millennium.",
				{
					{ -509, "Roman Republic founded after expulsion of the kings." },
					{ -264, "First Punic War begins against Carthage." },
					{  -49, "Caesar crosses the Rubicon, igniting civil war." },
					{  -27, "Augustus becomes the first Roman emperor." },
					{  117, "Empire reaches its greatest territorial extent under Trajan." },
					{  313, "Edict of Milan grants religious toleration to Christians." },
					{  395, "Empire is permanently divided into Western and Eastern halves." },
					{  476, "The last Western Roman emperor is deposed." },
				}
			}},
			{ "Han Dynasty", {
				"The Han dynasty consolidated China's bureaucratic empire, opened the Silk Road, and gave its name to China's dominant ethnic group.",
				{
					{ -202, "Liu Bang defeats Xiang Yu and proclaims the Han dynasty." },
					{ -141, "Emperor Wu's reign begins; expansion into Central Asia." },
					{ -119, "Han defeats the Xiongnu and secures the Silk Road." },
					{    9, "Wang Mang seizes power, founding the brief Xin dynasty." },
					{   25, "Liu Xiu re-establishes Han rule (Eastern Han)." },
					{  105, "Cai Lun improves papermaking." },
					{  220, "Last Han emperor abdicates; Three Kingdoms period begins." },
				}
			}},
			{ "Achaemenid Persia", {
				"The first Persian Empire was the largest the world had yet seen, unified by Cyrus the Great and administered through satrapies and the Royal Road.",
				{
					{ -550, "Cyrus the Great overthrows the Medes." },
					{ -539, "Babylon falls to Cyrus." },
					{ -525, "Cambyses II conquers Egypt." },
					{ -490, "Persian invasion of Greece defeated at Marathon." },
					{ -480, "Xerxes I launches a second invasion of Greece." },
					{ -331, "Alexander defeats Darius III at Gaugamela; empire collapses." },
				}
			}},
			{ "Macedonian Empire", {
				"In just thirteen years Alexander the Great built one of the largest empires in history, then died at 32 and left no clear successor.",
				{
					{ -336, "Alexander becomes king after the assassination of Philip II." },
					{ -334, "Alexander crosses into Asia Minor." },
					{ -333, "Battle of Issus; Darius III flees." },
					{ -332, "Conquest of Egypt; foundation of Alexandria." },
					{ -331, "Battle of Gaugamela; Persia falls." },
					{ -326, "Battle of the Hydaspes against King Porus in India." },
					{ -323, "Alexander dies in Babylon; the empire begins to fragment." },
				}
			}},
			{ "Maurya Empire", {
				"The Maurya Empire was the first to unify almost the entire Indian subcontinent, reaching its zenith under the Buddhist emperor Ashoka.",
				{
					{ -322, "Chandragupta Maurya overthrows the Nanda Dynasty." },
					{ -305, "Chandragupta forces Seleucus to cede territory in the northwest." },
					{ -268, "Ashoka becomes emperor." },
					{ -261, "After the Kalinga War, Ashoka renounces violent conquest." },
					{ -250, "Ashoka sends Buddhist missionaries throughout South Asia." },
					{ -184, "Last Mauryan emperor is assassinated by his general Pushyamitra." },
				}
			}},
			{ "Mongol Empire", {
				"The Mongol Empire became the largest contiguous land empire in history within a single lifetime, then fragmented into successor khanates.",
				{
					{ 1206, "Temujin is proclaimed Genghis Khan." },
					{ 1219, "Mongol invasion of the Khwarazmian Empire begins." },
					{ 1227, "Death of Genghis Khan." },
					{ 1241, "Mongols defeat European armies at Mohi and Legnica." },
					{ 1258, "Sack of Baghdad ends the Abbasid Caliphate." },
					{ 1271, "Kublai Khan founds the Yuan Dynasty in China." },
					{ 1368, "Yuan Dynasty falls to the Ming." },
				}
			}},
			{ "Ottoman Empire", {
				"From a small Anatolian beylik the Ottomans built a transcontinental empire that lasted over six centuries and dominated the Eastern Mediterranean.",
				{
					{ 1299, "Osman I founds the Ottoman beylik." },
					{ 1453, "Mehmed II captures Constantinople." },
					{ 1517, "Ottoman conquest of Mamluk Egypt." },
					{ 1529, "First siege of Vienna." },
					{ 1571, "Naval defeat at Lepanto." },
					{ 1683, "Second siege of Vienna fails." },
					{ 1908, "Young Turk Revolution restores the constitution." },
					{ 1922, "Sultanate is abolished; the Republic of Turkey is proclaimed in 1923." },
				}
			}},
			{ "Byzantine Empire", {
				"The Byzantine Empire was the surviving Roman state in the east, lasting another thousand years after the fall of the West.",
				{
					{  330, "Constantine dedicates Constantinople as the new capital." },
					{  527, "Justinian I becomes emperor." },
					{  537, "Hagia Sophia is completed." },
					{  636, "Arabs defeat Byzantines at Yarmouk; the Levant is lost." },
					{ 1071, "Defeat at Manzikert opens Anatolia to the Turks." },
					{ 1204, "Fourth Crusade sacks Constantinople." },
					{ 1453, "Ottomans capture Constantinople; the empire ends." },
				}
			}},
			{ "Tang Dynasty", {
				"Tang China was a cosmopolitan empire whose poetry, painting, and administrative innovations shaped East Asia for centuries.",
				{
					{ 618, "Li Yuan founds the Tang Dynasty." },
					{ 626, "Taizong's reign begins; the era of Zhenguan." },
					{ 690, "Wu Zetian declares herself empress regnant." },
					{ 712, "Xuanzong's reign begins; cultural peak." },
					{ 755, "An Lushan rebels; Tang power is permanently weakened." },
					{ 907, "Last Tang emperor abdicates." },
				}
			}},
			{ "Russian Empire", {
				"The Russian Empire was a great power spanning Eastern Europe, the Caucasus, Siberia, and parts of Central Asia and North America.",
				{
					{ 1721, "Peter the Great is proclaimed Emperor." },
					{ 1762, "Catherine the Great seizes power." },
					{ 1812, "Napoleonic invasion ends in disaster for France." },
					{ 1861, "Alexander II emancipates the serfs." },
					{ 1905, "First Russian Revolution; constitution granted." },
					{ 1917, "February and October Revolutions end the empire." },
				}
			}},
			{ "British Empire", {
				"At its peak the British Empire covered nearly a quarter of the world's land surface and ruled a fifth of its population.",
				{
					{ 1707, "Acts of Union create the Kingdom of Great Britain." },
					{ 1757, "Battle of Plassey establishes British rule in Bengal." },
					{ 1776, "Thirteen American colonies declare independence." },
					{ 1815, "Defeat of Napoleon makes Britain the dominant world power." },
					{ 1857, "Indian Rebellion leads to direct Crown rule of India." },
					{ 1919, "Empire reaches its maximum extent after WWI." },
					{ 1947, "India and Pakistan gain independence." },
				}
			}},
			{ "Qing Dynasty", {
				"The Qing was China's last imperial dynasty, ruled by the Manchu Aisin Gioro clan and reaching enormous territorial extent.",
				{
					{ 1636, "Hong Taiji proclaims the Qing dynasty." },
					{ 1644, "Manchus capture Beijing; Ming dynasty ends." },
					{ 1683, "Conquest of Taiwan." },
					{ 1839, "First Opium War begins." },
					{ 1850, "Taiping Rebellion erupts." },
					{ 1900, "Boxer Rebellion crushed by foreign expedition." },
					{ 1912, "Last emperor Puyi abdicates; Republic of China founded." },
				}
			}},
		};
		return kTable;
	}

	void StubAIEventClient::FetchAsync(const AIEventQuery& query, Callback callback)
	{
		std::thread([query, cb = std::move(callback)]() mutable
		{
			// Latency mimic so the loading state is visible.
			std::this_thread::sleep_for(std::chrono::milliseconds(700));

			AIEventResponse r;
			const auto& table = Briefings();
			auto it = table.find(query.CivName);
			if (it == table.end())
			{
				r.Ok = false;
				r.Error = "Stub has no briefing for '" + query.CivName +
				          "'. Add one to StubAIEventClient.cpp, or wire in a real LLM client.";
			}
			else
			{
				r.Ok = true;
				r.Summary = it->second.Summary;

				// Sort bullets by absolute distance from the queried year, take
				// the closest 5, then re-sort chronologically for display.
				std::vector<AIEventBullet> bullets = it->second.Bullets;
				std::sort(bullets.begin(), bullets.end(),
					[year = query.Year](const auto& a, const auto& b)
					{ return std::abs(a.Year - year) < std::abs(b.Year - year); });
				if (bullets.size() > 5) bullets.resize(5);
				std::sort(bullets.begin(), bullets.end(),
					[](const auto& a, const auto& b) { return a.Year < b.Year; });
				r.Events = std::move(bullets);
			}

			Hazel::Application::Get().SubmitToMainThread(
				[cb = std::move(cb), r = std::move(r)]() mutable { cb(std::move(r)); });
		}).detach();
	}

} // namespace HistoricalMap
