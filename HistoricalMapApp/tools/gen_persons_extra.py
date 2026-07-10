# -*- coding: utf-8 -*-
"""
gen_persons_extra.py — append a diverse batch of historical figures into
assets/data/persons.geojson (the curated set was small + Western-leaning).
Idempotent: merges by name, so re-running never duplicates.

    python tools/gen_persons_extra.py

geometry = birthplace [lon,lat]; deathPlace = [lon,lat].
"""
import json

def wiki(n): return "https://en.wikipedia.org/wiki/" + n.replace(" ", "_")

# (name, altName, birthYear, deathYear, birth(lat,lon), death(lat,lon), civ, [keywords], desc)
P = [
    # ---- Ancient / non-Western ----
    ("Hammurabi", "", -1810, -1750, (32.54,44.42), (32.54,44.42), "Babylonia", ["law code","Mesopotamia"], "Babylonian king famed for one of the earliest written law codes."),
    ("Cyrus the Great", "Kurush", -600, -530, (30.2,53.2), (44.0,66.0), "Achaemenid Persia", ["Persia","empire","tolerance"], "Founder of the Achaemenid Persian Empire, noted for tolerance."),
    ("Ashoka", "Ashoka the Great", -304, -232, (25.6,85.1), (25.6,85.1), "Maurya Empire", ["Buddhism","India","edicts"], "Mauryan emperor who spread Buddhism after renouncing war."),
    ("Hannibal", "Hannibal Barca", -247, -183, (36.85,10.32), (40.7,29.4), "Carthage", ["Carthage","Rome","Alps"], "Carthaginian general who crossed the Alps to fight Rome."),
    ("Cleopatra", "Cleopatra VII", -69, -30, (31.2,29.9), (31.2,29.9), "Ptolemaic Egypt", ["Egypt","Rome","pharaoh"], "Last active ruler of Ptolemaic Egypt."),
    ("Wu Zetian", "", 624, 705, (34.3,108.9), (34.4,112.4), "Tang Dynasty", ["China","empress","Tang"], "The only woman to rule China as emperor in her own right."),
    ("Saladin", "Salah ad-Din", 1137, 1193, (34.5,43.7), (33.5,36.3), "Ayyubid", ["Crusades","Jerusalem","sultan"], "Sultan who retook Jerusalem during the Crusades."),
    ("Genghis Khan", "Temujin", 1162, 1227, (48.5,110.0), (38.0,106.0), "Mongol Empire", ["Mongol","conquest","steppe"], "Founder of the largest contiguous land empire in history."),
    ("Mansa Musa", "", 1280, 1337, (12.6,-8.0), (16.77,-3.0), "Mali Empire", ["Mali","gold","hajj"], "Mali emperor, possibly the richest person in history."),
    ("Ibn Battuta", "", 1304, 1369, (35.78,-5.81), (33.6,-7.6), "Marinid", ["travel","geography","Islam"], "Moroccan scholar who journeyed across the medieval world."),
    ("Zheng He", "", 1371, 1433, (24.9,102.8), (7.5,80.7), "Ming Dynasty", ["China","voyages","fleet"], "Ming admiral who led vast treasure-fleet expeditions."),
    ("Timur", "Tamerlane", 1336, 1405, (39.1,66.8), (42.9,71.4), "Timurid Empire", ["conquest","Samarkand"], "Turco-Mongol conqueror who founded the Timurid Empire."),
    # ---- Renaissance / early modern ----
    ("Joan of Arc", "", 1412, 1431, (48.4,5.7), (49.44,1.09), "France", ["Hundred Years War","saint"], "Peasant girl who led French forces before being burned at the stake."),
    ("Leonardo da Vinci", "", 1452, 1519, (43.78,10.92), (47.4,1.0), "Renaissance Italy", ["art","science","polymath"], "Archetypal Renaissance polymath, artist and inventor."),
    ("Suleiman the Magnificent", "", 1494, 1566, (41.0,28.98), (46.1,18.4), "Ottoman Empire", ["Ottoman","sultan","law"], "Ottoman sultan under whom the empire reached its zenith."),
    ("Elizabeth I", "", 1533, 1603, (51.5,-0.1), (51.4,-0.6), "England", ["England","Armada","Tudor"], "Queen whose reign marked an English golden age."),
    ("Galileo Galilei", "", 1564, 1642, (43.7,11.3), (43.7,11.3), "Renaissance Italy", ["astronomy","physics","telescope"], "Father of observational astronomy and modern physics."),
    # ---- Enlightenment / revolutions ----
    ("Isaac Newton", "", 1643, 1727, (52.8,-0.6), (51.4,-0.3), "England", ["physics","gravity","calculus"], "Formulated the laws of motion and universal gravitation."),
    ("George Washington", "", 1732, 1799, (38.2,-76.9), (38.7,-77.1), "United States", ["USA","revolution","president"], "Commander of the Revolution and first US president."),
    ("Simon Bolivar", "El Libertador", 1783, 1830, (10.5,-66.9), (11.24,-74.2), "Gran Colombia", ["independence","South America"], "Liberator of much of South America from Spanish rule."),
    ("Toussaint Louverture", "", 1743, 1803, (19.7,-72.2), (46.9,6.3), "Haiti", ["Haiti","revolution","abolition"], "Leader of the Haitian Revolution against slavery."),
    ("Napoleon Bonaparte", "", 1769, 1821, (41.9,8.7), (-15.9,-5.7), "France", ["France","empire","war"], "French general and emperor who reshaped Europe."),
    # ---- 19th-20th century, global ----
    ("Abraham Lincoln", "", 1809, 1865, (37.6,-85.7), (38.9,-77.0), "United States", ["USA","Civil War","abolition"], "US president who led the Union and ended slavery."),
    ("Charles Darwin", "", 1809, 1882, (52.7,-2.7), (51.3,0.05), "United Kingdom", ["evolution","science","biology"], "Naturalist who proposed evolution by natural selection."),
    ("Karl Marx", "", 1818, 1883, (49.75,6.64), (51.5,-0.15), "Germany", ["philosophy","economics","socialism"], "Philosopher whose ideas founded modern communism."),
    ("Queen Victoria", "", 1819, 1901, (51.5,-0.14), (50.8,-1.3), "United Kingdom", ["British Empire","monarch"], "Long-reigning queen of the British Empire's zenith."),
    ("Marie Curie", "Maria Sklodowska", 1867, 1934, (52.23,21.01), (45.9,6.1), "France", ["science","radioactivity","Nobel"], "Pioneer of radioactivity and first double Nobel laureate."),
    ("Mahatma Gandhi", "Mohandas Gandhi", 1869, 1948, (21.64,69.6), (28.6,77.2), "India", ["India","nonviolence","independence"], "Leader of India's nonviolent independence movement."),
    ("Vladimir Lenin", "", 1870, 1924, (54.3,48.4), (55.6,38.1), "Russia", ["Russia","revolution","communism"], "Leader of the Russian Revolution and first Soviet head."),
    ("Winston Churchill", "", 1874, 1965, (51.8,-1.36), (51.5,-0.18), "United Kingdom", ["WWII","Britain","statesman"], "British PM who led the nation through World War II."),
    ("Albert Einstein", "", 1879, 1955, (48.4,10.0), (40.35,-74.65), "Germany", ["physics","relativity","Nobel"], "Physicist who developed the theory of relativity."),
    ("Mustafa Kemal Ataturk", "", 1881, 1938, (40.6,23.0), (41.0,29.0), "Turkey", ["Turkey","republic","reform"], "Founder of the modern Turkish republic."),
    ("Mao Zedong", "", 1893, 1976, (27.9,112.5), (39.9,116.4), "China", ["China","communism","revolution"], "Founding leader of the People's Republic of China."),
    ("Sun Yat-sen", "", 1866, 1925, (22.5,113.4), (39.9,116.4), "China", ["China","republic","revolution"], "Revolutionary regarded as father of modern China."),
    ("Nelson Mandela", "Madiba", 1918, 2013, (-31.9,28.3), (-26.2,28.0), "South Africa", ["South Africa","apartheid","freedom"], "Anti-apartheid leader and South Africa's first Black president."),
    ("Martin Luther King Jr.", "", 1929, 1968, (33.75,-84.39), (35.15,-90.05), "United States", ["civil rights","USA","nonviolence"], "Leader of the American civil rights movement."),
    ("Ho Chi Minh", "", 1890, 1969, (18.7,105.7), (21.0,105.8), "Vietnam", ["Vietnam","independence","communism"], "Leader of Vietnamese independence and North Vietnam."),
    ("Kwame Nkrumah", "", 1909, 1972, (4.9,-2.3), (44.4,26.1), "Ghana", ["Ghana","independence","Pan-Africanism"], "First president of independent Ghana and Pan-Africanist."),
    # ---- Science / culture ----
    ("Ludwig van Beethoven", "", 1770, 1827, (50.7,7.1), (48.2,16.4), "Austria", ["music","composer","classical"], "Composer bridging the Classical and Romantic eras."),
    ("William Shakespeare", "", 1564, 1616, (52.19,-1.71), (52.19,-1.71), "England", ["theatre","poetry","English"], "Widely regarded as the greatest writer in English."),
    ("Charles Babbage", "", 1791, 1871, (51.5,-0.1), (51.5,-0.16), "United Kingdom", ["computing","engine","mathematics"], "Conceived the first mechanical general-purpose computer."),
    ("Nikola Tesla", "", 1856, 1943, (44.56,15.31), (40.75,-73.99), "United States", ["electricity","invention","AC"], "Inventor whose AC system powered the modern world."),
]


def main():
    path = "assets/data/persons.geojson"
    doc = json.load(open(path, encoding="utf-8"))
    feats = doc["features"]
    have = {f["properties"].get("name") for f in feats}
    added = 0
    for name, alt, by, dy, (blat, blon), (dlat, dlon), civ, kw, desc in P:
        if name in have:
            continue
        feats.append({
            "type": "Feature",
            "properties": {
                "name": name, "altName": alt, "birthYear": int(by), "deathYear": int(dy),
                "deathPlace": [round(dlon, 2), round(dlat, 2)], "civ": civ,
                "wikipedia": wiki(name), "keywords": kw, "description": desc,
            },
            "geometry": {"type": "Point", "coordinates": [round(blon, 2), round(blat, 2)]},
        })
        have.add(name); added += 1
    with open(path, "w", encoding="utf-8") as f:
        json.dump(doc, f, ensure_ascii=False, indent=1)
    print("persons.geojson: +%d added, %d total" % (added, len(feats)))


if __name__ == "__main__":
    main()
