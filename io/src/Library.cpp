#include "armor/Library.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <initializer_list>
#include <sstream>

#include <nlohmann/json.hpp>

namespace armor {

namespace {

using json = nlohmann::json;
constexpr double kMm = 1e-3;

struct ItemReader {
    std::string source;
    [[noreturn]] void fail(const std::string& path, const std::string& what) const {
        throw ScenarioFileError(source + ": " + path + ": " + what);
    }
    void onlyKeys(const json& obj, const std::string& path, std::initializer_list<const char*> allowed) const {
        if (!obj.is_object()) fail(path, "expected an object { ... }");
        for (auto it = obj.begin(); it != obj.end(); ++it) {
            bool ok = false;
            for (const char* a : allowed) ok = ok || it.key() == a;
            if (!ok) fail(path + "." + it.key(), "unknown key");
        }
    }
    const json& need(const json& obj, const std::string& path, const char* key) const {
        if (!obj.contains(key)) fail(path, std::string("missing \"") + key + "\"");
        return obj.at(key);
    }
    double positive(const json& v, const std::string& path) const {
        if (!v.is_number() || !(v.get<double>() > 0.0)) fail(path, "expected a positive number");
        return v.get<double>();
    }
    double number(const json& v, const std::string& path) const {
        if (!v.is_number()) fail(path, "expected a number");
        return v.get<double>();
    }
    std::string text(const json& v, const std::string& path) const {
        if (!v.is_string()) fail(path, "expected a string");
        return v.get<std::string>();
    }
};

std::vector<std::filesystem::path> jsonFiles(const std::filesystem::path& dir) {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return files;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec))
        if (e.path().extension() == ".json") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    return files;
}

std::string readFile(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) throw ScenarioFileError(p.string() + ": cannot open the file");
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// Half-height of the projectile across the shot line (its "radius").
double projectileHalfHeight(const LibraryItem& p) { return 0.5 * p.diameter; }
double projectileLength(const LibraryItem& p) { return p.shape == ItemShape::Sphere ? p.diameter : p.length; }

} // namespace

double effectiveSpeed(double speed, double rhoProjectile, double effectiveness) {
    if (effectiveness >= 1.0 || effectiveness <= 0.0 || speed <= 0.0) return speed;
    const double bhn = 260.0;
    const double s2 = (134.5 - 0.148 * bhn) * bhn / rhoProjectile; // (km/s)^2
    const double v = speed / 1000.0;
    return 1000.0 * std::sqrt(s2 / (s2 / (v * v) - std::log(effectiveness)));
}

namespace {
// Volume of a half-profile polygon spun round the x axis (Pappus): 2 pi |int y dA|.
double revolvedVolume(const std::vector<Vec2>& q) {
    double s = 0.0;
    for (std::size_t i = 0; i < q.size(); ++i) {
        const Vec2 a = q[i], b = q[(i + 1) % q.size()];
        s += (a.x * b.y - b.x * a.y) * (a.y + b.y);
    }
    return 2.0 * 3.14159265358979323846 * std::abs(s) / 6.0;
}
double polygonArea(const std::vector<Vec2>& q) {
    double s = 0.0;
    for (std::size_t i = 0; i < q.size(); ++i) s += q[i].x * q[(i + 1) % q.size()].y - q[(i + 1) % q.size()].x * q[i].y;
    return 0.5 * std::abs(s);
}
double polygonPerimeter(const std::vector<Vec2>& q) {
    double s = 0.0;
    for (std::size_t i = 0; i < q.size(); ++i) s += length(q[(i + 1) % q.size()] - q[i]);
    return s;
}
} // namespace

double projectileMass(const LibraryItem& p, int material, std::span<const Material> materials) {
    if (p.shape != ItemShape::Assembly) return materials[static_cast<std::size_t>(material)].density0 * projectileVolume(p);
    double m = 0.0;
    for (const AssemblyPart& a : p.parts) m += materials[static_cast<std::size_t>(a.material)].density0 * revolvedVolume(a.points);
    return m;
}

double projectileVolume(const LibraryItem& p) {
    if (p.shape == ItemShape::Assembly) {
        double v = 0.0;
        for (const AssemblyPart& a : p.parts) v += revolvedVolume(a.points);
        return v;
    }
    const double r = 0.5 * p.diameter, pi = 3.14159265358979323846;
    if (p.shape != ItemShape::Rod) return 4.0 / 3.0 * pi * r * r * r;
    return pi * r * r * (p.length - p.noseLength + p.noseLength / 3.0);
}

