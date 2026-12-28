// TR-909 fast-voice accent handling: which model anchors serve which accent code, and how a baked set is named in the cache.
//
// A fast model is valid at the accent it was generated for (a different accent needs its own model: the reduction basis depends on the
// operating point). Between two anchors a hit is the linear blend of two full model runs with the same noise seed; this was validated
// per voice against the engine only from code 50 (1.6 V) upwards, for LT and HC also at the midpoint 1.2 V.
// Below that range only an exact anchor may be baked.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace dgg {

enum class Voice909 : int { Bd = 0, Sd, Lt, Mt, Ht, Hc, Cr, Ri, Hh, Ho, kCount };   // Cr: Crash, Ri: Ride, Hh: Closed Hat, Ho: Open Hat (PCM voices)

// The PCM voices (hi-hats, Crash, Ride) play a ROM replacement through an analog path: there is no noise source (every variant of a set is the same hit) and their output does not depend on the accent (kPcmAccentInputVolts909).
inline bool IsPcmVoice909(Voice909 v) { return v == Voice909::Cr || v == Voice909::Ri || v == Voice909::Hh || v == Voice909::Ho; }
// Length of a rendered hit in seconds (the PCM voices ring until the circuit has settled: this is the cap).
// Number of variants of a set: the PCM voices have no noise, every variant would be the same hit, so a set has one.
inline int VariantTarget909(Voice909 v, int target) { return IsPcmVoice909(v) ? 1 : target; }
inline double HitSeconds909(Voice909 v) { return IsPcmVoice909(v) ? 6.0 : 0.35; }

inline const char* VoiceName909(Voice909 v)
{
  static const char* const n[] = {"bd", "sd", "lt", "mt", "ht", "hc", "cr", "ri", "hh", "ho"};
  return n[static_cast<int>(v)];
}
inline bool VoiceFromName909(const char* s, Voice909& v)
{
  for (int i = 0; i < static_cast<int>(Voice909::kCount); ++i)
    if (std::strcmp(s, VoiceName909(static_cast<Voice909>(i))) == 0) { v = static_cast<Voice909>(i); return true; }
  return false;
}

// DAC code of the accent bus (Nava firmware: code x 32 mV, 0..127 = 0..4.064 V).
constexpr int kMaxAccentCode909 = 127;
inline double AccentVolts909(int code) { return 0.032 * std::clamp(code, 0, kMaxAccentCode909); }
inline int AccentCode909(double volts) { return std::clamp(static_cast<int>(std::lround(volts / 0.032)), 0, kMaxAccentCode909); }

// PCM voices: accent input of the models. On the Nava board the accent nets of these voices are channels of the 4051 multiplexers without a hold capacitor, selected for 5 us before the trigger; in the NGSpice
// simulation of that drive the node is open while the voice sounds and the output is the same for every DAC value (references at 0.98 V and 5 V). The velocity therefore has no effect on these voices. The firmware
// assumes a sample-and-hold on these nets; the schematic has none.
// The models keep the open node behind a 1 Gohm source at this value; its remaining influence on the output is below -85 dB.
constexpr double kPcmAccentInputVolts909 = 5.0;

// Accent values of the Nava firmware. A sequencer step writes the DAC code of its instrument (normal 25, strong 50), plus 4 x totalAcc (0..13) on a step of the Total Accent row: at most 102.
// MIDI input writes the velocity as the DAC code.
constexpr int kNormalCode909 = 25, kStrongCode909 = 50, kTotalAccSteps909 = 13;
inline int TotalAccSteps909(double amount01) { return static_cast<int>(std::lround(std::clamp(amount01, 0.0, 1.0) * kTotalAccSteps909)); }
inline int TotalAccentAdd909(int steps) { return 4 * std::clamp(steps, 0, kTotalAccSteps909); }
// Instrument accent of a note: +25 codes on top of the step value, Total Accent on top of that (strong: the note carries the accent).
struct TotalAccent909 { int add = 0; bool dacDirect = false; bool strong = false; };   // add: Total Accent; dacDirect: MIDI input, the velocity is the code
inline TotalAccent909& NextTotalAccent909() { static thread_local TotalAccent909 t; return t; }   // per audio thread (several plugin instances)
inline int HitCode909(double velocity01, const TotalAccent909& t)
{
  if (t.dacDirect) return static_cast<int>(std::lround(std::clamp(velocity01, 0.0, 1.0) * kMaxAccentCode909));
  return (t.strong ? kStrongCode909 : kNormalCode909) + t.add;
}

