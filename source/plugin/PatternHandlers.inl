// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
//
// Pattern sync, preview transport and the regenerate requests of the editor.
// Part of DrumGroover.cpp: included there once, at this place in the translation unit; not compiled on its own.

namespace {
// The variant pool (instrument, pool index) a GM note plays through; the pool index is the paramIndex of the note's row in the
// instrument table (dsp/808InstrumentTable.h), which is RideArticulationForPool()'s / HiHatPoolFamily()'s / the cymbal pool order.
struct VariantPoolTarget { std::string instrument; int poolIndex; };

std::vector<VariantPoolTarget> NoteToVariantPoolTargets(int note)
{
  if (const dgg::InstrumentDef* d = dgg::FindInstrumentByNote(note))
    if (dgg::StrEq(d->family, "hihat") || dgg::StrEq(d->family, "cymbal") || dgg::StrEq(d->family, "ride")) return {{d->family, d->paramIndex}};
  return {};
}
}  // namespace

void DrumGroover::HandleSyncPlaybackPattern(const nlohmann::json& payload, bool rebake)
{
  dgg::FullPattern fp = FullPatternFromJson(payload.at("fullPattern"));
  const size_t eventCount = fp.events.size();
  const double totalBeats = fp.totalBeats;
  if (rebake) RebakeRequiredVariantPools(fp);  // before the move below -- reads fp.events
  mScheduler.SetPattern(std::move(fp));

  const double loopStart = (payload.contains("loopStart") && !payload["loopStart"].is_null())
    ? payload["loopStart"].get<double>() : -1.0;
  const double loopEnd = (payload.contains("loopEnd") && !payload["loopEnd"].is_null())
    ? payload["loopEnd"].get<double>() : -1.0;
  mLoopStartBeat.store(loopStart, std::memory_order_relaxed);
  mLoopEndBeat.store(loopEnd, std::memory_order_relaxed);
  {
    std::lock_guard<std::mutex> lock(mStateMutex);
    mPlaybackPatternJson = payload.dump();
  }

  DGG_Log("HandleSyncPlaybackPattern: " + std::to_string(eventCount) + " events, totalBeats="
    + std::to_string(totalBeats) + " loopStart=" + std::to_string(loopStart)
    + " loopEnd=" + std::to_string(loopEnd));
}

void DrumGroover::RebakeRequiredVariantPools(const dgg::FullPattern& fp)
{
  std::unordered_set<std::string> seenTrackIds;
  std::set<std::pair<std::string, int>> targets;  // (instrument, poolIndex), deduped

  for (const auto& ev : fp.events)
  {
    if (!seenTrackIds.insert(ev.trackId).second) continue;  // already resolved this trackId
    auto trackIt = std::find_if(mTracks.begin(), mTracks.end(),
      [&](const dgg::Track& t) { return t.id == ev.trackId; });
    if (trackIt == mTracks.end()) continue;
    for (const auto& target : NoteToVariantPoolTargets(trackIt->gm))
      targets.insert({target.instrument, target.poolIndex});
  }

  std::string targetsStr;
  for (const auto& [instrument, poolIndex] : targets)
    targetsStr += instrument + ":" + std::to_string(poolIndex) + " ";
  DGG_Log("RebakeRequiredVariantPools: " + std::to_string(fp.events.size()) + " events, "
    + std::to_string(seenTrackIds.size()) + " distinct tracks, " + std::to_string(targets.size())
    + " variant-pool targets [" + targetsStr + "]");

  for (const auto& [instrument, poolIndex] : targets)
  {
    if (instrument == "ride")   EnqueueRideVariantBake(poolIndex);
    if (instrument == "hihat")  EnqueueHiHatVariantBake(poolIndex);
    if (instrument == "cymbal") EnqueueCrashVariantBake(poolIndex);
  }
}

void DrumGroover::HandlePreviewPlay(const nlohmann::json& payload)
{
  dgg::FullPattern fp = FullPatternFromJson(payload.at("fullPattern"));
  const size_t eventCount = fp.events.size();
  const double totalBeats = fp.totalBeats;
  RebakeRequiredVariantPools(fp);  // before the move below -- reads fp.events
  mPreviewScheduler.SetPattern(std::move(fp));

  const double loopStart = (payload.contains("loopStart") && !payload["loopStart"].is_null())
    ? payload["loopStart"].get<double>() : 0.0;
  const double loopEnd = (payload.contains("loopEnd") && !payload["loopEnd"].is_null())
    ? payload["loopEnd"].get<double>() : totalBeats;
  const double startBeat = payload.value("startBeat", loopStart);

  mPreviewScheduler.Start(startBeat, loopStart, loopEnd);

  DGG_Log("HandlePreviewPlay: " + std::to_string(eventCount) + " events, totalBeats="
    + std::to_string(totalBeats) + " startBeat=" + std::to_string(startBeat)
    + " loopStart=" + std::to_string(loopStart) + " loopEnd=" + std::to_string(loopEnd));
}