double rodWorkingLength(const LibraryItem& p) { return p.length - p.noseLength * (2.0 / 3.0); }

LibraryItem parseLibraryItem(const std::string& text, std::span<const Material> materials, const std::string& sourceName) {
    const ItemReader rd{sourceName};
    json root;
    try {
        root = json::parse(text, nullptr, true, /*ignore_comments=*/true);
    } catch (const json::parse_error& e) {
        throw ScenarioFileError(sourceName + ": not valid JSON: " + e.what());
    }
    rd.onlyKeys(root, "$", {"name", "category", "description", "material", "shape", "speed_mps", "estimate_range_mm", "depleted_uranium", "aims"});
    LibraryItem item;
    double aimShift = 0.0; // how far an armour assembly was moved to put its front at x = 0
    item.file = sourceName;
    item.name = rd.text(rd.need(root, "$", "name"), "$.name");
    if (root.contains("description")) item.description = rd.text(root["description"], "$.description");
    const std::string cat = rd.text(rd.need(root, "$", "category"), "$.category");
    if (cat == "projectile") item.category = ItemCategory::Projectile;
    else if (cat == "armor") item.category = ItemCategory::Armor;
    else rd.fail("$.category", "expected \"projectile\" or \"armor\"");
    const std::string mat = rd.text(rd.need(root, "$", "material"), "$.material");
    item.material = findMaterial(materials, mat);
    if (item.material < 0) rd.fail("$.material", "unknown material \"" + mat + "\"");
    const json& s = rd.need(root, "$", "shape");
    const std::string type = rd.text(rd.need(s, "$.shape", "type"), "$.shape.type");
    if (type == "sphere") {
        rd.onlyKeys(s, "$.shape", {"type", "diameter_mm"});
        item.shape = ItemShape::Sphere;
        item.diameter = rd.positive(rd.need(s, "$.shape", "diameter_mm"), "$.shape.diameter_mm") * kMm;
    } else if (type == "rod") {
        rd.onlyKeys(s, "$.shape", {"type", "length_mm", "diameter_mm", "nose_length_mm"});
        item.shape = ItemShape::Rod;
        item.length = rd.positive(rd.need(s, "$.shape", "length_mm"), "$.shape.length_mm") * kMm;
        item.diameter = rd.positive(rd.need(s, "$.shape", "diameter_mm"), "$.shape.diameter_mm") * kMm;
        if (s.contains("nose_length_mm")) {
            item.noseLength = rd.positive(s["nose_length_mm"], "$.shape.nose_length_mm") * kMm;
            if (item.noseLength >= item.length) rd.fail("$.shape.nose_length_mm", "the nose must be shorter than the rod");
        }
    } else if (type == "plate") {
        rd.onlyKeys(s, "$.shape", {"type", "thickness_mm", "width_mm"});
        item.shape = ItemShape::Plate;
        item.thickness = rd.positive(rd.need(s, "$.shape", "thickness_mm"), "$.shape.thickness_mm") * kMm;
        item.width = rd.positive(rd.need(s, "$.shape", "width_mm"), "$.shape.width_mm") * kMm;
    } else if (type == "assembly") {
        rd.onlyKeys(s, "$.shape", {"type", "parts"});
        item.shape = ItemShape::Assembly;
        const json& parts = rd.need(s, "$.shape", "parts");
        if (!parts.is_array() || parts.empty()) rd.fail("$.shape.parts", "expected a list of pieces");
        double x0 = 1e300, x1 = -1e300, y0 = 1e300, y1 = -1e300;
        for (std::size_t k = 0; k < parts.size(); ++k) {
            const std::string path = "$.shape.parts[" + std::to_string(k) + "]";
            const json& pj = parts[k];
            rd.onlyKeys(pj, path, {"name", "material", "points_mm", "group", "detonation", "liner", "jet"});
            AssemblyPart part;
            part.name = rd.text(rd.need(pj, path, "name"), path + ".name");
            const std::string pm = rd.text(rd.need(pj, path, "material"), path + ".material");
            part.material = findMaterial(materials, pm);
            if (part.material < 0) rd.fail(path + ".material", "unknown material \"" + pm + "\"");
            if (pj.contains("group")) {
                if (!pj["group"].is_number_integer()) rd.fail(path + ".group", "expected a whole number");
                part.group = pj["group"].get<int>();
            }
            const json& pts = rd.need(pj, path, "points_mm");
            if (!pts.is_array() || pts.size() < 3) rd.fail(path + ".points_mm", "expected at least 3 [x, y] points");
            for (std::size_t q = 0; q < pts.size(); ++q) {
                const json& pt = pts[q];
                if (!pt.is_array() || pt.size() != 2 || !pt[0].is_number() || !pt[1].is_number())
                    rd.fail(path + ".points_mm", "expected [x, y] pairs");
                const Vec2 v{pt[0].get<double>() * kMm, pt[1].get<double>() * kMm};
                x0 = std::min(x0, v.x); x1 = std::max(x1, v.x);
                y0 = std::min(y0, v.y); y1 = std::max(y1, v.y);
                part.points.push_back(v);
            }
            if (pj.contains("detonation")) {
                if (item.category != ItemCategory::Projectile) rd.fail(path + ".detonation", "only a projectile's charge has a fuze");
                const json& dj = pj["detonation"];
                rd.onlyKeys(dj, path + ".detonation", {"delay_us", "point_mm"});
                const json& dp = rd.need(dj, path + ".detonation", "point_mm");
                if (!dp.is_array() || dp.size() != 2 || !dp[0].is_number() || !dp[1].is_number())
                    rd.fail(path + ".detonation.point_mm", "expected [x, y]");
                part.fuzeDelay = dj.contains("delay_us") ? rd.number(dj["delay_us"], path + ".detonation.delay_us") * 1e-6 : 0.0;
                if (part.fuzeDelay < 0.0) rd.fail(path + ".detonation.delay_us", "expected 0 or more");
                part.detonationPoint = {dp[0].get<double>() * kMm, dp[1].get<double>() * kMm};
            }
            if (pj.contains("liner")) {
                if (!pj["liner"].is_boolean()) rd.fail(path + ".liner", "expected true or false");
                part.liner = pj["liner"].get<bool>();
            }
            if (pj.contains("jet")) {
                const json& jj = pj["jet"];
                rd.onlyKeys(jj, path + ".jet", {"tip_mps", "tail_mps", "mass_fraction", "radius_mm"});
                part.jetTip = rd.positive(rd.need(jj, path + ".jet", "tip_mps"), path + ".jet.tip_mps");
                if (jj.contains("tail_mps")) part.jetTail = rd.positive(jj["tail_mps"], path + ".jet.tail_mps");
                if (jj.contains("mass_fraction")) part.jetFraction = rd.positive(jj["mass_fraction"], path + ".jet.mass_fraction");
                if (jj.contains("radius_mm")) part.jetRadius = rd.positive(jj["radius_mm"], path + ".jet.radius_mm") * kMm;
            }
            item.parts.push_back(std::move(part));
        }
        if (item.category == ItemCategory::Projectile) {
            // HEAT round: half profile above the axis, nose moved to x = 0.
            if (y0 < -1e-9) rd.fail("$.shape.parts", "a projectile assembly is the half profile above the axis (y >= 0)");
            for (AssemblyPart& part : item.parts) {
                for (Vec2& v : part.points) v.x -= x1;
                part.detonationPoint.x -= x1;
            }
            item.diameter = 2.0 * y1;
            item.length = x1 - x0;
        } else {
            for (AssemblyPart& part : item.parts)
                for (Vec2& v : part.points) v.x -= x0; // front at x = 0
            aimShift = x0;
            item.thickness = x1 - x0;
            item.width = y1 - y0;
        }
    } else {
        rd.fail("$.shape.type", "unknown shape \"" + type + "\" (sphere, rod, plate, assembly)");
    }
    if (item.category == ItemCategory::Projectile && item.shape == ItemShape::Plate)
        rd.fail("$.shape.type", "a projectile must be a sphere, a rod or an assembly (HEAT round)");
    if (item.category == ItemCategory::Armor && item.shape != ItemShape::Plate && item.shape != ItemShape::Assembly)
        rd.fail("$.shape.type", "armour must be a plate or an assembly");
    if (root.contains("speed_mps")) item.speed = rd.positive(root["speed_mps"], "$.speed_mps");
    if (root.contains("depleted_uranium")) {
        if (!root["depleted_uranium"].is_boolean()) rd.fail("$.depleted_uranium", "expected true or false");
        item.depletedUranium = root["depleted_uranium"].get<bool>();
    }
    auto range = [&](const json& e, const std::string& path, double& lo, double& hi) {
        if (!e.is_array() || e.size() != 2 || !e[0].is_number() || !e[1].is_number() ||
            e[0].get<double>() <= 0 || e[1].get<double>() < e[0].get<double>())
            rd.fail(path, "expected [low, high] in mm with 0 < low <= high");
        lo = e[0].get<double>() * kMm;
        hi = e[1].get<double>() * kMm;
    };
    if (root.contains("estimate_range_mm"))
        range(root["estimate_range_mm"], "$.estimate_range_mm", item.estimateLow, item.estimateHigh);
    if (root.contains("aims")) {
        const json& aims = root["aims"];
        if (item.shape != ItemShape::Assembly || item.category != ItemCategory::Armor || !aims.is_array())
            rd.fail("$.aims", "only an armour assembly has aims (a list)");
        for (std::size_t k = 0; k < aims.size(); ++k) {
            const std::string path = "$.aims[" + std::to_string(k) + "]";
            rd.onlyKeys(aims[k], path, {"name", "point_mm", "estimate_range_mm"});
            LibraryItem::Aim a;
            a.name = rd.text(rd.need(aims[k], path, "name"), path + ".name");
            const json& pt = rd.need(aims[k], path, "point_mm");
            if (!pt.is_array() || pt.size() != 2 || !pt[0].is_number() || !pt[1].is_number())
                rd.fail(path + ".point_mm", "expected [x, y]");
            a.point = {pt[0].get<double>() * kMm - aimShift, pt[1].get<double>() * kMm}; // same shift as the parts
            if (aims[k].contains("estimate_range_mm"))
                range(aims[k]["estimate_range_mm"], path + ".estimate_range_mm", a.estimateLow, a.estimateHigh);
            item.aims.push_back(a);
        }
    }
    return item;
}

