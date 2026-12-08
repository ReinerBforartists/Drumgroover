// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
#pragma once
// =========================================
// HiHat808Voice -- cache playback; the fast model (808HhFast.h) is the baker.
//
// The open and the closed hat of the HH sheet are played from the variant pool (baked renders, one buffer per (pool, decay, level, pitch) key, several random bank phases per key).
// When no buffer exists (a knob was just moved), the voice synthesises the hit itself with the fast model (oscillator bank + BP2 exact, envelope generator, reduced Newton core, linear output stage);
// a plugin voice (cacheOnly) additionally reports the miss so the key gets baked. That is also the path the baker (DrumGroover.cpp::EnqueueHiHatSet) renders with, and what the diagnostic tools hear.
//
// Velocity is a linear gain on the (full-accent) render, as in the cache files.
//
// One circuit per family: the plugin retires the sounding hits of a family when it is triggered again. In the circuit the new trigger takes the envelope over (NGSpice: from 0.5 ms after the second trigger the
// double hit equals the second hit alone within 0.2 % of its peak), so the old hit must not ring on beside the new one. The 0.5 ms fade of the old hit is a digital measure against a click, not circuit behaviour.
// =========================================

#include "DrumVoice.h"
#include "808HhFast.h"
#include "808VariantPools.h"
#include "808CacheMiss.h"
#include "BiquadFilter.h"
#include <cmath>
#include <algorithm>
#include <vector>
#include <memory>
#include <cstdint>
#include <cstdio>
#include <string>
#include "808MixBus.h"

namespace dgg {

class HiHat808Voice final : public DrumVoice
{
public:
  // Model volt -> sample gain of the metal path: the common jack factor with the mixing weight of the OH / CH channel (15k / 8.2k).
  static constexpr double kVoltToSample = dgg::kJackVoltToSample * dgg::kMixWeightWide;
  enum class Articulation { Metal, Pedal };
  enum class CircuitFamily { Open, Closed };
  CircuitFamily circuitFamily = CircuitFamily::Open;

  // VR7/VR8 LEVEL knobs, 0..1 (real rheostat of the output stage over 100 kOhm). One knob per family (the OH LEVEL / CH LEVEL pots).
  double levelKnob01 = 0.5; // the pot at its reference position
  // VR3 -- real OH decay knob, 0..1. No effect on Closed (real hardware has no Closed decay knob either).
  double decayKnob01 = 0.5;
  // Purely digital transposition of the six bank oscillators, shared with Ride/Crash. 1.0 = unchanged.
  double pitchRatio = 1.0;

  // Pedal: a filtered-noise chick, not part of the HH sheet
  double pedalFreqHz = 900.0, pedalQ = 1.5, pedalDecaySec = 0.05, pedalLevel = 0.4;

  // Variant pool: highest priority in Trigger().
  bool diagUseVariantPool = false;
  // Plugin playback voices: a miss is counted (dgg::CacheMissSeq()) so the key gets baked; the hit itself is synthesised live.
  bool cacheOnly = false;
  // The render of the hit (unscaled, DC blocked) is appended here while the voice synthesises (the baker's tap).
  std::vector<float>* tapVariantBake = nullptr;

  // Which of the 6 HiHat pools (ClosedEdge/TightEdge/OpenEdge0/OpenEdge4/ClosedTip/TightTip) this voice belongs to -- part of the cache key.
  int variantPoolArticulationId = 0;

  HiHat808Voice()
  {
    static uint32_t sSeed = 0x2545F491u; sSeed = sSeed * 1664525u + 1013904223u; mRng = sSeed | 1u;   // every voice has its own bank phases
  }

  // The bank of a baked render has been running this long before the hit: every variant of a key gets its own bank phase (the baker passes a different value per variant).
  void WarmupFreeRunningOscillatorsForBake(double seconds) { mWarmupSec = seconds; }

