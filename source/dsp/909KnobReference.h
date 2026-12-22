// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
//
// TR-909 circuit voices (snare, bass drum, toms, hand clap): reference hits for knob editing. While a knob is moved, the sound of any pot state is put together from a fixed
// set of hits of the circuit instead of being rendered (the circuit render of the same state follows and replaces it). Level is a pure divider
// of the output. An accent code between two anchors is the blend of the two, as in the bake of the circuit (909AccentPlan.h).
//
// Snare: a tonal part (the hit with Snappy at 0; it depends on Tune only) and a noise part (hit minus tonal part; Tone and Snappy only).
// Per accent anchor:
//   tonal: 65 tune positions; a position between two of them is the mix of both, each played back at the pitch of the target;
//   noise: a grid of 10 tone x 4 snappy positions at the nominal tune, mixed bilinearly (snappy 0 is silent).
//
// Bass drum: Decay changes the envelope only (the zero crossings are the same at every position), Attack adds a part that depends on neither
// Tune nor Decay, Tune changes how fast the pitch falls. Per accent anchor:
//   carriers: the hit at the longest decay at 33 tune positions; two of them are mixed with their zero crossings mapped onto each other;
//   gains: envelope of the hit relative to the carrier at 9 tune x 33 decay positions, mixed geometrically;
//   attack: the difference of 9 attack positions to the nominal one.
//
// Toms: Tune changes the pitch of the three oscillators, Decay the envelopes of some of them (so it also moves the zero crossings). Per accent anchor:
//   carriers: the hit at the nominal decay at 65 tune positions, two neighbours mixed as for the snare;
//   decay: the difference (hit minus carrier) at 33 tune x 5 decay positions, played back at the pitch of the target and mixed bilinearly; stored as
//   16 bit with one scale per difference.
//
// Hand clap: Level is its only pot; the hit of every accent anchor.
#pragma once
#include "909CircuitBake.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#endif

namespace dgg {

// A library of one voice and sample rate. data and warp are what the file holds.
struct KnobBank909
{
  virtual ~KnobBank909() = default;
  Voice909 voice = Voice909::Sd;
  int sampleRateHz = 0;
  bool shipped = false;             // the library that came with the plugin: serves every host rate
  size_t samples = 0;               // per hit
  std::vector<float> data;
  std::vector<int16_t> packed;
  std::vector<double> warp;

  virtual int Hits() const = 0;                          // circuit hits the library is made of
  virtual SetKey909 Key(int h) const = 0;                // hit h (0..Hits() - 1)
  virtual size_t DataSize() const = 0;                   // data / packed / warp of the finished library
  virtual size_t PackedSize() const { return 0; }
  virtual size_t GainSize() const { return 0; }          // values at the end of each anchor block of data that are not audio
  virtual size_t WarpSize() const = 0;
  virtual void Finish(std::vector<std::vector<float>>& hits) = 0;   // fills data, packed and warp; the hits are used up
  virtual void Prepare() {}                              // what is derived from data after Finish or Load
  // The hit of the pot state `params` at accent code `accentCode`; false when the code is not validated.
  virtual bool Compose(uint64_t params, int accentCode, std::vector<float>& out) const = 0;
  // Compose at the host rate: a library of another rate (the shipped one) is converted to it.
  bool ComposeAt(uint64_t params, int accentCode, int rateHz, std::vector<float>& out) const
  {
    if (rateHz == sampleRateHz) return Compose(params, accentCode, out);
    std::vector<float> y;
    if (rateHz <= 0 || !Compose(params, accentCode, y)) return false;
    Resample(y, sampleRateHz, rateHz, static_cast<size_t>(HitSeconds909(voice) * rateHz + 0.5), out);
    return true;
  }

protected:
  SetKey909 KeyOf(int anchor, const double* pots) const
  {
    SetKey909 k; k.voice = voice; k.params = PackPots909(voice, pots); k.accentCode = kAnchors909[anchor];
    k.noise = NoisePath909::Reference5us; k.sampleRateHz = sampleRateHz;
    return k;
  }
  static int AnchorIndex(int code) { int a = 0; while (a + 1 < kAnchorCount909 && kAnchors909[a] != code) ++a; return a; }
  // Interval i of n positions q(0) < .. < q(n - 1) that holds `v`, and the position of v in it.
  template <class Q> static int Bracket(Q q, int n, int v, double& f)
  {
    int i = 0; while (i + 2 < n && q(i + 1) <= v) ++i;
    f = static_cast<double>(v - q(i)) / (q(i + 1) - q(i));
    return i;
  }
  static int EvenQ(int i, int n) { return (i * kPotSteps909 + (n - 1) / 2) / (n - 1); }

