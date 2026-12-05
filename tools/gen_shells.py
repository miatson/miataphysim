# Builds tank shells PART BY PART as library projectile assemblies (half profile above the
# axis; the app spins it round the axis, or mirrors it in a 2D slice).
# Usage: python tools/gen_shells.py library/projectiles
#
# Full-calibre shells (APHE / APBC / APC / APCBC):
#   body        hardened steel, ogive nose (pointed, or blunt with a flat for Soviet APBC);
#               explosive cavity in the rear half, base-fuze hole in the base
#   piercing cap (APC, APCBC) hard steel cap over the nose, thickest at the tip - it takes the
#               first shock so the nose does not shatter on hard plate
#   ballistic cap (..BC)  thin hollow steel windshield, for flight only; crumples on impact
#   filler      explosive (stand-ins: TNT for TNT / Explosive D, Comp B for phlegmatised
#               PETN / RDX fillers such as German Np.10 and Soviet A-IX-2)
#   fuze        base fuze (steel; its works are not modelled) with a DELAY: it starts on
#               first contact and fires the filler afterwards, so a shell that gets through
#               bursts behind the plate. The filler can also go off early if the impact
#               crushes it hard enough (the explosive's shock threshold).
#   band        copper driving band
# Sub-calibre: APDS = the flying sub-projectile (tungsten core in a light-alloy sheath with
# an alloy windshield); the sabot is gone by then. Darts with a slug: steel body + slug.
#
# The CYLINDER LENGTH is solved so the total mass matches the published weight; nose shape,
# cap, cavity and fuze proportions are typical of the type (APPROXIMATE - exact drawings are
# rarely public). Fuze delays: real ones are ASSUMED ~1.2 ms (published values are scarce); the model uses a
# SHORTENED 0.4 ms so the burst falls inside the simulated scene and run (user request, session 35c).
import json, math, sys

out = sys.argv[1]
RHO = {"tool_steel_hrc53": 7850.0, "steel_rha": 7850.0, "copper_ofhc": 8960.0, "explosive_tnt": 1630.0,
       "explosive_comp_b": 1717.0, "tungsten_wha": 17600.0, "aluminium_6061": 2703.0}
HARD, SOFT = "tool_steel_hrc53", "steel_rha"


def area_cy(poly):
    """Area and centroid height of a polygon (mm)."""
    a = cy = 0.0
    for i in range(len(poly)):
        (x1, y1), (x2, y2) = poly[i - 1], poly[i]
        c = x1 * y2 - x2 * y1
        a += c
        cy += (y1 + y2) * c
    a *= 0.5
    return abs(a), (cy / (6 * a) if a else 0.0)


def mass_g(part):
    a, cy = area_cy(part["points_mm"])
    return 2 * math.pi * cy * a * 1e-9 * RHO[part["material"]] * 1000.0  # Pappus: revolved volume


def ogive(R, Ln, x0, n=12, r_flat=0.0):
    """Tangent ogive from the shoulder (x0, R) towards the tip; stops at radius r_flat (blunt nose)."""
    rho = (R * R + Ln * Ln) / (2 * R)
    pts = []
    for k in range(1, n + 1):
        u = Ln * k / n
        y = math.sqrt(max(rho * rho - u * u, 0.0)) - (rho - R)
        if y <= r_flat:  # find the exact x where y = r_flat
            u = math.sqrt(rho * rho - (r_flat + rho - R) ** 2)
            pts.append((x0 + u, r_flat))
            break
        pts.append((x0 + u, y))
    return pts


def r2(pts):
    return [[round(x, 2), round(y, 2)] for x, y in pts]