// Note velocity in the pattern: velocity 100 is the step value, the level follows the velocity, and the accents add on top of it along the level curve of the circuit. No set of its own is baked for this:
// the hit plays the set of HitCode909 with the gain below. Curve: RMS 0-150 ms in dB against code 25, NGSpice, pots at nominal.
enum class LevelCurve909 : int { Bd = 0, Sd, Lt, Mt, Ht, Hc, Rm };
inline double LevelOfCode909(LevelCurve909 curve, double code)
{
  static constexpr int kCodes[] = { 12, 16, 20, 25, 32, 40, 50, 65, 77, 90, 102, 109, 115, 127 };
  static constexpr double kDb[7][14] = {
    { -13.1, -7.0, -3.2, 0.0, 3.1, 5.4, 7.6, 10.1, 11.7, 13.2, 14.3, 15.0, 15.5, 16.4 },   // BD
    { -13.2, -6.2, -2.7, 0.0, 2.4, 4.1, 5.7, 7.3, 8.3, 9.1, 9.9, 10.2, 10.5, 11.1 },       // SD
    { -10.6, -6.0, -2.8, 0.0, 2.9, 5.3, 7.7, 10.3, 12.0, 13.5, 14.7, 15.4, 15.9, 16.8 },   // LT
    { -10.1, -5.7, -2.7, 0.0, 2.8, 5.2, 7.5, 10.2, 11.8, 13.3, 14.5, 15.2, 15.7, 16.6 },   // MT
    { -10.2, -5.7, -2.7, 0.0, 2.8, 5.2, 7.5, 10.2, 11.8, 13.4, 14.6, 15.2, 15.7, 16.7 },   // HT
    { -3.6, -2.3, -1.3, 0.0, 1.5, 2.9, 4.4, 6.3, 7.5, 8.8, 9.7, 10.3, 10.7, 11.0 },        // HC
    { -9.1, -5.1, -2.4, 0.0, 2.5, 4.6, 6.6, 8.9, 10.3, 11.5, 12.5, 13.0, 13.4, 14.2 } };   // Rim
  constexpr int kN = 14;
  const double* db = kDb[static_cast<int>(curve)];
  int i = 1;
  while (i < kN - 1 && code > kCodes[i]) ++i;
  const double x = std::clamp((code - kCodes[i - 1]) / static_cast<double>(kCodes[i] - kCodes[i - 1]), 0.0, 1.0);
  return db[i - 1] + x * (db[i] - db[i - 1]);
}
// The code (12 and up, fractional) whose level is db; below the curve's level at code 12 it stays 12.
inline double CodeOfLevel909(LevelCurve909 curve, double db)
{
  double lo = 12.0, hi = 127.0;
  for (int n = 0; n < 24; ++n) { const double mid = 0.5 * (lo + hi); if (LevelOfCode909(curve, mid) < db) lo = mid; else hi = mid; }
  return 0.5 * (lo + hi);
}
// Linear gain on the set of HitCode909 for a note of this velocity (1 at velocity 100; MIDI input: always 1, the velocity is the code).
inline double VelocityGain909(LevelCurve909 curve, double velocity01, const TotalAccent909& t)
{
  if (t.dacDirect) return 1.0;
  const double v = std::max(1.0, std::clamp(velocity01, 0.0, 1.0) * 127.0) / 100.0;
  const int offset = (t.strong ? kStrongCode909 - kNormalCode909 : 0) + t.add;
  if (offset == 0) return v;
  const double want = 20.0 * std::log10(v), lowest = LevelOfCode909(curve, 12.0);
  const double base = CodeOfLevel909(curve, want);
  const double under = std::min(0.0, want - lowest);   // below the floor code the level goes on with the velocity
  const double db = LevelOfCode909(curve, std::min(base + offset, 127.0)) - LevelOfCode909(curve, std::min(kNormalCode909 + offset, kMaxAccentCode909)) + under;
  return std::pow(10.0, db / 20.0);
}
// The PCM voices have no accent input and no level curve.
inline double VelocityGain909(Voice909 v, double velocity01, const TotalAccent909& t)
{
  return IsPcmVoice909(v) ? 1.0 : VelocityGain909(static_cast<LevelCurve909>(static_cast<int>(v)), velocity01, t);
}

