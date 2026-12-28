// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
#include "Scheduler.h"

#include <algorithm>
#include <cmath>

namespace dgg {

namespace {
// Always-non-negative modulo (std::fmod can return a negative result for
// a negative dividend, which C++'s % / fmod do NOT clean up for you the
// way JS's `((a % n) + n) % n` idiom does — this matches that JS idiom).
double PositiveMod(double a, double n) {
  double r = std::fmod(a, n);
  return r < 0.0 ? r + n : r;
}
}  // namespace

void Scheduler::SetPattern(FullPattern pattern) {
  auto shared = std::make_shared<const FullPattern>(std::move(pattern));
  std::lock_guard<std::mutex> lock(mPatternMutex);
  mPattern = std::move(shared);
}

std::shared_ptr<const FullPattern> Scheduler::SnapshotPattern() const {
  std::lock_guard<std::mutex> lock(mPatternMutex);
  return mPattern;
}

void Scheduler::Advance(double hostPpqPos, double bpm, bool transportIsPlaying,
                        int nFrames, double sampleRate,
                        double loopStartBeat, double loopEndBeat,
                        std::vector<DueEvent>& due, std::shared_ptr<const FullPattern>& keep) {
  const std::size_t first = due.size();

  // Stopped transport: nothing due, nothing to remember for later — see
  // the stateless design note in Scheduler.h.
  if (!transportIsPlaying) return;
  if (bpm <= 0.0 || nFrames <= 0 || sampleRate <= 0.0) return; // guards against a div-by-zero below

  keep = SnapshotPattern();
  const FullPattern* pattern = keep.get();
  if (!pattern || pattern->events.empty() || pattern->totalBeats <= 0.0) return;

  // "No own loop range defined" -> NO looping, play once and stay silent.
  // Host-synced playback should follow the host position without wrapping.
  bool hasLoop = loopStartBeat >= 0.0;
  double activeLoopStart = 0.0;
  double activeLoopEnd   = 0.0;
  double loopLen = 0.0;
  if (hasLoop) {
    activeLoopStart = loopStartBeat;
    activeLoopEnd   = loopEndBeat;
    loopLen = activeLoopEnd - activeLoopStart;
  }
  bool hasValidLoop = hasLoop && loopLen > 1e-9; // degenerate/zero-length range disables wrapping

  const double samplesPerBeat = sampleRate * 60.0 / bpm;
  const double blockBeats     = nFrames / samplesPerBeat;

  // Initial song-space position for this block. A host position before the loop range's start is never wrapped into
  // the range: it plays through linearly until it reaches activeLoopStart, and only then does looping start. So a host
  // reset to 0 starts at song bar 0 instead of jumping into an active loop range.
  double songPos = hostPpqPos;
  if (hasValidLoop && hostPpqPos >= activeLoopStart) {
    songPos = activeLoopStart + PositiveMod(hostPpqPos - activeLoopStart, loopLen);
  }

  WalkBlockSegments(pattern->events, songPos, blockBeats, activeLoopStart,
    [&](double segStart, double remaining, bool& wraps) {
      if (hasValidLoop && segStart >= activeLoopStart) { wraps = true; return activeLoopEnd; }
      if (hasValidLoop) return activeLoopStart;   // in front of the loop range: plays through until it reaches it
      return segStart + remaining;                // no loop: plays once, behind totalBeats there are no events
    },
    [&](const PatternEvent& ev, double beatIntoBlock) {
      const int sampleOffset = std::clamp(static_cast<int>(std::lround(beatIntoBlock * samplesPerBeat)), 0, nFrames - 1);
      due.push_back({&ev.trackId, ev.vel, sampleOffset, ev.accent, ev.totalAcc, ev.strong});
    });

  std::sort(due.begin() + first, due.end(),
            [](const DueEvent& a, const DueEvent& b) { return a.sampleOffset < b.sampleOffset; });
}


double Scheduler::CurrentPosition(double hostPpqPos, double loopStartBeat, double loopEndBeat) const {
  std::shared_ptr<const FullPattern> pattern = SnapshotPattern();
  if (!pattern || pattern->totalBeats <= 0.0) return hostPpqPos; // nothing to wrap against yet

  // Same derivation as songPos in Advance() (a position before the loop start is never wrapped).
  bool hasLoop = loopStartBeat >= 0.0;
  double activeLoopStart = 0.0;
  double activeLoopEnd   = 0.0;
  double loopLen = 0.0;
  if (hasLoop) {
    activeLoopStart = loopStartBeat;
    activeLoopEnd   = loopEndBeat;
    loopLen = activeLoopEnd - activeLoopStart;
  }
  bool hasValidLoop = hasLoop && loopLen > 1e-9;

  double songPos = hostPpqPos;
  if (hasValidLoop && hostPpqPos >= activeLoopStart) {
    songPos = activeLoopStart + PositiveMod(hostPpqPos - activeLoopStart, loopLen);
  }
  return songPos;
}

}  // namespace dgg
