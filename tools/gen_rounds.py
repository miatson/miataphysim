# Generates the WW2 / Cold War / extra modern tank rounds as library projectile items.
# Usage: python tools/gen_rounds.py library/projectiles
#
# A full-calibre shell or an APDS core is modelled as one solid rod with a conical nose
# whose MASS and DIAMETER match the published figures (length follows from them). Not
# modelled: ballistic and piercing caps, explosive filler and fuze cavity, sabots,
# driving bands, fins. "estimate_range_mm" = published penetration into armour steel,
# flat plate, close range (muzzle speed) - used by the instant estimate for rounds
# where Odermatt's long-rod equation does not apply. Long tungsten / DU rods carry no
# figure: the app computes theirs. Figures are rounded public numbers (Wikipedia,
# Jentz, Zaloga, Russian tables); sources disagree, so they are ranges.
import json, math, sys

out = sys.argv[1]
RHO = {"tool_steel_hrc53": 7850.0, "tungsten_wha": 17600.0, "uranium_du": 18600.0}
SHOT = " Modelled as solid hardened steel of the same mass and calibre: the ballistic cap, explosive filler and fuze are not modelled."
CORE = " Only the core is fired (the light sabot / carrier falls away or strips off on impact); core size APPROXIMATE."


def rnd(fname, name, mat, d, speed, desc, mass=None, length=None, nose=0.0, est=None):
    if length is None:  # from the mass: cylinder of equal volume, plus 2/3 of the cone (it holds 1/3)
        lc = mass / RHO[mat] / (math.pi * (d / 2000.0) ** 2) * 1000.0
        length = lc + 2.0 * nose / 3.0
    item = {"name": name, "category": "projectile", "description": desc, "material": mat,
            "shape": {"type": "rod", "length_mm": round(length, 1), "diameter_mm": d}, "speed_mps": speed}
    if nose:
        item["shape"]["nose_length_mm"] = nose
    if est:
        item["estimate_range_mm"] = est
    json.dump(item, open(out + "/" + fname, "w", encoding="utf-8"), indent=2, ensure_ascii=False)
    print("%-28s L %5.0f mm  D %3.0f mm  L/D %4.1f" % (fname, length, d, length / d))


S = "tool_steel_hrc53"
# ---- Second World War: full-calibre armour-piercing shot -------------------------------
rnd("ww2_88mm_pzgr39.json", "8.8 cm Pzgr. 39 APCBC-HE (Germany, 88 mm KwK 36)", S, 88, 773,
    "Tiger I's armour-piercing shell: 10.2 kg, 773 m/s." + SHOT, mass=10.2, nose=80, est=[140, 165])
rnd("ww2_88mm_pzgr39_43.json", "8.8 cm Pzgr. 39/43 APCBC-HE (Germany, 88 mm KwK 43)", S, 88, 1000,
    "Tiger II's long 88 mm L/71: the same 10.2 kg shell at 1000 m/s." + SHOT, mass=10.2, nose=80, est=[215, 250])
rnd("ww2_75mm_pzgr39_42.json", "7.5 cm Pzgr. 39/42 APCBC-HE (Germany, 75 mm KwK 42)", S, 75, 935,
    "Panther's long 75 mm L/70: 6.8 kg at 935 m/s." + SHOT, mass=6.8, nose=68, est=[160, 190])
rnd("ww2_76mm_m62.json", "76 mm M62 APC (USA, 76 mm M1)", S, 76.2, 792,
    "The 76 mm Sherman's armour-piercing shell: 7.0 kg at 792 m/s." + SHOT, mass=7.0, nose=70, est=[105, 125])
rnd("ww2_85mm_br365.json", "85 mm BR-365 APBC-HE (USSR, ZiS-S-53 / D-5T)", S, 85, 792,
    "T-34-85 and IS-1 shell: 9.2 kg at 792 m/s." + SHOT, mass=9.2, nose=70, est=[115, 140])