TankCatalog parseTankCatalog(const std::string& text, const std::string& sourceName) {
    const ItemReader rd{sourceName};
    json root;
    try {
        root = json::parse(text, nullptr, true, /*ignore_comments=*/true);
    } catch (const json::parse_error& e) {
        throw ScenarioFileError(sourceName + ": not valid JSON: " + e.what());
    }
    rd.onlyKeys(root, "$", {"eras", "tanks"});
    TankCatalog cat;
    for (const json& e : rd.need(root, "$", "eras")) cat.eras.push_back(rd.text(e, "$.eras"));
    const json& tanks = rd.need(root, "$", "tanks");
    if (!tanks.is_array()) rd.fail("$.tanks", "expected a list");
    auto opt = [&](const json& o, const char* key, const std::string& path) {
        return o.contains(key) ? rd.text(o[key], path + "." + key) : std::string();
    };
    for (std::size_t k = 0; k < tanks.size(); ++k) {
        const std::string path = "$.tanks[" + std::to_string(k) + "]";
        const json& tj = tanks[k];
        rd.onlyKeys(tj, path, {"name", "nation", "years", "era", "about", "hull", "turret", "rounds"});
        Tank t;
        t.name = rd.text(rd.need(tj, path, "name"), path + ".name");
        t.nation = opt(tj, "nation", path);
        t.years = opt(tj, "years", path);
        t.about = opt(tj, "about", path);
        t.hullFile = opt(tj, "hull", path);
        t.turretFile = opt(tj, "turret", path);
        const json& era = rd.need(tj, path, "era");
        if (!era.is_number_integer() || era.get<int>() < 0 || era.get<std::size_t>() >= cat.eras.size())
            rd.fail(path + ".era", "expected an index into eras");
        t.era = era.get<int>();
        if (tj.contains("rounds")) {
            for (std::size_t r = 0; r < tj["rounds"].size(); ++r) {
                const std::string rp = path + ".rounds[" + std::to_string(r) + "]";
                const json& rj = tj["rounds"][r];
                rd.onlyKeys(rj, rp, {"file", "type", "core", "penetration", "about"});
                t.rounds.push_back({rd.text(rd.need(rj, rp, "file"), rp + ".file"), opt(rj, "type", rp), opt(rj, "core", rp),
                                    opt(rj, "penetration", rp), opt(rj, "about", rp)});
            }
        }
        cat.tanks.push_back(std::move(t));
    }
    return cat;
}