  static double BesselI0(double x) { double s = 1.0, t = 1.0; for (int k = 1; k < 60; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; if (t < 1e-18 * s) break; } return s; }
  // Rate conversion: Kaiser-windowed sinc over kZeros zero crossings. Downwards it cuts where the output filter of the circuit render does at that rate
  // (909OutputFilter.h); upwards it only interpolates, the library holds nothing above its own cut.
  static void Resample(const std::vector<float>& x, int from, int to, size_t n, std::vector<float>& out)
  {
    static constexpr int kZeros = 32, kFine = 512;
    static const std::vector<float> table = []()
    {
      std::vector<float> t(static_cast<size_t>(kZeros * kFine) + 2, 0.0f);
      const double pi = 3.14159265358979323846;
      for (int i = 0; i <= kZeros * kFine; ++i)
      {
        const double u = static_cast<double>(i) / kFine, w = u / kZeros;
        const double sinc = i ? std::sin(pi * u) / (pi * u) : 1.0;
        t[static_cast<size_t>(i)] = static_cast<float>(sinc * BesselI0(OutputFilter909::kBeta * std::sqrt(std::max(0.0, 1.0 - w * w))) / BesselI0(OutputFilter909::kBeta));
      }
      return t;
    }();
    const double step = static_cast<double>(from) / to, fc = to < from ? OutputFilter909::kCutFraction * to / from : 1.0, reach = kZeros / fc;
    const long last = static_cast<long>(x.size()) - 1;
    out.assign(n, 0.0f);
    for (size_t i = 0; i < n; ++i)
    {
      const double t = static_cast<double>(i) * step;
      const long j1 = std::min(last, static_cast<long>(std::floor(t + reach)));
      double sum = 0.0;
      for (long j = std::max(0L, static_cast<long>(std::ceil(t - reach))); j <= j1; ++j)
      {
        const double p = std::fabs(t - static_cast<double>(j)) * fc * kFine; const size_t k = static_cast<size_t>(p);
        if (k >= static_cast<size_t>(kZeros * kFine)) continue;
        sum += x[static_cast<size_t>(j)] * (table[k] + (p - static_cast<double>(k)) * (table[k + 1] - table[k]));
      }
      out[i] = static_cast<float>(fc * sum);
    }
  }

  // out += g * (x played k times as fast; silent beyond its end).
  template <class T> static void AddWarped(const T* x, size_t n, double k, double g, float* out)
  {
    for (size_t i = 0; i < n; ++i)
    {
      const double p = static_cast<double>(i) * k; const size_t j = static_cast<size_t>(p);
      if (j + 1 >= n) { if (p <= static_cast<double>(n - 1)) out[i] += static_cast<float>(g * x[n - 1]); continue; }
      const double f = p - static_cast<double>(j);
      out[i] += static_cast<float>(g * ((1.0 - f) * x[j] + f * x[j + 1]));
    }
  }
  // The play-back factor that turns x into its tune neighbour t, dq pot steps higher (dir 0) or lower (dir 1): least squares over the whole hit.
  double FitWarp(const float* x, const float* t, int dir, int dq) const
  {
    std::vector<float> w(samples);
    const double sign = dir ? -1.0 : 1.0, span = 1.6 * (0.0016 * dq + 0.02);
    double best = 1.0, bestErr = 1e300;
    for (int s = 0; s * 0.0004 < span; ++s)
    {
      const double k = 1.0 + sign * 0.0004 * s;
      std::fill(w.begin(), w.end(), 0.0f); AddWarped(x, samples, k, 1.0, w.data());
      double e = 0.0; for (size_t n = 0; n < samples; ++n) { const double d = static_cast<double>(w[n]) - t[n]; e += d * d; }
      if (e < bestErr) { bestErr = e; best = k; }
    }
    return best;
  }
};

struct SdBank909 : KnobBank909
{
  static constexpr int kTune = 65, kTone = 10, kSnappy = 4;   // kSnappy: the positions above 0
  static constexpr int kPerAnchor = kTune + kTone * kSnappy;
  static constexpr int kHits = kPerAnchor * kAnchorCount909;

  static int TuneQ(int i) { return (i * kPotSteps909 + (kTune - 1) / 2) / (kTune - 1); }
  static int ToneQ(int i) { static const int q[kTone] = {0, 8, 16, 32, 48, 64, 95, 127, 191, 254}; return q[i]; }
  static int SnappyQ(int i) { static const int q[kSnappy + 1] = {0, 64, 127, 191, 254}; return q[i]; }   // i = 0..kSnappy
  static constexpr int kNominalTune = (kTune - 1) / 2;   // TuneQ(kNominalTune) == kPotNominalQ909

  SdBank909() { voice = Voice909::Sd; }
  int Hits() const override { return kHits; }
  SetKey909 Key(int h) const override
  {
    const int a = h / kPerAnchor, i = h % kPerAnchor;
    int tune = kPotNominalQ909, tone = kPotNominalQ909, snappy = 0;
    if (i < kTune) tune = TuneQ(i);
    else { tone = ToneQ((i - kTune) / kSnappy); snappy = SnappyQ((i - kTune) % kSnappy + 1); }
    const double pots[4] = { static_cast<double>(tune) / kPotSteps909, static_cast<double>(tone) / kPotSteps909, 0.5, static_cast<double>(snappy) / kPotSteps909 };
    return KeyOf(a, pots);
  }
  size_t DataSize() const override { return static_cast<size_t>(kHits) * samples; }
  size_t WarpSize() const override { return static_cast<size_t>(kAnchorCount909) * (kTune - 1) * 2; }

  const float* Hit(int a, int i) const { return data.data() + static_cast<size_t>(a * kPerAnchor + i) * samples; }

