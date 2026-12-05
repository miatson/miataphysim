# Generates tank armour cross-sections as library assembly items:
#  - TURRET CHEEKS: horizontal slices (x = along the shot from the front,
#    y = sideways), so the cheek's real slant shows;
#  - HULL FRONTS: vertical slices (y = up), so the plate slopes show.
# All layouts are reconstructions from public sources (Tankograd, Below The
# Turret Ring, Wikipedia/Zaloga, forum analyses) - real armour is secret.
#
# ARMOUR AMOUNT: each section carries the steel-equivalent mass along the shot
# line that public estimates imply: protection estimate / mass efficiency,
# with mass efficiency ~1.3-1.5 for Western NERA ("Burlington") and ~1.17 for
# Soviet reflecting-plate / spaced arrays (Tankograd). ERA explosive is not
# counted (empty gap until explosives exist). Check with tools/los.py.
import json, math, sys

out_dir = sys.argv[1]
H = 300.0  # slice height / width, mm (y from -150 to +150)
XMAX = 1400.0


def clip_convex(poly, clip):
    """Sutherland-Hodgman: polygon clipped to a convex, counter-clockwise polygon."""
    def inside(p, a, b):
        return (b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0]) >= 0

    def inter(p, q, a, b):
        x1, y1, x2, y2 = p[0], p[1], q[0], q[1]
        x3, y3, x4, y4 = a[0], a[1], b[0], b[1]
        den = (x1 - x2) * (y3 - y4) - (y1 - y2) * (x3 - x4)
        t = ((x1 - x3) * (y3 - y4) - (y1 - y3) * (x3 - x4)) / den
        return [x1 + t * (x2 - x1), y1 + t * (y2 - y1)]

    out = poly
    for i in range(len(clip)):
        a, b = clip[i], clip[(i + 1) % len(clip)]
        inp, out = out, []
        if not inp:
            break
        for j in range(len(inp)):
            p, q = inp[j - 1], inp[j]
            if inside(q, a, b):
                if not inside(p, a, b):
                    out.append(inter(p, q, a, b))
                out.append(q)
            elif inside(p, a, b):
                out.append(inter(p, q, a, b))
    return [[round(x, 2), round(y, 2)] for x, y in out]


def box(x0=-XMAX, x1=XMAX, y0=-H / 2, y1=H / 2):
    # x0 far forward: a tilted plate is never cut flat at the front (session 35c: turret plates were sliced at
    # x = 0 below the shot line). write() moves a section so its front-most point is at x = 0.
    return [[x0, y0], [x1, y0], [x1, y1], [x0, y1]]


def band(a_deg, s0, s1, L=6000.0):
    """Region s0 <= n.p <= s1 with n = (cos a, sin a): a plate tilted by a
    (0 = facing the shot squarely; positive = the upper end (+y) leans back,
    like a glacis). Returned counter-clockwise."""
    a = math.radians(a_deg)
    n = (math.cos(a), -math.sin(a))
    d = (-n[1], n[0])
    p0, p1 = (n[0] * s0, n[1] * s0), (n[0] * s1, n[1] * s1)
    return [[p0[0] - d[0] * L, p0[1] - d[1] * L], [p1[0] - d[0] * L, p1[1] - d[1] * L],
            [p1[0] + d[0] * L, p1[1] + d[1] * L], [p0[0] + d[0] * L, p0[1] + d[1] * L]]


def ok(poly):
    if len(poly) < 3:
        return False
    xs = [q[0] for q in poly]
    ys = [q[1] for q in poly]
    return max(xs) - min(xs) > 0.5 and max(ys) - min(ys) > 0.5


def plate(x0, t, a_deg, region=None):
    """Plate of normal thickness t whose front face crosses the shot line at x0."""
    s0 = x0 * math.cos(math.radians(a_deg))
    return clip_convex(band(a_deg, s0, s0 + t), region or box())


def stack(x, a_deg, layers, parts, region=None):
    """Layers one behind the other, all tilted by a: (t, material|None, name[, group]).
    material None = air gap. Returns x of the back face on the shot line."""
    c = math.cos(math.radians(a_deg))
    for layer in layers:
        t, mat, name = layer[0], layer[1], layer[2]
        if mat:
            p = plate(x, t, a_deg, region)
            if ok(p):
                part = {"name": name, "material": mat, "points_mm": p}
                if len(layer) > 3:
                    part["group"] = layer[3]
                parts.append(part)
        x += t / c
    return x


def cavity(x0, x1, a_deg):
    """The cavity between two faces tilted by a, crossing the shot line at x0 and x1."""
    c = math.cos(math.radians(a_deg))
    return clip_convex(band(a_deg, x0 * c, x1 * c), box())


def nera(region, b_deg, layers, pitch, label, parts, group0, offset=0.0):
    """Sandwich packets inside a region, tilted by b: layers (t, material, name)
    repeated every `pitch` (normal to the packets); each packet bonded."""
    xs = [q[0] for q in region]
    ys = [q[1] for q in region]
    a = math.radians(b_deg)
    n = (math.cos(a), -math.sin(a))
    corners = [(x, y) for x in (min(xs), max(xs)) for y in (min(ys), max(ys))]
    smin = min(cx * n[0] + cy * n[1] for cx, cy in corners)
    smax = max(cx * n[0] + cy * n[1] for cx, cy in corners)
    k, s = 0, smin + offset
    while s < smax:
        o = s
        for t, mat, nm in layers:
            p = clip_convex(band(b_deg, o, o + t), region)
            if ok(p):
                parts.append({"name": "%s %d: %s" % (label, k + 1, nm), "material": mat, "group": group0 + k,
                              "points_mm": p})
            o += t
        s += pitch
        k += 1


def disc(cx, cy, r, n=16):
    return [[round(cx + r * math.cos(2 * math.pi * k / n), 2), round(cy + r * math.sin(2 * math.pi * k / n), 2)]
            for k in range(n)]


def write(fname, name, desc, parts, rng, aims=None):
    item = {"name": name, "category": "armor", "description": desc, "material": "steel_rha",
            "estimate_range_mm": rng, "shape": {"type": "assembly", "parts": parts}}
    if not aims:  # (hull fronts are built in their own regions, front at x = 0, with their own aims)
        # Front-most point to x = 0, and an aim where the shot line (y = 0) meets the front face.
        x0 = min(q[0] for part in parts for q in part["points_mm"])
        for part in parts:
            part["points_mm"] = [[round(q[0] - x0, 2), q[1]] for q in part["points_mm"]]
        hits = []
        for part in parts:
            pts = part["points_mm"]
            for i in range(len(pts)):
                (xa, ya), (xb, yb) = pts[i], pts[(i + 1) % len(pts)]
                if (ya > 0) != (yb > 0):
                    hits.append(xa + (0 - ya) * (xb - xa) / (yb - ya))
        aims = [{"name": name.split(": ", 1)[-1], "point_mm": [round(min(hits), 2), 0.0], "estimate_range_mm": rng}]
    item["aims"] = aims
    json.dump(item, open(out_dir + "/" + fname, "w", encoding="utf-8"), indent=1, ensure_ascii=False)
    print(fname, len(parts), "pieces")


