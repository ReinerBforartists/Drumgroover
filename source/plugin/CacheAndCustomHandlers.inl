// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
//
// Cache panel requests, variant bakes on demand, custom instruments, pads and levels.
// Part of DrumGroover.cpp: included there once, at this place in the translation unit; not compiled on its own.


// The factory-default sets come from the instrument table, not from whatever the live voices currently hold, so
// they stay correct when the table changes. default.index is rewritten
// to exactly this list; sets that dropped out of it become ordinary,
// evictable cache. Baking runs on a background thread (it also reads
// existing files); the index is written first so the sets are protected
// from the moment they exist.
void DrumGroover::ApplyFactoryDefaults()
{
  const std::vector<dgg::FactoryDefaultEntry> entries = FactoryDefaultEntries();
  const double sr = GetSampleRate();

  std::set<std::string> names;
  for (const auto& e : entries) names.insert(dgg::FactoryDefaultBaseName(e, sr));
  for (const auto& k : dgg::FactoryDefaultKeys909(static_cast<int>(std::lround(sr)))) names.insert(dgg::SetBaseName909(k));

  if (names.empty()) return;
  if (!std::filesystem::exists(GetCacheDir() / "default.index")) gFirstRunBake.store(true);
  WriteDefaultIndex(names);
  DGG_Log("ApplyFactoryDefaults: " + std::to_string(names.size()) + " default sets, sr=" + std::to_string(sr));

  EnqueueFactoryDefaultBakes();
}

// Queues the factory-default sets (808 and 909) that are not complete yet on its own thread (the sets are checked file by file, which takes a while).
// Stops as soon as the bake is cancelled (CancelPending() changes the generation).
void DrumGroover::EnqueueFactoryDefaultBakes()
{
  const std::vector<dgg::FactoryDefaultEntry> entries = FactoryDefaultEntries();
  const double sr = GetSampleRate();
  const int target = mCacheVariantCount.load(std::memory_order_relaxed);
  const uint64_t cancelGen = dgg::VariantPoolBaker808::Instance().CancelGeneration();
  gDefaultEnqueueRunning.fetch_add(1);
  std::thread([entries, sr, target, cancelGen]() {
    struct Done { ~Done() { gDefaultEnqueueRunning.fetch_sub(1); } } done;   // also on the early return after a Pause
    for (const auto& e : entries)
    {
      if (dgg::VariantPoolBaker808::Instance().CancelGeneration() != cancelGen) return;
      EnqueueFactoryDefaultSet(e, sr, target);
    }
    Enqueue909FactoryDefaults(sr, target, cancelGen);
    const auto snap = dgg::VariantPoolBaker808::Instance().GetSnapshot();
    if (snap.pendingJobs > 0 || snap.unitsPlanned > snap.unitsDone)
      DggAppLog("Default sets queued: planned " + std::to_string(snap.unitsPlanned) + " sounds, done " + std::to_string(snap.unitsDone) + ", jobs pending " + std::to_string(snap.pendingJobs));
  }).detach();
}

std::vector<dgg::VariantBakeTarget> DrumGroover::CurrentBakeTargets()
{
  const double sr = GetSampleRate();
  std::vector<dgg::VariantBakeTarget> targets;
  std::set<std::string> seen;
  auto add = [&](int kind, const dgg::VariantKey128808& key) {
    const std::string name = kind == 1 ? dgg::HiHat808Voice::VariantPoolBaseName(key) : dgg::RideVoice808::VariantPoolBaseName(key);
    if (seen.insert(name).second) targets.push_back({ kind, key, name });
  };

  for (const auto& e : FactoryDefaultEntries()) add(e.kind, dgg::FactoryDefaultKey(e, sr));

  for (int i = 0; i < (int)mRidePools.size(); i++)
  {
    auto& voices = mRidePools[i].Voices();
    if (!voices.empty()) add(0, dgg::RideVoiceKey(dgg::RideArticulationForPool(i), voices[0], sr));
  }
  for (int i = 0; i < (int)mHiHatPools.size(); i++)
  {
    auto& voices = mHiHatPools[i].Voices();
    if (!voices.empty()) add(1, dgg::HiHatVoiceKey(i, voices[0], sr));
  }
  for (int i = 0; i < (int)mCymbalPools.size(); i++)
  {
    auto& voices = mCymbalPools[i].Voices();
    if (!voices.empty()) add(2, dgg::RideVoiceKey(dgg::CymbalArticulationForPool(i), voices[0], sr));
  }
  for (const dgg::SetKey909& k : dgg::FactoryDefaultKeys909(static_cast<int>(std::lround(sr))))
  {
    const std::string name = dgg::SetBaseName909(k);
    if (seen.insert(name).second) targets.push_back({ 12, {}, name, k });
  }

  return targets;
}

