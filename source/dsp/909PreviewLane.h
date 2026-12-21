// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
#pragma once
#ifdef _WIN32
#include <windows.h>
#endif
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

// Execution lane of the temporary preview samples of a knob drag (Enqueue909Preview): its own queue and its own threads, so a preview never waits behind
// the jobs of a cache bake in the baker's queue (808VariantPoolBaker.h). The threads render with their own thread_local model runners like the baker's
// workers; nothing else is shared with the baker.
namespace dgg
{

class PreviewLane909
{
public:
  static PreviewLane909& Instance() { static PreviewLane909 inst; return inst; }

  // The threads start with the first job.
  void Enqueue(std::function<void()> job)
  {
    mPending.fetch_add(1);
    {
      std::lock_guard<std::mutex> lock(mMutex);
      StartThreadsLocked();
      mQueue.push_back(std::move(job));
    }
    mCv.notify_one();
  }

  // A job for the time the lane has nothing else to do (it is taken only when no preview job waits, is not counted by Busy, and has to stop itself when a preview arrives: it holds its thread while it runs).
  void EnqueueBackground(std::function<void()> job)
  {
    {
      std::lock_guard<std::mutex> lock(mMutex);
      StartThreadsLocked();
      if (mBackground.size() >= 64) mBackground.pop_front();   // (every preview request queues one; they end at once when a newer request exists)
      mBackground.push_back(std::move(job));
    }
    mCv.notify_one();
  }

  // True while a preview job is queued or running.
  bool Busy() const { return mPending.load() > 0; }

  // Drops the jobs that have not started (Pause / Close of the bake); running jobs are stopped by the bake abort counter.
  void CancelPending()
  {
    size_t dropped = 0;
    { std::lock_guard<std::mutex> lock(mMutex); dropped = mQueue.size(); mQueue.clear(); mBackground.clear(); }
    mPending.fetch_sub(static_cast<int>(dropped));
  }

  // Like VariantPoolBaker808::Shutdown: from the host's thread when the last plugin instance is destroyed; threads still busy after maxWait are detached.
  void Shutdown(std::chrono::milliseconds maxWait = std::chrono::milliseconds(10000))
  {
    CancelPending();
    std::vector<std::thread> threads;
    {
      std::lock_guard<std::mutex> lock(mMutex);
      if (mThreads.empty()) return;
      mStop.store(true);
      threads.swap(mThreads);
    }
    mCv.notify_all();
    const auto deadline = std::chrono::steady_clock::now() + maxWait;
    while (mLive.load() > 0 && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const bool allExited = mLive.load() == 0;
    for (auto& t : threads) { if (!t.joinable()) continue; if (allExited) t.join(); else t.detach(); }
  }

  static constexpr int kThreads = 2;   // the two model runs of a blend

private:
  PreviewLane909() = default;
  ~PreviewLane909() { for (auto& t : mThreads) if (t.joinable()) t.detach(); }

  void StartThreadsLocked()
  {
    if (!mThreads.empty()) return;
    mStop.store(false); mLive.store(kThreads);
    for (int i = 0; i < kThreads; ++i) mThreads.emplace_back([this]() { Loop(); });
  }
  void Loop()
  {
    for (;;)
    {
      std::function<void()> job; bool counted = false;
      {
        std::unique_lock<std::mutex> lock(mMutex);
        mCv.wait(lock, [this]() { return mStop.load() || !mQueue.empty() || !mBackground.empty(); });
        if (mQueue.empty() && mBackground.empty()) { mLive.fetch_sub(1); return; }   // stop requested and nothing left; this thread touches no member after this
        if (!mQueue.empty()) { job = std::move(mQueue.front()); mQueue.pop_front(); counted = true; }
        else { job = std::move(mBackground.front()); mBackground.pop_front(); }
      }
      try { job(); } catch (...) {}   // an exception must not leave the thread (it would end the host)
      if (counted) mPending.fetch_sub(1);
    }
  }

  std::vector<std::thread> mThreads;   // guarded by mMutex
  std::atomic<bool> mStop{false};
  std::atomic<int> mLive{0}, mPending{0};
  std::mutex mMutex;
  std::condition_variable mCv;
  std::deque<std::function<void()>> mQueue, mBackground;
};

}  // namespace dgg