rnd("ww2_76mm_br350a.json", "76 mm BR-350A APHE (USSR, F-34 / ZiS-5)", S, 76.2, 662,
    "KV-1 and T-34-76 shell: 6.3 kg at 662 m/s." + SHOT, mass=6.3, nose=70, est=[75, 95])
rnd("ww2_122mm_br471.json", "122 mm BR-471 APHE (USSR, D-25T)", S, 122, 781,
    "IS-2 and IS-3 shell: 25 kg at 781 m/s - so heavy that even when it did not get through, it cracked "
    "plates and knocked off tank parts." + SHOT, mass=25.0, nose=110, est=[145, 175])
rnd("ww2_130mm_br482.json", "130 mm BR-482B APCBC (USSR, S-70)", S, 130, 900,
    "IS-7 prototype's naval-derived gun: 33.4 kg at 900 m/s (prototype data, figures uncertain)." + SHOT,
    mass=33.4, nose=110, est=[200, 250])

rnd("ww2_75mm_pzgr39_kwk40.json", "7.5 cm Pzgr. 39 APCBC-HE (Germany, 75 mm KwK 40)", S, 75, 790,
    "Panzer IV's long 75 mm L/48: 6.8 kg at 790 m/s." + SHOT, mass=6.8, nose=68, est=[125, 145])
rnd("ww2_75mm_m61.json", "75 mm M61 APCBC-HE (USA, 75 mm M3)", S, 75, 619,
    "The 75 mm Sherman's armour-piercing shell: 6.8 kg at 619 m/s." + SHOT, mass=6.8, nose=68, est=[85, 100])
rnd("ww2_17pdr_apcbc.json", "17-pdr APCBC (UK, 76.2 mm)", S, 76.2, 884,
    "Sherman Firefly's 17-pounder: 7.7 kg at 884 m/s - the best Allied tank gun of 1944 against armour." + SHOT,
    mass=7.7, nose=70, est=[160, 185])
rnd("ww2_152mm_br540.json", "152 mm BR-540 AP (USSR, M-10T howitzer)", S, 152, 432,
    "KV-2's howitzer firing its 51 kg armour-piercing shell at only 432 m/s." + SHOT, mass=51.0, nose=130, est=[80, 100])

# ---- Cold War ---------------------------------------------------------------------------
W = "tungsten_wha"
rnd("cw_20pdr_apds.json", "20-pdr APDS (UK, 84 mm)", W, 40, 1465,
    "Centurion Mk 3's discarding-sabot round: a tungsten-carbide core (tungsten alloy stands in) at 1465 m/s." + CORE,
    mass=2.4, nose=20, est=[260, 330])
rnd("cw_100mm_3bm8.json", "3BM8 APDS (USSR, 100 mm D-10T)", W, 38, 1415,
    "T-55's discarding-sabot round: a tungsten-carbide core (tungsten alloy stands in) at 1415 m/s." + CORE,
    mass=2.0, nose=20, est=[280, 320])
rnd("cw_115mm_3bm6.json", "3BM6 APFSDS (USSR, 115 mm U-5TS)", S, 40, 1615,
    "T-62's smoothbore gun - the first tank gun to fire fin-stabilised darts in service. All-steel dart, 1615 m/s; "
    "fins not modelled, dart size APPROXIMATE.", length=420, nose=40, est=[270, 310])
rnd("cw_105mm_dm23.json", "DM23 APFSDS (W. Germany, 105 mm L7)", W, 29, 1455,
    "Leopard 1's tungsten dart, ~1455 m/s. Rod size APPROXIMATE; fins and sabot not modelled.", length=350, nose=30)
rnd("cw_105mm_m833.json", "M833 APFSDS (USA, 105 mm M68)", "uranium_du", 24, 1494,
    "Depleted-uranium dart for the M60 and early M1, ~1494 m/s. Rod size APPROXIMATE; fins and sabot not modelled.",
    length=390, nose=30)