COMMON = (" Reconstruction from public sources (Tankograd, Below The Turret Ring, Zaloga/Wikipedia, forum analyses); "
          "real tank armour is secret. Armour amount = public protection estimate / mass efficiency (NERA ~1.3-1.5, "
          "Soviet arrays ~1.17). Kontakt-5 explosive: C-4 stand-in, set off by the impact. In a 2D slice the rod is "
          "a slab, so NERA and ERA disrupt it less than a real round rod - a full simulation is penetrated more "
          "easily than the real armour; the Tank check uses the estimates.")

HHS, RHA, RUB = "tool_steel_hrc53", "steel_rha", "rubber_neoprene"


def kontakt5(parts, x, a, region=None):
    """Kontakt-5 block lying on the armour (same angle): 15 mm high-hardness
    front plate, a 12 mm layer of explosive (C-4 stand-in: 4S22 is not public)
    set off by the impact, 9 mm rear wall (Tankograd: 15 mm plate, 9 mm box
    walls, 4S22 cells), then a ~30 mm stand-off. Returns where the armour
    behind it starts on the shot line."""
    return stack(x, a, [(15, HHS, "Kontakt-5 front plate 15 mm"), (14, None, "air"),
                        (12, "explosive_c4", "Kontakt-5 explosive 12 mm (C-4 stand-in for 4S22)"), (14, None, "air"),
                        (9, HHS, "Kontakt-5 rear wall 9 mm"), (30, None, "stand-off")], parts, region)


# =============================================================================
# TURRETS (horizontal slices)
# =============================================================================

# ---- T-90A turret cheek ----------------------------------------------------------
# Tankograd (T-72B, which the T-90 insert follows; T-90A welded ~10% heavier):
# cheek at ~58.7 deg to the frontal shot; outer wall 90, inner 80-90 + 45 mm
# BTK-1Sh; 433 mm steel excl. NERA along the line; NERA modules 21 steel +
# 6 rubber + 3 steel with 22 mm gaps; front weight-equivalent ~648 mm steel.
parts = []
a = 58.7
x = kontakt5(parts, 0.0, a)
x = stack(x, a, [(100, RHA, "Outer wall 100 mm (welded)")], parts)
xc0 = x
x += 250 / math.cos(math.radians(a))
nera(cavity(xc0, x, a), a, [(21, RHA, "steel 21 mm"), (6, RUB, "rubber 6 mm"), (3, RHA, "bulging plate 3 mm")], 52,
     "Reflecting module", parts, 100)
stack(x, a, [(95, RHA, "Inner wall 95 mm"), (45, HHS, "BTK-1Sh plate 45 mm")], parts)
write("tank_t90a_turret_section.json", "Tank cross-section: T-90A turret cheek",
      "Welded turret seen from above: Kontakt-5 block in front, then the cheek at ~59 deg to a frontal shot - 100 mm "
      "outer wall, ~250 mm cavity of 'reflecting' NERA modules (21 mm steel + 6 mm rubber + 3 mm steel, 22 mm gaps), "
      "95 mm inner wall and a 45 mm high-hardness plate. Estimates vs long rods ~780-830 mm with Kontakt-5." + COMMON,
      parts, [700, 850])

# ---- T-80U turret cheek ----------------------------------------------------------
# Tankograd: cast walls 98 (front) and 190 (rear), 260 mm insert, ~548 mm
# physical but >800 mm along a frontal shot (-> ~47 deg); Kontakt-5 panels at
# 50-55 deg. Insert: CELLULAR armour (Tankograd: "cellular polymer", no air
# gaps; topwar 2024 "Tower with cells": metal-walled cells filled with
# polyester-urethane ~1 g/cc, two rows in the frontal niches, supplemented with
# high-hardness plates; cell size ~10-13% and walls ~5-6% of a jet's
# penetration). Earlier version: ceramic cylinders (one forum estimate) - dropped.
# Estimates vs long rods: ~500 without ERA (topwar), 550 (Tankograd reader),
# 600-625 / 780 with Kontakt-5 (topwar / Russian claim).
parts = []
a = 46.8
x = kontakt5(parts, 0.0, a)
x = stack(x, a, [(98, RHA, "Cast outer wall 98 mm")], parts)
xc0 = x
c = math.cos(math.radians(a))
CELL, WALL, ROW = 70.0, 8.0, 100.0  # cell pitch along the face, wall, row depth (mm, normal to the face)


def cell_row(x0, label, g):
    """One row of cells: front and back sheet plus side walls (steel), polyurethane inside."""
    x1 = stack(x0, a, [(WALL, RHA, label + " front sheet")], parts)
    reg = cavity(x1, x1 + (ROW - 2 * WALL) / c, a)
    for j in range(-12, 13):  # walls across the row, every CELL along the face
        u = j * CELL
        wall = clip_convex(band(a + 90.0, u - WALL / 2, u + WALL / 2), reg)  # perpendicular to the face
        if ok(wall):
            parts.append({"name": "%s cell wall %d" % (label, j + 13), "material": RHA, "group": g, "points_mm": wall})
    parts.append({"name": label + " polyurethane filler", "material": "polyurethane", "group": g, "points_mm": reg})
    return stack(x1 + (ROW - 2 * WALL) / c, a, [(WALL, RHA, label + " back sheet")], parts)


x = cell_row(x, "Cell row 1", 200)
x = stack(x, a, [(30, HHS, "High-hardness plate 30 mm")], parts)
x = cell_row(x, "Cell row 2", 201)
stack(xc0 + 260 / c, a, [(190, RHA, "Cast rear wall 190 mm")], parts)
write("tank_t80u_turret_section.json", "Tank cross-section: T-80U turret cheek",
      "Cast turret seen from above: Kontakt-5 in front, then the cheek at ~47 deg to a frontal shot - 98 mm cast "
      "outer wall, a 260 mm CELLULAR insert (two rows of steel-walled cells filled with polyurethane, a 30 mm "
      "high-hardness plate between them), 190 mm cast rear wall. Estimates vs long rods ~500-550 mm without ERA, "
      "~600-860 mm with Kontakt-5 (sources disagree)." + COMMON, parts, [600, 860])

# ---- M1A2 (SEP) Abrams turret cheek ----------------------------------------------
# Slanted cheek; special-armour cavity with Burlington-type NERA packets and
# (HA) depleted-uranium layers; SEP turret ~940-960 mm vs APFSDS (Wikipedia
# cites), M1A1HA ~800 (Zaloga 2009). Mass target ~650 mm steel-eq (ME ~1.4).
parts = []
a = 30.0
x = stack(0.0, a, [(50, RHA, "Front plate 50 mm")], parts)
xc0 = x
x += 500 / math.cos(math.radians(a))
nera(cavity(xc0, x, a), a + 30, [(25, RHA, "steel 25 mm"), (10, RUB, "rubber 10 mm"), (6, RHA, "steel 6 mm")], 62,
     "NERA packet", parts, 100)
