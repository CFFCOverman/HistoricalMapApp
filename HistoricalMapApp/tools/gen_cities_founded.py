#!/usr/bin/env python3
"""Stamp foundedYear onto the modern-city dataset (M99).

Without a founding year every modern city has FoundedYear == 0, which the app
reads as "always present" — so Tokyo shows up in 3000 BC and dragging the
timeline never changes the Cities list.

Dates are the conventional founding / first-settlement year of the *place*, not
the year it became a capital or was incorporated (Beijing is 1045 BC, not 1949).
Negative = BCE. Idempotent: rerunning leaves an already-stamped file unchanged.
"""

import json
import pathlib

DATA = pathlib.Path(__file__).resolve().parent.parent / "assets" / "data" / "cities_modern.geojson"

FOUNDED = {
    # ---- East Asia ----
    "Tokyo": 1457, "Osaka": 645, "Seoul": -18, "Pyongyang": -1122,
    "Shanghai": 1291, "Guangzhou": -214, "Shenzhen": 331, "Chengdu": -311,
    "Chongqing": -316, "Wuhan": 223, "Hong Kong": 1841, "Taipei": 1709,
    "Ulaanbaatar": 1639,
    # ---- Southeast Asia ----
    "Hanoi": 1010, "Ho Chi Minh City": 1698, "Bangkok": 1782, "Phnom Penh": 1372,
    "Vientiane": 1560, "Naypyidaw": 2005, "Yangon": 1028, "Kuala Lumpur": 1857,
    "Singapore": 1299, "Jakarta": 397, "Surabaya": 1293, "Manila": 1571,
    "Bandar Seri Begawan": 1400, "Dili": 1520,
    # ---- South Asia ----
    "New Delhi": 1911, "Mumbai": 1507, "Kolkata": 1690, "Chennai": 1639,
    "Bengaluru": 1537, "Hyderabad": 1591, "Islamabad": 1960, "Karachi": 1729,
    "Dhaka": 1608, "Kathmandu": 723, "Thimphu": 1216, "Colombo": 1505,
    "Malé": 1117,
    # ---- Central Asia ----
    "Kabul": -1500, "Tashkent": -200, "Astana": 1830, "Almaty": 1854,
    "Bishkek": 1825, "Dushanbe": 1676, "Ashgabat": 1881,
    # ---- Middle East ----
    "Tehran": 1220, "Riyadh": 1746, "Jeddah": 647, "Sanaa": -600, "Muscat": 1,
    "Abu Dhabi": 1761, "Dubai": 1833, "Doha": 1825, "Manama": 1345,
    "Kuwait City": 1613, "Amman": -1200, "Beirut": -3000, "Tel Aviv": 1909,
    "Ankara": -1200, "Istanbul": -660, "Nicosia": -300,
    # ---- Caucasus ----
    "Tbilisi": 458, "Yerevan": -782, "Baku": 800,
    # ---- Eastern Europe ----
    "Saint Petersburg": 1703, "Kyiv": 482, "Minsk": 1067, "Warsaw": 1300,
    "Prague": 870, "Bratislava": 907, "Budapest": 1000, "Bucharest": 1459,
    "Sofia": -500, "Belgrade": -279, "Zagreb": 1094, "Sarajevo": 1461,
    "Ljubljana": -50, "Skopje": -200, "Podgorica": 1326, "Tirana": 1614,
    "Pristina": 1300, "Chisinau": 1436,
    # ---- Western / Central Europe ----
    "Berlin": 1237, "Hamburg": 808, "Munich": 1158, "Milan": -590,
    "Madrid": 865, "Barcelona": -218, "Lisbon": -1200, "Brussels": 979,
    "Amsterdam": 1275, "Luxembourg": 963, "Dublin": 841, "Bern": 1191,
    "Zurich": -15, "Valletta": 1566,
    # ---- Nordics / Baltics ----
    "Copenhagen": 1167, "Oslo": 1040, "Stockholm": 1252, "Helsinki": 1550,
    "Tallinn": 1219, "Riga": 1201, "Vilnius": 1323, "Reykjavik": 874,
    # ---- North Africa ----
    "Tripoli": -700, "Tunis": -800, "Algiers": -1200, "Rabat": 1146,
    "Casablanca": 1770,
    # ---- West Africa ----
    "Nouakchott": 1958, "Dakar": 1857, "Bamako": 1640, "Ouagadougou": 1441,
    "Niamey": 1700, "Conakry": 1885, "Freetown": 1792, "Monrovia": 1822,
    "Abidjan": 1903, "Yamoussoukro": 1901, "Accra": 1600, "Lome": 1897,
    "Cotonou": 1830, "Porto-Novo": 1600, "Abuja": 1976, "Lagos": 1450,
    # ---- Central Africa ----
    "Yaounde": 1888, "Libreville": 1843, "Brazzaville": 1880, "Kinshasa": 1881,
    "Luanda": 1576, "N'Djamena": 1900, "Bangui": 1889,
    # ---- Southern Africa ----
    "Windhoek": 1840, "Gaborone": 1890, "Pretoria": 1855, "Johannesburg": 1886,
    "Cape Town": 1652, "Maseru": 1869, "Mbabane": 1902, "Maputo": 1781,
    "Harare": 1890, "Lusaka": 1905, "Lilongwe": 1902, "Antananarivo": 1610,
    "Port Louis": 1735,
    # ---- East Africa / Horn ----
    "Nairobi": 1899, "Kampala": 1890, "Kigali": 1907, "Bujumbura": 1871,
    "Dodoma": 1907, "Dar es Salaam": 1865, "Addis Ababa": 1886, "Asmara": 1100,
    "Djibouti": 1888, "Mogadishu": 900, "Khartoum": 1821, "Juba": 1922,
    # ---- North America ----
    "Washington": 1791, "Los Angeles": 1781, "Chicago": 1833, "Houston": 1836,
    "San Francisco": 1776, "Miami": 1896, "Toronto": 1793, "Ottawa": 1826,
    "Montreal": 1642, "Vancouver": 1886, "Mexico City": 1325,
    "Guadalajara": 1542,
    # ---- Central America / Caribbean ----
    "Guatemala City": 1776, "Belmopan": 1970, "San Salvador": 1525,
    "Tegucigalpa": 1578, "Managua": 1819, "San Jose": 1738, "Panama City": 1519,
    "Havana": 1519, "Kingston": 1692, "Port-au-Prince": 1749,
    "Santo Domingo": 1496, "Nassau": 1670,
    # ---- South America ----
    "Bogota": 1538, "Medellin": 1616, "Caracas": 1567, "Quito": 1534,
    "Guayaquil": 1538, "Lima": 1535, "La Paz": 1548, "Sucre": 1538,
    "Santiago": 1541, "Buenos Aires": 1536, "Montevideo": 1724,
    "Asuncion": 1537, "Brasilia": 1960, "Sao Paulo": 1554,
    "Rio de Janeiro": 1565, "Georgetown": 1781, "Paramaribo": 1613,
    # ---- Oceania ----
    "Canberra": 1913, "Melbourne": 1835, "Wellington": 1839, "Auckland": 1840,
    "Port Moresby": 1873, "Suva": 1849, "Honiara": 1952, "Nuku'alofa": 1800,
    "Apia": 1850, "Port Vila": 1906,
}


def main() -> None:
    doc = json.loads(DATA.read_text(encoding="utf-8"))
    feats = doc["features"]

    stamped, already, missing = 0, 0, []
    for f in feats:
        p = f["properties"]
        name = p["name"]
        if "foundedYear" in p:
            already += 1
            continue
        if name in FOUNDED:
            p["foundedYear"] = FOUNDED[name]
            stamped += 1
        else:
            missing.append(name)

    # Keep properties in a stable, readable order.
    order = ["name", "country", "foundedYear", "population", "capital"]
    for f in feats:
        p = f["properties"]
        f["properties"] = {k: p[k] for k in order if k in p} | {
            k: v for k, v in p.items() if k not in order
        }

    DATA.write_text(json.dumps(doc, ensure_ascii=False, indent=1), encoding="utf-8")

    print(f"cities_modern.geojson: {len(feats)} cities")
    print(f"  stamped this run : {stamped}")
    print(f"  already had year : {already}")
    if missing:
        print(f"  NO founding year : {len(missing)} -> {', '.join(missing)}")
        print("  (these stay 'always present'; add them to FOUNDED to fix)")
    else:
        print("  NO founding year : 0  ✓ every city is year-gated")


if __name__ == "__main__":
    main()
