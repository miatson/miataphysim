#include "armor/Solver.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

#include "armor/Mat2.h"

// =============================================================================
// THE EQUATIONS
//   Stage A: elastic solids (everything below).
//   Stage B: pressure from the material's EOS p(ρ, e) - Mie-Grüneisen for
//            metals (see Material.h) - and Johnson-Cook plasticity with
//            plastic heating, applied as a radial return in integrate().
//
// A solid is a continuum governed by three conservation laws. Written for a
// particle moving with the material ("Lagrangian" form):
//
//   mass      dρ/dt = −ρ ∇·v                    (squeezing raises density)
//   momentum  dv/dt = (1/ρ) ∇·σ                 (stress differences push)
//   energy    de/dt = (1/ρ) σ : ε̇               (work done by stress)
//
// plus a MATERIAL MODEL that says how stress responds to deformation:
//
//   σ = −p I + S        p from the equation of state p(ρ)
//                       S (deviatoric stress) from Hooke's law in rate form:
//   dS/dt = 2G (ε̇ − ⅓ tr(ε̇) I) + (rotation terms)
//
// where ε̇ = ½(∇v + ∇vᵀ) is the STRAIN RATE (how fast the material stretches)
// and the rotation terms (Jaumann rate) rotate S along with the material, so
// that a body which merely spins doesn't build up fake stress.
//
// SPH turns each gradient into a sum over neighbours j (see Kernel.h):
//
//   ∇v_i   ≈ Σ_j V_j (v_j − v_i) ⊗ ∇W_ij            V_j = m_j/ρ_j (volume)
//   dv_i/dt = Σ_j m_j (σ_i/ρ_i² + σ_j/ρ_j² − Π_ij I + R_ij f_ij) · ∇W_ij
//
// The symmetric form of the momentum sum (σ_i/ρ_i² + σ_j/ρ_j²) makes the force
// of i on j exactly opposite to the force of j on i, so momentum is conserved.
//
// EXTRA TERMS every impact code needs:
//   Π_ij  artificial viscosity (Monaghan 1992). Shocks are discontinuities
//         thinner than a particle; without extra dissipation the solution
//         oscillates wildly behind them. Π only acts when particles approach:
//            μ = h (v_ij·x_ij) / (|x_ij|² + 0.01h²),    v_ij·x_ij < 0
//            Π = (−α c̄ μ + β μ²) / ρ̄
//         The energy it removes from motion is added to internal energy
//         (heating), so total energy is still conserved.
//   R_ij  artificial stress (Monaghan 2000; Gray, Monaghan & Swift 2001).
//         Plain SPH is unstable in TENSION: particles clump into pairs. A
//         small repulsive term proportional to the tensile principal stress
//         prevents it:  R = −ε σ_tension / ρ²,  f = (W(r)/W(dx))^n.
//
// KERNEL GRADIENT CORRECTION (Randles & Libersky 1996): near free surfaces a
// particle has neighbours on one side only and the plain SPH gradient is
// wrong. We measure how wrong with the matrix M = Σ V_j (x_j − x_i) ⊗ ∇W_ij
// (it should be the identity) and correct: ∇v = (Σ V_j (v_j−v_i)⊗∇W_ij) M⁻¹.
//
// AXISYMMETRIC MODE (x = axis, y = radius r). The equations in cylindrical
// coordinates gain "hoop" terms:
//   ∇·v      = ∂vx/∂x + ∂vy/∂y + vy/r          (a ring growing in radius
//                                               stretches in the hoop direction)
//   ε̇_θθ     = vy / r
//   ρ dvx/dt = (in-plane divergence of σ) + σxy / r
//   ρ dvy/dt = (in-plane divergence of σ) + (σyy − σθθ) / r
// SPH sums over the (x, r) plane use the mass PER RADIAN m/(2π r) (we call it
// the "planar mass") so that Σ (planar mass / ρ) · W ≈ 1, like in 2D.
// Near the axis, a particle's neighbourhood would be cut off at r = 0, so we
// add mirror-image GHOST particles at −r (with vy and σxy flipped) for
// everything within 2h of the axis.
//
// ENERGY-COMPATIBLE FORCES (2026-11-27). The internal energy rate is
//   m_i de_i/dt = m_i/ρ_i [ σ_i : L_i + σθθ_i v_r,i / r_i ],
//   L_i = Σ_j A_j (v_j − v_i) ⊗ ∇W_ij      (A_j = planar mass_j / ρ_j)
// and every force is DERIVED from it: the force on particle i is minus the
// coefficient of v_i in the total internal power Σ_k m_k de_k/dt. Then the
// work done by forces equals the change in internal energy exactly, so total
// energy is conserved by construction. Working it out (ring mass m = 2π r a):
//   dv_i/dt = Σ_j a_j/(ρ_i ρ_j) [σ_i + (r_j/r_i) σ_j] ∇W_ij − σθθ_i ŷ/(ρ_i r_i)
// In plane strain (all r = 1) this is the standard 1/(ρ_i ρ_j) SPH form. In
// axisymmetric mode the factor r_j/r_i is the ring-mass ratio m_j/m_i; it also
// produces the σxy/r and σyy/r hoop forces, so only σθθ is added explicitly.
// Axial momentum is then conserved exactly too (pair forces m_i a_ij are
// symmetric in i, j). Mirror ghosts use |r| (same ring as their source), which
// keeps the result exact by mirror symmetry.
// The earlier version (σ_i/ρ_i² + σ_j/ρ_j² plus explicit hoop forces) matched
// only approximately: an axisymmetric steel ball resting on an aluminium plate
// gained 23% energy in 40 us, a tungsten rod into steel 9%.
// Viscosity and artificial stress act as symmetric pair forces with weight
// a_j·r̄/r_i (r̄ = mean radius); the energy they remove is split equally.
//
// FAILURE (Stage C). Full failure when Johnson-Cook damage reaches 1 (ductile
// fracture) or the particle melts: it keeps no shear stress, and every pair
// involving it interacts like CONTACT between separate bodies (push only).
// Spall (tension beyond the spall strength, sustained) opens VOIDS instead:
// the particle stays bonded and keeps its shear strength, its porosity is a
// state variable (see SPALL VOIDS below), and the voids coalesce into a full
// crack at the critical porosity. Forces and pressure work use the same
// (porous) pressure, so the energy books still balance.
// So cracks open where particles fail, and fragments fly apart on their own.
// The energy-compatible rules carry over unchanged: such pairs are simply on
// the "other body" side of every sum.
//
// CONTACT: particles of DIFFERENT parts (e.g. projectile vs plate) interact
// through pressure only, and only when compressed (p > 0): they push but
// can't pull, and they slide without friction. Within one part, the full
// stress acts (the material holds together).
// =============================================================================

namespace armor {

namespace {

// Apply the kernel gradient correction G·M⁻¹ when M is well-conditioned.
// Isolated particles (fragments, Stage C) can have too few neighbours for a
// meaningful M; then we keep the uncorrected gradient.
Mat2 correctGradient(const Mat2& g, const Mat2& m) {
    const double det = m.determinant();
    if (det > 0.1 && det < 10.0) {
        return g * m.inverse();
    }
    return g;
}

SymTensor totalStress(const SymTensor& S, double p) { return {S.xx - p, S.yy - p, S.xy, S.zz - p}; }

} // namespace

Solver::Solver(Scenario scenario, std::vector<Material> materials)
    : scenario_(std::move(scenario)),
      materials_(std::move(materials)),
      axisymmetric_(scenario_.mode == GeometryMode::Axisymmetric),
      kernel_(scenario_.settings.hFactor * scenario_.dx),
      pool_(scenario_.settings.threads) {
    if (scenario_.dx <= 0.0) {
        throw std::invalid_argument("particle spacing must be positive");
    }
    if (scenario_.endTime <= 0.0) {
        throw std::invalid_argument("end time must be positive");
    }
    wAtSpacing_ = kernel_.W(scenario_.dx);
    artStressEps_ = (axisymmetric_ && !scenario_.settings.artStressInAxisymmetric) ? 0.0
                                                                                   : scenario_.settings.artStressEps;
    particles_ = buildParticles(scenario_, materials_);
    nReal_ = particles_.size();
    {   // The scene: where everything starts, plus a margin.
        Vec2 lo{1e300, 1e300}, hi{-1e300, -1e300};
        for (const Vec2& p : particles_.pos) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
        }
        const double margin = 0.25 * std::max(hi.x - lo.x, hi.y - lo.y) + 20.0 * scenario_.dx;
        sceneMin_ = {lo.x - margin, lo.y - margin};
        sceneMax_ = {hi.x + margin, hi.y + margin};
    }
    if (nReal_ == 0) {
        throw std::invalid_argument("the scenario contains no particles");
    }
    // Erosion only in 2D slices: there broken material cannot escape sideways
    // and piled up and burst. In round (axisymmetric) runs it can flow
    // radially, and erosion made the validated long rod go 8% deeper
    // (P/L 0.94 vs 0.87; experiments 0.85) - so it stays off there.
    erode_ = scenario_.settings.erodeDebris && !axisymmetric_;
    // Only the TARGET erodes: the pile-ups were broken armour trapped in front
    // of the projectile. Eroding the projectile too stopped NERA working: the
    // rod's surface, broken where the bulging plates grip it, flew off as
    // debris and the plates could no longer push and bend the rod (Fras 2021
    // check: rod tilt -1.3 deg with, -8.5 deg without).
    projectileBody_.assign(65536, 0);
    for (std::size_t k = 0; k < scenario_.parts.size(); ++k)
        if (lengthSquared(scenario_.parts[k].velocity) > 0.0) projectileBody_[bodyId(scenario_, k)] = 1;
    linerBody_.assign(65536, 0);
    for (std::size_t k = 0; k < scenario_.parts.size(); ++k)
        if (scenario_.parts[k].liner) linerBody_[bodyId(scenario_, k)] = 1;
    setupMounts();
    setupExplosives();
    setupJets();
}