  // pitchRatio is part of THIS key: the variant pool never blends between keys. articulationId: the pool index (0-5), so pools of the same family and equal knobs still bake independently.
  static dgg::VariantKey128808 MakeVariantPoolKey(int familyKey, int articulationId, double decay01, double levelKnob01, double pitchRatio, double sampleRateHz, int accentStep = 0)
  {
    dgg::VariantKey128808 key;
    uint64_t lo = (uint64_t)(familyKey & 0xF);
    lo = (lo << 4) | (uint64_t)(articulationId & 0xF);
    lo = (lo << 12) | QuantizeVariantKnob01(decay01);
    lo = (lo << 12) | QuantizeVariantKnob01(levelKnob01);
    lo = (lo << 12) | QuantizeVariantPitch(pitchRatio);
    key.lo = lo;
    key.hi = dgg::PackKeyHi(sampleRateHz, accentStep);
    return key;
  }

  // The quantized settings a key stands for -- the exact inverse of MakeVariantPoolKey().
  struct VariantPoolParams { int familyKey, poolIndex; double decay, level, pitch, sampleRateHz; int accentStep; };
  static VariantPoolParams DecodeVariantPoolKey(const dgg::VariantKey128808& key)
  {
    VariantPoolParams p;
    p.pitch = dgg::DequantizeVariant(key.lo & 0xFFF);
    p.level = dgg::DequantizeVariant((key.lo >> 12) & 0xFFF);
    p.decay = dgg::DequantizeVariant((key.lo >> 24) & 0xFFF);
    p.poolIndex = (int)((key.lo >> 36) & 0xF);
    p.familyKey = (int)((key.lo >> 40) & 0xF);
    p.sampleRateHz = dgg::KeyHiSampleRate(key.hi);
    p.accentStep = dgg::KeyHiAccentStep(key.hi);
    return p;
  }

  // Cache file base name for a key, e.g. "HiHat_OpenEdge0_decay85_level100_pitch100_sr44100" (knobs in hundredths).
  static std::string VariantPoolBaseName(const dgg::VariantKey128808& key)
  {
    static const char* kPoolNames[6] = { "ClosedEdge", "TightEdge", "OpenEdge0", "OpenEdge4", "ClosedTip", "TightTip" };
    const VariantPoolParams p = DecodeVariantPoolKey(key);
    char buf[160], acc[16] = "";
    if (p.accentStep > 0) std::snprintf(acc, sizeof(acc), "_acc%d", p.accentStep * 100 / dgg::kAccentStepsPerUnit);   // accented set: the Accent amount in percent; no suffix = the normal set
    std::snprintf(buf, sizeof(buf), "HiHat_%s_decay%d_level%d_pitch%d_sr%d%s",
      kPoolNames[std::clamp(p.poolIndex, 0, 5)], (int)std::llround(p.decay * 100.0),
      (int)std::llround(p.level * 100.0), (int)std::llround(p.pitch * 100.0), (int)std::llround(p.sampleRateHz), acc);
    return buf;
  }

  // family as int for the cache / library keys (0=Open, 1=Closed)
  static int FamilyKey(CircuitFamily f) { return f == CircuitFamily::Open ? 0 : 1; }

  // Allocates the fast-model chains (about 100 kB) so the first live hit does no allocation on the audio thread; call from the init thread after SetSampleRate().
  void PrepareLive() { EnsureChains(); OpenEnvelopes(); }

  void SetSampleRate(double sr) override
  {
    const bool hadChains = (bool)mOpen;
    DrumVoice::SetSampleRate(sr);
    mOpen.reset(); mClosed.reset();   // rebuilt for the new rate
    if (hadChains) EnsureChains();
  }

  void Trigger(double velocity01) override { Trigger(velocity01, Articulation::Metal); }

  // Accent of the NEXT Trigger(), 0..1 of the 808 trigger range (0 = the normal note, 4.09 V, the calibrated reference every cached variant is baked at; 1 = 14 V). The velocity is only the loudness.
  // An accented hit plays from its own set of the variant pool (key with the Accent amount in steps of 1 %), baked on demand; until a variant exists it is synthesised live with the accent voltage on the accent stage of the envelope generator.
  void SetAccent(double accent01) override { mAccent = std::clamp(accent01, 0.0, 1.0); }

  // Seconds since the last hit of the closed circuit, for the NEXT Trigger() of an open voice: a recent closed hit still chokes the new open one (kAfterClosed).
  void SetClosedAge(double sec) { mClosedAge = sec; }

