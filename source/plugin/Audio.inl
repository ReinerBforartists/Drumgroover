// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
//
// Triggering, MIDI, reset, state chunk and ProcessBlock.
// Part of DrumGroover.cpp: included there once, at this place in the translation unit; not compiled on its own.

#if IPLUG_DSP
// Triggers the pool of a table instance.
void DrumGroover::TriggerInstrument(const dgg::InstrumentDef& inst, double velocity01, double gain, bool accent)
{
  const double accent01 = AccentFor(accent);
  gain *= dgg::LevelNorm808(inst.channel);
  switch (inst.kind)
  {
    case dgg::EngineKind::SnareSd: mSnareSdPools[inst.poolSlot].SetNextGain(gain); mSnareSdPools[inst.poolSlot].SetNextAccent(accent01); mSnareSdPools[inst.poolSlot].Trigger(velocity01); break;
    case dgg::EngineKind::RmRim: mSnareRmPools[inst.poolSlot].SetNextGain(gain); mSnareRmPools[inst.poolSlot].SetNextAccent(accent01); mSnareRmPools[inst.poolSlot].TriggerResident(velocity01); break;
    case dgg::EngineKind::Tom: mTomPools[inst.poolSlot].SetNextGain(gain); mTomPools[inst.poolSlot].SetNextAccent(accent01); mTomPools[inst.poolSlot].TriggerResident(velocity01); break;
    case dgg::EngineKind::Ride:
    {
      // A further hit lets the ringing ones go on: in the one circuit the old envelopes of two of the three cells are still there after a retrigger (NGSpice double hit: the sum of both hits is closer to it
      // than cutting the old one). Only the Mute hit (a performance articulation) chokes, after its own trigger, every other ride pool.
      const bool isMute = dgg::StrEq(inst.articulation, "Mute");
      mRidePools[inst.poolSlot].SetNextGain(gain); mRidePools[inst.poolSlot].SetNextAccent(accent01);
      mRidePools[inst.poolSlot].TriggerContinuing(velocity01, dgg::RideArticulationForPool(inst.poolSlot));
      if (isMute)
      {
        ForEachRidePool([&inst](const dgg::InstrumentDef& d, auto& pool) { if (d.paramIndex != inst.paramIndex) pool.ChokeAll(); });
        break;
      }
      break;
    }
    case dgg::EngineKind::Cymbal:   // Crash and Mute play RideVoice808's articulations of the same names
      mCymbalPools[inst.poolSlot].SetNextGain(gain); mCymbalPools[inst.poolSlot].SetNextAccent(accent01); mCymbalPools[inst.poolSlot].TriggerContinuing(velocity01, inst.isMute ? dgg::RideVoice808::Articulation::Mute : dgg::RideVoice808::Articulation::Crash);
      if (inst.isMute)   // a mute hit chokes the crash of its cymbal
        ForEachCymbalPool([&inst](const dgg::InstrumentDef& d, auto& pool) { if (d.cymbalPos == inst.cymbalPos && !d.isMute) pool.ChokeAll(); });
      break;
    case dgg::EngineKind::HiHat: mHiHatCircuit.Trigger(mHiHatPools, inst, velocity01, gain, accent01); break;
    case dgg::EngineKind::Kick:
      mKickPools[inst.poolSlot].SetNextGain(gain); mKickPools[inst.poolSlot].SetNextAccent(accent01); mKickPools[inst.poolSlot].Trigger(velocity01);
      break;
    default: break;
  }
}

void DrumGroover::TriggerGmNote(int note, double velocity01, bool accent)
{
  const uint32_t missBefore = dgg::CacheMissSeq().load(std::memory_order_relaxed), missAccentBefore = dgg::CacheMissAccentSeq().load(std::memory_order_relaxed);
  TriggerGmNoteVoices(note, velocity01, accent);
  if (note >= 0 && note < 128 && dgg::CacheMissSeq().load(std::memory_order_relaxed) != missBefore)
    mMissNoteBits[note >> 6].fetch_or(uint64_t(1) << (note & 63), std::memory_order_relaxed);
  if (note >= 0 && note < 128 && dgg::CacheMissAccentSeq().load(std::memory_order_relaxed) != missAccentBefore)
    mMissAccentNoteBits[note >> 6].fetch_or(uint64_t(1) << (note & 63), std::memory_order_relaxed);
}

