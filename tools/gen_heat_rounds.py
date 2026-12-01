"""Generate HEAT / HEATFS rounds for library/projectiles (heat_*.json).

Each warhead is drawn as the HALF profile above its axis (y >= 0), x along the
flight, from a handful of public figures: calibre, charge (liner) diameter,
liner cone angle and wall, charge length, stand-off. Real designs are secret;
these are reconstructions of the right size and layout, not blueprints.

Stand-ins: no octol / LX-14 / A-IX-1 in the material table yet, so every charge
is Composition B (density 1.72, 8.0 km/s), and every liner is copper.
Run:  python tools/gen_heat_rounds.py
"""
import json
import math
import os

OUT = os.path.join(os.path.dirname(__file__), '..', 'library', 'projectiles')


def r1(v):
    return round(v, 2)


def charge(x0, cd, angle, t, length, tc, cb, name, delay, liner='copper_ofhc', case='steel_rha',
           expl='explosive_comp_b'):
    """A shaped charge whose back face is at x0. Returns (parts, x of the liner base, outer radius)."""
    h = math.radians(angle / 2.0)
    rl = cd / 2.0
    xb = x0 + length
    xa = xb - rl / math.tan(h)
    assert xa > x0 + 5, (name, 'liner apex behind the charge')
    parts = [
        {"name": name + " liner (copper, %.0f deg, %.1f mm)" % (angle, t), "material": liner, "liner": True,
         "points_mm": [[r1(xa), 0], [r1(xb), r1(rl)], [r1(xb), r1(rl - t / math.cos(h))], [r1(xa + t / math.sin(h)), 0]]},
        {"name": name + " explosive", "material": expl,
         "points_mm": [[r1(x0), 0], [r1(xa), 0], [r1(xb), r1(rl)], [r1(x0), r1(rl)]],
         "detonation": {"delay_us": delay, "point_mm": [r1(x0), 0]}},
        {"name": name + " casing", "material": case,
         "points_mm": [[r1(x0 - cb), 0], [r1(x0), 0], [r1(x0), r1(rl)], [r1(xb), r1(rl)], [r1(xb), r1(rl + tc)],
                       [r1(x0 - cb), r1(rl + tc)]]},
    ]
    return parts, xb, rl + tc


def shell(x0, R0, x1, R1, tw, name, mat='aluminium_6061'):
    """A thin conical (or straight) shell from radius R0 at x0 to R1 at x1."""
    return {"name": name, "material": mat,
            "points_mm": [[r1(x0), r1(R0)], [r1(x1), r1(R1)], [r1(x1), r1(R1 - tw)], [r1(x0), r1(R0 - tw)]]}


def tip(x0, x1, r, name, mat='aluminium_6061'):
    return {"name": name, "material": mat, "points_mm": [[r1(x0), 0], [r1(x1), 0], [r1(x1), r1(r)], [r1(x0), r1(r)]]}


def single(cd, angle, t, length, tc, cb, standoff, tip_r, tw, nose_mat='aluminium_6061', case='steel_rha'):
    """One charge + a thin hollow nose cone of `standoff` ending in a small fuze tip.

    The nose must stay thin and hollow: a 2 mm cap with a solid 10 mm tip crushed into
    a plug on the axis that ate most of the jet (PG-7V: ~160 mm instead of ~300)."""
    parts, xb, R = charge(0.0, cd, angle, t, length, tc, cb, "Main charge", 0, case=case)
    xt = xb + standoff - 4.0
    parts.append(shell(xb, R, xt, tip_r + tw, tw, "Nose cap", nose_mat))
    parts.append(tip(xt, xt + 4.0, tip_r + tw, "Nose tip / fuze", nose_mat))
    return parts


def tandem(main, pre, gap, pre_standoff, delay, tw, nose_mat='aluminium_6061'):
    """Main charge, then a precursor charge `gap` mm ahead of the main liner, then its nose."""
    parts, xb, R = charge(0.0, *main, "Main charge", delay)
    x0p = xb + gap
    pparts, xbp, Rp = charge(x0p, *pre, "Precursor charge", 0)
    parts += pparts
    parts.append(shell(xb, R, x0p - pre[5], Rp, tw, "Body between the charges", nose_mat))
    xt = xbp + pre_standoff - 4.0
    parts.append(shell(xbp, Rp, xt, 4.0 + tw, tw, "Nose cap", nose_mat))
    parts.append(tip(xt, xt + 4.0, 4.0 + tw, "Nose tip / fuze", nose_mat))
    return parts


