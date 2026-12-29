// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
//
// Cache size and eviction, the bake queues of the variant sets, previews and factory defaults.
// Part of DrumGroover.cpp: included there once, at this place in the translation unit; not compiled on its own.

namespace {
// A variant file counts as present only if LoadVariantFromDisk() would
// accept its size (files are written atomically, see SaveVariantToDisk()).
bool VariantFileValid(const std::filesystem::path& path)
{
  std::error_code ec;
  const auto sizeBytes = std::filesystem::file_size(path, ec);
  return !ec && sizeBytes > 0 && (sizeBytes % sizeof(float)) == 0;
}

// Variant slots k in 1..target of set `baseName` that have no valid file yet.
std::vector<int> MissingVariantSlots(const std::string& baseName, int target)
{
  std::vector<int> missing;
  for (int k = 1; k <= target; k++)
    if (!VariantFileValid(VariantFilePath(baseName, k))) missing.push_back(k);
  return missing;
}

// Loads the set's existing files (v1..vTarget) into `pool`, but only for a
// key with nothing resident yet: whatever is already in memory came from
// an earlier load or from this process's own bakes, and loading again
// would duplicate it.
std::mutex gPoolLoadMutex;

template <typename Pool, typename Key>
void LoadExistingVariantsIntoPool(Pool& pool, const Key& key, const std::string& baseName)
{
  std::lock_guard<std::mutex> lock(gPoolLoadMutex);
  if (pool.GetStatus(key).ready > 0) return;
  const int target = pool.TargetVariantCount();
  for (int k = 1; k <= target; k++)
  {
    const auto path = VariantFilePath(baseName, k);
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) continue;
    std::vector<float> buf;
    if (LoadVariantFromDisk(path, buf)) pool.AddVariantAt(key, k, std::move(buf));
  }
}

// The size cap itself is dgg::EvictCacheIfOverBudget() in 808VariantPoolCache.h; this wrapper supplies the cache
// folder and the protected default sets.
std::mutex gCacheEvictionMutex;

void EvictCacheIfOverBudget()
{
  std::lock_guard<std::mutex> lock(gCacheEvictionMutex);
  const auto result = dgg::EvictCacheIfOverBudget({ GetCacheDir() }, CacheMaxBytes(),ReadDefaultIndex());
  if (result.groupsEvicted > 0)
    DGG_Log("EvictCacheIfOverBudget: evicted " + std::to_string(result.groupsEvicted) + " set(s), "
      + std::to_string(result.bytesEvicted) + " bytes, " + std::to_string(result.bytesRemaining) + " bytes remaining");
}

struct CacheUsage { uintmax_t bytes = 0; int files = 0; };

CacheUsage MeasureCache()
{
  CacheUsage u;
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator(GetCacheDir(), ec))
  {
    if (ec || !entry.is_regular_file() || entry.path().extension() != ".f32") continue;
    std::error_code sizeEc;
    const auto size = entry.file_size(sizeEc);
    if (sizeEc) continue;
    u.bytes += size;
    u.files++;
  }
  return u;
}

// Guards against two callers baking the same variant slot concurrently.
// Keyed by "<set base name>#<slot>"; the value says whether the slot's job
// has started rendering (queued slots can be released by a cancel, running
// ones finish). Other slots of the same set are not affected.
std::mutex gInFlightBakeMutex;
struct InFlightSlot { bool started; unsigned gen; };   // gen: the abort generation of the bake that queued the slot
std::unordered_map<std::string, InFlightSlot> gInFlightSlots;

std::string SlotId(const std::string& baseName, int k) { return baseName + "#" + std::to_string(k); }

// False when another job holds the slot, or when `gen` is not the current abort generation any more (a caller that was already past a Pause: it must not queue).
bool TryMarkSlotInFlight(const std::string& baseName, int k, unsigned gen)
{
  std::lock_guard<std::mutex> lock(gInFlightBakeMutex);
  if (gen != dgg::BakeAbortCounter().load()) return false;
  return gInFlightSlots.emplace(SlotId(baseName, k), InFlightSlot{ false, gen }).second;
}

