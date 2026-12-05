#include "armor/QuickVerdict.h"

#include <cmath>

#include "armor/Validation.h"

namespace armor {

// ASSUMED ranges from public figures (depth-of-penetration tests summarised in
// e.g. Hazell, "Armour: Materials, Theory and Design", and Rosenberg & Dekel,
// "Terminal Ballistics"; mass efficiency Em times density / 7850). Jets: the
// hydrodynamic density law, Te ~ sqrt(rho / rho_RHA), for metals and soft
// fillers; ceramics do better than it. Rough on purpose: shown as a range.
Efficiency thicknessEfficiency(const std::string& k, bool heat) {
    struct Row {
        const char* key;
        Efficiency ke, ce;
    };
    static constexpr Row rows[] = {
        {"steel_rha", {1.00, 1.00}, {1.00, 1.00}},
        {"weldox_460e", {0.80, 0.90}, {0.90, 1.00}},      // soft structural steel
        {"tool_steel_hrc53", {1.10, 1.30}, {1.00, 1.10}}, // high-hardness steel
        {"aluminium_6061", {0.30, 0.35}, {0.35, 0.45}},
        {"titanium_6al4v", {0.60, 0.80}, {0.55, 0.75}},
        {"copper_ofhc", {0.80, 1.00}, {1.00, 1.10}},
        {"alumina_ad995", {0.75, 1.00}, {1.00, 1.50}},
        {"boron_carbide", {0.65, 0.90}, {0.65, 0.90}},
        {"silicon_carbide", {0.80, 1.15}, {1.00, 1.30}},
        {"rubber_neoprene", {0.05, 0.15}, {0.30, 0.45}},  // alone; NERA's bulging plates are not counted
        {"polyurethane", {0.05, 0.15}, {0.30, 0.40}},
        {"glass_textolite", {0.20, 0.35}, {0.40, 0.55}},
        {"tungsten_wha", {1.50, 2.00}, {1.40, 1.60}},
        {"tungsten_y925", {1.50, 2.00}, {1.40, 1.60}},
        {"uranium_du", {1.50, 2.00}, {1.40, 1.60}}, // approx.: like tungsten, a bit denser
    };
    for (const Row& r : rows)
        if (k == r.key) return heat ? r.ce : r.ke;
    return {};
}

QuickVerdict quickVerdict(const BuildSpec& spec, std::span<const Material> materials) {
    QuickVerdict q;
    const LibraryItem& p = spec.projectile;
    q.heat = p.shape == ItemShape::Assembly;
    if (spec.layers.empty()) {
        q.note = "Add an armour layer.";
        return q;
    }
    const double theta = spec.obliquity;
    if (theta > 75.0 * 3.14159265358979323846 / 180.0) {
        q.note = "Steeper than 75 degrees: the formulas don't cover it (ricochet is likely - simulate it).";
        return q;
    }

    // What the round defeats, in m of RHA along the shot line.
    if (q.heat) {
        if (!p.isTankEstimate()) {
            q.note = "This HEAT round has no published penetration figure in its file.";
            return q;
        }
        q.capabilityLow = p.estimateLow;
        q.capabilityHigh = p.estimateHigh;
        q.method = "HEAT: the round's published penetration into armour steel";
    } else {
        const Material& pm = materials[static_cast<std::size_t>(spec.projectileMaterial)];
        const bool longRod = p.shape == ItemShape::Rod && rodWorkingLength(p) / p.diameter >= 4.0 &&
                             (pm.key == "tungsten_wha" || pm.key == "tungsten_y925" || pm.key == "uranium_du");
        if (!longRod && p.isTankEstimate()) {
            // Full-calibre shot, APDS...: no formula here, so the round's own published figure.
            q.capabilityLow = p.estimateLow;
            q.capabilityHigh = p.estimateHigh;
            q.method = "The round's published penetration into armour steel (flat plate, close range)";
        } else if (p.shape != ItemShape::Rod || (pm.key != "tungsten_wha" && pm.key != "tungsten_y925" && pm.key != "uranium_du")) {
            q.note = "Instant estimate: only for tungsten or DU long rods, HEAT rounds and rounds with a published figure. Simulate to find out.";
            return q;
        } else if (!longRod) {
            q.note = "Instant estimate: the rod is too short (L/D below 4) for Odermatt's equation. Simulate to find out.";
            return q;
        } else {
            const double lw = rodWorkingLength(p);
            const bool du = p.depletedUranium || pm.key == "uranium_du";
            const double perf = odermattPerforation(lw / p.diameter, du ? kDepletedUraniumDensity : pm.density0, 7850.0,
                                                    kThickRHABrinell, spec.speed, theta,
                                                    du ? PenetratorKind::DepletedUranium : PenetratorKind::Tungsten) * lw;
            q.capabilityLow = perf * (1.0 - 0.035);
            q.capabilityHigh = perf * (1.0 + 0.035);
            q.method = du ? "Long rod: Odermatt's perforation equation (DU, 42 firings, sd 3.5%)"
                          : "Long rod: Odermatt's perforation equation (tungsten, 99 firings, sd 3.3%)";
        }
    }

    // What the armour is worth, in m of RHA along the shot line.
    const double c = std::cos(theta);
    bool gaps = false, section = false;
    for (std::size_t k = 0; k < spec.layers.size(); ++k) {
        const ArmorLayer& l = spec.layers[k];
        gaps = gaps || (k > 0 && l.gapBefore > 0.0);
        if (l.item.shape == ItemShape::Assembly) {
            if (q.heat || !l.item.isTankEstimate()) {
                q.note = q.heat ? "Tank cross-sections only have published figures against long rods, not HEAT. Simulate it."
                                : "This cross-section has no published RHA estimate. Simulate it.";
                q.method.clear();
                return q;
            }
            section = true;
            q.armourLow += l.item.estimateLow;
            q.armourHigh += l.item.estimateHigh;
            continue;
        }
        const Material& m = materials[static_cast<std::size_t>(l.material)];
        const Efficiency e = thicknessEfficiency(m.key, q.heat);
        if (!e.known()) {
            q.note = "No armour-steel equivalent known for " + m.name + ". Simulate it.";
            q.method.clear();
            return q;
        }
        q.armourLow += l.thickness / c * e.low;
        q.armourHigh += l.thickness / c * e.high;
    }

    q.ok = true;
    q.verdict = q.armourHigh < q.capabilityLow ? Verdict::GetsThrough
              : q.armourLow > q.capabilityHigh ? Verdict::Stopped
                                               : Verdict::TooClose;
    std::string left;
    if (gaps) left += " Gaps between layers are not counted.";
    if (section && theta > 0.0) left += " Tank figures are already along the shot line; the angle is not added to them.";
    bool rotated = false;
    for (const Placement& pl : spec.placements) rotated = rotated || pl.angle != 0.0;
    if (rotated) left += " Rotations from the setup view are not counted.";
    q.note = left.empty() ? left : left.substr(1);
    return q;
}

} // namespace armor
