// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
#include "PreviewScheduler.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace dgg {

namespace {
// Always-non-negative modulo (same as in Scheduler.cpp).
double PositiveMod(double a, double n) {
  double r = std::fmod(a, n);
  return r < 0.0 ? r + n : r;
}
}  // namespace

void PreviewScheduler::SetPattern(FullPattern pattern) {
  auto shared = std::make_shared<const FullPattern>(std::move(pattern));
  {
    std::lock_guard<std::mutex> lock(mPatternMutex);
    mPattern.swap(shared);
  }
  {
    std::lock_guard<std::mutex> lock(mVelMutex);
    mVelOverride.clear();
    mHasVelOverride.store(false, std::memory_order_relaxed);
  }
  // The previous pattern is released here, outside the lock, so the audio thread never waits for its deallocation.
}

uint64_t PreviewScheduler::VelocityKey(const std::string& trackId, double beatAbs) {
  const uint64_t beatKey = static_cast<uint64_t>(std::llround(beatAbs * 1.0e6));
  return std::hash<std::string>{}(trackId) ^ (beatKey * 0x9E3779B97F4A7C15ULL);
}

void PreviewScheduler::SetVelocities(const std::vector<VelocityEdit>& edits) {
  if (edits.empty()) return;
  std::lock_guard<std::mutex> lock(mVelMutex);
  for (const auto& e : edits) mVelOverride[VelocityKey(e.trackId, e.beatAbs)] = e.vel;
  mHasVelOverride.store(true, std::memory_order_relaxed);
}

std::shared_ptr<const FullPattern> PreviewScheduler::SnapshotPattern() const {
  std::lock_guard<std::mutex> lock(mPatternMutex);
  return mPattern;
}

void PreviewScheduler::Start(double startBeat, double loopStartBeat, double loopEndBeat) {
  mLoopStartBeat.store(loopStartBeat, std::memory_order_relaxed);
  mLoopEndBeat.store(loopEndBeat, std::memory_order_relaxed);
  mCurrentBeat.store(std::max(0.0, startBeat), std::memory_order_relaxed);
  // Release: Advance() acquires mPlaying, so once it sees true it also sees the start position and loop bounds stored above.
  mPlaying.store(true, std::memory_order_release);
}

void PreviewScheduler::Stop() {
  mPlaying.store(false, std::memory_order_relaxed);
}

void PreviewScheduler::Seek(double beat) {
  mCurrentBeat.store(std::max(0.0, beat), std::memory_order_relaxed);   // Advance() only persists its position if this value is unchanged
}

void PreviewScheduler::SetLoop(double loopStartBeat, double loopEndBeat) {
  mLoopStartBeat.store(loopStartBeat, std::memory_order_relaxed);
  mLoopEndBeat.store(loopEndBeat, std::memory_order_relaxed);
}

void PreviewScheduler::Advance(double bpm, int nFrames, double sampleRate, std::vector<DueEvent>& due, std::shared_ptr<const FullPattern>& keep) {
  const std::size_t first = due.size();

  if (!mPlaying.load(std::memory_order_acquire)) return;
  if (bpm <= 0.0 || nFrames <= 0 || sampleRate <= 0.0) return; // guards against a div-by-zero below

  keep = SnapshotPattern();
  const FullPattern* pattern = keep.get();
  if (!pattern || pattern->events.empty() || pattern->totalBeats <= 0.0) return;

  // Never wait for the UI thread here: without the lock the pattern's own velocities play for this block.
  std::unique_lock<std::mutex> velLock(mVelMutex, std::try_to_lock);
  const bool useVelOverride = velLock.owns_lock() && mHasVelOverride.load(std::memory_order_relaxed);

  double loopStart = mLoopStartBeat.load(std::memory_order_relaxed);
  double loopEnd    = mLoopEndBeat.load(std::memory_order_relaxed);
  if (loopEnd <= loopStart) { loopStart = 0.0; loopEnd = pattern->totalBeats; } // "no range defined" -> whole pattern, see Start()'s header comment
  const double loopLen = loopEnd - loopStart;

  const double samplesPerBeat = sampleRate * 60.0 / bpm;
  const double blockBeats     = nFrames / samplesPerBeat;

  const double beatAtBlockStart = mCurrentBeat.load(std::memory_order_relaxed);
  double beatPos = beatAtBlockStart;
  const double patternEnd = pattern->totalBeats;
  // A position before loopStart plays through linearly until it reaches loopStart; only then does looping start
  // (same convention as Scheduler::Advance). A position behind the loop's end (Start() puts it there to leave the loop)
  // plays on to the end of the pattern, then the loop takes over again.
  const bool behindLoop = beatPos >= loopEnd && loopEnd < patternEnd;
  if (!behindLoop && beatPos >= loopStart) {
    beatPos = loopStart + PositiveMod(beatPos - loopStart, loopLen);
  }

  beatPos = WalkBlockSegments(pattern->events, beatPos, blockBeats, loopStart,
    [&](double segStart, double, bool& wraps) {
      if (segStart >= loopEnd && loopEnd < patternEnd) { wraps = true; return patternEnd; }   // behind the loop: on to the end of the pattern, then back to loopStart
      if (segStart >= loopStart) { wraps = true; return loopEnd; }
      return loopStart;
    },
    [&](const PatternEvent& ev, double beatIntoBlock) {
      const int sampleOffset = std::clamp(static_cast<int>(std::lround(beatIntoBlock * samplesPerBeat)), 0, nFrames - 1);
      int vel = ev.vel;
      if (useVelOverride) {
        const auto found = mVelOverride.find(VelocityKey(ev.trackId, ev.beatAbs));
        if (found != mVelOverride.end()) vel = found->second;
      }
      due.push_back({&ev.trackId, vel, sampleOffset, ev.accent, ev.totalAcc, ev.strong});
    });

  // Persist the position for the next block, but only if Start() has not set a new one in the meantime.
  double expected = beatAtBlockStart;
  mCurrentBeat.compare_exchange_strong(expected, beatPos, std::memory_order_relaxed);

  std::sort(due.begin() + first, due.end(),
            [](const DueEvent& a, const DueEvent& b) { return a.sampleOffset < b.sampleOffset; });
}

}  // namespace dgg