void MarkSlotStarted(const std::string& baseName, int k)
{
  std::lock_guard<std::mutex> lock(gInFlightBakeMutex);
  auto it = gInFlightSlots.find(SlotId(baseName, k));
  if (it != gInFlightSlots.end()) it->second.started = true;
}

// Only the job of the generation that marked the slot may release it: a stopped job that ends late must not free the slot a Resume has queued again.
void UnmarkSlotInFlight(const std::string& baseName, int k, unsigned gen)
{
  std::lock_guard<std::mutex> lock(gInFlightBakeMutex);
  auto it = gInFlightSlots.find(SlotId(baseName, k));
  if (it != gInFlightSlots.end() && it->second.gen == gen) gInFlightSlots.erase(it);
}

// Pause / Close: every slot is free at once (queued ones will never run, running ones are stopped); Resume can queue them again without waiting for the stopped jobs.
void ReleaseAllSlots()
{
  std::lock_guard<std::mutex> lock(gInFlightBakeMutex);
  gInFlightSlots.clear();
}

// Bakes whichever variants (1..target) of set `baseName` have no file yet. Each missing variant is its own parallel
// job that renders on a fresh throwaway voice via render(warmupSec), with warmup (k-1)*kBakeWarmupStepSec. Phased:
// only the first immediateVariants (default 2, at least as many as idle baker threads) are queued at once so the set
// becomes playable quickly; the rest chain on when those have finished.
// loadIfComplete: also load the set's files into the pool when nothing is missing (a set that is only on disk
// would miss and stay silent). rebakeAll: bake all variants again with a random extra warmup and replace the set.
template <typename Pool>
void EnqueueMissingVariants(const char* label, Pool& pool, const dgg::VariantKey128808& key, const std::string& baseName,
                            int target, bool loadIfComplete, std::function<std::vector<float>(double)> render,
                            bool rebakeAll = false, int immediateVariants = 2)
{
  pool.SetTargetVariantCount(target);
  const unsigned abortGen = dgg::BakeAbortCounter().load();   // jobs queued here die with the next Pause / Close
  std::vector<int> missing;
  std::random_device rd;
  const double saltSec = std::uniform_real_distribution<double>(0.0, kBakeSaltMaxSec)(rd);
  if (rebakeAll)
  {
    for (int k = 1; k <= target; k++) missing.push_back(k);
    pool.ClearKey(key);
  }
  else
  {
    missing = MissingVariantSlots(baseName, target);
    if (missing.empty() && !loadIfComplete) return;
    LoadExistingVariantsIntoPool(pool, key, baseName);
  }
  // Slots another job is already baking are left to that job.
  missing.erase(std::remove_if(missing.begin(), missing.end(),
    [&](int k) { return !TryMarkSlotInFlight(baseName, k, abortGen); }), missing.end());
  if (missing.empty()) return;

  DGG_Log("EnqueueVariantBake: " + baseName + " missing=" + std::to_string(missing.size()) + "/" + std::to_string(target));


  const int total = (int)missing.size();
  dgg::VariantPoolBaker808::Instance().PlanUnits(total);
  const int immediate = std::max(1, std::min(total, std::max(immediateVariants, dgg::VariantPoolBaker808::Instance().FreeThreads())));
  auto remainingImmediate = std::make_shared<std::atomic<int>>(immediate);
  Pool* poolPtr = &pool;
  const std::string labelStr = BakeLabel(label);
  const uint64_t cancelGen = dgg::VariantPoolBaker808::Instance().CancelGeneration();

  auto bakeSlot = [=](int slot) {
    return [=](const dgg::VariantPoolBaker808::ProgressFn& report) {
      const int k = missing[slot];
      MarkSlotStarted(baseName, k);
      const dgg::BakeScope bakeScope(abortGen);
      const double warmupSec = (k - 1) * kBakeWarmupStepSec + saltSec;
      const auto t0 = std::chrono::steady_clock::now();
      std::vector<float> tap;
      if (!dgg::BakeAborted()) tap = render(warmupSec);
      const bool aborted = dgg::BakeAborted();   // Pause / Close since this job was queued: nothing half-finished is stored
      if (aborted) tap.clear();
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      dgg::VariantPoolBaker808::Instance().RecordBake(ms);
      const auto path = VariantFilePath(baseName, k);
      if ((rebakeAll || !VariantFileValid(path)) && !tap.empty())
      {
        if (SaveVariantToDisk(path, tap)) poolPtr->AddVariantAt(key, k, std::vector<float>(tap));
        else DggAppLog("808 bake " + baseName + " v" + std::to_string(k) + ": not stored");
        EvictCacheIfOverBudget();
      }
      DGG_Log("BakeTiming: " + baseName + " v" + std::to_string(k) + " took " + std::to_string(ms) + "ms ("
        + std::to_string(tap.size()) + " samples, warmup=" + std::to_string(warmupSec) + "s" + (aborted ? ", stopped, not stored" : "") + ")");
      report(1, 1);
      dgg::VariantPoolBaker808::Instance().FinishUnits(aborted ? 0 : 1);
      UnmarkSlotInFlight(baseName, k, abortGen);
    };
  };

  for (int s = 0; s < immediate; s++)
  {
    auto job = bakeSlot(s);
    dgg::VariantPoolBaker808::Instance().Enqueue(labelStr,
      [=](const dgg::VariantPoolBaker808::ProgressFn& report) {
        job(report);
        if (remainingImmediate->fetch_sub(1) == 1 && dgg::VariantPoolBaker808::Instance().CancelGeneration() == cancelGen)
          for (int j = immediate; j < total; j++)
            dgg::VariantPoolBaker808::Instance().Enqueue(labelStr, bakeSlot(j));
      });
  }
}