  // Turns the circuit hits into the library: the noise part of every noise hit, the play-back factor of every pair of tune neighbours.
  void Finish(std::vector<std::vector<float>>& hits) override
  {
    data.clear(); data.reserve(DataSize());
    for (auto& y : hits) { data.insert(data.end(), y.begin(), y.end()); y = std::vector<float>(); }
    warp.assign(WarpSize(), 1.0);
    for (int a = 0; a < kAnchorCount909; ++a)
    {
      const float* base = Hit(a, kNominalTune);
      for (int i = kTune; i < kPerAnchor; ++i)
      {
        float* y = data.data() + static_cast<size_t>(a * kPerAnchor + i) * samples;
        for (size_t n = 0; n < samples; ++n) y[n] -= base[n];
      }
      for (int i = 0; i + 1 < kTune; ++i)
        for (int dir = 0; dir < 2; ++dir)
          warp[static_cast<size_t>((a * (kTune - 1) + i) * 2 + dir)] = FitWarp(Hit(a, dir ? i + 1 : i), Hit(a, dir ? i : i + 1), dir, TuneQ(i + 1) - TuneQ(i));
    }
  }

  // The snare hit of the pot state `params` at accent code `accentCode`; false when the code is not validated.
  bool Compose(uint64_t params, int accentCode, std::vector<float>& out) const override
  {
    AccentRun909 runs[2]; const int nr = AccentRuns909(Voice909::Sd, accentCode, runs);
    if (nr == 0 || warp.empty()) return false;
    double pots[4]; UnpackPots909(Voice909::Sd, params, pots);
    const int tune = PotQuantise909(pots[0]), tone = PotQuantise909(pots[1]), level = PotQuantise909(pots[2]), snappy = PotQuantise909(pots[3]);
    int it = 0; while (it + 2 < kTune && TuneQ(it + 1) <= tune) ++it;
    const double ft = static_cast<double>(tune - TuneQ(it)) / (TuneQ(it + 1) - TuneQ(it));
    int io = 0; while (io + 2 < kTone && ToneQ(io + 1) <= tone) ++io;
    const double fo = static_cast<double>(tone - ToneQ(io)) / (ToneQ(io + 1) - ToneQ(io));
    int is = 0; while (is + 1 < kSnappy && SnappyQ(is + 1) <= snappy) ++is;
    const double fs = static_cast<double>(snappy - SnappyQ(is)) / (SnappyQ(is + 1) - SnappyQ(is));
    out.assign(samples, 0.0f);
    const double gain = static_cast<double>(level) / kPotNominalQ909;
    for (int r = 0; r < nr; ++r)
    {
      const int a = AnchorIndex(runs[r].anchorCode);
      const double g = gain * runs[r].weight;
      const double kLo = warp[static_cast<size_t>((a * (kTune - 1) + it) * 2)], kHi = warp[static_cast<size_t>((a * (kTune - 1) + it) * 2 + 1)];
      if (ft < 1.0) AddWarped(Hit(a, it), samples, 1.0 + (kLo - 1.0) * ft, g * (1.0 - ft), out.data());
      if (ft > 0.0) AddWarped(Hit(a, it + 1), samples, 1.0 + (kHi - 1.0) * (1.0 - ft), g * ft, out.data());
      for (int o = 0; o < 2; ++o)
        for (int s = 0; s < 2; ++s)
        {
          const double w = g * (o ? fo : 1.0 - fo) * (s ? fs : 1.0 - fs);
          if (w == 0.0 || is + s == 0) continue;   // snappy 0: no noise
          const float* x = Hit(a, kTune + (io + o) * kSnappy + is + s - 1);
          for (size_t n = 0; n < samples; ++n) out[n] += static_cast<float>(w * x[n]);
        }
    }
    return true;
  }
};

struct BdBank909 : KnobBank909
{
  static constexpr int kTune = 33, kGainTune = 9, kDecay = 33, kAttack = 9, kStep = 16, kWindow = 48;   // the last decay position is the carrier itself
  static constexpr int kPerAnchor = kTune + kGainTune * (kDecay - 1) + kAttack;
  static constexpr int kHits = kPerAnchor * kAnchorCount909;

  BdBank909() { voice = Voice909::Bd; }
  int Hits() const override { return kHits; }
  SetKey909 Key(int h) const override
  {
    const int a = h / kPerAnchor; int i = h % kPerAnchor;
    int tune = kPotNominalQ909, attack = kPotNominalQ909, decay = kPotNominalQ909;
    if (i < kTune) { tune = EvenQ(i, kTune); decay = kPotSteps909; }
    else if ((i -= kTune) < kGainTune * (kDecay - 1)) { tune = EvenQ(i / (kDecay - 1), kGainTune); decay = EvenQ(i % (kDecay - 1), kDecay); }
    else attack = EvenQ(i - kGainTune * (kDecay - 1), kAttack);
    const double pots[4] = { static_cast<double>(tune) / kPotSteps909, static_cast<double>(attack) / kPotSteps909, 0.5, static_cast<double>(decay) / kPotSteps909 };
    return KeyOf(a, pots);
  }
  size_t Coarse() const { return (samples + kStep - 1) / kStep; }
  size_t AnchorSize() const { return (kTune + kAttack) * samples + static_cast<size_t>(kGainTune) * kDecay * Coarse(); }
  size_t DataSize() const override { return AnchorSize() * kAnchorCount909; }
  size_t WarpSize() const override { return 0; }
  size_t GainSize() const override { return static_cast<size_t>(kGainTune) * kDecay * Coarse(); }

