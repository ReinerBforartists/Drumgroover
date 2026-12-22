// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

namespace dgg {

// VoicePool holds up to N simultaneously sounding instances of a DrumVoice
// subclass. It automatically selects a free voice on each Trigger(); if all
// are active, the oldest voice is stolen (standard polyphonic voice stealing).
// Polyphony can be changed at runtime via SetPolyphony() (1..N) without
// allocation in the audio thread; voices beyond the current polyphony limit
// are never triggered and not processed.
//
// Choke behaviour (e.g. a closed hi-hat cutting the open one, a cymbal mute cutting the crash) is done by the
// owner via ChokeAll() on the pool to be cut.
template <typename VoiceT, int N>
class VoicePool
{
public:
  VoicePool() { mGain.fill(1.0); }

  void SetSampleRate(double sr)
  {
    mSampleRate = sr; mHasHit = false;
    for (auto& v : mVoices) v.SetSampleRate(sr);
  }

  // Polyphony range: [1, N]. Atomic because SetPolyphony() is called from the
  // UI thread while Trigger()/Process() run in the audio thread.
  void SetPolyphony(int n)
  {
    mPolyphony.store(n < 1 ? 1 : (n > N ? N : n), std::memory_order_relaxed);
  }

  int GetPolyphony() const { return mPolyphony.load(std::memory_order_relaxed); }

  // Linear output gain of the NEXT Trigger() (the voice that call picks); applied to that voice's whole output, independent of the velocity.
  // Resets to 1.0 after the trigger.
  void SetNextGain(double g) { mNextGain = g; }

  // Accent of the NEXT Trigger() (see DrumVoice::SetAccent); resets to 0 (the normal note) after the trigger.
  void SetNextAccent(double accent01) { mNextAccent = accent01; }

  // Triggers a voice with variadic arguments forwarded to VoiceT::Trigger().
  // Returns the index of the voice that was triggered (mVoices[idx]), so
  // callers can inspect that specific voice right after (e.g. debug/diag
  // accessors) without guessing which one the pool picked.
  template <typename... Args>
  int Trigger(Args&&... args)
  {
    const int poly = mPolyphony.load(std::memory_order_relaxed);

    int idx = -1;
    for (int i = 0; i < poly; i++)
    {
      if (!mVoices[i].IsActive()) { idx = i; break; }
    }

    if (idx < 0)
    {
      // All voices busy: reuse the oldest (smallest trigger order).
      idx = 0;
      for (int i = 1; i < poly; i++)
        if (mTriggerOrder[i] < mTriggerOrder[idx]) idx = i;
    }

    Start(idx, std::forward<Args>(args)...);
    return idx;
  }

  // As Trigger(), but a sounding voice that can continue its circuit takes the hit (VoiceT::CanContinue(accent, args...)); otherwise the normal allocation.
  template <typename Arg>
  int TriggerContinuing(double velocity01, Arg arg)
  {
    const int poly = mPolyphony.load(std::memory_order_relaxed);
    for (int i = 0; i < poly; i++)
      if (mVoices[i].CanContinue(mNextAccent, arg)) { Start(i, velocity01, arg); return i; }
    return Trigger(velocity01, arg);
  }

  // As Trigger(), but a voice that still holds the circuit of an earlier hit (VoiceT::HoldsCircuit(), sounding or not) takes the hit.
  int TriggerResident(double velocity01)
  {
    const int poly = mPolyphony.load(std::memory_order_relaxed);
    for (int i = 0; i < poly; i++)
      if (mVoices[i].HoldsCircuit()) { Start(i, velocity01); return i; }
    return Trigger(velocity01);
  }

  // Gives a weaker hit to a voice whose circuit still holds more (VoiceT::TakesWeaker(accent of the next trigger)); -1: none, nothing happened.
  int TriggerWeaker(double velocity01)
  {
    const int poly = mPolyphony.load(std::memory_order_relaxed);
    for (int i = 0; i < poly; i++)
      if (mVoices[i].TakesWeaker(mNextAccent)) { Start(i, velocity01); return i; }
    return -1;
  }

  // Sums the output of all active voices (up to mPolyphony) into the given buffer.
  void Process(double* out, int nFrames)
  {
    mClock += (uint64_t)nFrames;
    const int poly = mPolyphony.load(std::memory_order_relaxed);
    for (int i = 0; i < poly; i++)
    {
      const double g = mGain[i];
      if (g == 1.0) { mVoices[i].Process(out, nFrames); continue; }
      if (!mVoices[i].IsActive()) { mVoices[i].Process(out, nFrames); continue; }   // a silent voice writes nothing; it may keep time
      for (int pos = 0; pos < nFrames; pos += kScratchFrames)   // the voice adds into a zeroed scratch, scaled by its gain into out
      {
        const int n = std::min(kScratchFrames, nFrames - pos);
        std::fill(mScratch.begin(), mScratch.begin() + n, 0.0);
        mVoices[i].Process(mScratch.data(), n);
        for (int j = 0; j < n; j++) out[pos + j] += g * mScratch[j];
      }
    }
  }

  // Retires every currently active voice (the same circuit is triggered again). Only compiles when VoiceT provides a Retire() method.
  void RetireAll()
  {
    for (auto& v : mVoices)
      if (v.IsActive()) v.Retire();
  }

  // Does any active voice outlast a hit of this accent (VoiceT::Outlasts)? The accent is the one of the NEXT Trigger().
  bool AnyOutlasts(double accent01) const
  {
    for (const auto& v : mVoices)
      if (v.IsActive() && v.Outlasts(accent01)) return true;
    return false;
  }

  // Access to all N voices, used for pre‑initialisation of parameters that must
  // apply to all possible voices before polyphony is increased.
  std::array<VoiceT, N>& Voices() { return mVoices; }
  const std::array<VoiceT, N>& Voices() const { return mVoices; }

  // Chokes every currently active voice in the pool. Only compiles when VoiceT
  // provides a Choke() method; for other voice types this function is never
  // instantiated.
  void ChokeAll()
  {
    for (auto& v : mVoices)
      if (v.IsActive()) v.Choke();
  }

private:
  template <typename... Args>
  void Start(int idx, Args&&... args)
  {
    mVoices[idx].SetAccent(mNextAccent);
    if (mHasHit && mSampleRate > 0.0) mVoices[idx].SetPreviousHit((double)(mClock - mHitClock) / mSampleRate, mHitAccent);
    mHasHit = true; mHitClock = mClock; mHitAccent = mNextAccent;
    mNextAccent = 0.0;
    mVoices[idx].Trigger(std::forward<Args>(args)...);
    mGain[idx] = mNextGain;
    mNextGain = 1.0;
    mTriggerOrder[idx] = mNextOrder++;
  }

  static constexpr int kScratchFrames = 1024;
  std::array<VoiceT, N> mVoices;
  std::array<double, N> mGain;                // per-voice linear output gain (see SetNextGain)
  double mNextGain = 1.0;
  double mNextAccent = 0.0;
  std::array<double, kScratchFrames> mScratch{};
  std::array<uint64_t, N> mTriggerOrder{};   // per‑voice trigger counter
  uint64_t mNextOrder = 0;
  double mSampleRate = 0.0, mHitAccent = 0.0;   // the previous hit (see DrumVoice::SetPreviousHit); the clock counts the samples processed
  uint64_t mClock = 0, mHitClock = 0;
  bool mHasHit = false;
  std::atomic<int> mPolyphony{ N };
};

} // namespace dgg