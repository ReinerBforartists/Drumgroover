// TR-909 bake engine: the complete circuit for BD, SD, LT, MT, HT and HC, the PCM models for hi-hats, crash and ride.
//
// CircuitRunner909 (909CircuitRunner.h) renders a hit with the whole Nava circuit in one network at every pot state with the 5 us noise path; the PCM voices have no circuit and are rendered by PcmModelRunner909.
#pragma once
#include "909ModelRunner.h"
#include "909CircuitRunner.h"
#include "BakeAbort.h"
#include <functional>
#include <memory>

namespace dgg {

class BakeRunner909 : public ModelRunner909
{
public:
  explicit BakeRunner909(std::function<void(const std::string&)> log = nullptr) : circuit_(1e-6, []() { return BakeAborted(); }), circuitTom_(1e-6, []() { return BakeAborted(); }, true), log_(std::move(log)) {}

  bool Run(const RunRequest909& req, std::vector<float>& out) override
  {
    if (CircuitRunner909::Supports(req.voice))
    {
      if (req.noise == NoisePath909::Reference5us) return (CircuitRunner909::SplitNoiseVoice(req.voice) ? circuitTom_ : circuit_).Run(req, out);   // toms: network with the noise sheet split off; BD / SD / HC: the unsplit network
      if (log_ && !logged_) { logged_ = true; log_("909 bake: voice " + std::to_string(static_cast<int>(req.voice)) + " requested with a noise path the circuit does not render: not baked"); }
      out.clear(); return false;
    }
    return pcm_.Run(req, out);
  }

  // The tune grid calibrations of the voice (on the circuit that renders it), see CircuitRunner909::WarmTuneGrid.
  bool WarmTuneGrid(Voice909 v) { return CircuitRunner909::Supports(v) && (CircuitRunner909::SplitNoiseVoice(v) ? circuitTom_ : circuit_).WarmTuneGrid(v); }

private:
  CircuitRunner909 circuit_, circuitTom_; PcmModelRunner909 pcm_; std::function<void(const std::string&)> log_; bool logged_ = false;
};

// One hit for the offline export, at the noise stream position of its trigger. The seed (oscillator phases) follows the position too:
// every hit differs, and a repeated export gives the same samples. nullptr when the hit cannot be run.
inline std::shared_ptr<const std::vector<float>> RenderHitLive909(const SetKey909& key, uint64_t streamKnot)
{
  thread_local std::unique_ptr<BakeRunner909> runner;
  if (!runner) runner = std::make_unique<BakeRunner909>();
  AccentRun909 acc[2];
  const int n = BakeRuns909(key.voice, key.noise, key.accentCode, acc);
  if (n == 0) return nullptr;
  std::vector<float> y[2];
  for (int i = 0; i < n; ++i)
  {
    RunRequest909 r = RunRequestFor909(key, acc[i].anchorCode, 1);
    r.streamKnot = streamKnot; r.noiseSeed = 1 + streamKnot;
    if (!runner->Run(r, y[i]) || y[i].empty()) return nullptr;
  }
  auto out = std::make_shared<std::vector<float>>();
  MixAccentRuns909(acc, n, y[0], y[1], *out);
  return out;
}

}  // namespace dgg