// One hit of a freshly set up circuit voice, rendered to its end: the samples a baked variant consists of. Empty after Pause / Close.
template <class Voice, class Trigger>
std::vector<float> TapVariantBake(Voice& voice, Trigger trigger)
{
  std::vector<float> tap;
  std::vector<double> scratch(4096);
  voice.tapVariantBake = &tap;
  trigger();
  while (voice.IsActive())
  {
    if (dgg::BakeAborted()) { tap.clear(); break; }   // Pause / Close: stop between two blocks of 4096 samples
    std::fill(scratch.begin(), scratch.end(), 0.0);
    voice.Process(scratch.data(), (int)scratch.size());
  }
  voice.tapVariantBake = nullptr;
  return tap;
}

// Ride and Cymbal share RideVoice808 (Crash/Mute are articulations of
// it) and therefore one key space and one pool.
void EnqueueRideSet(const char* label, const dgg::VariantKey128808& key, int target, bool loadIfComplete, bool rebakeAll = false)
{
  const std::string baseName = dgg::RideVoice808::VariantPoolBaseName(key);
  auto render = [key](double warmupSec) {
    const auto p = dgg::RideVoice808::DecodeVariantPoolKey(key);
    dgg::RideVoice808 bakeVoice;
    bakeVoice.SetSampleRate(p.sampleRateHz);
    bakeVoice.WarmupFreeRunningOscillatorsForBake(warmupSec);
    bakeVoice.decayKnob01 = p.decay; bakeVoice.toneKnob = p.tone; bakeVoice.levelKnob = p.level;
    bakeVoice.pitchRatio = p.pitch;
    bakeVoice.diagUseVariantPool = false;
    bakeVoice.SetAccent(dgg::DequantizeAccentStep(p.accentStep));   // an accented set is rendered at its quantized Accent amount (0 = the normal set)
    return TapVariantBake(bakeVoice, [&] { bakeVoice.Trigger(1.0, static_cast<dgg::RideVoice808::Articulation>(p.art)); });
  };
  EnqueueMissingVariants(label, dgg::RideVariantPool808::Instance(), key, baseName, target, loadIfComplete, render, rebakeAll);
}

void EnqueueHiHatSet(const dgg::VariantKey128808& key, int target, bool loadIfComplete, bool rebakeAll = false)
{
  const std::string baseName = dgg::HiHat808Voice::VariantPoolBaseName(key);
  auto render = [key](double warmupSec) {
    const auto p = dgg::HiHat808Voice::DecodeVariantPoolKey(key);
    dgg::HiHat808Voice bakeVoice;
    bakeVoice.circuitFamily = dgg::HiHatPoolFamily(p.poolIndex);
    bakeVoice.SetSampleRate(p.sampleRateHz);
    bakeVoice.WarmupFreeRunningOscillatorsForBake(warmupSec);
    bakeVoice.decayKnob01 = p.decay; bakeVoice.levelKnob01 = p.level;
    bakeVoice.pitchRatio = p.pitch;
    bakeVoice.diagUseVariantPool = false;
    bakeVoice.SetAccent(dgg::DequantizeAccentStep(p.accentStep));
    return TapVariantBake(bakeVoice, [&] { bakeVoice.Trigger(1.0); });
  };
  EnqueueMissingVariants("hihat", dgg::HiHatVariantPool808::Instance(), key, baseName, target, loadIfComplete, render, rebakeAll);
}