// -----------------------------------------------------------------------------
// JET FORMATION (programmed). A shaped charge's liner collapses onto its axis
// and squirts the inner, apex-side copper forward as a jet with a speed
// gradient (fast tip, slower tail) while the rest becomes a slow slug. A 2D
// slice cannot do this (the cone becomes a wedge: ~1.6 km/s instead of ~8), and
// a jet a particle or two wide forms poorly in any SPH run. So, when the
// detonation front reaches the apex, the apex-side `fraction` of the liner's
// mass is steered for the collapse time T (liner length / 3 km/s):
//  - sideways onto a thin band round the axis (order kept), smoothly;
//  - along the axis, speeding up evenly from its speed then to its final jet
//    speed (tip at the apex .. tail at the end of the jet mass),
// then released as ordinary material. The kinetic energy this adds is counted
// with the explosives' (Diagnostics::released), so the energy books close.
// The slug part is left to the explosive.
// -----------------------------------------------------------------------------
// -----------------------------------------------------------------------------
// REORDER. As material moves and mixes, particles that are neighbours in space
// end up far apart in memory, and every neighbour loop waits on memory. Every
// reorderInterval steps the particles are re-sorted by their neighbour-grid
// cell (row by row), and particles that have left the scene (beyond the start
// box plus a margin) with no neighbour at all are removed: they can never
// touch anything again. Their kinetic and internal energy (and, for explosive
// gas, the chemical energy they carried) is counted as escaped, so the energy
// balance still closes. Everything that remembers particles by number is
// remapped (mounts, jets, fuzes; probes through slotOf()).
// -----------------------------------------------------------------------------
void Solver::reorder() {
    Particles& P = particles_;
    const std::size_t n = nReal_;
    if (idOf_.empty()) {
        idOf_.resize(n);
        slotOf_.resize(n);
        for (std::size_t i = 0; i < n; ++i) idOf_[i] = slotOf_[i] = static_cast<std::uint32_t>(i);
    }
    std::vector<char> keep(n, 1);
    for (const Fuze& f : fuzes_) keep[f.ref] = 2; // never removed
    for (std::size_t i : held_) keep[i] = 2;
    for (std::size_t i = 0; i < n; ++i) {
        if (keep[i] == 2 || (!forming_.empty() && forming_[i])) continue;
        const Vec2 x = P.pos[i];
        if (x.x >= sceneMin_.x && x.x <= sceneMax_.x && x.y >= sceneMin_.y && x.y <= sceneMax_.y) continue;
        bool alone = true; // (neighbour lists from the last step)
        for (const std::uint32_t j : grid_.neighbors(i))
            if (j < n) { alone = false; break; }
        if (!alone) continue;
        keep[i] = 0;
        escaped_ += P.mass[i] * (0.5 * lengthSquared(P.vel[i]) + P.energy[i]);
        const Material& mat = materials_[P.material[i]];
        if (mat.explosive) escapedReleased_ += P.mass[i] * P.burn[i] * mat.explosive->E0 / mat.density0;
    }
    // Sort the kept particles by cell, row by row.
    const double inv = 1.0 / kernel_.support();
    std::vector<std::pair<std::uint64_t, std::uint32_t>> key;
    key.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (!keep[i]) continue;
        const std::int64_t cx = static_cast<std::int64_t>(std::floor(P.pos[i].x * inv)) + (1LL << 30);
        const std::int64_t cy = static_cast<std::int64_t>(std::floor(P.pos[i].y * inv)) + (1LL << 30);
        key.push_back({(static_cast<std::uint64_t>(cy) << 32) | static_cast<std::uint64_t>(cx), static_cast<std::uint32_t>(i)});
    }
    std::sort(key.begin(), key.end());
    std::vector<std::uint32_t> order(key.size());
    std::vector<std::uint32_t> newOf(n, UINT32_MAX);
    for (std::size_t k = 0; k < key.size(); ++k) {
        order[k] = key[k].second;
        newOf[key[k].second] = static_cast<std::uint32_t>(k);
    }
    P.resize(n); // (drop any leftover ghosts)
    P.gather(order);
    auto gatherVec = [&](auto& v) {
        if (v.size() < n) return;
        std::remove_reference_t<decltype(v)> out(order.size());
        for (std::size_t k = 0; k < order.size(); ++k) out[k] = v[order[k]];
        v.swap(out);
    };
    gatherVec(balsara_);
    gatherVec(forming_);
    for (std::size_t i = 0; i < n; ++i)
        if (!keep[i]) slotOf_[idOf_[i]] = UINT32_MAX;
    gatherVec(idOf_);
    for (std::size_t k = 0; k < idOf_.size(); ++k) slotOf_[idOf_[k]] = static_cast<std::uint32_t>(k);
    for (std::size_t& i : held_) i = newOf[i];
    for (Fuze& f : fuzes_) f.ref = newOf[f.ref];
    for (JetForm& J : jets_) {
        if (newOf[J.apex] != UINT32_MAX) J.apex = newOf[J.apex];
        for (std::size_t m = 0; m < J.idx.size(); ++m) {
            if (newOf[J.idx[m]] == UINT32_MAX) { J.idx[m] = 0; if (!J.state.empty()) J.state[m] = 2; }
            else J.idx[m] = newOf[J.idx[m]];
        }
    }
    nReal_ = order.size();
}

void Solver::setupJets() {
    const Particles& P = particles_;
    for (std::size_t k = 0; k < scenario_.parts.size(); ++k) {
        const Part& part = scenario_.parts[k];
        if (!part.liner || part.jetTip <= 0.0) continue;
        const std::uint16_t body = bodyId(scenario_, k);
        bool known = false;
        for (const JetForm& j : jets_) known = known || j.body == body;
        if (known) continue; // a slice's mirrored halves are one body
        JetForm J;
        J.body = body;
        J.tip = part.jetTip;
        J.tail = std::min(part.jetTail, part.jetTip);
        J.fraction = std::clamp(part.jetFraction, 0.01, 1.0);
        J.radius = part.jetRadius;
        if (!axisymmetric_ && lengthSquared(part.velocity) > 0.0) J.u = part.velocity * (1.0 / length(part.velocity));
        double M = 0.0;
        Vec2 c;
        for (std::size_t i = 0; i < nReal_; ++i)
            if (P.part[i] == body) { M += P.mass[i]; c += P.pos[i] * P.mass[i]; }
        if (M <= 0.0) continue;
        c = c * (1.0 / M);
        if (axisymmetric_) c.y = 0.0;
        double amin = 1e300, amax = -1e300;
        for (std::size_t i = 0; i < nReal_; ++i) {
            if (P.part[i] != body) continue;
            const double a = dot(P.pos[i] - c, J.u);
            if (a < amin) { amin = a; J.apex = i; }
            amax = std::max(amax, a);
        }
        J.length = amax - amin;
        jets_.push_back(std::move(J));
    }
}

void Solver::formJets() {
    Particles& P = particles_;
    const double dx = scenario_.dx;
    for (JetForm& J : jets_) {
        if (J.done) continue;
        if (J.start < 0.0) { // when does the detonation front reach the apex?
            const Vec2 apex = P.pos[J.apex];
            double t = 1e300;
            for (std::size_t i = 0; i < nReal_; ++i)
                if (materials_[P.material[i]].explosive && P.burnTime[i] < t &&
                    lengthSquared(P.pos[i] - apex) < 9.0 * dx * dx)
                    t = P.burnTime[i];
            if (t < 1e300) J.start = t;
            else continue;
        }
        if (time_ + dt_ < J.start) continue;
        const Vec2 n{-J.u.y, J.u.x};
        if (!J.begun) {
            // The axis through the liner now; the jet mass from the apex end.
            double M = 0.0;
            Vec2 c;
            std::vector<std::pair<double, std::size_t>> order;
            for (std::size_t i = 0; i < nReal_; ++i)
                if (P.part[i] == J.body) { M += P.mass[i]; c += P.pos[i] * P.mass[i]; }
            c = c * (1.0 / M);
            if (axisymmetric_) c.y = 0.0;
            J.c = c;
            for (std::size_t i = 0; i < nReal_; ++i)
                if (P.part[i] == J.body) order.push_back({dot(P.pos[i] - c, J.u), i});
            std::sort(order.begin(), order.end());
            for (const auto& [a, i] : order) { // the whole liner goes into the stream
                J.idx.push_back(i);
                J.a0.push_back(a);
                J.r0.push_back(dot(P.pos[i] - c, n));
                J.va0.push_back(dot(P.vel[i], J.u));
            }
            // Speed by place in line (even): the first `fraction` of the copper
            // (from the apex) is the JET, tip -> tail speed; the rest is the slow
            // SLUG trailing in the same line (1000 -> 500 m/s), as in a real
            // round. The tail speed is calibrated per round to the published
            // depth (tools/gen_heat_rounds.py). One particle row each side of the
            // axis: a perfect, thin stream.
            const std::size_t N = J.idx.size();
            const double fj = std::clamp(J.fraction, 0.01, 1.0);
            const double slugHi = std::min(1000.0, J.tail), slugLo = std::min(500.0, slugHi);
            for (std::size_t m = 0; m < N; ++m) {
                const double place = N > 1 ? static_cast<double>(m) / static_cast<double>(N - 1) : 0.0;
                J.vf.push_back(place <= fj ? J.tip - (J.tip - J.tail) * place / fj
                                           : slugHi - (slugHi - slugLo) * (place - fj) / std::max(1.0 - fj, 1e-9));
                J.rt.push_back((J.r0[m] < 0.0 ? -1.0 : 1.0) * 0.5 * dx);
            }
            // PROGRESSIVE collapse, as in a real liner: the detonation sweeps from
            // the apex forward (~8 km/s along the axis), each piece of copper
            // starts collapsing when it arrives and reaches the axis at the
            // collapse speed (~2.5 km/s). Faster copper (from nearer the apex) is
            // then always ahead of slower copper - collapsing everything at once
            // made the fast apex copper run through the slow copper on the axis.
            // Each piece ends on the VIRTUAL-ORIGIN path of a stretching jet: as if
            // all jet copper left the apex at the start, each at its own speed,
            // a(t) = a_apex + vf (t - t0). The gaps between pieces then only grow
            // (landing each piece where it was plus a fixed speed bunched them up
            // on the axis and the run blew up).
            const double a00 = J.a0.empty() ? 0.0 : J.a0.front();
            J.avo = a00;
            J.t0 = time_;
            // FLIGHT: the stream copper touches nothing while it collapses and flies
            // (a real jet in flight goes dead straight at constant speed; here gas,
            // nose debris and particle tension slowed and bent it). Each particle
            // glides on its exact path until it reaches something that is not
            // the round - armour, a flying ERA plate - and becomes ordinary copper.
            if (forming_.size() < nReal_) forming_.assign(nReal_, 0);
            for (std::size_t m = 0; m < J.idx.size(); ++m) {
                J.tS.push_back(time_ + (J.a0[m] - a00) / 8000.0);
                J.Tc.push_back(std::max(std::abs(J.r0[m] - J.rt[m]) / 2500.0, 1e-6));
                J.aS.push_back(0.0);
                J.state.push_back(0);
            }
            J.begun = true;
            if (jetBody_.empty()) jetBody_.assign(65536, 0);
            jetBody_[J.body] = 1;
        }
        const double tNext = time_ + dt_;
        bool allDone = true;
        for (std::size_t m = 0; m < J.idx.size(); ++m) {
            if (J.state[m] == 2) continue;
            allDone = false;
            if (tNext < J.tS[m]) continue; // not reached yet: left to the explosive
            const std::size_t i = J.idx[m];
            if (J.state[m] == 0) { // starts now, from where it is
                J.aS[m] = dot(P.pos[i] - J.c, J.u);
                J.r0[m] = dot(P.pos[i] - J.c, n);
                J.va0[m] = dot(P.vel[i], J.u);
                J.tS[m] = time_;
                J.state[m] = 1;
                forming_[i] = 1;
            }
            const double tn = tNext - J.tS[m];
            const double tau = std::clamp(tn / J.Tc[m], 0.0, 1.0);
            // Blend from its own ballistic path onto the jet's path, then on it.
            const double sm = tau * tau * (3.0 - 2.0 * tau);
            const double aB = J.aS[m] + J.va0[m] * tn;
            const double aX = J.avo + J.vf[m] * (tNext - J.t0);
            const double a = aB + (aX - aB) * sm;
            const double r = J.r0[m] + (J.rt[m] - J.r0[m]) * sm;
            Vec2 v = (J.c + J.u * a + n * r - P.pos[i]) * (1.0 / dt_);
            bool hit = false; // reached something that is not the round?
            if (tau >= 1.0) {
                const double r2 = 6.25 * dx * dx;
                for (const std::uint32_t j : grid_.neighbors(i)) {
                    if (j >= nReal_ || projectileBody_[P.part[j]] || P.failed[j] == kDebris || forming_[j]) continue;
                    if (lengthSquared(P.pos[i] - P.pos[j]) < r2) { hit = true; break; }
                }
            }
            if (hit) {
                v = J.u * J.vf[m]; // released: from here on it is ordinary material
                J.state[m] = 2;
                forming_[i] = 0;
            }
            jetEnergy_ += 0.5 * P.mass[i] * (lengthSquared(v) - lengthSquared(P.vel[i]));
            P.vel[i] = v;
        }
        if (allDone) J.done = true;
    }
}