namespace {
// The bake order the user confirmed in the Cache panel: every set in
// `targets` must have variants 1..value on disk before it counts as done.
// Completion is judged by the files, not by the baker's queue.
struct ApplyJob
{
  bool active = false;
  int value = 0;
  int total = 0;
  int retriesWithoutProgress = 0;
  int remainingAtLastRetry = 0;
  std::vector<dgg::VariantBakeTarget> targets;
  std::chrono::steady_clock::time_point lastPoll{};
};
std::mutex gApplyJobMutex;
ApplyJob gApplyJob;

constexpr int kApplyMaxRetriesWithoutProgress = 3;

int CountMissingFiles(const std::vector<dgg::VariantBakeTarget>& targets, int value)
{
  int missing = 0;
  for (const auto& t : targets) missing += (int)MissingVariantSlots(t.baseName, t.kind == 12 ? dgg::VariantTarget909(t.key909.voice, value) : value).size();
  return missing;
}

void EnqueueTargets(const std::vector<dgg::VariantBakeTarget>& targets, int value)
{
  std::vector<dgg::SetKey909> keys909;
  for (const auto& t : targets)
  {
    switch (t.kind)
    {
      case 1: EnqueueHiHatSet(t.key, value, /*loadIfComplete=*/true); break;
      case 12: keys909.push_back(t.key909); break;
      default: EnqueueRideSet(t.kind == 0 ? "ride" : "cymbal", t.key, value, /*loadIfComplete=*/true); break;
    }
  }
  Enqueue909Sets(keys909, value, /*loadIfComplete=*/true, dgg::VariantPoolBaker808::Instance().CancelGeneration());
}
}  // namespace

void DrumGroover::HandleQueryCacheBakeEstimate(const nlohmann::json& payload)
{
  const int value = std::clamp(payload.value("value", 7), 1, 20);
  int missing = 0, missingRide = 0, missingHiHat = 0, missingOther = 0;
  for (const auto& t : CurrentBakeTargets())
  {
    const int n = (int)MissingVariantSlots(t.baseName, t.kind == 12 ? dgg::VariantTarget909(t.key909.voice, value) : value).size();
    missing += n;
    (t.kind == 1 ? missingHiHat : t.kind >= 3 ? missingOther : missingRide) += n;
  }

  // Projected cache size after baking: current size plus the missing files. With files already in the cache their average size is the basis.
  // An empty cache has none: a recording is at most about 7 s long (a normal hit up to 4 s, an accented cymbal hit up to about 6.6 s), 4 bytes per sample.
  const CacheUsage usage = MeasureCache();
  const double bytesPerFile = usage.files > 0 ? (double)usage.bytes / usage.files : 5.0 * GetSampleRate() * sizeof(float);
  const double newBytes = missing * bytesPerFile;

  auto& baker = dgg::VariantPoolBaker808::Instance();
  SendBridgeMessage("cacheBakeEstimate", {
    {"value", value}, {"missing", missing}, {"avgBakeMs", baker.AverageBakeMs()},
    {"threads", baker.ThreadCount()},
    {"projectedBytes", (double)usage.bytes + newBytes},
    {"limitBytes", (double)CacheMaxBytes()} });
}