// TR-909 fast voices: the missing variants of all given sets are baked together (909BakeHost.h BakePlan909): one baker job per model run, a set variant is stored
// as soon as its runs are rendered. Variant k is rendered with the noise seed k, so a bake can be repeated and the variants of a set differ only in the noise.
// A set whose accent is not validated is never baked. Each baker thread keeps its own model runner, so the propagators of a model are built once per thread.
// cancelGen: the cancel generation the caller works for; nothing more is queued once it has changed.
// first: the sets of a released knob, baked ahead of everything that is waiting.
void Enqueue909Sets(const std::vector<dgg::SetKey909>& keys, int target, bool loadIfComplete, uint64_t cancelGen, bool first)
{
  auto& baker = dgg::VariantPoolBaker808::Instance();
  dgg::VariantPool909& pool = dgg::VariantPool909::Instance();
  pool.SetTargetVariantCount(target);
  const unsigned abortGen = dgg::BakeAbortCounter().load();   // jobs queued here die with the next Pause / Close
  std::vector<std::pair<dgg::SetKey909, int>> missing;
  for (const dgg::SetKey909& key : keys)
  {
    if (baker.CancelGeneration() != cancelGen) return;
    dgg::AccentRun909 runs[2];
    const std::string baseName = dgg::SetBaseName909(key);
    if (dgg::BakeRuns909(key.voice, key.noise, key.accentCode, runs) == 0)
    {
      DGG_Log("Enqueue909Sets: " + baseName + " not validated, not baked");
      continue;
    }
    const std::vector<int> slots = MissingVariantSlots(baseName, dgg::VariantTarget909(key.voice, target));
    if (slots.empty() && !loadIfComplete) continue;
    LoadExistingVariantsIntoPool(pool, key, baseName);
    int queued = 0;
    for (int k : slots) if (TryMarkSlotInFlight(baseName, k, abortGen)) { missing.emplace_back(key, k); ++queued; }
    if (queued > 0) DGG_Log("EnqueueVariantBake: " + baseName + " missing=" + std::to_string(queued) + "/" + std::to_string(target));
  }
  if (missing.empty()) return;

  // variant 1 of every set first, so every set becomes playable early
  std::stable_sort(missing.begin(), missing.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
  auto plan = std::make_shared<dgg::BakePlan909>();
  int early = 0;   // runs of the first two variants
  for (const auto& m : missing) { plan->Add(m.first, m.second); if (m.second <= 2) early = plan->RunCount(); }
  baker.PlanUnits(plan->OutputCount());

  const int jobs = plan->RunCount();
  const int immediate = std::max(1, std::min(jobs, std::max({ 2, early, baker.FreeThreads() })));
  auto remainingImmediate = std::make_shared<std::atomic<int>>(immediate);

  auto bakeRun = [=](int r) {
    return [=](const dgg::VariantPoolBaker808::ProgressFn& report) {
      const dgg::BakeScope bakeScope(abortGen);   // Pause or Close: a hit being rendered then stops and is not stored
      thread_local dgg::BakeRunner909 runner([](const std::string& m) { DGG_Log(m); });   // the complete circuit (Net909) renders the hit; the PCM voices have their own models
      std::vector<int> ready;
      if (!dgg::BakeAborted()) plan->Execute(r, runner, ready);
      const bool aborted = dgg::BakeAborted();
      for (int o : ready)
      {
        const dgg::SetKey909& key = plan->Key(o); const int k = plan->Variant(o); const std::string baseName = dgg::SetBaseName909(key);
        std::vector<float> tap; const dgg::BakeResult909 res = plan->Mix(o, tap); const double ms = plan->Milliseconds(o);
        dgg::VariantPoolBaker808::Instance().RecordBake(ms);
        const auto path = VariantFilePath(baseName, k);
        if (!aborted && res == dgg::BakeResult909::Ok && !VariantFileValid(path) && !tap.empty())
        {
          if (SaveVariantToDisk(path, tap)) dgg::VariantPool909::Instance().AddVariantAt(key, k, std::vector<float>(tap));
          else DggAppLog("909 bake " + baseName + " v" + std::to_string(k) + ": not stored");
          EvictCacheIfOverBudget();
        }
        DGG_Log("BakeTiming: " + baseName + " v" + std::to_string(k) + " took " + std::to_string(ms) + "ms ("
          + std::to_string(tap.size()) + " samples, result=" + std::to_string(static_cast<int>(res)) + ")");
        if (!aborted && res != dgg::BakeResult909::Ok) DggAppLog("909 bake " + baseName + " v" + std::to_string(k) + ": RunFailed");
        dgg::VariantPoolBaker808::Instance().FinishUnits(aborted ? 0 : 1);
        UnmarkSlotInFlight(baseName, k, abortGen);
      }
      report(1, 1);
    };
  };

  // The label names the instrument family in the progress display; a bake of several families is just "909".
  auto family = [](dgg::Voice909 v) -> const char* {
    switch (v)
    {
      case dgg::Voice909::Bd: return "kick";
      case dgg::Voice909::Sd: return "snare";
      case dgg::Voice909::Lt: case dgg::Voice909::Mt: case dgg::Voice909::Ht: return "tom";
      case dgg::Voice909::Hc: return "handclap";
      case dgg::Voice909::Cr: return "cymbal";
      case dgg::Voice909::Ri: return "ride";
      case dgg::Voice909::Hh: case dgg::Voice909::Ho: return "hihat";
      default: return "909";
    }
  };
  std::string label = family(missing.front().first.voice);
  for (const auto& m : missing)
    if (label != family(m.first.voice)) { label = "909"; break; }
  label = BakeLabel(label);

  if (first)
  {
    std::vector<std::function<void(const dgg::VariantPoolBaker808::ProgressFn&)>> all;
    for (int r = 0; r < jobs; r++) all.push_back(bakeRun(r));
    baker.EnqueueFront(label, std::move(all));
    return;
  }

  for (int r = 0; r < immediate; r++)
  {
    auto job = bakeRun(r);
    baker.Enqueue(label,
      [=](const dgg::VariantPoolBaker808::ProgressFn& report) {
        // the rest is queued when the last early job has started, not when it has finished: no worker waits for the longest early job
        if (remainingImmediate->fetch_sub(1) == 1 && dgg::VariantPoolBaker808::Instance().CancelGeneration() == cancelGen)
          for (int j = immediate; j < jobs; j++)
            dgg::VariantPoolBaker808::Instance().Enqueue(label, bakeRun(j));
        job(report);
      });
  }
}
void Enqueue909Set(const dgg::SetKey909& key, int target, bool loadIfComplete)
{
  Enqueue909Sets({ key }, target, loadIfComplete, dgg::VariantPoolBaker808::Instance().CancelGeneration());
}
// The preview sample of a knob drag (PreviewSample909, not part of the cache): one per voice, one hit of the pot state the knob is at, baked in the background and also kept in "909tmp_<Voice>_v1.f32"; the next position of the knob
// replaces it. It is independent of the cache sets: the release removes the file, the sample stays active until the next drag replaces it.
std::mutex gPreview909Mutex;
uint64_t gPreview909Params[static_cast<int>(dgg::Voice909::kCount)] = {};
bool gPreview909Has[static_cast<int>(dgg::Voice909::kCount)] = {};
bool gPreview909Released[static_cast<int>(dgg::Voice909::kCount)] = {};
std::atomic<unsigned> gPreview909Gen[static_cast<int>(dgg::Voice909::kCount)];
std::atomic<unsigned> gPreview909Warm{0};   // counts the preview requests of all voices: the tune grid jobs (background of the preview lane) stop when it changes
std::string Preview909BaseName(dgg::Voice909 v) { return std::string("909tmp_") + dgg::VoiceName909(v); }
void Release909Preview(dgg::Voice909 voice)
{
  std::lock_guard<std::mutex> lock(gPreview909Mutex); const int v = static_cast<int>(voice);
  if (!gPreview909Has[v]) return;
  std::error_code ec; std::filesystem::remove(VariantFilePath(Preview909BaseName(voice), 1), ec);
  gPreview909Released[v] = true;   // a bake of this pot state that is still queued or running goes on and keeps its result in memory
}
// Pause / Close dropped the queued preview jobs and stopped the running ones: a pot state that was requested but has no sample must be requestable again.
void Forget909PreviewRequests()
{
  gPendingBake909.clear();   // a released pot state is not queued after Pause / Close; its next miss queues it
  std::lock_guard<std::mutex> lock(gPreview909Mutex);
  for (int v = 0; v < static_cast<int>(dgg::Voice909::kCount); ++v)
    if (gPreview909Has[v] && !dgg::PreviewSample909::Instance().Get(static_cast<dgg::Voice909>(v), gPreview909Params[v]))
    {
      gPreview909Has[v] = false;
      dgg::PreviewSample909::Instance().DropPartial(static_cast<dgg::Voice909>(v), gPreview909Params[v]);   // its render was stopped: the unfinished sample goes
    }
}
void Clear909PreviewFiles()   // leftovers of an earlier session
{
  std::error_code ec;
  for (int v = 0; v < static_cast<int>(dgg::Voice909::kCount); ++v) std::filesystem::remove(VariantFilePath(Preview909BaseName(static_cast<dgg::Voice909>(v)), 1), ec);
}
// The renderer of a preview lane thread (one per thread, shared by the preview jobs and the tune grid jobs).
dgg::BakeRunner909& Preview909Runner() { thread_local dgg::BakeRunner909 runner([](const std::string& m) { DGG_Log(m); }); return runner; }
// Passes the finished output of one model run of a preview to its partial sample (played while the rest renders).
struct Preview909Sink : dgg::ProgressSink909
{
  std::shared_ptr<dgg::PreviewPartial909> partial; int run = 0;
  void Push(size_t k0, const float* y, size_t n) override
  {
    partial->PushRun(run, k0, y, n);
  }
};
// Circuit voices: the preview sample of a pot state that has none yet, put together from the reference hits of the circuit (909KnobReference.h). Nothing happens while the library is not ready.
void Apply909KnobReference(const dgg::SetKey909& key)
{
  if (!dgg::KnobReference909::Covers(key.voice) || key.noise != dgg::NoisePath909::Reference5us) return;
  if (dgg::PreviewSample909::Instance().Get(key.voice, key.params)) return;
  const auto bank = dgg::KnobReference909::Instance().Bank(key.voice, key.sampleRateHz);
  std::vector<float> y;
  if (!bank || !bank->ComposeAt(key.params, key.accentCode, key.sampleRateHz, y)) return;
  const int v = static_cast<int>(key.voice);
  std::lock_guard<std::mutex> lock(gPreview909Mutex);
  if (gPreview909Has[v] && gPreview909Params[v] != key.params)   // a circuit render of another pot state: obsolete, and this sample replaces its result
  {
    gPreview909Has[v] = false;
    gPreview909Gen[v].fetch_add(1, std::memory_order_relaxed);
  }
  dgg::PreviewSample909::Instance().SetApprox(key.voice, key.params, std::move(y));
}
// The pot state of a miss while a knob is moved: bakes the preview sample of that pot state (the velocity of this hit) unless it exists or is being baked.
void Enqueue909Preview(const dgg::SetKey909& key)
{
  dgg::AccentRun909 runs[2];
  const int nRuns = dgg::BakeRuns909(key.voice, key.noise, key.accentCode, runs);
  if (nRuns == 0) return;
  // A voice with its reference hits ready needs no preview render: the sample composed from them is the sound of this pot state. The render below serves a voice
  // whose library is not ready.
  dgg::AccentRun909 anchorRuns[2];   // the reference hits cover the accent codes their anchor blend is validated for
  if (key.noise == dgg::NoisePath909::Reference5us && dgg::AccentRuns909(key.voice, key.accentCode, anchorRuns) > 0 && dgg::KnobReference909::Instance().Bank(key.voice, key.sampleRateHz)) { Apply909KnobReference(key); return; }
  const int v = static_cast<int>(key.voice);
  {
    std::lock_guard<std::mutex> lock(gPreview909Mutex);
    if (gPreview909Has[v] && gPreview909Params[v] == key.params && !gPreview909Released[v]) return;   // this pot state is baked or being baked
    std::error_code ec; std::filesystem::remove(VariantFilePath(Preview909BaseName(key.voice), 1), ec);
    gPreview909Params[v] = key.params; gPreview909Has[v] = true; gPreview909Released[v] = false;
  }
  const unsigned ownGen = gPreview909Gen[v].fetch_add(1, std::memory_order_relaxed) + 1;   // a preview job of this voice that still runs for an older pot state
  // Only the Level pot moved against the rendered sample of this voice (same hit, same other pots): the level is a pure divider of the circuit output, the sample of the new level is the rendered one times q / q0; no render.
  if (dgg::PreviewSample909::Instance().Derive(key))
  {
    gPreview909Warm.fetch_add(1, std::memory_order_relaxed);
    gPreview909LastMs.store(0, std::memory_order_relaxed);
    return;
  }
  const unsigned abortGen = dgg::BakeAbortCounter().load();
  const unsigned warmGen = gPreview909Warm.fetch_add(1, std::memory_order_relaxed) + 1;   // the tune grid jobs that run for an earlier preview stop
  const auto requestedAt = std::chrono::steady_clock::now();
  // The model runs of the hit (one for an anchor accent code, two for a blend) are independent: one baker job per run (BakePlan909), the job that finishes last mixes the sample.
  auto plan = std::make_shared<dgg::BakePlan909>();
  plan->Add(key, 1);
  // The hits of this pot state play the finished part of the sample while the runs go on (circuit voices; not when a complete sample of this pot state already stands).
  auto sinks = std::make_shared<std::vector<Preview909Sink>>(static_cast<size_t>(plan->RunCount()));
  if (plan->RunCount() == nRuns && dgg::CircuitRunner909::Supports(key.voice))
    if (auto partial = dgg::PreviewSample909::Instance().Begin(key.voice, key.params, static_cast<size_t>(dgg::HitSeconds909(key.voice) * key.sampleRateHz + 0.5), runs, nRuns))
      for (int r = 0; r < plan->RunCount(); ++r) { Preview909Sink& sk = (*sinks)[static_cast<size_t>(r)]; sk.partial = partial; sk.run = r; plan->SetProgress(r, &(*sinks)[static_cast<size_t>(r)]); }
  for (int r = 0; r < plan->RunCount(); ++r)
    dgg::PreviewLane909::Instance().Enqueue([=]() {
      (void)sinks;   // keeps the sinks of the runs alive until the job is gone
      {
        std::lock_guard<std::mutex> lock(gPreview909Mutex);
        if (!(gPreview909Has[v] && gPreview909Params[v] == key.params)) return;   // the knob moved on while this job waited: nothing to bake
      }
      const dgg::BakeScope bakeScope(abortGen, &gPreview909Gen[v], ownGen);
      dgg::BakeRunner909& runner = Preview909Runner();
      const dgg::NeighbourCalibrationScope909 neighbour;   // an SD calibration of a pot state near the last one starts from its orbit
      std::vector<int> ready;
      if (!dgg::BakeAborted()) plan->Execute(r, runner, ready);
      for (int o : ready)
      {
        std::vector<float> tap; const dgg::BakeResult909 res = plan->Mix(o, tap);
        if (res == dgg::BakeResult909::Ok && !tap.empty() && !dgg::BakeAborted())
        {
          std::lock_guard<std::mutex> lock(gPreview909Mutex);
          if (gPreview909Has[v] && gPreview909Params[v] == key.params)   // not replaced by a newer pot state meanwhile
          {
            // the temporary sample of a knob turn lives in memory only: nothing of a knob drag is written to the cache folder
            dgg::PreviewSample909::Instance().SetRendered(key, std::move(tap));
            gPreview909LastMs.store(static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - requestedAt).count()), std::memory_order_relaxed);
          }
        }
        if (res != dgg::BakeResult909::Ok && !dgg::BakeAborted()) DggAppLog("909 preview bake " + dgg::SetBaseName909(key) + ": RunFailed");
      }
    });
  // Behind the preview, in the time the knob rests: the calibrations of the tune grid of the voice (BD, LT, MT, HT), so that every later tune needs none of its own. Stops with the next preview of the voice.
  if (key.voice != dgg::Voice909::Sd && dgg::CircuitRunner909::Supports(key.voice) && key.voice != dgg::Voice909::Hc)
    dgg::PreviewLane909::Instance().EnqueueBackground([=]() {
      const dgg::BakeScope bakeScope(abortGen, &gPreview909Warm, warmGen);   // any preview request stops it
      if (!dgg::BakeAborted()) Preview909Runner().WarmTuneGrid(key.voice);
    });
}