  void Trigger(double velocity01, Articulation art)
  {
    const double closedAge = mClosedAge; mClosedAge = kNoClosedHit;
    mAfterClosed = circuitFamily == CircuitFamily::Open && art == Articulation::Metal && closedAge < kAfterClosedGapMs[kAfterClosedRows - 1] * 1e-3;
    if (mAfterClosed) SetAfterClosedCurve(1000.0 * closedAge);
    mVelocity = velocity01;
    mActive = true;
    mArt = art;
    mRetireSteps = -1;

    if (art == Articulation::Pedal)
    {
      mPedalFilter.SetBandpass(pedalFreqHz, pedalQ, mSampleRate);
      mPedalFilter.Reset();
      mElapsed = 0.0;
      return;
    }

    mQuietStreakSamples = 0; mPeakSinceTrigger = 0.0; mElapsed = 0.0;
    mCachePlayback.reset();
    mCachePlaybackPos = 0.0;
    mCachePlaybackIsPrePitched = false;
    mSynthesising = false; mChoking = false;
    // Variant pool first: each variant is baked at its own real pitch, so no resampling at playback.
    const int accentStep = dgg::QuantizeAccentStep(mAccent);   // 0 = a normal hit
    if (diagUseVariantPool)
    {
      const dgg::VariantKey128808 variantKey = MakeVariantPoolKey(FamilyKey(circuitFamily), variantPoolArticulationId, decayKnob01, levelKnob01, pitchRatio, mSampleRate, accentStep);
      mCachePlayback = dgg::HiHatVariantPool808::Instance().GetRandom(variantKey);
      if (mCachePlayback) mCachePlaybackIsPrePitched = true;
    }
    // A miss is reported (the plugin bakes the key: the normal set at once, an accented set on demand); this hit is synthesised live with the fast model.
    // While a set is only partly baked, GetRandom() plays one of the variants that exist.
    if (cacheOnly && !mCachePlayback) (accentStep > 0 ? dgg::CacheMissAccentSeq() : dgg::CacheMissSeq()).fetch_add(1, std::memory_order_relaxed);
    if (!mCachePlayback) StartSynthesis();
  }

  void Process(double* out, int nFrames) override
  {
    if (!mActive) return;
    const double dt = 1.0 / mSampleRate;

    if (mArt == Articulation::Pedal)
    {
      for (int i = 0; i < nFrames; i++)
      {
        if (mElapsed > pedalDecaySec) { mActive = false; break; }
        const double amp = ExpRamp(pedalLevel, 0.001, mElapsed, pedalDecaySec);
        out[i] += mPedalFilter.Process(mNoise.Next()) * amp * mVelocity;
        mElapsed += dt;
      }
      return;
    }

    for (int i = 0; i < nFrames; i++)
    {
      double acOut;
      if (mCachePlayback)
      {
        // Pitch resampling: reference-library buffers are baked at pitch 1.0, the read head runs with pitchRatio; variant buffers are already at the real pitch (1:1).
        const size_t i0 = (size_t)mCachePlaybackPos;
        if (i0 >= mCachePlayback->size()) { mActive = false; break; }
        const double frac = mCachePlaybackPos - (double)i0;
        const double s0 = (double)(*mCachePlayback)[i0];
        const size_t i1 = i0 + 1;
        const double s1 = (i1 < mCachePlayback->size()) ? (double)(*mCachePlayback)[i1] : 0.0;
        acOut = s0 + frac * (s1 - s0);
        mCachePlaybackPos += mCachePlaybackIsPrePitched ? 1.0 : pitchRatio;
      }
      else
      {
        acOut = SynthStep();
        // UNSCALED (before the velocity gain) so the render serves every velocity
        if (tapVariantBake) tapVariantBake->push_back((float)acOut);
      }
      if (mChoking)
      {
        const double ms = 1000.0 * (double)mChokeSamples++ / mSampleRate;
        while (mChokeSegment + 2 < kChokePoints && ms > kChokeCurve[mChokeSegment + 1][0]) ++mChokeSegment;
        const double* a = kChokeCurve[mChokeSegment]; const double* b = kChokeCurve[mChokeSegment + 1];
        const double db = a[1] + (b[1] - a[1]) * (ms - a[0]) / (b[0] - a[0]);   // beyond the last point the last slope goes on
        if (db < kChokeFloorDb) { mActive = false; break; }
        acOut *= std::pow(10.0, db / 20.0);
      }

      if (mAfterClosed)
      {
        const double ms = 1000.0 * (double)mAfterSamples++ / mSampleRate;
        while (mAfterSegment + 2 < kChokePoints && ms > kChokeCurve[mAfterSegment + 1][0]) ++mAfterSegment;
        const double t0 = kChokeCurve[mAfterSegment][0], t1 = kChokeCurve[mAfterSegment + 1][0], w = std::min(1.0, (ms - t0) / (t1 - t0));   // holds beyond the last point
        acOut *= std::pow(10.0, (mAfterDb[mAfterSegment] + w * (mAfterDb[mAfterSegment + 1] - mAfterDb[mAfterSegment])) / 20.0);
      }

      double g = mVelocity;
      if (mRetireSteps >= 0)
      {
        if (mRetireSteps == 0) { mActive = false; break; }
        g *= (double)mRetireSteps-- / (double)(mRetireLength + 1);
      }
      out[i] += acOut * kVoltToSample * g;
      mElapsed += dt;

      if (!SilenceEarlyExitCheck(acOut)) continue;
      break;
    }
  }

