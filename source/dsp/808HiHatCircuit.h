// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
#pragma once
// The trigger rules of the two hi-hat circuits (one open, one closed) over the voice pools of all hi-hat instances. Used by the plugin and by the diagnostic tools.

#include "808InstrumentTable.h"

namespace dgg {

class HiHatCircuit808
{
public:
  void Reset() { mClosedAgeSec = kNoClosedHit; }
  // Time passes: call after the pools have rendered `seconds` of audio.
  void Advance(double seconds) { mClosedAgeSec += seconds; }

  // The pedal closes without a hit: the open hats are choked as by a closed hit.
  template <typename Pools>
  void ChokeOpen(Pools& pools)
  {
    for (const InstrumentDef& d : kInstruments) if (d.kind == EngineKind::HiHat && StrEq(d.circuitFamily, "Open")) pools[d.poolSlot].ChokeAll();
    mClosedAgeSec = 0.0;
  }

  // pools: one VoicePool per hi-hat instance, indexed by InstrumentDef::poolSlot.
  template <typename Pools>
  void Trigger(Pools& pools, const InstrumentDef& inst, double velocity01, double gain, double accent01)
  {
    auto forEach = [&pools](auto&& f) { for (const InstrumentDef& d : kInstruments) if (d.kind == EngineKind::HiHat) f(d, pools[d.poolSlot]); };
    // Every sounding hit of the family, of any articulation, is taken over by this one. Exception (open circuit): a weaker accent under a still higher envelope has no effect.
    if (StrEq(inst.circuitFamily, "Open"))
    {
      bool outlasted = false;
      forEach([&](const InstrumentDef& d, auto& pool) { if (StrEq(d.circuitFamily, "Open") && pool.AnyOutlasts(accent01)) outlasted = true; });
      if (outlasted) return;
      forEach([this](const InstrumentDef& d, auto& pool) { if (StrEq(d.circuitFamily, "Open")) for (auto& v : pool.Voices()) v.SetClosedAge(mClosedAgeSec); });
    }
    forEach([&inst](const InstrumentDef& d, auto& pool) { if (StrEq(d.circuitFamily, inst.circuitFamily)) pool.RetireAll(); });
    pools[inst.poolSlot].SetNextGain(gain); pools[inst.poolSlot].SetNextAccent(accent01); pools[inst.poolSlot].Trigger(velocity01);
    if (StrEq(inst.circuitFamily, "Closed"))   // a closed hit chokes every open hi-hat
    {
      forEach([](const InstrumentDef& d, auto& pool) { if (StrEq(d.circuitFamily, "Open")) pool.ChokeAll(); });
      mClosedAgeSec = 0.0;
    }
  }

private:
  static constexpr double kNoClosedHit = 1e9;
  double mClosedAgeSec = kNoClosedHit;
};

}  // namespace dgg