// Stops enqueuing as soon as the bake was cancelled (CancelPending() changes the generation): this runs on its own thread and takes a while, so without the
// check "Cancel" would drop the queue and the rest of the default sets would be queued again right behind it.
void Enqueue909FactoryDefaults(double sr, int target, uint64_t cancelGen)
{
  const int rate = static_cast<int>(std::lround(sr));
  Enqueue909Sets(dgg::FactoryDefaultKeys909(rate), target, /*loadIfComplete=*/true, cancelGen);
  if (dgg::VariantPoolBaker808::Instance().CancelGeneration() != cancelGen) return;
  // The reference hits of knob editing: the ones built into the plugin; without them rendered once per sample rate behind the cache bake and stored next to the cache sets.
  dgg::KnobReference909::Instance().Start(rate, [rate](dgg::Voice909 v) { return Knob909ReferencePath(v, rate); }, []() { return dgg::VariantPoolBaker808::Instance().IsIdle(); }, [](const std::string& m) { DggAppLog(m); }, dgg::LoadKnobAsset909);
}

// The factory-default entries of the instrument table's Ride, HiHat and Cymbal rows, in bake order (ride, hi-hat, cymbal).
std::vector<dgg::FactoryDefaultEntry> FactoryDefaultEntries()
{
  std::vector<dgg::FactoryDefaultEntry> out;
  for (const dgg::EngineKind kind : { dgg::EngineKind::Ride, dgg::EngineKind::HiHat, dgg::EngineKind::Cymbal })
    for (const dgg::InstrumentDef& d : dgg::kInstruments)
      if (d.kind == kind) out.push_back(FactoryEntryOf(d));
  return out;
}