// -----------------------------------------------------------------------------
// HIGH EXPLOSIVES (Stage G) - PROGRAMMED BURN. Each explosive particle gets the
// time the detonation front reaches it: t_b = t0 + |x - x0| / D from the
// initiation point x0 at time t0. From then on its burnt fraction F rises to 1
// over about two smoothing lengths of front travel, its pressure blends from the
// unburnt solid to the JWL products, p = F p_JWL + (1 - F) K (rho/rho0 - 1), and
// the chemical energy dF * E0 is added (counted in Diagnostics::released, so
// the energy books still close). A part is set off by a FUZE (a time and point
// in the scenario) or, without one, by IMPACT: the first particle whose shock
// pressure exceeds the explosive's initiation pressure starts the front there -
// how reactive armour works. Detonation products carry no tension.
// -----------------------------------------------------------------------------
void Solver::setupExplosives() {
    explosiveBody_.assign(65536, 0);
    initiatedBody_.assign(65536, 0);
    for (std::size_t k = 0; k < scenario_.parts.size(); ++k) {
        const Part& part = scenario_.parts[k];
        if (!materials_[static_cast<std::size_t>(part.material)].explosive) continue;
        anyExplosive_ = true;
        explosiveBody_[bodyId(scenario_, k)] = 1;
    }
    for (std::size_t k = 0; k < scenario_.parts.size(); ++k) {
        const Part& part = scenario_.parts[k];
        if (part.detonationTime >= 0.0 && materials_[static_cast<std::size_t>(part.material)].explosive)
            initiateBody(bodyId(scenario_, k), part.detonationTime, part.detonationPoint);
        if (part.fuzeDelay >= 0.0 && materials_[static_cast<std::size_t>(part.material)].explosive) {
            const std::uint16_t body = bodyId(scenario_, k);
            std::size_t ref = 0;
            double best = 1e300;
            for (std::size_t i = 0; i < nReal_; ++i) {
                if (particles_.part[i] != body) continue;
                const double d2 = lengthSquared(particles_.pos[i] - part.detonationPoint);
                if (d2 < best) { best = d2; ref = i; }
            }
            if (best < 1e300) fuzes_.push_back({body, part.fuzeDelay, ref});
        }
    }
}

void Solver::initiateBody(std::uint16_t body, double t0, Vec2 x0) {
    Particles& P = particles_;
    initiatedBody_[body] = 1;
    for (std::size_t i = 0; i < nReal_; ++i) {
        if (P.part[i] != body) continue;
        const Material& mat = materials_[P.material[i]];
        if (!mat.explosive) continue;
        P.burnTime[i] = std::min(P.burnTime[i], t0 + length(P.pos[i] - x0) / mat.explosive->detonationVelocity);
    }
}

void Solver::checkImpactInitiation() {
    const Particles& P = particles_;
    if (!fuzes_.empty()) {
        // Contact fuze: the round touches anything that was not moving at the start.
        if (!fuzeTriggered_) {
            const double r2 = 6.25 * scenario_.dx * scenario_.dx; // within 2.5 dx: touching bodies sit ~1.75 dx apart
            for (std::size_t i = 0; i < nReal_ && !fuzeTriggered_; ++i) {
                if (!projectileBody_[P.part[i]]) continue; // (a crushed nose may already be debris)
                for (const std::uint32_t j : grid_.neighbors(i)) {
                    if (j >= nReal_ || projectileBody_[P.part[j]] || P.failed[j] == kDebris) continue;
                    if (lengthSquared(P.pos[i] - P.pos[j]) < r2) { fuzeTriggered_ = true; break; }
                }
            }
            if (fuzeTriggered_)
                for (Fuze& f : fuzes_) f.fireAt = time_ + f.delay;
        }
        for (const Fuze& f : fuzes_)
            if (f.fireAt >= 0.0 && time_ >= f.fireAt && !initiatedBody_[f.body]) initiateBody(f.body, f.fireAt, P.pos[f.ref]);
    }
    for (std::size_t i = 0; i < nReal_; ++i) {
        const std::uint16_t b = P.part[i];
        if (!explosiveBody_[b] || initiatedBody_[b]) continue;
        const Material& mat = materials_[P.material[i]];
        if (mat.explosive && P.pressure[i] > mat.explosive->initiationPressure) initiateBody(b, time_, P.pos[i]);
    }
}

// -----------------------------------------------------------------------------
// MOUNTS ("held by the tank"). A piece of armour cut out of a tank has free
// edges where the real vehicle continues. Free, it drifts and tumbles after
// the hit, and its cut edges reflect the impact wave back as tension. A held
// body gets an ABSORBING LAYER along its edges farthest from the shot line:
// particles there are damped, v <- v exp(-rate dt), with the rate growing
// smoothly (w^2) across the band to rate_max = 4 c / band. A gradual layer
// soaks up outgoing waves instead of reflecting them (a rigid clamp would
// reflect them too) and keeps the piece in place. Checked as an absorbing
// edge (session 30): a held block only 5 rod diameters wide gives the depth
// of an 11 D wide block within 4% (79 vs 76 mm), a free one 16% too deep.
//  - The zone follows the shot: it is placed from the projectile's position
//    and direction, with a free zone around the shot path (MountZone).
//  - A held particle that gets damaged, cracked or strongly deformed is
//    released for good: the mount never holds material that is breaking.
//  - The kinetic energy removed is counted (Diagnostics::absorbed), so the
//    energy balance still closes.
// -----------------------------------------------------------------------------
void Solver::setupMounts() {
    const Particles& P = particles_;
    const std::size_t nParts = scenario_.parts.size();
    std::vector<int> bodyHeld(65536, 0), bodyMoving(65536, 0);
    bool any = false;
    for (std::size_t k = 0; k < nParts; ++k) {
        const std::uint16_t id = bodyId(scenario_, k);
        if (scenario_.parts[k].held) { bodyHeld[id] = 1; any = true; }
        if (lengthSquared(scenario_.parts[k].velocity) > 0.0) bodyMoving[id] = 1;
    }
    if (!any) return;
    // Shot line: through the moving bodies' centre of mass, along their momentum.
    double m = 0.0;
    Vec2 c, mv;
    for (std::size_t i = 0; i < nReal_; ++i)
        if (bodyMoving[P.part[i]]) { m += P.mass[i]; c += P.pos[i] * P.mass[i]; mv += P.vel[i] * P.mass[i]; }
    if (m <= 0.0 || lengthSquared(mv) <= 0.0) {
        mountNote_ = "Nothing is moving, so held bodies are not held.";
        return;
    }
    const Vec2 origin = c * (1.0 / m), dir = mv * (1.0 / length(mv));
    auto dist = [&](Vec2 p) { const Vec2 r = p - origin; return std::abs(r.x * dir.y - r.y * dir.x); };
    double projHalf = 0.0;
    for (std::size_t i = 0; i < nReal_; ++i)
        if (bodyMoving[P.part[i]]) projHalf = std::max(projHalf, dist(P.pos[i]));
    const double projDiameter = 2.0 * projHalf + scenario_.dx;
    // Per held body AND per side of the shot line: farthest distance -> zone.
    // Both cut edges are held (a body reaching 144 mm below the shot but 98 mm
    // above was held only below; its free upper end swung out at ~220 m/s).
    auto side = [&](Vec2 p) { const Vec2 r = p - origin; return (r.x * dir.y - r.y * dir.x) >= 0.0 ? 0 : 1; };
    std::vector<double> far(2 * 65536, 0.0);
    for (std::size_t i = 0; i < nReal_; ++i)
        if (bodyHeld[P.part[i]] && !bodyMoving[P.part[i]]) {
            double& f = far[2 * P.part[i] + side(P.pos[i])];
            f = std::max(f, dist(P.pos[i]));
        }
    std::vector<MountZone> zone(2 * 65536);
    std::vector<int> done(65536, 0);
    int skipped = 0;
    for (std::size_t i = 0; i < nReal_; ++i) {
        const std::uint16_t id = P.part[i];
        if (!bodyHeld[id] || bodyMoving[id]) continue;
        if (!done[id]) {
            done[id] = 1;
            zone[2 * id] = mountZone(far[2 * id], projDiameter, scenario_.dx);
            zone[2 * id + 1] = mountZone(far[2 * id + 1], projDiameter, scenario_.dx);
            if (!zone[2 * id].ok && !zone[2 * id + 1].ok) ++skipped;
        }
        const MountZone& z = zone[2 * id + side(P.pos[i])];
        if (!z.ok) continue;
        const double w = std::clamp((dist(P.pos[i]) - z.start) / z.band, 0.0, 1.0);
        if (w <= 0.0) continue;
        const Material& mat = materials_[P.material[i]];
        const double cs = std::sqrt(mat.bulkModulus / mat.density0);
        held_.push_back(i);
        holdRate_.push_back(4.0 * cs / z.band * w * w);
    }
    if (skipped > 0)
        mountNote_ = std::to_string(skipped) + " held bod" + (skipped == 1 ? "y is" : "ies are") +
                     " too close to the shot line to be held (shot near its edge) - left free.";
}

