# -*- coding: utf-8 -*-
"""
gen_events_extra.py — append a balanced batch of world history events into
assets/data/events.geojson (the curated set was Euro/Mediterranean-heavy).
Idempotent: merges by (name, year), so re-running never duplicates.

    python tools/gen_events_extra.py

Each event: name, year (astronomical, negative = BCE), civ (loose tag),
lat, lon, description. Coordinates are the event location (approx).
"""
import json, os

# (name, year, civ, lat, lon, description)
EVENTS = [
    # ---------- Ancient (pre-1000 BCE), global ----------
    ("Founding of Uruk", -4000, "Sumer", 31.32, 45.64, "One of the first cities of Sumer, cradle of urban civilization."),
    ("Unification of Egypt", -3100, "Ancient Egypt", 26.0, 32.0, "Narmer unites Upper and Lower Egypt, founding the First Dynasty."),
    ("Indus Valley cities flourish", -2600, "Indus Valley", 27.33, 68.14, "Mohenjo-daro and Harappa reach their peak as planned cities."),
    ("Code of Hammurabi", -1754, "Babylonia", 32.54, 44.42, "Babylonian king Hammurabi issues one of the earliest law codes."),
    ("Shang dynasty oracle bones", -1200, "Shang Dynasty", 36.1, 114.3, "Earliest Chinese writing on divination bones at Anyang."),
    ("Olmec colossal heads", -1200, "Olmec", 17.9, -94.7, "The Olmec, Mesoamerica's 'mother culture', carve giant stone heads."),
    ("Eruption of Thera", -1600, "Minoan", 36.4, 25.4, "Massive volcanic eruption devastates the Minoan world."),
    # ---------- East Asia ----------
    ("Qin unifies China", -221, "Qin Dynasty", 34.3, 108.9, "Qin Shi Huang unifies the warring states into the first Chinese empire."),
    ("Grand Canal completed", 609, "Sui Dynasty", 34.8, 114.3, "The Sui link north and south China with a vast canal network."),
    ("An Lushan Rebellion", 755, "Tang Dynasty", 34.3, 108.9, "A devastating revolt cripples the Tang dynasty."),
    ("Invention of gunpowder", 900, "Tang Dynasty", 34.3, 108.9, "Chinese alchemists discover gunpowder, later revolutionizing war."),
    ("Song moveable-type printing", 1040, "Song Dynasty", 34.7, 112.4, "Bi Sheng invents movable-type printing."),
    ("Mongol conquest of China", 1279, "Yuan Dynasty", 39.9, 116.4, "Kublai Khan completes the Mongol conquest, founding the Yuan."),
    ("Ming voyages of Zheng He", 1405, "Ming Dynasty", 32.1, 118.8, "Treasure fleets sail as far as East Africa."),
    ("Manchu conquest / Qing founded", 1644, "Qing Dynasty", 39.9, 116.4, "The Qing dynasty replaces the Ming in Beijing."),
    ("Meiji Restoration", 1868, "Japan", 35.0, 135.8, "Japan begins rapid modernization under restored imperial rule."),
    ("Fall of the Qing / Republic of China", 1912, "China", 32.1, 118.8, "China's last dynasty falls; a republic is proclaimed."),
    ("People's Republic of China founded", 1949, "China", 39.9, 116.4, "Mao Zedong proclaims the PRC after the civil war."),
    ("Mongol Empire founded", 1206, "Mongol Empire", 47.9, 106.9, "Genghis Khan unites the steppe tribes into a world empire."),
    ("Gwanggaeto expands Goguryeo", 400, "Goguryeo", 41.1, 126.0, "Korea's Goguryeo reaches its greatest extent."),
    ("Hangul script promulgated", 1446, "Joseon", 37.6, 127.0, "King Sejong introduces the Korean alphabet."),
    # ---------- South & Southeast Asia ----------
    ("Ashoka embraces Buddhism", -261, "Maurya Empire", 25.6, 85.1, "After the Kalinga war, Emperor Ashoka spreads Buddhism."),
    ("Gupta golden age", 350, "Gupta Empire", 25.6, 85.1, "Science, math (zero) and art flourish under the Guptas."),
    ("Angkor Wat built", 1150, "Khmer Empire", 13.41, 103.87, "The Khmer build the largest religious monument on Earth."),
    ("Delhi Sultanate established", 1206, "Delhi Sultanate", 28.6, 77.2, "Turkic rule begins in northern India."),
    ("Majapahit empire peaks", 1350, "Majapahit", -7.5, 112.4, "A powerful maritime empire dominates the Indonesian archipelago."),
    ("Mughal Empire founded", 1526, "Mughal Empire", 27.2, 78.0, "Babur wins at Panipat, founding the Mughal dynasty."),
    ("Taj Mahal completed", 1653, "Mughal Empire", 27.17, 78.04, "Shah Jahan finishes the marble mausoleum for Mumtaz Mahal."),
    ("Sepoy Rebellion", 1857, "British India", 26.85, 80.95, "A great uprising against British East India Company rule."),
    ("Indian independence & partition", 1947, "India", 28.6, 77.2, "British India becomes independent India and Pakistan."),
    # ---------- Middle East / Islam ----------
    ("Hijra of Muhammad", 622, "Rashidun", 24.47, 39.61, "Muhammad migrates to Medina; year 1 of the Islamic calendar."),
    ("Arab conquest of Persia", 651, "Rashidun", 32.0, 53.0, "The Sasanian Empire falls to the Rashidun Caliphate."),
    ("Abbasid Baghdad founded", 762, "Abbasid Caliphate", 33.33, 44.36, "The Abbasids build Baghdad, center of the Islamic Golden Age."),
    ("Ottoman capture of Constantinople", 1453, "Ottoman Empire", 41.0, 28.98, "Mehmed II takes the Byzantine capital, ending the empire."),
    ("Safavid Empire founded", 1501, "Safavid Empire", 38.08, 46.29, "Ismail I establishes Shia rule in Persia."),
    ("Discovery of Middle East oil", 1908, "Iran", 31.3, 49.7, "Oil struck in Persia reshapes the region's economy."),
    ("Suez Canal opens", 1869, "Egypt", 30.6, 32.3, "The canal links the Mediterranean and Red seas."),
    # ---------- Africa ----------
    ("Kingdom of Aksum rises", 100, "Aksum", 14.1, 38.7, "A powerful trading empire emerges in the Ethiopian highlands."),
    ("Ghana Empire trades gold", 800, "Ghana Empire", 15.8, -7.5, "West Africa's Ghana grows rich on trans-Saharan gold and salt."),
    ("Mansa Musa's pilgrimage", 1324, "Mali Empire", 16.77, -3.0, "Mali's emperor makes a legendary, gold-laden hajj to Mecca."),
    ("Great Zimbabwe flourishes", 1300, "Zimbabwe", -20.27, 30.93, "A stone-built city dominates southern African trade."),
    ("Songhai Empire peaks", 1500, "Songhai", 16.28, -0.05, "Songhai becomes one of the largest empires in African history."),
    ("Kingdom of Kongo Christianized", 1491, "Kongo", -6.27, 14.24, "The Kongo king converts to Christianity after Portuguese contact."),
    ("Zulu Kingdom under Shaka", 1816, "Zulu Kingdom", -28.5, 31.4, "Shaka forges a powerful Zulu military state."),
    ("Scramble for Africa / Berlin Conference", 1884, "Colonial Africa", 52.5, 13.4, "European powers partition Africa among themselves."),
    ("Ethiopia defeats Italy at Adwa", 1896, "Ethiopia", 14.16, 38.9, "Ethiopia defeats an invading Italian army, keeping independence."),
    ("Year of Africa (independence wave)", 1960, "Africa", 6.5, 3.4, "Seventeen African nations gain independence in a single year."),
    ("End of apartheid", 1994, "South Africa", -25.7, 28.2, "Nelson Mandela is elected in South Africa's first free vote."),
    # ---------- Americas ----------
    ("Maya Classic period begins", 250, "Maya", 17.22, -89.15, "Maya city-states like Tikal enter their cultural golden age."),
    ("Teotihuacan dominates", 400, "Teotihuacan", 19.69, -98.84, "One of the largest cities in the world thrives in Mexico."),
    ("Inca Empire founded", 1438, "Inca Empire", -13.53, -71.97, "Pachacuti begins expanding the Inca realm from Cusco."),
    ("Aztec Tenochtitlan founded", 1325, "Aztec Empire", 19.43, -99.13, "The Mexica found their island capital on Lake Texcoco."),
    ("Columbus reaches the Americas", 1492, "Spanish Empire", 24.0, -74.5, "European contact transforms two hemispheres."),
    ("Fall of the Aztec Empire", 1521, "Spanish Empire", 19.43, -99.13, "Cortes and allies conquer Tenochtitlan."),
    ("Fall of the Inca Empire", 1533, "Spanish Empire", -13.53, -71.97, "Pizarro conquers the Inca after capturing Atahualpa."),
    ("US Declaration of Independence", 1776, "United States", 39.95, -75.15, "Thirteen colonies declare independence from Britain."),
    ("Haitian Revolution", 1804, "Haiti", 18.59, -72.31, "Enslaved people found the first Black republic after revolt."),
    ("Latin American independence (Bolivar)", 1819, "Gran Colombia", 4.6, -74.1, "Simon Bolivar liberates much of South America from Spain."),
    ("US Civil War", 1861, "United States", 37.5, -79.0, "War over slavery and union reshapes the United States."),
    # ---------- Modern / global 20th century ----------
    ("World War I begins", 1914, "World", 44.8, 20.5, "Assassination in Sarajevo triggers a global war."),
    ("Russian Revolution", 1917, "Russia", 59.94, 30.31, "Bolsheviks seize power, founding the Soviet state."),
    ("Great Depression", 1929, "World", 40.71, -74.01, "A Wall Street crash spirals into a worldwide economic slump."),
    ("World War II begins", 1939, "World", 52.23, 21.01, "Germany invades Poland, igniting the deadliest war in history."),
    ("Atomic bombing of Hiroshima", 1945, "World", 34.39, 132.45, "The first wartime use of a nuclear weapon."),
    ("United Nations founded", 1945, "World", 37.77, -122.42, "Fifty nations sign the UN Charter in San Francisco."),
    ("First human spaceflight", 1961, "USSR", 45.9, 63.3, "Yuri Gagarin orbits the Earth aboard Vostok 1."),
    ("Moon landing", 1969, "United States", 28.6, -80.6, "Apollo 11 lands the first humans on the Moon."),
    ("Fall of the Berlin Wall", 1989, "Germany", 52.52, 13.38, "The wall falls, symbolizing the end of the Cold War."),
    ("Dissolution of the Soviet Union", 1991, "Russia", 55.75, 37.62, "The USSR breaks into fifteen independent states."),
    ("World Wide Web released", 1991, "World", 46.23, 6.05, "Tim Berners-Lee makes the Web publicly available at CERN."),
    # ---------- Oceania ----------
    ("Polynesian settlement of New Zealand", 1300, "Maori", -38.0, 176.0, "Polynesian voyagers settle Aotearoa (New Zealand)."),
    ("Cook charts the Pacific", 1770, "British Empire", -33.87, 151.21, "James Cook maps eastern Australia and the Pacific."),
    ("Australian Federation", 1901, "Australia", -35.3, 149.1, "Six colonies unite into the Commonwealth of Australia."),
]


def main():
    path = "assets/data/events.geojson"
    doc = json.load(open(path, encoding="utf-8"))
    feats = doc["features"]
    have = {(f["properties"].get("name"), f["properties"].get("year")) for f in feats}
    added = 0
    for name, year, civ, lat, lon, desc in EVENTS:
        if (name, year) in have:
            continue
        assert -90 <= lat <= 90 and -180 <= lon <= 180, "bad coords: " + name
        feats.append({
            "type": "Feature",
            "properties": {"name": name, "year": int(year), "civ": civ, "description": desc},
            "geometry": {"type": "Point", "coordinates": [round(lon, 2), round(lat, 2)]},
        })
        have.add((name, year)); added += 1
    with open(path, "w", encoding="utf-8") as f:
        json.dump(doc, f, ensure_ascii=False, indent=1)
    print("events.geojson: +%d added, %d total" % (added, len(feats)))


if __name__ == "__main__":
    main()
