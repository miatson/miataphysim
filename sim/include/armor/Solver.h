#pragma once
// -----------------------------------------------------------------------------
// Solver.h - the SPH solid-mechanics solver.
//
// Usage:
//     Solver solver(scenario, defaultMaterials());
//     while (!solver.finished()) solver.step();
//
// Each step() advances the simulation by an automatically chosen time step
// (typically 10-100 nanoseconds). See Solver.cpp for the equations.
// -----------------------------------------------------------------------------
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "armor/Fragments.h"
#include "armor/Kernel.h"
#include "armor/Material.h"
#include "armor/NeighborGrid.h"
#include "armor/Particles.h"
#include "armor/Recorder.h"
#include "armor/Scenario.h"
#include "armor/SymTensor.h"
#include "armor/ThreadPool.h"

namespace armor {

struct Diagnostics {
    double kinetic = 0.0;  // J (per metre depth in plane strain)
    double internal = 0.0; // J
    Vec2 momentum;         // kg·m/s
    double maxSpeed = 0.0; // m/s
    double absorbed = 0.0; // J taken out by mounts (held bodies); counts in the energy balance
    double released = 0.0; // J of chemical energy released by explosives so far (added to the balance)
    double escaped = 0.0;  // J carried away by particles removed after leaving the scene (counts in the balance)
};

class Solver {
public:
    Solver(Scenario scenario, std::vector<Material> materials);

    void step();

    bool finished() const { return time_ >= scenario_.endTime * (1.0 - 1e-12); }
    double time() const { return time_; }
    double dt() const { return dt_; }
    // The particle that set the last time step (CFL), and its sound speed: for diagnosing slow runs.
    std::size_t dtLimiter() const { return dtLimiter_; }
    double soundSpeedOf(std::size_t i) const { return i < soundSpeed_.size() ? soundSpeed_[i] : 0.0; }
    std::uint64_t stepCount() const { return steps_; }
    double smoothingLength() const { return kernel_.h(); }

    std::size_t particleCount() const { return nReal_; }
    // Particles are re-sorted and escaped ones removed during a run (see
    // SolverSettings::reorderInterval): where particle number `original` (its
    // index at the start) is now, or kGone if it was removed.
    static constexpr std::size_t kGone = static_cast<std::size_t>(-1);
    std::size_t slotOf(std::size_t original) const {
        return original < slotOf_.size() ? (slotOf_[original] == UINT32_MAX ? kGone : slotOf_[original]) : original;
    }
    unsigned threadCount() const { return pool_.size(); }
    const Particles& particles() const { return particles_; }
    // Write access, for setting custom initial conditions (e.g. a velocity
    // field) before the first step. Don't add or remove particles.
    Particles& state() { return particles_; }
    const Scenario& scenario() const { return scenario_; }
    const std::vector<Material>& materials() const { return materials_; }

    Diagnostics diagnostics() const;
    // Pieces the bodies have broken into (see Fragments.h); link 1.5 dx.
    FragmentStats fragments() const {
        const std::size_t n = nReal_;
        const Particles& P = particles_;
        return findFragments({P.pos.data(), n}, {P.vel.data(), n}, {P.mass.data(), n}, {P.part.data(), n},
                             {P.failed.data(), n}, 1.5 * scenario_.dx);
    }
    std::unique_ptr<Frame> captureFrame() const;
    // Held bodies: how many particles are held, and any warning (e.g. a shot
    // too close to a body's edge for it to be held).
    std::size_t heldParticleCount() const { return held_.size(); }
    const std::string& mountNote() const { return mountNote_; }
    // Wall seconds spent in each part of step(), for profiling.
    static constexpr std::array<const char*, 7> kPhaseNames{"derived", "neighbours", "forces", "debris+mounts",
                                                            "strain rates", "integrate", "filter+dt"};
    const std::array<double, 7>& phaseSeconds() const { return phaseSeconds_; }

private:
    void setupMounts();
    void stickDebris();
    void setupExplosives();
    void initiateBody(std::uint16_t body, double t0, Vec2 x0);
    void checkImpactInitiation();
    void applyMounts();
    bool bonded(std::size_t i, std::size_t j) const;
    void computeDerived(std::size_t i);
    void filterDensity();
    void addAxisGhosts();
    double stableTimeStep() const;
    void computeStrainRates(std::size_t i);
    void computeForces(std::size_t i);
    void updatePorosity(std::size_t i);
    void integrateCeramic(std::size_t i, SymTensor S, const JohnsonHolmquist2& jh);
    void kick(std::size_t i);
    void integrate(std::size_t i);

    Scenario scenario_;
    std::vector<Material> materials_;
    bool axisymmetric_ = false;
    CubicSplineKernel kernel_;
    double wAtSpacing_ = 0.0; // W(dx), for the artificial stress
    double artStressEps_ = 0.0; // effective artificial stress strength (0 = off)
    ThreadPool pool_;
    NeighborGrid grid_;