// -----------------------------------------------------------------------------
// EROSION ("flying debris"). Fully broken material carries no tension and no
// shear, but as ordinary particles it still pushes: in front of a projectile
// it piled up, got squeezed (in a 2D slice it cannot escape sideways as real
// debris does in 3D) and burst outward. Professional impact codes erode such
// material. Here it becomes DEBRIS: it feels and exerts no forces and flies
// straight on, keeping its mass, speed and heat - so it is still drawn (small,
// faded) as the debris cloud. When a debris particle runs INTO solid material
// (closer than 0.75 dx to a non-debris particle) it sticks to it: a perfectly
// inelastic collision of the pair, so its momentum is handed to what it hit
// (an eroding rod still pushes the crater bottom) and the lost kinetic energy
// becomes heat. Momentum and energy stay exactly balanced.
// -----------------------------------------------------------------------------
void Solver::stickDebris() {
    Particles& P = particles_;
    // 0.75 dx: more than the 0.71 dx from the middle of a lattice square to its
    // corners, so debris cannot slip between the particles of a solid.
    const double r0sq = 0.5625 * scenario_.dx * scenario_.dx;
    // The hit is shared by the solid material within 1.5 dx (about 9
    // particles): one particle taking every stuck piece's momentum rammed its
    // neighbours and made pressure spikes of ~70 GPa.
    const double shareSq = 2.25 * scenario_.dx * scenario_.dx;
    const std::size_t n = nReal_;
    // Which debris touches solid depends only on positions and flags, which
    // this loop does not change: found on all threads, then applied in index
    // order exactly as before (this phase ran on one thread: ~17% of a tank run).
    std::vector<char>& touch = debrisScratch_;
    touch.assign(n, 0);
    pool_.parallelFor(n, [&](std::size_t b, std::size_t e) {
        for (std::size_t i = b; i < e; ++i) {
            if (P.failed[i] != kDebris) continue;
            for (const std::uint32_t j : grid_.neighbors(i))
                if (j < n && P.failed[j] != kDebris && lengthSquared(P.pos[i] - P.pos[j]) < r0sq) { touch[i] = 1; break; }
        }
    });
    std::vector<std::size_t> group;
    for (std::size_t i = 0; i < n; ++i) {
        if (!touch[i]) continue;
        group.clear();
        for (const std::uint32_t j : grid_.neighbors(i)) {
            if (j >= n || P.failed[j] == kDebris) continue; // ghosts and other debris
            if (lengthSquared(P.pos[i] - P.pos[j]) < shareSq) group.push_back(j);
        }
        // Perfectly inelastic: debris and the group's mean motion end up equal;
        // every group particle gets the same velocity change (its internal
        // motion is untouched). The kinetic energy lost becomes the debris' heat.
        double M = 0.0;
        Vec2 pg;
        for (const std::size_t j : group) { M += P.mass[j]; pg += P.vel[j] * P.mass[j]; }
        const double mi = P.mass[i];
        const Vec2 vg = pg * (1.0 / M), vi = P.vel[i];
        const Vec2 vc = (vi * mi + pg) * (1.0 / (mi + M));
        const Vec2 dvGroup = vc - vg;
        P.energy[i] += 0.5 * M / (mi + M) * lengthSquared(vi - vg); // loss / mi
        P.vel[i] = vc;
        for (const std::size_t j : group) P.vel[j] += dvGroup;
    }
    // A solid particle left (almost) alone among debris is itself a crumb:
    // with fewer than 2 solid neighbours within 1.5 dx its density estimate
    // breaks down (it showed pressure spikes of 40-85 GPa). Make it debris.
    // Solid neighbours are counted on all threads; the pass in index order then
    // marks crumbs and takes each one off the counts of the particles after it,
    // which is exactly what the old one-thread loop saw.
    auto candidate = [&](std::size_t i) {
        return P.failed[i] != kDebris && lengthSquared(P.vel[i]) != 0.0 && !linerBody_[P.part[i]] &&
               !materials_[P.material[i]].explosive; // jets and detonation gas spread out by nature
    };
    std::vector<int>& solid = solidScratch_;
    solid.assign(n, 2);
    pool_.parallelFor(n, [&](std::size_t b, std::size_t e) {
        for (std::size_t i = b; i < e; ++i) {
            if (!candidate(i)) continue;
            int c = 0;
            for (const std::uint32_t j : grid_.neighbors(i))
                if (j != i && j < n && P.failed[j] != kDebris && lengthSquared(P.pos[i] - P.pos[j]) < shareSq) ++c;
            solid[i] = c;
        }
    });
    for (std::size_t i = 0; i < n; ++i) {
        if (solid[i] >= 2 || !candidate(i)) continue; // (also projectile crumbs: a lone particle cannot bend anything)
        P.failed[i] = kDebris;
        P.S[i] = {};
        P.pressure[i] = 0.0;
        for (const std::uint32_t j : grid_.neighbors(i))
            if (j > i && j < n && lengthSquared(P.pos[i] - P.pos[j]) < shareSq) --solid[j];
    }
}

void Solver::applyMounts() {
    Particles& P = particles_;
    std::size_t keep = 0;
    for (std::size_t k = 0; k < held_.size(); ++k) {
        const std::size_t i = held_[k];
        // Held until the metal there actually breaks (a welded-in block is held by the
        // structure until it tears; letting go at the first yield or damage let the
        // edges give way and the whole section fly apart).
        if (P.failed[i] != 0) continue;
        const double before = lengthSquared(P.vel[i]);
        P.vel[i] *= std::exp(-holdRate_[k] * dt_);
        absorbed_ += 0.5 * P.mass[i] * (before - lengthSquared(P.vel[i]));
        held_[keep] = i;
        holdRate_[keep] = holdRate_[k];
        ++keep;
    }
    held_.resize(keep);
    holdRate_.resize(keep);
}

// -----------------------------------------------------------------------------
// One time step.
// -----------------------------------------------------------------------------
void Solver::step() {
    if (finished()) {
        return;
    }
    const int every = scenario_.settings.reorderInterval;
    if (every > 0 && steps_ > 0 && steps_ % static_cast<std::uint64_t>(every) == 0) reorder();
    const std::size_t n = nReal_;
    auto mark = std::chrono::steady_clock::now();
    auto lap = [&](int phase) {
        const auto now = std::chrono::steady_clock::now();
        phaseSeconds_[static_cast<std::size_t>(phase)] += std::chrono::duration<double>(now - mark).count();
        mark = now;
    };

    // 1. Per-particle quantities that neighbours will need.
    planarMass_.resize(n);
    soundSpeed_.resize(n);
    artStress_.resize(n);
    pEff_.resize(n);
    balsara_.resize(n, 1.0); // first step: full viscosity; ghosts appended later are dropped here
    pool_.parallelFor(n, [&](std::size_t b, std::size_t e) {
        for (std::size_t i = b; i < e; ++i) computeDerived(i);
    });
    lap(0);

    // 2. Mirror particles across the axis (axisymmetric only).
    if (axisymmetric_) {
        addAxisGhosts();
    }

    // 3. Who is near whom.
    grid_.build(particles_.pos, kernel_.support(), pool_);
    lap(1);

    // 3b. Every few steps, clean up accumulated density noise.
    const int filterEvery = scenario_.settings.densityFilterInterval;
    if (filterEvery > 0 && steps_ > 0 && steps_ % static_cast<std::uint64_t>(filterEvery) == 0) {
        filterDensity();
    }

    // 4. Time step from the CFL condition.
    dt_ = std::min(stableTimeStep(), scenario_.endTime - time_);
    lap(6);

    // 5. SEMI-IMPLICIT (SYMPLECTIC) EULER - the same idea as in the rigid-body
    //    engine, applied to the velocity <-> stress pair:
    //       v(n+1) = v(n) + dt · a(σ(n))           forces from the current stress
    //       σ(n+1) = σ(n) + dt · f(∇v(n+1))        stress from the NEW velocities
    //       x(n+1) = x(n) + dt · v(n+1)
    //    Using the OLD velocities for the stress update (plain forward Euler)
    //    pumps energy into every vibration: in testing the total energy grew
    //    ~0.3% per microsecond, even in a simple elastic bar collision.
    acc_.resize(n);
    rhoDot_.resize(n);
    eDot_.resize(n);
    SDot_.resize(n);
    strainRate_.resize(n);
    gradCache_.resize(grid_.totalNeighborEntries());
    markAsleep();
    pool_.parallelFor(n, [&](std::size_t b, std::size_t e) {
        for (std::size_t i = b; i < e; ++i) computeForces(i);
    });
    lap(2);
    pool_.parallelFor(n, [&](std::size_t b, std::size_t e) {
        for (std::size_t i = b; i < e; ++i) kick(i);
    });
    if (!held_.empty()) applyMounts();
    if (erode_) stickDebris();
    if (!jets_.empty()) formJets();
    // Ghosts must see the new velocities of the particles they mirror.
    for (std::size_t k = 0; k < ghostSource_.size(); ++k) {
        const Vec2 v = particles_.vel[ghostSource_[k]];
        particles_.vel[n + k] = {v.x, -v.y};
    }
    lap(3);
    pool_.parallelFor(n, [&](std::size_t b, std::size_t e) {
        for (std::size_t i = b; i < e; ++i) computeStrainRates(i);
    });
    lap(4);

    // 6. Advance everything else (ghosts are discarded; rebuilt next step).
    pool_.parallelFor(n, [&](std::size_t b, std::size_t e) {
        for (std::size_t i = b; i < e; ++i) integrate(i);
    });
    particles_.resize(n);
    if (anyExplosive_) checkImpactInitiation();
    lap(5);

    time_ += dt_;
    ++steps_;
}