def spike(cd, angle, t, length, tc, cb, cone_len, tube_r, tube_len, wall):
    """Tank HEAT-FS shell: thick steel body, short steel ogive, long steel stand-off spike."""
    parts, xb, R = charge(0.0, cd, angle, t, length, tc, cb, "Main charge", 0)
    xc = xb + cone_len
    parts.append(shell(xb, R, xc, tube_r, wall, "Ogive (steel)", 'steel_rha'))
    # The spike is a hollow tube closed by a thin fuze cap (a solid plug would eat the jet).
    parts.append(shell(xc, tube_r, xc + tube_len - 3.0, tube_r, wall, "Stand-off spike (steel tube)", 'steel_rha'))
    parts.append(tip(xc + tube_len - 3.0, xc + tube_len, tube_r, "Spike tip / fuze", 'steel_rha'))
    return parts


ROUNDS = [
    ("heat_pg7v", "PG-7V (RPG-7, USSR 1961)", 250, (260, 330), single(70, 50, 2.0, 95, 2.5, 3, 120, 4, 1.0),
     "The classic RPG-7 rocket grenade: 85 mm warhead, about 70 mm copper-lined charge with a long hollow nose for "
     "stand-off and a piezo fuze in the tip. Usually quoted at 260-330 mm of armour steel. Flies at ~120 m/s off "
     "the launcher, up to ~300 m/s once the rocket burns. Reconstruction: liner angle and wall, charge length and "
     "explosive (A-IX-1, modelled as Composition B) are estimates."),
    ("heat_pg7vl", "PG-7VL 'Luch' (RPG-7, USSR 1977)", 250, (500, 600), single(85, 50, 2.5, 110, 2.5, 3, 160, 4, 1.0),
     "93 mm RPG-7 grenade with a better liner and longer stand-off; usually quoted at 500-600 mm of armour steel. "
     "Reconstruction of the right size; details are estimates (explosive modelled as Composition B)."),
    ("heat_pg7vr", "PG-7VR 'Resume' tandem (RPG-7, USSR 1988)", 200, (600, 750),
     tandem((98, 50, 2.5, 120, 2.5, 3), (60, 50, 2.0, 70, 2.0, 2), 120, 60, 150, 1.0),
     "105 mm TANDEM grenade made to beat reactive armour: a small precursor charge in the nose sets off (or "
     "clears) the reactive armour, and the main charge fires 150 us later. Quoted at 600-750 mm of armour steel "
     "behind reactive armour. Reconstruction: charge sizes and the delay are estimates (Composition B stand-in)."),
    ("heat_at4", "AT4 HEAT (84 mm, Sweden)", 285, (400, 500), single(80, 45, 2.5, 125, 2.5, 3, 110, 4, 1.0),
     "Single-shot 84 mm launcher (US M136): an octol-filled shaped charge, ~285 m/s. Usually quoted at 400-500 mm "
     "of armour steel. Reconstruction (octol modelled as Composition B, which is a little weaker)."),
    ("heat_javelin", "FGM-148 Javelin tandem (127 mm, USA)", 150, (600, 800),
     tandem((116, 45, 3.0, 175, 3.0, 4), (50, 45, 2.0, 75, 2.0, 2), 140, 60, 200, 1.0),
     "Fire-and-forget missile, 127 mm TANDEM warhead: a small precursor for reactive armour, then the main "
     "LX-14 (HMX) charge with a copper liner. Usually attacks the roof (top attack); here it hits whatever you aim "
     "it at. Often quoted at 600-800 mm of armour steel after reactive armour. Flight ~150 m/s. Reconstruction: "
     "sizes, delay (200 us) and the explosive (LX-14 is stronger than the Composition B used here) are estimates."),
    ("heat_m830", "M830 HEAT-MP-T (120 mm HEATFS, USA)", 1140, (450, 600),
     spike(100, 45, 3.0, 160, 6.0, 10, 70, 20, 200, 4.0),
     "US 120 mm tank HEAT round (Abrams), 1140 m/s, fin-stabilised: a thick steel body around a ~100 mm "
     "copper-lined charge and a long stand-off spike with the fuze in its tip. Usually quoted at 450-600 mm of "
     "armour steel. Fins are not modelled. Reconstruction (octol modelled as Composition B)."),
    ("heat_3bk18m", "3BK18M HEATFS (125 mm, USSR)", 905, (450, 550),
     spike(105, 50, 3.0, 170, 7.0, 10, 70, 18, 140, 4.0),
     "Soviet 125 mm tank HEAT round (T-72/T-80/T-90), 905 m/s, fin-stabilised, with a steel stand-off spike. "
     "Usually quoted at 450-550 mm of armour steel. Fins are not modelled. Reconstruction (explosive modelled as "
     "Composition B)."),
]