def build(D, L_cyl, sp):
    """All parts for a cylinder length L_cyl (mm). Base at x = 0, nose towards +x."""
    R = D / 2.0
    parts = []
    lf = min(max(0.55 * D, 30.0), 75.0) if sp.get("fuze") else 0.0  # fuze length
    rf = min(0.33 * R, 20.0) if sp.get("fuze") else 0.0
    blunt = sp.get("blunt", False)
    Ln = (1.0 if sp.get("apcap") else 1.35) * D  # body nose length (blunter under a piercing cap)
    nose = ogive(R, Ln, L_cyl, r_flat=0.38 * R if blunt else 0.0)
    xt, yt = nose[-1]
    body = [(0.0, rf), (0.0, R), (L_cyl, R)] + nose
    if yt > 0:
        body.append((xt, 0.0))
    fill = sp.get("filler_g", 0.0)
    if fill:
        V = fill / (RHO[sp["filler"]] / 1000.0) * 1000.0  # mm^3
        rc = min(max(math.sqrt(V / (math.pi * 1.1 * D)), 0.18 * R), 0.5 * R)
        Lc = V / (math.pi * rc * rc)
        c0 = lf + 0.18 * D
        cf = c0 + Lc
        body += [(cf, 0.0), (cf, rc), (c0, rc), (c0, 0.0)]
        parts.append({"name": "Explosive filler %.0f g (%s)" % (fill, sp["filler_label"]), "material": sp["filler"],
                      "points_mm": r2([(c0, 0.0), (cf, 0.0), (cf, rc), (c0, rc)]),
                      "detonation": {"delay_us": sp.get("delay_us", 400), "point_mm": [round(c0, 2), 0.0]}})
    if lf:
        body += [(lf, 0.0), (lf, rf)]
    else:
        body = [(0.0, 0.0)] + body[1:]
    parts.insert(0, {"name": "Body (hardened steel)", "material": HARD, "points_mm": r2(body)})
    if lf:
        parts.append({"name": "Base fuze (%s; works not modelled)" % sp["fuze"], "material": SOFT,
                      "points_mm": r2([(0.0, 0.0), (lf, 0.0), (lf, rf), (0.0, rf)])})
    # Driving band (copper), sitting on the body a little ahead of the base.
    bx = 0.12 * D
    parts.append({"name": "Driving band (copper)", "material": "copper_ofhc",
                  "points_mm": r2([(bx, R), (bx + 0.22 * D, R), (bx + 0.22 * D, R + 1.5), (bx, R + 1.5)])})
    front = nose  # outer contour the windshield sits on
    if sp.get("apcap"):
        # Piercing cap: from a skirt on the ogive (60% of the nose back from the tip) to a thick blunt front.
        tc = 0.22 * D
        inner = [(x, y) for (x, y) in [(L_cyl, R)] + nose if x >= xt - 0.6 * Ln]
        xs = inner[0][0]
        outer = [(x, y + tc * (x - xs) / (xt - xs)) for (x, y) in inner]
        cap = inner + [(xt + 0.55 * tc, 0.0), (xt + 0.55 * tc, 0.5 * tc)] + outer[::-1][:-1]
        parts.append({"name": "Armour-piercing cap (hard steel)", "material": HARD, "points_mm": r2(cap)})
        front = outer + [(xt + 0.55 * tc, 0.5 * tc)]
    if sp.get("bcap"):
        # Ballistic cap: a thin hollow cone. On a capped nose it sits where the cap is 0.75 R high;
        # on a blunt Soviet nose it sits on the rim of the flat.
        tw = max(3.0, 0.04 * D)
        if blunt and not sp.get("apcap"):
            ra, xa = 0.38 * R, xt
        else:
            ra = 0.75 * R
            xa = next(x for (x, y) in reversed(front) if y >= ra)
        Lw = sp.get("windshield", 1.0) * D
        tip = xa + Lw
        solid = tw / math.sin(math.atan2(ra, Lw))
        wind = [(xa, ra), (tip, 0.0), (tip - solid, 0.0), (xa, max(ra - tw, 0.5))]
        parts.append({"name": "Ballistic cap (thin steel windshield)", "material": SOFT, "points_mm": r2(wind)})
    return parts


