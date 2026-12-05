#pragma once
// -----------------------------------------------------------------------------
// Library.h - projectiles and armour as separate building blocks (Stage D).
//
// Library items live in JSON files under library/projectiles and
// library/armor. An item is a SHAPE plus a default material; the user picks
// the material per item, so one "10 mm plate" can be tested in steel,
// aluminium, titanium... A BuildSpec says what to fire at what: one
// projectile, a speed, and any number of armour layers with gaps between them;
// buildScenario() turns it into a ready Scenario (with useful probes), and
// scenarioToJson() saves any scenario as a scenario file.
//
//   { "name": "Steel armour plate, 10 mm", "category": "armor",
//     "description": "...", "material": "steel_rha",
//     "shape": { "type": "plate", "thickness_mm": 10, "width_mm": 60 } }
//   { "name": "Steel ball, 10 mm", "category": "projectile",
//     "material": "steel_rha", "shape": { "type": "sphere", "diameter_mm": 10 },
//     "speed_mps": 500 }
//
// Shapes: "sphere" (diameter_mm), "rod" (length_mm, diameter_mm, optional
// nose_length_mm: a pointed conical nose that is part of the length),
// "plate" (thickness_mm, width_mm = diameter of a round plate in axisymmetric
// mode, height of the slice in plane strain), "assembly" (parts: polygons with
// their own materials - armour cross-sections, or HEAT rounds).
//
// A projectile ASSEMBLY (HEAT / shaped-charge round) is given as the HALF
// profile above its axis (y >= 0, x along the flight, nose at the largest x).
// It is spun round the axis in axisymmetric runs and mirrored in 2D slices.
// A charge can have a contact fuze: "detonation": {"delay_us": d,
// "point_mm": [x, y]} sets it off d us after the round touches the target.
// -----------------------------------------------------------------------------
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include <armor/Material.h>

#include "armor/ScenarioFile.h"