// -----------------------------------------------------------------------------
// SPALL VOIDS: porosity as a state variable (P-alpha family, Herrmann 1969).
//
// A spalled particle is metal (the "matrix") plus voids of volume fraction φ.
// The matrix has density ρ_s = ρ/(1 − φ) and obeys the material's EOS; the
// particle's pressure is the matrix pressure carried by the remaining area,
//     p = p_EOS(ρ_s, e) · (1 − φ).
// After each step, a RETURN MAPPING (like the plastic radial return, but for
// volume) decides how much of the volume change was voids:
//  - tension beyond the void-growth threshold -> voids grow until it holds,
//      p_grow(φ) = min(spall strength, (2/3) σ_y ln(1/φ))   (Carroll & Holt
//      1972: tension needed to keep voids in a plastic metal growing; large
//      for small voids, small for large ones);
//  - compression -> voids close (at zero matrix pressure) until fully dense;
//  - otherwise the matrix responds elastically and φ stays.
// WHY: first tried "spalled = no tension at all" (p = max(p, 0)). Then every
// noisy SPH step that said "expand" was accepted for free while "compress"
// was resisted - porosity ratcheted up from noise alone in the shearing flow
// at a Taylor rod's face (0 -> 25% in 1 us) and the rod blew up once voids
// coalesced. Here the matrix pushes back elastically on noise, and voids grow
// only under real, sustained tension.
// -----------------------------------------------------------------------------
namespace {
double porousPressure(const Material& mat, double rho, double e, double phi) {
    return mat.pressure(rho / (1.0 - phi), e) * (1.0 - phi);
}
} // namespace

void Solver::updatePorosity(std::size_t i) {
    Particles& P = particles_;
    const Material& mat = materials_[P.material[i]];
    const double rho = P.rho[i], e = P.energy[i];
    const double phi0 = scenario_.settings.initialPorosity;
    const double yield = mat.yieldStress(P.plasticStrain[i], P.plasticRate[i], P.temperature[i]);
    auto grow = [&](double phi) {
        return std::min(mat.spallStrength, 2.0 / 3.0 * yield * std::log(1.0 / std::max(phi, phi0)));
    };
    double phi = P.porosity[i];
    double p = porousPressure(mat, rho, e, phi);
    if (p < -grow(phi)) {
        // Voids grow: find φ' ≥ φ with p(φ') = −p_grow(φ'). Raising φ makes the
        // matrix denser (less tension) and lowers the threshold - one root.
        double lo = phi, hi = 0.99;
        for (int it = 0; it < 60; ++it) {
            const double mid = 0.5 * (lo + hi);
            if (porousPressure(mat, rho, e, mid) + grow(mid) < 0.0) lo = mid;
            else hi = mid;
        }
        phi = hi;
    } else if (p > 0.0 && phi > 0.0) {
        // Voids close under compression, at zero matrix pressure, until dense.
        if (mat.pressure(rho, e) >= 0.0) {
            phi = 0.0;
        } else {
            double lo = 0.0, hi = phi;
            for (int it = 0; it < 60; ++it) {
                const double mid = 0.5 * (lo + hi);
                if (porousPressure(mat, rho, e, mid) < 0.0) lo = mid;
                else hi = mid;
            }
            phi = hi;
        }
    }
    P.porosity[i] = phi;
    P.pressure[i] = porousPressure(mat, rho, e, phi);
}

// Same body, and both particles can carry shear between them: intact, or
// fractured (not molten) but both squeezed - then friction holds them (see
// SolverSettings::failedFriction). Symmetric in i and j, so the pair sums stay
// consistent.
bool Solver::bonded(std::size_t i, std::size_t j) const {
    const Particles& P = particles_;
    if (P.part[j] != P.part[i]) return false;
    const std::uint8_t fi = P.failed[i], fj = P.failed[j];
    if (!fullyFailed(fi) && !fullyFailed(fj)) return true;
    if (scenario_.settings.failedFriction <= 0.0) return false;
    auto frictional = [](std::uint8_t f) { return f == kIntact || f == kSpall || f == kDuctile; };
    return frictional(fi) && frictional(fj) && P.pressure[i] > 0.0 && P.pressure[j] > 0.0;
}

// -----------------------------------------------------------------------------
// ASLEEP particles: armour the impact has not reached yet. A particle that is
// at rest with zero stress, zero pressure and no artificial stress, among
// neighbours that are all the same (or debris / forming jet, which both passes
// skip), gets exactly zero from the force and strain-rate sums: every stress
// term is 0, no pair approaches (no viscosity), every velocity difference is
// 0. So it skips both passes and gets those zeros directly - bit-identical
// results. It wakes the step anything near it moves or carries stress.
// -----------------------------------------------------------------------------
void Solver::markAsleep() {
    const Particles& P = particles_;
    const std::size_t total = P.pos.size(), n = nReal_; // (ghosts included: they are neighbours too)
    asleep_.assign(n, 0);
    if (sleepOver_) return;
    still_.resize(total);
    pool_.parallelFor(total, [&](std::size_t b, std::size_t e) {
        for (std::size_t j = b; j < e; ++j) {
            const SymTensor& S = P.S[j];
            const SymTensor& R = artStress_[j];
            still_[j] = P.failed[j] == kDebris || forming(static_cast<std::uint32_t>(j)) ||
                        (P.vel[j].x == 0.0 && P.vel[j].y == 0.0 && S.xx == 0.0 && S.yy == 0.0 && S.xy == 0.0 &&
                         S.zz == 0.0 && P.pressure[j] == 0.0 && pEff_[j] == 0.0 && R.xx == 0.0 && R.yy == 0.0 &&
                         R.xy == 0.0 && R.zz == 0.0);
        }
    });
    pool_.parallelFor(n, [&](std::size_t b, std::size_t e) {
        for (std::size_t i = b; i < e; ++i) {
            if (!still_[i] || P.failed[i] == kDebris || forming(static_cast<std::uint32_t>(i))) continue;
            bool ok = true;
            for (const std::uint32_t j : grid_.neighbors(i))
                if (!still_[j]) { ok = false; break; }
            asleep_[i] = ok;
        }
    });
    // Disturbed material practically never comes exactly to rest again: once nothing is asleep, stop checking.
    if (steps_ > 0 && std::find(asleep_.begin(), asleep_.end(), char{1}) == asleep_.end()) sleepOver_ = true;
}

void Solver::computeDerived(std::size_t i) {
    const Particles& P = particles_;
    const Material& mat = materials_[P.material[i]];
    planarMass_[i] = axisymmetric_ ? P.mass[i] / (2.0 * kPi * P.pos[i].y) : P.mass[i];
    soundSpeed_[i] = mat.soundSpeed(P.rho[i], P.energy[i]);
    // Pressure used in forces and pressure work. Fully failed material carries
    // no tension at all - including in the HOOP force −σθθ/(ρr), which is not
    // a pair term. Without this, a particle that had just failed (density 5%
    // low -> EOS says −20 GPa) got a hoop push of σθθ/(ρr) near the axis and
    // flew off at 1000 m/s. (Spalled: porous pressure from updatePorosity.)
    pEff_[i] = fullyFailed(P.failed[i]) ? std::max(P.pressure[i], 0.0) : P.pressure[i];

    // Artificial stress: only for tensile (positive) principal stresses.
    const Principal2D pr = principal(totalStress(P.S[i], P.pressure[i]));
    const double k = -artStressEps_ / (P.rho[i] * P.rho[i]);
    const double r1 = pr.s1 > 0.0 ? k * pr.s1 : 0.0;
    const double r2 = pr.s2 > 0.0 ? k * pr.s2 : 0.0;
    // Rotate back from principal axes to x-y.
    artStress_[i] = {pr.c * pr.c * r1 + pr.s * pr.s * r2, pr.s * pr.s * r1 + pr.c * pr.c * r2,
                     pr.c * pr.s * (r1 - r2), 0.0};
}

void Solver::addAxisGhosts() {
    const double reach = kernel_.support();
    ghostSource_.clear();
    for (std::size_t i = 0; i < nReal_; ++i) {
        if (particles_.pos[i].y >= reach || particles_.failed[i] == kDebris) {
            continue;
        }
        ghostSource_.push_back(static_cast<std::uint32_t>(i));
        const std::size_t g = particles_.pushCopy(i);
        // Mirror image in the axis: y -> −y. Under that reflection vy and the
        // shear stress σxy change sign; everything else is unchanged.
        particles_.pos[g].y = -particles_.pos[g].y;
        particles_.vel[g].y = -particles_.vel[g].y;
        particles_.S[g].xy = -particles_.S[g].xy;
        planarMass_.push_back(planarMass_[i]);
        soundSpeed_.push_back(soundSpeed_[i]);
        pEff_.push_back(pEff_[i]);
        balsara_.push_back(balsara_[i]);
        SymTensor r = artStress_[i];
        r.xy = -r.xy;
        artStress_.push_back(r);
    }
}

// -----------------------------------------------------------------------------
// SHEPARD DENSITY FILTER (Colagrossi & Landrini 2003)
//
// Density comes from integrating dρ/dt = −ρ∇·v. Each step's SPH estimate of
// ∇·v has a small error that depends on how disordered the particles are.
// In a long, violent plastic flow (particles shearing past each other for
// thousands of steps) these errors add up: some particles drift too dense,
// others too light - and a 5% density deficit in copper means ~7 GPa of fake
// TENSION. In the Taylor bar test this drift blew the simulation up, in both
// geometry modes, and worse at finer resolution (more steps, more drift).
//
// The filter resets each particle's density to a smoothed average of its own
// body's neighbourhood:
//
//     ρ_i ← Σ_j m_j W_ij / Σ_j (m_j/ρ_j) W_ij        (j includes i itself)
//
// The denominator normalises the kernel, so particles at free surfaces (with
// neighbours on one side only) keep their correct density. Smooth density
// fields pass through unchanged; only particle-scale noise is removed.
//
// Applied only where the material has flowed plastically (εp above a
// threshold): that's where the particles get disordered and the drift
// happens. In ordered elastic material the filter would only smear genuine,
// sharp stress concentrations (e.g. a contact zone a few particles wide).
// -----------------------------------------------------------------------------
void Solver::filterDensity() {
    Particles& P = particles_;
    const std::size_t n = nReal_;
    filteredRho_.resize(n);
    const double w0 = kernel_.W(0.0);
    const double minStrain = scenario_.settings.densityFilterMinPlasticStrain;
    pool_.parallelFor(n, [&](std::size_t b, std::size_t e) {
        for (std::size_t i = b; i < e; ++i) {
            // (Explosives: their pressure depends on the burnt fraction, see the
            // programmed burn; recomputing it from the products' EOS gave unburnt
            // C-4 ~9 GPa out of nothing every 20 steps.)
            if (P.plasticStrain[i] < minStrain || P.failed[i] || materials_[P.material[i]].isCeramic() ||
                materials_[P.material[i]].explosive) {
                filteredRho_[i] = P.rho[i]; // ordered elastic material: leave untouched
                continue;
            }
            double num = planarMass_[i] * w0;
            double den = planarMass_[i] / P.rho[i] * w0;
            for (const std::uint32_t j : grid_.neighbors(i)) {
                if (P.part[j] != P.part[i] || P.material[j] != P.material[i] || P.failed[j]) continue;
                const double w = kernel_.W(length(P.pos[i] - P.pos[j]));
                num += planarMass_[j] * w;
                den += planarMass_[j] / P.rho[j] * w;
            }
            filteredRho_[i] = num / den;
        }
    });
    pool_.parallelFor(n, [&](std::size_t b, std::size_t e) {
        for (std::size_t i = b; i < e; ++i) {
            if (filteredRho_[i] == P.rho[i]) continue; // left untouched: keep its pressure (porous, burning, ...)
            P.rho[i] = filteredRho_[i];
            P.pressure[i] = materials_[P.material[i]].pressure(P.rho[i], P.energy[i]);
        }
    });
}