void DrumGroover::SendCacheInfo()
{
  const CacheUsage usage = MeasureCache();
  SendBridgeMessage("cacheInfo", {
    {"usedBytes", (double)usage.bytes}, {"files", usage.files}, {"limitGiB", ReadCacheLimitGiB()},
    {"rebakeOnChange", ReadRebakeOnChange()}, {"cacheOffHiHat", gCacheOffHiHat.load(std::memory_order_relaxed)}, {"cacheOffRide", gCacheOffRide.load(std::memory_order_relaxed)} });
}

void DrumGroover::HandleSetRebakeOnChange(const nlohmann::json& payload)
{
  WriteRebakeOnChange(payload.value("on", false));
  SendCacheInfo();
}

// Per instrument: cache on = play the variant pool, report a miss and synthesise it live; cache off = no pool lookup,
// no miss reports, no baking (the Enqueue*Set functions return), every hit is synthesised live.
void DrumGroover::SetVoiceCacheFlags(bool hiHatOff, bool rideOff)
{
  ForEachHiHatPool([hiHatOff](const dgg::InstrumentDef&, auto& pool) {
    for (auto& v : pool.Voices()) { v.diagUseVariantPool = !hiHatOff; v.cacheOnly = !hiHatOff; }
  });
  for (auto& p : mRidePools)
    for (auto& v : p.Voices()) { v.diagUseVariantPool = !rideOff; v.cacheOnly = !rideOff; }
  for (auto& p : mCymbalPools)
    for (auto& v : p.Voices()) { v.diagUseVariantPool = !rideOff; v.cacheOnly = !rideOff; }
}

void DrumGroover::HandleSetRenderCachedSamples(const nlohmann::json& payload)
{
  gRenderCachedSamples.store(payload.value("enabled", false), std::memory_order_relaxed);
}

void DrumGroover::ApplyCacheMode(bool hiHatOff, bool rideOff)
{
  gCacheOffHiHat.store(hiHatOff, std::memory_order_relaxed);
  gCacheOffRide.store(rideOff, std::memory_order_relaxed);
  SetVoiceCacheFlags(hiHatOff, rideOff);
  mOfflineLiveActive.store(false);
  DGG_Log(std::string("ApplyCacheMode: hihat ") + (hiHatOff ? "live" : "cache") + ", ride/cymbal " + (rideOff ? "live" : "cache"));
}

void DrumGroover::HandleSetCacheDisabled(const nlohmann::json& payload)
{
  const std::string instrument = payload.value("instrument", "");
  const bool disabled = payload.value("disabled", false);
  bool hiHatOff = gCacheOffHiHat.load(std::memory_order_relaxed), rideOff = gCacheOffRide.load(std::memory_order_relaxed);
  if (instrument == "hihat") { hiHatOff = disabled; WriteSettingsField("cacheOffHiHat", disabled); }
  else if (instrument == "ride") { rideOff = disabled; WriteSettingsField("cacheOffRide", disabled); }
  else return;
  ApplyCacheMode(hiHatOff, rideOff);
  if (!disabled)   // back on: load or bake whatever the current settings need
  {
    ApplyFactoryDefaults();
    if (instrument == "ride")
    {
      for (int i = 0; i < (int)mRidePools.size(); ++i) EnqueueRideVariantBake(i);
      for (int i = 0; i < (int)mCymbalPools.size(); ++i) EnqueueCrashVariantBake(i);
    }
    else for (int i = 0; i < (int)mHiHatPools.size(); ++i) EnqueueHiHatVariantBake(i);
  }
  SendCacheInfo();
}

// Stores the machine-wide cache size limit and applies it right away:
// lowering it below the current size evicts the oldest non-default sets.
void DrumGroover::HandleSetCacheLimit(const nlohmann::json& payload)
{
  WriteCacheLimitGiB(payload.value("gib", kDefaultCacheLimitGiB));
  EvictCacheIfOverBudget();
  SendCacheInfo();
}