# DU: on the turret arrays' backing from M1A1HA (1988), 2nd generation on
# M1A2, 3rd generation (graphite-coated) on SEP (Wikipedia, citing Zaloga).
# Thickness: DU took the turret from ~600 (M1A1) to ~800 mm vs APFSDS (M1A1HA,
# Zaloga 2009); +200 mm at ~2.4x steel density needs ~80-100 mm of DU along
# the shot line -> 2 x 40 mm at 30 deg (~92 mm).
stack(x, a, [(10, None, "gap"), (40, "uranium_du", "DU armour layer 1"), (10, None, "gap"),
             (40, "uranium_du", "DU armour layer 2"), (10, None, "gap"),
             (120, RHA, "Back plate 120 mm")], parts)
write("tank_m1a2_turret_section.json", "Tank cross-section: M1A2 SEP Abrams turret cheek",
      "Slanted cheek (~30 deg) seen from above: 50 mm front plate, ~500 mm cavity of Burlington-type NERA packets "
      "(25 mm steel + 10 mm rubber + 6 mm steel, tilted a further 30 deg), two depleted-uranium layers on the "
      "array's backing (3rd-generation, graphite-coated DU on the SEP; simulated as U-0.75Ti, steel-encasing not modelled) and a "
      "120 mm back plate (DU 2 x 40 mm, sized from the M1A1 -> M1A1HA gain of ~200 mm). Estimates vs long rods: M1A2 SEP 940-960 mm (Zaloga 2009; M1A1HA ~800)." + COMMON,
      parts, [880, 960])

# ---- Leopard 2A6 turret cheek -----------------------------------------------------
# Below The Turret Ring: Leopard 2A4 front ~860 mm LOS (800 without back
# plate); Krapke: "steel alloys of high hardness and ductility in combination
# with non-metallic and elastic materials" (-> NERA). 2A5/2A6: the turret's
# internal modules replaced by an improved composition ("D-Technologie");
# Wikipedia infobox for the 2A6: "high-hardness steel, tungsten and plastic
# filler with ceramic component". Wedge: spaced, laminated high-hardness plates
# with interlayers (Nordic Defence Review: NERA-type). Estimates vs long rods:
# 2A6 turret 920-940 mm (frapdo via Wikipedia, flagged unreliable).
# Layout here (assumed): wedge, front plate, NERA packets in the front ~60% of
# the cavity, then a ceramic-in-polymer layer, two tungsten plates and the
# back plate. Steel-equivalent mass ~630 mm (ME ~1.45).
parts = []
stack(30.0, 60.0, [(45, HHS, "Wedge plate 1 (45 mm high-hardness)"), (20, RUB, "Wedge interlayer (rubber)"),
                   (45, HHS, "Wedge plate 2 (45 mm high-hardness)")], parts, box(0.0, 330.0))
a = 10.0
c = math.cos(math.radians(a))
x = stack(350.0, a, [(50, HHS, "Turret front plate 50 mm (high-hardness)")], parts)
xc0 = x
x += 360 / c
nera(cavity(xc0, x, a), 45.0, [(20, HHS, "steel 20 mm"), (8, RUB, "rubber 8 mm")], 45, "NERA packet", parts, 100)
x = stack(x, a, [(10, None, "gap"), (10, "polyurethane", "Polymer filler 10 mm"),
                 (40, "alumina_ad995", "Ceramic layer 40 mm (in polymer filler)", 150),
                 (10, "polyurethane", "Polymer filler 10 mm"), (20, None, "gap"),
                 (20, "tungsten_wha", "Tungsten plate 1 (20 mm)"), (15, None, "gap"),
                 (20, "tungsten_wha", "Tungsten plate 2 (20 mm)"), (15, None, "gap"),
                 (30, HHS, "High-hardness plate 30 mm")], parts)
stack(xc0 + 600 / c, a, [(60, RHA, "Back plate 60 mm")], parts)
write("tank_leopard2a6_turret_section.json", "Tank cross-section: Leopard 2A6 turret cheek",
      "Seen from above: the spaced add-on wedge (two 45 mm high-hardness plates with a rubber interlayer, ~60 deg) "
      "then the near-square turret front - 50 mm high-hardness front plate, a ~600 mm cavity holding high-hardness "
      "steel / rubber NERA packets (front part), a ceramic layer in polymer filler, two 20 mm tungsten plates and a "
      "30 mm high-hardness plate, then a 60 mm back plate (~860 mm deep, like the measured 2A4). Make-up follows "
      "the public description (high-hardness steel, elastic layers, tungsten, ceramic in plastic filler); "
      "thicknesses assumed. Estimates vs long rods ~920-940 mm (unofficial)." + COMMON, parts, [860, 940])

# ---- Challenger 2 turret front ----------------------------------------------------
# Dorchester (second-generation Chobham) is the least public: ceramic tiles in
# a metal framework with elastic layers; ~870 mm deep near the gun. Sloped
# faces (~20 deg plan, ~30 deg vertical -> ~36 deg combined). Speculative.
parts = []
layers = [(60, RHA, "Front plate 60 mm")]
for k in range(5):
    layers += [(30, RHA, "Array steel %d (30 mm)" % (k + 1), 300 + k), (10, RUB, "Array rubber %d (10 mm)" % (k + 1), 300 + k),
               (40, "alumina_ad995", "Array ceramic %d (40 mm, assumed)" % (k + 1), 300 + k), (10, None, "gap")]
layers += [(120, RHA, "Back plate 120 mm")]
stack(0.0, 36.0, layers, parts)
write("tank_challenger2_turret_section.json", "Tank cross-section: Challenger 2 turret front",
      "Sloped turret front (~36 deg combined) seen from above: 60 mm front plate, five steel / rubber / ceramic "
      "groups with gaps, 120 mm back plate. SPECULATIVE - Dorchester's make-up is classified; layout follows the "
      "public Chobham description (ceramic tiles, metal framework, elastic layers). Estimates vs long rods are "
      "unofficial: commonly quoted ~850-950 mm, older ones lower." + COMMON, parts, [750, 950])

# =============================================================================
# HULL FRONTS (vertical slices, side view): the upper and the lower front plate
# meeting at the nose, each shown HH mm up / down from it. "aims" mark the
# middle of each plate (front face) so the app can fire at either one.
# =============================================================================
HH = 250.0
UPR, LWR = box(0.0, 4000.0, 0.0, HH), box(0.0, 4000.0, -HH, 0.0)