  // Per anchor: carriers, attack differences, gain curves.
  const float* Carrier(int a, int t) const { return data.data() + a * AnchorSize() + static_cast<size_t>(t) * samples; }
  const float* Attack(int a, int i) const { return Carrier(a, kTune + i); }
  const float* Gain(int a, int t, int d) const { return Carrier(a, kTune + kAttack) + static_cast<size_t>(t * kDecay + d) * Coarse(); }

  void Finish(std::vector<std::vector<float>>& hits) override
  {
    data.assign(DataSize(), 0.0f);
    auto at = [&](const float* p) { return const_cast<float*>(p); };
    for (int a = 0; a < kAnchorCount909; ++a)
    {
      const int first = a * kPerAnchor, gains = first + kTune, attacks = gains + kGainTune * (kDecay - 1);
      for (int t = 0; t < kTune; ++t) std::copy(hits[first + t].begin(), hits[first + t].end(), at(Carrier(a, t)));
      const std::vector<float>& nominal = hits[attacks + (kAttack - 1) / 2];
      for (int i = 0; i < kAttack; ++i) for (size_t n = 0; n < samples; ++n) at(Attack(a, i))[n] = hits[attacks + i][n] - nominal[n];
      for (int t = 0; t < kGainTune; ++t)
      {
        const float* c = Carrier(a, t * ((kTune - 1) / (kGainTune - 1)));
        for (int d = 0; d < kDecay; ++d) EnvelopeGain(d + 1 < kDecay ? hits[gains + t * (kDecay - 1) + d].data() : c, c, at(Gain(a, t, d)));
      }
    }
    for (auto& y : hits) y = std::vector<float>();
  }
  // The zero crossings of the carriers.
  void Prepare() override
  {
    cross.assign(static_cast<size_t>(kAnchorCount909) * kTune, {});
    for (int a = 0; a < kAnchorCount909; ++a)
      for (int t = 0; t < kTune; ++t)
      {
        const float* x = Carrier(a, t); std::vector<double>& z = cross[static_cast<size_t>(a * kTune + t)];
        for (size_t n = 0; n + 1 < samples; ++n)
          if ((x[n] < 0.0f) != (x[n + 1] < 0.0f)) { const double p = n + static_cast<double>(x[n]) / (static_cast<double>(x[n]) - x[n + 1]); if (p > 4.0) z.push_back(p); }
      }
  }

  bool Compose(uint64_t params, int accentCode, std::vector<float>& out) const override
  {
    AccentRun909 runs[2]; const int nr = AccentRuns909(Voice909::Bd, accentCode, runs);
    if (nr == 0 || cross.empty()) return false;
    double pots[4]; UnpackPots909(Voice909::Bd, params, pots);
    const int tune = PotQuantise909(pots[0]), attack = PotQuantise909(pots[1]), level = PotQuantise909(pots[2]), decay = PotQuantise909(pots[3]);
    double ft, fg, fd, fa;
    const int it = Bracket([](int i) { return EvenQ(i, kTune); }, kTune, tune, ft);
    const int ig = Bracket([](int i) { return EvenQ(i, kGainTune); }, kGainTune, tune, fg);
    const int id = Bracket([](int i) { return EvenQ(i, kDecay); }, kDecay, decay, fd);
    const int ia = Bracket([](int i) { return EvenQ(i, kAttack); }, kAttack, attack, fa);
    out.assign(samples, 0.0f);
    const double gain = static_cast<double>(level) / kPotNominalQ909;
    std::vector<float> carrier(samples); std::vector<double> curve(Coarse());
    for (int r = 0; r < nr; ++r)
    {
      const int a = AnchorIndex(runs[r].anchorCode);
      const double g = gain * runs[r].weight;
      MixCarriers(a, it, ft, carrier.data());
      const float* g00 = Gain(a, ig, id); const float* g01 = Gain(a, ig, id + 1); const float* g10 = Gain(a, ig + 1, id); const float* g11 = Gain(a, ig + 1, id + 1);
      for (size_t k = 0; k < curve.size(); ++k) curve[k] = Geo(Geo(g00[k], g01[k], fd), Geo(g10[k], g11[k], fd), fg);
      const float* lo = Attack(a, ia); const float* hi = Attack(a, ia + 1);
      for (size_t n = 0; n < samples; ++n)
      {
        const size_t k = n / kStep;
        const double e = k + 1 < curve.size() ? curve[k] + (curve[k + 1] - curve[k]) * static_cast<double>(n % kStep) / kStep : curve[k];
        out[n] += static_cast<float>(g * (carrier[n] * e + (1.0 - fa) * lo[n] + fa * hi[n]));
      }
    }
    return true;
  }

private:
  std::vector<std::vector<double>> cross;

