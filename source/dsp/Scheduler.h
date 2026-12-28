// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
#pragma once

// Scheduler — real-time, host-synced playback of a compiled FullPattern.
//
// Stateless: Advance() derives the current position from the host's PPQ
// position on every call. Host rewind / reposition / host-loop are handled
// implicitly — there is no internal cursor.
//
// Two loop concepts:
//   - Host transport loop: handled automatically by the stateless design.
//   - DrumGroover's own loop range (loopStartBeat/loopEndBeat): an internal
//     musical loop applied *on top* of the host position. Playback wraps
//     within this range once the host position enters it; positions before
//     loopStartBeat play normally without wrapping.
//
// Beats are in quarter‑note units (Grid.denominator==4), matching iPlug2's
// PPQ position.

#include <algorithm>
#include <memory>
#include <mutex>
#include <vector>

#include "Types.h"

namespace dgg {

// One event due for triggering inside the current ProcessBlock call.
struct DueEvent {
  const std::string* trackId;  // points into the pattern Advance() handed out in 'keep'; valid as long as the caller holds it
  int         vel;
  int         sampleOffset; // offset within this block (0..nFrames-1)
  bool        accent = false;
  int         totalAcc = 0;      // see PatternEvent
  bool        strong = false;    // see PatternEvent
};

// The beat range of one block, walked in segments that end at the loop boundaries; both schedulers use it.
//   pos          song position at the start of the block
//   wrapTo       where a wrapping segment continues
//   segmentEnd   double(double segStart, double remainingBeats, bool& wraps): song position at which the segment from segStart ends
//   onEvent      void(const PatternEvent&, double beatIntoBlock), in beat order per segment
// 'events' are sorted ascending by beatAbs. Returns the position behind the block. Normally one segment (two across a wrap point);
// remainingBeats shrinks by each segment's length, and a segment of no length ends the walk (zero-length loop edge case).
template <class SegmentEnd, class OnEvent>
double WalkBlockSegments(const std::vector<PatternEvent>& events, double pos, double blockBeats, double wrapTo, SegmentEnd segmentEnd, OnEvent onEvent) {
  auto beatLess = [](const PatternEvent& ev, double beat) { return ev.beatAbs < beat; };
  double remainingBeats = blockBeats;
  double consumedBeats  = 0.0;   // how far into this block (in beats) the walk is
  while (remainingBeats > 1e-9) {
    const double segStart = pos;
    bool wraps = false;
    const double segEnd    = segmentEnd(segStart, remainingBeats, wraps);
    const double available = std::max(0.0, segEnd - segStart);
    const double segLen    = std::min(available, remainingBeats);

    const auto lo = std::lower_bound(events.begin(), events.end(), segStart, beatLess);
    const auto hi = std::lower_bound(events.begin(), events.end(), segStart + segLen, beatLess);
    for (auto it = lo; it != hi; ++it) onEvent(*it, consumedBeats + (it->beatAbs - segStart));

    consumedBeats  += segLen;
    remainingBeats -= segLen;

    if (available <= 1e-9) break;
    pos = (segLen >= available - 1e-9 && wraps) ? wrapTo : segStart + segLen;
  }
  return pos;
}

class Scheduler {
public:
  // Replaces the compiled pattern to play. Called from the UI thread when
  // the arrangement changes. Internally guarded by a mutex that only copies
  // a shared_ptr; not held across event search, so it does not block audio.
  void SetPattern(FullPattern pattern);

  // Called once per ProcessBlock, before any Trigger() calls.
  // Appends all events due, with their sample offsets (sorted ascending among themselves), to 'due' and hands the pattern
  // they point into to 'keep'. The caller reuses both, so a block allocates nothing while 'due' has room.
  //
  // Parameters:
  //   hostPpqPos          – host PPQ position at the START of the block
  //   bpm                 – current host tempo
  //   transportIsPlaying  – if false, appends nothing
  //   nFrames, sampleRate – block size and sample rate
  //   loopStartBeat       – own loop start (beats); < 0 means no loop
  //   loopEndBeat         – own loop end (beats); must be > loopStartBeat if used
  void Advance(double hostPpqPos, double bpm, bool transportIsPlaying,
               int nFrames, double sampleRate,
               double loopStartBeat, double loopEndBeat,
               std::vector<DueEvent>& due, std::shared_ptr<const FullPattern>& keep);

  // Returns the song‑space position (wrapped through own loop range) that
  // corresponds to the given host PPQ position. Used for UI cursor feedback.
  // Safe to call from the UI thread; cheap (no event search).
  double CurrentPosition(double hostPpqPos, double loopStartBeat, double loopEndBeat) const;

private:
  // Returns a snapshot of the current pattern under the mutex.
  std::shared_ptr<const FullPattern> SnapshotPattern() const;

  std::shared_ptr<const FullPattern> mPattern;
  mutable std::mutex                 mPatternMutex;
};

} // namespace dgg