// Anchors whose models exist (accent 0.8, 1.6, 2.4, 3.2, 4.064 V as codes 25, 50, 75, 100, 127).
constexpr int kAnchors909[] = {25, 50, 75, 100, 127};
constexpr int kAnchorCount909 = 5;

// Lowest code from which the blend of the two neighbouring anchors is validated (-30 dB rule against the engine, 5 us noise source).
inline int BlendMinCode909(Voice909 v)
{
  switch (v)
  {
    case Voice909::Lt:
    case Voice909::Hc: return 25;   // checked at the midpoint 1.2 V between the anchors 0.8 and 1.6 V
    default: return 50;               // BD, SD, MT, HT: the blend is not accurate enough at 1.2 V
  }
}

enum class AccentKind909 { Exact, Blend, Unvalidated };
struct AccentPlan909
{
  AccentKind909 kind = AccentKind909::Unvalidated;
  int loAnchor = 0, hiAnchor = 0;   // anchor codes; equal for Exact
  double weightHi = 0.0;            // Blend: output = (1 - w) y(lo) + w y(hi), w linear in the accent voltage
};

inline AccentPlan909 PlanAccent909(Voice909 v, int code)
{
  AccentPlan909 p;
  code = std::clamp(code, 0, kMaxAccentCode909);
  if (IsPcmVoice909(v))   // the output of these voices does not depend on the code: every code from the lowest anchor up is an exact run
  {
    if (code >= kAnchors909[0]) { p.kind = AccentKind909::Exact; p.loAnchor = p.hiAnchor = code; }
    return p;
  }
  for (int i = 0; i < kAnchorCount909; ++i)
    if (kAnchors909[i] == code) { p.kind = AccentKind909::Exact; p.loAnchor = p.hiAnchor = code; return p; }
  if (code < kAnchors909[0] || code < BlendMinCode909(v)) return p;   // below the lowest anchor or outside the validated range
  int i = 0;
  while (i + 1 < kAnchorCount909 - 1 && code > kAnchors909[i + 1]) ++i;
  p.kind = AccentKind909::Blend; p.loAnchor = kAnchors909[i]; p.hiAnchor = kAnchors909[i + 1];
  p.weightHi = static_cast<double>(code - p.loAnchor) / static_cast<double>(p.hiAnchor - p.loAnchor);
  return p;
}

// The runs of the anchor models for an accent code: 1 (exact anchor), 2 (blend of the neighbour anchors with weights summing to 1) or 0
// when the accent is not validated. There is no other way to obtain a blend weight.
struct AccentRun909 { int anchorCode = 0; double weight = 0.0; };
inline int AccentRuns909(Voice909 v, int code, AccentRun909 out[2])
{
  const AccentPlan909 p = PlanAccent909(v, code);
  if (p.kind == AccentKind909::Exact) { out[0] = { p.loAnchor, 1.0 }; return 1; }
  if (p.kind == AccentKind909::Blend) { out[0] = { p.loAnchor, 1.0 - p.weightHi }; out[1] = { p.hiAnchor, p.weightHi }; return 2; }
  return 0;
}