// "Close" of the paused bake dialog: ends the whole bake. Finished files stay, what is missing is calculated at the next start (Pause has already stopped the hits being rendered).
void DrumGroover::HandleAbortCacheBake(const nlohmann::json&)
{
  dgg::VariantPoolBaker808::Instance().CancelPending();
  dgg::PreviewLane909::Instance().CancelPending();
  dgg::pcmfast::BakeAbortGeneration().fetch_add(1);
  Forget909PreviewRequests();
  dgg::VariantPoolBaker808::Instance().ResetPlan();
  ReleaseAllSlots();
  gFirstRunBake.store(false);
  DggAppLog("Cache bake closed by the user");
}

// Pause / Resume of the first-start bake: Cancel (below) drops the queue; Resume queues what is still missing, the finished files stay.
void DrumGroover::HandleResumeCacheBake(const nlohmann::json&)
{
  gFirstRunBake.store(true);
  DggAppLog("Cache bake resumed by the user");
  EnqueueFactoryDefaultBakes();
}

// Stops the running bake: queued jobs are dropped, jobs already rendering
// finish their file. Files baked so far stay, so applying again resumes
// where this stopped. The variant count in effect was never changed by the
// order, only the pools' target is put back to it.
void DrumGroover::HandleCancelCacheBake(const nlohmann::json&)
{
  {
    std::lock_guard<std::mutex> lock(gApplyJobMutex);
    gApplyJob.active = false;
  }
  dgg::VariantPoolBaker808::Instance().CancelPending();
  dgg::PreviewLane909::Instance().CancelPending();
  dgg::pcmfast::BakeAbortGeneration().fetch_add(1);   // Pause is pause: the 909 hits being rendered stop within a few milliseconds and are discarded (nothing half-finished is stored)
  Forget909PreviewRequests();
  {
    const auto snap = dgg::VariantPoolBaker808::Instance().GetSnapshot();
    DggAppLog("Cache bake paused by the user: planned " + std::to_string(snap.unitsPlanned) + " sounds, done " + std::to_string(snap.unitsDone) + ", jobs pending " + std::to_string(snap.pendingJobs));
  }
  dgg::VariantPoolBaker808::Instance().ResetPlan();   // the dropped jobs' planned units go; Resume plans only what is still missing (the dialog adds the sounds already ready)
  ReleaseAllSlots();
  gFirstRunBake.store(false);
  HandleSetCacheVariantCount({ {"value", mCacheVariantCount.load(std::memory_order_relaxed)} });
  SendBridgeMessage("cacheBakeCancelled", nlohmann::json::object());
}

// Starts baking every file needed for payload.value variants per set. The
// count in effect (mCacheVariantCount) is NOT changed here: PollApplyJob()
// adopts the new value once all its files are verified on disk.
void DrumGroover::HandleApplyCacheVariantCount(const nlohmann::json& payload)
{
  const int value = std::clamp(payload.value("value", 7), 1, 20);
  std::vector<dgg::VariantBakeTarget> targets = CurrentBakeTargets();
  {
    std::lock_guard<std::mutex> lock(gApplyJobMutex);
    gApplyJob = ApplyJob{};
    gApplyJob.active = true;
    gApplyJob.value = value;
    gApplyJob.total = CountMissingFiles(targets, value);
    gApplyJob.remainingAtLastRetry = gApplyJob.total;
    gApplyJob.targets = targets;
  }
  EnqueueTargets(targets, value);
}