// CFL condition (Courant-Friedrichs-Lewy): information must not travel more
// than a fraction of a particle spacing per step, otherwise the explicit
// scheme blows up. The fastest signal is a sound wave riding on the flow:
//     dt = CFL · min_i  h / (c_i + |v_i|)
// Steel: c ≈ 5900 m/s, h = 0.65 mm  ->  dt ≈ 0.25 · 0.65e-3 / 5900 ≈ 28 ns.
//
// AXISYMMETRIC SAFETY NET: the hoop terms divide by the radius r. A particle
// near the axis that moves outward by δ gets hoop strain δ/r, and the
// resulting force also scales with 1/r: it behaves like a spring with natural
// frequency ω ≈ c / r. An explicit scheme is only stable if ω·dt stays small,
// so very close to the axis the relevant length is r, not h: L = min(h, k·r).
// (During development the axis row exploded; the real cause turned out to be
// the integration order - see step() - but this limit protects particles
// that deformation pushes towards the axis.)
double Solver::stableTimeStep() const {
    const double h = kernel_.h();
    const double k = scenario_.settings.axisTimeStepFactor;
    double dt = 1e30;
    for (std::size_t i = 0; i < nReal_; ++i) {
        if (particles_.failed[i] == kDebris) continue; // no interactions: no stability limit
        // Same for a particle with no solid neighbours. In axisymmetry a lone fragment
        // flying outward is a ring thinning as 1/r, so its sound speed keeps climbing:
        // it alone shrank dt ~2x and stalled runs halfway through the penetration.
        const auto nb = grid_.neighbors(i);
        if (std::none_of(nb.begin(), nb.end(), [&](std::uint32_t j) { return particles_.failed[j] != kDebris; }))
            continue;
        const double signal = soundSpeed_[i] + length(particles_.vel[i]);
        const double len = axisymmetric_ ? std::min(h, k * particles_.pos[i].y) : h;
        if (len / signal < dt) { dt = len / signal; dtLimiter_ = i; }
    }
    return scenario_.settings.cfl * dt;
}

// -----------------------------------------------------------------------------
// Pass A: velocity gradient -> density rate, deviatoric stress rate, work.
// -----------------------------------------------------------------------------
void Solver::computeStrainRates(std::size_t i) {
    const Particles& P = particles_;
    const Vec2 xi = P.pos[i];
    const Vec2 vi = P.vel[i];
    // Two gradients:
    //  - gradSame: same body only. Drives shear (different bodies slide past
    //    each other without friction).
    //  - gradAll: also includes OTHER bodies, so contact can squeeze a body
    //    (density and pressure rise, which produces the contact force) and
    //    release it again as the bodies rebound. But once the contact has
    //    fully unloaded (neither particle compressed, p ≤ 0), a neighbour of
    //    another body moving AWAY must not count as "my material being
    //    stretched": contact can't pull, so that stretching is fake, and it
    //    would build up huge tension (and energy) at the interface of two
    //    bodies that have bounced apart. Such neighbours are treated as
    //    co-moving.
    // Asleep (see markAsleep): its stress is zero; if every velocity it sees is still zero after this step's
    // kick, every gradient is zero and so are all the rates. A neighbour the wave reached this step has moved:
    // then compute in full (with the kernel gradients worked out here - computeForces skipped them).
    const bool asleep = asleep_[i] != 0;
    if (asleep && vi.x == 0.0 && vi.y == 0.0 && P.failed[i] != kDebris) {
        bool still = true;
        for (const std::uint32_t j : grid_.neighbors(i)) {
            if (P.failed[j] == kDebris || forming(j) || gasJetDecoupled(i, j)) continue;
            if (P.vel[j].x != 0.0 || P.vel[j].y != 0.0) { still = false; break; }
        }
        if (still) {
            rhoDot_[i] = 0.0;
            SDot_[i] = {};
            strainRate_[i] = 0.0;
            balsara_[i] = 0.0; // div 0 / (0 + 0 + 1e-4 c/h)
            return;             // (eDot_ stays 0 from computeForces)
        }
    }
    if (P.failed[i] == kDebris || forming(static_cast<std::uint32_t>(i))) { // flying debris / forming jet: only its position changes
        rhoDot_[i] = 0.0;
        SDot_[i] = {};
        strainRate_[i] = 0.0;
        balsara_[i] = 1.0;
        return;
    }
    Mat2 gradAll, gradSame, mAll, mSame;
    const Vec2* gwIn = gradCache_.data() + grid_.firstEntry(i);
    for (const std::uint32_t j : grid_.neighbors(i)) {
        const Vec2 cached = asleep ? Vec2{} : *gwIn++; // from computeForces (same positions)
        if (P.failed[j] == kDebris || forming(j) || gasJetDecoupled(i, j)) continue;
        const Vec2 d = xi - P.pos[j];
        if (lengthSquared(d) <= 0.0) continue;
        const Vec2 gw = asleep ? kernel_.gradW(d, std::sqrt(lengthSquared(d))) : cached;
        const double vol = planarMass_[j] / P.rho[j];
        const Vec2 relVel = P.vel[j] - vi;
        const Mat2 dv = outer(relVel * vol, gw);
        const Mat2 dxm = outer((P.pos[j] - xi) * vol, gw);
        mAll += dxm;
        if (bonded(i, j)) { // same body and intact (or fractured but squeezed: friction)
            gradAll += dv;
            gradSame += dv;
            mSame += dxm;
        } else {
            // (v_j − v_i)·(x_i − x_j) > 0  <=>  approaching.
            // "i is compressed" (not "either is"): the contact force on i uses
            // max(p_i, 0), and counting j here exactly when that force can act
            // keeps the energy books balanced.
            const bool approaching = dot(relVel, d) > 0.0;
            if (approaching || P.pressure[i] > 0.0) {
                gradAll += dv;
            }
        }
    }
    // ENERGY CONSISTENCY: the density rate and the pressure work use the plain
    // (uncorrected) SPH divergence - the same discrete operator as the
    // symmetric pressure force in computeForces(). Then the work done by
    // pressure forces equals the change in stored energy exactly, and the
    // total energy is conserved. The gradient correction is applied only to
    // the shear (deviatoric) strain rate, where accuracy at free surfaces
    // matters more.
    const double hoop = axisymmetric_ ? vi.y / xi.y : 0.0; // vr / r
    // Raw (uncorrected) divergences for the pressure work, split into own body
    // and other bodies: contact can only push, so contact work uses max(p, 0),
    // exactly like the contact force (ENERGY-COMPATIBLE FORCES).
    const double rawDivSame = gradSame.trace() + hoop;
    const double rawDivOther = gradAll.trace() - gradSame.trace();
    if (scenario_.settings.gradientCorrection && scenario_.settings.correctedContinuity) {
        gradAll = correctGradient(gradAll, mAll);
    }
    const double divergence = gradAll.trace() + hoop;
    // The shear WORK S:ε̇ must also use the uncorrected gradient, for the same
    // reason. In elastic deformation a mismatch is harmless (the error is
    // stored and given back), but plastic work is dissipated for good, so a
    // mismatch accumulates: it made a plastic disc collision gain ~26% energy.
    const Mat2 rawSame = gradSame;
    if (scenario_.settings.gradientCorrection) {
        gradSame = correctGradient(gradSame, mSame);
    }
    rhoDot_[i] = -P.rho[i] * divergence;

    // Strain rate ε̇ = sym(∇v) and spin ω = antisym(∇v), same-part gradient.
    // gradSame.m01 = ∂vx/∂y, gradSame.m10 = ∂vy/∂x
    const double exx = gradSame.m00;
    const double eyy = gradSame.m11;
    const double exy = 0.5 * (gradSame.m01 + gradSame.m10);
    const double ezz = hoop; // plane strain: 0 (can't stretch in z); axisym: hoop
    const double meanRate = (exx + eyy + ezz) / 3.0;
    const double wxy = 0.5 * (gradSame.m01 - gradSame.m10);

    // Balsara factor for next step's artificial viscosity. Compression is
    // measured with gradAll so that contact between bodies counts (at first
    // touch a body's own particles are not yet compressed). Curl: the only
    // non-zero component in 2D / axisymmetry, ∂vy/∂x − ∂vx/∂y.
    {
        const double divAbs = std::abs(divergence);
        const double curlAbs = std::abs(gradSame.m10 - gradSame.m01);
        balsara_[i] = divAbs / (divAbs + curlAbs + 1e-4 * soundSpeed_[i] / kernel_.h());
    }

    // Effective (von Mises) strain rate sqrt(2/3 ε̇':ε̇') of the deviatoric
    // strain rate ε̇' - one number for "how fast is this being sheared",
    // used by Johnson-Cook rate hardening.
    {
        const double dxx = exx - meanRate, dyy = eyy - meanRate, dzz = ezz - meanRate;
        strainRate_[i] = std::sqrt(2.0 / 3.0 * (dxx * dxx + dyy * dyy + dzz * dzz + 2.0 * exy * exy));
    }

    // Hooke's law in rate form + Jaumann rotation of the existing stress:
    //   dS/dt = 2G (ε̇ − ⅓tr(ε̇) I) + W·S − S·W     (2D: only W_xy is non-zero)
    const double G = materials_[P.material[i]].shearModulus;
    const SymTensor& S = P.S[i];
    SDot_[i] = {2.0 * G * (exx - meanRate) + 2.0 * wxy * S.xy,
                2.0 * G * (eyy - meanRate) - 2.0 * wxy * S.xy,
                2.0 * G * exy + wxy * (S.yy - S.xx),
                2.0 * G * (ezz - meanRate)};

    // Work done on the particle per unit mass: (−p ∇·v + S:ε̇) / ρ, both with
    // the uncorrected operators (energy consistency, see above).
    // (Added to the viscous heating already stored by computeForces.)
    const double wxx = rawSame.m00, wyy = rawSame.m11, wxyRate = 0.5 * (rawSame.m01 + rawSame.m10);
    const double sDotEps = S.xx * wxx + S.yy * wyy + S.zz * ezz + 2.0 * S.xy * wxyRate;
    const double pWork = pEff_[i]; // must match the force (sigmaI)
    eDot_[i] += (-pWork * rawDivSame - std::max(P.pressure[i], 0.0) * rawDivOther + sDotEps) / P.rho[i];
}