Library loadLibrary(const std::filesystem::path& root, std::span<const Material> materials) {
    Library lib;
    auto load = [&](const std::filesystem::path& dir, std::vector<LibraryItem>& out, ItemCategory want) {
        for (const auto& path : jsonFiles(dir)) {
            try {
                LibraryItem item = parseLibraryItem(readFile(path), materials, path.filename().string());
                if (item.category != want)
                    throw ScenarioFileError(path.filename().string() + ": category does not match its folder");
                out.push_back(std::move(item));
            } catch (const ScenarioFileError& e) {
                lib.errors.push_back(e.what());
            }
        }
    };
    load(root / "projectiles", lib.projectiles, ItemCategory::Projectile);
    load(root / "armor", lib.armor, ItemCategory::Armor);
    if (std::filesystem::exists(root / "tanks.json")) {
        try {
            lib.tanks = parseTankCatalog(readFile(root / "tanks.json"));
        } catch (const ScenarioFileError& e) {
            lib.errors.push_back(e.what());
        }
    }
    return lib;
}

// Spacing: fine enough to resolve the smallest feature (1/20 of the
// projectile diameter, 1/8 of the thinnest layer), coarse enough to keep the
// run near 40,000 particles at most; then rounded to 0.01 mm.
double suggestSpacing(const BuildSpec& spec) {
    const bool axi = spec.obliquity == 0.0;
    double feature = spec.projectile.diameter / 20.0;
    double area = 0.0; // cross-section area in the simulated half/slice
    const double r = projectileHalfHeight(spec.projectile);
    if (spec.projectile.shape == ItemShape::Assembly) {
        // HEAT round: resolve its thinnest piece (the liner) with ~3 particles.
        feature = 1e9;
        for (const AssemblyPart& a : spec.projectile.parts) {
            const double ap = polygonArea(a.points);
            feature = std::min(feature, 2.0 * ap / std::max(polygonPerimeter(a.points), 1e-12) / 3.0);
            area += ap * (axi ? 1.0 : 2.0);
        }
    } else {
        area += spec.projectile.shape == ItemShape::Rod ? spec.projectile.length * (axi ? r : 2 * r)
                                                         : 3.14159265 * r * r * (axi ? 0.5 : 1.0);
    }
    for (const ArmorLayer& l : spec.layers) {
        feature = std::min(feature, l.thickness / 8.0);
        area += l.thickness * (axi ? 0.5 : 1.0) * l.item.width;
    }
    const double budget = std::sqrt(area / 40000.0);
    double s = std::clamp(std::max(feature, budget), 0.05e-3, 2.0e-3);
    return std::round(s / 1e-5) * 1e-5;
}

