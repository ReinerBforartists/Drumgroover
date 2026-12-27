// TR-909 fast voices: what a bake of one cache set does, independent of the model that renders a single hit.
//
// The model side (circuit runner, PCM voices) is a ModelRunner909: it renders ONE hit at an anchor accent with a
// given noise seed and noise path and returns the samples at the requested rate. This file decides which runs a set needs (909AccentPlan.h),
// calls the runner with the same seed for every run, and blends the results. A set whose accent is not validated is refused before any
// model run is made.
#pragma once
#include "909AccentPlan.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <vector>

namespace dgg {

// Receives the finished part of the output while a run is still going: samples [k0, k0 + n) of the final output (the run returns the same samples), in order and without gaps.
struct ProgressSink909 { virtual ~ProgressSink909() = default; virtual void Push(size_t k0, const float* y, size_t n) = 0; };

struct RunRequest909
{
  Voice909 voice = Voice909::Bd;
  uint64_t params = 0;          // quantised knob state of the voice (same value as in the set key)
  int anchorCode = 0;           // accent anchor the model is generated for
  NoisePath909 noise = NoisePath909::Reference5us;
  uint64_t noiseSeed = 1;
  int sampleRateHz = 48000;
  double seconds = 0.35;        // length of the rendered hit
  ProgressSink909* progress = nullptr;   // optional (the circuit runner only): receives the output as it is finished; must outlive the run
  uint64_t streamKnot = ~0ULL;  // position of the trigger in the shared noise stream (knot, ~0 = none: the hit uses its own sequence by noiseSeed); only the circuit runner reads it
};

class ModelRunner909
{
public:
  virtual ~ModelRunner909() = default;
  // Renders one hit; false when the model cannot be run (no model for this voice/anchor, solver failure).
  virtual bool Run(const RunRequest909& req, std::vector<float>& out) = 0;
};

// Streaming side of a model runner: one hit at a time, produced block by block while it plays.
class LiveSource909
{
public:
  virtual ~LiveSource909() = default;
  // params: pot state of the hit (909PotParams.h, 0 = nominal). Builds the models of the hit (propagators, about a second per model) without running it; never on the audio thread.
  virtual bool Warm(Voice909 voice, int accentCode, NoisePath909 noise, uint64_t params = 0) = 0;
  // Starts a hit; false when the accent has no validated model.
  virtual bool Start(Voice909 voice, int accentCode, NoisePath909 noise, uint64_t noiseSeed, int sampleRateHz, double seconds, uint64_t params = 0) = 0;
  // Writes the next samples of the running hit; fewer than n only at its end.
  virtual int Pull(float* out, int n) = 0;
  virtual bool Active() const = 0;
  // Position of the trigger in the shared noise stream (knot, HitNoise::kNoStream: none) for the next Start(); default: ignored.
  virtual void SetStreamKnot(uint64_t knot) { (void)knot; }
  // Builds the tables a first hit of the voice would build, without starting a hit (default: nothing); never on the audio thread.
  virtual void Prebuild(Voice909 voice, int sampleRateHz) { (void)voice; (void)sampleRateHz; }
};

enum class BakeResult909 { Ok, AccentNotValidated, RunFailed };

// The request of one model run of variant k (noise seed = k) of the set `key`.
inline RunRequest909 RunRequestFor909(const SetKey909& key, int anchorCode, int variantIndex)
{
  RunRequest909 r; r.voice = key.voice; r.params = key.params; r.anchorCode = anchorCode; r.noise = key.noise;
  r.noiseSeed = NoiseSeed909(variantIndex); r.streamKnot = StreamKnot909(variantIndex); r.sampleRateHz = key.sampleRateHz; r.seconds = HitSeconds909(key.voice);
  return r;
}

// Output of a set from its one or two runs (b is not read for one run); the shorter run is continued with silence (a hit that has already decayed).
inline void MixAccentRuns909(const AccentRun909* runs, int n, const std::vector<float>& a, const std::vector<float>& b, std::vector<float>& out)
{
  if (n == 1) { out = a; return; }
  const size_t len = std::max(a.size(), b.size());
  out.assign(len, 0.0f);
  for (size_t i = 0; i < len; ++i)
  {
    const double x = i < a.size() ? a[i] : 0.0, y = i < b.size() ? b[i] : 0.0;
    out[i] = static_cast<float>(runs[0].weight * x + runs[1].weight * y);
  }
}

// Bakes variant k of the set `key`. `out` is empty unless the result is Ok.
inline BakeResult909 BakeVariant909(const SetKey909& key, int variantIndex, ModelRunner909& runner, std::vector<float>& out)
{
  out.clear();
  AccentRun909 runs[2];
  const int n = BakeRuns909(key.voice, key.noise, key.accentCode, runs);
  if (n == 0) return BakeResult909::AccentNotValidated;
  std::vector<float> y[2];
  for (int i = 0; i < n; ++i)
    if (!runner.Run(RunRequestFor909(key, runs[i].anchorCode, variantIndex), y[i]) || y[i].empty()) return BakeResult909::RunFailed;
  MixAccentRuns909(runs, n, y[0], y[1], out);
  return BakeResult909::Ok;
}

// The bake of many set variants. The accent codes of one pot state blend the same anchor runs, so each run (voice, pot state, anchor, noise path, rate, variant)
// is rendered once and every output that needs it is mixed from it; the samples are those of BakeVariant909. Add all outputs first (runs are numbered in the
// order of their first use), then call Execute once for every run, from any threads, each with its own runner.
class BakePlan909
{
public:
  // False when the accent of the set is not validated: nothing is added.
  bool Add(const SetKey909& key, int variantIndex)
  {
    AccentRun909 acc[2];
    const int n = BakeRuns909(key.voice, key.noise, key.accentCode, acc);
    if (n == 0) return false;
    outputs_.emplace_back();
    Output& o = outputs_.back();
    o.key = key; o.variant = variantIndex; o.n = n; o.open.store(n);
    for (int i = 0; i < n; ++i)
    {
      o.acc[i] = acc[i]; o.run[i] = FindOrAddRun(key, acc[i].anchorCode, variantIndex);
      runs_[o.run[i]].outputs.push_back(static_cast<int>(outputs_.size()) - 1);
    }
    return true;
  }