// -----------------------------------------------------------------------------
// Pass B: forces (acceleration) and viscous heating.
// -----------------------------------------------------------------------------
void Solver::computeForces(std::size_t i) {
    const Particles& P = particles_;
    const SolverSettings& s = scenario_.settings;
    const Vec2 xi = P.pos[i];
    const Vec2 vi = P.vel[i];
    const double rhoI = P.rho[i];
    const SymTensor sigmaI = totalStress(P.S[i], pEff_[i]);
    const double contactI = -std::max(P.pressure[i], 0.0);
    const double h = kernel_.h();
    // Ring radius (axisymmetric) or 1 (plane strain). See ENERGY-COMPATIBLE FORCES.
    const double rI = axisymmetric_ ? xi.y : 1.0;

    if (asleep_[i]) { // still and unstressed among still, unstressed neighbours: the pair sums are exactly zero
        acc_[i] = {};
        eDot_[i] = 0.0;
        return;
    }
    if (P.failed[i] == kDebris || forming(static_cast<std::uint32_t>(i))) {
        acc_[i] = {};
        eDot_[i] = 0.0;
        // (this step's flags may change before computeStrainRates - stickDebris - so fill the cache anyway)
        Vec2* out = gradCache_.data() + grid_.firstEntry(i);
        for (const std::uint32_t j : grid_.neighbors(i)) {
            const Vec2 d = xi - P.pos[j];
            *out++ = kernel_.gradW(d, std::sqrt(lengthSquared(d)));
        }
        return;
    }
    Vec2 acc;
    double viscousHeating = 0.0;
    double artStressWork = 0.0;
    // The kernel gradient of every pair is saved for computeStrainRates(): positions do not change between the
    // two passes, so it is the same value (kick, mounts, debris and jets change velocities and flags only).
    Vec2* gwOut = gradCache_.data() + grid_.firstEntry(i);
    for (const std::uint32_t j : grid_.neighbors(i)) {
        const Vec2 d = xi - P.pos[j];
        const double r2 = lengthSquared(d);
        const double r = std::sqrt(r2);
        const Vec2 gw = kernel_.gradW(d, r);
        *gwOut++ = gw;
        if (P.failed[j] == kDebris || forming(j) || gasJetDecoupled(i, j)) continue;
        if (r2 <= 0.0) continue;
        const double rhoJ = P.rho[j];
        // Bonded = same body and neither particle failed (see FAILURE).
        const bool samePart = bonded(i, j);
        // Ghosts sit at −r but are the same ring as their source: use |r|.
        const double rJ = axisymmetric_ ? std::abs(P.pos[j].y) : 1.0;
        const double ringRatio = rJ / rI;            // m_j / m_i per unit planar mass
        const double pairWeight = 0.5 * (rI + rJ) / rI; // symmetric pair forces (viscosity, art. stress)

        // Stress part, already divided by ρ_i ρ_j and weighted (see header).
        SymTensor T;
        if (samePart) {
            T = (sigmaI + totalStress(P.S[j], pEff_[j]) * ringRatio) *
                (1.0 / (rhoI * rhoJ));
        } else {
            const double c = (contactI - std::max(P.pressure[j], 0.0) * ringRatio) / (rhoI * rhoJ);
            T = {c, c, 0.0, 0.0};
        }

        // Artificial viscosity (approaching particles only).
        const Vec2 vij = vi - P.vel[j];
        const double vr = dot(vij, d);
        if (vr < 0.0) {
            const double mu = h * vr / (r2 + 0.01 * h * h);
            const double cBar = 0.5 * (soundSpeed_[i] + soundSpeed_[j]);
            const double rhoBar = 0.5 * (rhoI + rhoJ);
            const double fBal = s.balsaraSwitch ? std::max(s.balsaraMin, 0.5 * (balsara_[i] + balsara_[j])) : 1.0;
            const double pi = fBal * (-s.viscAlpha * cBar * mu + s.viscBeta * mu * mu) / rhoBar * pairWeight;
            T.xx -= pi;
            T.yy -= pi;
            viscousHeating += 0.5 * planarMass_[j] * pi * dot(vij, gw);
        }

        // Artificial stress against tensile clumping (within one body).
        // NOT between a particle and the axis ghosts (j ≥ nReal_): in tension
        // the term repels, and repelling your own mirror image pushes you away
        // from the axis -> the ring expands -> more tension -> more repulsion.
        // That feedback blew up the axis row in the Taylor bar test.
        if (samePart && artStressEps_ > 0.0 && j < nReal_) {
            const double f = kernel_.W(r) / wAtSpacing_;
            const double f2 = f * f; // the default n = 4 without pow (it ran for every pair)
            const double fn = s.artStressN == 4 ? f2 * f2 : std::pow(f, s.artStressN);
            const SymTensor R = (artStress_[i] + artStress_[j]) * (fn * pairWeight);
            T += R;
            // Its work must enter the energy equation like any other pair
            // force (same split as viscous heating), otherwise it creates
            // energy: +4% in a plane-strain ball impact.
            artStressWork += 0.5 * planarMass_[j] * dot(R * gw, P.vel[j] - vi);
        }

        acc += (T * gw) * planarMass_[j];
    }

    if (axisymmetric_) {
        // Only the hoop stress: the σxy/r and σyy/r terms come out of the
        // ring-mass factor in the pair sum (see ENERGY-COMPATIBLE FORCES).
        acc.y -= sigmaI.zz / (rhoI * xi.y);
    }

    acc_[i] = acc;
    eDot_[i] = viscousHeating + artStressWork; // the work term is added in computeStrainRates
}

// -----------------------------------------------------------------------------
// Time integration (semi-implicit Euler, as in the rigid-body engine:
// velocity first, then position with the new velocity).
// -----------------------------------------------------------------------------
void Solver::kick(std::size_t i) { particles_.vel[i] += acc_[i] * dt_; }

// -----------------------------------------------------------------------------
// CERAMICS: Johnson-Holmquist JH-2 (see Material.h). Called from integrate()
// with the elastic trial deviatoric stress S, after density and energy are
// updated.
//  1. Pressure: polynomial EOS + this particle's bulking pressure ΔP.
//  2. Strength between intact and rubble according to damage D; radial return.
//  3. Damage grows with plastic strain: ΔD = Δεp / εpf(P).
//  4. Bulking: the strength drop releases elastic shear energy
//     U = σ_y²/(6G); a share beta of it becomes pressure (Johnson & Holmquist):
//       ΔP_new = −K1 μ + sqrt((K1 μ + ΔP_old)² + 2 beta K1 ΔU)
//  5. Tension is limited to −T (1 − D): rubble cannot be pulled.
// The stored pressure is what forces and pressure work use (pEff), so the
// energy books stay exact. Ceramic particles never become "fully failed":
// rubble keeps its pressure-dependent strength - the heart of the model.
// -----------------------------------------------------------------------------
void Solver::integrateCeramic(std::size_t i, SymTensor S, const JohnsonHolmquist2& jh) {
    Particles& P = particles_;
    const Material& mat = materials_[P.material[i]];
    const double K1 = std::get_if<PolynomialEos>(&mat.eos) ? std::get<PolynomialEos>(mat.eos).K1 : mat.bulkModulus;
    const double mu = P.rho[i] / mat.density0 - 1.0;
    const double tStar = jh.T / jh.PHEL;
    const double rateTerm =
        1.0 + jh.C * std::log(std::max(P.plasticRate[i] / jh.refStrainRate, 1.0));
    auto strength = [&](double p, double D) { // σ_y in Pa at pressure p and damage D
        const double pStar = p / jh.PHEL;
        const double intact = pStar + tStar > 0.0 ? jh.A * std::pow(pStar + tStar, jh.N) * rateTerm : 0.0;
        const double rubble = pStar > 0.0 ? std::min(jh.B * std::pow(pStar, jh.M) * rateTerm, jh.fracturedMax) : 0.0;
        return std::max(intact - D * (intact - rubble), 0.0) * jh.sigmaHEL;
    };
    double D = std::min(P.damage[i], 1.0);
    double p = mat.pressure(P.rho[i], P.energy[i]) + P.bulking[i];
    p = std::max(p, -jh.T * (1.0 - D));

    // Radial return onto the current (damaged) strength.
    const double yield = strength(p, D);
    const double vm = vonMises(S);
    double dEp = 0.0;
    P.plasticRate[i] = 0.0;
    if (vm > yield) {
        S = vm > 0.0 ? S * (yield / vm) : S;
        dEp = (vm - yield) / (3.0 * mat.shearModulus);
        P.plasticStrain[i] += dEp;
        P.plasticRate[i] = dEp / dt_;
        P.temperature[i] += mat.taylorQuinney * yield * dEp / (P.rho[i] * mat.specificHeat);
    }
    // Damage; in tension the strain to fracture is tiny, so it cracks at once.
    if (scenario_.settings.failure && dEp > 0.0 && D < 1.0) {
        const double x = p / jh.PHEL + tStar;
        const double epf = x > 0.0 ? std::max(jh.D1 * std::pow(x, jh.D2), 1e-6) : 1e-6;
        const double Dnew = std::min(D + dEp / epf, 1.0);
        // Bulking from the released elastic energy (per unit volume).
        const double sOld = strength(p, D), sNew = strength(p, Dnew);
        const double dU = std::max((sOld * sOld - sNew * sNew) / (6.0 * mat.shearModulus), 0.0);
        const double k1mu = K1 * mu;
        const double dPold = P.bulking[i];
        P.bulking[i] = std::max(-k1mu + std::sqrt((k1mu + dPold) * (k1mu + dPold) + 2.0 * jh.beta * K1 * dU), dPold);
        D = Dnew;
        P.damage[i] = D;
        p = std::max(mat.pressure(P.rho[i], P.energy[i]) + P.bulking[i], -jh.T * (1.0 - D));
    }
    P.S[i] = S;
    P.pressure[i] = p;
}

