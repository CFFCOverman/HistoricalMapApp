# -*- coding: utf-8 -*-
"""
gen_admin1.py — build assets/data/admin1.geojson, a first-level administrative
division layer (provinces / states / regions) for the globe's mid-zoom LOD tier.

Covers the major large countries where province labels matter most; extend the
ADMIN table freely (name, country, lat, lon). Coordinates are approximate
centroids/capitals — invisible-scale error on a globe. Not exhaustive globally.

    python tools/gen_admin1.py
"""
import json, os

# (country, name, lat, lon)
ADMIN = [
    # ================= United States (50) =================
    ("United States","Alabama",32.8,-86.8),("United States","Alaska",64.2,-149.5),
    ("United States","Arizona",34.2,-111.7),("United States","Arkansas",34.8,-92.4),
    ("United States","California",37.2,-119.4),("United States","Colorado",39.0,-105.5),
    ("United States","Connecticut",41.6,-72.7),("United States","Delaware",39.0,-75.5),
    ("United States","Florida",28.6,-82.4),("United States","Georgia",32.6,-83.4),
    ("United States","Hawaii",20.3,-156.4),("United States","Idaho",44.4,-114.6),
    ("United States","Illinois",40.0,-89.2),("United States","Indiana",39.9,-86.3),
    ("United States","Iowa",42.0,-93.5),("United States","Kansas",38.5,-98.4),
    ("United States","Kentucky",37.5,-85.3),("United States","Louisiana",31.0,-92.0),
    ("United States","Maine",45.4,-69.2),("United States","Maryland",39.0,-76.8),
    ("United States","Massachusetts",42.3,-71.8),("United States","Michigan",44.3,-85.6),
    ("United States","Minnesota",46.3,-94.3),("United States","Mississippi",32.7,-89.7),
    ("United States","Missouri",38.4,-92.5),("United States","Montana",47.0,-109.6),
    ("United States","Nebraska",41.5,-99.8),("United States","Nevada",39.3,-116.6),
    ("United States","New Hampshire",43.7,-71.6),("United States","New Jersey",40.2,-74.6),
    ("United States","New Mexico",34.4,-106.1),("United States","New York",42.9,-75.5),
    ("United States","North Carolina",35.6,-79.4),("United States","North Dakota",47.4,-100.5),
    ("United States","Ohio",40.3,-82.8),("United States","Oklahoma",35.6,-97.5),
    ("United States","Oregon",44.0,-120.5),("United States","Pennsylvania",40.9,-77.8),
    ("United States","Rhode Island",41.7,-71.5),("United States","South Carolina",33.9,-80.9),
    ("United States","South Dakota",44.4,-100.3),("United States","Tennessee",35.9,-86.4),
    ("United States","Texas",31.5,-99.3),("United States","Utah",39.3,-111.7),
    ("United States","Vermont",44.1,-72.7),("United States","Virginia",37.5,-78.8),
    ("United States","Washington",47.4,-120.5),("United States","West Virginia",38.6,-80.6),
    ("United States","Wisconsin",44.6,-89.9),("United States","Wyoming",43.0,-107.5),
    # ================= China (34) =================
    ("China","Beijing",40.0,116.4),("China","Tianjin",39.1,117.2),("China","Hebei",38.5,115.5),
    ("China","Shanxi",37.5,112.3),("China","Inner Mongolia",44.0,113.0),("China","Liaoning",41.5,122.6),
    ("China","Jilin",43.7,126.2),("China","Heilongjiang",47.8,128.0),("China","Shanghai",31.2,121.5),
    ("China","Jiangsu",33.0,119.8),("China","Zhejiang",29.2,120.2),("China","Anhui",31.8,117.2),
    ("China","Fujian",26.1,118.3),("China","Jiangxi",27.6,115.7),("China","Shandong",36.4,118.5),
    ("China","Henan",34.0,113.6),("China","Hubei",31.0,112.3),("China","Hunan",27.6,111.7),
    ("China","Guangdong",23.4,113.4),("China","Guangxi",23.8,108.3),("China","Hainan",19.2,109.7),
    ("China","Chongqing",29.6,107.9),("China","Sichuan",30.6,102.9),("China","Guizhou",26.8,106.9),
    ("China","Yunnan",24.5,101.5),("China","Tibet",31.7,88.4),("China","Shaanxi",35.1,108.9),
    ("China","Gansu",37.0,103.0),("China","Qinghai",35.7,96.0),("China","Ningxia",37.3,106.2),
    ("China","Xinjiang",41.1,85.3),("China","Hong Kong",22.3,114.2),("China","Macau",22.2,113.5),
    ("China","Taiwan",23.7,120.9),
    # ================= India (major states/UTs) =================
    ("India","Andhra Pradesh",15.9,79.7),("India","Arunachal Pradesh",28.0,94.7),
    ("India","Assam",26.2,92.9),("India","Bihar",25.7,85.6),("India","Chhattisgarh",21.3,81.9),
    ("India","Goa",15.4,74.0),("India","Gujarat",22.7,71.6),("India","Haryana",29.2,76.4),
    ("India","Himachal Pradesh",31.9,77.2),("India","Jharkhand",23.6,85.3),
    ("India","Karnataka",15.3,75.7),("India","Kerala",10.5,76.3),("India","Madhya Pradesh",23.5,78.4),
    ("India","Maharashtra",19.4,75.7),("India","Manipur",24.7,93.9),("India","Meghalaya",25.5,91.4),
    ("India","Mizoram",23.3,92.8),("India","Nagaland",26.1,94.5),("India","Odisha",20.5,84.6),
    ("India","Punjab",31.1,75.4),("India","Rajasthan",26.6,73.8),("India","Sikkim",27.5,88.5),
    ("India","Tamil Nadu",11.1,78.4),("India","Telangana",17.9,79.0),("India","Tripura",23.7,91.7),
    ("India","Uttar Pradesh",27.0,80.9),("India","Uttarakhand",30.1,79.2),("India","West Bengal",23.4,87.9),
    ("India","Delhi",28.6,77.2),("India","Jammu and Kashmir",33.8,76.6),
    # ================= Canada (13) =================
    ("Canada","Ontario",50.0,-85.0),("Canada","Quebec",52.0,-72.0),("Canada","British Columbia",53.7,-125.0),
    ("Canada","Alberta",53.9,-116.6),("Canada","Manitoba",53.8,-98.8),("Canada","Saskatchewan",54.0,-106.0),
    ("Canada","Nova Scotia",45.0,-63.0),("Canada","New Brunswick",46.5,-66.4),
    ("Canada","Newfoundland and Labrador",53.1,-59.0),("Canada","Prince Edward Island",46.4,-63.2),
    ("Canada","Yukon",63.5,-135.0),("Canada","Northwest Territories",64.8,-119.0),("Canada","Nunavut",70.0,-90.7),
    # ================= Australia (8) =================
    ("Australia","New South Wales",-32.0,147.0),("Australia","Victoria",-37.0,144.5),
    ("Australia","Queensland",-22.5,144.5),("Australia","Western Australia",-25.5,122.0),
    ("Australia","South Australia",-30.0,135.5),("Australia","Tasmania",-42.0,146.6),
    ("Australia","Northern Territory",-19.5,133.4),("Australia","Australian Capital Territory",-35.5,149.0),
    # ================= Brazil (27) =================
    ("Brazil","Acre",-9.0,-70.0),("Brazil","Alagoas",-9.6,-36.6),("Brazil","Amapa",1.4,-51.8),
    ("Brazil","Amazonas",-4.2,-63.0),("Brazil","Bahia",-12.5,-41.7),("Brazil","Ceara",-5.2,-39.6),
    ("Brazil","Distrito Federal",-15.8,-47.9),("Brazil","Espirito Santo",-19.6,-40.5),
    ("Brazil","Goias",-16.0,-49.5),("Brazil","Maranhao",-5.4,-45.4),("Brazil","Mato Grosso",-13.0,-55.9),
    ("Brazil","Mato Grosso do Sul",-20.5,-54.6),("Brazil","Minas Gerais",-18.5,-44.5),
    ("Brazil","Para",-4.0,-53.0),("Brazil","Paraiba",-7.2,-36.7),("Brazil","Parana",-24.8,-51.4),
    ("Brazil","Pernambuco",-8.4,-37.9),("Brazil","Piaui",-7.7,-42.7),("Brazil","Rio de Janeiro",-22.2,-42.7),
    ("Brazil","Rio Grande do Norte",-5.8,-36.6),("Brazil","Rio Grande do Sul",-30.0,-53.5),
    ("Brazil","Rondonia",-10.9,-62.8),("Brazil","Roraima",2.1,-61.4),("Brazil","Santa Catarina",-27.2,-50.5),
    ("Brazil","Sao Paulo",-22.2,-48.6),("Brazil","Sergipe",-10.6,-37.4),("Brazil","Tocantins",-10.2,-48.3),
    # ================= Mexico (major) =================
    ("Mexico","Baja California",30.0,-115.3),("Mexico","Sonora",29.6,-110.9),("Mexico","Chihuahua",28.6,-106.1),
    ("Mexico","Coahuila",27.3,-102.0),("Mexico","Nuevo Leon",25.6,-99.9),("Mexico","Sinaloa",25.0,-107.5),
    ("Mexico","Durango",24.6,-104.7),("Mexico","Jalisco",20.6,-103.4),("Mexico","Guanajuato",21.0,-101.3),
    ("Mexico","Michoacan",19.2,-101.9),("Mexico","Veracruz",19.2,-96.4),("Mexico","Puebla",19.0,-97.9),
    ("Mexico","Oaxaca",17.1,-96.7),("Mexico","Chiapas",16.4,-92.6),("Mexico","Yucatan",20.7,-89.1),
    ("Mexico","Quintana Roo",19.6,-88.0),("Mexico","Tamaulipas",24.3,-98.6),("Mexico","Mexico City",19.4,-99.1),
    # ================= Russia (major federal subjects) =================
    ("Russia","Moscow Oblast",55.5,37.0),("Russia","Krasnodar Krai",45.3,39.0),
    ("Russia","Sverdlovsk Oblast",58.5,61.0),("Russia","Tatarstan",55.5,50.5),
    ("Russia","Bashkortostan",54.3,56.5),("Russia","Chelyabinsk Oblast",54.4,61.0),
    ("Russia","Rostov Oblast",47.5,41.0),("Russia","Novosibirsk Oblast",55.0,79.5),
    ("Russia","Krasnoyarsk Krai",62.0,93.0),("Russia","Sakha (Yakutia)",66.0,129.0),
    ("Russia","Irkutsk Oblast",56.5,104.0),("Russia","Khabarovsk Krai",52.0,136.0),
    ("Russia","Primorsky Krai",45.0,134.5),("Russia","Tyumen Oblast",58.0,70.0),
    ("Russia","Krasnoyarsk",62.0,93.0),("Russia","Chukotka",66.0,171.0),
    ("Russia","Kamchatka Krai",56.0,159.0),("Russia","Murmansk Oblast",68.0,34.0),
    ("Russia","Arkhangelsk Oblast",63.5,42.0),("Russia","Perm Krai",58.6,56.3),
    ("Russia","Samara Oblast",53.2,50.5),("Russia","Volgograd Oblast",49.5,44.0),
    ("Russia","Saint Petersburg",59.9,30.3),("Russia","Omsk Oblast",56.0,73.4),
    ("Russia","Kemerovo Oblast",54.5,86.5),("Russia","Zabaykalsky Krai",52.0,116.0),
    ("Russia","Amur Oblast",53.0,128.0),("Russia","Magadan Oblast",62.5,153.0),
    # ================= Argentina (24) =================
    ("Argentina","Buenos Aires",-36.0,-60.0),("Argentina","Cordoba",-32.0,-63.5),
    ("Argentina","Santa Fe",-31.0,-61.0),("Argentina","Mendoza",-34.6,-68.4),
    ("Argentina","Tucuman",-26.9,-65.2),("Argentina","Salta",-24.3,-65.0),
    ("Argentina","Entre Rios",-32.0,-59.2),("Argentina","Misiones",-26.9,-54.5),
    ("Argentina","Chaco",-26.4,-60.5),("Argentina","Corrientes",-28.8,-57.8),
    ("Argentina","Santiago del Estero",-27.8,-63.3),("Argentina","San Juan",-30.8,-68.9),
    ("Argentina","Jujuy",-23.3,-65.7),("Argentina","Rio Negro",-40.0,-67.0),
    ("Argentina","Neuquen",-38.5,-70.0),("Argentina","Formosa",-24.9,-59.9),
    ("Argentina","Chubut",-43.5,-68.5),("Argentina","San Luis",-33.7,-66.0),
    ("Argentina","Catamarca",-27.3,-66.9),("Argentina","La Rioja",-29.7,-67.0),
    ("Argentina","La Pampa",-37.0,-66.0),("Argentina","Santa Cruz",-49.0,-70.0),
    ("Argentina","Tierra del Fuego",-54.0,-68.3),("Argentina","Ciudad de Buenos Aires",-34.6,-58.4),
    # ================= Kazakhstan (major) =================
    ("Kazakhstan","Almaty Region",44.5,78.0),("Kazakhstan","Karaganda",48.0,71.5),
    ("Kazakhstan","East Kazakhstan",49.0,82.0),("Kazakhstan","Aktobe",49.0,58.0),
    ("Kazakhstan","Kostanay",52.0,64.0),("Kazakhstan","Pavlodar",52.3,77.0),
    ("Kazakhstan","Mangystau",44.0,53.0),("Kazakhstan","Atyrau",47.5,52.0),
    ("Kazakhstan","Kyzylorda",45.0,64.0),("Kazakhstan","Turkistan",43.5,68.5),
    # ================= Germany (16) =================
    ("Germany","Bavaria",48.8,11.5),("Germany","North Rhine-Westphalia",51.4,7.5),
    ("Germany","Baden-Wurttemberg",48.6,9.0),("Germany","Lower Saxony",52.8,9.4),
    ("Germany","Hesse",50.6,9.0),("Germany","Saxony",51.0,13.4),("Germany","Rhineland-Palatinate",49.9,7.3),
    ("Germany","Berlin",52.5,13.4),("Germany","Schleswig-Holstein",54.2,9.7),("Germany","Brandenburg",52.4,13.0),
    ("Germany","Saxony-Anhalt",51.9,11.7),("Germany","Thuringia",50.9,11.0),("Germany","Hamburg",53.5,10.0),
    ("Germany","Mecklenburg-Vorpommern",53.6,12.7),("Germany","Saarland",49.4,6.9),("Germany","Bremen",53.1,8.8),
    # ================= France (regions) =================
    ("France","Ile-de-France",48.8,2.5),("France","Auvergne-Rhone-Alpes",45.5,4.5),
    ("France","Nouvelle-Aquitaine",44.8,0.5),("France","Occitanie",43.7,2.0),
    ("France","Hauts-de-France",50.0,2.8),("France","Grand Est",48.6,5.5),
    ("France","Provence-Alpes-Cote d'Azur",43.9,6.0),("France","Normandy",49.1,0.2),
    ("France","Brittany",48.2,-2.9),("France","Pays de la Loire",47.5,-0.8),
    ("France","Bourgogne-Franche-Comte",47.2,5.0),("France","Centre-Val de Loire",47.5,1.7),
    ("France","Corsica",42.2,9.1),
    # ================= Indonesia (major provinces) =================
    ("Indonesia","West Java",-6.9,107.6),("Indonesia","East Java",-7.5,112.5),
    ("Indonesia","Central Java",-7.2,110.4),("Indonesia","North Sumatra",2.5,99.0),
    ("Indonesia","South Sumatra",-3.3,104.0),("Indonesia","Jakarta",-6.2,106.8),
    ("Indonesia","Banten",-6.4,106.1),("Indonesia","South Sulawesi",-4.0,120.0),
    ("Indonesia","West Kalimantan",0.0,111.5),("Indonesia","East Kalimantan",0.5,116.5),
    ("Indonesia","Papua",-4.3,138.0),("Indonesia","Bali",-8.4,115.2),("Indonesia","Riau",0.5,101.7),
    # ================= UK nations =================
    ("United Kingdom","England",52.5,-1.5),("United Kingdom","Scotland",56.8,-4.2),
    ("United Kingdom","Wales",52.3,-3.8),("United Kingdom","Northern Ireland",54.7,-6.7),
    # ================= Others (selected big states) =================
    ("Pakistan","Punjab",31.0,72.0),("Pakistan","Sindh",26.0,68.5),("Pakistan","Khyber Pakhtunkhwa",34.5,72.0),
    ("Pakistan","Balochistan",28.5,65.5),
    ("Nigeria","Lagos",6.5,3.4),("Nigeria","Kano",12.0,8.5),("Nigeria","Rivers",4.8,6.9),
    ("South Africa","Gauteng",-26.3,28.1),("South Africa","Western Cape",-33.5,20.0),
    ("South Africa","KwaZulu-Natal",-29.0,30.9),("South Africa","Eastern Cape",-32.3,26.4),
    ("Italy","Lombardy",45.6,9.7),("Italy","Lazio",41.9,12.7),("Italy","Sicily",37.6,14.0),
    ("Italy","Veneto",45.6,11.8),("Italy","Campania",40.8,14.9),("Italy","Tuscany",43.4,11.2),
    ("Spain","Andalusia",37.5,-4.7),("Spain","Catalonia",41.8,1.5),("Spain","Madrid",40.4,-3.7),
    ("Spain","Valencia",39.4,-0.8),("Spain","Galicia",42.8,-8.0),("Spain","Castile and Leon",41.7,-4.7),
    ("Japan","Hokkaido",43.3,142.8),("Japan","Tokyo",35.7,139.7),("Japan","Osaka",34.6,135.5),
    ("Japan","Aichi",35.1,137.2),("Japan","Fukuoka",33.6,130.4),("Japan","Hiroshima",34.6,132.7),
    ("Japan","Miyagi",38.4,140.9),("Japan","Okinawa",26.3,127.9),
    # ================= Batch 2 (M95): more countries =================
    # Turkey (major provinces)
    ("Turkey","Istanbul",41.1,28.9),("Turkey","Ankara",39.9,32.9),("Turkey","Izmir",38.4,27.1),
    ("Turkey","Bursa",40.2,29.1),("Turkey","Antalya",36.9,30.7),("Turkey","Adana",37.0,35.3),
    ("Turkey","Konya",37.9,32.5),("Turkey","Gaziantep",37.1,37.4),("Turkey","Sanliurfa",37.2,38.8),
    ("Turkey","Trabzon",41.0,39.7),("Turkey","Erzurum",39.9,41.3),("Turkey","Diyarbakir",37.9,40.2),
    # Iran (major provinces)
    ("Iran","Tehran",35.7,51.4),("Iran","Isfahan",32.7,51.7),("Iran","Fars",29.1,53.0),
    ("Iran","Khorasan Razavi",35.5,59.2),("Iran","East Azerbaijan",37.9,46.8),("Iran","Khuzestan",31.3,49.3),
    ("Iran","Mazandaran",36.3,52.7),("Iran","Kerman",30.0,57.5),("Iran","Sistan and Baluchestan",28.5,60.5),
    ("Iran","Gilan",37.2,49.8),("Iran","Kurdistan",35.5,47.0),("Iran","Hormozgan",27.2,55.5),
    # Egypt (governorates)
    ("Egypt","Cairo",30.05,31.24),("Egypt","Giza",29.5,30.5),("Egypt","Alexandria",31.0,29.9),
    ("Egypt","Aswan",24.1,32.9),("Egypt","Luxor",25.7,32.6),("Egypt","Red Sea",26.0,34.0),
    ("Egypt","Sharqia",30.7,31.6),("Egypt","Dakahlia",31.0,31.5),("Egypt","Beheira",30.8,30.4),
    ("Egypt","Minya",28.1,30.7),("Egypt","Asyut",27.2,31.2),("Egypt","New Valley",25.5,29.0),
    # Saudi Arabia (regions)
    ("Saudi Arabia","Riyadh",24.7,46.7),("Saudi Arabia","Makkah",21.4,40.4),("Saudi Arabia","Eastern Province",25.4,49.6),
    ("Saudi Arabia","Madinah",24.5,39.6),("Saudi Arabia","Asir",19.0,42.5),("Saudi Arabia","Qassim",26.2,43.5),
    ("Saudi Arabia","Tabuk",28.4,36.6),("Saudi Arabia","Hail",27.5,41.7),("Saudi Arabia","Jizan",17.0,42.7),
    # Iraq (governorates)
    ("Iraq","Baghdad",33.3,44.4),("Iraq","Basra",30.5,47.8),("Iraq","Nineveh",36.3,42.4),
    ("Iraq","Erbil",36.2,44.0),("Iraq","Sulaymaniyah",35.6,45.4),("Iraq","Anbar",33.4,42.5),
    ("Iraq","Najaf",31.5,44.3),("Iraq","Dhi Qar",31.1,46.3),("Iraq","Kirkuk",35.5,44.4),
    # Ukraine (oblasts)
    ("Ukraine","Kyiv",50.0,30.5),("Ukraine","Kharkiv",49.8,36.3),("Ukraine","Dnipropetrovsk",48.5,34.5),
    ("Ukraine","Odesa",46.5,30.7),("Ukraine","Donetsk",48.0,37.8),("Ukraine","Lviv",49.8,24.0),
    ("Ukraine","Zaporizhzhia",47.5,35.4),("Ukraine","Crimea",45.3,34.4),("Ukraine","Luhansk",48.6,39.3),
    ("Ukraine","Vinnytsia",49.2,28.5),("Ukraine","Poltava",49.6,34.5),
    # Poland (voivodeships)
    ("Poland","Masovian",52.2,21.0),("Poland","Silesian",50.3,19.0),("Poland","Greater Poland",52.4,17.0),
    ("Poland","Lesser Poland",49.9,20.0),("Poland","Lower Silesian",51.1,16.5),("Poland","Lodz",51.6,19.4),
    ("Poland","Pomeranian",54.1,18.0),("Poland","Lublin",51.2,22.9),("Poland","Subcarpathian",50.0,22.2),
    ("Poland","West Pomeranian",53.6,15.5),
    # Vietnam (major)
    ("Vietnam","Hanoi",21.0,105.8),("Vietnam","Ho Chi Minh City",10.8,106.7),("Vietnam","Da Nang",16.1,108.2),
    ("Vietnam","Hai Phong",20.8,106.7),("Vietnam","Can Tho",10.0,105.8),("Vietnam","Nghe An",19.2,104.9),
    ("Vietnam","Thanh Hoa",20.0,105.5),("Vietnam","Dak Lak",12.7,108.2),("Vietnam","Lam Dong",11.9,108.4),
    # Thailand (major)
    ("Thailand","Bangkok",13.8,100.5),("Thailand","Chiang Mai",18.8,98.98),("Thailand","Nakhon Ratchasima",14.97,102.1),
    ("Thailand","Khon Kaen",16.4,102.8),("Thailand","Songkhla",7.2,100.6),("Thailand","Ubon Ratchathani",15.2,104.9),
    ("Thailand","Phuket",7.9,98.4),("Thailand","Udon Thani",17.4,102.8),
    # Philippines (regions/provinces)
    ("Philippines","Metro Manila",14.6,121.0),("Philippines","Cebu",10.3,123.9),("Philippines","Davao",7.1,125.6),
    ("Philippines","Iloilo",10.7,122.6),("Philippines","Pampanga",15.1,120.7),("Philippines","Cavite",14.3,120.9),
    ("Philippines","Zamboanga",6.9,122.1),("Philippines","Cagayan de Oro",8.5,124.6),
    # Malaysia (states)
    ("Malaysia","Selangor",3.2,101.5),("Malaysia","Johor",1.9,103.3),("Malaysia","Sarawak",2.5,113.5),
    ("Malaysia","Sabah",5.5,117.0),("Malaysia","Penang",5.4,100.3),("Malaysia","Perak",4.6,101.1),
    ("Malaysia","Kedah",6.1,100.4),("Malaysia","Kelantan",5.6,102.2),("Malaysia","Pahang",3.8,102.9),
    # South Korea (provinces)
    ("South Korea","Seoul",37.6,127.0),("South Korea","Gyeonggi",37.4,127.2),("South Korea","Busan",35.2,129.1),
    ("South Korea","Gyeongsangnam",35.4,128.2),("South Korea","Gyeongsangbuk",36.4,128.9),("South Korea","Jeollanam",34.8,126.9),
    ("South Korea","Chungcheongnam",36.5,126.8),("South Korea","Gangwon",37.8,128.2),("South Korea","Jeju",33.4,126.5),
    # Uzbekistan (regions)
    ("Uzbekistan","Tashkent",41.3,69.2),("Uzbekistan","Samarkand",39.7,66.9),("Uzbekistan","Fergana",40.4,71.8),
    ("Uzbekistan","Bukhara",39.8,64.4),("Uzbekistan","Andijan",40.8,72.3),("Uzbekistan","Kashkadarya",38.9,65.8),
    ("Uzbekistan","Karakalpakstan",42.5,59.6),
    # Morocco (regions)
    ("Morocco","Casablanca-Settat",33.3,-7.6),("Morocco","Rabat-Sale-Kenitra",34.0,-6.5),("Morocco","Marrakesh-Safi",31.6,-8.0),
    ("Morocco","Fes-Meknes",34.0,-5.0),("Morocco","Tangier-Tetouan",35.4,-5.5),("Morocco","Souss-Massa",30.4,-9.0),
    ("Morocco","Oriental",34.0,-2.5),
    # Algeria (major)
    ("Algeria","Algiers",36.75,3.06),("Algeria","Oran",35.7,-0.6),("Algeria","Constantine",36.4,6.6),
    ("Algeria","Annaba",36.9,7.8),("Algeria","Setif",36.2,5.4),("Algeria","Batna",35.6,6.2),
    ("Algeria","Tamanrasset",22.8,5.5),("Algeria","Ouargla",31.9,5.3),
    # Sudan (states)
    ("Sudan","Khartoum",15.5,32.6),("Sudan","Gezira",14.4,33.4),("Sudan","Kassala",15.5,36.4),
    ("Sudan","Red Sea",19.6,37.2),("Sudan","North Darfur",14.5,25.0),("Sudan","South Kordofan",11.0,29.7),
    # Ethiopia (regions)
    ("Ethiopia","Oromia",8.0,39.0),("Ethiopia","Amhara",11.5,38.0),("Ethiopia","Tigray",13.5,39.0),
    ("Ethiopia","Addis Ababa",9.0,38.7),("Ethiopia","Somali",7.0,44.0),("Ethiopia","SNNPR",6.5,37.0),
    ("Ethiopia","Afar",11.8,41.0),
    # Kenya (major counties)
    ("Kenya","Nairobi",-1.3,36.8),("Kenya","Mombasa",-4.0,39.7),("Kenya","Kisumu",-0.1,34.75),
    ("Kenya","Nakuru",-0.3,36.1),("Kenya","Kiambu",-1.0,36.8),("Kenya","Machakos",-1.5,37.3),
    ("Kenya","Turkana",3.1,35.6),
    # Tanzania (regions)
    ("Tanzania","Dar es Salaam",-6.8,39.2),("Tanzania","Mwanza",-2.5,32.9),("Tanzania","Arusha",-3.4,36.7),
    ("Tanzania","Dodoma",-6.2,35.7),("Tanzania","Mbeya",-8.9,33.5),("Tanzania","Zanzibar",-6.2,39.3),
    # DR Congo (provinces)
    ("DR Congo","Kinshasa",-4.3,15.3),("DR Congo","Haut-Katanga",-11.7,27.5),("DR Congo","Nord-Kivu",-1.0,29.0),
    ("DR Congo","Sud-Kivu",-2.8,28.0),("DR Congo","Kasai-Central",-5.9,22.4),("DR Congo","Tshopo",0.5,25.2),
    ("DR Congo","Kongo Central",-5.5,13.9),
    # Myanmar (states/regions)
    ("Myanmar","Yangon",16.8,96.2),("Myanmar","Mandalay",21.5,96.0),("Myanmar","Shan",21.5,98.0),
    ("Myanmar","Ayeyarwady",17.0,95.2),("Myanmar","Sagaing",23.5,95.5),("Myanmar","Rakhine",19.5,93.8),
    # Colombia (departments)
    ("Colombia","Bogota",4.7,-74.1),("Colombia","Antioquia",6.5,-75.6),("Colombia","Valle del Cauca",3.8,-76.5),
    ("Colombia","Cundinamarca",5.0,-74.0),("Colombia","Atlantico",10.7,-74.9),("Colombia","Santander",7.0,-73.1),
    ("Colombia","Bolivar",9.0,-74.5),("Colombia","Narino",1.5,-77.9),
    # Peru (regions)
    ("Peru","Lima",-12.0,-77.0),("Peru","Arequipa",-16.4,-71.5),("Peru","Cusco",-13.5,-72.0),
    ("Peru","La Libertad",-8.1,-78.5),("Peru","Piura",-5.2,-80.6),("Peru","Puno",-15.0,-70.0),
    ("Peru","Loreto",-4.0,-74.5),
    # Chile (regions)
    ("Chile","Santiago Metropolitan",-33.5,-70.7),("Chile","Valparaiso",-33.0,-71.4),("Chile","Biobio",-37.5,-72.5),
    ("Chile","Araucania",-38.7,-72.6),("Chile","Antofagasta",-23.6,-69.5),("Chile","Los Lagos",-41.5,-73.0),
    ("Chile","Maule",-35.5,-71.5),
    # Venezuela (states)
    ("Venezuela","Capital District",10.5,-66.9),("Venezuela","Zulia",10.0,-72.0),("Venezuela","Miranda",10.2,-66.4),
    ("Venezuela","Carabobo",10.2,-68.0),("Venezuela","Lara",10.1,-69.8),("Venezuela","Bolivar",6.0,-63.0),
    ("Venezuela","Tachira",7.8,-72.2),
    # Netherlands / Sweden / Romania (a few)
    ("Netherlands","North Holland",52.5,4.8),("Netherlands","South Holland",52.0,4.5),("Netherlands","North Brabant",51.6,5.1),
    ("Netherlands","Gelderland",52.0,5.9),("Netherlands","Utrecht",52.1,5.2),
    ("Sweden","Stockholm",59.3,18.1),("Sweden","Vastra Gotaland",58.0,12.5),("Sweden","Skane",55.9,13.5),
    ("Romania","Bucharest",44.4,26.1),("Romania","Cluj",46.8,23.6),("Romania","Timis",45.8,21.2),("Romania","Iasi",47.2,27.6),
    # ================= Batch 3 (M98): more countries =================
    ("Afghanistan","Kabul",34.5,69.2),("Afghanistan","Herat",34.4,62.2),("Afghanistan","Kandahar",31.6,65.7),
    ("Afghanistan","Balkh",36.7,66.9),("Afghanistan","Nangarhar",34.2,70.6),
    ("Bangladesh","Dhaka",23.8,90.4),("Bangladesh","Chittagong",22.4,91.8),("Bangladesh","Khulna",22.8,89.5),
    ("Bangladesh","Rajshahi",24.4,88.6),("Bangladesh","Sylhet",24.9,91.9),
    ("Nepal","Bagmati",27.7,85.4),("Nepal","Gandaki",28.2,84.0),("Nepal","Lumbini",27.6,82.8),("Nepal","Koshi",26.9,87.3),
    ("Sri Lanka","Western",6.9,80.0),("Sri Lanka","Central",7.3,80.6),("Sri Lanka","Southern",6.2,80.8),("Sri Lanka","Northern",9.2,80.4),
    ("Syria","Damascus",33.5,36.3),("Syria","Aleppo",36.2,37.2),("Syria","Homs",34.7,37.5),("Syria","Latakia",35.5,35.9),("Syria","Deir ez-Zor",35.3,40.1),
    ("Yemen","Sanaa",15.4,44.2),("Yemen","Aden",12.8,45.0),("Yemen","Taiz",13.6,44.0),("Yemen","Hadramaut",15.9,49.4),
    ("Jordan","Amman",31.95,35.9),("Jordan","Irbid",32.55,35.85),("Jordan","Zarqa",32.07,36.09),("Jordan","Aqaba",29.5,35.0),
    ("Greece","Attica",38.0,23.7),("Greece","Central Macedonia",40.6,23.0),("Greece","Crete",35.2,24.9),("Greece","Thessaly",39.6,22.4),("Greece","Peloponnese",37.4,22.4),
    ("Portugal","Lisbon",38.8,-9.1),("Portugal","Porto",41.1,-8.5),("Portugal","Braga",41.5,-8.4),("Portugal","Faro",37.2,-8.0),("Portugal","Coimbra",40.2,-8.4),
    ("Belgium","Flanders",51.0,4.5),("Belgium","Wallonia",50.4,4.9),("Belgium","Brussels-Capital",50.85,4.35),
    ("Austria","Vienna",48.2,16.4),("Austria","Lower Austria",48.3,15.7),("Austria","Styria",47.2,15.0),("Austria","Tyrol",47.2,11.4),("Austria","Upper Austria",48.1,14.0),
    ("Switzerland","Zurich",47.4,8.6),("Switzerland","Bern",46.9,7.6),("Switzerland","Vaud",46.6,6.5),("Switzerland","Geneva",46.2,6.1),("Switzerland","Ticino",46.3,8.8),
    ("Czechia","Prague",50.1,14.4),("Czechia","South Moravian",49.1,16.6),("Czechia","Moravian-Silesian",49.8,18.2),("Czechia","Central Bohemian",50.0,14.6),
    ("Hungary","Budapest",47.5,19.0),("Hungary","Pest",47.5,19.3),("Hungary","Borsod-Abauj-Zemplen",48.2,20.7),("Hungary","Hajdu-Bihar",47.5,21.5),
    ("Bolivia","La Paz",-16.5,-68.2),("Bolivia","Santa Cruz",-17.8,-63.2),("Bolivia","Cochabamba",-17.4,-66.2),("Bolivia","Potosi",-19.6,-65.8),
    ("Ecuador","Pichincha",-0.2,-78.5),("Ecuador","Guayas",-2.2,-79.9),("Ecuador","Azuay",-2.9,-79.0),("Ecuador","Manabi",-1.0,-80.4),
    ("Angola","Luanda",-8.8,13.3),("Angola","Benguela",-12.6,13.4),("Angola","Huila",-14.9,15.0),("Angola","Huambo",-12.8,15.7),
    ("Mozambique","Maputo",-25.9,32.6),("Mozambique","Nampula",-15.1,39.3),("Mozambique","Zambezia",-16.6,37.0),("Mozambique","Sofala",-19.8,34.7),
    ("Ghana","Greater Accra",5.6,-0.2),("Ghana","Ashanti",6.7,-1.5),("Ghana","Northern",9.5,-0.9),("Ghana","Western",5.5,-2.3),
    ("Cameroon","Centre",4.0,11.7),("Cameroon","Littoral",4.1,9.9),("Cameroon","West",5.5,10.4),("Cameroon","Far North",10.6,14.3),
    ("Uganda","Central",0.3,32.6),("Uganda","Eastern",1.1,33.6),("Uganda","Western",0.4,30.3),("Uganda","Northern",2.8,32.3),
    ("Zimbabwe","Harare",-17.8,31.0),("Zimbabwe","Bulawayo",-20.2,28.6),("Zimbabwe","Manicaland",-18.9,32.4),
    ("Zambia","Lusaka",-15.4,28.3),("Zambia","Copperbelt",-12.8,28.2),("Zambia","Southern",-16.8,27.0),
    ("Cuba","Havana",23.1,-82.4),("Cuba","Santiago de Cuba",20.0,-75.8),("Cuba","Holguin",20.9,-76.3),("Cuba","Camaguey",21.4,-77.9),
    ("Guatemala","Guatemala",14.6,-90.5),("Guatemala","Quetzaltenango",14.8,-91.5),("Guatemala","Alta Verapaz",15.5,-90.3),
]


def main():
    feats = []
    seen = set()
    for country, name, lat, lon in ADMIN:
        key = (country, name)
        assert key not in seen, "dup: %s / %s" % (country, name)
        seen.add(key)
        assert -90 <= lat <= 90 and -180 <= lon <= 180, "bad coords: " + name
        feats.append({
            "type": "Feature",
            "properties": {"name": name, "country": country},
            "geometry": {"type": "Point", "coordinates": [round(lon, 2), round(lat, 2)]},
        })
    doc = {
        "type": "FeatureCollection",
        "_note": "First-level admin divisions (provinces/states) for major "
                 "countries. coordinates [lon, lat]. Generated by tools/gen_admin1.py.",
        "features": feats,
    }
    out = "assets/data/admin1.geojson"
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w", encoding="utf-8") as f:
        json.dump(doc, f, ensure_ascii=False, indent=0)
    from collections import Counter
    by = Counter(c for c, _, _, _ in ADMIN)
    print("wrote %s: %d divisions across %d countries" % (out, len(feats), len(by)))


if __name__ == "__main__":
    main()
