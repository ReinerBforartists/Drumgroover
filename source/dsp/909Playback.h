// TR-909 fast voices: playback of baked sets.
//
// A hit looks up the baked variants of its set (voice, knob state, accent code, noise path, sample rate, model version) in the pool and plays
// one at random. There is no live synthesis for these voices: a hit without a baked set is silent, is counted, and its set is put in the miss
// queue, which the plugin's cache drain turns into a bake.
//
// Fixed knob state: the models are the Nava circuit at its fixed knob positions; the knob state of the key (`params`) is always 0.
#pragma once
#include "909AccentPlan.h"
#include "909PotParams.h"
#include "909LiveHost.h"
#include "909NoiseStream.h"
#include "808VariantPoolCache.h"
#include "DrumVoice.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <string>

namespace dgg {

struct SetKeyHash909
{
  size_t operator()(const SetKey909& k) const
  {
    uint64_t h = k.params * 0x9E3779B97F4A7C15ULL;
    h ^= (static_cast<uint64_t>(k.voice) << 56) ^ (static_cast<uint64_t>(k.accentCode) << 40) ^ (static_cast<uint64_t>(k.noise) << 36) ^ (static_cast<uint64_t>(k.sampleRateHz) << 8);
    h ^= h >> 33; h *= 0xFF51AFD7ED558CCDULL; h ^= h >> 33;
    return static_cast<size_t>(h);
  }
};

class VariantPool909 : public VariantPoolCache808<SetKey909, SetKeyHash909>
{
public:
  static VariantPool909& Instance() { static VariantPool909 inst; return inst; }
};

// Voltage of the circuit output to sample value: the working scale of the project is reference dBFS = deck dBV (tools handoff R47).
constexpr double kVoltToSample909 = 1.0;

// Accent codes of a voice whose accent is validated (AccentRuns909 gives runs), ascending; returns how many.
inline int ValidCodes909(Voice909 v, int out[kMaxAccentCode909 + 1])
{
  int n = 0; AccentRun909 r[2];
  for (int c = 0; c <= kMaxAccentCode909; ++c) if (AccentRuns909(v, c, r) > 0) out[n++] = c;
  return n;
}

// The accent codes a voice plays are spread over its validated codes, not over 0..127: the velocity range 0..1 covers exactly the supported
// accent range (the quietest hit is the lowest validated code, the loudest code 127) and the level rises steadily with the velocity, without a
// jump into a range that has no model. The velocity is quantised to kVelocityLevels909 levels, so a voice uses at most that many sets.
// The PCM voices do not depend on the code (kPcmAccentInputVolts909): every velocity plays the one set at code 127.
constexpr int kVelocityLevels909 = 8;
inline int CodeForVelocity909(Voice909 v, double velocity01)
{
  if (IsPcmVoice909(v)) return kMaxAccentCode909;
  int codes[kMaxAccentCode909 + 1]; const int n = ValidCodes909(v, codes);
  const int level = static_cast<int>(std::lround(std::clamp(velocity01, 0.0, 1.0) * (kVelocityLevels909 - 1)));
  return codes[static_cast<int>(std::lround(static_cast<double>(level) * (n - 1) / (kVelocityLevels909 - 1)))];
}

// Sets that a hit found missing: written by the audio thread, read by the cache drain (one producer, one consumer, no locks).
class MissQueue909
{
public:
  static MissQueue909& Instance() { static MissQueue909 q; return q; }
  bool Push(const SetKey909& k)
  {
    const unsigned t = mTail.load(std::memory_order_relaxed), n = (t + 1) % kSize;
    if (n == mHead.load(std::memory_order_acquire)) return false;   // full: the miss is dropped, the next hit of the set reports it again
    mItems[t] = k; mTail.store(n, std::memory_order_release); return true;
  }
  bool Pop(SetKey909& k)
  {
    const unsigned h = mHead.load(std::memory_order_relaxed);
    if (h == mTail.load(std::memory_order_acquire)) return false;
    k = mItems[h]; mHead.store((h + 1) % kSize, std::memory_order_release); return true;
  }
private:
  static constexpr unsigned kSize = 64;
  SetKey909 mItems[kSize]; std::atomic<unsigned> mHead{0}, mTail{0};
};

// The accent code, noise path and rate of the last hit of each voice (written by the audio thread): the knob drag renders its preview sample for that kind of hit as soon as the knob rests, not only at the next hit.
struct LastHit909 { std::atomic<int> accentCode{-1}, noise{0}, sampleRateHz{0}; };
inline LastHit909& LastHitOf909(Voice909 v) { static LastHit909 a[static_cast<int>(Voice909::kCount)]; return a[static_cast<int>(v)]; }

// A preview sample that is still being rendered: the output of its model runs as far as it is finished (the blend of the accent runs of every sample that all runs have reached). The buffer has its final size from
// the start and is only written beyond `len`, so the audio thread reads [0, len) without a lock. A hit that starts before the sample is complete plays what exists and is silent for the rest (it keeps its time).
class PreviewPartial909
{
public:
  PreviewPartial909(size_t samples, const AccentRun909* runs, int nRuns) : data(samples, 0.0f), mRuns(nRuns) { for (int i = 0; i < nRuns && i < 2; ++i) mAcc[i] = runs[i]; }
  std::vector<float> data;               // final size; [0, len) is written
  std::atomic<size_t> len{0};            // finished samples
  std::atomic<bool> done{false};         // the complete sample is stored (len == data.size())
  // Run `run` (0 / 1: the accent run) finished samples [k0, k0 + n) of its output.
  void PushRun(int run, size_t k0, const float* y, size_t n)
  {
    std::lock_guard<std::mutex> lock(mMutex);
    if (run < 0 || run >= mRuns || k0 != mY[run].size() || done.load(std::memory_order_relaxed)) return;
    mY[run].insert(mY[run].end(), y, y + n);
    size_t avail = mY[0].size(); if (mRuns == 2) avail = std::min(avail, mY[1].size());
    avail = std::min(avail, data.size());
    const size_t from = len.load(std::memory_order_relaxed);
    for (size_t k = from; k < avail; ++k)
      data[k] = mRuns == 1 ? mY[0][k] : static_cast<float>(mAcc[0].weight * static_cast<double>(mY[0][k]) + mAcc[1].weight * static_cast<double>(mY[1][k]));   // MixAccentRuns909
    if (avail > from) len.store(avail, std::memory_order_release);
  }
  // The complete sample (the same samples): ends the partial state.
  void Finish(const std::vector<float>& full)
  {
    std::lock_guard<std::mutex> lock(mMutex);
    if (full.size() == data.size()) { const size_t from = len.load(std::memory_order_relaxed); std::copy(full.begin() + static_cast<std::ptrdiff_t>(from), full.end(), data.begin() + static_cast<std::ptrdiff_t>(from)); len.store(data.size(), std::memory_order_release); }
    done.store(true, std::memory_order_release);
  }
private:
  std::mutex mMutex; std::vector<float> mY[2]; AccentRun909 mAcc[2]; int mRuns;
};

// The preview sample of a knob drag (not part of the cache): one per voice, the sound of the pot state the knob is at, played by every hit of that pot state until another preview sample replaces it.
// It is baked in the background while the knob moves (one hit) and is independent of the cache sets, which are baked after the release. While it renders, its finished part is already played (PreviewPartial909).
class PreviewSample909
{
public:
  static PreviewSample909& Instance() { static PreviewSample909 inst; return inst; }
  void Set(Voice909 v, uint64_t params, std::vector<float> samples)
  {
    SetRendered(nullptr, v, params, std::move(samples));
  }
  // The rendered sample of the hit `key` (accent code, noise path and rate are kept for Derive).
  void SetRendered(const SetKey909& key, std::vector<float> samples) { SetRendered(&key, key.voice, key.params, std::move(samples)); }
  // The sample of a request that only moves the Level pot: the rendered sample of the same hit at another level times q / q0 (the level pot is a pure divider of the output). False when the voice has no
  // rendered sample of the same hit and the same other pots, or it was rendered at level 0.
  bool Derive(const SetKey909& key)
  {
    const int li = LevelPot909(key.voice); if (li < 0) return false;
    std::shared_ptr<const std::vector<float>> base; int baseQ = 0;
    {
      std::lock_guard<std::mutex> lock(mMutex); const Slot& s = mSlot[static_cast<int>(key.voice)];
      const uint64_t others = ~(0xFFull << (8 * li));
      if (!s.base || !s.hasMeta || s.baseQ <= 0 || s.meta.accentCode != key.accentCode || s.meta.noise != key.noise || s.meta.sampleRateHz != key.sampleRateHz || (s.baseParams & others) != (key.params & others)) return false;
      base = s.base; baseQ = s.baseQ;
    }
    const double r = static_cast<double>(LevelQ(key.params, li)) / static_cast<double>(baseQ);
    auto out = std::make_shared<std::vector<float>>(base->size());
    for (size_t i = 0; i < out->size(); ++i) (*out)[i] = static_cast<float>(static_cast<double>((*base)[i]) * r);
    std::lock_guard<std::mutex> lock(mMutex); Slot& s = mSlot[static_cast<int>(key.voice)];
    if (s.base != base) return false;   // replaced meanwhile
    s.params = key.params; s.buf = std::move(out); s.partial = nullptr; s.approx = false; return true;
  }
  // A sample put together from reference hits (909KnobReference.h): plays for this pot state until the circuit render of the state replaces it. The rendered sample Derive works from is kept.
  void SetApprox(Voice909 v, uint64_t params, std::vector<float> samples)
  {
    auto buf = std::make_shared<const std::vector<float>>(std::move(samples));
    std::lock_guard<std::mutex> lock(mMutex); Slot& s = mSlot[static_cast<int>(v)];
    s.params = params; s.buf = std::move(buf); s.partial = nullptr; s.approx = true;
  }
  // True when the sample of this pot state is a circuit render (or derived from one), not one put together from reference hits.
  bool IsExact(Voice909 v, uint64_t params)
  {
    std::lock_guard<std::mutex> lock(mMutex); const Slot& s = mSlot[static_cast<int>(v)];
    return s.buf && s.params == params && !s.approx;
  }
  // The sample being rendered for this pot state starts: replaces the sample of the voice (hits of this pot state play its finished part).
  std::shared_ptr<PreviewPartial909> Begin(Voice909 v, uint64_t params, size_t samples, const AccentRun909* runs, int nRuns)
  {
    std::lock_guard<std::mutex> lock(mMutex); Slot& s = mSlot[static_cast<int>(v)];
    if (s.buf && s.params == params) return nullptr;   // a complete sample of this pot state stands: it plays until the new one replaces it
    auto p = std::make_shared<PreviewPartial909>(samples, runs, nRuns);
    s = Slot(); s.params = params; s.partial = p;
    return p;
  }
  // The pot state's render stopped without a sample (Pause / Close): its partial sample goes.
  void DropPartial(Voice909 v, uint64_t params)
  {
    std::lock_guard<std::mutex> lock(mMutex); Slot& s = mSlot[static_cast<int>(v)];
    if (s.partial && s.params == params && !s.buf) s = Slot();
  }
  // The complete preview sample of the voice when it was made for this pot state, else nullptr.
  std::shared_ptr<const std::vector<float>> Get(Voice909 v, uint64_t params)
  {
    std::lock_guard<std::mutex> lock(mMutex); const Slot& s = mSlot[static_cast<int>(v)];
    return s.buf && s.params == params ? s.buf : nullptr;
  }
  // The sample of the voice composed from reference hits, whatever its pot state: stands in while the one of the newest knob position is being composed.
  std::shared_ptr<const std::vector<float>> LatestApprox(Voice909 v)
  {
    std::lock_guard<std::mutex> lock(mMutex); const Slot& s = mSlot[static_cast<int>(v)];
    return s.approx ? s.buf : nullptr;
  }
  // The sample of this pot state that is still being rendered, else nullptr.
  std::shared_ptr<PreviewPartial909> GetPartial(Voice909 v, uint64_t params)
  {
    std::lock_guard<std::mutex> lock(mMutex); const Slot& s = mSlot[static_cast<int>(v)];
    return s.partial && s.params == params ? s.partial : nullptr;
  }
  void Clear() { std::lock_guard<std::mutex> lock(mMutex); for (Slot& s : mSlot) s = Slot(); }
private:
  // buf: the sample played for `params`; base: the rendered sample it derives from (buf itself unless Derive made it) with its pots, level and hit (meta).
  struct Slot { uint64_t params = 0; std::shared_ptr<const std::vector<float>> buf; std::shared_ptr<PreviewPartial909> partial; std::shared_ptr<const std::vector<float>> base; uint64_t baseParams = 0; int baseQ = 0; SetKey909 meta; bool hasMeta = false; bool approx = false; };
  static int LevelQ(uint64_t params, int li) { return static_cast<int>((params >> (8 * li)) & 0xFF) ^ kPotNominalQ909; }
  void SetRendered(const SetKey909* key, Voice909 v, uint64_t params, std::vector<float> samples)
  {
    std::shared_ptr<PreviewPartial909> part;
    {
      std::lock_guard<std::mutex> lock(mMutex); Slot& s = mSlot[static_cast<int>(v)];
      if (s.partial && s.params == params) part = s.partial;
    }
    if (part) part->Finish(samples);   // hits that already play the partial sample go on with the complete one
    auto buf = std::make_shared<const std::vector<float>>(std::move(samples));
    std::lock_guard<std::mutex> lock(mMutex); Slot& s = mSlot[static_cast<int>(v)];
    s = Slot(); s.params = params; s.buf = buf;
    const int li = LevelPot909(v);
    if (key && li >= 0) { s.base = buf; s.baseParams = params; s.baseQ = LevelQ(params, li); s.meta = *key; s.hasMeta = true; }
  }
  std::mutex mMutex; Slot mSlot[static_cast<int>(Voice909::kCount)];
};

// True while a circuit knob of a 909 voice is being moved (set by the plugin on every knob edit, cleared on the release): hits then play the temporary sample of the current pot state, never a cache set.
inline std::atomic<bool>& KnobEditing909() { static std::atomic<bool> f{false}; return f; }

class CachedVoice909 : public DrumVoice
{
public:
  explicit CachedVoice909(Voice909 v = Voice909::Bd) : mVoice(v) {}
  Voice909 voice() const { return mVoice; }
  void SetVoice(Voice909 v) { mVoice = v; }
  void SetNoisePath(NoisePath909 p) { mNoise = p; }