    Particles particles_;  // real particles, plus mirror "ghosts" during a step
    std::size_t nReal_ = 0;
    // Mounts: held particles and their damping rate (1/s); energy removed.
    std::vector<std::size_t> held_;
    std::vector<double> holdRate_;
    double absorbed_ = 0.0;
    std::string mountNote_;
    bool erode_ = false; // flying debris on (2D slices only)
    std::vector<char> projectileBody_; // bodies that start moving (never eroded)
    std::vector<char> linerBody_;      // shaped-charge liners (never fail, see Part::liner)
    // Explosives: per body, whether it holds explosive and whether it has been set off.
    std::vector<char> explosiveBody_, initiatedBody_;
    bool anyExplosive_ = false;
    // Contact fuzes (HEAT rounds): charge body, delay, the particle that carries
    // the detonation point along, and when it fires (< 0 = not triggered yet).
    struct Fuze {
        std::uint16_t body;
        double delay;
        std::size_t ref;
        double fireAt = -1.0;
    };
    std::vector<Fuze> fuzes_;
    // Programmed jet formation (see Part::jetTip and Solver::formJets).
    struct JetForm {
        std::uint16_t body = 0;
        double tip = 0.0, tail = 0.0, fraction = 0.2, radius = 2.5e-3;
        Vec2 u{1.0, 0.0};            // flight direction (the charge's axis)
        std::size_t apex = 0;        // particle at the liner's apex
        double length = 0.0;         // liner extent along the axis, m
        double start = -1.0;         // when the detonation reaches the apex (< 0 = not yet known)
        double t0 = 0.0, T = 0.0;    // formation start and duration
        double avo = 0.0;            // virtual origin (apex) along the axis, m
        bool begun = false, done = false;
        Vec2 c;                      // axis origin (fixed in space once begun)
        std::vector<std::size_t> idx;            // jet particles
        std::vector<double> a0, r0, rt, va0, vf; // per jet particle
        std::vector<double> tS, Tc, aS;          // its own collapse start, duration, axial position then
        std::vector<char> state;                 // 0 waiting, 1 collapsing, 2 released
    };
    std::vector<JetForm> jets_;
    double jetEnergy_ = 0.0; // kinetic energy given to jets (counted with the explosives' energy)
    std::vector<char> forming_; // jet particle still forming: interacts with nothing (see formJets)
    // Liner bodies whose jet has begun to form: explosive gas no longer pushes
    // them. Real detonation gas is thin by then and hardly touches an 8 km/s
    // copper jet; here each gas particle keeps the explosive's full mass, so it
    // hit the stream like a heavy ball and scattered it.
    std::vector<char> jetBody_;
    bool gasJetDecoupled(std::size_t i, std::uint32_t j) const {
        if (jetBody_.empty()) return false;
        const Particles& P = particles_;
        const bool ei = materials_[P.material[i]].explosive.has_value();
        const bool ej = materials_[P.material[j]].explosive.has_value();
        return (ei && jetBody_[P.part[j]]) || (ej && jetBody_[P.part[i]]);
    }
    bool forming(std::uint32_t j) const {
        if (forming_.empty()) return false;
        if (j >= nReal_) j = ghostSource_[j - nReal_]; // axis ghosts mirror real particles
        return forming_[j] != 0;
    }
    void setupJets();
    void formJets();
    void reorder();
    std::vector<std::uint32_t> idOf_, slotOf_; // current index -> start index, and back (UINT32_MAX = removed)
    Vec2 sceneMin_, sceneMax_;                 // particles beyond this box with no neighbours are removed
    double escaped_ = 0.0, escapedReleased_ = 0.0;
    bool fuzeTriggered_ = false;

    // Per-particle helpers, recomputed every step.
    std::vector<double> planarMass_;    // mass per unit depth / per radian (see Solver.cpp)
    std::vector<double> soundSpeed_;
    std::vector<SymTensor> artStress_;
    std::vector<double> pEff_;          // pressure used in forces and work (void-limited tension)
    std::vector<double> balsara_;       // Balsara viscosity factor, from the previous step's ∇v
    std::vector<std::uint32_t> ghostSource_; // ghost k mirrors real particle ghostSource_[k]
    // Rates of change, computed every step.
    std::vector<Vec2> acc_;
    std::vector<Vec2> gradCache_; // kernel gradient per neighbour-list entry: forces pass -> strain-rate pass
    std::vector<char> still_, asleep_; // see markAsleep()
    bool sleepOver_ = false;           // a step found nothing asleep: stop looking (computing in full is always exact)
    void markAsleep();
    std::vector<double> rhoDot_;
    std::vector<double> eDot_;
    std::vector<SymTensor> SDot_;
    std::vector<double> strainRate_; // effective (von Mises) strain rate, 1/s - for Johnson-Cook
    std::vector<double> filteredRho_; // scratch for the density filter
    std::vector<char> debrisScratch_; // stickDebris: debris touching solid
    std::vector<int> solidScratch_;   // stickDebris: solid neighbours within 1.5 dx

    double time_ = 0.0;
    double dt_ = 0.0;
    mutable std::size_t dtLimiter_ = 0;
    std::uint64_t steps_ = 0;
    std::array<double, 7> phaseSeconds_{};
};

} // namespace armor
