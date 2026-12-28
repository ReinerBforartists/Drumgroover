// TR-909 fast voices: the sets that are baked at the start and protected from eviction.
//
// Per voice the accent codes of the two step values of a pattern (CodeForVelocity909; one code for a PCM voice), so that such a hit finds its set once the start bake is done.
// Pot states: the nominal positions and the start values of every kit row; noise path: the 5 us reference source.
#pragma once
#include "909Kit.h"
#include <set>
#include <vector>

namespace dgg {

// The sets of one voice at one pot state (909PotParams.h): the accent codes of all velocity levels.
inline std::vector<SetKey909> KeysForParams909(Voice909 voice, uint64_t params, int sampleRateHz)
{
  std::vector<SetKey909> out;
  std::set<int> codes;
  for (const bool strong : { false, true }) codes.insert(CodeForVelocity909(voice, 1.0, { 0, false, strong }));
  for (int code : codes)
  {
    SetKey909 k; k.voice = voice; k.params = params; k.accentCode = code;
    k.noise = NoisePath909::Reference5us; k.sampleRateHz = sampleRateHz;
    out.push_back(k);
  }
  return out;
}

inline std::vector<SetKey909> FactoryDefaultKeys909(int sampleRateHz)
{
  std::vector<SetKey909> out;
  for (int v = 0; v < static_cast<int>(Voice909::kCount); ++v)
  {
    const std::vector<SetKey909> keys = KeysForParams909(static_cast<Voice909>(v), 0, sampleRateHz);
    out.insert(out.end(), keys.begin(), keys.end());
  }
  // The pot states of the kit rows (the articulations); rows with the same state share their sets.
  std::set<std::pair<int, uint64_t>> seen;
  for (const SetKey909& k : out) seen.insert({ static_cast<int>(k.voice), k.params });
  for (const InstrumentDef& d : kInstruments)
  {
    Voice909 v;
    if (!VoiceForInstrument909(d, v)) continue;
    CachedVoice909 row;
    InitVoice909(d, v, row);
    if (!seen.insert({ static_cast<int>(v), row.Params() }).second) continue;
    const std::vector<SetKey909> keys = KeysForParams909(v, row.Params(), sampleRateHz);
    out.insert(out.end(), keys.begin(), keys.end());
  }
  return out;
}

}  // namespace dgg