  ~CachedVoice909() override { EndHit(); }
  void SetSampleRate(double sr) override { DrumVoice::SetSampleRate(sr); if (IsPcmVoice909(mVoice)) mLiveBuf.reserve(static_cast<size_t>(sr * (HitSeconds909(mVoice) + 0.05))); }   // the buffer of a live hit is allocated here (not on the audio thread at the first hit)
  void Trigger(double velocity01) override
  {
    std::vector<float> carry; if (mBankSrc && mPos < mLiveBuf.size()) carry.assign(mLiveBuf.begin() + static_cast<std::ptrdiff_t>(mPos), mLiveBuf.end());   // samples this voice had computed but not played: a retrigger of the same voice keeps them
    EndHit(); mAge = 0; mFadeIn = false; mFadeOutFrom = -1; mGrabFrom = -1;
    SetKey909 k; k.voice = mVoice; k.params = Params(); k.noise = mNoise; k.sampleRateHz = static_cast<int>(std::lround(mSampleRate));
    k.accentCode = CodeForVelocity909(mVoice, velocity01);
    { LastHit909& lh = LastHitOf909(mVoice); lh.accentCode.store(k.accentCode, std::memory_order_relaxed); lh.noise.store(static_cast<int>(k.noise), std::memory_order_relaxed); lh.sampleRateHz.store(k.sampleRateHz, std::memory_order_relaxed); }
    if (IsPcmVoice909(mVoice))   // hi-hats, crash, ride: computed live by a source of the bank, no cache (falls back to the cache path while the bank is not ready or all its sources are busy)
    {
      mRate = std::clamp(pitchRatio * basePitch, 0.25, 4.0); mPos = 0; mFrac = 0.0;
      const void* prev = nullptr;
      if (LiveSource909* s = LiveBank909::Instance().Acquire(mVoice, this, &prev))
      {
        mLiveBuf.clear(); mLiveDone = false;
        if (prev) static_cast<CachedVoice909*>(const_cast<void*>(prev))->HandOverTo(*this);   // the hit that ran on the source ends; what it had computed and not played continues here
        else mLiveBuf.assign(carry.begin(), carry.end());
        s->SetStreamKnot(NoiseStream909::TriggerKnot(mSampleRate));   // the shared noise stream at the trigger position (sources without a noise stream ignore it)
        if (s->Start(k.voice, k.accentCode, k.noise, 1, k.sampleRateHz, HitSeconds909(mVoice), k.params)) { mBankSrc = s; mLiveOn = true; mLiveBuf.reserve(static_cast<size_t>(mSampleRate * (HitSeconds909(mVoice) + 0.05))); return; }
        LiveBank909::Instance().Release(mVoice, s, this); mLiveBuf.clear();
      }
    }
    // While a knob is being moved nothing of the cache is played: the hit takes the temporary sample of the current pot state (in memory, one per voice). Otherwise the cache set of the pot state plays, and
    // until it is baked the temporary sample.
    const bool cacheState = !KnobEditing909().load(std::memory_order_relaxed);
    mBuf = cacheState ? PickVariant(k) : nullptr; mPos = 0; mFrac = 0.0;
    mRate = std::clamp(pitchRatio * basePitch, 0.25, 4.0);
    if (!mBuf)
    {
      // No baked set: not editing: the miss is reported so that the set gets baked; editing: so that the temporary sample gets made (once, when none of this pot state exists).
      mBuf = PreviewSample909::Instance().Get(mVoice, k.params);   // (the PCM voices have no noise: a preview sample is the hit)
      if (!mBuf) mPartial = PreviewSample909::Instance().GetPartial(mVoice, k.params);   // being rendered: the finished part plays
      if (!mBuf && !mPartial && !cacheState) mBuf = PreviewSample909::Instance().LatestApprox(mVoice);   // editing: never a live computation while a composed sample exists
      if (cacheState || (!mBuf && !mPartial)) { ++mMisses; MissQueue909::Instance().Push(k); }
    }
    if (!mBuf && !mPartial)
    {
      // The first hit is computed live, on the audio thread (909LiveHost.h), however long the model takes.
      static std::atomic<unsigned> liveCounter{0};
      mLiveBuf.clear(); mLiveDone = false;
      mLiveOn = LiveSynth909::Instance().Start(this, k, NoiseSeed909(1 + static_cast<int>(liveCounter.fetch_add(1, std::memory_order_relaxed) % 7)), HitSeconds909(mVoice), NoiseStream909::TriggerKnot(mSampleRate));   // the shared noise stream at the trigger position (the seed only matters without a stream)
      if (mLiveOn) mLiveBuf.reserve(static_cast<size_t>(mSampleRate * (HitSeconds909(mVoice) + 0.05)));
    }
  }
  void Process(double* out, int nFrames) override
  {
    if (!mFadeIn && mFadeOutFrom < 0 && mGrabFrom < 0) { Render(out, nFrames); mAge += nFrames; return; }
    // handover between two hits of one circuit: linear from kHandover0 to kHandover1 after the trigger of the new hit; the hand clap and the PCM voices start at once, so they switch at the trigger
    const bool atOnce = mVoice == Voice909::Hc || IsPcmVoice909(mVoice);
    const double from = atOnce ? -1.0 : kHandover0 * mSampleRate, span = atOnce ? 1.0 : (kHandover1 - kHandover0) * mSampleRate;
    for (int pos = 0; pos < nFrames && IsActive(); )
    {
      double tmp[64] = {}; const int n = std::min(64, nFrames - pos);
      Render(tmp, n);
      for (int i = 0; i < n; ++i)
      {
        double g = mFadeIn ? std::clamp((static_cast<double>(mAge + i) - from) / span, 0.0, 1.0) : 1.0;
        if (mFadeOutFrom >= 0) g *= 1.0 - std::clamp((static_cast<double>(mAge + i - mFadeOutFrom) - from) / span, 0.0, 1.0);
        if (mGrabFrom >= 0) g *= std::exp(std::log(0.001) * static_cast<double>(mAge + i - mGrabFrom) / (kGrabSec * mSampleRate));
        out[pos + i] += g * tmp[i];
      }
      mAge += n; pos += n;
      if (mGrabFrom >= 0 && static_cast<double>(mAge - mGrabFrom) >= kGrabSec * mSampleRate) EndHit();
      if (mFadeOutFrom >= 0 && static_cast<double>(mAge - mFadeOutFrom) >= from + span) EndHit();
    }
  }
  // A new hit of the same circuit replaces this one (Retire: this hit hands over) or this hit replaces another one (TakeOver).
  void Retire() { if (mFadeOutFrom < 0) mFadeOutFrom = mAge; }
  void TakeOver() { mFadeIn = true; }
  // The player grabs the cymbal: a short fade (Choke() cuts at once, for a circuit that takes over).
  void Grab() { if (IsActive() && mGrabFrom < 0) mGrabFrom = mAge; }
  // The circuit of this voice replaces a sounding hit at a retrigger (shown against NGSpice for bass drum, snare, hand clap, hi-hats, crash and ride); the toms sum their hits.
  static bool ReplacesOnRetrigger(Voice909 v) { return v == Voice909::Bd || v == Voice909::Sd || v == Voice909::Hc || IsPcmVoice909(v); }
private:
  static constexpr size_t kPartialFade = 96;   // samples (2 ms)
  static constexpr double kHandover0 = 0.3e-3, kHandover1 = 1.0e-3;   // seconds after the new trigger
  static constexpr double kGrabSec = 0.04;   // to -60 dB
  long mAge = 0, mFadeOutFrom = -1, mGrabFrom = -1; bool mFadeIn = false;
  void Render(double* out, int nFrames)
  {
    const float* b; size_t n; bool complete;
    if (mBuf) { b = mBuf->data(); n = mBuf->size(); complete = true; }
    else if (mPartial) { complete = mPartial->done.load(std::memory_order_acquire); n = mPartial->len.load(std::memory_order_acquire); b = mPartial->data.data(); }   // (done first: a complete sample has its full length)
    else if (mLiveOn)
    {
      // the live hit computes the samples this block needs
      // at the original pitch exactly the samples of this block, transposed with a margin for the interpolation: the first block of a hit computes no more than it needs
      const size_t need = mPos + (std::fabs(mRate - 1.0) < 1e-12 ? static_cast<size_t>(nFrames) : static_cast<size_t>(nFrames * std::max(1.0, mRate)) + 8);
      while (!mLiveDone && mLiveBuf.size() < need)
      {
        const int chunk = static_cast<int>(std::min<size_t>(256, need - mLiveBuf.size()));
        float tmp[256]; const int g = mBankSrc ? mBankSrc->Pull(tmp, chunk) : LiveSynth909::Instance().Pull(this, tmp, chunk);
        mLiveBuf.insert(mLiveBuf.end(), tmp, tmp + g);
        if (g < chunk) mLiveDone = true;
      }
      b = mLiveBuf.data(); n = mLiveBuf.size(); complete = mLiveDone;
    }
    else return;
    if (std::fabs(mRate - 1.0) < 1e-12)
    {
      int i = 0; const bool waiting = mPartial && !complete;
      for (; i < nFrames && mPos < n; ++i, ++mPos)
      {
        // the end of the finished part of a sample that is still rendering fades out (no click where the hit runs into the frontier)
        const double g = waiting && n - mPos < kPartialFade ? static_cast<double>(n - mPos) / static_cast<double>(kPartialFade) : 1.0;
        out[i] += kVoltToSample909 * g * static_cast<double>(b[mPos]);
      }
      if (waiting) mPos += static_cast<size_t>(nFrames - i);   // not rendered yet: silent, the hit keeps its time
    }
    else
    {
      // transposition: the baked set is read at pitchRatio samples per output sample (Catmull-Rom between the neighbours)
      auto at = [&](long j) { return (j < 0 || j >= static_cast<long>(n)) ? 0.0 : static_cast<double>(b[static_cast<size_t>(j)]); };
      const bool waiting = mPartial && !complete;   // a partial sample: the hit goes on in silence beyond its finished part
      for (int i = 0; i < nFrames && (mPos < n || waiting); ++i)
      {
        const long j = static_cast<long>(mPos); const double t = mFrac;
        if (!complete && static_cast<size_t>(j) + 2 >= n) { if (!mPartial) break; mFrac += mRate; const size_t adv0 = static_cast<size_t>(mFrac); mPos += adv0; mFrac -= static_cast<double>(adv0); continue; }   // a partial sample: silent beyond its finished part
        const double y0 = at(j - 1), y1 = at(j), y2 = at(j + 1), y3 = at(j + 2);
        out[i] += kVoltToSample909 * (y1 + 0.5 * t * (y2 - y0 + t * (2.0 * y0 - 5.0 * y1 + 4.0 * y2 - y3 + t * (3.0 * (y1 - y2) + y3 - y0))));
        mFrac += mRate;
        const size_t adv = static_cast<size_t>(mFrac); mPos += adv; mFrac -= static_cast<double>(adv);
      }
    }
    if (mPos >= n && complete) EndHit();
    else if (mPartial && mPos >= mPartial->data.size()) EndHit();   // a partial sample that never completed (its render was stopped) ends with its length
  }
public:
  bool IsActive() const override { return mBuf != nullptr || mPartial != nullptr || mLiveOn; }
  void Choke() { EndHit(); }
  // Variant slot of a trigger at stream position `sample`: voices triggered at the same sample get the same slot (the same stretch of the shared noise stream, StreamKnot909), other positions an independent one.
  static int SlotOfTrigger(uint64_t sample, int slots)
  {
    uint64_t z = sample + 0x9E3779B97F4A7C15ULL; z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL; z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL; z ^= z >> 31;
    return 1 + static_cast<int>(z % static_cast<uint64_t>(std::max(slots, 1)));
  }
  // Cache hit of the circuit voices: the variant of the slot of this trigger; while that slot is not baked or loaded, any ready variant. The PCM voices have one variant.
  static std::shared_ptr<const std::vector<float>> PickVariant(const SetKey909& k)
  {
    VariantPool909& pool = VariantPool909::Instance();
    if (!IsPcmVoice909(k.voice)) if (auto b = pool.GetBySlot(k, SlotOfTrigger(NoiseStream909::Sample(), pool.TargetVariantCount()))) return b;
    return pool.GetRandom(k);
  }
  unsigned misses() const { return mMisses; }