  // Least-squares gain of x against c over 1 ms (kWindow samples at 48 kHz), kept every kStep samples.
  void EnvelopeGain(const float* x, const float* c, float* g) const
  {
    const long len = static_cast<long>(samples), half = static_cast<long>(kWindow) * sampleRateHz / 96000;
    for (long k = 0; k < static_cast<long>(Coarse()); ++k)
    {
      double num = 0.0, den = 0.0;
      for (long n = std::max(0L, k * kStep - half); n < std::min(len, k * kStep + half); ++n) { num += static_cast<double>(x[n]) * c[n]; den += static_cast<double>(c[n]) * c[n]; }
      g[k] = static_cast<float>(num / std::max(den, 1e-30));
    }
  }
  static double Geo(double a, double b, double w) { return a > 0.0 && b > 0.0 ? std::pow(a, 1.0 - w) * std::pow(b, w) : (1.0 - w) * a + w * b; }
  // The carrier between tune positions `it` and `it + 1`: both read so that their zero crossings fall on the interpolated ones.
  void MixCarriers(int a, int it, double f, float* out) const
  {
    const float* xa = Carrier(a, it); const float* xb = Carrier(a, it + 1);
    const std::vector<double>& za = cross[static_cast<size_t>(a * kTune + it)]; const std::vector<double>& zb = cross[static_cast<size_t>(a * kTune + it + 1)];
    const size_t nz = std::min(za.size(), zb.size());
    if (f <= 0.0 || f >= 1.0 || nz == 0) { for (size_t n = 0; n < samples; ++n) out[n] = static_cast<float>((1.0 - f) * xa[n] + f * xb[n]); return; }
    std::fill(out, out + samples, 0.0f);
    AddMapped(xa, za, za, zb, nz, f, 1.0 - f, out);
    AddMapped(xb, zb, za, zb, nz, f, f, out);
  }
  void AddMapped(const float* x, const std::vector<double>& own, const std::vector<double>& za, const std::vector<double>& zb, size_t nz, double f, double weight, float* out) const
  {
    const double last = static_cast<double>(samples - 1), endT = (1.0 - f) * za[nz - 1] + f * zb[nz - 1];
    size_t s = 0; double t0 = 0.0, s0 = 0.0, t1 = (1.0 - f) * za[0] + f * zb[0], s1 = own[0];
    for (size_t n = 0; n < samples; ++n)
    {
      while (static_cast<double>(n) > t1 && s < nz)
      {
        ++s; t0 = t1; s0 = s1;
        if (s < nz) { t1 = (1.0 - f) * za[s] + f * zb[s]; s1 = own[s]; }
        else { t1 = last; s1 = own[nz - 1] + last - endT; }
      }
      const double p = std::min(last, std::max(0.0, t1 > t0 ? s0 + (s1 - s0) * (static_cast<double>(n) - t0) / (t1 - t0) : s1));
      const size_t j = static_cast<size_t>(p);
      const double v = j + 1 < samples ? x[j] + (p - static_cast<double>(j)) * (static_cast<double>(x[j + 1]) - x[j]) : x[samples - 1];
      out[n] += static_cast<float>(weight * v);
    }
  }
};

struct TomBank909 : KnobBank909
{
  static constexpr int kTune = 65, kDiffTune = 33, kDecay = 6, kNominalDecay = 2;
  static constexpr int kDiffs = kDiffTune * (kDecay - 1);          // per anchor
  static constexpr int kPerAnchor = kTune + kDiffs;
  static constexpr int kHits = kPerAnchor * kAnchorCount909;

  static int DecayQ(int i) { static const int q[kDecay] = {0, 64, kPotNominalQ909, 191, 222, 254}; return q[i]; }

  explicit TomBank909(Voice909 v) { voice = v; }
  int Hits() const override { return kHits; }
  SetKey909 Key(int h) const override
  {
    const int a = h / kPerAnchor; int i = h % kPerAnchor;
    int tune, decay = kPotNominalQ909;
    if (i < kTune) tune = EvenQ(i, kTune);
    else
    {
      i -= kTune; tune = EvenQ(i / (kDecay - 1), kDiffTune);
      const int d = i % (kDecay - 1); decay = DecayQ(d < kNominalDecay ? d : d + 1);
    }
    const double pots[3] = { static_cast<double>(tune) / kPotSteps909, static_cast<double>(decay) / kPotSteps909, 0.5 };
    return KeyOf(a, pots);
  }
  size_t DataSize() const override { return static_cast<size_t>(kAnchorCount909) * kTune * samples; }
  size_t PackedSize() const override { return static_cast<size_t>(kAnchorCount909) * kDiffs * samples; }
  size_t WarpSize() const override { return static_cast<size_t>(kAnchorCount909) * ((kTune - 1) * 2 + kDiffs); }

  const float* Carrier(int a, int t) const { return data.data() + static_cast<size_t>(a * kTune + t) * samples; }
  const int16_t* Diff(int a, int i) const { return packed.data() + static_cast<size_t>(a * kDiffs + i) * samples; }
  // Behind the pair factors of all anchors: one scale per difference.
  size_t ScaleIndex(int a, int i) const { return static_cast<size_t>(kAnchorCount909) * (kTune - 1) * 2 + static_cast<size_t>(a * kDiffs + i); }

  void Finish(std::vector<std::vector<float>>& hits) override
  {
    data.clear(); data.reserve(DataSize());
    packed.assign(PackedSize(), 0);
    warp.assign(WarpSize(), 1.0);
    for (int a = 0; a < kAnchorCount909; ++a)
    {
      const int first = a * kPerAnchor;
      for (int t = 0; t < kTune; ++t) data.insert(data.end(), hits[first + t].begin(), hits[first + t].end());
      for (int i = 0; i < kDiffs; ++i)
      {
        std::vector<float>& y = hits[first + kTune + i];
        const float* c = Carrier(a, i / (kDecay - 1) * ((kTune - 1) / (kDiffTune - 1)));
        float peak = 0.0f; for (size_t n = 0; n < samples; ++n) { y[n] -= c[n]; peak = std::max(peak, std::fabs(y[n])); }
        const double scale = static_cast<double>(peak) / 32767.0;
        warp[ScaleIndex(a, i)] = scale;
        int16_t* q = packed.data() + static_cast<size_t>(a * kDiffs + i) * samples;
        if (scale > 0.0) for (size_t n = 0; n < samples; ++n) q[n] = static_cast<int16_t>(std::lround(y[n] / scale));
        y = std::vector<float>();
      }
      for (int i = 0; i + 1 < kTune; ++i)
        for (int dir = 0; dir < 2; ++dir)
          warp[static_cast<size_t>((a * (kTune - 1) + i) * 2 + dir)] = FitWarp(Carrier(a, dir ? i + 1 : i), Carrier(a, dir ? i : i + 1), dir, EvenQ(i + 1, kTune) - EvenQ(i, kTune));
    }
    for (auto& y : hits) y = std::vector<float>();
  }