  int RunCount() const { return static_cast<int>(runs_.size()); }
  int OutputCount() const { return static_cast<int>(outputs_.size()); }
  const SetKey909& Key(int o) const { return outputs_[o].key; }
  int Variant(int o) const { return outputs_[o].variant; }

  // Run r reports its output while it renders (call before Execute).
  void SetProgress(int r, ProgressSink909* sink) { runs_[r].req.progress = sink; }

  // Renders run r. `ready` receives the outputs whose last missing run this was (every output exactly once over all calls).
  void Execute(int r, ModelRunner909& runner, std::vector<int>& ready)
  {
    ready.clear();
    Run& run = runs_[r];
    const auto t0 = std::chrono::steady_clock::now();
    if (!runner.Run(run.req, run.y)) run.y.clear();
    run.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    for (int o : run.outputs)
      if (outputs_[o].open.fetch_sub(1) == 1) ready.push_back(o);
  }

  // The samples of an output that Execute reported ready.
  BakeResult909 Mix(int o, std::vector<float>& out) const
  {
    out.clear();
    const Output& q = outputs_[o];
    for (int i = 0; i < q.n; ++i) if (runs_[q.run[i]].y.empty()) return BakeResult909::RunFailed;
    MixAccentRuns909(q.acc, q.n, runs_[q.run[0]].y, runs_[q.run[q.n - 1]].y, out);
    return BakeResult909::Ok;
  }

  // Share of the render time of a ready output: every run is split over the outputs that use it.
  double Milliseconds(int o) const
  {
    const Output& q = outputs_[o];
    double ms = 0.0;
    for (int i = 0; i < q.n; ++i) ms += runs_[q.run[i]].ms / static_cast<double>(runs_[q.run[i]].outputs.size());
    return ms;
  }

private:
  struct Run { RunRequest909 req; std::vector<float> y; double ms = 0.0; std::vector<int> outputs; };
  struct Output { SetKey909 key; int variant = 1, n = 0, run[2] = {0, 0}; AccentRun909 acc[2]; std::atomic<int> open{0}; };

  int FindOrAddRun(const SetKey909& key, int anchorCode, int variantIndex)
  {
    const RunRequest909 req = RunRequestFor909(key, anchorCode, variantIndex);
    for (size_t i = 0; i < runs_.size(); ++i)
    {
      const RunRequest909& q = runs_[i].req;
      if (q.voice == req.voice && q.params == req.params && q.anchorCode == req.anchorCode && q.noise == req.noise && q.noiseSeed == req.noiseSeed && q.sampleRateHz == req.sampleRateHz) return static_cast<int>(i);
    }
    runs_.emplace_back(); runs_.back().req = req;
    return static_cast<int>(runs_.size()) - 1;
  }

  std::deque<Run> runs_;
  std::deque<Output> outputs_;
};
}  // namespace dgg