def shell(fname, name, D, mass_kg, speed, est, desc, **sp):
    lo, hi = 0.3 * D, 6.0 * D
    for _ in range(60):  # bisection on the cylinder length for the published mass
        mid = 0.5 * (lo + hi)
        m = sum(mass_g(p) for p in build(D, mid, sp)) / 1000.0
        lo, hi = (mid, hi) if m < mass_kg else (lo, mid)
    parts = build(D, mid, sp)
    m = sum(mass_g(p) for p in parts) / 1000.0
    xs = [q[0] for p in parts for q in p["points_mm"]]
    item = {"name": name, "category": "projectile", "description": desc, "material": HARD,
            "shape": {"type": "assembly", "parts": parts}, "speed_mps": speed, "estimate_range_mm": est}
    json.dump(item, open(out + "/" + fname, "w", encoding="utf-8"), indent=2, ensure_ascii=False)
    print("%-28s %6.2f kg (target %5.2f)  length %4.0f mm (%.1f cal)  %s" %
          (fname, m, mass_kg, max(xs) - min(xs), (max(xs) - min(xs)) / D,
           ", ".join("%s %.0f g" % (p["name"].split(" (")[0], mass_g(p)) for p in parts)))


PARTS = (" Built from its parts with typical proportions for the type (exact drawings are rarely public), the "
         "cylinder length set so the total matches the published weight.")
FUZE = (" Base fuze: the real delay is ~1.2 ms (ASSUMED); here it is SHORTENED to 0.4 ms so the filler bursts inside "
        "the simulated scene - about 0.3 m after impact instead of ~1 m.")
CAPBC = " The piercing cap meets the plate first so the hard nose does not shatter; the thin ballistic cap is only for flight."
TNT = dict(filler="explosive_tnt", filler_label="TNT")
PETN = dict(filler="explosive_comp_b", filler_label="phlegmatised PETN; Comp B stands in")
AIX = dict(filler="explosive_comp_b", filler_label="A-IX-2; Comp B stands in")
EXD = dict(filler="explosive_tnt", filler_label="Explosive D; TNT stands in")

# ---- Germany: APCBC-HE (piercing cap + ballistic cap + small filler) -----------------------
for fname, name, speed, est, gun in [
        ("ww2_88mm_pzgr39.json", "8.8 cm Pzgr. 39 APCBC-HE (Germany, 88 mm KwK 36)", 773, [140, 165], "Tiger I's 88 mm L/56"),
        ("ww2_88mm_pzgr39_43.json", "8.8 cm Pzgr. 39/43 APCBC-HE (Germany, 88 mm KwK 43)", 1000, [215, 250], "Tiger II's 88 mm L/71")]:
    shell(fname, name, 88, 10.2, speed, est, gun + ": 10.2 kg at %d m/s, ~60 g filler." % speed + CAPBC + FUZE + PARTS,
          apcap=True, bcap=True, filler_g=60, fuze="Bd.Z. 5127", windshield=0.9, **PETN)
for fname, name, speed, est, gun in [
        ("ww2_75mm_pzgr39_42.json", "7.5 cm Pzgr. 39/42 APCBC-HE (Germany, 75 mm KwK 42)", 935, [160, 190], "Panther's 75 mm L/70"),
        ("ww2_75mm_pzgr39_kwk40.json", "7.5 cm Pzgr. 39 APCBC-HE (Germany, 75 mm KwK 40)", 790, [125, 145], "Panzer IV's 75 mm L/48")]:
    shell(fname, name, 75, 6.8, speed, est, gun + ": 6.8 kg at %d m/s, ~18 g filler." % speed + CAPBC + FUZE + PARTS,
          apcap=True, bcap=True, filler_g=18, fuze="Bd.Z. 5103", windshield=0.9, **PETN)

# ---- USA / UK: APC / APCBC ------------------------------------------------------------------
shell("ww2_75mm_m61.json", "75 mm M61 APCBC-HE (USA, 75 mm M3)", 75, 6.79, 619, [85, 100],
      "The 75 mm Sherman's shell: 6.79 kg at 619 m/s, ~66 g Explosive D." + CAPBC + FUZE + PARTS,
      apcap=True, bcap=True, filler_g=66, fuze="BD M66A1", **EXD)
