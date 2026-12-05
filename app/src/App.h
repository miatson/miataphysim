#pragma once
// -----------------------------------------------------------------------------
// App.h - the MiataPhySim user interface.
//
// Workflow: pick a scenario -> Simulate (runs on a background thread while
// frames appear live) -> replay, scrub, switch view modes, probe values.
// -----------------------------------------------------------------------------
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include "Discord.h"
#include <thread>
#include <utility>
#include <vector>

#include <raylib.h>

#include <armor/Library.h>
#include <armor/Material.h>
#include <armor/Recorder.h>
#include <armor/Scenario.h>

#include "Presets.h"
#include "View.h"

// One simulation running (or finished) on a worker thread.
struct SimulationRun {
    std::shared_ptr<armor::Recording> recording;
    std::thread thread;
    std::atomic<bool> cancel{false};
    std::atomic<bool> done{false};
    std::atomic<bool> failed{false};
    std::atomic<double> progress{0.0};
    std::atomic<double> simTime{0.0};
    std::atomic<double> endTime{0.0};
    std::atomic<double> dt{0.0};
    std::atomic<double> wallSeconds{0.0};
    std::atomic<unsigned long long> steps{0};
    std::atomic<std::size_t> particles{0};
    std::atomic<bool> timedOut{false};       // stopped at the run-length limit
    std::atomic<double> costPerStep{0.0};    // wall seconds per particle-step (for the estimate)
    int framesRequested = 0, framesUsed = 0; // replay frames (fewer when memory is tight)
    std::string error; // written before `failed` is set

    // Probe time histories (written by the worker thread, read by the UI;
    // both under probeMutex). probeSeries[column][sample], SI units.
    std::mutex probeMutex;
    std::vector<std::string> probeColumns;
    std::vector<double> probeTimes;
    std::vector<std::vector<double>> probeSeries;
    std::string probeCsv; // full CSV text, filled when the run ends
    // Pieces each body broke into, filled at the end of the run (before `done`).
    std::vector<std::string> fragmentLines;

    ~SimulationRun() {
        cancel = true;
        if (thread.joinable()) {
            thread.join();
        }
    }
};

struct StartOptions {
    int scenario = 0;      // preset index
    int field = 1;         // view field index (1 = pressure)
    bool runAtStart = false;
    bool builder = false;     // start in 'Build your own'
    bool detailsTab = false;  // start on the Details tab
};

class App {
public:
    explicit App(const StartOptions& options = {});
    void frame(); // input + drawing for one window frame

private:
    void startSimulation();
    void cancelSimulation();
    void handleInput();
    void updatePlayback();
    void updateRanges();
    void fitView();

    void drawParticles();
    void drawOverlay();
    void drawLegend();
    void drawPanel();
    void drawProbe();
    void drawBodySizes(const armor::Frame& f, const armor::Recording& rec) const;
    void drawProbesPanel();
    void drawClickGauges();
    void drawTankCheck();
    // Setup view (Build your own, before Simulate): the parts drawn as shapes;
    // drag to move, Q/E to rotate.
    bool inSetup() const;
    void rebuildPreview();
    void handleSetupInput();
    void drawSetup();
    void drawPlacementControls();
    std::string itemName(int item) const;
    std::vector<armor::Placement>& activePlacements();
    armor::Scenario placedPresetScenario(std::vector<int>* itemOfPart, std::vector<std::string>* names,
                                         std::vector<armor::ProbeSpec>* probes, std::vector<armor::Vec2>* ghost) const;
    void drawSimulateTab();
    void drawDetailsTab();
    void drawBuilder();
    armor::BuildSpec builderSpec() const;
    void resetBuilderLayer(std::size_t k, int item);
    void applyAim(std::size_t k); // move layer k so its chosen aim point sits on the shot line
    // Tank vs tank (sourceMode_ 2): picks from the tank catalogue, then fills the builder state.
    void drawTankDuel();
    void applyDuel();
    int duelTarget_ = 0, duelPart_ = 0, duelShooter_ = 0, duelRound_ = 0; // duelPart_: aim index, or 99 = turret
    std::string builderSummary() const;