// Duration: the projectile travels through the whole stack and its own
// length 1.5 times over at its initial speed (it slows down, so most of the
// action is covered), plus 5 us; 5 .. 1500 us (full-size tank rods into
// tank-front blocks take over a millisecond).
double suggestEndTime(const BuildSpec& spec) {
    double distance = projectileLength(spec.projectile);
    const double c = std::cos(spec.obliquity);
    for (std::size_t k = 0; k < spec.layers.size(); ++k)
        distance += (spec.layers[k].thickness + (k ? spec.layers[k].gapBefore : 0.0)) / c;
    double speed = spec.speed, extra = 5e-6;
    if (spec.projectile.isShapedCharge()) {
        // HEAT: the jet does the work (~3 km/s on average through armour),
        // after the fuze delays and ~30 us for the liner to collapse.
        speed = std::max(speed, 3000.0);
        for (const AssemblyPart& a : spec.projectile.parts) extra = std::max(extra, a.fuzeDelay + 30e-6);
    } else {
        // A shell with a delay fuze: run on until its filler has gone off (the burst behind the plate).
        for (const AssemblyPart& a : spec.projectile.parts) extra = std::max(extra, a.fuzeDelay + 100e-6);
    }
    const double t = 1.5 * distance / std::max(speed, 1.0) + extra;
    // Cap at 1.5 ms, but never cut off a fuzed filler before it has gone off.
    return std::round(std::clamp(t, 5e-6, std::max(1500e-6, extra + 100e-6)) / 1e-6) * 1e-6;
}

bool needsSlice(const BuildSpec& spec) {
    if (spec.obliquity != 0.0) return true;
    for (const Placement& p : spec.placements)
        if (p.moved()) return true;
    for (const ArmorLayer& l : spec.layers)
        if (l.item.shape == ItemShape::Assembly) return true;
    return false;
}

