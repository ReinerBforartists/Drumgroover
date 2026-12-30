// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
#include "ArticulationMapper.h"

#include <algorithm>
#include <cmath>

namespace dgg {

ArticulationMapper::ArticulationMapper() {
  // Velocity bands per role — ported verbatim from app.js `articulationProfiles`.
  articulationProfiles_ = {
    {"kick",     {{1,40},{41,80},{81,110},{111,127}}},
    {"snare",    {{1,45},{46,85},{86,115},{116,127}}},
    {"rim",      {{1,40},{41,75},{76,105},{106,127}}},
    {"chh",      {{1,50},{51,90},{91,115},{116,127}}},
    {"ohh",      {{1,50},{51,90},{91,115},{116,127}}},
    {"hhPedal",  {{1,45},{46,80},{81,105},{106,127}}},
    {"ride",     {{1,45},{46,85},{86,110},{111,127}}},
    {"rideBell", {{1,50},{51,90},{91,115},{116,127}}},
    {"tomLow",   {{1,45},{46,80},{81,105},{106,127}}},
    {"tomMid",   {{1,45},{46,80},{81,105},{106,127}}},
    {"tomHi",    {{1,45},{46,80},{81,105},{106,127}}},
    {"crash1",   {{1,50},{51,90},{91,115},{116,127}}},
    {"crash2",   {{1,50},{51,90},{91,115},{116,127}}},
    {"custom",   {{1,45},{46,80},{81,105},{106,127}}},
  };
}

const ArticulationProfile& ArticulationMapper::profileFor(const std::string& role) const {
  auto it = articulationProfiles_.find(role);
  return it != articulationProfiles_.end() ? it->second : articulationProfiles_.at("custom");
}

ArticulationResult ArticulationMapper::mapArticulation(const std::string& role, int velocity) const {
  const auto& profile = profileFor(role);
  // Only the upper bound of each band is checked, same as the JS original
  // (profile.soft[1] / .normal[1] / .hard[1]) — the lower bounds are
  // unused by this function, kept only for data fidelity.
  if (velocity <= profile.soft.max)   return {"soft", 0};
  if (velocity <= profile.normal.max) return {"normal", 1};
  if (velocity <= profile.hard.max)   return {"hard", 2};
  return {"accent", 3};
}

EnrichedPayload ArticulationMapper::enrichExportPayload(
    const FullPattern& fullPattern, const Grid& grid, const std::vector<Track>& tracks) const {

  constexpr int tpq = kDefaultTpq;
  int denominator = grid.denominator != 0 ? grid.denominator : 4;
  double ticksPerPulse = tpq * (4.0 / denominator);

  EnrichedPayload enriched;
  for (const auto& t : tracks) {
    enriched.tracks[t.id] = {};
  }

  for (const auto& ev : fullPattern.events) {
    auto trackIt = std::find_if(tracks.begin(), tracks.end(),
                                 [&](const Track& t) { return t.id == ev.trackId; });
    if (trackIt == tracks.end()) continue;

    ArticulationResult articulation = mapArticulation(trackIt->role, ev.vel);
    double tick = std::max(0.0, std::round(ev.beatAbs * ticksPerPulse));
    uint8_t gm = static_cast<uint8_t>(trackIt->gm);
    uint8_t vel = static_cast<uint8_t>(ev.vel);

    enriched.tracks[trackIt->id].push_back(EnrichedNoteEvent{
      tick,
      {0x99, gm, vel},
      {0x89, gm, 0},
      articulation,
      ev.vel
    });
  }

  return enriched;
}

} // namespace dgg
