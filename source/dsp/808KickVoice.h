// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
#pragma once
// TR-808 / Yocto bass drum. The sound comes from the fast model in 808KickFast.h (derived from the BD sheet of the common NGSpice circuit). The voice synthesises
// every hit directly on the audio thread, at the host sample rate. One voice is one circuit (the pool is monophonic): a hit on a ringing kick continues the circuit's state, as in the
// hardware. The velocity gain of the new hit then applies to the whole circuit, ramped over kGainRampSec.
//
// Nothing here is a synthesizer parameter: decay, tone and level are the three pots of the BD sheet (VR6, VR5, VR4) and the velocity is the accent voltage the sequencer's DAC puts on
// ACCENT_BD (MIDI velocity 0..127 -> 0..4.09 V). pitchRatio is a digital transpose (not a schematic knob): the model output is read at pitchRatio times the host rate, with linear
// interpolation, so decay stretches with the pitch (the same convention as the Ride/HiHat pitch ratio).

#include "DrumVoice.h"
#include "808KickFast.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "808MixBus.h"

namespace dgg {

class KickVoice808 final : public DrumVoice
{
public:
  // Knob positions 0..1 as the UI shows them.
  double decayKnob01 = 0.5;
  double toneKnob = 0.5;
  double levelKnob = 0.5;
  double pitchRatio = 1.0;

  // Jack voltage -> sample. 1 V would clip the kick (peak up to 2.06 V at full accent and brightest tone); 0.45 puts 2.2 V at full scale. No clamp: the path is floating point, only the gain is set.
  static constexpr double kVoltToSample = dgg::kJackVoltToSample;
  static constexpr double kAccentFullScaleVolt = 4.09;   // Dio.ino SetDacA: map(velocity, 0, 127, 0, 4090) mV
  static constexpr double kMaxSeconds = 8.0;
  static constexpr double kSilenceVolt = 1e-6;
  static constexpr double kSilenceHoldSec = 0.25;
  static constexpr double kMinSeconds = 0.3;
  static constexpr double kGainRampSec = 0.001;

  // ---- pot laws (from the pot labels of the schematic: VR6 500K(B) linear, VR5 10K(C) reverse-log, VR4 100KA audio taper; clockwise = longer decay / brighter tone / louder)
  static double AudioTaper(double p)
  {
    p = std::clamp(p, 0.0, 1.0);
    return p <= 0.5 ? 0.3 * p : 0.15 + 1.7 * (p - 0.5);
  }
  static double ReverseLogTaper(double p) { return 1.0 - AudioTaper(1.0 - std::clamp(p, 0.0, 1.0)); }
  static kickfast::KickFast808::Pots PotsFromKnobs(double decay01, double tone01, double level01)
  {
    kickfast::KickFast808::Pots p;
    p.vr6 = std::clamp(decay01, 0.0, 1.0);
    p.vr5 = 1.0 - ReverseLogTaper(tone01);
    p.vr4 = AudioTaper(level01);
    return p;
  }
  static int Velocity127(double velocity01) { return std::clamp((int)std::llround(velocity01 * 127.0), 0, 127); }
  static double AccentVolt(int vel127) { return (double)vel127 / 127.0 * kAccentFullScaleVolt; }

  void SetSampleRate(double sr) override { DrumVoice::SetSampleRate(sr); mModel.SetSampleRate(sr); mHoldSamples = (long)(kSilenceHoldSec * sr); mMinSamples = (long)(kMinSeconds * sr); mMaxSamples = (long)(kMaxSeconds * sr); }

  void SetAccent(double accent01) override { mAccent = std::clamp(accent01, 0.0, 1.0); }
  // The velocity is the loudness of this note (it scales the output linearly, as in the Lo-Fi engine). The circuit runs at the trigger amplitude of the accent set by
  // SetAccent (the Accent lane and the Accent amount): 0 = the normal note, 4.09 V, the reference point every level and the Yocto2 comparison are calibrated at;
  // 1 = 14 V, the top of the 808's accent range (4.09 V + accent * 9.91 V). Level and tone change with the accent as in the circuit.
  void Trigger(double velocity01) override
  {
    const int vel = Velocity127(velocity01);
    if (vel <= 0 || mSampleRate <= 0.0) return;
    const double gain = (double)vel / 127.0;
    mModel.SetPots(PotsFromKnobs(decayKnob01, toneKnob, levelKnob));
    mPitch = std::clamp(pitchRatio, 0.25, 4.0);
    if (mActive && mModel.CanContinue())
    {
      if (!mModel.Retrigger(mAccent)) { mActive = false; return; }
      mRampLeft = std::max(1L, (long)(kGainRampSec * mSampleRate)); mGainStep = (gain - mVelGain) / (double)mRampLeft; mSamples = 0; mQuiet = 0;
      return;
    }
    if (!mModel.StartAccent(mAccent)) return;
    mVelGain = gain; mRampLeft = 0;
    mRest = mModel.RestOutput();
    mPos = 0.0; mHave = 0; mS0 = mS1 = 0.0; mSamples = 0; mQuiet = 0; mActive = true;
  }

  void Process(double* out, int nFrames) override
  {
    if (!mActive) return;
    for (int i = 0; i < nFrames; ++i)
    {
      // read head at pitchRatio model samples per host sample; model sample j is the output at t = (j + 1) / sr. The model is never run further ahead than the read head
      // needs, so a retrigger takes effect on its own sample.
      const double frac = mPos - std::floor(mPos);
      while (mHave < (long)mPos + (frac > 0.0 ? 2 : 1)) { mS0 = mS1; mS1 = mModel.Step() - mRest; ++mHave; }
      const double v = frac > 0.0 ? mS0 + frac * (mS1 - mS0) : mS1;
      if (!std::isfinite(v)) { mActive = false; return; }
      if (mRampLeft > 0) { mVelGain += mGainStep; --mRampLeft; }
      out[i] += v * kVoltToSample * mVelGain;
      mPos += mPitch;
      mQuiet = (std::fabs(v) < kSilenceVolt) ? mQuiet + 1 : 0;
      if (++mSamples >= mMaxSamples || (mSamples >= mMinSamples && mQuiet >= mHoldSamples)) { mActive = false; return; }
    }
  }

  bool IsActive() const override { return mActive; }

private:
  kickfast::KickFast808 mModel;
  double mVelGain = 1.0, mAccent = 0.0, mGainStep = 0.0;
  long mRampLeft = 0;
  bool mActive = false; double mRest = 0.0, mPitch = 1.0, mPos = 0.0, mS0 = 0.0, mS1 = 0.0; long mHave = 0, mSamples = 0, mQuiet = 0, mHoldSamples = 12000, mMinSamples = 14400, mMaxSamples = 384000;
};

}  // namespace dgg