ScenarioFile buildScenario(const BuildSpec& spec, std::span<const Material> materials) {
    if (spec.layers.empty()) throw ScenarioFileError("builder: add at least one armour layer");
    ScenarioFile out;
    Scenario& s = out.scenario;
    const bool axi = !needsSlice(spec);
    const double theta = spec.obliquity;
    const double c = std::cos(theta), tn = std::tan(theta);
    s.mode = axi ? GeometryMode::Axisymmetric : GeometryMode::PlaneStrain;
    s.dx = spec.spacing;
    s.endTime = spec.endTime;
    const double gap0 = spec.spacing; // keeps the projectile one spacing clear at t = 0

    // Armour stack along the shot line (y = 0), plates parallel. Along the
    // line a plate tilted by theta is T / cos(theta) thick.
    double x = 0.0;
    double firstCentre = 0.0, lastBack = 0.0;
    int group = -1, nextGroup = 0;
    bool gluedToPrevious = false;
    std::vector<std::pair<std::size_t, std::size_t>> layerParts; // [first, end) in s.parts (before the projectile)
    for (std::size_t k = 0; k < spec.layers.size(); ++k) {
        const ArmorLayer& l = spec.layers[k];
        const std::size_t firstPart = s.parts.size();
        if (l.item.shape == ItemShape::Assembly) {
            // A cross-section of several pieces: placed with its front at x,
            // tilted by the plate angle about its centre on the shot line.
            if (k > 0) x += l.gapBefore / c;
            const double cx = x + 0.5 * l.item.thickness;
            if (k == 0) firstCentre = cx;
            std::vector<std::pair<int, int>> groupMap;
            for (const AssemblyPart& ap : l.item.parts) {
                Part part;
                part.name = "Layer " + std::to_string(k + 1) + ": " + ap.name;
                part.material = ap.material;
                if (ap.group >= 0) {
                    auto it = std::find_if(groupMap.begin(), groupMap.end(), [&](auto& g) { return g.first == ap.group; });
                    if (it == groupMap.end()) {
                        groupMap.push_back({ap.group, nextGroup++});
                        it = groupMap.end() - 1;
                    }
                    part.contactGroup = it->second;
                }
                PolygonShape poly;
                for (const Vec2& v : ap.points) poly.points.push_back({x + v.x, v.y});
                part.shape = theta != 0.0 ? transformShape(poly, {cx, 0.0}, theta, {0.0, 0.0}) : Shape{poly};
                part.held = l.held;
                s.parts.push_back(part);
            }
            x += l.item.thickness;
            lastBack = x;
            gluedToPrevious = false;
            layerParts.push_back({firstPart, s.parts.size()});
            continue;
        }
        // Glued layers share a contact group (one bonded body).
        const bool gluedToNext = l.bondedToNext && k + 1 < spec.layers.size() && spec.layers[k + 1].gapBefore <= 0.0 &&
                                 spec.layers[k + 1].item.shape != ItemShape::Assembly;
        if (!gluedToPrevious) group = gluedToNext ? nextGroup++ : -1;
        if (k > 0) x += l.gapBefore / c;
        const double alongLine = l.thickness / c;
        const double cx = x + 0.5 * alongLine;
        if (k == 0) firstCentre = cx;
        Part part;
        part.name = "Layer " + std::to_string(k + 1) + ": " + l.item.name;
        part.material = l.material;
        part.contactGroup = group;
        part.held = l.held;
        gluedToPrevious = gluedToNext;
        if (axi) part.shape = RectShape{{cx, 0.25 * l.item.width}, {0.5 * l.thickness, 0.25 * l.item.width}, 0.0};
        else part.shape = RectShape{{cx, 0.0}, {0.5 * l.thickness, 0.5 * l.item.width}, theta};
        s.parts.push_back(part);
        x += alongLine;
        lastBack = x;
        layerParts.push_back({firstPart, s.parts.size()});
    }

    // Projectile: its nose just clear of the first plate's front face where it
    // will hit. A plate tilted by theta has its front face at
    // x = cx − T/(2cos θ) − y tan θ, nearest at the top of the projectile.
    const LibraryItem& p = spec.projectile;
    const double r = projectileHalfHeight(p);
    const double faceAtTop = firstCentre - 0.5 * spec.layers[0].thickness / c - r * tn;
    const double nose = std::min(0.0, faceAtTop) - gap0;
    Part proj;
    proj.name = p.name;
    proj.material = spec.projectileMaterial;
    proj.velocity = {effectiveSpeed(spec.speed, materials[static_cast<std::size_t>(spec.projectileMaterial)].density0,
                                    spec.roundEffectiveness), 0.0};
    double tail = nose;
    std::vector<Part> projParts;
    if (p.shape == ItemShape::Assembly) {
        // HEAT round: each piece of the half profile; in a slice also its mirror
        // image below the axis, bonded to it (one body per piece, so the
        // explosive can push the liner but not pull it).
        if (p.isShapedCharge()) proj.velocity = {spec.speed, 0.0}; // the jet's speed does not come from the flight speed
        tail = nose - p.length;
        for (const AssemblyPart& ap : p.parts) {
            Part part;
            part.name = p.name + ": " + ap.name;
            part.material = ap.material;
            part.velocity = proj.velocity;
            part.liner = ap.liner;
            part.jetTip = ap.jetTip;
            part.jetTail = ap.jetTail;
            part.jetFraction = ap.jetFraction;
            part.jetRadius = ap.jetRadius;
            PolygonShape upper, lower;
            for (const Vec2& v : ap.points) {
                upper.points.push_back({nose + v.x, v.y});
                lower.points.push_back({nose + v.x, -v.y});
            }
            if (ap.fuzeDelay >= 0.0) {
                part.fuzeDelay = ap.fuzeDelay;
                part.detonationPoint = {nose + ap.detonationPoint.x, ap.detonationPoint.y};
            }
            part.shape = upper;
            if (!axi) part.contactGroup = nextGroup++;
            projParts.push_back(part);
            if (!axi) {
                part.shape = lower;
                part.detonationPoint.y = -part.detonationPoint.y;
                projParts.push_back(part);
            }
        }
    } else if (p.shape == ItemShape::Rod) {
        tail = nose - p.length;
        if (p.noseLength > 0.0) { // pointed nose: cylinder + cone as one polygon
            const double shoulder = nose - p.noseLength;
            if (axi) proj.shape = PolygonShape{{{tail, 0.0}, {tail, r}, {shoulder, r}, {nose, 0.0}}};
            else proj.shape = PolygonShape{{{tail, -r}, {tail, r}, {shoulder, r}, {nose, 0.0}, {shoulder, -r}}};
        } else if (axi) {
            proj.shape = RectShape{{nose - 0.5 * p.length, 0.5 * r}, {0.5 * p.length, 0.5 * r}, 0.0};
        } else {
            proj.shape = RectShape{{nose - 0.5 * p.length, 0.0}, {0.5 * p.length, r}, 0.0};
        }
    } else {
        tail = nose - 2.0 * r;
        proj.shape = DiscShape{{nose - r, 0.0}, r};
    }
    // The projectile first: where shapes overlap, the earlier part wins.
    if (projParts.empty()) projParts.push_back(proj);
    const std::size_t nProj = projParts.size();
    s.parts.insert(s.parts.begin(), projParts.begin(), projParts.end());

    s.name = p.name + " -> " + spec.layers[0].item.name + (spec.layers.size() > 1 ? " (+ more layers)" : "");
    char buf[160];
    std::snprintf(buf, sizeof buf, "%.0f m/s%s, %zu layer(s).", spec.speed,
                  axi ? ", straight on (axisymmetric)" : ", oblique (plane-strain slice)", spec.layers.size());
    out.description = std::string("Built in the app: ") + p.name + " at " + buf;
    if (p.isShapedCharge())
        out.description += " Shaped charge: the fuze fires it when the round touches the target.";
    else if (spec.roundEffectiveness < 1.0) {
        char eff[160];
        std::snprintf(eff, sizeof eff, " Round effectiveness %.0f%%: strike speed lowered to %.0f m/s (artificial 2D correction).",
                      100.0 * spec.roundEffectiveness, proj.velocity.x);
        out.description += eff;
    }

    const double py = axi ? 0.5 * spec.spacing : 0.0;
    Vec2 tailProbe{tail + 0.5 * spec.spacing, py}, backProbe{lastBack - 0.5 * spec.spacing, py};

    // Free placement (setup view): move/rotate each item about its own centre.
    auto place = [&](std::size_t first, std::size_t end, const Placement& pl, Vec2* probe, bool projectile) {
        if (!pl.moved() || first >= end) return;
        Vec2 lo{1e300, 1e300}, hi{-1e300, -1e300};
        for (std::size_t i = first; i < end; ++i) {
            const ShapeBox b = shapeBounds(s.parts[i].shape);
            lo = {std::min(lo.x, b.min.x), std::min(lo.y, b.min.y)};
            hi = {std::max(hi.x, b.max.x), std::max(hi.y, b.max.y)};
        }
        const Vec2 pivot = (lo + hi) * 0.5;
        const Vec2 offset{pl.dx, pl.dy};
        for (std::size_t i = first; i < end; ++i) {
            s.parts[i].shape = transformShape(s.parts[i].shape, pivot, pl.angle, offset);
            if (projectile) s.parts[i].velocity = rotate(s.parts[i].velocity, pl.angle);
        }
        if (probe) *probe = pivot + rotate(*probe - pivot, pl.angle) + offset;
    };
    if (!spec.placements.empty()) place(0, nProj, spec.placements[0], &tailProbe, true);
    for (std::size_t k = 0; k < layerParts.size() && k + 1 < spec.placements.size(); ++k)
        place(layerParts[k].first + nProj, layerParts[k].second + nProj, spec.placements[k + 1],
              k + 1 == layerParts.size() ? &backProbe : nullptr, false);

    out.probes.push_back({"projectile tail", tailProbe, {ProbeQuantity::PositionX, ProbeQuantity::VelocityX}});
    out.probes.push_back({"back of last layer", backProbe, {ProbeQuantity::VelocityX, ProbeQuantity::Damage}});
    out.probeInterval = spec.endTime / 600.0;
    (void)materials;
    return out;
}