  // Circuit pots of the voice (0..1, 909PotParams.h): a set is baked for one pot state, the state is part of the set key. Level is the output pot of the circuit (VR12 / HC VR20), not a gain.
  double tuneKnob = 0.5, decayKnob = 0.5, attackKnob = 0.5, toneKnob = 0.5, snappyKnob = 0.5, levelKnob = 0.5;
  // The pots in the order of the generator (909PotParams.h).
  void PotValues(double* p) const
  {
    switch (mVoice)
    {
      case Voice909::Lt: case Voice909::Mt: case Voice909::Ht: p[0] = tuneKnob; p[1] = decayKnob; p[2] = levelKnob; break;
      case Voice909::Bd: p[0] = tuneKnob; p[1] = attackKnob; p[2] = levelKnob; p[3] = decayKnob; break;
      case Voice909::Sd: p[0] = tuneKnob; p[1] = toneKnob; p[2] = levelKnob; p[3] = snappyKnob; break;
      case Voice909::Hc: p[0] = levelKnob; break;
      case Voice909::Cr: case Voice909::Ri: p[0] = levelKnob; p[1] = tuneKnob; break;
      case Voice909::Hh: case Voice909::Ho: p[0] = levelKnob; p[1] = decayKnob; break;   // Level VR22; Decay VR21 (Closed) / VR23 (Open)
      default: break;
    }
  }
  uint64_t Params() const { double p[8] = {0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5}; PotValues(p); return PackPots909(mVoice, p); }
  // Card keys of the 909 circuit pots (909Kit.h ControlsJson909): own keys, so that the knobs of the 808 circuit of the same row keep their values.
  static bool IsPotName(const std::string& n) { return n == "tune909" || n == "decay909" || n == "attack909" || n == "tone909" || n == "snappy909" || n == "level909"; }
  // Sets a circuit pot by its card key; false for a key that is not a pot (the caller handles Pitch).
  bool SetPot(const std::string& name, double v)
  {
    v = std::clamp(v, 0.0, 1.0);
    if (name == "tune909") tuneKnob = v;
    else if (name == "decay909") decayKnob = v;
    else if (name == "attack909") attackKnob = v;
    else if (name == "tone909") toneKnob = v;
    else if (name == "snappy909") snappyKnob = v;
    else if (name == "level909") levelKnob = v;
    else return false;
    return true;
  }
  double pitchRatio = 1.0;   // digital transpose of the baked set (not a circuit knob)
  double basePitch = 1.0;    // fixed transposition of the instrument (the floor toms are the low tom pitched down, 909Kit.h); the Pitch knob acts on top of it
private:
  Voice909 mVoice; NoisePath909 mNoise = NoisePath909::Reference5us;
  void EndHit() { mBuf.reset(); mPartial.reset(); if (mBankSrc) { LiveBank909::Instance().Release(mVoice, mBankSrc, this); mBankSrc = nullptr; mLiveOn = false; } else if (mLiveOn) { LiveSynth909::Instance().Release(this); mLiveOn = false; } }
  // Another voice takes over the bank source this hit runs on: it continues with the samples this hit had computed and not played yet; this hit ends.
  void HandOverTo(CachedVoice909& next)
  {
    if (mPos < mLiveBuf.size()) next.mLiveBuf.assign(mLiveBuf.begin() + static_cast<std::ptrdiff_t>(mPos), mLiveBuf.end());
    mBankSrc = nullptr; mLiveOn = false; mLiveBuf.clear(); mPos = 0; mFrac = 0.0;
  }
  LiveSource909* mBankSrc = nullptr;   // the source of the live bank this hit runs on (PCM voices)
  std::shared_ptr<const std::vector<float>> mBuf; std::shared_ptr<PreviewPartial909> mPartial; std::vector<float> mLiveBuf; bool mLiveOn = false, mLiveDone = false; size_t mPos = 0; unsigned mMisses = 0;
  double mFrac = 0.0, mRate = 1.0;
};

// After pool.Trigger returned `idx`: if that hit sounds and its circuit replaces on a retrigger, it takes over from every other sounding hit of the pools of this circuit (`others` calls its argument once per pool).
template <class Pool, class ForEachPool>
inline void HandOver909(Pool& pool, int idx, ForEachPool&& others)
{
  CachedVoice909& next = pool.Voices()[static_cast<size_t>(idx)];
  if (!next.IsActive() || !CachedVoice909::ReplacesOnRetrigger(next.voice())) return;
  bool replaced = false;
  others([&](Pool& p) { for (auto& v : p.Voices()) if (&v != &next && v.IsActive()) { v.Retire(); replaced = true; } });
  if (replaced) next.TakeOver();
}

}  // namespace dgg