  bool IsActive() const override { return mActive; }

  // Envelope of the open hat (model values) over accent, decay and time, so that the question costs nothing on the audio thread. Built once (some 100 ms) by PrepareLive() on the init thread.
  struct OpenEnvTable
  {
    static constexpr int kAcc = 11, kDec = 9, kT = 48;
    static constexpr double kFirstSec = 6e-3, kLastSec = 3.0;
    float v[kAcc][kDec][kT], peak[kAcc][kDec];
    static double Time(int i) { return kFirstSec * std::pow(kLastSec / kFirstSec, (double)i / (kT - 1)); }
    OpenEnvTable()
    {
      for (int a = 0; a < kAcc; ++a)
        for (int d = 0; d < kDec; ++d)
        {
          const double volt = hhenv::Env::AccentVolt((double)a / (kAcc - 1)), decay = (double)d / (kDec - 1);
          hhenv::Env p; p.Trigger(hhenv::Env::Open, volt, decay);
          double m = 0.0; for (double t : {0.5e-3, 1e-3, 2e-3, 2.5e-3, 3e-3, 4e-3, 6e-3}) m = std::max(m, p.Value(t));
          peak[a][d] = (float)m;
          hhenv::Env e; e.Trigger(hhenv::Env::Open, volt, decay);
          for (int i = 0; i < kT; ++i) v[a][d][i] = (float)e.Value(Time(i));
        }
    }
    static void Cell(double x01, int n, int& i, double& w) { const double u = std::clamp(x01, 0.0, 1.0) * (n - 1); i = std::min((int)u, n - 2); w = u - i; }
    double Peak(double acc01, double dec01) const
    {
      int a, d; double wa, wd; Cell(acc01, kAcc, a, wa); Cell(dec01, kDec, d, wd);
      return (1 - wa) * ((1 - wd) * peak[a][d] + wd * peak[a][d + 1]) + wa * ((1 - wd) * peak[a + 1][d] + wd * peak[a + 1][d + 1]);
    }
    double At(double acc01, double dec01, double sec) const
    {
      if (sec >= kLastSec) return 0.0;
      int a, d, i; double wa, wd, wt; Cell(acc01, kAcc, a, wa); Cell(dec01, kDec, d, wd); Cell(std::log(sec / kFirstSec) / std::log(kLastSec / kFirstSec), kT, i, wt);
      auto at = [&](int x, int y) { return (1 - wt) * v[x][y][i] + wt * v[x][y][i + 1]; };
      return (1 - wa) * ((1 - wd) * at(a, d) + wd * at(a, d + 1)) + wa * ((1 - wd) * at(a + 1, d) + wd * at(a + 1, d + 1));
    }
  };
  static const OpenEnvTable& OpenEnvelopes() { static const OpenEnvTable t; return t; }

