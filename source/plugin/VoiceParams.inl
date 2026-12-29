// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
//
// JSON <-> engine conversions, voice parameters and the pot-edit state of the 909 voices.
// Part of DrumGroover.cpp: included there once, at this place in the translation unit; not compiled on its own.

namespace {
// Complete track roster for the drum kit: every kit instance of the instrument table (custom instruments get their tracks from the UI).
std::vector<dgg::Track> DemoTracks() {
  std::vector<dgg::Track> tracks;
  for (const dgg::InstrumentDef& d : dgg::kInstruments)
    if (d.gmNote >= 0) tracks.push_back({d.id, d.id, d.gmNote, d.trackName});
  return tracks;
}

// JSON conversion helpers.
dgg::Grid GridFromJson(const nlohmann::json& j)
{
  dgg::Grid g;
  g.numerator   = j.value("numerator", 4);
  g.denominator = j.value("denominator", 4);
  g.snap        = j.value("snap", 0.25);
  return g;
}

dgg::ExportParams ExportParamsFromJson(const nlohmann::json& j, double hostBpm)
{
  dgg::ExportParams p;
  p.bpm     = hostBpm > 0.0 ? hostBpm : 120.0;   // the file carries the tempo of the DAW
  p.kitName = j.value("kitName", "DGG-Generated");
  p.genre   = j.value("genre", "Custom");
  return p;
}

dgg::Feel FeelFromJsonString(const std::string& s)
{
  if (s == "swing")    return dgg::Feel::Swing;
  if (s == "halftime") return dgg::Feel::Halftime;
  return dgg::Feel::Straight;
}

std::string FeelToJsonString(dgg::Feel feel)
{
  switch (feel)
  {
    case dgg::Feel::Swing:    return "swing";
    case dgg::Feel::Halftime: return "halftime";
    default:                  return "straight";
  }
}

dgg::Block BlockFromJson(const nlohmann::json& j)
{
  dgg::Block b;
  b.id        = j.value("id", "");
  b.name      = j.value("name", "");
  b.length    = j.value("length", 1.0);
  b.numerator = j.value("numerator", 4);
  b.feel      = FeelFromJsonString(j.value("feel", "straight"));

  if (j.contains("data") && j["data"].is_object())
  {
    for (auto& [trackId, notes] : j["data"].items())
    {
      std::vector<dgg::Note> trackNotes;
      for (auto& n : notes)
        trackNotes.push_back({ n.value("beat", 0.0), n.value("vel", 100), n.value("turnaround", false), n.value("acc", false) });
      b.data[trackId] = std::move(trackNotes);
    }
  }

  if (j.contains("seeds") && j["seeds"].is_object())
  {
    for (auto& [groupId, val] : j["seeds"].items())
      b.seeds[groupId] = val.get<uint32_t>();
  }

  if (j.contains("patternModes") && j["patternModes"].is_object())
  {
    for (auto& [groupId, val] : j["patternModes"].items())
      if (val.is_string()) b.patternModes[groupId] = dgg::patternModeFromString(val.get<std::string>());
  }

  if (j.contains("patternFormulas") && j["patternFormulas"].is_object())
  {
    for (auto& [groupId, val] : j["patternFormulas"].items())
      if (val.is_string()) b.patternFormulas[groupId] = val.get<std::string>();
  }

  if (j.contains("enabledArticulations") && j["enabledArticulations"].is_object())
  {
    for (auto& [subGroup, ids] : j["enabledArticulations"].items())
    {
      std::vector<std::string> idVec;
      for (auto& id : ids) idVec.push_back(id.get<std::string>());
      b.enabledArticulations[subGroup] = std::move(idVec);
    }
  }

  if (j.contains("tripletLayers") && j["tripletLayers"].is_object())
  {
    for (auto& [groupId, ranges] : j["tripletLayers"].items())
    {
      std::vector<dgg::BeatRange> rangeVec;
      for (auto& r : ranges)
        rangeVec.push_back({ r.value("from", 0.0), r.value("to", 0.0) });
      b.tripletLayers[groupId] = std::move(rangeVec);
    }
  }

  if (j.contains("phraseLength") && j["phraseLength"].is_object())
  {
    for (auto& [groupId, val] : j["phraseLength"].items())
      b.phraseLength[groupId] = val.get<int>();
  }

  b.turnaroundInterval = j.value("turnaroundInterval", b.turnaroundInterval);
  b.velocityBuild      = j.value("velocityBuild", b.velocityBuild);

  if (j.contains("turnaroundInstruments") && j["turnaroundInstruments"].is_array())
  {
    std::vector<std::string> instruments;
    for (auto& v : j["turnaroundInstruments"])
      instruments.push_back(v.get<std::string>());
    b.turnaroundInstruments = std::move(instruments);
  }

  b.turnaroundDensity           = j.value("turnaroundDensity", b.turnaroundDensity);
  b.turnaroundSubdivision       = j.value("turnaroundSubdivision", b.turnaroundSubdivision);
  b.turnaroundLengthBeats       = j.value("turnaroundLengthBeats", b.turnaroundLengthBeats);
  b.turnaroundVaryPerOccurrence = j.value("turnaroundVaryPerOccurrence", b.turnaroundVaryPerOccurrence);
  b.turnaroundFillVel           = j.value("turnaroundFillVel", b.turnaroundFillVel);
  b.turnaroundCrash             = j.value("turnaroundCrash", true);
  b.turnaroundHiHat             = j.value("turnaroundHiHat", true);

  b.turnaroundKickDensity     = j.value("turnaroundKickDensity", b.turnaroundKickDensity);
  b.turnaroundKickSubdivision = j.value("turnaroundKickSubdivision", b.turnaroundKickSubdivision);
  b.turnaroundKickSeed        = j.value("turnaroundKickSeed", b.turnaroundKickSeed);

  if (j.contains("turnaroundSeed") && !j["turnaroundSeed"].is_null())
  {
    b.turnaroundSeedSet = true;
    b.turnaroundSeed    = j["turnaroundSeed"].get<uint32_t>();
  }

  b.breakParentId = j.value("breakParentId", b.breakParentId);
  b.breakBeats    = j.value("breakBeats", b.breakBeats);

  if (j.contains("breakInstruments") && j["breakInstruments"].is_array())
  {
    std::vector<std::string> instruments;
    for (auto& v : j["breakInstruments"])
      instruments.push_back(v.get<std::string>());
    b.breakInstruments = std::move(instruments);
  }

  b.breakDensity          = j.value("breakDensity", b.breakDensity);
  b.breakFillVel          = j.value("breakFillVel", b.breakFillVel);
  b.breakSubdivision      = j.value("breakSubdivision", b.breakSubdivision);
  b.breakKickDensity      = j.value("breakKickDensity", b.breakKickDensity);
  b.breakKickSubdivision  = j.value("breakKickSubdivision", b.breakKickSubdivision);
  b.breakKickSeed         = j.value("breakKickSeed", b.breakKickSeed);

  if (j.contains("breakSeed") && !j["breakSeed"].is_null())
  {
    b.breakSeedSet = true;
    b.breakSeed    = j["breakSeed"].get<uint32_t>();
  }

  b.isFillBlock = j.value("isFillBlock", b.isFillBlock);
  b.fillBeats   = j.value("fillBeats", b.fillBeats);
  b.fillAnchor  = j.value("fillAnchor", b.fillAnchor);

  if (j.contains("fillInstruments") && j["fillInstruments"].is_array())
  {
    std::vector<std::string> instruments;
    for (auto& v : j["fillInstruments"])
      instruments.push_back(v.get<std::string>());
    b.fillInstruments = std::move(instruments);
  }

  b.fillDensity         = j.value("fillDensity", b.fillDensity);
  b.fillVel             = j.value("fillVel", b.fillVel);
  b.fillSubdivision     = j.value("fillSubdivision", b.fillSubdivision);
  b.fillKickDensity     = j.value("fillKickDensity", b.fillKickDensity);
  b.fillKickSubdivision = j.value("fillKickSubdivision", b.fillKickSubdivision);
  b.fillKickSeed        = j.value("fillKickSeed", b.fillKickSeed);

  if (j.contains("fillSeed") && !j["fillSeed"].is_null())
  {
    b.fillSeedSet = true;
    b.fillSeed    = j["fillSeed"].get<uint32_t>();
  }

  return b;
}

dgg::FullPattern FullPatternFromJson(const nlohmann::json& j)
{
  dgg::FullPattern fp;
  fp.totalBeats = j.value("totalBeats", 0.0);
  if (j.contains("events"))
  {
    for (auto& e : j["events"])
      fp.events.push_back({ e.value("trackId", ""), e.value("beatAbs", 0.0), e.value("vel", 100), e.value("accent", false),
        std::clamp(e.value("ta", 0), 0, dgg::kTotalAccSteps909), e.value("st", false) });
  }
  return fp;
}

nlohmann::json NoteVectorToJson(const std::vector<dgg::Note>& notes)
{
  nlohmann::json arr = nlohmann::json::array();
  for (const auto& n : notes)
  {
    arr.push_back({ {"beat", n.beat}, {"vel", n.vel}, {"turnaround", n.turnaround} });
    if (n.acc) arr.back()["acc"] = true;
  }
  return arr;
}

nlohmann::json TracksToJson(const dgg::Block& block, const std::vector<std::string>& trackIds)
{
  nlohmann::json out = nlohmann::json::object();
  for (const auto& id : trackIds)
  {
    auto it = block.data.find(id);
    out[id] = it != block.data.end() ? NoteVectorToJson(it->second) : nlohmann::json::array();
  }
  return out;
}

nlohmann::json BlockDataToJson(const dgg::Block& block)
{
  nlohmann::json out = nlohmann::json::object();
  for (const auto& [trackId, notes] : block.data)
    out[trackId] = NoteVectorToJson(notes);
  return out;
}

// Family index for the 6 sound engine groups.
int FocusFamilyIndex(const std::string& family)
{
  if (family == "kick")   return 0;
  if (family == "snare")  return 1;
  if (family == "hihat")  return 2;
  if (family == "tom")    return 3;
  if (family == "cymbal") return 4;
  if (family == "ride")   return 5;
  return -1;
}

// GM note to family index for Lo‑Fi routing.
int NoteToFamilyIndex(int note)
{
  if (const dgg::InstrumentDef* d = dgg::FindInstrumentByNote(note)) return FocusFamilyIndex(d->family);
  return -1;
}

// GM note to Lo‑Fi role.
dgg::LoFiRole NoteToLoFiRole(int note)
{
  switch (note)
  {
    case 36:  return dgg::LoFiRole::Kick;
    case 34:  return dgg::LoFiRole::KickOpen;
    case 38:  return dgg::LoFiRole::Snare;
    case 37:  return dgg::LoFiRole::Rim;
    case 22:  return dgg::LoFiRole::HatClosed;
    case 64:  return dgg::LoFiRole::HatOpen;
    case 41:  return dgg::LoFiRole::TomLow;       // Floor Tom 2 Center
    case 43:  return dgg::LoFiRole::TomLowMid;    // Floor Tom 1 Center
    case 45:  return dgg::LoFiRole::TomMid;       // Rack Tom 3 Center
    case 47:  return dgg::LoFiRole::TomHighMid;   // Rack Tom 2 Center
    case 48:  return dgg::LoFiRole::TomHi;        // Rack Tom 1 Center

    // Rimshots (click + body ring) and rim-only (dry click), one per tom position.
    case 82:  return dgg::LoFiRole::TomRimshotHi;        // Rack1 Rimshot
    case 81:  return dgg::LoFiRole::TomRimOnlyHi;        // Rack1 Rim Only
    case 80:  return dgg::LoFiRole::TomRimshotHighMid;   // Rack2 Rimshot
    case 79:  return dgg::LoFiRole::TomRimOnlyHighMid;   // Rack2 Rim Only
    case 78:  return dgg::LoFiRole::TomRimshotMid;       // Rack3 Rimshot
    case 77:  return dgg::LoFiRole::TomRimOnlyMid;       // Rack3 Rim Only
    case 75:  return dgg::LoFiRole::TomRimshotLowMid;    // Floor1 Rimshot
    case 74:  return dgg::LoFiRole::TomRimOnlyLowMid;    // Floor1 Rim Only
    case 73:  return dgg::LoFiRole::TomRimshotLow;       // Floor2 Rimshot
    case 72:  return dgg::LoFiRole::TomRimOnlyLow;       // Floor2 Rim Only

    case 49:  return dgg::LoFiRole::Crash1;
    case 57:  return dgg::LoFiRole::Crash2;
    case 51:  return dgg::LoFiRole::Ride;
    case 53:  return dgg::LoFiRole::RideBell;
    default:  return dgg::LoFiRole::Generic;
  }
}

// GM note -> mixer channel index (dgg::MixerChannel). Mirrors the voice pool
// routing in TriggerGmNote() one-to-one; single source of truth for the
// channel layout. Unmapped notes (custom tracks) land on the Custom channel.
int NoteToChannel(int note)
{
  if (const dgg::InstrumentDef* d = dgg::FindInstrumentByNote(note)) return static_cast<int>(d->channel);
  return static_cast<int>(dgg::MixerChannel::Custom);
}

// True from the moment the factory-default sets are (re)created (no default.index yet) until all baking is done.
std::atomic<bool> gFirstRunBake{false};
// > 0 while EnqueueFactoryDefaultBakes() is still queuing sets: until its first job exists the baker looks idle, and OnIdle would end the first-start state (and with it
// the dialog) right after Resume.
std::atomic<int> gDefaultEnqueueRunning{0};

// Voice parameter setters.
void SetKickVoiceParam(dgg::KickVoice808& v, const std::string& p, double val)
{
  if (p == "decayKnob01")      v.decayKnob01 = val;
  else if (p == "toneKnob")    v.toneKnob = val;
  else if (p == "levelKnob")   v.levelKnob = val;
  else if (p == "pitchRatio")  v.pitchRatio = val;  // digital BD transpose, shared convention with Ride/HiHat/Cymbal
}

nlohmann::json KickVoiceParamsToJson(const dgg::KickVoice808& v)
{
  return { {"decayKnob01", v.decayKnob01}, {"toneKnob", v.toneKnob}, {"levelKnob", v.levelKnob}, {"pitchRatio", v.pitchRatio} };
}

void SetSnareVoiceParam(dgg::SnareVoice808& v, const std::string& p, double val)
{
  if (p == "toneKnob")         v.toneKnob = val;
  else if (p == "snappyKnob")  v.snappyKnob = val;
  else if (p == "levelKnob")   v.levelKnob = val;
  else if (p == "pitchRatio")  v.pitchRatio = val;  // digital SD transpose, shared convention with Kick/Ride/HiHat/Cymbal
}

nlohmann::json SnareVoiceParamsToJson(const dgg::SnareVoice808& v)
{
  return { {"toneKnob", v.toneKnob}, {"snappyKnob", v.snappyKnob}, {"levelKnob", v.levelKnob}, {"pitchRatio", v.pitchRatio} };
}

// HiHat parameters: the circuit model determines the tone itself (the real hardware has no tone controls for
// OH/CH), so only the front panel's three pots (VR7/VR8 LEVEL, VR3 OH DECAY) plus the digital Pitch that Ride and
// Cymbal also have are exposed below.
void SetHiHatVoiceParam(dgg::HiHat808Voice& v, const std::string& p, double val)
{
  if (p == "level")               v.levelKnob01 = val;   // VR7/VR8 LEVEL
  else if (p == "decayKnob01")    v.decayKnob01 = val;    // VR3 OH DECAY, inert for Closed (real hardware has none there either)
  else if (p == "pitchRatio")     v.pitchRatio = val;     // digital metal-bank transpose, shared convention with Ride/Cymbal
  else if (p == "pedalFreqHz")    v.pedalFreqHz = val;
  else if (p == "pedalQ")         v.pedalQ = val;
  else if (p == "pedalDecaySec")  v.pedalDecaySec = val;
  else if (p == "pedalLevel")     v.pedalLevel = val;
}

nlohmann::json HiHatVoiceParamsToJson(const dgg::HiHat808Voice& v)
{
  return {
    {"level", v.levelKnob01}, {"decayKnob01", v.decayKnob01}, {"pitchRatio", v.pitchRatio},
    {"pedalFreqHz", v.pedalFreqHz}, {"pedalQ", v.pedalQ},
    {"pedalDecaySec", v.pedalDecaySec}, {"pedalLevel", v.pedalLevel},
  };
}

void SetTomVoiceParam(dgg::TomVoice808& v, const std::string& p, double val)
{
  if (p == "tuningKnob")          v.tuningKnob = val;
  else if (p == "levelKnob")      v.levelKnob = val;
  else if (p == "pitchRatio")     v.pitchRatio = val;
}

nlohmann::json RmVoiceParamsToJson(const dgg::RmVoice808& v)
{
  return { {"levelKnob", v.levelKnob}, {"pitchRatio", v.pitchRatio} };
}
void SetRmVoiceParam(dgg::RmVoice808& v, const std::string& p, double val)
{
  if (p == "levelKnob")           v.levelKnob = val;
  else if (p == "pitchRatio")     v.pitchRatio = val;
}
nlohmann::json HcVoiceParamsToJson(const dgg::HcVoice808& v)
{
  return { {"levelKnob", v.levelKnob}, {"pitchRatio", v.pitchRatio} };
}
void SetHcVoiceParam(dgg::HcVoice808& v, const std::string& p, double val)
{
  if (p == "levelKnob")           v.levelKnob = val;
  else if (p == "pitchRatio")     v.pitchRatio = val;
}
bool IsHcKind(dgg::CustomKind k) { return k == dgg::CustomKind::HandClap || k == dgg::CustomKind::Maracas; }
nlohmann::json CbVoiceParamsToJson(const dgg::CbVoice808& v)
{
  return { {"levelKnob", v.levelKnob}, {"pitchRatio", v.pitchRatio} };
}
void SetCbVoiceParam(dgg::CbVoice808& v, const std::string& p, double val)
{
  if (p == "levelKnob")           v.levelKnob = val;
  else if (p == "pitchRatio")     v.pitchRatio = val;
}
bool IsCbKind(dgg::CustomKind k) { return k == dgg::CustomKind::Cowbell; }
nlohmann::json Pc2VoiceParamsToJson(const dgg::Pc2Voice808& v)
{
  return { {"levelKnob", v.levelKnob}, {"lfoRateKnob", v.lfoRateKnob}, {"lfoDepthKnob", v.lfoDepthKnob}, {"pitchKnob", v.pitchKnob},
           {"decayKnob", v.decayKnob}, {"sweepKnob", v.sweepKnob}, {"lfoWaveKnob", v.lfoWaveKnob}, {"vcoWaveKnob", v.vcoWaveKnob} };
}
void SetPc2VoiceParam(dgg::Pc2Voice808& v, const std::string& p, double val)
{
  if (p == "levelKnob")           v.levelKnob = val;
  else if (p == "lfoRateKnob")    v.lfoRateKnob = val;
  else if (p == "lfoDepthKnob")   v.lfoDepthKnob = val;
  else if (p == "pitchKnob")      v.pitchKnob = val;
  else if (p == "decayKnob")      v.decayKnob = val;
  else if (p == "sweepKnob")      v.sweepKnob = val;
  else if (p == "lfoWaveKnob")    v.lfoWaveKnob = val;
  else if (p == "vcoWaveKnob")    v.vcoWaveKnob = val;
}
bool IsPc2Kind(dgg::CustomKind k) { return k == dgg::CustomKind::Pc2; }
nlohmann::json CustomParamsToJson909(const dgg::CachedVoice909& v)
{
  nlohmann::json j = { {"pitchRatio", v.pitchRatio} };
  double p[8] = {}; v.PotValues(p);
  switch (v.voice())
  {
    case dgg::Voice909::Lt: case dgg::Voice909::Mt: case dgg::Voice909::Ht: j["tune909"] = p[0]; j["decay909"] = p[1]; j["level909"] = p[2]; break;
    case dgg::Voice909::Bd: j["tune909"] = p[0]; j["attack909"] = p[1]; j["level909"] = p[2]; j["decay909"] = p[3]; break;
    case dgg::Voice909::Sd: j["tune909"] = p[0]; j["tone909"] = p[1]; j["level909"] = p[2]; j["snappy909"] = p[3]; break;
    case dgg::Voice909::Hc: j["level909"] = p[0]; break;
    case dgg::Voice909::Hh: case dgg::Voice909::Ho: j["level909"] = p[0]; j["decay909"] = p[1]; break;
    default: break;
  }
  return j;
}
// A circuit pot of a voice moved during a knob drag: its pot state, until the preview sample of it has been requested (ServiceKnobPreview909).
std::atomic<bool> gPotDirty909[static_cast<int>(dgg::Voice909::kCount)];
std::atomic<uint64_t> gPotDirtyParams909[static_cast<int>(dgg::Voice909::kCount)];
// Pot states released with the mouse wheel whose cache sets are not queued yet (ServiceKnobPreview909 queues them once the knobs rest). UI thread only.
// One entry per card: the next wheel step of the card replaces it. A queued set is always baked to the end, whatever is edited afterwards.
struct PendingBake909 { const void* card; dgg::Voice909 voice; uint64_t params; std::string name; };
// The name of the card whose release is being queued: part of the job label, so the progress display can name what is pending. Empty for every other bake.
thread_local std::string gBakeCard;
struct BakeCardScope { explicit BakeCardScope(std::string name) { gBakeCard = std::move(name); } ~BakeCardScope() { gBakeCard.clear(); } };
std::string BakeLabel(const std::string& family) { return gBakeCard.empty() ? family : family + "|" + gBakeCard; }
std::vector<PendingBake909> gPendingBake909;
bool BakePending909(dgg::Voice909 v, uint64_t params) { return std::any_of(gPendingBake909.begin(), gPendingBake909.end(), [&](const PendingBake909& e) { return e.voice == v && e.params == params; }); }
void DropPendingBake909(const void* card) { gPendingBake909.erase(std::remove_if(gPendingBake909.begin(), gPendingBake909.end(), [card](const PendingBake909& e) { return e.card == card; }), gPendingBake909.end()); }
void SetCustomParam909(dgg::CachedVoice909& v, const std::string& p, double val, bool fromUi = true)
{
  if (v.SetPot(p, val))   // a circuit pot: part of the set key
  {
    if (fromUi && dgg::KnobEditing909().load(std::memory_order_relaxed))
    {
      const int i = static_cast<int>(v.voice());
      gPotDirtyParams909[i].store(v.Params(), std::memory_order_relaxed); gPotDirty909[i].store(true, std::memory_order_release);
    }
    return;
  }
  if (p == "pitchRatio") v.pitchRatio = val;
}
// Editing state of the 909 circuit pots: while a knob is being moved, hits play the temporary sample of the pot state (snare / bass drum: composed from the reference hits); the release bakes the cache sets of
// the final pot state from the circuit (HandleCommitVoiceParam).
std::atomic<bool>& gDragging909 = dgg::KnobEditing909();   // shared with CachedVoice909::Trigger: while true, hits play the temporary sample, not a cache set
std::atomic<int64_t> gEditMs909{0};
int64_t NowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void Mark909Edit() { gEditMs909.store(NowMs(), std::memory_order_relaxed); gDragging909.store(true, std::memory_order_relaxed); }
bool DragActive909()
{
  constexpr int64_t kDragWatchdogMs = 3000;   // no knob edit for this long: the release was lost, the drag is over
  if (!gDragging909.load(std::memory_order_relaxed)) return false;
  if (NowMs() - gEditMs909.load(std::memory_order_relaxed) < kDragWatchdogMs) return true;
  gDragging909.store(false, std::memory_order_relaxed); return false;
}
// The temporary sample of a knob drag renders on its own lane (909PreviewLane.h), not in the baker queue: it never waits for the jobs of a cache bake.
std::atomic<int> gPreview909LastMs{0};   // duration of the last finished preview render (request to stored sample), for the log
void Enqueue909Preview(const dgg::SetKey909& key);   // defined with the other bake queues below
void Release909Preview(dgg::Voice909 voice);
void Forget909PreviewRequests();
void Clear909PreviewFiles();
// The knob rests (no edit for kRestMs): the preview sample of its pot state is requested now, for the kind of hit the voice played last, so it is ready (or being rendered) when the next hit comes.
// A voice that has not been hit yet renders for the default hit: velocity 100, the reference noise path, the host rate.
// The key of the preview of a pot state: the kind of hit the voice played last, else the default hit. False without a sample rate.
bool Preview909Key(dgg::Voice909 voice, uint64_t params, double hostRate, dgg::SetKey909& k)
{
  const dgg::LastHit909& lh = dgg::LastHitOf909(voice);
  const int code = lh.accentCode.load(std::memory_order_relaxed);
  k.voice = voice; k.params = params;
  if (code >= 0)
  {
    k.accentCode = code;
    k.noise = static_cast<dgg::NoisePath909>(lh.noise.load(std::memory_order_relaxed)); k.sampleRateHz = lh.sampleRateHz.load(std::memory_order_relaxed);
  }
  else
  {
    k.accentCode = dgg::CodeForVelocity909(voice, 100.0 / 127.0); k.noise = dgg::NoisePath909::Reference5us; k.sampleRateHz = static_cast<int>(std::lround(hostRate));
  }
  return k.sampleRateHz > 0;
}
void Apply909KnobReference(const dgg::SetKey909& key);   // defined with the other bake queues below
void Enqueue909Sets(const std::vector<dgg::SetKey909>& keys, int target, bool loadIfComplete, uint64_t cancelGen, bool first = false);
int gPendingBakeTarget909 = 0;   // variants per set, as at the release
// Circuit voices: the sample put together from the reference hits follows the knob at once (called with every knob edit, so a hit right after it finds the sample instead of being computed live on the
// audio thread); while a library is not ready the voice renders its preview sample once the knob rests (ServiceKnobPreview909).
void Apply909DirtyReference(double hostRate)
{
  for (const dgg::Voice909 voice : dgg::KnobReference909::kVoices)
  {
    const int v = static_cast<int>(voice);
    dgg::SetKey909 k;
    if (gPotDirty909[v].load(std::memory_order_acquire) && DragActive909() && Preview909Key(voice, gPotDirtyParams909[v].load(std::memory_order_relaxed), hostRate, k))
      Apply909KnobReference(k);
  }
}
void ServiceKnobPreview909(double hostRate)
{
  // The cache sets of a released pot state are queued only after the knobs have rested this long: the mouse wheel reports a release after every pause of 220 ms, and a bake takes all cores while the knob is still being turned.
  constexpr int64_t kBakeRestMs = 1500;
  if (!gPendingBake909.empty() && !DragActive909() && NowMs() - gEditMs909.load(std::memory_order_relaxed) >= kBakeRestMs)
  {
    for (const auto& e : gPendingBake909)
    {
      const BakeCardScope card(e.name);
      Enqueue909Sets(dgg::KeysForParams909(e.voice, e.params, static_cast<int>(std::lround(hostRate))),
        gPendingBakeTarget909, /*loadIfComplete=*/true, dgg::VariantPoolBaker808::Instance().CancelGeneration(), /*first=*/true);
    }
    gPendingBake909.clear();
  }
  constexpr int64_t kRestMs = 50;   // a stale preview stops within 16-47 ms (PreviewLane909), so a false start during a drag costs little
  Apply909DirtyReference(hostRate);
  if (NowMs() - gEditMs909.load(std::memory_order_relaxed) < kRestMs) return;
  for (int i = 0; i < static_cast<int>(dgg::Voice909::kCount); ++i)
  {
    if (!gPotDirty909[i].exchange(false, std::memory_order_acquire)) continue;
    const dgg::Voice909 voice = static_cast<dgg::Voice909>(i);
    if (!DragActive909() || dgg::IsPcmVoice909(voice)) continue;   // released meanwhile (the cache sets of the final state follow), or a voice that is computed live
    dgg::SetKey909 k;
    if (!Preview909Key(voice, gPotDirtyParams909[i].load(std::memory_order_relaxed), hostRate, k)) continue;
    Enqueue909Preview(k);
  }
}
void Enqueue909Set(const dgg::SetKey909& key, int target, bool loadIfComplete);
void Set909RimParam(dgg::RimLiveVoice909& v, const std::string& p, double val)
{
  if (p == "levelKnob") v.levelKnob = val;
  else if (p == "pitchRatio") v.pitchRatio = val;
}
nlohmann::json TomVoiceParamsToJson(const dgg::TomVoice808& v)
{
  return { {"tuningKnob", v.tuningKnob}, {"levelKnob", v.levelKnob}, {"pitchRatio", v.pitchRatio} };
}

// The same operations by voice type, for code that walks the instrument table over pools of different voice kinds.
void SetParamOn(dgg::SnareVoice808& v, const std::string& p, double val) { SetSnareVoiceParam(v, p, val); }
void SetParamOn(dgg::RmVoice808& v, const std::string& p, double val) { SetRmVoiceParam(v, p, val); }
void SetParamOn(dgg::HcVoice808& v, const std::string& p, double val) { SetHcVoiceParam(v, p, val); }
void SetParamOn(dgg::CbVoice808& v, const std::string& p, double val) { SetCbVoiceParam(v, p, val); }
void SetParamOn(dgg::Pc2Voice808& v, const std::string& p, double val) { SetPc2VoiceParam(v, p, val); }
nlohmann::json ParamsJsonOf(const dgg::SnareVoice808& v) { return SnareVoiceParamsToJson(v); }
nlohmann::json ParamsJsonOf(const dgg::RmVoice808& v) { return RmVoiceParamsToJson(v); }
// The four knobs of the factory-default set of a Ride/HiHat/Cymbal row (kind 0 = ride, 1 = hihat, 2 = cymbal, as dgg::FactoryDefaultEntry).
dgg::FactoryDefaultEntry FactoryEntryOf(const dgg::InstrumentDef& d)
{
  const int kind = d.kind == dgg::EngineKind::HiHat ? 1 : d.kind == dgg::EngineKind::Cymbal ? 2 : 0;
  return { kind, d.paramIndex, dgg::DefaultOf(d, "decayKnob01"), dgg::DefaultOf(d, "toneKnob"),
           dgg::DefaultOf(d, kind == 1 ? "level" : "levelKnob"), dgg::DefaultOf(d, "pitchRatio") };
}
void SetParamOn(dgg::HiHat808Voice& v, const std::string& p, double val) { SetHiHatVoiceParam(v, p, val); }
nlohmann::json ParamsJsonOf(const dgg::HiHat808Voice& v) { return HiHatVoiceParamsToJson(v); }
void SetParamOn(dgg::KickVoice808& v, const std::string& p, double val) { SetKickVoiceParam(v, p, val); }
nlohmann::json ParamsJsonOf(const dgg::KickVoice808& v) { return KickVoiceParamsToJson(v); }
void SetParamOn(dgg::TomVoice808& v, const std::string& p, double val) { SetTomVoiceParam(v, p, val); }
nlohmann::json ParamsJsonOf(const dgg::TomVoice808& v) { return TomVoiceParamsToJson(v); }
dgg::TomVoice808::Articulation TomArticulationOf(const char* name)
{
  if (dgg::StrEq(name, "RimShot")) return dgg::TomVoice808::Articulation::RimShot;
  if (dgg::StrEq(name, "RimOnly")) return dgg::TomVoice808::Articulation::RimOnly;
  return dgg::TomVoice808::Articulation::Center;
}

// Cymbal plays through RideVoice808 (see dsp/808RideVoice.h
// Articulation::Crash) -- callers use SetRideVoiceParam/RideVoiceParamsToJson.

void SetRideVoiceParam(dgg::RideVoice808& v, const std::string& p, double val)
{
  if (p == "toneKnob")            v.toneKnob = val;
  else if (p == "levelKnob")      v.levelKnob = val;
  else if (p == "decayKnob01")    v.decayKnob01 = val;
  else if (p == "pitchRatio")     v.pitchRatio = val;
  else if (p == "vca1BiasOhm")    v.vca1BiasOhm = val;
  else if (p == "vca2BiasOhm")    v.vca2BiasOhm = val;
  else if (p == "vca3BiasOhm")    v.vca3BiasOhm = val;
  else if (p == "level")          v.level = val;
}

nlohmann::json RideVoiceParamsToJson(const dgg::RideVoice808& v)
{
  return {
    {"toneKnob", v.toneKnob}, {"levelKnob", v.levelKnob}, {"decayKnob01", v.decayKnob01},
    {"pitchRatio", v.pitchRatio},
    {"vca1BiasOhm", v.vca1BiasOhm}, {"vca2BiasOhm", v.vca2BiasOhm}, {"vca3BiasOhm", v.vca3BiasOhm},
    {"level", v.level},
  };
}
}