void DrumGroover::TriggerGmNoteVoices(int note, double velocity01, bool accent)
{
  if (!mActive.load(std::memory_order_relaxed) || mUserMuted.load(std::memory_order_relaxed)) return;

  const int engineMode = mEngineMode.load(std::memory_order_relaxed);
  const double gain = (engineMode == static_cast<int>(EngineMode::LoFi))
      ? mArticulationGainLoFi[note].load(std::memory_order_relaxed)
      : mArticulationGain[note].load(std::memory_order_relaxed);
  const double g_vel = std::min(1.0, velocity01 * gain);   // LoFi voices only: their volume still scales the velocity

  int customK = -1;   // a note of a track with a custom instrument plays that instrument (checked before the kit notes)
  for (int k = 0; k < dgg::kNumCustomInstruments && customK < 0; k++)
    if (note >= 0 && note == mCustomNote[k].load(std::memory_order_relaxed)) customK = k;

  const int familyIdx = NoteToFamilyIndex(note);
  if (customK < 0 && familyIdx >= 0 &&
      engineMode == static_cast<int>(EngineMode::LoFi))
  {
    // Per-voice mixer routing: the LoFi pools are family-granular, so each
    // voice carries its own target channel (same NoteToChannel table as the
    // internal engine); ProcessBlock() routes it into that channel buffer.
    auto& lofiPool = mLoFiPools[familyIdx];
    const int voiceIdx = lofiPool.Trigger(g_vel, NoteToLoFiRole(note));
    lofiPool.Voices()[voiceIdx].SetTargetChannel(NoteToChannel(note));
    return;
  }

  if (customK >= 0) TriggerCustom(customK, std::min(1.0, velocity01), gain, accent);
  else if (const dgg::InstrumentDef* inst = dgg::FindInstrumentByNote(note))
  {
    dgg::Voice909 voice909;
    if (engineMode == static_cast<int>(EngineMode::Kit909) && dgg::VoiceForInstrument909(*inst, voice909)) Trigger909(*inst, std::min(1.0, velocity01), gain);
    else if (engineMode == static_cast<int>(EngineMode::Kit909) && dgg::RimLiveForInstrument909(*inst)) { m909RimPools[inst->poolSlot].SetNextGain(gain * dgg::VelocityGain909(dgg::LevelCurve909::Rm, std::min(1.0, velocity01), dgg::NextTotalAccent909())); m909RimPools[inst->poolSlot].Trigger(std::min(1.0, velocity01)); }
    else TriggerInstrument(*inst, std::min(1.0, velocity01), gain, accent);
  }
}

void DrumGroover::Setup909Pools(double sampleRate)
{
  dgg::LiveSynth909::Instance().Enable([]() -> std::unique_ptr<dgg::LiveSource909> { return std::unique_ptr<dgg::LiveSource909>(new dgg::PcmModelRunner909()); });   // the live first hit of a cache miss (idempotent)
  dgg::LiveSynth909::Instance().Prebuild(static_cast<int>(std::lround(sampleRate)));   // tables of the PCM voices of the live source: the first live hit builds nothing on the audio thread
  // Experimental: live sources of the PCM voices (hi-hats, cymbals) instead of the cache; only with the environment variable DGG_PCM_LIVE=1 (default: off, the cache path plays). Built in the background (idempotent).
  {
    const char* live = dgg::TestHookEnv("DGG_PCM_LIVE"); const bool pcmLive = live && live[0] == '1';
    dgg::LiveBank909::Instance().BuildAsync(pcmLive ? +[]() -> std::unique_ptr<dgg::LiveSource909> { return std::unique_ptr<dgg::LiveSource909>(new dgg::PcmModelRunner909()); } : static_cast<dgg::LiveSynth909::Factory>(nullptr), static_cast<int>(std::lround(sampleRate)));
  }
  for (int i = 0; i < dgg::kNumInstruments; ++i)
  {
    dgg::Voice909 v;
    if (dgg::VoiceForInstrument909(dgg::kInstruments[i], v)) for (auto& voice : m909Pools[i].Voices()) { voice.SetVoice(v); voice.basePitch = dgg::BasePitchForInstrument909(dgg::kInstruments[i]); }
    m909Pools[i].SetSampleRate(sampleRate);
  }
  for (auto& p : m909RimPools) p.SetSampleRate(sampleRate);
  for (int k = 0; k < dgg::kNumCustomInstruments; ++k)
  {
    if (dgg::CustomInstrument(k).kind == dgg::CustomKind::Kit909)
      for (auto& voice : m909CustomPools[k].Voices()) { voice.SetVoice(static_cast<dgg::Voice909>(dgg::CustomInstrument(k).arg)); voice.basePitch = dgg::CustomBasePitch909(dgg::CustomInstrument(k)); }
    m909CustomPools[k].SetSampleRate(sampleRate);
  }
}

// Builds the live Rim Shot hosts (worker thread, about 1.4 s and 14 MB each) when the 909 engine is selected; a hit before they are ready is silent. Called on every change of the engine or the sample rate.
void DrumGroover::Prepare909Rim()
{
  if (mEngineMode.load(std::memory_order_relaxed) != static_cast<int>(EngineMode::Kit909)) return;
  for (auto& p : m909RimPools) for (auto& v : p.Voices()) v.Prepare();
}

// The accent of a 909 hit is the DAC code: step value (instrument accent of the note) plus Total Accent, or the velocity itself for MIDI input (SetTotalAccent909). A note velocity sets the level (VelocityGain909).
void DrumGroover::Trigger909(const dgg::InstrumentDef& inst, double velocity01, double gain)
{
  const int i = static_cast<int>(&inst - dgg::kInstruments);
  if (i < 0 || i >= dgg::kNumInstruments) return;
  dgg::Voice909 v;
  const bool is909 = dgg::VoiceForInstrument909(inst, v);
  m909Pools[i].SetNextGain(is909 ? gain * dgg::LevelNorm909(v) * dgg::VelocityGain909(v, velocity01, dgg::NextTotalAccent909()) : gain);
  const int hit = m909Pools[i].Trigger(velocity01);
  if (is909)   // the rows of one voice are one circuit
    dgg::HandOver909(m909Pools[i], hit, [&](auto&& f) { for (int j = 0; j < dgg::kNumInstruments; ++j) { dgg::Voice909 w; if (dgg::VoiceForInstrument909(dgg::kInstruments[j], w) && w == v) f(m909Pools[j]); } });
  if (is909 && v == dgg::Voice909::Hh)   // a closed hit chokes every open hi-hat (as in the 808 path)
    for (int j = 0; j < dgg::kNumInstruments; ++j)
    {
      dgg::Voice909 w;
      if (dgg::VoiceForInstrument909(dgg::kInstruments[j], w) && w == dgg::Voice909::Ho) m909Pools[j].ChokeAll();
    }
}