// Called from OnIdle. While an applied variant count is being baked, checks
// the files on disk (throttled), reports progress and closes the job only
// once every file of every target set exists. If the baker runs dry with
// files still missing (a failed write, or the cache size cap evicting a set)
// the missing slots are queued again; after several rounds without progress
// the job is reported as failed instead of waiting forever.
void DrumGroover::PollApplyJob()
{
  std::lock_guard<std::mutex> lock(gApplyJobMutex);
  if (!gApplyJob.active) return;
  const auto now = std::chrono::steady_clock::now();
  if (now - gApplyJob.lastPoll < std::chrono::milliseconds(300)) return;
  gApplyJob.lastPoll = now;

  const int remaining = CountMissingFiles(gApplyJob.targets, gApplyJob.value);
  bool failed = false;
  if (remaining > 0 && dgg::VariantPoolBaker808::Instance().IsIdle())
  {
    if (remaining < gApplyJob.remainingAtLastRetry) gApplyJob.retriesWithoutProgress = 0;
    else gApplyJob.retriesWithoutProgress++;
    gApplyJob.remainingAtLastRetry = remaining;
    if (gApplyJob.retriesWithoutProgress >= kApplyMaxRetriesWithoutProgress) failed = true;
    else EnqueueTargets(gApplyJob.targets, gApplyJob.value);
  }

  const bool done = remaining == 0 || failed;
  if (done)
  {
    gApplyJob.active = false;
    // Adopt the new count once verified; on failure put the pools' target
    // back to the count still in effect.
    HandleSetCacheVariantCount({ {"value", remaining == 0 ? gApplyJob.value : mCacheVariantCount.load(std::memory_order_relaxed)} });
    DGG_Log("ApplyCacheVariantCount: " + std::string(failed ? "FAILED" : "verified") + ", value="
      + std::to_string(gApplyJob.value) + ", missing=" + std::to_string(remaining));
  }
  SendBridgeMessage("cacheApplyProgress", {
    {"active", !done}, {"verified", remaining == 0}, {"failed", failed},
    {"total", gApplyJob.total}, {"remaining", remaining} });
}

void DrumGroover::EnqueueRideVariantBake(int poolIndex, bool rebakeAll, int accentStep)
{
  if (poolIndex < 0 || poolIndex >= (int)mRidePools.size()) return;
  auto& voices = mRidePools[poolIndex].Voices();
  if (voices.empty()) return;
  EnqueueRideSet("ride", dgg::RideVoiceKey(dgg::RideArticulationForPool(poolIndex), voices[0], GetSampleRate(), accentStep),
    mCacheVariantCount.load(std::memory_order_relaxed), /*loadIfComplete=*/true, rebakeAll);
}

void DrumGroover::EnqueueHiHatVariantBake(int poolIndex, bool rebakeAll, int accentStep)
{
  if (poolIndex < 0 || poolIndex >= (int)mHiHatPools.size()) return;
  auto& voices = mHiHatPools[poolIndex].Voices();
  if (voices.empty()) return;
  EnqueueHiHatSet(dgg::HiHatVoiceKey(poolIndex, voices[0], GetSampleRate(), accentStep),
    mCacheVariantCount.load(std::memory_order_relaxed), /*loadIfComplete=*/true, rebakeAll);
}

// Cymbal plays through RideVoice808 (Crash/Mute articulations, see
// 808RideVoice.h); poolIndex = cymbalPos * 2 + (isMute ? 1 : 0).
void DrumGroover::EnqueueCrashVariantBake(int poolIndex, bool rebakeAll, int accentStep)
{
  if (poolIndex < 0 || poolIndex >= (int)mCymbalPools.size()) return;
  auto& voices = mCymbalPools[poolIndex].Voices();
  if (voices.empty()) return;
  EnqueueRideSet("cymbal", dgg::RideVoiceKey(dgg::CymbalArticulationForPool(poolIndex), voices[0], GetSampleRate(), accentStep),
    mCacheVariantCount.load(std::memory_order_relaxed), /*loadIfComplete=*/true, rebakeAll);
}