def hull_front(fname, name, desc, up, low, k5=False):
    """up / low = (angle from vertical, layers as in stack(), label, [estimate low, high] mm RHA)."""
    parts = []
    ua, ul, ulab, uest = up
    la, ll, llab, lest = low
    x = kontakt5(parts, 0.0, ua, UPR) if k5 else 0.0
    stack(x, ua, ul, parts, UPR)
    stack(0.0, -la, ll, parts, LWR)  # lower plate: its bottom edge leans back
    # The hull is one welded body: every plate without its own group (upper, lower, inner and back plates) shares
    # group 900, so the plates stay joined. NERA / composite packets keep their groups; Kontakt-5 is bolted on.
    for part in parts:
        if "group" not in part and not part["name"].startswith("Kontakt-5"):
            part["group"] = 900
    h = HH / 2
    aims = [{"name": ulab, "point_mm": [round(h * math.tan(math.radians(ua)), 2), h], "estimate_range_mm": uest},
            {"name": llab, "point_mm": [round(h * math.tan(math.radians(la)), 2), -h], "estimate_range_mm": lest}]
    write(fname, name, desc, parts, [min(uest[0], lest[0]), max(uest[1], lest[1])], aims)


def los_est(t, a, cast=False):
    """Line-of-sight thickness as an RHA range: rolled 0.95-1.05, cast 0.85-0.95 (cast steel is softer)."""
    l = t / math.cos(math.radians(a))
    f = (0.85, 0.95) if cast else (0.95, 1.05)
    return [round(l * f[0]), round(l * f[1])]


# ---- Modern tanks (special armour) -------------------------------------------------
# T-90A. Tankograd: upper front plate at 68 deg, later T-72B/T-90 array
# 60-10-10-20-20-50 (170 mm steel in 220 mm, inner plates likely high-hardness),
# Kontakt-5 on the glacis; lower plate ~80 mm at ~60 deg.
UFP_T90 = [(60, RHA, "Front plate 60 mm"), (10, None, "gap"), (10, HHS, "High-hardness plate 10 mm"), (10, None, "gap"),
           (10, HHS, "High-hardness plate 10 mm"), (10, None, "gap"), (20, HHS, "High-hardness plate 20 mm"),
           (10, None, "gap"), (20, HHS, "High-hardness plate 20 mm"), (10, None, "gap"), (50, RHA, "Rear plate 50 mm")]
hull_front("tank_t90a_hull_section.json", "Tank cross-section: T-90A hull front",
           "Side view of the hull front. UPPER plate at 68 deg: Kontakt-5 on top, then the spaced steel array "
           "60-10-10-20-20-50 mm (170 mm of steel in ~220 mm; inner plates high-hardness) - ~550 mm vs long rods "
           "without ERA, more with Kontakt-5. LOWER plate: ~80 mm of steel at ~60 deg (~160 mm along the shot; "
           "the dozer blade some carry is not modelled)." + COMMON,
           (68.0, UFP_T90, "Upper front plate (Kontakt-5 + array)", [550, 750]),
           (60.0, [(80, RHA, "Lower front plate 80 mm")], "Lower front plate (80 mm steel)", los_est(80, 60)), k5=True)

# T-80U. Tankograd: T-80BV/T-80U glacis 50 / 35 glass textolite / 50 / 35 / 50 at
# 68 deg (~430 mm RHA, Tarasenko) + Kontakt-5; lower plate ~80 mm at ~60 deg.
hull_front("tank_t80u_hull_section.json", "Tank cross-section: T-80U hull front",
           "Side view of the hull front. UPPER plate at 68 deg: Kontakt-5 on top, then 50 mm steel / 35 mm glass "
           "textolite / 50 / 35 / 50 mm (the T-80BV array) - ~430 mm vs long rods without ERA, ~530-700 mm with "
           "Kontakt-5. LOWER plate: ~80 mm of steel at ~60 deg (~160 mm along the shot)." + COMMON,
           (68.0, [(50, RHA, "Steel 50 mm"), (35, "glass_textolite", "Glass textolite 35 mm"), (50, RHA, "Steel 50 mm"),
                   (35, "glass_textolite", "Glass textolite 35 mm"), (50, RHA, "Steel 50 mm")],
            "Upper front plate (Kontakt-5 + array)", [530, 700]),
           (60.0, [(80, RHA, "Lower front plate 80 mm")], "Lower front plate (80 mm steel)", los_est(80, 60)), k5=True)

# M1A2 SEP. Below The Turret Ring: the upper glacis is thin, very sloped steel;
# the lower front (nose) has the special armour - exterior steel, four NERA
# sandwiches (~half the volume), thick inner steel. SEP lower hull 580-650 mm
# vs long rods (Zaloga 2009). Glacis thickness assumed (~50 mm at ~82 deg).
NOSE_M1 = [(50, RHA, "Exterior steel 50 mm")]
for k in range(4):
    NOSE_M1 += [(25, RHA, "NERA sandwich %d: steel 25 mm" % (k + 1), 400 + k),
                (12, RUB, "NERA sandwich %d: rubber 12 mm" % (k + 1), 400 + k),
                (10, RHA, "NERA sandwich %d: steel 10 mm" % (k + 1), 400 + k), (50, None, "gap")]
NOSE_M1 += [(90, RHA, "Inner steel 90 mm")]
hull_front("tank_m1a2_hull_section.json", "Tank cross-section: M1A2 SEP Abrams hull front",
           "Side view of the hull front. UPPER glacis: thin steel (~50 mm, assumed) at ~82 deg - it relies on its slope "
           "(~360 mm along the shot; long rods may skid off). LOWER front (nose) at ~50 deg holds the special armour: "
           "50 mm exterior steel, four NERA sandwiches (25 mm steel + 12 mm rubber + 10 mm steel), 90 mm inner steel "
           "- ~580-650 mm vs long rods (SEP, Zaloga 2009)." + COMMON,
           (82.0, [(50, RHA, "Upper glacis 50 mm (assumed)")], "Upper glacis (thin, steep)", [300, 380]),
           (50.0, NOSE_M1, "Lower front / nose (special armour)", [580, 650]))

# Leopard 2A6: glacis relies on its extreme slope; special armour in the nose
# (~500-620 mm vs long rods for the late 2A4 hulls reused on 2A5/2A6).
NOSE_L2 = [(40, HHS, "Exterior plate 40 mm (high-hardness)")]
for k in range(6):
    NOSE_L2 += [(20, HHS, "NERA %d: steel 20 mm" % (k + 1), 500 + k), (8, RUB, "NERA %d: rubber 8 mm" % (k + 1), 500 + k),
                (30, None, "gap")]
NOSE_L2 += [(110, RHA, "Inner plate 110 mm")]
hull_front("tank_leopard2a6_hull_section.json", "Tank cross-section: Leopard 2A6 hull front",
           "Side view of the hull front. UPPER glacis: steel (~50 mm, assumed) at ~81 deg - it relies on its slope. "
           "LOWER front (nose) at ~50 deg holds the special armour: 40 mm high-hardness exterior plate, six steel-"
           "rubber NERA packets with gaps, 110 mm inner plate - ~560-640 mm vs long rods (2A6 ~620, unofficial)." + COMMON,
           (81.0, [(50, HHS, "Upper glacis 50 mm (assumed, high-hardness)")], "Upper glacis (thin, steep)", [300, 380]),
           (50.0, NOSE_L2, "Lower front / nose (special armour)", [560, 640]))