  bool Compose(uint64_t params, int accentCode, std::vector<float>& out) const override
  {
    AccentRun909 runs[2]; const int nr = AccentRuns909(voice, accentCode, runs);
    if (nr == 0 || warp.empty()) return false;
    double pots[3]; UnpackPots909(voice, params, pots);
    const int tune = PotQuantise909(pots[0]), decay = PotQuantise909(pots[1]), level = PotQuantise909(pots[2]);
    double ft, fw, fd;
    const int it = Bracket([](int i) { return EvenQ(i, kTune); }, kTune, tune, ft);
    const int iw = Bracket([](int i) { return EvenQ(i, kDiffTune); }, kDiffTune, tune, fw);
    const int id = Bracket([](int i) { return DecayQ(i); }, kDecay, decay, fd);
    out.assign(samples, 0.0f);
    const double gain = static_cast<double>(level) / kPotNominalQ909;
    for (int r = 0; r < nr; ++r)
    {
      const int a = AnchorIndex(runs[r].anchorCode);
      const double g = gain * runs[r].weight;
      if (ft < 1.0) AddWarped(Carrier(a, it), samples, Factor(a, it, it, ft), g * (1.0 - ft), out.data());
      if (ft > 0.0) AddWarped(Carrier(a, it + 1), samples, Factor(a, it + 1, it, ft), g * ft, out.data());
      for (int o = 0; o < 2; ++o)
      {
        const double u = o ? fw : 1.0 - fw;
        if (u == 0.0) continue;
        const double k = Factor(a, (iw + o) * ((kTune - 1) / (kDiffTune - 1)), it, ft);
        for (int e = 0; e < 2; ++e)
        {
          const double v = e ? fd : 1.0 - fd;
          const int d = id + e;
          if (v == 0.0 || d == kNominalDecay) continue;
          const int i = (iw + o) * (kDecay - 1) + (d < kNominalDecay ? d : d - 1);
          AddWarped(Diff(a, i), samples, k, g * u * v * warp[ScaleIndex(a, i)], out.data());
        }
      }
    }
    return true;
  }

private:
  // Play-back factor of a hit at carrier position c for the pitch of the target, which lies at the fraction ft between carriers it and it + 1: the pair factors in a row.
  double Factor(int a, int c, int it, double ft) const
  {
    const double* w = warp.data() + static_cast<size_t>(a * (kTune - 1)) * 2;
    double k = 1.0;
    if (c <= it) { for (int i = c; i < it; ++i) k *= w[i * 2]; return k * (1.0 + (w[it * 2] - 1.0) * ft); }
    for (int i = it + 1; i < c; ++i) k *= w[i * 2 + 1];
    return k * (1.0 + (w[it * 2 + 1] - 1.0) * (1.0 - ft));
  }
};

struct HcBank909 : KnobBank909
{
  HcBank909() { voice = Voice909::Hc; }
  int Hits() const override { return kAnchorCount909; }
  SetKey909 Key(int h) const override { const double pots[1] = { 0.5 }; return KeyOf(h, pots); }
  size_t DataSize() const override { return static_cast<size_t>(kAnchorCount909) * samples; }
  size_t WarpSize() const override { return 0; }
  void Finish(std::vector<std::vector<float>>& hits) override
  {
    data.clear(); data.reserve(DataSize());
    for (auto& y : hits) { data.insert(data.end(), y.begin(), y.end()); y = std::vector<float>(); }
  }
  bool Compose(uint64_t params, int accentCode, std::vector<float>& out) const override
  {
    AccentRun909 runs[2]; const int nr = AccentRuns909(Voice909::Hc, accentCode, runs);
    if (nr == 0 || data.empty()) return false;
    double pots[1]; UnpackPots909(Voice909::Hc, params, pots);
    out.assign(samples, 0.0f);
    const double gain = static_cast<double>(PotQuantise909(pots[0])) / kPotNominalQ909;
    for (int r = 0; r < nr; ++r)
    {
      const float* x = data.data() + static_cast<size_t>(AnchorIndex(runs[r].anchorCode)) * samples;
      const double g = gain * runs[r].weight;
      for (size_t n = 0; n < samples; ++n) out[n] += static_cast<float>(g * x[n]);
    }
    return true;
  }
};

// The libraries: each taken from what ships with the plugin (909KnobAsset.h; one rate, serves all). A build without it loads the library of the host rate from its
// file, or renders it once in the background (threads of its own below normal priority) and stores it.
class KnobReference909
{
public:
  using Log = std::function<void(const std::string&)>;
  using Asset = std::function<bool(KnobBank909&)>;   // fills a bank of kAssetRateHz from the shipped data of its voice; false if there is none
  static constexpr int kAssetRateHz = 48000;
  static KnobReference909& Instance() { static KnobReference909 inst; return inst; }
  // The voices with a library, in the order they are built (the small one first).
  static constexpr Voice909 kVoices[] = { Voice909::Hc, Voice909::Sd, Voice909::Bd, Voice909::Lt, Voice909::Mt, Voice909::Ht };
  static bool Covers(Voice909 v) { return CircuitCovers909(v, NoisePath909::Reference5us); }