void DrumGroover::DrainCacheMisses()
{
  ServiceKnobPreview909(GetSampleRate());
  dgg::SetKey909 miss909;   // sets that a TR-909 hit found missing (the 909 drag state is separate from the guard below)
  while (dgg::MissQueue909::Instance().Pop(miss909))
  {
    DGG_Log("CacheMiss909: " + dgg::SetBaseName909(miss909));
    if (DragActive909()) { Enqueue909Preview(miss909); continue; }   // a knob is being moved: the one temporary sample of the voice (memory only), replaced by the next pot state
    if (miss909.params != 0) Apply909KnobReference(miss909);   // what the hits play while the set below is rendered
    if (BakePending909(miss909.voice, miss909.params)) continue;   // just released: queued when the knobs rest
    Enqueue909Set(miss909, mCacheVariantCount.load(std::memory_order_relaxed), /*loadIfComplete=*/true);
  }
  if (mParamDragging.load(std::memory_order_relaxed))
  {
    constexpr int64_t kDragWatchdogMs = 3000;   // no setVoiceParam for this long: the release was lost, the drag is over
    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (nowMs - mParamEditMs.load(std::memory_order_relaxed) < kDragWatchdogMs) return;   // the bits stay set until the release drops them
    mParamDragging.store(false, std::memory_order_relaxed);
  }
  for (int w = 0; w < 2; ++w)
  {
    uint64_t bits = mMissNoteBits[w].exchange(0, std::memory_order_relaxed);
    while (bits)
    {
      int b = 0;
      while (!((bits >> b) & 1)) ++b;
      bits &= bits - 1;
      for (const auto& target : NoteToVariantPoolTargets(w * 64 + b))
      {
        DGG_Log("CacheMiss: note " + std::to_string(w * 64 + b) + " -> " + target.instrument + " pool " + std::to_string(target.poolIndex));
        if (target.instrument == "ride")   EnqueueRideVariantBake(target.poolIndex);
        if (target.instrument == "hihat")  EnqueueHiHatVariantBake(target.poolIndex);
        if (target.instrument == "cymbal") EnqueueCrashVariantBake(target.poolIndex);
      }
    }
  }

  // Accented hits that found no baked variant of their accented set: bake that set now (on demand, never ahead of time), at the current Accent amount; the hit itself was played live.
  const int accentStep = dgg::QuantizeAccentStep(mAccentAmount.load(std::memory_order_relaxed));
  for (int w = 0; w < 2; ++w)
  {
    uint64_t bits = mMissAccentNoteBits[w].exchange(0, std::memory_order_relaxed);
    while (bits)
    {
      int b = 0;
      while (!((bits >> b) & 1)) ++b;
      bits &= bits - 1;
      if (accentStep <= 0) continue;
      for (const auto& target : NoteToVariantPoolTargets(w * 64 + b))
      {
        DGG_Log("CacheMissAccent: note " + std::to_string(w * 64 + b) + " -> " + target.instrument + " pool " + std::to_string(target.poolIndex) + " accent step " + std::to_string(accentStep));
        if (target.instrument == "ride")   EnqueueRideVariantBake(target.poolIndex, false, accentStep);
        if (target.instrument == "hihat")  EnqueueHiHatVariantBake(target.poolIndex, false, accentStep);
        if (target.instrument == "cymbal") EnqueueCrashVariantBake(target.poolIndex, false, accentStep);
      }
    }
  }
}


// The UI tells which track each custom instrument is assigned to (Add Track dialog): {"assignments":[{"instrument":id,"trackId":..,"gm":..}]}
// (an instrument without an entry is unassigned). A bake of the instrument follows, so its set is resident for the first hit.