# Challenger 2: Dorchester is classified - SPECULATIVE.
UFP_CR2 = [(50, RHA, "Front plate 50 mm")]
for k in range(3):
    UFP_CR2 += [(20, RHA, "Array steel %d (20 mm)" % (k + 1), 600 + k), (10, RUB, "Array rubber %d" % (k + 1), 600 + k),
                (25, "alumina_ad995", "Array ceramic %d (25 mm, assumed)" % (k + 1), 600 + k), (15, None, "gap")]
UFP_CR2 += [(60, RHA, "Back plate 60 mm")]
hull_front("tank_challenger2_hull_section.json", "Tank cross-section: Challenger 2 hull front",
           "Side view of the hull front. UPPER glacis at ~60 deg: 50 mm front plate, three steel / rubber / ceramic "
           "groups, 60 mm back plate (estimates vary widely, ~400-660 mm). LOWER plate: ~100 mm steel at ~50 deg "
           "(assumed) - the area an RPG-29 got through in Iraq in 2007, later covered with ERA (not modelled). "
           "SPECULATIVE: Dorchester's make-up is classified." + COMMON,
           (60.0, UFP_CR2, "Upper glacis (Dorchester array)", [400, 660]),
           (50.0, [(100, RHA, "Lower plate 100 mm (assumed)")], "Lower front plate (steel)", los_est(100, 50)))

# ---- Steel tanks: WW2 and early Cold War ---------------------------------------------
# Plain armour steel at the published thickness and slope (Wikipedia / Zaloga /
# Jentz / Russian sources; figures rounded). Cast parts are simulated as rolled
# armour steel; the estimate counts cast steel ~10% weaker. Line of sight only:
# overmatch, shell shatter, normalisation and face hardening are not in the estimate.
STEEL = (" Plain armour steel at the published thickness and slope (public figures, rounded). The estimate is the "
         "thickness along the shot (line of sight); cast steel is counted ~10% weaker than rolled but simulated as "
         "rolled armour steel.")


def plate_list(t, label):
    return [(t, RHA, label)]


def steel_tank(tid, tname, up, low, turret, note=""):
    """up / low / turret = (thickness mm, angle deg, cast?, label). The turret front is a plan-view slice
    beside the gun: a plate at its angle to a frontal shot."""
    (ut, ua, uc, ul), (lt, la, lc, ll) = up, low
    hull_front("tank_%s_hull_section.json" % tid, "Tank cross-section: %s hull front" % tname,
               "Side view of the hull front. UPPER: %s - %d mm at %d deg (%d mm along the shot). LOWER: %s - %d mm at "
               "%d deg (%d mm along the shot).%s%s" % (ul, ut, ua, ut / math.cos(math.radians(ua)), ll, lt, la,
                                                     lt / math.cos(math.radians(la)), note, STEEL),
               (ua, plate_list(ut, ul), ul, los_est(ut, ua, uc)), (la, plate_list(lt, ll), ll, los_est(lt, la, lc)))
    tt, ta, tc, tl = turret
    parts = []
    stack(0.0, ta, plate_list(tt, tl), parts)
    write("tank_%s_turret_section.json" % tid, "Tank cross-section: %s turret front" % tname,
          "Seen from above: %s - %d mm at %d deg to a frontal shot (%d mm along the shot).%s" %
          (tl, tt, ta, tt / math.cos(math.radians(ta)), STEEL), parts, los_est(tt, ta, tc))


steel_tank("tiger1", "Tiger I",
           (100, 10, False, "Driver's front plate"), (100, 25, False, "Nose plate"),
           (100, 8, False, "Turret front plate (the 100-120 mm gun mantlet in front of it is not modelled)"))
steel_tank("tiger2", "Tiger II",
           (150, 50, False, "Upper glacis"), (100, 50, False, "Lower glacis"),
           (180, 9, False, "Production (Henschel) turret front"))
steel_tank("panther", "Panther Ausf. A",
           (80, 55, False, "Upper glacis"), (60, 55, False, "Lower glacis"),
           (110, 11, False, "Turret front plate (the curved 100 mm mantlet is not modelled)"))
steel_tank("sherman76", "M4A3(76)W Sherman",
           (64, 47, False, "Upper glacis"), (76, 30, True, "Cast transmission cover (rounded, 51-108 mm; modelled 76 mm)"),
           (64, 30, True, "Cast turret front (the 89 mm gun mantlet is not modelled)"))
steel_tank("t34_85", "T-34-85",
           (45, 60, False, "Upper glacis"), (45, 53, False, "Lower glacis"),
           (90, 20, True, "Cast turret front (rounded; modelled 90 mm at 20 deg)"))
steel_tank("kv1", "KV-1 (1941)",
           (75, 30, False, "Driver's front plate"), (75, 25, False, "Lower front plate"),
           (75, 15, False, "Welded turret front (some had 25-35 mm add-on plates, not modelled)"))
steel_tank("is1", "IS-1",
           (120, 30, True, "Cast stepped nose"), (100, 30, False, "Lower front plate"),
           (100, 20, True, "Cast turret front (rounded; modelled 100 mm at 20 deg)"))
steel_tank("is2", "IS-2 (1944)",
           (120, 60, False, "Straightened upper glacis"), (100, 30, False, "Lower front plate"),
           (100, 20, True, "Cast turret front (rounded; the 100 mm mantlet is not modelled)"))
steel_tank("is3", "IS-3",
           (110, 64, False, "'Pike nose' (two plates angled in plan and side: ~64 deg combined to a frontal shot)"),
           (110, 50, False, "Lower front plate"),
           (200, 30, True, "Cast dome turret front (up to ~220 mm, curved; modelled 200 mm at 30 deg)"))
steel_tank("is7", "IS-7 (prototype)",
           (150, 63, False, "'Pike nose' (~63 deg combined to a frontal shot)"), (150, 50, False, "Lower front plate"),
           (210, 35, True, "Cast turret front (210 mm up to ~350 mm at the mantlet; modelled 210 mm at 35 deg)"))
steel_tank("centurion3", "Centurion Mk 3",
           (76, 57, False, "Upper glacis"), (76, 45, False, "Lower glacis"),
           (152, 15, True, "Cast turret front (modelled 152 mm at 15 deg)"))
steel_tank("t55", "T-55A",
           (100, 60, False, "Upper glacis"), (100, 55, False, "Lower glacis"),
           (200, 30, True, "Cast dome turret front (rounded; modelled 200 mm at 30 deg)"))
steel_tank("t62", "T-62",
           (100, 60, False, "Upper glacis"), (100, 55, False, "Lower glacis"),
           (220, 30, True, "Cast dome turret front (rounded, up to ~240 mm; modelled 220 mm at 30 deg)"))
steel_tank("m60a1", "M60A1",
           (109, 65, True, "Cast upper hull front"), (102, 53, True, "Cast lower hull front"),
           (200, 35, True, "Cast turret front (curved, ~180-250 mm; modelled 200 mm at 35 deg)"))