void Solver::integrate(std::size_t i) {
    Particles& P = particles_;
    const Material& mat = materials_[P.material[i]];

    P.pos[i] += P.vel[i] * dt_; // velocity was already updated in kick()
    // Density can't physically drop to zero; guard against runaway expansion.
    P.rho[i] = std::max(P.rho[i] + rhoDot_[i] * dt_, 0.05 * mat.density0);
    P.energy[i] += eDot_[i] * dt_;

    // ---- Plasticity: radial return (Wilkins 1964) ----
    // 1. Elastic TRIAL: assume the step was purely elastic.
    SymTensor S = P.S[i] + SDot_[i] * dt_;
    // 2. Compare with the yield stress. In stress space, the states the metal
    //    can carry form a cylinder (von Mises: σ_vm ≤ σ_y). If the trial
    //    stress lies outside, the excess deformation was PLASTIC.
    //    Rate for Johnson-Cook: the PLASTIC strain rate of the previous step
    //    (the measure JC fitted their constants with). The total strain rate
    //    is noisy in SPH - particle jitter gives short spikes that would add
    //    spurious rate hardening.
    if (const auto* jh = std::get_if<JohnsonHolmquist2>(&mat.strength)) {
        integrateCeramic(i, S, *jh); // JH-2 (ceramics): own strength, damage and bulking
    } else {
        const double rate = scenario_.settings.plasticRateForJohnsonCook ? P.plasticRate[i] : strainRate_[i];
        const double yield = mat.yieldStress(P.plasticStrain[i], rate, P.temperature[i]);
        const double vm = vonMises(S);
        P.plasticRate[i] = 0.0;
        double dEp = 0.0;
        if (vm > yield) {
            // 3. RETURN: scale the deviatoric stress straight back ("radially")
            //    onto the cylinder. The direction of S is kept, only its size
            //    shrinks to the yield stress.
            S = S * (yield / vm);
            // 4. The plastic strain increment that this corresponds to: the
            //    elastic trial overshot by (vm − σ_y), and in shear the stiffness
            //    is 3G (σ_vm = 3G·ε_eff for deviatoric strain), so
            //        Δεp = (vm − σ_y) / (3G)
            dEp = (vm - yield) / (3.0 * mat.shearModulus);
            P.plasticStrain[i] += dEp;
            P.plasticRate[i] = dEp / dt_;
            // 5. Plastic work per unit volume = σ_y · Δεp. ~90% becomes heat
            //    (Taylor-Quinney factor): ΔT = χ σ_y Δεp / (ρ c_v).
            //    (The work itself is already in the energy equation via S:ε̇.)
            P.temperature[i] += mat.taylorQuinney * yield * dEp / (P.rho[i] * mat.specificHeat);
        }
        P.S[i] = S;
        if (P.failed[i] == kSpall) {
            updatePorosity(i); // sets pressure from matrix EOS + voids
        } else {
            P.pressure[i] = mat.pressure(P.rho[i], P.energy[i]);
        }
        if (mat.explosive) { // programmed burn (see setupExplosives)
            const Explosive& ex = *mat.explosive;
            // shortcut: programmed burn reaches only ~the constant-volume explosion
            // pressure (~11-15 GPa for C-4 vs the 28 GPa CJ pressure) - checked with
            // a stiff unreacted Hugoniot, beta burn and a lagged lighting front, none
            // got the squeeze-driven front to take over (README, Explosives).
            const double front = (time_ + dt_ - P.burnTime[i]) * ex.detonationVelocity;
            const double F = std::max(P.burn[i], std::clamp(front / (2.0 * kernel_.h()), 0.0, 1.0));
            if (F > P.burn[i]) {
                P.energy[i] += (F - P.burn[i]) * ex.E0 / mat.density0;
                P.burn[i] = F;
            }
            const double unburnt = ex.unreactedBulk * (P.rho[i] / mat.density0 - 1.0);
            const double products = F > 0.0 ? mat.pressure(P.rho[i], P.energy[i]) : 0.0;
            P.pressure[i] = std::max(F * products + (1.0 - F) * unburnt, 0.0);
        }

        // ---- Failure (Stage C) ----
        if (scenario_.settings.failure && !fullyFailed(P.failed[i])) {
            if (dEp > 0.0 && mat.failure) {
                // Triaxiality σ* = −p/σ_vm with the returned stress (σ_vm = σ_y).
                const double triax = -P.pressure[i] / std::max(vonMises(S), 1.0);
                P.damage[i] += dEp / mat.fractureStrain(triax, P.plasticRate[i], P.temperature[i]);
            }
            // Spall needs SUSTAINED tension: at least the time a sound wave takes
            // to cross one smoothing length, the shortest pulse the particles can
            // resolve; shorter spikes are numerical. Measured spall strengths come
            // from pulses of tens of ns to µs.
            if (P.pressure[i] < -mat.spallStrength) {
                P.spallTime[i] += dt_;
            } else {
                P.spallTime[i] = 0.0;
            }
            const double resolvable = std::max(kernel_.h() / mat.soundSpeed(mat.density0), scenario_.settings.spallIncubationTime);
            if (P.damage[i] >= 1.0 || (!mat.explosive && P.rho[i] < 0.5 * mat.density0)) {
                // Damage, or a solid stretched to twice its volume: torn apart
                // (a thin rubber layer can be pulled this far between plates
                // and then run away numerically).
                P.failed[i] = kDuctile;
            } else if (P.temperature[i] >= mat.meltTemperature()) {
                P.failed[i] = kMelted;
            } else if (P.failed[i] == kIntact && P.spallTime[i] >= resolvable) {
                // Voids nucleate; relax the tension onto the growth threshold now.
                P.failed[i] = kSpall;
                P.porosity[i] = scenario_.settings.initialPorosity;
                updatePorosity(i);
            } else if (P.failed[i] == kSpall && P.porosity[i] >= scenario_.settings.coalescencePorosity) {
                // Voids COALESCE: the ligaments between them tear and the
                // material separates completely.
                P.failed[i] = kDuctile;
            }
        }
        if (erode_ && fullyFailed(P.failed[i]) && P.failed[i] != kDebris && !projectileBody_[P.part[i]])
            P.failed[i] = kDebris; // erosion: becomes flying debris (stickDebris)
        if (P.failed[i] == kDuctile && scenario_.settings.failedFriction > 0.0 && P.pressure[i] > 0.0) {
            // Fractured but squeezed: the pieces grind on each other - Coulomb
            // friction mu * p, never more than the intact strength (optional,
            // off by default; see SolverSettings::failedFriction).
            const double yieldF = std::min(yield, scenario_.settings.failedFriction * P.pressure[i]);
            const double vmF = vonMises(S);
            if (vmF > yieldF) S = vmF > 0.0 ? S * (yieldF / vmF) : S;
            P.S[i] = S;
        } else if (fullyFailed(P.failed[i])) {
            P.S[i] = {}; // no shear strength left (tension is cut in the pair sums)
        }
        if (P.failed[i] == kDebris) P.pressure[i] = 0.0; // carries no stress (its heat stays in `energy`)

    }

    if (axisymmetric_ && P.pos[i].y < 0.0) {
        // A ring can't have negative radius: reflect off the axis.
        P.pos[i].y = -P.pos[i].y;
        P.vel[i].y = -P.vel[i].y;
    }
}

Diagnostics Solver::diagnostics() const {
    Diagnostics d;
    for (std::size_t i = 0; i < nReal_; ++i) {
        const double m = particles_.mass[i];
        const Vec2 v = particles_.vel[i];
        d.kinetic += 0.5 * m * lengthSquared(v);
        d.internal += m * particles_.energy[i];
        d.momentum += v * m;
        d.maxSpeed = std::max(d.maxSpeed, length(v));
    }
    d.absorbed = absorbed_;
    d.escaped = escaped_;
    d.released = jetEnergy_ + escapedReleased_; // jets (formJets), removed gas (reorder), plus the explosives below
    if (anyExplosive_)
        for (std::size_t i = 0; i < nReal_; ++i) {
            const Material& mat = materials_[particles_.material[i]];
            if (mat.explosive) d.released += particles_.mass[i] * particles_.burn[i] * mat.explosive->E0 / mat.density0;
        }
    return d;
}

std::unique_ptr<Frame> Solver::captureFrame() const {
    auto f = std::make_unique<Frame>();
    const std::size_t n = nReal_;
    const Particles& P = particles_;
    const Diagnostics d = diagnostics();
    f->time = time_;
    f->kineticEnergy = d.kinetic;
    f->internalEnergy = d.internal;
    f->absorbedEnergy = d.absorbed;
    f->releasedEnergy = d.released;
    f->escapedEnergy = d.escaped;
    f->x.resize(n);
    f->y.resize(n);
    f->body.resize(n);
    f->debris.resize(n);
    for (auto& v : f->values) v.resize(n);

    auto put = [&](Field field, std::size_t i, double value) {
        f->values[static_cast<int>(field)][i] = static_cast<float>(value);
    };
    for (std::size_t i = 0; i < n; ++i) {
        const SymTensor& S = P.S[i];
        const double p = P.pressure[i];
        f->x[i] = static_cast<float>(P.pos[i].x);
        f->y[i] = static_cast<float>(P.pos[i].y);
        f->body[i] = P.part[i];
        f->debris[i] = P.failed[i] == kDebris ? 1 : 0;
        put(Field::Material, i, P.material[i]);
        put(Field::Pressure, i, p);
        put(Field::VonMises, i, vonMises(S));
        put(Field::PlasticStrain, i, P.plasticStrain[i]);
        put(Field::Temperature, i, P.temperature[i]);
        // Fully failed = 1; spalled shown from 0.5 (just nucleated) to 1
        // (porosity at coalescence).
        const double shown = fullyFailed(P.failed[i]) ? 1.0 : std::min(P.damage[i], 1.0);
        const double voids = 0.5 + 0.5 * std::min(P.porosity[i] / scenario_.settings.coalescencePorosity, 1.0);
        put(Field::Damage, i, P.failed[i] == kSpall ? std::max(shown, voids) : shown);
        put(Field::Speed, i, length(P.vel[i]));
        put(Field::Density, i, P.rho[i]);
        put(Field::StressXX, i, S.xx - p);
        put(Field::StressYY, i, S.yy - p);
        put(Field::ShearXY, i, S.xy);
    }
    return f;
}

} // namespace armor