  // Open hat: a hit with less accent than the one sounding does nothing in the circuit while the envelope capacitor still stands higher than that hit would charge it (NGSpice, 14 V then 4.09 V after 50 ms:
  // the double hit equals the first hit alone within 0.02 %). Asked before the new hit is triggered; the envelope voltages come from the envelope model.
  bool Outlasts(double newAccent01) const
  {
    if (!mActive || mChoking || mRetireSteps >= 0 || mArt != Articulation::Metal || circuitFamily != CircuitFamily::Open || std::clamp(newAccent01, 0.0, 1.0) >= mAccent - 1e-9) return false;
    const double decay = std::clamp(decayKnob01, 0.0, 1.0);
    const OpenEnvTable& tab = OpenEnvelopes();
    return tab.At(mAccent, decay, std::max(mElapsed, OpenEnvTable::kFirstSec)) >= tab.Peak(newAccent01, decay);
  }

  // The same circuit is triggered again (this hit is taken over by a newer one of its family): fade out within kRetireSec and end (0.5 ms: level of the first half millisecond within +1.2 / -0.3 dB of NGSpice; 1 ms was up to +2.5 dB, none -2.3 dB). Pedal hits are not part of the HH sheet and ring on.
  void Retire()
  {
    if (!mActive || mArt != Articulation::Metal || mRetireSteps >= 0) return;
    mRetireLength = std::max(1L, (long)std::llround(kRetireSec * mSampleRate)); mRetireSteps = mRetireLength;
  }

  // Cross-voice choke (VoicePool::ChokeAll(), a closed-hat note triggers). The ringing hit, synthesised or from a buffer, gets the level course of the choked circuit: NGSpice, open hat with a closed hit
  // 50 ms later re the open hat alone (kChokeCurve).
  void Choke()
  {
    if (circuitFamily != CircuitFamily::Open || mArt != Articulation::Metal || !mActive) return;
    if (mChoking) return;
    mChoking = true; mChokeSamples = 0; mChokeSegment = 0;
  }

private:
  static constexpr int kChokePoints = 10;
  // {ms after the closed hit, level of the choked open hat re the unchoked one in dB}; below kChokeFloorDb the voice ends
  static constexpr double kChokeCurve[kChokePoints][2] = {{0.0, 0.0}, {1.5, -0.15}, {6.5, -0.98}, {15.0, -2.33}, {30.0, -4.86}, {60.0, -11.17}, {115.0, -19.99}, {200.0, -24.30}, {325.0, -34.81}, {400.0, -41.1}};
  static constexpr double kChokeFloorDb = -50.0;

  // Open hat triggered shortly after a closed hit: level re the open hat alone in dB, NGSpice (choh sequences), per gap since the closed hit (rows) at the times of kChokeCurve; linear between the gaps,
  // gaps below the first row use it, from the last row on nothing is left. Measured at the nominal decay and the normal accent.
  static constexpr int kAfterClosedRows = 6;
  static constexpr double kAfterClosedGapMs[kAfterClosedRows] = {1.0, 10.0, 25.0, 50.0, 70.0, 100.0};
  static constexpr double kAfterClosedDb[kAfterClosedRows][kChokePoints] = {
    {0.0, -0.04, -0.72, -1.93, -4.56, -11.07, -17.97, -19.81, -27.34, -31.86},
    {0.0, -0.03, -0.62, -2.14, -4.56, -10.67, -13.90, -15.24, -20.61, -23.83},
    {0.0, -0.05, -0.60, -1.93, -4.52, -8.62, -8.90, -9.82, -12.82, -14.63},
    {0.0, -0.01, -0.76, -2.07, -3.00, -3.09, -3.16, -3.46, -4.36, -4.89},
    {0.0, -0.03, -0.14, -0.21, -0.24, -0.24, -0.25, -0.27, -0.33, -0.36},
    {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0}};
  static constexpr double kNoClosedHit = 1e9;
  void SetAfterClosedCurve(double gapMs)
  {
    int r = 0; while (r + 2 < kAfterClosedRows && gapMs > kAfterClosedGapMs[r + 1]) ++r;
    const double w = std::clamp((gapMs - kAfterClosedGapMs[r]) / (kAfterClosedGapMs[r + 1] - kAfterClosedGapMs[r]), 0.0, 1.0);
    for (int i = 0; i < kChokePoints; ++i) mAfterDb[i] = kAfterClosedDb[r][i] + w * (kAfterClosedDb[r + 1][i] - kAfterClosedDb[r][i]);
    mAfterSamples = 0; mAfterSegment = 0;
  }
  static constexpr double kRetireSec = 0.0005;
  static constexpr double kPrerollSec = 0.4;                       // the BP2 runs this long from rest before the hit
  static constexpr double kDcBlockR = 0.9995;                       // DC blocker (the rectified signal shifts the coupling capacitors), ~4 Hz corner
  static constexpr double kSilenceFloorRel = 1.0e-4;
  static constexpr double kSilenceFloorAbs = 1.0e-5;
  static constexpr double kSilenceHoldSec = 0.15;