// Velocity changes while the user still drags in the Note Editor: only the changed notes arrive, the running pattern is not replaced.
void DrumGroover::HandlePreviewVelocity(const nlohmann::json& payload)
{
  if (!payload.contains("edits") || !payload["edits"].is_array()) return;
  std::vector<dgg::VelocityEdit> edits;
  edits.reserve(payload["edits"].size());
  for (const auto& e : payload["edits"]) {
    if (!e.contains("trackId") || !e.contains("beatAbs") || !e.contains("vel")) continue;
    edits.push_back({ e["trackId"].get<std::string>(), e["beatAbs"].get<double>(), e["vel"].get<int>() });
  }
  mPreviewScheduler.SetVelocities(edits);
}

void DrumGroover::HandlePreviewStop(const nlohmann::json& /*payload*/)
{
  mPreviewScheduler.Stop();
  DGG_Log("HandlePreviewStop");
}

// Moves the running preview to another position and/or loop range without sending the pattern again.
void DrumGroover::HandlePreviewSeek(const nlohmann::json& payload)
{
  if (payload.contains("loopStart") && payload.contains("loopEnd") && !payload["loopStart"].is_null() && !payload["loopEnd"].is_null())
    mPreviewScheduler.SetLoop(payload["loopStart"].get<double>(), payload["loopEnd"].get<double>());
  if (payload.contains("startBeat") && !payload["startBeat"].is_null())
    mPreviewScheduler.Seek(payload["startBeat"].get<double>());
}

void DrumGroover::HandleRegenerateKickGroup(const nlohmann::json& payload)
{
  dgg::Block block = BlockFromJson(payload.at("block"));
  dgg::Grid grid    = GridFromJson(payload.at("grid"));

  const double densityPct       = payload.value("densityPct", 50.0);
  const double variationPct     = payload.value("variationPct", 0.0);
  const int    subdivisionIndex = payload.value("subdivisionIndex", 1);
  const int    phrase           = std::max(1, payload.value("phrase", 1));

  std::vector<double> anchorBeats;
  if (payload.contains("anchorBeats") && payload.at("anchorBeats").is_array()) {
    anchorBeats = payload.at("anchorBeats").get<std::vector<double>>();
  }

  dgg::TurnaroundFillCache cache;
  dgg::applyKickGroupToBlock(block, grid, densityPct, variationPct, subdivisionIndex, block.feel, phrase, cache,
                              anchorBeats);

  SendBridgeMessage("kickGroupRegenerated", {
    {"blockId",  block.id},
    {"kick",     NoteVectorToJson(block.data["kick"])},
    {"kickOpen", NoteVectorToJson(block.data["kickOpen"])},
  });

  DGG_Log("HandleRegenerateKickGroup: blockId='" + block.id + "' density=" + std::to_string(densityPct)
    + " variation=" + std::to_string(variationPct) + " subdivisionIndex=" + std::to_string(subdivisionIndex)
    + " phrase=" + std::to_string(phrase));
}

void DrumGroover::HandleRegenerateSnareGroup(const nlohmann::json& payload)
{
  dgg::Block block = BlockFromJson(payload.at("block"));
  dgg::Grid grid    = GridFromJson(payload.at("grid"));

  const double densityPct       = payload.value("densityPct", 50.0);
  const double ghostDensityPct  = payload.value("ghostDensityPct", 0.0);
  const double variationPct     = payload.value("variationPct", 0.0);
  const int    subdivisionIndex = payload.value("subdivisionIndex", 1);
  const int    phrase           = std::max(1, payload.value("phrase", 1));

  std::vector<double> anchorBeats;
  if (payload.contains("anchorBeats") && payload.at("anchorBeats").is_array()) {
    anchorBeats = payload.at("anchorBeats").get<std::vector<double>>();
  }

  dgg::TurnaroundFillCache cache;
  dgg::applySnareGroupToBlock(block, grid, densityPct, ghostDensityPct, variationPct, subdivisionIndex,
                               block.feel, phrase, cache, anchorBeats);

  SendBridgeMessage("snareGroupRegenerated", {
    {"blockId", block.id},
    {"tracks",  TracksToJson(block, {"snare", "snareOffCenter", "snareEdge", "snareRimShot", "rim", "snareRimOnly"})},
  });

  DGG_Log("HandleRegenerateSnareGroup: blockId='" + block.id + "' density=" + std::to_string(densityPct)
    + " ghostDensity=" + std::to_string(ghostDensityPct) + " variation=" + std::to_string(variationPct)
    + " subdivisionIndex=" + std::to_string(subdivisionIndex) + " phrase=" + std::to_string(phrase));
}