  // Starts or resumes; nothing happens while the libraries of this rate are ready or being rendered. file: the file of a voice. mayRun: false while other work has priority.
  void Start(int sampleRateHz, std::function<std::filesystem::path(Voice909)> file, std::function<bool()> mayRun, Log log, Asset asset = nullptr)
  {
    if (sampleRateHz <= 0) return;
    std::lock_guard<std::mutex> control(mControl);
    bool ready = true; for (Voice909 v : kVoices) ready = ready && Bank(v, sampleRateHz);
    if (ready) return;
    const unsigned abortGen = BakeAbortCounter().load();
    if (mRunning.load() && mRate == sampleRateHz && mAbortGen == abortGen) return;
    JoinLocked();
    if (mRate != sampleRateHz) { mHits.clear(); mHitsVoice = Voice909::kCount; mRate = sampleRateHz; }
    mAbortGen = abortGen; mRunning.store(true);
    mThread = std::thread([this, sampleRateHz, file, mayRun, log, asset, abortGen, own = mStop.load()]()
    {
      for (Voice909 v : kVoices)
        if (!Bank(v, sampleRateHz) && !LoadShipped(v, asset, log)) Build(v, sampleRateHz, file(v), mayRun, log, abortGen, own);
      mRunning.store(false);
    });
  }
  // Ends the rendering (shutdown, Pause); finished hits stay for the next Start.
  void Stop() { std::lock_guard<std::mutex> control(mControl); JoinLocked(); }
  // Forgets the libraries in memory (their files are deleted by the caller).
  void Clear()
  {
    std::lock_guard<std::mutex> control(mControl); JoinLocked(); mRate = 0; mHits.clear(); mHitsVoice = Voice909::kCount;
    std::lock_guard<std::mutex> lock(mBankMutex); for (auto& b : mBanks) b.reset();
  }
  // The finished library of this voice and rate, else nullptr.
  std::shared_ptr<const KnobBank909> Bank(Voice909 v, int sampleRateHz)
  {
    if (!Covers(v)) return nullptr;
    std::lock_guard<std::mutex> lock(mBankMutex); const auto& b = mBanks[static_cast<int>(v)];
    return b && (b->shipped || b->sampleRateHz == sampleRateHz) ? b : nullptr;
  }
  bool Running() const { return mRunning.load(); }

private:
  KnobReference909() = default;
  ~KnobReference909() { if (mThread.joinable()) mThread.detach(); }

  void JoinLocked() { mStop.fetch_add(1); if (mThread.joinable()) mThread.join(); mRunning.store(false); }

  struct Header { char magic[8]; uint32_t sampleRateHz, samples, hits, voice; };
  static constexpr const char* kMagic = "909KREF1";

  static std::shared_ptr<KnobBank909> Make(Voice909 v, int sampleRateHz)
  {
    std::shared_ptr<KnobBank909> b;
    if (v == Voice909::Bd) b = std::make_shared<BdBank909>();
    else if (v == Voice909::Sd) b = std::make_shared<SdBank909>();
    else if (v == Voice909::Hc) b = std::make_shared<HcBank909>();
    else b = std::make_shared<TomBank909>(v);
    b->sampleRateHz = sampleRateHz; b->samples = static_cast<size_t>(HitSeconds909(v) * sampleRateHz + 0.5);
    return b;
  }

  bool LoadShipped(Voice909 v, const Asset& asset, const Log& log)
  {
    if (!asset) return false;
    try
    {
      auto bank = Make(v, kAssetRateHz);
      if (!asset(*bank)) return false;
      bank->shipped = true; bank->Prepare();
      Publish(bank);
      if (log) log(std::string("909 ") + VoiceName909(v) + " knob reference: built in");
      return true;
    }
    catch (...) { return false; }
  }