rnd("cw_120mm_l15a4.json", "L15A4 APDS (UK, 120 mm L11)", W, 48, 1370,
    "Chieftain's discarding-sabot round: tungsten core at 1370 m/s." + CORE, mass=4.0, nose=25, est=[330, 380])
rnd("cw_125mm_3bm15.json", "3BM15 APFSDS (USSR, 125 mm 2A46)", S, 44, 1785,
    "T-72A's dart: a steel body carrying a short tungsten-carbide slug, 1785 m/s. Modelled as all steel of the same "
    "mass (3.9 kg); fins not modelled, size APPROXIMATE.", mass=3.9, nose=40, est=[400, 460])

rnd("cw_105mm_l52_apds.json", "L52 APDS (UK, 105 mm L7; US M392, German DM13 similar)", W, 40, 1478,
    "The 105 mm L7's discarding-sabot round of the 1960s: tungsten core at ~1478 m/s." + CORE, mass=3.2, nose=20,
    est=[300, 350])
rnd("cw_90mm_m318.json", "90 mm M318 APC (USA, 90 mm M41)", S, 90, 853,
    "M48 Patton's full-calibre armour-piercing shell: 10.9 kg at 853 m/s." + SHOT, mass=10.9, nose=80, est=[170, 200])

# ---- Extra modern rounds ----------------------------------------------------------------
rnd("apfsds_3bm42.json", "APFSDS 3BM42 Mango (USSR, 125 mm)", W, 28, 1700,
    "T-80U-era round (1986): two tungsten slugs in a steel jacket, ~1700 m/s. Modelled as one tungsten rod; size "
    "APPROXIMATE; fins and sabot not modelled.", length=450, nose=40)
rnd("apfsds_l27a1.json", "APFSDS L27A1 CHARM 3 (UK, 120 mm rifled)", "uranium_du", 26, 1650,
    "Challenger 2's depleted-uranium dart for its rifled gun, ~1650 m/s. Rod size APPROXIMATE (not public); "
    "fins and sabot not modelled.", length=600, nose=40)
# ---- Late Cold War / modern darts (rod sizes APPROXIMATE: public figures vary) ----------
DART = " Rod size APPROXIMATE; fins and sabot not modelled."
rnd("apfsds_3bm32.json", "APFSDS 3BM32 Vant (USSR, 125 mm)", "uranium_du", 25, 1700,
    "The first Soviet depleted-uranium dart (1985), a one-piece DU rod for the T-72B, T-80BV and T-64BV, ~1700 m/s." + DART,
    length=380, nose=35)
rnd("apfsds_dm33.json", "APFSDS DM33 (W. Germany, 120 mm L44)", W, 26, 1650,
    "Leopard 2's tungsten dart of the late 1980s, ~1650 m/s from the L44." + DART, length=520, nose=40)
rnd("apfsds_m829a1.json", "APFSDS M829A1 'Silver Bullet' (USA, 120 mm)", "uranium_du", 27, 1575,
    "The depleted-uranium dart that made its name in the 1991 Gulf War, ~1575 m/s." + DART, length=600, nose=40)
rnd("apfsds_l26.json", "APFSDS L26 CHARM 1 (UK, 120 mm rifled)", "uranium_du", 26, 1534,
    "Challenger 1's depleted-uranium dart for the rifled L11 gun, used in the 1991 Gulf War, ~1534 m/s." + DART,
    length=470, nose=35)
rnd("apfsds_ofl120f1.json", "APFSDS OFL 120 F1 (France, 120 mm)", W, 25, 1750,
    "Leclerc's tungsten dart (France chose tungsten over DU), ~1750 m/s." + DART, length=570, nose=40)
rnd("apfsds_m338.json", "APFSDS M338 (Israel, 120 mm)", W, 25, 1705,
    "Israeli tungsten dart for the Merkava Mk 4's MG253 gun, ~1705 m/s; little is public." + DART, length=570, nose=40)