void DrumGroover::HandleRegenerateSnareGhostLayer(const nlohmann::json& payload)
{
  dgg::Block block = BlockFromJson(payload.at("block"));
  dgg::Grid grid    = GridFromJson(payload.at("grid"));

  const double ghostDensityPct  = payload.value("ghostDensityPct", 0.0);
  const int    subdivisionIndex = payload.value("subdivisionIndex", 1);
  const int    phrase           = std::max(1, payload.value("phrase", 1));

  dgg::TurnaroundFillCache cache;
  dgg::applySnareGhostLayer(block, grid, ghostDensityPct, subdivisionIndex, block.feel, phrase, cache);

  SendBridgeMessage("snareGhostLayerRegenerated", {
    {"blockId", block.id},
    {"snare",   NoteVectorToJson(block.data["snare"])},
  });

  DGG_Log("HandleRegenerateSnareGhostLayer: blockId='" + block.id + "' ghostDensity="
    + std::to_string(ghostDensityPct) + " subdivisionIndex=" + std::to_string(subdivisionIndex)
    + " phrase=" + std::to_string(phrase));
}

void DrumGroover::HandlePulseGroupRegen(const nlohmann::json& payload, const char* responseType,
                                         const std::vector<std::string>& trackIds,
                                         void (*applyFn)(dgg::Block&, const dgg::Grid&, double, double, int,
                                                          dgg::Feel, int, dgg::TurnaroundFillCache&))
{
  dgg::Block block = BlockFromJson(payload.at("block"));
  dgg::Grid grid    = GridFromJson(payload.at("grid"));

  const double densityPct       = payload.value("densityPct", 50.0);
  const double variationPct     = payload.value("variationPct", 0.0);
  const int    subdivisionIndex = payload.value("subdivisionIndex", 1);
  const int    phrase           = std::max(1, payload.value("phrase", 1));

  dgg::TurnaroundFillCache cache;
  applyFn(block, grid, densityPct, variationPct, subdivisionIndex, block.feel, phrase, cache);

  SendBridgeMessage(responseType, {
    {"blockId", block.id},
    {"tracks",  TracksToJson(block, trackIds)},
  });

  DGG_Log(std::string("HandlePulseGroupRegen[") + responseType + "]: blockId='" + block.id + "' density="
    + std::to_string(densityPct) + " variation=" + std::to_string(variationPct) + " subdivisionIndex="
    + std::to_string(subdivisionIndex) + " phrase=" + std::to_string(phrase));
}

void DrumGroover::HandleRegenerateHihatGroup(const nlohmann::json& payload)
{
  HandlePulseGroupRegen(payload, "hihatGroupRegenerated",
    { "chh", "hihatTightEdge", "hihatClosedTip", "hihatTightTip", "ohh", "hihatOpenEdge4" },
    &dgg::applyHihatGroupToBlock);
}

void DrumGroover::HandleRegenerateRideGroup(const nlohmann::json& payload)
{
  HandlePulseGroupRegen(payload, "rideGroupRegenerated",
    { "ride", "rideBowShank", "rideEdge", "rideBellTip", "rideBell", "rideMuteHit" },
    &dgg::applyRideGroupToBlock);
}

void DrumGroover::HandleRegenerateTomsGroup(const nlohmann::json& payload)
{
  HandlePulseGroupRegen(payload, "tomsGroupRegenerated",
    { "rackTom2Center", "tomHi", "floorTom1Center", "tomMid", "tomLow" },
    &dgg::applyTomsGroupToBlock);
}

void DrumGroover::HandleRegenerateCymbalsGroup(const nlohmann::json& payload)
{
  HandlePulseGroupRegen(payload, "cymbalsGroupRegenerated",
    { "crash1", "cymbal1Crash", "cymbal3Crash", "crash2", "cymbal5Crash" },
    &dgg::applyCymbalsGroupToBlock);
}

void DrumGroover::HandleRegenerateCustomGroup(const nlohmann::json& payload)
{
  dgg::Block block = BlockFromJson(payload.at("block"));
  dgg::Grid grid    = GridFromJson(payload.at("grid"));

  const std::string trackId        = payload.value("trackId", "");
  const double densityPct          = payload.value("densityPct", 50.0);
  const int    subdivisionIndex    = payload.value("subdivisionIndex", 1);
  const int    phrase              = std::max(1, payload.value("phrase", 1));

  if (trackId.empty())
  {
    SendBridgeMessage("customGroupRegenerateFailed", { {"blockId", block.id} });
    DGG_Log("HandleRegenerateCustomGroup: FAILED — missing trackId");
    return;
  }

  dgg::TurnaroundFillCache cache;
  dgg::applyCustomGroupToBlock(block, grid, trackId, densityPct, subdivisionIndex, block.feel, phrase, cache);

  SendBridgeMessage("customGroupRegenerated", {
    {"blockId", block.id},
    {"trackId", trackId},
    {"notes",   NoteVectorToJson(block.data[trackId])},
  });

  DGG_Log("HandleRegenerateCustomGroup: blockId='" + block.id + "' trackId='" + trackId + "' density="
    + std::to_string(densityPct) + " subdivisionIndex=" + std::to_string(subdivisionIndex)
    + " phrase=" + std::to_string(phrase));
}

