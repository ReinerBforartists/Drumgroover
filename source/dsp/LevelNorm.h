// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
#pragma once
// Level normalization: a fixed playback gain per instrument that puts its hit at factory settings and full pattern velocity at a peak of 0 dB
// (median over 100 hits), so that the mixer faders alone set the balance. It is applied after the voice (live or cached) and never depends on the hit:
// velocity, accent, level pots and the variation from hit to hit stay as they are. The articulations of a channel share one gain (reference: the loudest).
// Measured with "variant_pool_eviction_test --levels" (808) and "bake_path_test PEAKS" (909); measure again when the level of a voice model changes.
// The 909 Rim Shot carries its gain in RimLiveVoice909::outputGain.

#include <cmath>
#include "808InstrumentTable.h"
#include "909Playback.h"
#include "CustomInstruments.h"

namespace dgg {

inline double LevelGainFromDb(double db) { return std::pow(10.0, db / 20.0); }

// 808 voices of the kit table, by the mixer channel of the instrument.
inline double LevelNorm808(MixerChannel c)
{
  switch (c)
  {
    case MixerChannel::Kick:      return LevelGainFromDb(8.22);
    case MixerChannel::Snare:     return LevelGainFromDb(10.85);
    case MixerChannel::HiHat:     return LevelGainFromDb(8.23);    // open hat
    case MixerChannel::RackTom1:  return LevelGainFromDb(9.40);
    case MixerChannel::RackTom2:  return LevelGainFromDb(11.89);
    case MixerChannel::RackTom3:  return LevelGainFromDb(10.83);
    case MixerChannel::FloorTom1: return LevelGainFromDb(14.58);
    case MixerChannel::FloorTom2: return LevelGainFromDb(8.93);
    case MixerChannel::Cymbal1:   return LevelGainFromDb(22.32);
    case MixerChannel::Cymbal2:   return LevelGainFromDb(22.07);
    case MixerChannel::Cymbal3:   return LevelGainFromDb(22.04);
    case MixerChannel::Cymbal4:   return LevelGainFromDb(22.32);
    case MixerChannel::Cymbal5:   return LevelGainFromDb(21.68);
    case MixerChannel::Ride:      return LevelGainFromDb(21.83);
    default:                      return 1.0;
  }
}

// 909 voices (cached sets and their live first hit).
inline double LevelNorm909(Voice909 v)
{
  switch (v)
  {
    case Voice909::Bd: return LevelGainFromDb(10.96);
    case Voice909::Sd: return LevelGainFromDb(-1.36);
    case Voice909::Lt: return LevelGainFromDb(10.38);
    case Voice909::Mt: return LevelGainFromDb(10.02);
    case Voice909::Ht: return LevelGainFromDb(10.36);
    case Voice909::Hc: return LevelGainFromDb(-14.53);
    case Voice909::Hh:
    case Voice909::Ho: return LevelGainFromDb(-4.01);   // closed hat
    case Voice909::Cr: return LevelGainFromDb(-2.81);
    case Voice909::Ri: return LevelGainFromDb(-0.15);
    default:           return 1.0;
  }
}

// Custom instruments: each has its own gain, they share the Custom channel.
inline double LevelNormCustom(const CustomInstrumentDef& d)
{
  switch (d.kind)
  {
    case CustomKind::Conga:    return LevelGainFromDb(11.10);
    case CustomKind::Claves:   return LevelGainFromDb(13.27);
    case CustomKind::HandClap: return LevelGainFromDb(6.80);
    case CustomKind::Maracas:  return LevelGainFromDb(5.56);
    case CustomKind::Cowbell:  return LevelGainFromDb(12.93);
    case CustomKind::Pc2:      return LevelGainFromDb(3.21);
    case CustomKind::Kit909:   return LevelNorm909(static_cast<Voice909>(d.arg));
  }
  return 1.0;
}

}  // namespace dgg