steel_tank("leopard1", "Leopard 1A1",
           (70, 60, False, "Upper glacis"), (70, 55, False, "Lower glacis"),
           (60, 50, True, "Cast turret front (thin by design: speed over armour; modelled 60 mm at 50 deg)"))
steel_tank("chieftain5", "Chieftain Mk 5",
           (120, 72, True, "Cast upper glacis"), (80, 55, False, "Lower glacis (assumed)"),
           (195, 60, True, "Cast turret front, steeply sloped"))

steel_tank("pz4h", "Panzer IV Ausf. H",
           (80, 10, False, "Driver's front plate"), (80, 12, False, "Nose plate"),
           (50, 10, False, "Turret front plate (the 50 mm mantlet is not modelled)"))
steel_tank("t34_76", "T-34/76 (1941)",
           (45, 60, False, "Upper glacis"), (45, 53, False, "Lower glacis"),
           (45, 30, False, "Welded turret front (the gun mantlet is not modelled)"))
steel_tank("kv2", "KV-2",
           (75, 30, False, "Driver's front plate"), (75, 25, False, "Lower front plate"),
           (75, 0, False, "Box turret front, upright"))
steel_tank("sherman75", "M4A1 Sherman (75 mm)",
           (51, 56, False, "Upper glacis"), (64, 30, True, "Cast transmission cover (rounded, 51-108 mm; modelled 64 mm)"),
           (76, 30, True, "Cast turret front (the gun mantlet is not modelled)"))
steel_tank("firefly", "Sherman Firefly",
           (51, 56, False, "Upper glacis"), (64, 30, True, "Cast transmission cover (rounded, 51-108 mm; modelled 64 mm)"),
           (76, 30, True, "Cast turret front (the gun mantlet is not modelled)"))
steel_tank("is4", "IS-4",
           (140, 60, False, "Upper glacis"), (100, 50, False, "Lower front plate (assumed thickness)"),
           (250, 20, True, "Cast turret front (modelled 250 mm at 20 deg)"))
steel_tank("centurion5", "Centurion Mk 5/2",
           (76, 57, False, "Upper glacis"), (76, 45, False, "Lower glacis"),
           (152, 15, True, "Cast turret front (modelled 152 mm at 15 deg)"))
steel_tank("m48a3", "M48A3 Patton",
           (110, 60, True, "Cast upper hull front"), (102, 53, True, "Cast lower hull front"),
           (110, 40, True, "Cast turret front (curved; the 178 mm mantlet is not modelled)"))

# ---- T-72A: early Soviet composite ------------------------------------------------
# Tankograd: T-72A upper plate 60 steel / 105 glass textolite / 50 steel at
# 68 deg (~360 mm vs APFSDS); lower plate ~85 mm at ~60 deg. Turret: cast with
# "sand bar" (quartz) inserts, ~380-420 mm vs APFSDS (Tankograd); quartz is not
# in the material list - glass textolite stands in.
hull_front("tank_t72a_hull_section.json", "Tank cross-section: T-72A hull front",
           "Side view of the hull front. UPPER plate at 68 deg: 60 mm steel / 105 mm glass textolite / 50 mm steel "
           "(~330-400 mm vs long rods, Tankograd). LOWER plate: ~85 mm steel at ~60 deg (~170 mm along the shot)." + COMMON,
           (68.0, [(60, RHA, "Steel 60 mm"), (105, "glass_textolite", "Glass textolite 105 mm"), (50, RHA, "Steel 50 mm")],
            "Upper front plate (steel / textolite / steel)", [330, 400]),
           (60.0, [(85, RHA, "Lower front plate 85 mm")], "Lower front plate (85 mm steel)", los_est(85, 60)))
parts = []
stack(0.0, 30.0, [(200, RHA, "Cast outer wall 200 mm"), (120, "glass_textolite", "'Sand bar' filler 120 mm (glass textolite stand-in for quartz)"),
                  (130, RHA, "Cast inner wall 130 mm")], parts)
write("tank_t72a_turret_section.json", "Tank cross-section: T-72A turret cheek",
      "Seen from above: cast turret cheek at ~30 deg with the 'sand bar' insert - 200 mm cast outer wall, ~120 mm of "
      "quartz-based filler (glass textolite stands in: quartz is not in the material list), 130 mm cast inner wall. "
      "Estimates vs long rods ~380-420 mm (Tankograd)." + COMMON, parts, [380, 420])

# =============================================================================
# More modern tanks (special armour). Same method as above: layouts from public
# descriptions, armour amount = public estimate / mass efficiency. Challenger 1,
# Leclerc and Merkava 4 are SPECULATIVE (their make-up is not public).
# =============================================================================


def kontakt1(parts, x, a, region=None):
    """Kontakt-1 brick (approx.): thin steel plates around a 4S20 charge (C-4 stand-in), then a stand-off.
    Built against shaped charges; it does little to a long rod."""
    return stack(x, a, [(4, HHS, "Kontakt-1 front plate 4 mm (approx.)"),
                        (8, "explosive_c4", "Kontakt-1 explosive 8 mm (C-4 stand-in for 4S20)"),
                        (4, HHS, "Kontakt-1 rear plate 4 mm (approx.)"), (25, None, "stand-off")], parts, region)


def turret_nera(fname, name, desc, rng, a, front, cavity_mm, pack, pitch, pack_tilt, back, era=None):
    """Front plate(s), a cavity of NERA packets tilted a further pack_tilt, back layers - all at angle a."""
    parts = []
    x = era(parts, 0.0, a) if era else 0.0
    x = stack(x, a, front, parts)
    xc0 = x
    x += cavity_mm / math.cos(math.radians(a))
    nera(cavity(xc0, x, a), a + pack_tilt, pack, pitch, "NERA packet", parts, 100)
    stack(x, a, back, parts)
    write(fname, name, desc + COMMON, parts, rng)


# ---- T-72B (1989): T-72B turret with Kontakt-5 -------------------------------------
# Tankograd: cast turret, cheek cavity with "reflecting plate" modules (21 mm
# steel + 6 mm rubber + 3 mm steel), ~520-540 mm vs long rods without ERA; the
# 1989 model added Kontakt-5. Hull as the T-90A's.
turret_nera("tank_t72b89_turret_section.json", "Tank cross-section: T-72B (1989) turret cheek",
            "Cast turret seen from above: Kontakt-5 in front, then the cheek at ~55 deg - 85 mm cast outer wall, ~250 mm "
            "of 'reflecting plate' modules (21 mm steel + 6 mm rubber + 3 mm steel), 80 mm cast inner wall. Estimates vs "
            "long rods ~520-540 mm without ERA (Tankograd), ~650-780 mm with Kontakt-5.",
            [650, 780], 55.0, [(85, RHA, "Cast outer wall 85 mm")], 250,
            [(21, RHA, "steel 21 mm"), (6, RUB, "rubber 6 mm"), (3, RHA, "bulging plate 3 mm")], 52, 0.0,
            [(80, RHA, "Cast inner wall 80 mm")], era=kontakt5)