shell("ww2_76mm_m62.json", "76 mm M62 APCBC-HE (USA, 76 mm M1)", 76.2, 7.0, 792, [105, 125],
      "The 76 mm Sherman's shell: 7.0 kg at 792 m/s, ~64 g Explosive D." + CAPBC + FUZE + PARTS,
      apcap=True, bcap=True, filler_g=64, fuze="BD M66A1", **EXD)
shell("ww2_17pdr_apcbc.json", "17-pdr APCBC (UK, 76.2 mm)", 76.2, 7.7, 884, [160, 185],
      "Sherman Firefly's 17-pounder: 7.7 kg solid shot (no filler) at 884 m/s." + CAPBC +
      " The base tracer is not modelled." + PARTS, apcap=True, bcap=True)
shell("cw_90mm_m318.json", "90 mm M318 APC-T (USA, 90 mm M41)", 90, 10.9, 853, [170, 200],
      "M48 Patton's shell: 10.9 kg solid shot with piercing cap and windshield, 853 m/s." + CAPBC +
      " The base tracer is not modelled." + PARTS, apcap=True, bcap=True)

# ---- USSR: APHE (pointed, no caps) and APBC-HE (blunt nose + ballistic cap) -----------------
shell("ww2_76mm_br350a.json", "76 mm BR-350A APHE (USSR, F-34 / ZiS-5)", 76.2, 6.3, 662, [75, 95],
      "KV-1 and T-34/76 shell: 6.3 kg at 662 m/s, pointed head, ~155 g TNT - a big charge for an AP shell. The "
      "'localiser' grooves on the head are not modelled." + FUZE + PARTS,
      filler_g=155, fuze="MD-5", **TNT)
shell("ww2_85mm_br365.json", "85 mm BR-365 APBC-HE (USSR, ZiS-S-53 / D-5T)", 85, 9.2, 792, [115, 140],
      "T-34-85 and IS-1 shell: 9.2 kg at 792 m/s, a BLUNT hardened head (bites on sloped plate and resists "
      "shattering) under a ballistic cap, ~48 g A-IX-2." + FUZE + PARTS,
      blunt=True, bcap=True, filler_g=48, fuze="MD-8", windshield=0.8, **AIX)
shell("ww2_122mm_br471.json", "122 mm BR-471 APHE (USSR, D-25T)", 122, 25.0, 781, [145, 175],
      "IS-2 / IS-3 / IS-4 shell: 25 kg at 781 m/s, pointed head, ~156 g TNT. Its weight cracked plates even when "
      "it did not get through." + FUZE + PARTS, filler_g=156, fuze="MD-8", **TNT)
shell("ww2_130mm_br482.json", "130 mm BR-482B APBC-HE (USSR, S-70)", 130, 33.4, 900, [200, 250],
      "IS-7 prototype's shell: 33.4 kg at 900 m/s, blunt head under a ballistic cap; filler ~250 g (approximate, "
      "prototype data)." + FUZE + PARTS, blunt=True, bcap=True, filler_g=250, fuze="MD-8", windshield=0.8, **AIX)
shell("ww2_152mm_br540.json", "152 mm BR-540 APBC-HE (USSR, M-10T howitzer)", 152, 48.8, 432, [80, 100],
      "KV-2's howitzer shell: 48.8 kg at only 432 m/s, blunt head under a ballistic cap, ~480 g TNT (approximate)." +
      FUZE + PARTS, blunt=True, bcap=True, filler_g=480, fuze="MD-8", windshield=0.7, **TNT)