// Counts the variant files of all factory-default sets (808 and 909) that are complete on disk and the number of files there should be.
void CountFactoryDefaultFiles(double sr, int target, int& ready, int& total)
{
  std::set<std::string> names;
  for (const auto& e : FactoryDefaultEntries()) names.insert(dgg::FactoryDefaultBaseName(e, sr));
  ready = 0; total = 0;
  for (const std::string& n : names)
    for (int v = 1; v <= target; ++v) { ++total; if (VariantFileValid(VariantFilePath(n, v))) ++ready; }
  for (const auto& k : dgg::FactoryDefaultKeys909(static_cast<int>(std::lround(sr))))   // the 909 sets (the PCM voices have one variant)
    for (int v = 1; v <= dgg::VariantTarget909(k.voice, target); ++v) { ++total; if (VariantFileValid(VariantFilePath(dgg::SetBaseName909(k), v))) ++ready; }
}

void EnqueueFactoryDefaultSet(const dgg::FactoryDefaultEntry& e, double sr, int target)
{
  const dgg::VariantKey128808 key = dgg::FactoryDefaultKey(e, sr);
  // resident from the start: a first hit on a key that is only on disk would miss and stay silent
  if (e.kind == 1) EnqueueHiHatSet(key, target, /*loadIfComplete=*/true);
  else EnqueueRideSet(e.kind == 0 ? "ride" : "cymbal", key, target, /*loadIfComplete=*/true);
}
}  // namespace

// The instrument table's defaults are the initial state of the voices (constructor) and define the factory-default cache sets: a
// voice at its default plays exactly the set named in default.index. Once any voice parameter has been set (a loaded project, a
// knob turn) the voices are left alone and only the default sets are (re)baked.
void DrumGroover::HandleSetFactoryDefaults(const nlohmann::json& /*payload*/)
{
  ApplyFactoryDefaults();
}