// Runs on the audio thread before ProcessBlock of the same block; msg.mOffset is the position inside that block.
void DrumGroover::ProcessMidiMsg(const IMidiMsg& msg)
{
  if (GetBypassed()) { mMidiQueue.Clear(); return; }   // ProcessBlock does not run: nothing may pile up
  const IMidiMsg::EStatusMsg status = msg.StatusMsg();
  if ((status == IMidiMsg::kNoteOn && msg.Velocity() > 0) || status == IMidiMsg::kPolyAftertouch
      || (status == IMidiMsg::kControlChange && msg.ControlChangeIdx() == IMidiMsg::kFootController))
    mMidiQueue.Add(msg);
}

void DrumGroover::HandleMidiEvent(const IMidiMsg& msg)
{
  if (msg.StatusMsg() == IMidiMsg::kNoteOn)
  {
    SetTotalAccent909(0, false, true);   // 909: MIDI input writes the velocity as the DAC code, without Total Accent (Nava)
    TriggerGmNote(msg.NoteNumber(), msg.Velocity() / 127.0, msg.Velocity() >= 100);   // live MIDI has no Accent lane: a loud note is accented (Yocto manual: velocity >= 100)
    return;
  }
  if (msg.StatusMsg() == IMidiMsg::kPolyAftertouch)   // e-drum cymbal grab: full pressure on the note of the cymbal
  {
    if (msg.PolyAfterTouch() >= 64) GrabCymbal(msg.NoteNumber());
    return;
  }
  // Hi-hat pedal, CC4: 0 open, 127 closed. Two thresholds, a pedal resting near one of them does not toggle.
  const int position = static_cast<int>(std::lround(msg.ControlChange(IMidiMsg::kFootController) * 127.0));
  if (!mPedalClosed && position >= 90)
  {
    mPedalClosed = true;
    mHiHatCircuit.ChokeOpen(mHiHatPools);
    for (int i = 0; i < dgg::kNumInstruments; ++i)
    {
      dgg::Voice909 v;
      if (dgg::VoiceForInstrument909(dgg::kInstruments[i], v) && v == dgg::Voice909::Ho) m909Pools[i].ChokeAll();
    }
  }
  else if (position < 64) mPedalClosed = false;
}

void DrumGroover::GrabCymbal(int note)
{
  for (int k = 0; k < dgg::kNumCustomInstruments; ++k) if (note == mCustomNote[k].load(std::memory_order_relaxed)) return;
  const dgg::InstrumentDef* inst = dgg::FindInstrumentByNote(note);
  if (!inst || (inst->kind != dgg::EngineKind::Cymbal && inst->kind != dgg::EngineKind::Ride)) return;
  auto same = [inst](const dgg::InstrumentDef& d) { return d.kind == inst->kind && (inst->kind == dgg::EngineKind::Ride || d.cymbalPos == inst->cymbalPos); };
  ForEachCymbalPool([&](const dgg::InstrumentDef& d, auto& pool) { if (same(d)) pool.ChokeAll(); });
  ForEachRidePool([&](const dgg::InstrumentDef& d, auto& pool) { if (same(d)) pool.ChokeAll(); });
  for (int i = 0; i < dgg::kNumInstruments; ++i)
    if (same(dgg::kInstruments[i])) for (auto& v : m909Pools[i].Voices()) v.Grab();
}

void DrumGroover::TriggerPreviewNote(const IMidiMsg& msg)
{
  if (msg.Channel() == kCustomPreviewMidiChannel)   // custom instrument, note = registry index
  {
    SetTotalAccent909(dgg::TotalAccSteps909(mAccentAmount.load(std::memory_order_relaxed)), mUiPreviewAccent.load(std::memory_order_relaxed), false, mUiPreviewStrong.load(std::memory_order_relaxed));
    if (msg.NoteNumber() >= 0 && msg.NoteNumber() < dgg::kNumCustomInstruments && mActive.load(std::memory_order_relaxed) && !mUserMuted.load(std::memory_order_relaxed))
      TriggerCustom(msg.NoteNumber(), msg.Velocity() / 127.0, mCustomPreviewGain[msg.NoteNumber()].load(std::memory_order_relaxed), mUiPreviewAccent.load(std::memory_order_relaxed));
    return;
  }
  const bool accent = msg.Channel() == kUiPreviewMidiChannel ? mUiPreviewAccent.load(std::memory_order_relaxed) : msg.Velocity() >= 100;   // Drum Engine auditioning: accent by the switch
  // Drum Engine auditioning: its Total Accent knob and switch. Note Editor auditioning: the value of the open block, not accented.
  if (msg.Channel() == kUiPreviewMidiChannel) SetTotalAccent909(dgg::TotalAccSteps909(mAccentAmount.load(std::memory_order_relaxed)), accent, false, mUiPreviewStrong.load(std::memory_order_relaxed));
  else SetTotalAccent909(mUiPreviewTotalAcc.load(std::memory_order_relaxed), false, false, mUiPreviewStrong.load(std::memory_order_relaxed));
  TriggerGmNote(msg.NoteNumber(), msg.Velocity() / 127.0, accent);
}

