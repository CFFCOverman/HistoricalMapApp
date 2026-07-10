# -*- coding: utf-8 -*-
"""
gen_cities_hist.py — append historic capitals / famous cities to
assets/data/cities.geojson. Each carries a founding year (so the timeline can
filter them) and keywords that name the civilizations they belonged to (so the
per-civilization Cities tab surfaces them). Idempotent: merges by name.

    python tools/gen_cities_hist.py
"""
import json

# (name, foundedYear, lat, lon, description, [keywords/civ names])
C = [
    ("Memphis", -3100, 29.85, 31.25, "Ancient capital of Egypt near modern Cairo.", ["Ancient Egypt", "Nile"]),
    ("Thebes (Egypt)", -2000, 25.72, 32.61, "Great religious capital of ancient Egypt (Luxor/Karnak).", ["Ancient Egypt"]),
    ("Ur", -3800, 30.96, 46.10, "Major Sumerian city-state in Mesopotamia.", ["Babylonia", "Sumer", "Mesopotamia"]),
    ("Nineveh", -2000, 36.36, 43.15, "Capital of the Assyrian Empire on the Tigris.", ["Assyria", "Mesopotamia"]),
    ("Ctesiphon", -120, 33.09, 44.58, "Winter capital of the Parthian and Sasanian empires.", ["Sasanian Empire", "Parthian"]),
    ("Samarra", 836, 34.20, 43.87, "Abbasid capital on the Tigris, famed for its spiral minaret.", ["Abbasid Caliphate"]),
    ("Ctesiphon-Seleucia", -305, 33.10, 44.52, "Hellenistic then Persian metropolis on the Tigris.", ["Sasanian Empire", "Macedonian Empire"]),
    ("Aachen", 800, 50.78, 6.08, "Charlemagne's capital and coronation city.", ["Frankish Empire", "Holy Roman Empire"]),
    ("Tours", 400, 47.39, 0.69, "Frankish city; site of the 732 battle that checked Umayyad expansion.", ["Frankish Empire"]),
    ("Ujjain", -600, 23.18, 75.78, "Ancient Indian capital and center of learning.", ["Gupta Empire", "Maurya Empire"]),
    ("Vaishali", -600, 25.99, 85.13, "One of the world's earliest republics; important in Gupta India.", ["Gupta Empire"]),
    ("Machu Picchu", 1450, -13.16, -72.55, "Inca royal estate high in the Andes.", ["Inca Empire", "Andes"]),
    ("Ollantaytambo", 1440, -13.26, -72.26, "Inca town and fortress in the Sacred Valley.", ["Inca Empire"]),
    ("Nanjing", -495, 32.06, 118.80, "Southern capital of many Chinese dynasties, incl. the early Ming.", ["Ming Dynasty", "China"]),
    ("Kaifeng", -364, 34.80, 114.31, "Northern Song capital; among the largest cities of its era.", ["Song Dynasty", "China"]),
    ("Hangzhou", -222, 30.27, 120.15, "Capital of the Southern Song, praised by Marco Polo.", ["Song Dynasty", "China"]),
    ("Agra", 1504, 27.18, 78.02, "Mughal capital; site of the Taj Mahal.", ["Mughal Empire", "India"]),
    ("Fatehpur Sikri", 1571, 27.09, 77.66, "Akbar's short-lived Mughal capital.", ["Mughal Empire"]),
    ("Lahore", 1000, 31.55, 74.34, "Great Mughal cultural capital in the Punjab.", ["Mughal Empire", "Delhi Sultanate"]),
    ("Texcoco", 1200, 19.51, -98.88, "Ally city of the Aztec Triple Alliance.", ["Aztec Empire"]),
    ("Tlatelolco", 1337, 19.45, -99.14, "Aztec twin-city and great marketplace.", ["Aztec Empire"]),
    ("Toledo", -190, 39.86, -4.03, "Former capital of Spain; center of three cultures.", ["Spanish Empire", "Visigoths"]),
    ("Seville", -206, 37.39, -5.99, "Gateway to the Spanish Empire's American trade.", ["Spanish Empire"]),
    ("Cordoba", -206, 37.89, -4.78, "Capital of the Umayyad Caliphate of Cordoba.", ["Umayyad", "Al-Andalus"]),
    ("Granada", 1013, 37.18, -3.60, "Last Muslim capital in Iberia, seat of the Nasrids.", ["Al-Andalus", "Spanish Empire"]),
    ("Nara", 710, 34.69, 135.80, "First permanent capital of imperial Japan.", ["Japan", "Nara period"]),
    ("Kyoto", 794, 35.01, 135.77, "Imperial capital of Japan for over a millennium.", ["Japan", "Heian"]),
    ("Kamakura", 1180, 35.32, 139.55, "Seat of Japan's first shogunate.", ["Japan", "Kamakura shogunate"]),
    ("Gyeongju", -57, 35.86, 129.22, "Capital of the Korean kingdom of Silla.", ["Silla", "Korea"]),
    ("Ayutthaya", 1351, 14.35, 100.58, "Capital of the Siamese kingdom of Ayutthaya.", ["Ayutthaya", "Thailand"]),
    ("Pagan (Bagan)", 849, 21.17, 94.86, "Capital of the first Burmese empire; thousands of temples.", ["Pagan Kingdom", "Myanmar"]),
    ("Vijayanagara", 1336, 15.34, 76.46, "Capital of the great South Indian Vijayanagara Empire.", ["Vijayanagara", "India"]),
    ("Thanjavur", 850, 10.79, 79.14, "Chola dynasty capital in South India.", ["Chola", "India"]),
    ("Samarkand", -700, 39.65, 66.96, "Silk Road jewel; Timur's imperial capital.", ["Timurid Empire", "Mongol Empire", "Silk Road"]),
    ("Bukhara", -500, 39.77, 64.42, "Central Asian center of Islamic scholarship.", ["Samanid", "Silk Road"]),
    ("Merv", -300, 37.66, 62.19, "One of the largest cities of the medieval world, on the Silk Road.", ["Sasanian Empire", "Silk Road"]),
    ("Nicaea", -316, 40.43, 29.72, "Site of the first ecumenical council; later Byzantine capital.", ["Byzantine Empire", "Roman Empire"]),
    ("Antioch", -300, 36.20, 36.16, "Great Roman and early Christian metropolis.", ["Roman Empire", "Byzantine Empire", "Macedonian Empire"]),
    ("Ravenna", -49, 44.42, 12.20, "Late Roman and Byzantine capital in Italy.", ["Roman Empire", "Byzantine Empire"]),
    ("Palmyra", -200, 34.55, 38.27, "Caravan city that briefly rivaled Rome under Zenobia.", ["Roman Empire"]),
    ("Great Zimbabwe", 1100, -20.27, 30.93, "Stone-built capital of a southern African kingdom.", ["Zimbabwe", "Africa"]),
    ("Gao", 700, 16.27, -0.05, "Capital of the Songhai Empire on the Niger.", ["Songhai", "Mali"]),
    ("Djenne", 250, 13.91, -4.55, "Ancient trading city famed for its great mud mosque.", ["Mali Empire", "Songhai"]),
    ("Aksum", -100, 14.13, 38.72, "Capital of the Aksumite Empire in Ethiopia.", ["Aksum", "Ethiopia"]),
    ("Meroe", -800, 16.94, 33.75, "Capital of the Kushite kingdom, land of pyramids.", ["Kush", "Nubia"]),
    ("Angkor", 802, 13.41, 103.87, "Capital of the Khmer Empire; site of Angkor Wat.", ["Khmer Empire", "Cambodia"]),
    ("Tikal", -400, 17.22, -89.62, "Great Maya city-state in the Peten jungle.", ["Maya", "Mesoamerica"]),
    ("Chichen Itza", 600, 20.68, -88.57, "Major Maya-Toltec city in the Yucatan.", ["Maya", "Toltec"]),
    ("Cahokia", 1050, 38.66, -90.06, "Largest pre-Columbian city north of Mexico.", ["Mississippian", "North America"]),
    ("Novgorod", 859, 58.52, 31.28, "Cradle of the Rus; great medieval trading republic.", ["Kievan Rus", "Russian Empire"]),
    ("Kiev", 482, 50.45, 30.52, "Capital of Kievan Rus, mother of Rus cities.", ["Kievan Rus", "Russian Empire"]),
]


def main():
    path = "assets/data/cities.geojson"
    doc = json.load(open(path, encoding="utf-8"))
    feats = doc["features"]
    have = {f["properties"].get("name") for f in feats}
    added = 0
    for name, founded, lat, lon, desc, kws in C:
        if name in have:
            continue
        assert -90 <= lat <= 90 and -180 <= lon <= 180, "bad coords: " + name
        feats.append({
            "type": "Feature",
            "properties": {"name": name, "foundedYear": int(founded),
                           "description": desc, "keywords": kws},
            "geometry": {"type": "Point", "coordinates": [round(lon, 2), round(lat, 2)]},
        })
        have.add(name); added += 1
    with open(path, "w", encoding="utf-8") as f:
        json.dump(doc, f, ensure_ascii=False, indent=1)
    print("cities.geojson: +%d added, %d total" % (added, len(feats)))


if __name__ == "__main__":
    main()