# ---- Sub-calibre: APDS sub-projectiles and slugged darts ------------------------------------
def subproj(fname, name, speed, est, desc, core_d, core_len, core_nose, sheath, cap_len, core_mat="tungsten_wha",
            body_mat="aluminium_6061", body_label="light-alloy sheath", tail=None):
    """Core (cylinder + cone) inside a sheath tube, a windshield on the nose and a base plug."""
    rc, R = core_d / 2, core_d / 2 + sheath
    xs = core_len - core_nose
    tail = 0.25 * core_d if tail is None else tail  # sheath / body behind the core
    parts = [{"name": "Core (%s)" % ("tungsten alloy" if "tung" in core_mat else core_mat), "material": core_mat,
              "points_mm": r2([(0, 0), (0, rc), (xs, rc), (core_len, 0)])},
             {"name": "Sheath (%s)" % body_label, "material": body_mat,
              "points_mm": r2([(-tail, 0), (-tail, R), (xs, R), (xs, rc), (0, rc), (0, 0)])},
             {"name": "Windshield (%s)" % body_label, "material": body_mat,
              "points_mm": r2([(xs, R), (xs + cap_len, 0), (core_len, 0), (xs, rc)])}]
    m = sum(mass_g(p) for p in parts) / 1000.0
    item = {"name": name, "category": "projectile", "description": desc + " Sub-projectile %.1f kg as modelled." % m,
            "material": core_mat, "shape": {"type": "assembly", "parts": parts}, "speed_mps": speed, "estimate_range_mm": est}
    json.dump(item, open(out + "/" + fname, "w", encoding="utf-8"), indent=2, ensure_ascii=False)
    print("%-28s %6.2f kg  length %4.0f mm" % (fname, m, xs + cap_len + tail))


APDS = (" APDS: the sabot falls away at the muzzle; what flies is this sub-projectile - a dense core in a light-alloy "
        "sheath with a windshield, which strip off on impact. Core and sheath sizes APPROXIMATE; tracer not modelled.")
subproj("cw_20pdr_apds.json", "20-pdr APDS (UK, 84 mm)", 1465, [260, 330],
        "Centurion Mk 3's discarding-sabot round, 1465 m/s; tungsten-carbide core (tungsten alloy stands in)." + APDS,
        40, 122, 20, 6, 45)
subproj("cw_100mm_3bm8.json", "3BM8 APDS (USSR, 100 mm D-10T)", 1415, [280, 320],
        "T-55's discarding-sabot round, 1415 m/s; tungsten-carbide core (tungsten alloy stands in)." + APDS,
        38, 114, 20, 6, 45)
subproj("cw_120mm_l15a4.json", "L15A4 APDS (UK, 120 mm L11)", 1370, [330, 380],
        "Chieftain's discarding-sabot round, 1370 m/s; tungsten core." + APDS, 48, 142, 25, 7, 55)
subproj("cw_105mm_l52_apds.json", "L52 APDS (UK, 105 mm L7; US M392, German DM13 similar)", 1478, [300, 350],
        "The 105 mm L7's 1960s round, ~1478 m/s; tungsten core." + APDS, 40, 158, 20, 6, 50)
subproj("cw_125mm_3bm15.json", "3BM15 APFSDS (USSR, 125 mm 2A46)", 1785, [400, 460],
        "T-72A's dart, 1785 m/s: a steel body with a tungsten-carbide slug in its nose (tungsten alloy stands in). "
        "Modelled as the slug in the front of a steel body, with a steel windshield (3.9 kg dart); slug and body sizes "
        "APPROXIMATE; fins and sabot not modelled.", 26, 150, 20, 9, 60, body_mat="tool_steel_hrc53", body_label="steel body",
        tail=117)
subproj("apfsds_3bm42.json", "APFSDS 3BM42 Mango (USSR, 125 mm)", 1700, [500, 580],
        "T-80U-era dart (1986), ~1700 m/s: tungsten slugs in a steel jacket. Modelled as one 24 mm tungsten core in "
        "a 3 mm steel jacket with a steel windshield; sizes APPROXIMATE; fins and sabot not modelled.", 24, 420, 30, 3, 60,
        body_mat="tool_steel_hrc53", body_label="steel jacket")