  static std::shared_ptr<KnobBank909> Load(Voice909 v, const std::filesystem::path& file, int sampleRateHz)
  {
    std::error_code ec; const auto size = std::filesystem::file_size(file, ec);
    if (ec) return nullptr;
    FILE* f = Open(file, false); if (!f) return nullptr;
    auto b = Make(v, sampleRateHz); Header h{};
    bool ok = fread(&h, sizeof h, 1, f) == 1 && std::memcmp(h.magic, kMagic, 8) == 0 && h.sampleRateHz == static_cast<uint32_t>(sampleRateHz)
      && h.hits == static_cast<uint32_t>(b->Hits()) && h.voice == static_cast<uint32_t>(v) && h.samples == b->samples
      && size == sizeof h + b->DataSize() * sizeof(float) + b->PackedSize() * sizeof(int16_t) + b->WarpSize() * sizeof(double);
    if (ok)
    {
      b->data.resize(b->DataSize()); b->packed.resize(b->PackedSize()); b->warp.resize(b->WarpSize());
      ok = fread(b->data.data(), sizeof(float), b->data.size(), f) == b->data.size() && (b->packed.empty() || fread(b->packed.data(), sizeof(int16_t), b->packed.size(), f) == b->packed.size())
        && (b->warp.empty() || fread(b->warp.data(), sizeof(double), b->warp.size(), f) == b->warp.size());
    }
    fclose(f);
    if (!ok) return nullptr;
    b->Prepare();
    return b;
  }
  static bool Save(const std::filesystem::path& file, const KnobBank909& b)
  {
    std::filesystem::path tmp = file; tmp += ".tmp";
    FILE* f = Open(tmp, true); if (!f) return false;
    Header h{}; std::memcpy(h.magic, kMagic, 8); h.sampleRateHz = static_cast<uint32_t>(b.sampleRateHz); h.samples = static_cast<uint32_t>(b.samples); h.hits = static_cast<uint32_t>(b.Hits()); h.voice = static_cast<uint32_t>(b.voice);
    bool ok = fwrite(&h, sizeof h, 1, f) == 1 && fwrite(b.data.data(), sizeof(float), b.data.size(), f) == b.data.size() && (b.packed.empty() || fwrite(b.packed.data(), sizeof(int16_t), b.packed.size(), f) == b.packed.size())
      && (b.warp.empty() || fwrite(b.warp.data(), sizeof(double), b.warp.size(), f) == b.warp.size());
    ok = fclose(f) == 0 && ok;
    std::error_code ec;
    if (ok) std::filesystem::rename(tmp, file, ec);
    if (!ok || ec) { std::filesystem::remove(tmp, ec); return false; }
    return true;
  }
  static FILE* Open(const std::filesystem::path& p, bool write)
  {
#ifdef _WIN32
    FILE* f = nullptr; return _wfopen_s(&f, p.c_str(), write ? L"wb" : L"rb") == 0 ? f : nullptr;
#else
    return fopen(p.c_str(), write ? "wb" : "rb");
#endif
  }

  void Build(Voice909 v, int sampleRateHz, const std::filesystem::path& file, const std::function<bool()>& mayRun, const Log& log, unsigned abortGen, unsigned own)
  {
    try
    {
      const std::string name = std::string("909 ") + VoiceName909(v) + " knob reference: ";
      if (auto loaded = Load(v, file, sampleRateHz)) { Publish(loaded); if (log) log(name + "loaded"); return; }
      auto bank = Make(v, sampleRateHz);
      const int hits = bank->Hits();
      if (mHitsVoice != v) { mHits.assign(static_cast<size_t>(hits), {}); mHitsVoice = v; }
      const auto t0 = std::chrono::steady_clock::now();
      auto aborted = [&]() { return BakeAbortCounter().load() != abortGen || mStop.load() != own; };
      std::atomic<int> next{0}, bad{0};
      auto work = [&]()
      {
#ifdef _WIN32
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
        const BakeScope scope(abortGen, &mStop, own);
        BakeRunner909 runner;
        for (int h; (h = next.fetch_add(1)) < hits;)
        {
          if (!mHits[static_cast<size_t>(h)].empty()) continue;   // rendered before a Pause
          while (!aborted() && mayRun && !mayRun()) std::this_thread::sleep_for(std::chrono::milliseconds(50));
          if (aborted()) return;
          std::vector<float> y;
          if (BakeVariant909(bank->Key(h), 1, runner, y) == BakeResult909::Ok && !aborted()) mHits[static_cast<size_t>(h)] = std::move(y);
          else if (!aborted()) ++bad;
        }
      };
      const unsigned cores = std::thread::hardware_concurrency();
      std::vector<std::thread> workers;
      for (unsigned i = 0; i < (cores > 3 ? cores - 2 : 1); ++i) workers.emplace_back(work);
      for (auto& t : workers) t.join();
      if (aborted()) return;
      for (const auto& y : mHits)
        if (y.size() != bank->samples) { if (log) log(name + std::to_string(bad.load()) + " hits failed, not built"); return; }
      bank->Finish(mHits); bank->Prepare();
      mHits.clear(); mHitsVoice = Voice909::kCount;
      const bool saved = Save(file, *bank);
      Publish(bank);
      if (log) log(name + std::to_string(hits) + " hits rendered in "
        + std::to_string(static_cast<int>(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count())) + " s" + (saved ? ", stored" : ", NOT stored"));
    }
    catch (...) { if (log) log("909 knob reference: stopped by an exception"); }   // an exception must not leave the thread (it would end the host)
  }
  void Publish(std::shared_ptr<const KnobBank909> b) { std::lock_guard<std::mutex> lock(mBankMutex); mBanks[static_cast<int>(b->voice)] = std::move(b); }

  std::mutex mControl, mBankMutex;
  std::thread mThread;                          // guarded by mControl
  std::atomic<unsigned> mStop{0};
  std::atomic<bool> mRunning{false};
  std::vector<std::vector<float>> mHits;        // written by the builder threads (one slot each), else only while no builder runs
  int mRate = 0; unsigned mAbortGen = 0;        // guarded by mControl
  Voice909 mHitsVoice = Voice909::kCount;      // the voice mHits belongs to (as mHits)
  std::shared_ptr<const KnobBank909> mBanks[static_cast<int>(Voice909::Hc) + 1]; // by voice; guarded by mBankMutex
};

}  // namespace dgg
