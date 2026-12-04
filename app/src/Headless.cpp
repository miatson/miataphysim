// -----------------------------------------------------------------------------
// Headless.cpp - run a scenario without a window and print a summary.
//   miataphysim --headless --scenario N                 built-in preset N
//   miataphysim --headless --file x.json [--csv out.csv] scenario file, probes to CSV
// Used to check scenarios from scripts (does it finish? energy? final sizes?).
// -----------------------------------------------------------------------------
#include "Headless.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include <fstream>

#include <armor/BallisticLimit.h>
#include <armor/Recorder.h>
#include <armor/ScenarioFile.h>
#include <armor/Solver.h>

#include "Presets.h"

namespace {

int runScenario(const std::string& title, const armor::Scenario& scenario, const std::vector<armor::ProbeSpec>& probes,
                double probeInterval, const std::string& csvPath) {
    armor::Solver solver(scenario, armor::defaultMaterials());
    std::printf("%s\n  %zu particles, dx %.3f mm, end %.1f us\n", title.c_str(), solver.particleCount(),
                scenario.dx * 1e3, scenario.endTime * 1e6);
    armor::ProbeRecorder recorder(probes, solver, probeInterval > 0 ? probeInterval : scenario.endTime / 1000.0);
    for (std::size_t k = 0; k < probes.size(); ++k) {
        const armor::Vec2 at = solver.particles().pos[recorder.particleOf(k)];
        std::printf("  probe \"%s\" follows the particle at (%.3f, %.3f) mm (%.3f mm from the requested point)\n",
                    probes[k].name.c_str(), at.x * 1e3, at.y * 1e3, recorder.pickError(k) * 1e3);
    }

    const armor::Diagnostics d0 = solver.diagnostics();
    const std::size_t n0 = solver.particleCount();
    // Far above anything physical here; scenes that start at rest (an explosive
    // does the work) get an absolute 30 km/s instead of 5x their zero start.
    const double speedLimit = std::max(5.0 * d0.maxSpeed, 30000.0);
    const auto t0 = std::chrono::steady_clock::now();
    bool blewUp = false;
    unsigned long long steps = 0;
    double firedAt = -1.0; // first explosive energy released (a fuze firing / impact initiation)
    const double reportEvery = 0.05 * solver.scenario().endTime;
    double nextReport = reportEvery;
    while (!solver.finished()) {
        solver.step();
        recorder.update(solver);
        ++steps;
        if (solver.time() >= nextReport) { // progress: what sets the time step (slow runs)
            nextReport += reportEvery;
            const armor::Particles& Q = solver.particles();
            const std::size_t k = std::min(solver.dtLimiter(), solver.particleCount() - 1);
            std::printf("  t %7.1f us  dt %6.2f ns  steps %llu  wall %6.1f s  | step set by particle %zu: %s, part %u, "
                        "at (%.1f, %.2f) mm, c %.0f m/s, |v| %.0f m/s, failed %u\n",
                        solver.time() * 1e6, solver.dt() * 1e9, steps,
                        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), k,
                        solver.materials()[Q.material[k]].name.c_str(), static_cast<unsigned>(Q.part[k]),
                        Q.pos[k].x * 1e3, Q.pos[k].y * 1e3, solver.soundSpeedOf(k), length(Q.vel[k]),
                        static_cast<unsigned>(Q.failed[k]));
            std::fflush(stdout);
        }
        const armor::Diagnostics dn = solver.diagnostics();
        if (firedAt < 0.0 && dn.released > 0.0) firedAt = solver.time();
        if (dn.maxSpeed > speedLimit) {
            blewUp = true;
            break;
        }
    }
    if (firedAt >= 0.0) std::printf("  explosive first released energy at t = %.2f us\n", firedAt * 1e6);
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const armor::Diagnostics d1 = solver.diagnostics();
    const armor::Particles& P = solver.particles();