void DrumGroover::HandleSetCustomInstruments(const nlohmann::json& payload)
{
  std::string ids[dgg::kNumCustomInstruments];
  int notes[dgg::kNumCustomInstruments];
  for (int k = 0; k < dgg::kNumCustomInstruments; k++) notes[k] = -1;
  if (payload.contains("assignments") && payload["assignments"].is_array())
    for (const auto& a : payload["assignments"])
    {
      const int k = dgg::CustomInstrumentIndex(a.value("instrument", "").c_str());
      const std::string trackId = a.value("trackId", "");
      if (k < 0 || trackId.empty()) continue;
      ids[k] = trackId;
      notes[k] = std::clamp(a.value("gm", -1), -1, 127);
    }
  {
    std::lock_guard<std::mutex> lock(mCustomMutex);
    for (int k = 0; k < dgg::kNumCustomInstruments; k++) mCustomTrackId[k] = ids[k];
  }
  bool gainsChanged = false;
  for (int k = 0; k < dgg::kNumCustomInstruments; k++)
  {
    const int previous = mCustomNote[k].load(std::memory_order_relaxed);
    mCustomNote[k].store(notes[k], std::memory_order_relaxed);
    // A newly assigned note starts with the instrument's default Volume (the "volume" of its table row) unless its gain was already changed.
    if (notes[k] >= 0 && notes[k] != previous)
    {
      const double volume = dgg::DefaultOf(dgg::CustomInstrument(k), "volume", 1.0);
      if (volume != 1.0 && mArticulationGain[notes[k]].load(std::memory_order_relaxed) == 1.0)
      {
        mArticulationGain[notes[k]].store(volume, std::memory_order_relaxed);
        gainsChanged = true;
      }
    }
    DGG_Log(std::string("HandleSetCustomInstruments: ") + dgg::CustomInstrument(k).name + " track='" + ids[k] + "' note=" + std::to_string(notes[k]));
  }
  if (gainsChanged) SendBridgeMessage("articulationLevelState", BuildArticulationGainsJson(mEngineMode.load(std::memory_order_relaxed) == static_cast<int>(EngineMode::LoFi)));
}

// Preview of a custom instrument from the UI (knobs of its Drum Engine card, no track needed): the note-on takes the preview queue like
// every preview, on a channel of its own (kCustomPreviewMidiChannel) with the registry index as note number.
void DrumGroover::HandleCustomPreview(const nlohmann::json& payload)
{
  const int k = payload.value("index", -1);
  if (k < 0 || k >= dgg::kNumCustomInstruments) return;
  IMidiMsg msg;
  const int vel = std::clamp(payload.value("velocity", 127), 1, 127);   // the volume knob is applied to the output, not to the velocity
  mUiPreviewAccent.store(payload.value("accent", false), std::memory_order_relaxed);
  mUiPreviewStrong.store(payload.value("st", false), std::memory_order_relaxed);
  msg.MakeNoteOnMsg(k, vel, 0, kCustomPreviewMidiChannel);
  if (!GetBypassed()) mPreviewQueue.Push(msg);
  DGG_Log("HandleCustomPreview: instrument=" + std::string(dgg::CustomInstrument(k).name));
}

// Volume knob of a custom instrument card that has no track (with a track the knob is the note gain, setArticulationLevel).
void DrumGroover::HandleSetCustomPreviewGain(const nlohmann::json& payload)
{
  const int k = payload.value("index", -1);
  if (k < 0 || k >= dgg::kNumCustomInstruments) return;
  mCustomPreviewGain[k].store(std::clamp(payload.value("value", 1.0), 0.0, 3.0), std::memory_order_relaxed);
}

// audio thread: a short try-lock, a contended lookup simply does not trigger
int DrumGroover::CustomInstrumentForTrack(const std::string& trackId)
{
  std::unique_lock<std::mutex> lock(mCustomMutex, std::try_to_lock);
  if (!lock.owns_lock() || trackId.empty()) return -1;
  for (int k = 0; k < dgg::kNumCustomInstruments; k++) if (mCustomTrackId[k] == trackId) return k;
  return -1;
}

// Accent of one note, 0..1 of the 808 trigger range: a normal note runs at the calibrated 4.09 V trigger amplitude (0), an accented one at the amount set in the Drum Engine
// (4.09 V + amount * 9.91 V, up to the 14 V of the 808's accent bus). The voices without an accent stage ignore it.
double DrumGroover::AccentFor(bool accent) const
{
  return accent ? std::clamp(mAccentAmount.load(std::memory_order_relaxed), 0.0, 1.0) : 0.0;
}