namespace armor {

enum class ItemCategory { Projectile, Armor };
enum class ItemShape { Sphere, Rod, Plate, Assembly };

// One piece of an armour ASSEMBLY: a polygon (2D cross-section, metres; x
// along the shot line with the front at x = 0, y across) with its own
// material. Pieces with the same group (>= 0) are bonded (welded/glued).
struct AssemblyPart {
    std::string name;
    int material = 0;
    int group = -1;
    std::vector<Vec2> points;
    // Projectile charges: contact fuze delay (s, < 0 = none) and where the
    // detonation starts (same frame as points).
    double fuzeDelay = -1.0;
    Vec2 detonationPoint;
    bool liner = false; // shaped-charge liner (see Part::liner)
    double jetTip = 0.0, jetTail = 2000.0, jetFraction = 0.2, jetRadius = 2.5e-3; // see Part::jetTip
};

struct LibraryItem {
    std::string name;
    std::string description;
    std::string file; // file name it came from
    ItemCategory category = ItemCategory::Projectile;
    ItemShape shape = ItemShape::Sphere;
    int material = 0;        // default material (index)
    double diameter = 0.0;   // m (sphere, rod)
    double length = 0.0;     // m (rod)
    double thickness = 0.0;  // m (plate)
    double width = 0.0;      // m (plate)
    double speed = 0.0;      // m/s, suggested (projectiles)
    double noseLength = 0.0; // m (rod): conical nose, part of `length`
    // The real round is depleted uranium (the simulation uses the item's
    // material; the tank check uses DU density and Odermatt's DU constants).
    bool depletedUranium = false;
    // Armour standing in for a real tank's front: published estimates of its
    // protection against long rods, in mm of armour steel (RHA equivalent).
    // (Projectiles: published penetration into armour steel, e.g. of a HEAT round.)
    double estimateLow = 0.0, estimateHigh = 0.0; // m; 0 = not a tank estimate
    bool isTankEstimate() const { return estimateHigh > 0.0; }
    // A projectile assembly with a liner is a shaped charge (HEAT); one without is a
    // kinetic shell built from its parts (body, caps, filler, fuze).
    bool isShapedCharge() const {
        for (const AssemblyPart& a : parts)
            if (a.liner) return true;
        return false;
    }
    // Assembly: a cross-section made of several pieces (always simulated as a
    // 2D slice). thickness/width are its bounding box.
    std::vector<AssemblyPart> parts;
    // Named spots to fire at (a hull front's upper and lower plate): where the
    // first piece's front face is (same frame as parts, front at x = 0), and
    // the protection estimate there (m, RHA; 0 = none).
    struct Aim {
        std::string name;
        Vec2 point;
        double estimateLow = 0.0, estimateHigh = 0.0;
    };
    std::vector<Aim> aims;
};

// Volume of a projectile item (m^3), counting a rod's conical nose (an
// assembly: all its pieces spun round the axis).
double projectileVolume(const LibraryItem& p);
// Mass (kg): material density x volume, or each piece's own for an assembly.
double projectileMass(const LibraryItem& p, int material, std::span<const Material> materials);
// A rod's working length for long-rod formulas: a cone counts a third of its
// length (equal volume).
double rodWorkingLength(const LibraryItem& p);

LibraryItem parseLibraryItem(const std::string& json, std::span<const Material> materials,
                             const std::string& sourceName = "item");

// The tank catalogue (library/tanks.json) behind the app's "Tank vs tank"
// picker: tanks by era, the armour sections and rounds they use (library file
// names) and short texts about them for people.
struct TankRound {
    std::string file;        // library/projectiles file
    std::string type;        // e.g. "APFSDS - fin-stabilised dart"
    std::string core;        // what does the work, e.g. "Tungsten alloy rod"
    std::string penetration; // published figure, as text
    std::string about;
};
struct Tank {
    std::string name, nation, years, about;
    int era = 0;                      // index into TankCatalog::eras
    std::string hullFile, turretFile; // library/armor files ("" = none)
    std::vector<TankRound> rounds;
};
struct TankCatalog {
    std::vector<std::string> eras;
    std::vector<Tank> tanks;
};
// Throws ScenarioFileError on a malformed file.
TankCatalog parseTankCatalog(const std::string& json, const std::string& sourceName = "tanks.json");

struct Library {
    std::vector<LibraryItem> projectiles;
    std::vector<LibraryItem> armor;
    TankCatalog tanks;               // <root>/tanks.json, if there
    std::vector<std::string> errors; // files that could not be read (skipped)
};

// Reads <root>/projectiles/*.json and <root>/armor/*.json (sorted by name), and <root>/tanks.json.
Library loadLibrary(const std::filesystem::path& root, std::span<const Material> materials);

struct ArmorLayer {
    LibraryItem item;
    int material = 0;
    double thickness = 0.0; // m (starts as the item's)
    double gapBefore = 0.0; // m, empty space in front of this layer (0 for the first)
    // Glued to the next layer (only if that one has no gap): the two act as one
    // bonded body, carrying tension and shear across the joint. Real ceramic
    // armour is glued to its backing; loose, the joint reflects the impact wave
    // as tension and the tile cracks from the back almost at once.
    bool bondedToNext = false;
    // Held by the tank: edges far from the shot are held (see MountZone).
    bool held = false;
};

// Where the user moved something in the setup view: an offset and a rotation
// about the item's own centre. Index 0 = projectile, k + 1 = layer k.
struct Placement {
    double dx = 0.0, dy = 0.0; // m
    double angle = 0.0;        // rad, counter-clockwise
    bool moved() const { return dx != 0.0 || dy != 0.0 || angle != 0.0; }
};

struct BuildSpec {
    LibraryItem projectile;
    int projectileMaterial = 0;
    double speed = 500.0;          // m/s
    std::vector<ArmorLayer> layers;
    double obliquity = 0.0;        // rad; 0 = straight on (axisymmetric), else plane strain
    double spacing = 0.5e-3;       // m
    double endTime = 50e-6;        // s
    std::vector<Placement> placements; // optional, see Placement
    // ROUND EFFECTIVENESS (0..1, 1 = real): an openly artificial correction for
    // 2D slices of tank armour. The strike speed is lowered so the round
    // penetrates this fraction of what it really would (Odermatt's speed
    // dependence, see effectiveSpeed). See README "Round effectiveness".
    double roundEffectiveness = 1.0;
};

// The strike speed at which a long rod of density rhoProjectile penetrates the
// fraction `effectiveness` of what it does at `speed` (m/s), from the speed
// term of Odermatt's perforation equation, exp(-s^2/v^2), s^2 = (c0 + c1 BHN)
// BHN / rho (tungsten constants, armour plate 260 BHN):
//   v' = s / sqrt(s^2/v^2 - ln(effectiveness)).
double effectiveSpeed(double speed, double rhoProjectile, double effectiveness);

// True when the setup cannot be simulated as round bodies on an axis (angled
// plates, moved/rotated items, or an assembly): it becomes a 2D slice.
bool needsSlice(const BuildSpec& spec);

// Sensible spacing and duration for a spec (see Library.cpp for the rules).
double suggestSpacing(const BuildSpec& spec);
double suggestEndTime(const BuildSpec& spec);

// The scenario, with two probes: the projectile's tail and the back face of
// the last layer.
ScenarioFile buildScenario(const BuildSpec& spec, std::span<const Material> materials);

// Any scenario as scenario-file JSON (shapes written as rect / disc).
std::string scenarioToJson(const ScenarioFile& file, std::span<const Material> materials);

} // namespace armor