    double maxEp = 0, maxT = 0, maxP = 0;
    for (std::size_t i = 0; i < solver.particleCount(); ++i) {
        maxEp = std::max(maxEp, P.plasticStrain[i]);
        maxT = std::max(maxT, P.temperature[i]);
        maxP = std::max(maxP, P.pressure[i]);
    }
    std::printf("  %s at t = %.2f us after %llu steps, %.1f s wall\n", blewUp ? "BLEW UP" : "finished",
                solver.time() * 1e6, steps, wall);
    {
        double total = 0.0;
        for (double t : solver.phaseSeconds()) total += t;
        std::printf("  time per part:");
        for (std::size_t k = 0; k < solver.phaseSeconds().size(); ++k)
            std::printf(" %s %.0f%%", armor::Solver::kPhaseNames[k], 100.0 * solver.phaseSeconds()[k] / std::max(total, 1e-12));
        std::printf(" (%u threads)\n", solver.threadCount());
    }
    std::printf("  energy ratio %.4f, kinetic share %.3f, max speed %.1f m/s\n",
                (d1.kinetic + d1.internal + d1.absorbed + d1.escaped) / (d0.kinetic + d0.internal + d1.released),
                d1.kinetic / (d1.kinetic + d1.internal),
                d1.maxSpeed);
    if (solver.heldParticleCount() > 0 || d1.absorbed > 0.0)
        std::printf("  mounts: %zu particles still held, %.3g J absorbed (%.1f%% of the start energy)\n",
                    solver.heldParticleCount(), d1.absorbed, 100.0 * d1.absorbed / (d0.kinetic + d0.internal));
    if (!solver.mountNote().empty()) std::printf("  note: %s\n", solver.mountNote().c_str());
    if (d1.released > 0.0) std::printf("  explosives: %.3g J of chemical energy released\n", d1.released);
    if (d1.escaped > 0.0)
        std::printf("  %.3g J carried out of the scene by removed particles (%zu particles left of %zu)\n", d1.escaped,
                    solver.particleCount(), n0);
    if (blewUp) { // where it went wrong: the fastest particle
        std::size_t f = 0;
        for (std::size_t i = 0; i < solver.particleCount(); ++i)
            if (armor::lengthSquared(P.vel[i]) > armor::lengthSquared(P.vel[f])) f = i;
        std::printf("  fastest particle %zu: material %u, part %u, failed %u, at (%.1f, %.1f) mm, rho %.0f, p %.3g Pa\n", f,
                    unsigned(P.material[f]), unsigned(P.part[f]), unsigned(P.failed[f]), P.pos[f].x * 1e3,
                    P.pos[f].y * 1e3, P.rho[f], P.pressure[f]);
    }
    std::printf("  max plastic strain %.3f, max temperature %.0f K, max pressure now %.2f GPa\n", maxEp, maxT,
                maxP / 1e9);

    // Fragments (Stage C): pieces of at least 3 particles, heaviest first.
    {
        const armor::FragmentStats fs = solver.fragments();
        const auto names = armor::bodyNames(scenario);
        for (const armor::BodyName& b : names) {
            int count = 0;
            std::string top;
            for (const armor::Fragment& f : fs.pieces) {
                if (f.body != b.id || f.particles < 3) continue;
                if (++count <= 3) {
                    char buf[96];
                    std::snprintf(buf, sizeof buf, "%s%.3g g at %.0f m/s", top.empty() ? "" : ", ", f.mass * 1e3,
                                  std::hypot(f.velocity.x, f.velocity.y));
                    if (top.empty() && std::hypot(f.velocity.x, f.velocity.y) > 50.0) { // heading of the main piece
                        char h[48];
                        std::snprintf(h, sizeof h, " heading %+.1f deg", std::atan2(f.velocity.y, f.velocity.x) * 57.29578);
                        strncat_s(buf, sizeof buf, h, _TRUNCATE);
                    }
                    top += buf;
                }
            }
            std::printf("  %-26s %d piece(s)%s%s\n", b.name.c_str(), count, count ? ": " : "", top.c_str());
        }
        std::printf("  loose debris (fully failed): %zu particles, %.3g g\n", fs.debrisParticles, fs.debrisMass * 1e3);
        // Tilt of moving bodies: angle of the long axis of their intact
        // material (principal axis of the positions) - shows bending / yaw.
        for (const armor::BodyName& b : armor::bodyNames(scenario)) {
            bool moving = false;
            for (std::size_t k = 0; k < scenario.parts.size(); ++k)
                if (armor::bodyId(scenario, k) == b.id && armor::lengthSquared(scenario.parts[k].velocity) > 0.0) moving = true;
            if (!moving) continue;
            double m = 0, cx = 0, cy = 0;
            for (std::size_t i = 0; i < solver.particleCount(); ++i)
                if (P.part[i] == b.id && P.failed[i] == 0) { m += P.mass[i]; cx += P.mass[i] * P.pos[i].x; cy += P.mass[i] * P.pos[i].y; }
            if (m <= 0) continue;
            cx /= m;
            cy /= m;
            double sxx = 0, syy = 0, sxy = 0;
            for (std::size_t i = 0; i < solver.particleCount(); ++i)
                if (P.part[i] == b.id && P.failed[i] == 0) {
                    const double ddx = P.pos[i].x - cx, ddy = P.pos[i].y - cy;
                    sxx += P.mass[i] * ddx * ddx;
                    syy += P.mass[i] * ddy * ddy;
                    sxy += P.mass[i] * ddx * ddy;
                }
            std::printf("  %-26s long axis tilted %+.1f deg (intact material)\n", b.name.c_str(),
                        0.5 * std::atan2(2.0 * sxy, sxx - syy) * 57.29578);
        }
    }

