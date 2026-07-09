# -*- coding: utf-8 -*-
"""
gen_countries.py — build assets/data/countries.geojson, present-day country
facts for the globe's "Countries" layer. Static baseline (geography / people /
politics / economy); the app can enrich it further with the LLM on demand.

    python tools/gen_countries.py

Figures are approximate reference values (population/area rounded); good enough
for a learning/visualisation app and refinable by the AI layer. Coordinates are
a representative point [lon, lat] (near the capital / country centroid).
Fields: capital, population, area_km2, region, government, currency, languages.
"""
import json, os

# (name, capital, lat, lon, population, area_km2, region, government, currency, languages)
C = [
    ("China", "Beijing", 35.0, 105.0, 1410000000, 9596961, "East Asia", "One-party socialist republic", "Renminbi (CNY)", ["Mandarin Chinese"]),
    ("India", "New Delhi", 22.0, 79.0, 1420000000, 3287263, "South Asia", "Federal parliamentary republic", "Indian rupee (INR)", ["Hindi", "English"]),
    ("United States", "Washington, D.C.", 39.0, -98.0, 333000000, 9833517, "North America", "Federal presidential republic", "US dollar (USD)", ["English"]),
    ("Indonesia", "Jakarta", -2.0, 118.0, 277000000, 1904569, "Southeast Asia", "Presidential republic", "Rupiah (IDR)", ["Indonesian"]),
    ("Pakistan", "Islamabad", 30.0, 70.0, 240000000, 881913, "South Asia", "Federal parliamentary republic", "Pakistani rupee (PKR)", ["Urdu", "English"]),
    ("Nigeria", "Abuja", 9.0, 8.0, 223000000, 923768, "West Africa", "Federal presidential republic", "Naira (NGN)", ["English"]),
    ("Brazil", "Brasilia", -10.0, -52.0, 216000000, 8515767, "South America", "Federal presidential republic", "Real (BRL)", ["Portuguese"]),
    ("Bangladesh", "Dhaka", 24.0, 90.0, 173000000, 147570, "South Asia", "Parliamentary republic", "Taka (BDT)", ["Bengali"]),
    ("Russia", "Moscow", 60.0, 90.0, 144000000, 17098246, "Eurasia", "Federal semi-presidential republic", "Ruble (RUB)", ["Russian"]),
    ("Mexico", "Mexico City", 23.0, -102.0, 128000000, 1964375, "North America", "Federal presidential republic", "Peso (MXN)", ["Spanish"]),
    ("Japan", "Tokyo", 36.0, 138.0, 124000000, 377975, "East Asia", "Constitutional monarchy", "Yen (JPY)", ["Japanese"]),
    ("Ethiopia", "Addis Ababa", 9.0, 39.0, 126000000, 1104300, "East Africa", "Federal parliamentary republic", "Birr (ETB)", ["Amharic"]),
    ("Philippines", "Manila", 13.0, 122.0, 117000000, 300000, "Southeast Asia", "Presidential republic", "Peso (PHP)", ["Filipino", "English"]),
    ("Egypt", "Cairo", 27.0, 30.0, 110000000, 1010408, "North Africa", "Presidential republic", "Egyptian pound (EGP)", ["Arabic"]),
    ("DR Congo", "Kinshasa", -2.0, 23.0, 102000000, 2344858, "Central Africa", "Semi-presidential republic", "Congolese franc (CDF)", ["French"]),
    ("Vietnam", "Hanoi", 16.0, 106.0, 99000000, 331212, "Southeast Asia", "One-party socialist republic", "Dong (VND)", ["Vietnamese"]),
    ("Iran", "Tehran", 32.0, 53.0, 89000000, 1648195, "Middle East", "Islamic republic", "Rial (IRR)", ["Persian"]),
    ("Turkey", "Ankara", 39.0, 35.0, 85000000, 783562, "Middle East / Europe", "Presidential republic", "Lira (TRY)", ["Turkish"]),
    ("Germany", "Berlin", 51.0, 10.0, 84000000, 357588, "Central Europe", "Federal parliamentary republic", "Euro (EUR)", ["German"]),
    ("Thailand", "Bangkok", 15.0, 101.0, 72000000, 513120, "Southeast Asia", "Constitutional monarchy", "Baht (THB)", ["Thai"]),
    ("United Kingdom", "London", 54.0, -2.0, 67000000, 243610, "Western Europe", "Constitutional monarchy", "Pound sterling (GBP)", ["English"]),
    ("France", "Paris", 47.0, 2.0, 68000000, 551695, "Western Europe", "Semi-presidential republic", "Euro (EUR)", ["French"]),
    ("Italy", "Rome", 42.0, 13.0, 59000000, 301340, "Southern Europe", "Parliamentary republic", "Euro (EUR)", ["Italian"]),
    ("South Africa", "Pretoria", -29.0, 24.0, 60000000, 1221037, "Southern Africa", "Parliamentary republic", "Rand (ZAR)", ["Zulu", "Xhosa", "Afrikaans", "English"]),
    ("Tanzania", "Dodoma", -6.0, 35.0, 67000000, 945087, "East Africa", "Presidential republic", "Shilling (TZS)", ["Swahili", "English"]),
    ("Myanmar", "Naypyidaw", 21.0, 96.0, 54000000, 676578, "Southeast Asia", "Military junta", "Kyat (MMK)", ["Burmese"]),
    ("Kenya", "Nairobi", 1.0, 38.0, 55000000, 580367, "East Africa", "Presidential republic", "Shilling (KES)", ["Swahili", "English"]),
    ("South Korea", "Seoul", 36.0, 128.0, 52000000, 100210, "East Asia", "Presidential republic", "Won (KRW)", ["Korean"]),
    ("Colombia", "Bogota", 4.0, -73.0, 52000000, 1141748, "South America", "Presidential republic", "Peso (COP)", ["Spanish"]),
    ("Spain", "Madrid", 40.0, -4.0, 48000000, 505990, "Southern Europe", "Constitutional monarchy", "Euro (EUR)", ["Spanish"]),
    ("Argentina", "Buenos Aires", -34.0, -64.0, 46000000, 2780400, "South America", "Federal presidential republic", "Peso (ARS)", ["Spanish"]),
    ("Algeria", "Algiers", 28.0, 3.0, 45000000, 2381741, "North Africa", "Presidential republic", "Dinar (DZD)", ["Arabic", "Berber"]),
    ("Sudan", "Khartoum", 15.0, 30.0, 48000000, 1886068, "North Africa", "Transitional / military", "Sudanese pound (SDG)", ["Arabic", "English"]),
    ("Uganda", "Kampala", 1.0, 32.0, 48000000, 241550, "East Africa", "Presidential republic", "Shilling (UGX)", ["English", "Swahili"]),
    ("Iraq", "Baghdad", 33.0, 44.0, 44000000, 438317, "Middle East", "Federal parliamentary republic", "Dinar (IQD)", ["Arabic", "Kurdish"]),
    ("Ukraine", "Kyiv", 49.0, 32.0, 38000000, 603500, "Eastern Europe", "Semi-presidential republic", "Hryvnia (UAH)", ["Ukrainian"]),
    ("Canada", "Ottawa", 60.0, -95.0, 40000000, 9984670, "North America", "Constitutional monarchy", "Canadian dollar (CAD)", ["English", "French"]),
    ("Poland", "Warsaw", 52.0, 19.0, 38000000, 312696, "Central Europe", "Parliamentary republic", "Zloty (PLN)", ["Polish"]),
    ("Morocco", "Rabat", 32.0, -6.0, 37000000, 446550, "North Africa", "Constitutional monarchy", "Dirham (MAD)", ["Arabic", "Berber"]),
    ("Saudi Arabia", "Riyadh", 24.0, 45.0, 37000000, 2149690, "Middle East", "Absolute monarchy", "Riyal (SAR)", ["Arabic"]),
    ("Uzbekistan", "Tashkent", 41.0, 64.0, 36000000, 447400, "Central Asia", "Presidential republic", "Som (UZS)", ["Uzbek"]),
    ("Peru", "Lima", -10.0, -76.0, 34000000, 1285216, "South America", "Presidential republic", "Sol (PEN)", ["Spanish", "Quechua"]),
    ("Angola", "Luanda", -12.0, 18.0, 36000000, 1246700, "Central Africa", "Presidential republic", "Kwanza (AOA)", ["Portuguese"]),
    ("Malaysia", "Kuala Lumpur", 4.0, 102.0, 34000000, 330803, "Southeast Asia", "Constitutional monarchy", "Ringgit (MYR)", ["Malay"]),
    ("Afghanistan", "Kabul", 34.0, 66.0, 41000000, 652230, "South Asia", "Islamic emirate (Taliban)", "Afghani (AFN)", ["Pashto", "Dari"]),
    ("Ghana", "Accra", 8.0, -1.0, 34000000, 238533, "West Africa", "Presidential republic", "Cedi (GHS)", ["English"]),
    ("Mozambique", "Maputo", -18.0, 35.0, 33000000, 801590, "Southern Africa", "Presidential republic", "Metical (MZN)", ["Portuguese"]),
    ("Yemen", "Sanaa", 15.0, 48.0, 34000000, 527968, "Middle East", "In civil war", "Rial (YER)", ["Arabic"]),
    ("Nepal", "Kathmandu", 28.0, 84.0, 30000000, 147181, "South Asia", "Federal parliamentary republic", "Rupee (NPR)", ["Nepali"]),
    ("Venezuela", "Caracas", 7.0, -66.0, 28000000, 916445, "South America", "Presidential republic", "Bolivar (VES)", ["Spanish"]),
    ("Madagascar", "Antananarivo", -19.0, 47.0, 30000000, 587041, "East Africa", "Semi-presidential republic", "Ariary (MGA)", ["Malagasy", "French"]),
    ("Ivory Coast", "Yamoussoukro", 8.0, -5.0, 28000000, 322463, "West Africa", "Presidential republic", "CFA franc (XOF)", ["French"]),
    ("Cameroon", "Yaounde", 6.0, 12.0, 28000000, 475442, "Central Africa", "Presidential republic", "CFA franc (XAF)", ["French", "English"]),
    ("Niger", "Niamey", 17.0, 8.0, 26000000, 1267000, "West Africa", "Military junta", "CFA franc (XOF)", ["French"]),
    ("Australia", "Canberra", -25.0, 134.0, 26000000, 7692024, "Oceania", "Constitutional monarchy", "Australian dollar (AUD)", ["English"]),
    ("North Korea", "Pyongyang", 40.0, 127.0, 26000000, 120538, "East Asia", "One-party socialist state", "Won (KPW)", ["Korean"]),
    ("Taiwan", "Taipei", 24.0, 121.0, 23000000, 36193, "East Asia", "Semi-presidential republic", "New Taiwan dollar (TWD)", ["Mandarin Chinese"]),
    ("Mali", "Bamako", 17.0, -4.0, 22000000, 1240192, "West Africa", "Military junta", "CFA franc (XOF)", ["French"]),
    ("Burkina Faso", "Ouagadougou", 12.0, -2.0, 22000000, 274200, "West Africa", "Military junta", "CFA franc (XOF)", ["French"]),
    ("Sri Lanka", "Colombo", 8.0, 81.0, 22000000, 65610, "South Asia", "Presidential republic", "Rupee (LKR)", ["Sinhala", "Tamil"]),
    ("Syria", "Damascus", 35.0, 38.0, 22000000, 185180, "Middle East", "Presidential republic", "Pound (SYP)", ["Arabic"]),
    ("Malawi", "Lilongwe", -13.0, 34.0, 21000000, 118484, "Southern Africa", "Presidential republic", "Kwacha (MWK)", ["Chichewa", "English"]),
    ("Kazakhstan", "Astana", 48.0, 68.0, 20000000, 2724900, "Central Asia", "Presidential republic", "Tenge (KZT)", ["Kazakh", "Russian"]),
    ("Chile", "Santiago", -33.0, -71.0, 20000000, 756102, "South America", "Presidential republic", "Peso (CLP)", ["Spanish"]),
    ("Zambia", "Lusaka", -13.0, 28.0, 20000000, 752618, "Southern Africa", "Presidential republic", "Kwacha (ZMW)", ["English"]),
    ("Romania", "Bucharest", 46.0, 25.0, 19000000, 238398, "Eastern Europe", "Semi-presidential republic", "Leu (RON)", ["Romanian"]),
    ("Ecuador", "Quito", -2.0, -78.0, 18000000, 283561, "South America", "Presidential republic", "US dollar (USD)", ["Spanish"]),
    ("Netherlands", "Amsterdam", 52.0, 5.0, 18000000, 41850, "Western Europe", "Constitutional monarchy", "Euro (EUR)", ["Dutch"]),
    ("Senegal", "Dakar", 14.0, -14.0, 18000000, 196722, "West Africa", "Presidential republic", "CFA franc (XOF)", ["French"]),
    ("Guatemala", "Guatemala City", 15.0, -90.0, 18000000, 108889, "Central America", "Presidential republic", "Quetzal (GTQ)", ["Spanish"]),
    ("Chad", "N'Djamena", 15.0, 19.0, 18000000, 1284000, "Central Africa", "Military / transitional", "CFA franc (XAF)", ["French", "Arabic"]),
    ("Somalia", "Mogadishu", 6.0, 46.0, 18000000, 637657, "East Africa", "Federal parliamentary republic", "Shilling (SOS)", ["Somali", "Arabic"]),
    ("Zimbabwe", "Harare", -19.0, 30.0, 16000000, 390757, "Southern Africa", "Presidential republic", "Zimbabwe dollar (ZWL)", ["English", "Shona", "Ndebele"]),
    ("Cambodia", "Phnom Penh", 13.0, 105.0, 17000000, 181035, "Southeast Asia", "Constitutional monarchy", "Riel (KHR)", ["Khmer"]),
    ("Rwanda", "Kigali", -2.0, 30.0, 14000000, 26338, "East Africa", "Presidential republic", "Franc (RWF)", ["Kinyarwanda", "French", "English"]),
    ("Guinea", "Conakry", 10.0, -11.0, 14000000, 245857, "West Africa", "Military junta", "Franc (GNF)", ["French"]),
    ("Benin", "Porto-Novo", 9.0, 2.0, 13000000, 114763, "West Africa", "Presidential republic", "CFA franc (XOF)", ["French"]),
    ("Burundi", "Gitega", -3.0, 30.0, 13000000, 27834, "East Africa", "Presidential republic", "Franc (BIF)", ["Kirundi", "French"]),
    ("Tunisia", "Tunis", 34.0, 9.0, 12000000, 163610, "North Africa", "Semi-presidential republic", "Dinar (TND)", ["Arabic"]),
    ("Bolivia", "Sucre", -17.0, -65.0, 12000000, 1098581, "South America", "Presidential republic", "Boliviano (BOB)", ["Spanish", "Quechua", "Aymara"]),
    ("Belgium", "Brussels", 51.0, 5.0, 12000000, 30528, "Western Europe", "Constitutional monarchy", "Euro (EUR)", ["Dutch", "French", "German"]),
    ("Haiti", "Port-au-Prince", 19.0, -72.0, 12000000, 27750, "Caribbean", "Provisional", "Gourde (HTG)", ["French", "Haitian Creole"]),
    ("Cuba", "Havana", 22.0, -79.0, 11000000, 109884, "Caribbean", "One-party socialist state", "Peso (CUP)", ["Spanish"]),
    ("South Sudan", "Juba", 7.0, 30.0, 11000000, 619745, "East Africa", "Presidential republic", "Pound (SSP)", ["English"]),
    ("Dominican Republic", "Santo Domingo", 19.0, -70.0, 11000000, 48671, "Caribbean", "Presidential republic", "Peso (DOP)", ["Spanish"]),
    ("Czechia", "Prague", 50.0, 15.0, 11000000, 78867, "Central Europe", "Parliamentary republic", "Koruna (CZK)", ["Czech"]),
    ("Greece", "Athens", 39.0, 22.0, 10000000, 131957, "Southern Europe", "Parliamentary republic", "Euro (EUR)", ["Greek"]),
    ("Jordan", "Amman", 31.0, 36.0, 11000000, 89342, "Middle East", "Constitutional monarchy", "Dinar (JOD)", ["Arabic"]),
    ("Portugal", "Lisbon", 39.0, -8.0, 10000000, 92090, "Southern Europe", "Semi-presidential republic", "Euro (EUR)", ["Portuguese"]),
    ("Azerbaijan", "Baku", 40.0, 48.0, 10000000, 86600, "Caucasus", "Presidential republic", "Manat (AZN)", ["Azerbaijani"]),
    ("Sweden", "Stockholm", 62.0, 15.0, 10000000, 450295, "Northern Europe", "Constitutional monarchy", "Krona (SEK)", ["Swedish"]),
    ("Hungary", "Budapest", 47.0, 19.0, 10000000, 93028, "Central Europe", "Parliamentary republic", "Forint (HUF)", ["Hungarian"]),
    ("United Arab Emirates", "Abu Dhabi", 24.0, 54.0, 10000000, 83600, "Middle East", "Federal absolute monarchy", "Dirham (AED)", ["Arabic"]),
    ("Belarus", "Minsk", 53.0, 28.0, 9000000, 207600, "Eastern Europe", "Presidential republic", "Ruble (BYN)", ["Belarusian", "Russian"]),
    ("Israel", "Jerusalem", 31.0, 35.0, 9500000, 22072, "Middle East", "Parliamentary republic", "Shekel (ILS)", ["Hebrew", "Arabic"]),
    ("Austria", "Vienna", 47.0, 14.0, 9000000, 83879, "Central Europe", "Federal parliamentary republic", "Euro (EUR)", ["German"]),
    ("Switzerland", "Bern", 47.0, 8.0, 9000000, 41285, "Central Europe", "Federal republic (directorial)", "Franc (CHF)", ["German", "French", "Italian", "Romansh"]),
    ("Togo", "Lome", 8.0, 1.0, 9000000, 56785, "West Africa", "Presidential republic", "CFA franc (XOF)", ["French"]),
    ("Sierra Leone", "Freetown", 8.0, -12.0, 8000000, 71740, "West Africa", "Presidential republic", "Leone (SLL)", ["English"]),
    ("Laos", "Vientiane", 18.0, 105.0, 8000000, 236800, "Southeast Asia", "One-party socialist state", "Kip (LAK)", ["Lao"]),
    ("Hong Kong", "Hong Kong", 22.3, 114.2, 7500000, 1104, "East Asia", "Special administrative region (China)", "HK dollar (HKD)", ["Cantonese", "English"]),
    ("Papua New Guinea", "Port Moresby", -6.0, 145.0, 10000000, 462840, "Oceania", "Constitutional monarchy", "Kina (PGK)", ["English", "Tok Pisin"]),
    ("Serbia", "Belgrade", 44.0, 21.0, 7000000, 88361, "Southeast Europe", "Parliamentary republic", "Dinar (RSD)", ["Serbian"]),
    ("Bulgaria", "Sofia", 43.0, 25.0, 6500000, 110879, "Southeast Europe", "Parliamentary republic", "Lev (BGN)", ["Bulgarian"]),
    ("Paraguay", "Asuncion", -23.0, -58.0, 7000000, 406752, "South America", "Presidential republic", "Guarani (PYG)", ["Spanish", "Guarani"]),
    ("Libya", "Tripoli", 27.0, 17.0, 7000000, 1759540, "North Africa", "Provisional / divided", "Dinar (LYD)", ["Arabic"]),
    ("Nicaragua", "Managua", 13.0, -85.0, 7000000, 130373, "Central America", "Presidential republic", "Cordoba (NIO)", ["Spanish"]),
    ("El Salvador", "San Salvador", 14.0, -89.0, 6000000, 21041, "Central America", "Presidential republic", "US dollar (USD)", ["Spanish"]),
    ("Denmark", "Copenhagen", 56.0, 10.0, 6000000, 43094, "Northern Europe", "Constitutional monarchy", "Krone (DKK)", ["Danish"]),
    ("Singapore", "Singapore", 1.35, 103.8, 5900000, 728, "Southeast Asia", "Parliamentary republic", "Singapore dollar (SGD)", ["English", "Malay", "Mandarin", "Tamil"]),
    ("Finland", "Helsinki", 64.0, 26.0, 5500000, 338424, "Northern Europe", "Parliamentary republic", "Euro (EUR)", ["Finnish", "Swedish"]),
    ("Norway", "Oslo", 62.0, 10.0, 5500000, 385207, "Northern Europe", "Constitutional monarchy", "Krone (NOK)", ["Norwegian"]),
    ("Slovakia", "Bratislava", 48.0, 19.0, 5400000, 49035, "Central Europe", "Parliamentary republic", "Euro (EUR)", ["Slovak"]),
    ("Ireland", "Dublin", 53.0, -8.0, 5100000, 70273, "Western Europe", "Parliamentary republic", "Euro (EUR)", ["English", "Irish"]),
    ("New Zealand", "Wellington", -41.0, 174.0, 5200000, 268021, "Oceania", "Constitutional monarchy", "NZ dollar (NZD)", ["English", "Maori"]),
    ("Costa Rica", "San Jose", 10.0, -84.0, 5100000, 51100, "Central America", "Presidential republic", "Colon (CRC)", ["Spanish"]),
    ("Liberia", "Monrovia", 6.0, -9.0, 5000000, 111369, "West Africa", "Presidential republic", "Liberian dollar (LRD)", ["English"]),
    ("Central African Republic", "Bangui", 7.0, 21.0, 5000000, 622984, "Central Africa", "Presidential republic", "CFA franc (XAF)", ["French", "Sango"]),
    ("Oman", "Muscat", 21.0, 57.0, 5000000, 309500, "Middle East", "Absolute monarchy", "Rial (OMR)", ["Arabic"]),
    ("Mauritania", "Nouakchott", 20.0, -10.0, 4900000, 1030700, "West Africa", "Presidential republic", "Ouguiya (MRU)", ["Arabic"]),
    ("Panama", "Panama City", 9.0, -80.0, 4400000, 75417, "Central America", "Presidential republic", "Balboa / USD (PAB)", ["Spanish"]),
    ("Kuwait", "Kuwait City", 29.0, 48.0, 4300000, 17818, "Middle East", "Constitutional monarchy", "Dinar (KWD)", ["Arabic"]),
    ("Croatia", "Zagreb", 45.0, 16.0, 3900000, 56594, "Southeast Europe", "Parliamentary republic", "Euro (EUR)", ["Croatian"]),
    ("Georgia", "Tbilisi", 42.0, 43.0, 3700000, 69700, "Caucasus", "Parliamentary republic", "Lari (GEL)", ["Georgian"]),
    ("Uruguay", "Montevideo", -33.0, -56.0, 3400000, 176215, "South America", "Presidential republic", "Peso (UYU)", ["Spanish"]),
    ("Mongolia", "Ulaanbaatar", 46.0, 105.0, 3400000, 1564110, "East Asia", "Semi-presidential republic", "Tugrik (MNT)", ["Mongolian"]),
    ("Bosnia and Herzegovina", "Sarajevo", 44.0, 18.0, 3200000, 51197, "Southeast Europe", "Parliamentary republic", "Marka (BAM)", ["Bosnian", "Serbian", "Croatian"]),
    ("Armenia", "Yerevan", 40.0, 45.0, 3000000, 29743, "Caucasus", "Parliamentary republic", "Dram (AMD)", ["Armenian"]),
    ("Jamaica", "Kingston", 18.0, -77.0, 2800000, 10991, "Caribbean", "Constitutional monarchy", "Dollar (JMD)", ["English"]),
    ("Qatar", "Doha", 25.0, 51.0, 2700000, 11586, "Middle East", "Absolute monarchy", "Riyal (QAR)", ["Arabic"]),
    ("Albania", "Tirana", 41.0, 20.0, 2800000, 28748, "Southeast Europe", "Parliamentary republic", "Lek (ALL)", ["Albanian"]),
    ("Lithuania", "Vilnius", 55.0, 24.0, 2800000, 65300, "Northern Europe", "Semi-presidential republic", "Euro (EUR)", ["Lithuanian"]),
    ("Namibia", "Windhoek", -22.0, 17.0, 2600000, 825615, "Southern Africa", "Presidential republic", "Dollar (NAD)", ["English"]),
    ("Botswana", "Gaborone", -22.0, 24.0, 2400000, 581730, "Southern Africa", "Presidential republic", "Pula (BWP)", ["English", "Tswana"]),
    ("Gabon", "Libreville", -1.0, 12.0, 2400000, 267668, "Central Africa", "Presidential republic", "CFA franc (XAF)", ["French"]),
    ("Slovenia", "Ljubljana", 46.0, 15.0, 2100000, 20273, "Central Europe", "Parliamentary republic", "Euro (EUR)", ["Slovene"]),
    ("Latvia", "Riga", 57.0, 25.0, 1900000, 64589, "Northern Europe", "Parliamentary republic", "Euro (EUR)", ["Latvian"]),
    ("North Macedonia", "Skopje", 42.0, 22.0, 1800000, 25713, "Southeast Europe", "Parliamentary republic", "Denar (MKD)", ["Macedonian"]),
    ("Guinea-Bissau", "Bissau", 12.0, -15.0, 2000000, 36125, "West Africa", "Semi-presidential republic", "CFA franc (XOF)", ["Portuguese"]),
    ("Estonia", "Tallinn", 59.0, 26.0, 1300000, 45227, "Northern Europe", "Parliamentary republic", "Euro (EUR)", ["Estonian"]),
    ("Mauritius", "Port Louis", -20.2, 57.5, 1300000, 2040, "East Africa", "Parliamentary republic", "Rupee (MUR)", ["English", "French"]),
    ("Cyprus", "Nicosia", 35.0, 33.0, 1300000, 9251, "Middle East / Europe", "Presidential republic", "Euro (EUR)", ["Greek", "Turkish"]),
    ("Eswatini", "Mbabane", -26.5, 31.5, 1200000, 17364, "Southern Africa", "Absolute monarchy", "Lilangeni (SZL)", ["Swazi", "English"]),
    ("Bhutan", "Thimphu", 27.0, 90.0, 800000, 38394, "South Asia", "Constitutional monarchy", "Ngultrum (BTN)", ["Dzongkha"]),
    ("Luxembourg", "Luxembourg", 49.6, 6.1, 660000, 2586, "Western Europe", "Constitutional monarchy", "Euro (EUR)", ["Luxembourgish", "French", "German"]),
    ("Iceland", "Reykjavik", 65.0, -18.0, 380000, 103000, "Northern Europe", "Parliamentary republic", "Krona (ISK)", ["Icelandic"]),
    ("Malta", "Valletta", 35.9, 14.5, 540000, 316, "Southern Europe", "Parliamentary republic", "Euro (EUR)", ["Maltese", "English"]),
    ("Fiji", "Suva", -18.0, 178.0, 930000, 18274, "Oceania", "Parliamentary republic", "Dollar (FJD)", ["English", "Fijian", "Hindi"]),
    ("Brunei", "Bandar Seri Begawan", 4.9, 114.9, 450000, 5765, "Southeast Asia", "Absolute monarchy", "Dollar (BND)", ["Malay"]),
]


def main():
    feats = []
    seen = set()
    for row in C:
        name, cap, lat, lon, pop, area, region, gov, cur, langs = row
        assert name.lower() not in seen, "dup: " + name
        seen.add(name.lower())
        assert -90 <= lat <= 90 and -180 <= lon <= 180, "bad coords: " + name
        feats.append({
            "type": "Feature",
            "properties": {
                "name": name, "capital": cap, "population": int(pop),
                "area_km2": int(area), "region": region, "government": gov,
                "currency": cur, "languages": langs,
            },
            "geometry": {"type": "Point", "coordinates": [round(lon, 2), round(lat, 2)]},
        })
    doc = {
        "type": "FeatureCollection",
        "_note": "Present-day country facts (approximate reference values). "
                 "coordinates [lon, lat]. Generated by tools/gen_countries.py.",
        "features": feats,
    }
    out = "assets/data/countries.geojson"
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w", encoding="utf-8") as f:
        json.dump(doc, f, ensure_ascii=False, indent=0)
    print("wrote %s: %d countries" % (out, len(feats)))


if __name__ == "__main__":
    main()