  // The chains exist only for a voice that synthesises (bake voices, live hits on a cache miss).
  void EnsureChains()
  {
    if (mOpen) return;
    mOpen = std::make_unique<hhfast::HhChain<true>>(); mOpen->Configure(mSampleRate);
    mClosed = std::make_unique<hhfast::HhChain<false>>(); mClosed->Configure(mSampleRate);
  }

  // Bank offset of a synthesised hit: the baker's warm-up value, or a pseudo-random phase for a hit synthesised outside the baker.
  void StartSynthesis()
  {
    mSynthesising = true;
    EnsureChains();
    double extra = mWarmupSec;
    if (extra <= 0.0) { mRng ^= mRng << 13; mRng ^= mRng >> 17; mRng ^= mRng << 5; extra = 2.0 * (double)mRng / 4294967296.0; }
    const double level = std::min(1.0, std::max(0.0, levelKnob01)), decay = std::min(1.0, std::max(0.0, decayKnob01));
    const double offset = kPrerollSec + extra;
    if (circuitFamily == CircuitFamily::Open) { mOpen->SetLevel(level); mOpen->Trigger(hhenv::Env::AccentVolt(mAccent), decay, pitchRatio, offset, kPrerollSec); }
    else { mClosed->SetLevel(level); mClosed->Trigger(hhenv::Env::AccentVolt(mAccent), 0.5, pitchRatio, offset, kPrerollSec); }
    mOutX1 = mOutY1 = 0.0;
  }

  double SynthStep()
  {
    const double raw = circuitFamily == CircuitFamily::Open ? mOpen->Process() : mClosed->Process();
    const double ac = raw - mOutX1 + kDcBlockR * mOutY1; mOutX1 = raw; mOutY1 = ac;
    if (!(circuitFamily == CircuitFamily::Open ? mOpen->Active() : mClosed->Active())) mActive = false;
    return ac;
  }

  // Silence cutoff: a purely relative floor degenerates once the peak itself is at the numerical noise floor, so the larger of a relative and an absolute floor counts.
  bool SilenceEarlyExitCheck(double outSample)
  {
    mPeakSinceTrigger = std::max(mPeakSinceTrigger, std::abs(outSample));
    const double floor = std::max(mPeakSinceTrigger * kSilenceFloorRel, kSilenceFloorAbs);
    if (std::abs(outSample) >= floor) { mQuietStreakSamples = 0; return false; }
    if (++mQuietStreakSamples < (int)(kSilenceHoldSec * mSampleRate)) return false;
    mActive = false;
    return true;
  }

  std::shared_ptr<const std::vector<float>> mCachePlayback;
  double mCachePlaybackPos = 0.0;
  bool mCachePlaybackIsPrePitched = false;
  bool mSynthesising = false;
  long mRetireSteps = -1, mRetireLength = 48;
  bool mChoking = false; long mChokeSamples = 0; int mChokeSegment = 0;
  double mClosedAge = kNoClosedHit, mAfterDb[kChokePoints] = {};
  bool mAfterClosed = false; long mAfterSamples = 0; int mAfterSegment = 0;

  std::unique_ptr<hhfast::HhChain<true>> mOpen;
  std::unique_ptr<hhfast::HhChain<false>> mClosed;
  double mOutX1 = 0.0, mOutY1 = 0.0, mWarmupSec = 0.0;
  uint32_t mRng = 0x2545F491u;
  int mQuietStreakSamples = 0;
  double mPeakSinceTrigger = 0.0;

  BiquadFilter mPedalFilter;
  WhiteNoise mNoise;
  Articulation mArt = Articulation::Metal;
  double mElapsed = 0.0;
  double mVelocity = 0.0;
  double mAccent = 0.0;
  bool mActive = false;
};

}  // namespace dgg