    // Body sizes, measured to the surface (centres sit dx/2 inside it).
    const bool axi = scenario.mode == armor::GeometryMode::Axisymmetric;
    for (const armor::BodyName& b : armor::bodyNames(scenario)) {
        double x0 = 1e30, x1 = -1e30, y0 = 1e30, y1 = -1e30, vmax = 0.0, vfront = 0.0;
        for (std::size_t i = 0; i < solver.particleCount(); ++i) {
            if (P.part[i] != b.id) continue;
            vmax = std::max(vmax, armor::length(P.vel[i]));
            if (P.pos[i].x > x1) vfront = P.vel[i].x;
            x0 = std::min(x0, P.pos[i].x);
            x1 = std::max(x1, P.pos[i].x);
            y0 = std::min(y0, P.pos[i].y);
            y1 = std::max(y1, P.pos[i].y);
        }
        if (x1 < x0) continue;
        const double len = (x1 - x0 + scenario.dx) * 1e3;
        const double wid = axi ? 2.0 * (y1 + scenario.dx / 2) * 1e3 : (y1 - y0 + scenario.dx) * 1e3;
        std::printf("  %-26s x %.2f..%.2f mm  length %.2f mm, %s %.2f mm; fastest %.0f m/s, front %.0f m/s\n", b.name.c_str(),
                    x0 * 1e3, x1 * 1e3, len, axi ? "diameter" : "width", wid, vmax, vfront);
        // Targets (bodies at rest at the start): how deep the hole along the shot
        // line (y = 0) goes - the first intact material on the axis.
        bool moving = false;
        for (std::size_t k = 0; k < scenario.parts.size(); ++k)
            if (armor::bodyId(scenario, k) == b.id && armor::lengthSquared(scenario.parts[k].velocity) > 0.0) moving = true;
        if (moving) continue;
        // Only inside where the body was at the start (splash thrown back out of
        // the hole entrance is not the hole bottom), in bins of one spacing.
        double bx0 = 1e30, bx1 = -1e30;
        for (std::size_t k = 0; k < scenario.parts.size(); ++k)
            if (armor::bodyId(scenario, k) == b.id) {
                const armor::ShapeBox sb = armor::shapeBounds(scenario.parts[k].shape);
                bx0 = std::min(bx0, sb.min.x);
                bx1 = std::max(bx1, sb.max.x);
            }
        // 1) How full the shot line still is with this body's material, per 10 mm
        //    (one digit each, 9 = as at the start, 0 = empty). A hole reads as a
        //    run of low digits whatever a few stray particles do.
        const double band = 3.0 * scenario.dx;  // |y| < band
        const double binLen = 10e-3;
        const std::size_t nb = static_cast<std::size_t>(std::ceil((bx1 - bx0) / binLen));
        if (nb == 0 || nb > 100000) continue;
        std::vector<double> count(nb, 0.0);
        double y1b = 0.0;
        for (std::size_t k = 0; k < scenario.parts.size(); ++k)
            if (armor::bodyId(scenario, k) == b.id) y1b = std::max(y1b, armor::shapeBounds(scenario.parts[k].shape).max.y);
        for (std::size_t i = 0; i < solver.particleCount(); ++i)
            if (P.part[i] == b.id && std::abs(P.pos[i].y) < band && P.pos[i].x >= bx0 && P.pos[i].x < bx1)
                count[std::min(nb - 1, static_cast<std::size_t>((P.pos[i].x - bx0) / binLen))] += 1.0;
        const double full = (binLen / scenario.dx) * (axi ? 3.0 : 6.0); // lattice rows inside the band
        std::string digits;
        std::size_t holeBins = 0;
        bool inHole = true;
        for (std::size_t q = 0; q < nb; ++q) {
            const double f = std::min(count[q] / full, 0.999);
            digits += static_cast<char>('0' + static_cast<int>(f * 10.0));
            if (inHole && f < 0.5) ++holeBins;
            else inHole = false;
        }
        std::printf("  %-26s HOLE on the shot line: ~%.0f mm deep (material < 50%% of start), front at x = %.0f mm\n",
                    b.name.c_str(), holeBins * binLen * 1e3, bx0 * 1e3);
        std::printf("  %-26s fill per 10 mm along the shot line: %s\n", b.name.c_str(), digits.c_str());
        // 2) Deepest material of the moving bodies (the round) inside this body's
        //    original box: stray pieces flying outside it do not count.
        double deepest = -1e30;
        for (std::size_t i = 0; i < solver.particleCount(); ++i) {
            bool fromRound = false;
            for (std::size_t k = 0; k < scenario.parts.size() && !fromRound; ++k)
                fromRound = armor::bodyId(scenario, k) == P.part[i] && armor::lengthSquared(scenario.parts[k].velocity) > 0.0;
            if (fromRound && P.pos[i].x >= bx0 && P.pos[i].x <= bx1 && std::abs(P.pos[i].y) <= y1b)
                deepest = std::max(deepest, P.pos[i].x);
        }
        if (deepest > -1e29)
            std::printf("  %-26s deepest round material inside it: x = %.0f mm (%.0f mm from its front)\n", b.name.c_str(),
                        deepest * 1e3, (deepest - bx0) * 1e3);
    }
    if (!csvPath.empty()) {
        std::ofstream out(csvPath);
        if (!out) {
            std::fprintf(stderr, "cannot write %s\n", csvPath.c_str());
            return 2;
        }
        recorder.writeCsv(out);
        std::printf("  probes: %zu samples written to %s\n", recorder.times().size(), csvPath.c_str());
    }
    return blewUp ? 1 : 0;
}

} // namespace

