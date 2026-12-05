# Generates the one-piece dart rounds (APFSDS rods) as library projectile items.
# Usage: python tools/gen_rounds.py library/projectiles
#
# Full-calibre shells (APHE/APCBC with caps, filler and fuze) and APDS / slug darts are
# built part by part in tools/gen_shells.py instead. A rod here is one solid rod with a
# conical nose; fins and sabots are not modelled. "estimate_range_mm" = published penetration into armour steel,
# flat plate, close range (muzzle speed) - used by the instant estimate for rounds
# where Odermatt's long-rod equation does not apply. Long tungsten / DU rods carry no
# figure: the app computes theirs. Figures are rounded public numbers (Wikipedia,
# Jentz, Zaloga, Russian tables); sources disagree, so they are ranges.
import json, math, sys

out = sys.argv[1]
RHO = {"tool_steel_hrc53": 7850.0, "tungsten_wha": 17600.0, "uranium_du": 18600.0}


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
# ---- Cold War ---------------------------------------------------------------------------
W = "tungsten_wha"
rnd("cw_115mm_3bm6.json", "3BM6 APFSDS (USSR, 115 mm U-5TS)", S, 40, 1615,
    "T-62's smoothbore gun - the first tank gun to fire fin-stabilised darts in service. All-steel dart, 1615 m/s; "
    "fins not modelled, dart size APPROXIMATE.", length=420, nose=40, est=[270, 310])
rnd("cw_105mm_dm23.json", "DM23 APFSDS (W. Germany, 105 mm L7)", W, 29, 1455,
    "Leopard 1's tungsten dart, ~1455 m/s. Rod size APPROXIMATE; fins and sabot not modelled.", length=350, nose=30)
rnd("cw_105mm_m833.json", "M833 APFSDS (USA, 105 mm M68)", "uranium_du", 24, 1494,
    "Depleted-uranium dart for the M60 and early M1, ~1494 m/s. Rod size APPROXIMATE; fins and sabot not modelled.",
    length=390, nose=30)
# ---- Extra modern rounds ----------------------------------------------------------------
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