hull_front("tank_t72b89_hull_section.json", "Tank cross-section: T-72B (1989) hull front",
           "Side view of the hull front. UPPER plate at 68 deg: Kontakt-5, then the 60-10-10-20-20-50 mm spaced steel "
           "array (~480-550 mm vs long rods without ERA, Tankograd). LOWER plate: ~80 mm steel at ~60 deg." + COMMON,
           (68.0, UFP_T90, "Upper front plate (Kontakt-5 + array)", [550, 750]),
           (60.0, [(80, RHA, "Lower front plate 80 mm")], "Lower front plate (80 mm steel)", los_est(80, 60)), k5=True)

# ---- T-80BV: T-80B with Kontakt-1 -----------------------------------------------------
# Tankograd: glacis 50 / 35 textolite / 50 / 35 / 50 at 68 deg, 444.6 mm steel-eq;
# cast turret with a filler insert (~500 mm vs long rods, composition not public).
parts = []
x = kontakt1(parts, 0.0, 35.0)
stack(x, 35.0, [(210, RHA, "Cast outer wall 210 mm"),
                (130, "glass_textolite", "Filler insert 130 mm (composition not public; glass textolite stands in)"),
                (140, RHA, "Cast inner wall 140 mm")], parts)
write("tank_t80bv_turret_section.json", "Tank cross-section: T-80BV turret cheek",
      "Cast turret seen from above: Kontakt-1 bricks in front (built against shaped charges - little use against "
      "long rods), then the cheek at ~35 deg: 210 mm cast outer wall, ~130 mm filler insert (composition not public; "
      "glass textolite stands in), 140 mm cast inner wall. Estimates vs long rods ~450-520 mm." + COMMON, parts, [450, 520])
parts = []
hull_front("tank_t80bv_hull_section.json", "Tank cross-section: T-80BV hull front",
           "Side view of the hull front. UPPER plate at 68 deg: Kontakt-1 bricks, then 50 mm steel / 35 mm glass "
           "textolite / 50 / 35 / 50 mm (Tankograd: ~445 mm steel-equivalent). LOWER plate: ~80 mm steel at ~60 deg. "
           "(Kontakt-1 is approximated as Kontakt-5's position with thinner plates.)" + COMMON,
           (68.0, [(4, HHS, "Kontakt-1 front plate 4 mm (approx.)"),
                   (8, "explosive_c4", "Kontakt-1 explosive 8 mm (C-4 stand-in for 4S20)"),
                   (4, HHS, "Kontakt-1 rear plate 4 mm (approx.)"), (25, None, "stand-off"),
                   (50, RHA, "Steel 50 mm"), (35, "glass_textolite", "Glass textolite 35 mm"), (50, RHA, "Steel 50 mm"),
                   (35, "glass_textolite", "Glass textolite 35 mm"), (50, RHA, "Steel 50 mm")],
            "Upper front plate (Kontakt-1 + array)", [420, 480]),
           (60.0, [(80, RHA, "Lower front plate 80 mm")], "Lower front plate (80 mm steel)", los_est(80, 60)))

# ---- Leopard 2A4 ------------------------------------------------------------------------
# Below The Turret Ring: front ~860 mm deep (800 without the back plate), high-
# hardness steel with non-metallic and elastic layers (NERA). Estimates vs long
# rods ~590-700 mm (unofficial). Hull: the nose array also used on 2A5/2A6.
turret_nera("tank_leopard2a4_turret_section.json", "Tank cross-section: Leopard 2A4 turret cheek",
            "Seen from above: the near-square turret front (~10 deg) - 50 mm high-hardness front plate, a ~600 mm cavity "
            "of high-hardness steel / rubber NERA packets (tilted a further 35 deg), 60 mm back plate (~860 mm deep, "
            "as measured by Below The Turret Ring). Thicknesses assumed. Estimates vs long rods ~590-700 mm (unofficial).",
            [590, 700], 10.0, [(50, HHS, "Turret front plate 50 mm (high-hardness)")], 600,
            [(25, HHS, "steel 25 mm"), (8, RUB, "rubber 8 mm")], 45, 35.0,
            [(10, None, "gap"), (60, RHA, "Back plate 60 mm")])
hull_front("tank_leopard2a4_hull_section.json", "Tank cross-section: Leopard 2A4 hull front",
           "Side view of the hull front. UPPER glacis: steel (~50 mm, assumed) at ~81 deg - it relies on its slope. "
           "LOWER front (nose) at ~50 deg: 40 mm high-hardness exterior plate, six steel-rubber NERA packets, 110 mm "
           "inner plate - ~500-620 mm vs long rods for late 2A4 hulls (unofficial)." + COMMON,
           (81.0, [(50, HHS, "Upper glacis 50 mm (assumed, high-hardness)")], "Upper glacis (thin, steep)", [300, 380]),
           (50.0, NOSE_L2, "Lower front / nose (special armour)", [500, 620]))

# ---- M1A1HA Abrams ------------------------------------------------------------------------
# Zaloga 2009: M1A1 ~600 mm vs APFSDS, M1A1HA (1988, first DU generation) ~800 mm;
# hull ~560-600. Same layout as the SEP cheek with thinner DU (2 x 30 mm).
parts = []
a = 30.0
x = stack(0.0, a, [(50, RHA, "Front plate 50 mm")], parts)
xc0 = x
x += 500 / math.cos(math.radians(a))
nera(cavity(xc0, x, a), a + 30, [(25, RHA, "steel 25 mm"), (10, RUB, "rubber 10 mm"), (6, RHA, "steel 6 mm")], 62,
     "NERA packet", parts, 100)
stack(x, a, [(10, None, "gap"), (30, "uranium_du", "DU armour layer 1 (1st generation)"), (10, None, "gap"),
             (30, "uranium_du", "DU armour layer 2 (1st generation)"), (10, None, "gap"),
             (120, RHA, "Back plate 120 mm")], parts)
write("tank_m1a1ha_turret_section.json", "Tank cross-section: M1A1HA Abrams turret cheek",
      "Slanted cheek (~30 deg) seen from above: 50 mm front plate, ~500 mm cavity of Burlington-type NERA packets, two "
      "first-generation depleted-uranium layers on the backing (2 x 30 mm, sized from the M1A1 -> M1A1HA gain) and a "
      "120 mm back plate. Estimates vs long rods ~800 mm (Zaloga 2009)." + COMMON, parts, [750, 850])
hull_front("tank_m1a1ha_hull_section.json", "Tank cross-section: M1A1HA Abrams hull front",
           "Side view of the hull front. UPPER glacis: thin steel (~50 mm, assumed) at ~82 deg. LOWER front (nose) at "
           "~50 deg: 50 mm exterior steel, four NERA sandwiches, 90 mm inner steel - ~560-600 mm vs long rods "
           "(Zaloga 2009). No DU in the hull." + COMMON,
           (82.0, [(50, RHA, "Upper glacis 50 mm (assumed)")], "Upper glacis (thin, steep)", [300, 380]),
           (50.0, NOSE_M1, "Lower front / nose (special armour)", [560, 600]))