std::string scenarioToJson(const ScenarioFile& file, std::span<const Material> materials) {
    const Scenario& s = file.scenario;
    auto mm = [](double v) { return std::round(v * 1e3 * 1e6) / 1e6; }; // m -> mm, 6 decimals
    json root = json::object();
    root["name"] = s.name;
    if (!file.description.empty()) root["description"] = file.description;
    root["mode"] = s.mode == GeometryMode::Axisymmetric ? "axisymmetric" : "plane_strain";
    root["spacing_mm"] = mm(s.dx);
    root["end_time_us"] = std::round(s.endTime * 1e6 * 1e6) / 1e6;
    root["frames"] = s.frameCount;
    root["settings"] = {{"failure", s.settings.failure}};
    json parts = json::array();
    for (const Part& part : s.parts) {
        json pj;
        pj["name"] = part.name;
        const Material& m = materials[static_cast<std::size_t>(part.material)];
        pj["material"] = m.key.empty() ? m.name : m.key;
        if (const auto* r = std::get_if<RectShape>(&part.shape)) {
            pj["shape"] = {{"type", "rect"},
                           {"center_mm", {mm(r->center.x), mm(r->center.y)}},
                           {"size_mm", {mm(2 * r->halfSize.x), mm(2 * r->halfSize.y)}}};
            if (r->angle != 0.0) pj["shape"]["angle_deg"] = r->angle * 180.0 / 3.14159265358979323846;
        } else if (const auto* d = std::get_if<DiscShape>(&part.shape)) {
            pj["shape"] = {{"type", "disc"}, {"center_mm", {mm(d->center.x), mm(d->center.y)}}, {"radius_mm", mm(d->radius)}};
        } else if (const auto* poly = std::get_if<PolygonShape>(&part.shape)) {
            json pts = json::array();
            for (const Vec2& q : poly->points) pts.push_back({mm(q.x), mm(q.y)});
            pj["shape"] = {{"type", "polygon"}, {"points_mm", pts}};
        }
        pj["velocity_mps"] = {part.velocity.x, part.velocity.y};
        if (part.temperature != 293.15) pj["temperature_K"] = part.temperature;
        if (part.contactGroup >= 0) pj["contact_group"] = part.contactGroup;
        if (part.held) pj["held"] = true;
        if (part.liner) pj["liner"] = true;
        if (part.jetTip > 0.0)
            pj["jet"] = {{"tip_mps", part.jetTip}, {"tail_mps", part.jetTail}, {"mass_fraction", part.jetFraction},
                         {"radius_mm", part.jetRadius * 1e3}};
        if (part.detonationTime >= 0.0)
            pj["detonation"] = {{"time_us", part.detonationTime * 1e6},
                                {"point_mm", {mm(part.detonationPoint.x), mm(part.detonationPoint.y)}}};
        else if (part.fuzeDelay >= 0.0)
            pj["detonation"] = {{"on_contact_delay_us", part.fuzeDelay * 1e6},
                                {"point_mm", {mm(part.detonationPoint.x), mm(part.detonationPoint.y)}}};
        parts.push_back(pj);
    }
    root["parts"] = parts;
    if (!file.probes.empty()) {
        json probes = json::array();
        for (const ProbeSpec& pr : file.probes) {
            json q = json::array();
            for (ProbeQuantity pq : pr.quantities) q.push_back(probeQuantityName(pq));
            probes.push_back({{"name", pr.name}, {"at_mm", {mm(pr.position.x), mm(pr.position.y)}}, {"quantities", q}});
        }
        root["probes"] = probes;
        if (file.probeInterval > 0) root["probe_interval_us"] = std::round(file.probeInterval * 1e6 * 1e6) / 1e6;
    }
    return root.dump(2);
}

} // namespace armor