void DrumGroover::HandleRegenerateBreakBlock(const nlohmann::json& payload)
{
  dgg::Block block  = BlockFromJson(payload.at("block"));
  dgg::Block parent = BlockFromJson(payload.at("parent"));
  dgg::Grid grid     = GridFromJson(payload.at("grid"));

  const bool mainLocked = payload.value("mainLocked", false);
  const bool kickLocked = payload.value("kickLocked", false);

  const bool ok = dgg::regenerateBreakBlockInPlace(block, parent, grid, mainLocked, kickLocked);
  if (!ok)
  {
    SendBridgeMessage("breakBlockRegenerateFailed", { {"blockId", block.id} });
    DGG_Log("HandleRegenerateBreakBlock: blockId='" + block.id + "' FAILED (not a Break block — empty breakParentId)");
    return;
  }

  SendBridgeMessage("breakBlockRegenerated", {
    {"blockId",    block.id},
    {"data",       BlockDataToJson(block)},
    {"length",     block.length},
    {"breakBeats", block.breakBeats},
  });

  DGG_Log("HandleRegenerateBreakBlock: blockId='" + block.id + "' parentId='" + parent.id + "' mainLocked="
    + std::to_string(mainLocked) + " kickLocked=" + std::to_string(kickLocked));
}

void DrumGroover::HandleRegenerateBreakMain(const nlohmann::json& payload)
{
  dgg::Block block  = BlockFromJson(payload.at("block"));
  dgg::Block parent = BlockFromJson(payload.at("parent"));
  dgg::Grid grid     = GridFromJson(payload.at("grid"));

  const bool ok = dgg::regenerateBreakMainInPlace(block, parent, grid);
  if (!ok)
  {
    SendBridgeMessage("breakMainRegenerateFailed", { {"blockId", block.id} });
    DGG_Log("HandleRegenerateBreakMain: blockId='" + block.id + "' FAILED (not a Break block)");
    return;
  }

  const auto targetTracksSet = dgg::breakFillTargetTracks();
  const std::vector<std::string> targetTracks(targetTracksSet.begin(), targetTracksSet.end());

  SendBridgeMessage("breakMainRegenerated", {
    {"blockId", block.id},
    {"tracks",  TracksToJson(block, targetTracks)},
  });

  DGG_Log("HandleRegenerateBreakMain: blockId='" + block.id + "' parentId='" + parent.id + "'");
}

void DrumGroover::HandleRegenerateBreakKick(const nlohmann::json& payload)
{
  dgg::Block block  = BlockFromJson(payload.at("block"));
  dgg::Block parent = BlockFromJson(payload.at("parent"));
  dgg::Grid grid     = GridFromJson(payload.at("grid"));

  const bool ok = dgg::regenerateBreakKickInPlace(block, parent, grid);
  if (!ok)
  {
    SendBridgeMessage("breakKickRegenerateFailed", { {"blockId", block.id} });
    DGG_Log("HandleRegenerateBreakKick: blockId='" + block.id + "' FAILED (not a Break block)");
    return;
  }

  SendBridgeMessage("breakKickRegenerated", {
    {"blockId", block.id},
    {"kick",    NoteVectorToJson(block.data["kick"])},
  });

  DGG_Log("HandleRegenerateBreakKick: blockId='" + block.id + "' parentId='" + parent.id + "'");
}

void DrumGroover::HandleRegenerateFillBlock(const nlohmann::json& payload)
{
  dgg::Block block = BlockFromJson(payload.at("block"));
  dgg::Grid grid    = GridFromJson(payload.at("grid"));

  const bool ok = dgg::regenerateFillBlockInPlace(block, grid);
  if (!ok)
  {
    SendBridgeMessage("fillBlockRegenerateFailed", { {"blockId", block.id} });
    DGG_Log("HandleRegenerateFillBlock: blockId='" + block.id + "' FAILED");
    return;
  }

  SendBridgeMessage("fillBlockRegenerated", {
    {"blockId",   block.id},
    {"data",      BlockDataToJson(block)},
    {"length",    block.length},
    {"fillBeats", block.fillBeats},
    {"feel",      FeelToJsonString(block.feel)},
  });

  DGG_Log("HandleRegenerateFillBlock: blockId='" + block.id + "'");
}
