#pragma once
// -----------------------------------------------------------------------------
// QuickVerdict.h - an instant "does it get through?" for a Build-your-own setup,
// from formulas instead of a simulation (milliseconds instead of minutes).
//
// The armour stack is turned into a range of RHA-equivalent thickness along
// the shot line:
//     RHA_i = t_i / cos(theta) * Te_i
// where Te is the material's THICKNESS efficiency vs rolled armour steel (mm
// of RHA per mm of material), a low-high range from public figures, with
// separate values against long rods (KE) and shaped-charge jets (HEAT).
// Tank cross-sections count as their published RHA estimates (vs long rods).
//
// What the round can defeat:
//  - tungsten / DU long rods: Odermatt's perforation equation at the angle
//    (Validation.h), +-1 standard deviation (3.5%);
//  - HEAT rounds: the round's published penetration range.
// The verdict compares the two ranges:
//     armour high < capability low -> gets through,
//     armour low > capability high -> stopped, else too close to call.
//
// Not counted: gaps (spaced armour), NERA/ERA working as a sandwich (each
// layer is counted alone), and rotations made in the setup view.
// -----------------------------------------------------------------------------
#include <span>
#include <string>

#include "armor/Library.h"
#include "armor/Material.h"

namespace armor {

struct Efficiency {
    double low = 0.0, high = 0.0; // mm of RHA per mm of material
    bool known() const { return high > 0.0; }
};

// Thickness efficiency of a material vs RHA, against long rods (heat = false)
// or HEAT jets (heat = true). Unknown materials give {0, 0}.
Efficiency thicknessEfficiency(const std::string& materialKey, bool heat);

enum class Verdict { GetsThrough, TooClose, Stopped };

struct QuickVerdict {
    bool ok = false;        // false: no formula fits this setup; see `note`
    Verdict verdict = Verdict::TooClose;
    bool heat = false;
    double capabilityLow = 0.0, capabilityHigh = 0.0; // m of RHA the round defeats (along the shot line)
    double armourLow = 0.0, armourHigh = 0.0;         // m of RHA the armour is worth (along the shot line)
    std::string method; // which formula
    std::string note;   // why no verdict, or what was left out
};

QuickVerdict quickVerdict(const BuildSpec& spec, std::span<const Material> materials);

} // namespace armor