# Programmed jet (see Part::jetTip in the solver): tip speed of the main / precursor
# jet in m/s. Typical copper jets: ~7.5 km/s for older rocket-grenade charges, ~8.5-9
# km/s for modern precision liners. 35% of the liner is the jet, the rest the slug.
#
# CALIBRATION: the tail speed is set so the classic stretching-jet (virtual origin)
# penetration law gives the round's published depth P (middle of its range):
#     P = S [ (v_tip / v_tail)^(1/g) - 1 ],   g = sqrt(rho_steel / rho_copper) = 0.94,
# S = distance from the liner apex (the virtual origin) to the target when the fuze
# fires (nose touching it)  ->  v_tail = v_tip / (1 + P/S)^g.
# Precursor charges have no published depth: tail = 45% of the tip speed.
GAMMA = math.sqrt(7850.0 / 8930.0)
JET = {
    "heat_pg7v": (7500, None), "heat_pg7vl": (8300, None), "heat_pg7vr": (8500, 7500),
    "heat_at4": (8500, None), "heat_javelin": (9000, 7500), "heat_m830": (8500, None),
    "heat_3bk18m": (8000, None),
}


def add_jets(key, parts, pen):
    main_tip, pre_tip = JET[key]
    nose = max(pt[0] for p in parts for pt in p["points_mm"])
    for p in parts:
        if not p.get("liner"):
            continue
        q = p["points_mm"]
        area = 0.5 * abs(sum(q[i][0] * q[(i + 1) % len(q)][1] - q[(i + 1) % len(q)][0] * q[i][1] for i in range(len(q))))
        if p["name"].startswith("Precursor"):
            tip, tail, frac = pre_tip, 0.45 * pre_tip, 0.35
        else:
            apex = min(pt[0] for pt in q)
            S = nose - apex
            P = 0.5 * (pen[0] + pen[1])
            tip = main_tip
            tail = max(tip / (1.0 + P / S) ** GAMMA, 2000.0)
            # JET SHARE (openly a correction for particle size): a real jet stretches
            # far thinner than a particle and its length drills the depth; here it
            # cannot get thinner than one particle, so depth is set by the copper in
            # the jet. Measured in a 2D slice (PG-7V, 1 mm spacing, liner half-profile
            # 160 mm^2): share 0.35 -> 130 mm, 0.82 -> 200 mm, i.e. ~78 + 149 x share,
            # scaled here by liner area. The share is chosen for the published depth,
            # at most 1 (the whole liner): rounds that need more fall short (README).
            P_ref = P * 160.4 / area
            frac = min(max((P_ref - 78.0) / 149.0, 0.2), 1.0)
        p["jet"] = {"tip_mps": tip, "tail_mps": round(tail), "mass_fraction": round(frac, 3), "radius_mm": 1.0}


def main():
    for key, name, speed, pen, parts, desc in ROUNDS:
        add_jets(key, parts, pen)
        item = {"name": name, "category": "projectile",
                "description": desc + " Penetration figures are public estimates and vary between sources.",
                "material": "copper_ofhc", "shape": {"type": "assembly", "parts": parts},
                "speed_mps": speed, "estimate_range_mm": list(pen)}
        path = os.path.join(OUT, key + '.json')
        with open(path, 'w', encoding='utf-8', newline='\n') as f:
            json.dump(item, f, indent=1)
            f.write('\n')
        print('wrote', os.path.relpath(path))


if __name__ == '__main__':
    main()