// Cache identity of a baked 909 set: voice, quantised knob state (opaque 64 bit), accent code and noise path. The variant files of a set are
// "<BaseName>_v<k>.f32" like every other set; k selects the noise seed of the variant (seed = k), so the seed is part of the file name.
enum class NoisePath909 : int { Reference5us = 0, Fast20us = 1 };

// The cache of these voices is baked by the complete circuit (909CircuitRunner.h, 909CircuitBake.h): BD, SD, LT, MT, HT, HC with the 5 us noise path.
inline bool CircuitCovers909(Voice909 v, NoisePath909 n)
{
  return n == NoisePath909::Reference5us && (v == Voice909::Bd || v == Voice909::Sd || v == Voice909::Lt || v == Voice909::Mt || v == Voice909::Ht || v == Voice909::Hc);
}

// The model runs a bake performs for an accent code: the circuit renders every DAC code itself (one run), the other voices and noise paths take the anchor runs.
inline int BakeRuns909(Voice909 v, NoisePath909 n, int code, AccentRun909 out[2])
{
  if (!CircuitCovers909(v, n)) return AccentRuns909(v, code, out);
  out[0] = { std::clamp(code, 0, kMaxAccentCode909), 1.0 };
  return 1;
}


struct SetKey909
{
  Voice909 voice = Voice909::Bd;
  uint64_t params = 0;   // quantised knob state of the voice
  int accentCode = 0;
  NoisePath909 noise = NoisePath909::Reference5us;
  int sampleRateHz = 48000;                 // rate of the baked samples (the cache is rate specific)
  bool operator==(const SetKey909& o) const { return voice == o.voice && params == o.params && accentCode == o.accentCode && noise == o.noise && sampleRateHz == o.sampleRateHz; }
};

inline std::string SetBaseName909(const SetKey909& k)
{
  char b[128];
  std::snprintf(b, sizeof b, "909_%s_p%016llx_c%03d_n%d_sr%d", VoiceName909(k.voice), static_cast<unsigned long long>(k.params), std::clamp(k.accentCode, 0, kMaxAccentCode909), static_cast<int>(k.noise), k.sampleRateHz);
  return b;
}

inline bool DecodeSetBaseName909(const std::string& name, SetKey909& k)
{
  char vb[8] = {0}; unsigned long long p = 0; int c = 0, n = 0, sr = 0;
  if (std::sscanf(name.c_str(), "909_%2[a-z]_p%16llx_c%3d_n%d_sr%d", vb, &p, &c, &n, &sr) != 5) return false;
  Voice909 v;
  if (!VoiceFromName909(vb, v) || c < 0 || c > kMaxAccentCode909 || (n != 0 && n != 1)) return false;
  SetKey909 t; t.voice = v; t.params = p; t.accentCode = c; t.noise = static_cast<NoisePath909>(n); t.sampleRateHz = sr;
  if (SetBaseName909(t) != name) return false;   // the name must be exactly what the key spells
  k = t; return true;
}

// Noise seed of variant k (1-based file index _v<k>): the engine source has index 2 and the seed offset is the variant number.
inline uint64_t NoiseSeed909(int variantIndex) { return static_cast<uint64_t>(std::max(variantIndex, 1)); }
// Position of variant k in the shared noise stream of the circuit (knots of 5 us): the same for every voice and pot state, so the variants k of all voices are hits triggered at the same time in one circuit. The spacing (0.5 s) exceeds the length of a hit with its 50 ms lead.
inline uint64_t StreamKnot909(int variantIndex) { return 3000000ULL + 100000ULL * static_cast<uint64_t>(std::max(variantIndex, 1) - 1); }

}  // namespace dgg