void DrumGroover::SetTotalAccent909(int steps, bool accented, bool dacDirect, bool strong)
{
  dgg::NextTotalAccent909() = { accented ? dgg::TotalAccentAdd909(steps) : 0, dacDirect, strong };
}

// The host reports its sample rate after construction (and again when it changes). The voices must follow it: the cache keys of
// the baker (GetSampleRate()) and of the playing voices (their own rate) contain it and have to agree.
void DrumGroover::OnReset()
{
#if IPLUG_DSP
  const double sr = GetSampleRate();
  for (auto& p : mKickPools) p.SetSampleRate(sr);
  for (auto& p : mSnareSdPools) p.SetSampleRate(sr);
  for (auto& p : mSnareRmPools) p.SetSampleRate(sr);
  for (auto& p : mHiHatPools) p.SetSampleRate(sr);
  mHiHatCircuit.Reset();
  for (auto& p : mCymbalPools) p.SetSampleRate(sr);
  for (auto& p : mRidePools) p.SetSampleRate(sr);
  for (auto& pool : mTomPools) pool.SetSampleRate(sr);
  Setup909Pools(sr);
  Prepare909Rim();
  { std::lock_guard<std::mutex> lk(mMixerMutex); SetTailSize(static_cast<int>(mMixerState.TailSeconds() * sr)); }
  for (auto& pool : mCustomPools) pool.SetSampleRate(sr);
  for (auto& pool : mCustomRmPools) pool.SetSampleRate(sr);
  for (auto& pool : mCustomHcPools) pool.SetSampleRate(sr);
  for (auto& pool : mCustomCbPools) pool.SetSampleRate(sr);
  for (auto& pool : mCustomPc2Pools) pool.SetSampleRate(sr);
  for (auto& buf : mChanBuf) buf.assign(std::max(GetBlockSize(), 1), 0.0);   // sized for the host's block size ahead of the audio thread
  mMonoR.assign(std::max(GetBlockSize(), 1), 0.0);
  mDueEvents.reserve(1024);
  { std::lock_guard<std::mutex> lk(mMixerMutex); mMixBlock = mMixerState; }
#endif
}

void DrumGroover::OnActivate(bool active)
{
  mActive.store(active, std::memory_order_relaxed);
  DGG_Log("OnActivate: active=" + std::string(active ? "true" : "false"));
}

bool DrumGroover::SerializeState(IByteChunk& chunk) const
{
  const bool paramsOk = SerializeParams(chunk);

  nlohmann::json state;
  state["formatVersion"] = 1;
  nlohmann::json padPos = nlohmann::json::object();
  size_t projectJsonSize = 0;
  {
    std::lock_guard<std::mutex> lock(mStateMutex);
    state["projectJson"] = mCachedProjectJson;
    projectJsonSize = mCachedProjectJson.size();
    state["playbackPattern"] = mPlaybackPatternJson;
    for (const auto& kv : mPadPositions) {
      padPos[kv.first] = { {"x", kv.second.x}, {"y", kv.second.y}, {"synced", kv.second.synced} };
    }
  }

  nlohmann::json engine;
  engine["engineMode"] = EngineModeName(mEngineMode.load(std::memory_order_relaxed));
  engine["muted"] = mUserMuted.load(std::memory_order_relaxed);
  engine["polyphony"] = {
    {"snare", mSnareSdPools[0].GetPolyphony()},
    {"tom",   mTomPools[0].GetPolyphony()},
    {"ride",  mRidePools[0].GetPolyphony()},
  };
  // Only the target size (1-20), NOT the baked audio itself -- that lives
  // in %APPDATA%\DrumGroover\Cache\..., see GetCacheDir().
  engine["cacheVariantCount"] = mCacheVariantCount.load(std::memory_order_relaxed);
  engine["accentAmount"] = mAccentAmount.load(std::memory_order_relaxed);
  engine["voiceParams"] = BuildVoiceParamsJson();
  engine["articulationGain"] = BuildArticulationGainsJson(false);
  engine["articulationGainLoFi"] = BuildArticulationGainsJson(true);
  engine["padPositions"] = padPos;
  state["drumEngine"] = engine;

  // Mixer (channels/master/buses incl. FX) — survives host project save/recall.
  state["mixer"] = BuildMixerStateJson();

  const std::string dump = state.dump();
  DGG_Log("SerializeState: writing " + std::to_string(dump.size()) + " bytes (projectJson=" + std::to_string(projectJsonSize) + " bytes)");
  chunk.PutStr(dump.c_str());
  return paramsOk;
}