void DrumGroover::TriggerCustom(int k, double velocity01, double gain, bool accent)
{
  gain *= dgg::LevelNormCustom(dgg::CustomInstrument(k));
  if (dgg::CustomInstrument(k).kind == dgg::CustomKind::Kit909)   // a 909 instrument: DAC code and velocity level as for the kit voices
  {
    auto& pool = m909CustomPools[k];
    pool.SetNextGain(gain * dgg::VelocityGain909(static_cast<dgg::Voice909>(dgg::CustomInstrument(k).arg), velocity01, dgg::NextTotalAccent909()));
    const int hit = pool.Trigger(velocity01);
    dgg::HandOver909(pool, hit, [&](auto&& f) { f(pool); });   // Hand Clap: one circuit per instrument
    return;
  }
  const double accent01 = AccentFor(accent);
  if (IsPc2Kind(dgg::CustomInstrument(k).kind))
  {
    mCustomPc2Pools[k].SetNextGain(gain);
    mCustomPc2Pools[k].SetNextAccent(accent01);
    mCustomPc2Pools[k].Trigger(velocity01);
    return;
  }
  if (IsCbKind(dgg::CustomInstrument(k).kind))
  {
    mCustomCbPools[k].SetNextGain(gain);
    mCustomCbPools[k].SetNextAccent(accent01);
    mCustomCbPools[k].TriggerResident(velocity01);
    return;
  }
  if (IsHcKind(dgg::CustomInstrument(k).kind))
  {
    mCustomHcPools[k].SetNextGain(gain);
    mCustomHcPools[k].SetNextAccent(accent01);
    if (mCustomHcPools[k].TriggerWeaker(velocity01) < 0)   // one hand clap circuit: a weaker hit continues it, any other takes over (maracas voices ignore both)
    {
      mCustomHcPools[k].RetireAll();
      mCustomHcPools[k].Trigger(velocity01);
    }
    return;
  }
  if (dgg::CustomInstrument(k).kind != dgg::CustomKind::Conga)
  {
    mCustomRmPools[k].SetNextGain(gain);
    mCustomRmPools[k].SetNextAccent(accent01);
    mCustomRmPools[k].TriggerResident(velocity01);   // rim shot: one circuit; claves voices never hold one
    return;
  }
  mCustomPools[k].SetNextGain(gain);
  mCustomPools[k].SetNextAccent(accent01);
  mCustomPools[k].TriggerResident(velocity01);
}

void DrumGroover::HandleSetPadPos(const nlohmann::json& payload)
{
  const std::string family = payload.value("family", "");
  const int index = payload.value("index", -1);
  if (family.empty() || index < 0) return;
  const std::string key = family + ":" + std::to_string(index);
  PadPos pos;
  pos.x = payload.value("x", 0.5);
  pos.y = payload.value("y", 0.5);
  pos.synced = payload.value("synced", true);
  std::lock_guard<std::mutex> lock(mStateMutex);
  const auto old = mPadPositions.find(key);
  if (old == mPadPositions.end() || old->second.x != pos.x || old->second.y != pos.y || old->second.synced != pos.synced) MarkProjectDirty();
  mPadPositions[key] = pos;
}

void DrumGroover::HandleSetArticulationLevel(const nlohmann::json& payload)
{
  const int note      = payload.value("note", -1);
  const double value  = payload.value("value", 1.0);
  if (note < 0 || note > 127)
  {
    DGG_Log("HandleSetArticulationLevel: note out of range: " + std::to_string(note));
    return;
  }
  const int engineMode = mEngineMode.load(std::memory_order_relaxed);
  if (engineMode == static_cast<int>(EngineMode::LoFi))
  {
    mArticulationGainLoFi[note].store(value, std::memory_order_relaxed);
  }
  else
  {
    mArticulationGain[note].store(value, std::memory_order_relaxed);
  }
  DGG_Log("HandleSetArticulationLevel: note=" + std::to_string(note) + " value=" + std::to_string(value) + " engine=" + (engineMode == static_cast<int>(EngineMode::LoFi) ? "lofi" : "internal"));
}