# ---- Challenger 1 (SPECULATIVE) -----------------------------------------------------------
turret_nera("tank_challenger1_turret_section.json", "Tank cross-section: Challenger 1 turret front",
            "Sloped turret front (~36 deg) seen from above: 60 mm front plate, ~400 mm cavity of first-generation "
            "Chobham (steel / rubber / ceramic groups), 100 mm back plate. SPECULATIVE - Chobham's make-up is "
            "classified. Estimates vs long rods are unofficial (~500-600 mm).",
            [500, 600], 36.0, [(60, RHA, "Front plate 60 mm")], 400,
            [(25, RHA, "steel 25 mm"), (10, RUB, "rubber 10 mm"), (25, "alumina_ad995", "ceramic 25 mm (assumed)")], 80, 0.0,
            [(10, None, "gap"), (100, RHA, "Back plate 100 mm")])
hull_front("tank_challenger1_hull_section.json", "Tank cross-section: Challenger 1 hull front",
           "Side view of the hull front. UPPER glacis at ~60 deg: 50 mm front plate, two steel / rubber / ceramic groups, "
           "60 mm back plate; LOWER plate ~80 mm steel at ~50 deg. SPECULATIVE (Chobham is classified); estimates "
           "vary widely (~400-500 mm)." + COMMON,
           (60.0, [(50, RHA, "Front plate 50 mm"), (20, RHA, "Array steel 1 (20 mm)", 650), (10, RUB, "Array rubber 1", 650),
                   (25, "alumina_ad995", "Array ceramic 1 (25 mm, assumed)", 650), (15, None, "gap"),
                   (20, RHA, "Array steel 2 (20 mm)", 651), (10, RUB, "Array rubber 2", 651),
                   (25, "alumina_ad995", "Array ceramic 2 (25 mm, assumed)", 651), (15, None, "gap"),
                   (60, RHA, "Back plate 60 mm")], "Upper glacis (Chobham array)", [400, 500]),
           (50.0, [(80, RHA, "Lower plate 80 mm (assumed)")], "Lower front plate (steel)", los_est(80, 50)))

# ---- Leclerc (SPECULATIVE) ------------------------------------------------------------------
# Public: welded turret with replaceable composite modules ("cassettes") behind
# the front; make-up not public. Unofficial estimates vs long rods ~650-800 mm.
turret_nera("tank_leclerc_turret_section.json", "Tank cross-section: Leclerc turret front",
            "Seen from above (~20 deg): 40 mm high-hardness front plate, ~450 mm of replaceable composite modules "
            "(modelled as high-hardness steel / rubber NERA packets), then a ceramic layer, two 20 mm high-hardness "
            "plates and a 100 mm back plate. SPECULATIVE - the module make-up is not public. Unofficial estimates vs long "
            "rods ~650-800 mm.",
            [650, 800], 20.0, [(40, HHS, "Front plate 40 mm (high-hardness)")], 450,
            [(28, HHS, "steel 28 mm"), (8, RUB, "rubber 8 mm")], 45, 35.0,
            [(10, None, "gap"), (40, "alumina_ad995", "Ceramic layer 40 mm (assumed)"), (10, None, "gap"),
             (20, HHS, "High-hardness plate 20 mm"), (10, None, "gap"), (20, HHS, "High-hardness plate 20 mm"),
             (10, None, "gap"), (100, RHA, "Back plate 100 mm")])
hull_front("tank_leclerc_hull_section.json", "Tank cross-section: Leclerc hull front",
           "Side view of the hull front. UPPER glacis: steel (~60 mm, assumed) at ~78 deg. LOWER front at ~50 deg: "
           "composite nose (40 mm high-hardness plate, five NERA packets, 100 mm inner plate). SPECULATIVE; unofficial "
           "estimates ~450-550 mm vs long rods." + COMMON,
           (78.0, [(60, HHS, "Upper glacis 60 mm (assumed, high-hardness)")], "Upper glacis (thin, steep)", [270, 320]),
           (50.0, [(40, HHS, "Exterior plate 40 mm (high-hardness)")] +
            [y for k in range(5) for y in ((20, HHS, "NERA %d: steel 20 mm" % (k + 1), 700 + k),
                                          (8, RUB, "NERA %d: rubber 8 mm" % (k + 1), 700 + k), (30, None, "gap"))] +
            [(100, RHA, "Inner plate 100 mm")], "Lower front / nose (special armour)", [450, 550]))

# ---- Merkava Mk 4 (SPECULATIVE) ------------------------------------------------------------
# Public: modular special armour, a sharply wedged turret front, engine in the
# front of the hull adding protection for the crew. Make-up classified.
turret_nera("tank_merkava4_turret_section.json", "Tank cross-section: Merkava Mk 4 turret front",
            "Seen from above: the long, sharply wedged turret front (~65 deg to a frontal shot) - 30 mm high-hardness "
            "outer plate, ~300 mm of modular special armour (modelled as steel / rubber / ceramic groups), 80 mm turret "
            "wall. SPECULATIVE - the modules are classified. Unofficial estimates vs long rods ~650-800 mm.",
            [650, 800], 65.0, [(30, HHS, "Outer plate 30 mm (high-hardness)")], 300,
            [(20, HHS, "steel 20 mm"), (8, RUB, "rubber 8 mm"), (20, "alumina_ad995", "ceramic 20 mm (assumed)")], 70, 0.0,
            [(10, None, "gap"), (80, RHA, "Turret wall 80 mm")])
hull_front("tank_merkava4_hull_section.json", "Tank cross-section: Merkava Mk 4 hull front",
           "Side view of the hull front. UPPER glacis at ~70 deg: modular special armour (modelled as three steel / rubber / "
           "ceramic groups on a 60 mm plate) - and behind it the ENGINE, which the Merkava puts in front to shield the "
           "crew (not modelled). LOWER plate ~80 mm steel at ~55 deg. SPECULATIVE; unofficial estimates ~500-650 mm "
           "(armour only)." + COMMON,
           (70.0, [(20, HHS, "Module steel 1 (20 mm)", 800), (8, RUB, "Module rubber 1", 800),
                   (20, "alumina_ad995", "Module ceramic 1 (20 mm, assumed)", 800), (20, None, "gap"),
                   (20, HHS, "Module steel 2 (20 mm)", 801), (8, RUB, "Module rubber 2", 801),
                   (20, "alumina_ad995", "Module ceramic 2 (20 mm, assumed)", 801), (20, None, "gap"),
                   (20, HHS, "Module steel 3 (20 mm)", 802), (8, RUB, "Module rubber 3", 802),
                   (20, "alumina_ad995", "Module ceramic 3 (20 mm, assumed)", 802), (20, None, "gap"),
                   (60, RHA, "Hull plate 60 mm")], "Upper glacis (modular armour)", [500, 650]),
           (55.0, [(80, RHA, "Lower plate 80 mm (assumed)")], "Lower front plate (steel)", los_est(80, 55)))