int DrumGroover::UnserializeState(const IByteChunk& chunk, int startPos)
{
  startPos = UnserializeParams(chunk, startPos);

  WDL_String str;
  const int nextPos = chunk.GetStr(str, startPos);
  if (nextPos < 0)
  {
    DGG_Log("UnserializeState: no state blob found past IParams (old save or empty chunk) — leaving defaults");
    return startPos;
  }
  startPos = nextPos;

  nlohmann::json state;
  try { state = nlohmann::json::parse(str.Get()); }
  catch (const std::exception& e)
  {
    DGG_Log(std::string("UnserializeState: JSON parse failed, leaving defaults: ") + e.what());
    return startPos;
  }
  if (!state.is_object())
  {
    DGG_Log("UnserializeState: state blob was not a JSON object, leaving defaults");
    return startPos;
  }

  DGG_Log("UnserializeState: restoring " + std::to_string(str.GetLength()) + " bytes");
  struct Loading { bool& flag; Loading(bool& f) : flag(f) { flag = true; } ~Loading() { flag = false; } } loading(mLoadingState);

  if (state.contains("projectJson") && state["projectJson"].is_string())
  {
    std::string projectJson = state["projectJson"].get<std::string>();
    std::lock_guard<std::mutex> lock(mStateMutex);
    mCachedProjectJson = std::move(projectJson);
  }

  if (state.contains("drumEngine") && state["drumEngine"].is_object())
  {
    const nlohmann::json& engine = state["drumEngine"];

    if (engine.contains("voiceParams")) ApplyVoiceParamsJson(engine["voiceParams"]);
    if (engine.contains("articulationGain")) ApplyArticulationGainsJson(engine["articulationGain"], false);
    if (engine.contains("articulationGainLoFi")) ApplyArticulationGainsJson(engine["articulationGainLoFi"], true);
    if (engine.contains("padPositions") && engine["padPositions"].is_object()) {
      std::map<std::string, PadPos> restored;
      for (auto& [key, val] : engine["padPositions"].items()) {
        if (!val.is_object()) continue;
        PadPos pos;
        pos.x = val.value("x", 0.5);
        pos.y = val.value("y", 0.5);
        pos.synced = val.value("synced", true);
        restored[key] = pos;
      }
      std::lock_guard<std::mutex> lock(mStateMutex);
      mPadPositions = std::move(restored);
    }

    if (engine.contains("engineMode"))
    {
      const std::string engineStr = engine.value("engineMode", "internal");
      const int mode = EngineModeFromName(engineStr);
      mEngineMode.store(mode, std::memory_order_relaxed);
      Prepare909Rim();
    }
    if (engine.contains("muted")) HandleSetMuted({ {"muted", engine.value("muted", false)} });

    if (engine.contains("polyphony") && engine["polyphony"].is_object())
    {
      const nlohmann::json& poly = engine["polyphony"];
      if (poly.contains("snare")) HandleSetPolyphony({ {"family", "snare"}, {"value", poly.value("snare", mSnareSdPools[0].GetPolyphony())} });
      if (poly.contains("tom"))   HandleSetPolyphony({ {"family", "tom"},   {"value", poly.value("tom", mTomPools[0].GetPolyphony())} });
      if (poly.contains("ride"))  HandleSetPolyphony({ {"family", "ride"},  {"value", poly.value("ride", mRidePools[0].GetPolyphony())} });
    }
    if (engine.contains("accentAmount"))
      HandleSetAccentAmount({ {"value", engine.value("accentAmount", 0.0)} });
    if (engine.contains("cacheVariantCount"))
      HandleSetCacheVariantCount({ {"value", engine.value("cacheVariantCount", 7)} });
  }

  // The host plays the saved pattern right away; the editor sends it again when it opens. No bake here: the sample rate may not be set yet.
  if (state.contains("playbackPattern") && state["playbackPattern"].is_string())
  {
    try { HandleSyncPlaybackPattern(nlohmann::json::parse(state["playbackPattern"].get<std::string>()), false); }
    catch (const std::exception& e) { DGG_Log(std::string("UnserializeState: no playback pattern: ") + e.what()); }
  }

  // Mixer state (newer saves carry it; old saves keep the defaults).
  if (state.contains("mixer") && state["mixer"].is_object())
    HandleMixerState(state["mixer"]);

  SyncParamsFromState(false);
  mProjectJsonSeen = false;
  mPendingStateRefresh.store(true, std::memory_order_relaxed);

  return startPos;
}

void DrumGroover::SetExportRender909(bool live)
{
  const auto render = live ? &dgg::RenderHitLive909 : nullptr;
  for (auto& pool : m909Pools) for (auto& v : pool.Voices()) v.exportRender = render;
  for (auto& pool : m909CustomPools) for (auto& v : pool.Voices()) v.exportRender = render;
}

void DrumGroover::WaitForCacheBeforeOfflineRender()
{
  const bool offline = GetRenderingOffline();
  const bool live808 = offline && gRender808Live.load(std::memory_order_relaxed);
  const bool live909 = offline && gRender909Live.load(std::memory_order_relaxed);

  if (live808 != mOfflineLiveActive.load())
  {
    SetVoiceCacheUse(!live808);
    mOfflineLiveActive.store(live808);
  }
  if (live909 != mOffline909Live)
  {
    SetExportRender909(live909);
    mOffline909Live = live909;
  }

  if (!offline)
  {
    mOfflineCachePrepared = false;
    return;
  }
  // Both engines live: nothing comes from the cache, no waiting for the bake.
  if (live808 && live909) return;

#if IPLUG_EDITOR
  if (!live808 && !mOfflineCachePrepared)
  {
    mOfflineCachePrepared = true;
    for (int i = 0; i < dgg::CountInstruments("ride"); i++)  EnqueueRideVariantBake(i);
    for (int i = 0; i < dgg::CountInstruments("hihat"); i++)  EnqueueHiHatVariantBake(i);
    for (int i = 0; i < dgg::CountInstruments("cymbal"); i++) EnqueueCrashVariantBake(i);
  }
#endif

  auto& baker = dgg::VariantPoolBaker808::Instance();
  if (baker.IsIdle()) return;

  // Upper bound so a stuck bake job can't hang the host forever.
  constexpr double kMaxWaitSec = 600.0;
  const auto t0 = std::chrono::steady_clock::now();
  double waited = 0.0;
  while (!baker.IsIdle() && waited < kMaxWaitSec)
  {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  }
  DGG_Log("OfflineRender: waited " + std::to_string(waited) + "s for the cache" + (baker.IsIdle() ? "" : " (gave up)"));
}

