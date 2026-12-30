// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "Types.h"

namespace dgg {

// MIDI ticks per quarter note (shared with MidiFileExporter).
constexpr int kDefaultTpq = 480;

// Velocity band for articulation mapping. Only the upper bound is used
// by mapArticulation; the lower bound is kept for completeness.
struct VelocityBand { int min; int max; };
struct ArticulationProfile {
  VelocityBand soft, normal, hard, accent;
};

// Result of mapArticulation: articulation type and its index within the role.
struct ArticulationResult { std::string type; int index; };

// MIDI event with absolute tick (double) and raw bytes.
struct MidiEvent { double tick; std::vector<uint8_t> data; };

// Enriched note event for export: includes articulation info and velocity.
struct EnrichedNoteEvent {
  double            tick;
  std::array<uint8_t, 3> noteOn;
  std::array<uint8_t, 3> noteOff;
  ArticulationResult articulation;
  int               velocity;
};

struct EnrichedPayload {
  std::unordered_map<std::string, std::vector<EnrichedNoteEvent>> tracks;
};

// Maps note velocity to articulation band and builds the note events for export.
class ArticulationMapper {
public:
  ArticulationMapper();

  // Determines articulation type and index for a given role and velocity.
  // Unknown roles fall back to the "custom" profile.
  ArticulationResult mapArticulation(const std::string& role, int velocity) const;

  // Enriches the full pattern with articulation data for the given tracks.
  EnrichedPayload enrichExportPayload(const FullPattern& fullPattern, const Grid& grid,
                                       const std::vector<Track>& tracks) const;

private:
  std::unordered_map<std::string, ArticulationProfile> articulationProfiles_;

  const ArticulationProfile& profileFor(const std::string& role) const;
};

} // namespace dgg