int runHeadless(int scenarioIndex, const std::string& csvPath) {
    const auto& list = presets();
    if (scenarioIndex < 0 || scenarioIndex >= static_cast<int>(list.size())) {
        std::fprintf(stderr, "scenario must be 1..%zu\n", list.size());
        return 2;
    }
    const Preset& preset = list[static_cast<std::size_t>(scenarioIndex)];
    return runScenario(preset.name, preset.build(preset.defaults), {}, 0.0, csvPath);
}

int runHeadlessFile(const std::string& path, const std::string& csvPath, const HeadlessOverrides& o) {
    try {
        armor::ScenarioFile file = armor::loadScenarioFile(path, armor::defaultMaterials());
        armor::Scenario& s = file.scenario;
        // Overrides, like the app's sliders: speed scales every moving part.
        if (o.speed > 0) {
            double fastest = 0.0;
            for (const armor::Part& p : s.parts) fastest = std::max(fastest, std::hypot(p.velocity.x, p.velocity.y));
            if (fastest > 0)
                for (armor::Part& p : s.parts) p.velocity = p.velocity * (o.speed / fastest);
        }
        if (o.spacing > 0) s.dx = o.spacing;
        if (o.endTime > 0) s.endTime = o.endTime;
        return runScenario(s.name, s, file.probes, file.probeInterval, csvPath);
    } catch (const armor::ScenarioFileError& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 2;
    }
}

// Ballistic limit (V50) of a scenario file: the projectile is its first part.
int runHeadlessV50(const std::string& path, double low, double high, int iterations, const HeadlessOverrides& o) {
    try {
        armor::ScenarioFile file = armor::loadScenarioFile(path, armor::defaultMaterials());
        armor::Scenario base = file.scenario;
        if (o.spacing > 0) base.dx = o.spacing;
        if (o.endTime > 0) base.endTime = o.endTime;
        double fastest = 0.0;
        for (const armor::Part& p : base.parts) fastest = std::max(fastest, std::hypot(p.velocity.x, p.velocity.y));
        if (fastest <= 0.0) {
            std::fprintf(stderr, "%s: nothing moves - the first part should be the projectile\n", path.c_str());
            return 2;
        }
        auto make = [&](double v) {
            armor::Scenario s = base;
            for (armor::Part& p : s.parts) p.velocity = p.velocity * (v / fastest);
            return s;
        };
        std::printf("Ballistic limit: %s\n  projectile: %s, spacing %.2f mm, up to %.0f us per shot\n", base.name.c_str(),
                    base.parts[0].name.c_str(), base.dx * 1e3, base.endTime * 1e6);
        std::printf("  %8s  %-11s %12s %10s %8s %8s\n", "speed", "result", "residual", "plate", "time", "wall");
        const armor::BallisticLimitResult r = armor::findBallisticLimit(
            make, low, high, iterations, armor::defaultMaterials(), [](const armor::ShotResult& s) {
                std::printf("  %6.1f m/s  %-11s %8.1f m/s %6.1f m/s %5.0f us %6.1f s\n", s.speed,
                            s.blewUp ? "BLEW UP" : (s.perforated ? "perforated" : "stopped"), s.residualVelocity,
                            s.plateVelocity, s.timeSimulated * 1e6, s.wallSeconds);
                std::fflush(stdout);
            });
        if (r.bracketed())
            std::printf("  V50 = %.1f m/s (between %.1f stopped and %.1f perforated)\n", r.v50(), r.highestStopped,
                        r.lowestPerforated);
        else
            std::printf("  not bracketed: highest stopped %.1f m/s, lowest perforated %.1f m/s\n", r.highestStopped,
                        r.lowestPerforated);
        if (r.hasFit)
            std::printf("  Recht-Ipson fit through the perforating shots: v_bl = %.1f m/s, a = %.3f\n", r.fitLimit, r.fitA);
        return r.bracketed() ? 0 : 1;
    } catch (const armor::ScenarioFileError& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 2;
    }
}