void DrumGroover::ProcessBlock(sample** inputs, sample** outputs, int nFrames)
{
  // Every output channel is cleared (an unconnected one points to a scratch buffer of the framework).
  for (int c = 0; c < MaxNChannels(ERoute::kOutput); c++) std::fill(outputs[c], outputs[c] + nFrames, 0.0);

  ApplyHostParamsToAudio();

  if (!mActive.load(std::memory_order_relaxed) || mUserMuted.load(std::memory_order_relaxed))
  {
    mMidiQueue.Clear();
    for (IMidiMsg dropped; mPreviewQueue.Pop(dropped);) {}
    return;
  }

  WaitForCacheBeforeOfflineRender();

  const uint64_t streamBlockStart = mStreamBlockStart; mStreamBlockStart += static_cast<uint64_t>(nFrames);   // clock of the shared noise stream
  std::vector<dgg::DueEvent>& mergedDueEvents = mDueEvents;
  mergedDueEvents.clear();
  mScheduler.Advance(
    GetPPQPos(), GetTempo(), GetTransportIsRunning(),
    nFrames, GetSampleRate(),
    mLoopStartBeat.load(std::memory_order_relaxed),
    mLoopEndBeat.load(std::memory_order_relaxed),
    mergedDueEvents, mDuePattern[0]);
  mPreviewScheduler.Advance(GetTempo(), nFrames, GetSampleRate(), mergedDueEvents, mDuePattern[1]);
  std::sort(mergedDueEvents.begin(), mergedDueEvents.end(),
    [](const dgg::DueEvent& a, const dgg::DueEvent& b) { return a.sampleOffset < b.sampleOffset; });

  // --- Mixer channel buffers: one mono buffer per instrument channel (see dsp/Mixer.h). The Drum Engine focus
  // meter reads its family peaks from these (family = union of channels, below).
  auto& chanBuf = mChanBuf;
  for (auto& buf : chanBuf)
  {
    if (static_cast<int>(buf.size()) < nFrames) buf.resize(nFrames);   // only when a larger block than ever before arrives
    std::fill(buf.begin(), buf.begin() + nFrames, 0.0);
  }
  const double* chanIn[dgg::kMixerNumChannels];
  for (int i = 0; i < dgg::kMixerNumChannels; ++i) chanIn[i] = chanBuf[i].data();

  // Mixer state snapshot for this block (UI thread may be updating it).
  {
    std::unique_lock<std::mutex> lk(mMixerMutex, std::try_to_lock);   // never wait for the UI thread: the last block's state plays on
    if (lk.owns_lock()) mMixBlock = mMixerState;
  }
  const dgg::MixerState& mix = mMixBlock;
  SetTailSize(static_cast<int>(mix.TailSeconds() * GetSampleRate()));   // the host renders this long past the last note

  {
    int pos = 0;
    size_t evIdx = 0;
    for (IMidiMsg preview; mPreviewQueue.Pop(preview);)
    {
      dgg::NoiseStream909::SetTriggerSample(streamBlockStart);
      TriggerPreviewNote(preview);
    }
    while (pos < nFrames)
    {
      while (!mMidiQueue.Empty() && mMidiQueue.Peek().mOffset <= pos)
      {
        dgg::NoiseStream909::SetTriggerSample(streamBlockStart + static_cast<uint64_t>(pos));   // trigger position in the shared 909 noise stream
        HandleMidiEvent(mMidiQueue.Peek());
        mMidiQueue.Remove();
      }

      while (evIdx < mergedDueEvents.size() && mergedDueEvents[evIdx].sampleOffset == pos)
      {
        const dgg::DueEvent& ev = mergedDueEvents[evIdx];
        dgg::NoiseStream909::SetTriggerSample(streamBlockStart + static_cast<uint64_t>(pos));
        SetTotalAccent909(ev.totalAcc, ev.accent, false, ev.strong);
        auto trackIt = std::find_if(mTracks.begin(), mTracks.end(),
          [&](const dgg::Track& t) { return t.id == *ev.trackId; });
        if (trackIt != mTracks.end())
          TriggerGmNote(trackIt->gm, ev.vel / 127.0, ev.accent);
        else
        {
          const int ck = CustomInstrumentForTrack(*ev.trackId);
          if (ck >= 0)
          {
            const int cn = mCustomNote[ck].load(std::memory_order_relaxed);
            const double g = (cn >= 0 && cn < 128) ? mArticulationGain[cn].load(std::memory_order_relaxed) : 1.0;
            if (mActive.load(std::memory_order_relaxed) && !mUserMuted.load(std::memory_order_relaxed)) TriggerCustom(ck, ev.vel / 127.0, g, ev.accent);
          }
        }
        evIdx++;
      }

      int nextOffset = nFrames;
      if (evIdx < mergedDueEvents.size()) nextOffset = std::min(nextOffset, mergedDueEvents[evIdx].sampleOffset);
      if (!mMidiQueue.Empty()) nextOffset = std::min(nextOffset, mMidiQueue.Peek().mOffset);

      const int segLen = nextOffset - pos;
      if (segLen > 0)
      {
        // Internal engine: pools are per-instrument -> their mixer channel.
        ForEachKickPool([&](const dgg::InstrumentDef& d, auto& pool) {
          pool.Process(chanBuf[static_cast<int>(d.channel)].data() + pos, segLen);
        });

        ForEachSnarePool([&](const dgg::InstrumentDef& d, auto& pool) {
          pool.Process(chanBuf[static_cast<int>(d.channel)].data() + pos, segLen);
        });

        ForEachHiHatPool([&](const dgg::InstrumentDef& d, auto& pool) {
          pool.Process(chanBuf[static_cast<int>(d.channel)].data() + pos, segLen);
        });

        {
          ForEachTomPool([&](const dgg::InstrumentDef& d, auto& pool) {
            pool.Process(chanBuf[static_cast<int>(d.channel)].data() + pos, segLen);
          });
          for (auto& pool : mCustomPools) pool.Process(chanBuf[static_cast<int>(dgg::MixerChannel::Custom)].data() + pos, segLen);
          for (auto& pool : mCustomRmPools) pool.Process(chanBuf[static_cast<int>(dgg::MixerChannel::Custom)].data() + pos, segLen);
          for (auto& pool : mCustomHcPools) pool.Process(chanBuf[static_cast<int>(dgg::MixerChannel::Custom)].data() + pos, segLen);
          for (auto& pool : mCustomCbPools) pool.Process(chanBuf[static_cast<int>(dgg::MixerChannel::Custom)].data() + pos, segLen);
          for (auto& pool : mCustomPc2Pools) pool.Process(chanBuf[static_cast<int>(dgg::MixerChannel::Custom)].data() + pos, segLen);
        }

        for (int i = 0; i < dgg::kNumInstruments; ++i)   // TR-909 voices play into the mixer channel of their row
          m909Pools[i].Process(chanBuf[static_cast<int>(dgg::kInstruments[i].channel)].data() + pos, segLen);
        for (int i = 0; i < dgg::kNumInstruments; ++i)   // the live 909 Rim Shot of a row renders on every block once its host is built (its clock is the output clock)
          if (dgg::RimLiveForInstrument909(dgg::kInstruments[i])) m909RimPools[dgg::kInstruments[i].poolSlot].Process(chanBuf[static_cast<int>(dgg::kInstruments[i].channel)].data() + pos, segLen);
        for (int k = 0; k < dgg::kNumCustomInstruments; ++k)   // the 909 custom instruments play into their channel in every engine mode
          m909CustomPools[k].Process(chanBuf[static_cast<int>(dgg::CustomInstrument(k).channel)].data() + pos, segLen);

        ForEachCymbalPool([&](const dgg::InstrumentDef& d, auto& pool) {
          pool.Process(chanBuf[static_cast<int>(d.channel)].data() + pos, segLen);
        });

        for (auto& p : mRidePools) p.Process(chanBuf[static_cast<int>(dgg::MixerChannel::Ride)].data() + pos, segLen);

        // LoFi engine: pools are family-granular, so route per voice via the
        // target channel set at trigger time (see TriggerGmNote).
        for (int f = 0; f < 6; ++f)
        {
          auto& pool = mLoFiPools[f];
          const int poly = pool.GetPolyphony();
          for (int i = 0; i < poly; ++i)
          {
            auto& v = pool.Voices()[i];
            if (!v.IsActive()) continue;
            v.Process(chanBuf[v.TargetChannel()].data() + pos, segLen);
          }
        }
        mHiHatCircuit.Advance(segLen / GetSampleRate());
      }

      pos = nextOffset;
    }
  }
  mMidiQueue.Flush(nFrames);
  dgg::LiveSynth909::Instance().Advance(mStreamBlockStart);   // live 909 hits that nobody plays any more run on with the block (the end of this block)
  dgg::LiveBank909::Instance().Advance(mStreamBlockStart);

  // Focus meter (Drum Engine tab): family peaks from the channel buffers.
  // The 'custom' family is the Custom mixer channel (custom instruments).
  static const int kFocusChannels[7][8] = {
    { static_cast<int>(dgg::MixerChannel::Kick), -1, -1, -1, -1, -1, -1, -1 },
    { static_cast<int>(dgg::MixerChannel::Snare), -1, -1, -1, -1, -1, -1, -1 },
    { static_cast<int>(dgg::MixerChannel::HiHat), -1, -1, -1, -1, -1, -1, -1 },
    { static_cast<int>(dgg::MixerChannel::RackTom1), static_cast<int>(dgg::MixerChannel::RackTom2),
      static_cast<int>(dgg::MixerChannel::RackTom3), static_cast<int>(dgg::MixerChannel::FloorTom1),
      static_cast<int>(dgg::MixerChannel::FloorTom2), -1, -1, -1 },
    { static_cast<int>(dgg::MixerChannel::Cymbal1), static_cast<int>(dgg::MixerChannel::Cymbal2),
      static_cast<int>(dgg::MixerChannel::Cymbal3), static_cast<int>(dgg::MixerChannel::Cymbal4),
      static_cast<int>(dgg::MixerChannel::Cymbal5), -1, -1, -1 },
    { static_cast<int>(dgg::MixerChannel::Ride), -1, -1, -1, -1, -1, -1, -1 },
    { static_cast<int>(dgg::MixerChannel::Custom), -1, -1, -1, -1, -1, -1, -1 },
  };
  for (int f = 0; f < 7; ++f)
  {
    double peak = 0.0;
    for (int ci = 0; kFocusChannels[f][ci] >= 0; ++ci)
      for (int s = 0; s < nFrames; ++s)
        peak = std::max(peak, std::fabs(chanBuf[kFocusChannels[f][ci]][s]));

    double prev = mFocusPeak[f].load(std::memory_order_relaxed);
    while (peak > prev && !mFocusPeak[f].compare_exchange_weak(prev, peak, std::memory_order_relaxed)) {}
  }

  // --- Mixer: channel chains -> fader/pan/mute-solo -> sends -> buses ->
  // master chain/fader -> output. Stereo; mono hosts get an equal-power
  // downmix.
  dgg::MixerProcessor::Peaks mpk;
  double* direct[2 * dgg::kMixerNumChannels] = {};   // the direct outputs the host has switched on
  for (int c = 2; c < std::min(MaxNChannels(ERoute::kOutput), 2 + 2 * dgg::kMixerNumChannels); ++c)
    if (IsChannelConnected(ERoute::kOutput, c)) direct[c - 2] = outputs[c];
  if (IsChannelConnected(ERoute::kOutput, 1))
  {
    mMixerProc.Process(chanIn, outputs[0], outputs[1], nFrames, GetSampleRate(), mix, &mpk, direct);
  }
  else
  {
    if (static_cast<int>(mMonoR.size()) < nFrames) mMonoR.resize(nFrames);   // only when a larger block than ever before arrives
    double* tmpR = mMonoR.data();
    std::fill(tmpR, tmpR + nFrames, 0.0);
    mMixerProc.Process(chanIn, outputs[0], tmpR, nFrames, GetSampleRate(), mix, &mpk, direct);
    for (int s = 0; s < nFrames; ++s)
      outputs[0][s] = (outputs[0][s] + tmpR[s]) * 0.7071067811865476;
  }

  // Decaying tails end in values the host's float buffers can only hold as subnormals: write silence instead.
  // 1e-30 is 600 dB below full scale.
  for (int c = 0; c < MaxNChannels(ERoute::kOutput); c++)
    for (int s = 0; s < nFrames; ++s)
      if (std::fabs(outputs[c][s]) < 1e-30) outputs[c][s] = 0.0;

  // Mixer meter peaks -> atomics, read by OnIdle() in 'mixerLevels'.
  auto casPeak = [](std::atomic<double>& dst, double v)
  {
    double prev = dst.load(std::memory_order_relaxed);
    while (v > prev && !dst.compare_exchange_weak(prev, v, std::memory_order_relaxed)) {}
  };
  for (int i = 0; i < dgg::kMixerNumChannels; ++i)
  {
    casPeak(mMixerPeakL[i], mpk.ch[i][0]);
    casPeak(mMixerPeakR[i], mpk.ch[i][1]);
  }
  casPeak(mMixerMasterPeakL, mpk.master[0]);
  casPeak(mMixerMasterPeakR, mpk.master[1]);
  casPeak(mMixerRevPeakL, mpk.reverb[0]);
  casPeak(mMixerRevPeakR, mpk.reverb[1]);
  casPeak(mMixerDelPeakL, mpk.delay[0]);
  casPeak(mMixerDelPeakR, mpk.delay[1]);
  // Pre-limiter input peaks (per channel + master) for the limiter engage meter.
  for (int i = 0; i < dgg::kMixerNumChannels; ++i)
  {
    casPeak(mMixerLimInL[i], mpk.limIn[i][0]);
    casPeak(mMixerLimInR[i], mpk.limIn[i][1]);
  }
  casPeak(mMixerMasterLimInL, mpk.masterLimIn[0]);
  casPeak(mMixerMasterLimInR, mpk.masterLimIn[1]);
  for (int i = 0; i < dgg::kMixerNumChannels; ++i)
  {
    casPeak(mMixerLimOutL[i], mpk.limOut[i][0]);
    casPeak(mMixerLimOutR[i], mpk.limOut[i][1]);
  }
  casPeak(mMixerMasterLimOutL, mpk.masterLimOut[0]);
  casPeak(mMixerMasterLimOutR, mpk.masterLimOut[1]);
  for (int i = 0; i < dgg::kMixerNumChannels; ++i)
  {
    casPeak(mMixerLimGrL[i], mpk.limGr[i][0]);
    casPeak(mMixerLimGrR[i], mpk.limGr[i][1]);
  }
  casPeak(mMixerMasterLimGrL, mpk.masterLimGr[0]);
  casPeak(mMixerMasterLimGrR, mpk.masterLimGr[1]);
  casPeak(mMixerKitInL, mpk.kitIn[0]);
  casPeak(mMixerKitInR, mpk.kitIn[1]);
}
#endif