    Rectangle viewArea() const;
    const armor::Recording* recording() const;
    const armor::Frame* currentFrame() const;
    int currentFrameIndex() const;
    std::pair<float, float> displayRange() const;
    Color colorFor(float value, std::pair<float, float> range) const;
    std::string formatValue(armor::Field field, double value) const;

    std::vector<armor::Material> materials_;
    bool runAtStart_ = false;
    int presetIndex_ = 0;
    std::string probeStatus_; // last 'Save CSV' result
    // Gauges placed by clicking a particle (indices into the recorded frames).
    std::vector<int> clickGauges_;
    bool placingGauge_ = false;

    // What to simulate: 0 = ready-made (presets + scenario files), 1 = build your own, 2 = tank vs tank
    // (2 uses the builder's state below; the picker fills it in).
    int sourceMode_ = 0;
    bool selectDetails_ = false; // switch to the Details tab on the first frame
    struct BuilderLayer {
        int item = 0;
        int material = 0;
        float thicknessMm = 10.0f;
        float gapMm = 0.0f; // in front of this layer (not used for the first)
        bool glued = false; // glued to the next layer (ceramics: on by default)
        bool held = false;  // held by the tank at the edges far from the shot (tank items: on)
        int aim = -1;       // which of the item's aims to fire at (hull front: upper / lower plate), -1 = none
    };
    int projItem_ = 0;
    int projMaterial_ = 0;
    float projSpeed_ = 500.0f;
    std::vector<BuilderLayer> layers_;
    float obliquityDeg_ = 0.0f;
    std::vector<armor::Placement> placements_; // [0] projectile, [k + 1] layer k
    bool editSetup_ = true;     // show the setup view instead of the last run
    armor::ScenarioFile preview_;
    std::vector<int> previewItem_; // per preview part: 0 = projectile, k + 1 = layer k
    std::string previewError_;
    std::string previewSignature_; // refit the view when the layout changes
    int hoverItem_ = -1, dragItem_ = -1, selectedItem_ = 0;
    bool previewOverlap_ = false;
    std::vector<armor::Placement> presetPlacements_; // ready-made: one per body
    std::vector<std::string> previewNames_;          // ready-made: body names
    int previewProj_ = -1;                           // preview part that moves (the projectile)
    std::vector<armor::Vec2> ghost_;                 // projectile outline before it was moved
    std::string mountWarning_;
    float tankRangeKm_ = 2.0f; // Details > Tank check
    bool roundEffAuto_ = true;   // 65% for tank cross-sections, 100% otherwise
    float roundEffPct_ = 100.0f; // used when not automatic
    float spacingMm_ = 0.5f;
    float endTimeUs_ = 50.0f;
    bool autoResolution_ = true;
    std::string builderStatus_;
    std::string runName_ = "run";      // name of what is running (for file names)
    std::string runTitle_;               // what is running, for people (Discord status)
    DiscordPresence discord_;
    bool discordOn_ = true;              // Details > Display: show activity on the Discord profile
    void updateDiscord();
    std::string runTheory_;              // Details > Theory text of the current setup
    // Advanced solver settings (Details tab); applied only once edited, so
    // scenario files keep their own settings otherwise.
    armor::SolverSettings advanced_;
    bool advancedEdited_ = false;
    PresetParams params_;
    std::unique_ptr<SimulationRun> run_;

    // playback
    float cursor_ = 0.0f;
    bool playing_ = false;
    float playFps_ = 30.0f;
    bool loop_ = true;
    // Run controls: detail = particle size (0 Low .. 3 Max), run length = a cap
    // on the computer time (0 Short ~60 s, 1 Medium ~170 s, 2 Long ~315 s).
    int detail_ = 2;
    int runLength_ = 1;
    double costPerParticleStep_ = 1.4e-7; // s, learned from finished runs (16-thread PC to start)
    std::string estimateKey_;
    double estimateSeconds_ = 0.0;
    std::size_t estimateParticles_ = 0;
    void updateEstimate();
    bool followLive_ = true;

    // view
    armor::Field field_ = armor::Field::Pressure;
    int rangeMode_ = 1; // 0 = per frame, 1 = whole run
    bool mirror_ = true;
    View view_;
    bool viewFitted_ = false;
    int hovered_ = -1;

    // min/max of every field in every frame, filled as frames arrive
    std::vector<std::array<std::pair<float, float>, armor::kFieldCount>> ranges_;
};
