// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
#include "dsp/909TestHooks.h"
#include "DrumGroover.h"
#include "IPlug_include_in_plug_src.h"

#include "dsp/RhythmEngine.h"
#include "dsp/808VariantPoolBaker.h"
#include "dsp/909PreviewLane.h"
#include "dsp/808FactoryDefaults.h"
#include "dsp/909Playback.h"
#include "dsp/909FactoryDefaults.h"
#include "dsp/909ModelRunner.h"
#include "dsp/909CircuitBake.h"
#include "dsp/909KnobAsset.h"
#include "dsp/LevelNorm.h"
#include "dsp/BakeAbort.h"

#include <fstream>
#include <mutex>
#include <filesystem>
#include <chrono>
#include <ctime>
#include <algorithm>
#include <iterator>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <cmath>
#include <atomic>
#include <random>
#include <thread>
#include <set>
#include <unordered_set>
#include <unordered_map>

#ifdef OS_WIN
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include "../iPlug2/IGraphics/Platforms/IGraphicsWin_dnd.h"

// Web UI compiled into the DLL (generated bundle, see cmake/DggEmbedWeb.cmake) and the WebView hook that serves it.
bool DggEmbeddedWebResource(const char* path, const unsigned char** data, size_t* size, const char** mime);
extern bool (*gIPlugEmbeddedWebResource)(const char* path, const unsigned char** data, size_t* size, const char** mime);
// Turns DevTools and the right-click menu of a running WebView on or off (source/platform/DggWebView_win.cpp).
void DggSetWebViewDevTools(iplug::IWebView* owner, bool enable);
#endif

#ifdef OS_MAC
#include "PlatformFileDialog.h"
#endif

// Local calendar time of t (localtime_s and localtime_r take their arguments in opposite order).
static std::tm DggLocalTime(std::time_t t)
{
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  return tm;
}

namespace {
// Debug log to <temp>/DrumGroover_debug.log, compiled in only with -DDGG_DEBUG_LOG=1 (off in release builds, where DGG_Log() and its
// arguments vanish). Only messages starting with one of the prefixes below are written.
#if defined(DGG_DEBUG_LOG) && DGG_DEBUG_LOG
void DggLogWrite(const std::string& msg)
{
  if (msg.rfind("BakeTiming", 0) != 0 && msg.rfind("EvictCacheIfOverBudget", 0) != 0
    && msg.rfind("HandleClearCache", 0) != 0 && msg.rfind("RebakeRequiredVariantPools", 0) != 0
    && msg.rfind("ApplyFactoryDefaults", 0) != 0 && msg.rfind("EnqueueVariantBake", 0) != 0
    && msg.rfind("OfflineRender", 0) != 0 && msg.rfind("SnareBake", 0) != 0
    && msg.rfind("SnareMiss", 0) != 0 && msg.rfind("SnarePool", 0) != 0 && msg.rfind("SnareRef", 0) != 0 && msg.rfind("TomRef", 0) != 0
    && msg.rfind("CacheMiss", 0) != 0 && msg.rfind("Pc2Preview", 0) != 0 && msg.rfind("CommitPc2", 0) != 0)
    return;
  try
  {
    std::filesystem::path logPath = std::filesystem::temp_directory_path() / "DrumGroover_debug.log";
    std::ofstream f(logPath, std::ios::app);
    if (!f) return;

    auto now = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    const std::tm tmBuf = DggLocalTime(t);
    char timeBuf[16];
    std::snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d:%02d.%03lld", tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec, (long long)ms);

    f << "[" << timeBuf << "] " << msg << "\n";
  }
  catch (...) { /* logging must never crash the plugin */ }
}
#define DGG_Log(msg) DggLogWrite(msg)
#else
#define DGG_Log(msg) ((void)0)
#endif
}

namespace {
// Timestamp string for exported filenames.
std::string TimestampSlug()
{
  auto now = std::chrono::system_clock::now();
  std::time_t t = std::chrono::system_clock::to_time_t(now);
  const std::tm tmBuf = DggLocalTime(t);
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d_%02d%02d%02d",
    tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday,
    tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);
  return buf;
}

// Slugify a string for safe filenames.
std::string Slugify(const std::string& raw)
{
  std::string in = raw.empty() ? "block" : raw;
  std::string out;
  bool lastWasDash = false;
  for (char c : in)
  {
    char lc = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if ((lc >= 'a' && lc <= 'z') || (lc >= '0' && lc <= '9'))
    {
      out += lc;
      lastWasDash = false;
    }
    else if (!lastWasDash && !out.empty())
    {
      out += '-';
      lastWasDash = true;
    }
  }
  while (!out.empty() && out.back() == '-') out.pop_back();
  return out.empty() ? "block" : out;
}
}

#include "plugin/SettingsAndCacheFiles.inl"   // Machine-wide settings, cache folder, default index and the variant files on disk.

#include "plugin/VoiceParams.inl"   // JSON <-> engine conversions, voice parameters and the pot-edit state of the 909 voices.

#include "plugin/FileDialogs.inl"   // Native Win32 file dialogs.

#if IPLUG_DSP
template <typename F>
void DrumGroover::ForEachSnarePool(F&& f)
{
  for (const dgg::InstrumentDef& d : dgg::kInstruments)
  {
    if (!dgg::StrEq(d.family, "snare")) continue;
    if (d.kind == dgg::EngineKind::SnareSd) f(d, mSnareSdPools[d.poolSlot]);
    else f(d, mSnareRmPools[d.poolSlot]);
  }
}

template <typename F>
void DrumGroover::ForEachSnarePool(F&& f) const
{
  for (const dgg::InstrumentDef& d : dgg::kInstruments)
  {
    if (!dgg::StrEq(d.family, "snare")) continue;
    if (d.kind == dgg::EngineKind::SnareSd) f(d, mSnareSdPools[d.poolSlot]);
    else f(d, mSnareRmPools[d.poolSlot]);
  }
}
template <typename F>
void DrumGroover::ForEachRidePool(F&& f)
{
  for (const dgg::InstrumentDef& d : dgg::kInstruments)
    if (d.kind == dgg::EngineKind::Ride) f(d, mRidePools[d.poolSlot]);
}

template <typename F>
void DrumGroover::ForEachRidePool(F&& f) const
{
  for (const dgg::InstrumentDef& d : dgg::kInstruments)
    if (d.kind == dgg::EngineKind::Ride) f(d, mRidePools[d.poolSlot]);
}

template <typename F>
void DrumGroover::ForEachCymbalPool(F&& f)
{
  for (const dgg::InstrumentDef& d : dgg::kInstruments)
    if (d.kind == dgg::EngineKind::Cymbal) f(d, mCymbalPools[d.poolSlot]);
}

template <typename F>
void DrumGroover::ForEachCymbalPool(F&& f) const
{
  for (const dgg::InstrumentDef& d : dgg::kInstruments)
    if (d.kind == dgg::EngineKind::Cymbal) f(d, mCymbalPools[d.poolSlot]);
}

template <typename F>
void DrumGroover::ForEachHiHatPool(F&& f)
{
  for (const dgg::InstrumentDef& d : dgg::kInstruments)
    if (d.kind == dgg::EngineKind::HiHat) f(d, mHiHatPools[d.poolSlot]);
}

template <typename F>
void DrumGroover::ForEachHiHatPool(F&& f) const
{
  for (const dgg::InstrumentDef& d : dgg::kInstruments)
    if (d.kind == dgg::EngineKind::HiHat) f(d, mHiHatPools[d.poolSlot]);
}

template <typename F>
void DrumGroover::ForEachKickPool(F&& f)
{
  for (const dgg::InstrumentDef& d : dgg::kInstruments)
    if (d.kind == dgg::EngineKind::Kick) f(d, mKickPools[d.poolSlot]);
}

template <typename F>
void DrumGroover::ForEachKickPool(F&& f) const
{
  for (const dgg::InstrumentDef& d : dgg::kInstruments)
    if (d.kind == dgg::EngineKind::Kick) f(d, mKickPools[d.poolSlot]);
}

template <typename F>
void DrumGroover::ForEachTomPool(F&& f)
{
  for (const dgg::InstrumentDef& d : dgg::kInstruments)
    if (d.kind == dgg::EngineKind::Tom && dgg::StrEq(d.family, "tom")) f(d, mTomPools[d.poolSlot]);
}

template <typename F>
void DrumGroover::ForEachTomPool(F&& f) const
{
  for (const dgg::InstrumentDef& d : dgg::kInstruments)
    if (d.kind == dgg::EngineKind::Tom && dgg::StrEq(d.family, "tom")) f(d, mTomPools[d.poolSlot]);
}
#endif

namespace {
// Number of live plugin instances in this process; the baker is shared by all of them.
std::atomic<int> gLiveInstances{0};
}

DrumGroover::~DrumGroover()
{
  if (gLiveInstances.fetch_sub(1) == 1)
  {
    dgg::BakeAbortCounter().fetch_add(1);   // the hits being rendered stop within milliseconds, so the shutdowns below do not wait for them
    dgg::PreviewLane909::Instance().Shutdown();
    dgg::KnobReference909::Instance().Stop();
    dgg::VariantPoolBaker808::Instance().Shutdown();
  }
}

#include "plugin/HostMixerParams.inl"   // Mixer defaults and presets built in, and the mapping of host parameters to mixer values.

DrumGroover::DrumGroover(const InstanceInfo& info)
: Plugin(info, MakeConfig(static_cast<int>(HostParamList().size()), 1))
, mTracks(DemoTracks())
, mMidiExport(mTracks)
{
  gLiveInstances.fetch_add(1);
  DGG_Log("Constructor start");

  // Generate a stable per-instance ID.
  {
    std::random_device rd;
    std::mt19937_64 gen(rd());
    std::uniform_int_distribution<uint64_t> dis;
    uint64_t v1 = dis(gen);
    uint64_t v2 = dis(gen);
    char buf[33];
    std::snprintf(buf, sizeof(buf), "%016llx%016llx", static_cast<unsigned long long>(v1), static_cast<unsigned long long>(v2));
    mInstanceId = buf;
  }

  // Fresh boot: instrument channels start with EMPTY FX slots (the user builds
  // their own chain); only the master gets a sensible default (EQ -> Limiter).
  // A project load later overrides this via HandleMixerState().
  ApplyDefaultMixerForEngine(static_cast<int>(EngineMode::Internal));   // the 808 default mixer (kit gain +4 dB)

  {
    const auto& list = HostParamList();
    const int n = static_cast<int>(list.size());
    for (int i = 0; i < n; ++i)
    {
      const dgg::HostParam& p = list[i];
      if (p.isBool) GetParam(i)->InitBool(p.name.c_str(), p.def > 0.5, "", 0, p.group.c_str());
      else GetParam(i)->InitDouble(p.name.c_str(), p.def, p.min, p.max, p.step, "", 0, p.group.c_str());
    }
    mHostDirty.reset(new std::atomic<bool>[n]());
    mHostGesture.reset(new std::atomic<bool>[n]());
    mUiValue.resize(n);
    mUiPrevValue.resize(n);
    mGestureMs.resize(n);
    for (int i = 0; i < n; ++i) mUiValue[i] = mUiPrevValue[i] = GetParam(i)->Value();
  }

#if IPLUG_DSP
  // Set sample rate for all voice pools.
  for (auto& p : mKickPools) p.SetSampleRate(GetSampleRate());
  for (auto& p : mSnareSdPools) p.SetSampleRate(GetSampleRate());
  for (auto& p : mSnareRmPools) p.SetSampleRate(GetSampleRate());
  for (auto& p : mHiHatPools) p.SetSampleRate(GetSampleRate());
  for (auto& p : mCymbalPools)      p.SetSampleRate(GetSampleRate());
  // Start values of the ride voices: the factory-default set of the instrument table.
  ForEachRidePool([](const dgg::InstrumentDef& d, auto& pool) {
    const dgg::FactoryDefaultEntry e = FactoryEntryOf(d);
    for (auto& v : pool.Voices()) dgg::ApplyFactoryDefaultToVoice(v, e);
  });
  // Start values of the cymbal voices: the factory-default set of the instrument table.
  ForEachCymbalPool([](const dgg::InstrumentDef& d, auto& pool) {
    const dgg::FactoryDefaultEntry e = FactoryEntryOf(d);
    for (auto& v : pool.Voices()) dgg::ApplyFactoryDefaultToVoice(v, e);
  });
  for (auto& p : mRidePools)        p.SetSampleRate(GetSampleRate());
  for (auto& pool : mTomPools)  pool.SetSampleRate(GetSampleRate());
  Setup909Pools(GetSampleRate()); Clear909PreviewFiles();
  for (auto& pool : mCustomPools) pool.SetSampleRate(GetSampleRate());
  for (auto& pool : mCustomRmPools) pool.SetSampleRate(GetSampleRate());
  for (auto& pool : mCustomHcPools) pool.SetSampleRate(GetSampleRate());
  for (auto& pool : mCustomCbPools) pool.SetSampleRate(GetSampleRate());
  for (auto& pool : mCustomPc2Pools) pool.SetSampleRate(GetSampleRate());

  // Start values of the kick voices: the defaults of the instrument table.
  ForEachKickPool([](const dgg::InstrumentDef& d, auto& pool) {
    for (auto& v : pool.Voices())
      for (int i = 0; i < d.numDefaults; ++i) SetParamOn(v, d.defaults[i].key, d.defaults[i].value);
  });

  // Start values of the snare voices: the defaults of the instrument table.
  ForEachSnarePool([](const dgg::InstrumentDef& d, auto& pool) {
    for (auto& v : pool.Voices())
      for (int i = 0; i < d.numDefaults; ++i) SetParamOn(v, d.defaults[i].key, d.defaults[i].value);
  });
  for (int i = 0; i < dgg::kNumInstruments; ++i)   // the live 909 Rim Shot of a row starts with the row's defaults (Level and Pitch are the knobs it shares with the 808 rim shot)
    if (dgg::RimLiveForInstrument909(dgg::kInstruments[i]))
      for (auto& v : m909RimPools[dgg::kInstruments[i].poolSlot].Voices())
        for (int j = 0; j < dgg::kInstruments[i].numDefaults; ++j) Set909RimParam(v, dgg::kInstruments[i].defaults[j].key, dgg::kInstruments[i].defaults[j].value);

  for (int i = 0; i < dgg::kNumInstruments; ++i)   // the 909 voices of a row start with the row's pot values (the articulations)
  {
    dgg::Voice909 v909;
    if (dgg::VoiceForInstrument909(dgg::kInstruments[i], v909))
      for (auto& v : m909Pools[i].Voices()) dgg::InitVoice909(dgg::kInstruments[i], v909, v);
  }

  // Which circuit each tom instance plays (sheet, Tom/Conga switch, articulation) and its start values: the instrument table.
  ForEachTomPool([](const dgg::InstrumentDef& d, auto& pool) {
    for (auto& v : pool.Voices())
    {
      v.sheet = d.sheet; v.conga = d.conga; v.articulation = TomArticulationOf(d.articulation);
      for (int i = 0; i < d.numDefaults; ++i) SetParamOn(v, d.defaults[i].key, d.defaults[i].value);
    }
  });
  {
    for (int k = 0; k < dgg::kNumCustomInstruments; k++)
    {
      mCustomNote[k].store(-1, std::memory_order_relaxed);
      mCustomPreviewGain[k].store(dgg::DefaultOf(dgg::CustomInstrument(k), "volume", 1.0), std::memory_order_relaxed);   // the Volume default of the instrument
      const dgg::CustomInstrumentDef& row = dgg::CustomInstrument(k);
      for (auto& v : mCustomPools[k].Voices()) { v.sheet = row.arg; v.conga = true; v.articulation = TomArticulationOf("Center"); }
      for (auto& v : mCustomRmPools[k].Voices()) v.claves = row.kind == dgg::CustomKind::Claves;
      for (auto& v : mCustomHcPools[k].Voices()) v.clap = row.kind == dgg::CustomKind::HandClap;
      // the circuit's start values: the instrument's defaults, on the pool of its kind (a 909 instrument has no circuit knobs)
      if (row.kind == dgg::CustomKind::Kit909)
        for (int i = 0; i < row.numDefaults; ++i) for (auto& v : m909CustomPools[k].Voices()) SetCustomParam909(v, row.defaults[i].key, row.defaults[i].value);
      for (int i = 0; i < row.numDefaults && row.kind != dgg::CustomKind::Kit909; ++i)
      {
        if (row.kind == dgg::CustomKind::Conga) { for (auto& v : mCustomPools[k].Voices()) SetParamOn(v, row.defaults[i].key, row.defaults[i].value); }
        else if (IsHcKind(row.kind)) { for (auto& v : mCustomHcPools[k].Voices()) SetParamOn(v, row.defaults[i].key, row.defaults[i].value); }
        else if (IsCbKind(row.kind)) { for (auto& v : mCustomCbPools[k].Voices()) SetParamOn(v, row.defaults[i].key, row.defaults[i].value); }
        else if (IsPc2Kind(row.kind)) { for (auto& v : mCustomPc2Pools[k].Voices()) SetParamOn(v, row.defaults[i].key, row.defaults[i].value); }
        else { for (auto& v : mCustomRmPools[k].Voices()) SetParamOn(v, row.defaults[i].key, row.defaults[i].value); }
      }
    }
  }

  // Circuit family, variantPoolArticulationId and start values of the hi‑hat pools: the instrument table. The articulation id
  // is distinct per pool (not just per circuit family) so every pool has its own cache sets.
  ForEachHiHatPool([](const dgg::InstrumentDef& d, auto& pool) {
    for (auto& v : pool.Voices())
    {
      v.circuitFamily = dgg::StrEq(d.circuitFamily, "Open") ? dgg::HiHat808Voice::CircuitFamily::Open : dgg::HiHat808Voice::CircuitFamily::Closed;
      v.variantPoolArticulationId = d.poolArtId;
      for (int i = 0; i < d.numDefaults; ++i) SetParamOn(v, d.defaults[i].key, d.defaults[i].value);
    }
  });

  // Set default polyphony.
  ForEachSnarePool([](const dgg::InstrumentDef&, auto& pool) { pool.SetPolyphony(4); });
  ForEachHiHatPool([](const dgg::InstrumentDef&, auto& pool) { pool.SetPolyphony(4); });
  for (auto& pool : mTomPools) pool.SetPolyphony(3);
  for (auto& pool : mCustomPools) pool.SetPolyphony(3);
  for (auto& pool : mCustomRmPools) pool.SetPolyphony(3);
  for (auto& pool : mCustomHcPools) pool.SetPolyphony(3);
  for (auto& pool : mCustomCbPools) pool.SetPolyphony(3);
  for (auto& p : mRidePools) p.SetPolyphony(3);
  for (auto& p : mCymbalPools)      p.SetPolyphony(2);

  // Ride, HiHat and Cymbal play from the variant pool; a hit without a baked variant is reported (DrainCacheMisses() bakes it)
  // and synthesised live with the fast model, so the models are allocated here and not on the audio thread.
  ForEachHiHatPool([](const dgg::InstrumentDef&, auto& pool) { for (auto& v : pool.Voices()) v.PrepareLive(); });
  for (auto& p : mRidePools) for (auto& v : p.Voices()) v.PrepareLive();

  // All five cymbal positions share one engine and default tuning (one real cymbal circuit); a per-position pitch
  // difference is the pitchRatio knob. Cymbal shares Ride's variant pool; the articulation (Crash/Mute) is part of
  // the key. Background baking runs through EnqueueCrashVariantBake() (pattern sync or knob release).
  for (auto& p : mCymbalPools) for (auto& v : p.Voices()) v.PrepareLive();
  SetVoiceCacheUse(true);

  // Variant-pool target size (HandleSetCacheVariantCount): the persisted project value or the default.
  {
    const int n = mCacheVariantCount.load(std::memory_order_relaxed);
    dgg::RideVariantPool808::Instance().SetTargetVariantCount(n);
    dgg::HiHatVariantPool808::Instance().SetTargetVariantCount(n);
  }

  // Initialize articulation gains to unity.
  for (auto& g : mArticulationGain) g.store(1.0, std::memory_order_relaxed);
  for (auto& g : mArticulationGainLoFi) g.store(1.0, std::memory_order_relaxed);
#endif

#if IPLUG_EDITOR
  // Set initial JS message buffer size; will grow as needed.
  SetMaxJSStringLength(mMaxJSBufferSize);

  // DevTools (right-click > Inspect) start off; Preferences switches them on (HandleSetDevTools).
  SetEnableDevTools(false);

#ifdef OS_WIN
  // The web UI lives inside the DLL. Setting DGG_WEB_ROOT to a folder with index.html loads it from there
  // instead (live editing of the web files without rebuilding).
  char devWebRoot[MAX_PATH] = {};
  const bool useDevWebRoot = GetEnvironmentVariableA("DGG_WEB_ROOT", devWebRoot, MAX_PATH) > 0;
  if (!useDevWebRoot) gIPlugEmbeddedWebResource = &DggEmbeddedWebResource;
#endif

  mEditorInitFunc = [this]() {
    DGG_Log("mEditorInitFunc / OnWebViewReady fired");

#ifdef OS_WIN
    char root[MAX_PATH] = {};
    if (GetEnvironmentVariableA("DGG_WEB_ROOT", root, MAX_PATH) > 0)
    {
      const std::string indexPath = (std::filesystem::path(root) / "index.html").string();
      DGG_Log("Loading web UI from DGG_WEB_ROOT: " + indexPath);
      LoadFile(indexPath.c_str());
    }
    else
    {
      DGG_Log("Loading embedded web UI");
      LoadURL("https://iplug.example/index.html");
    }
#else
    LoadIndexHtml(PROJECT_ROOT_PATH, BUNDLE_ID);
#endif
    UpdateWebViewBoundsForHostWindow();
  };
#endif

  SyncParamsFromState(false);   // the parameters start with the values of the voices and the mixer
  DGG_Log("Constructor end");
}

#if IPLUG_EDITOR
#ifdef OS_WIN
namespace {
  const UINT kDragResizeMsg = WM_APP + 1;

  LRESULT CALLBACK DGG_ResizeTimerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
  {
    if (msg == kDragResizeMsg)
    {
      DrumGroover* self = reinterpret_cast<DrumGroover*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
      if (self) self->OnDragResizeTimerFired();
      return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
  }
}

void DrumGroover::EnsureResizeTimerWindow()
{
  if (mResizeTimerWnd) return;
  HWND hwnd = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
  if (!hwnd)
  {
    DGG_Log("EnsureResizeTimerWindow: CreateWindowExW failed, GetLastError=" + std::to_string(GetLastError()));
    return;
  }
  SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
  SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(DGG_ResizeTimerWndProc));
  mResizeTimerWnd = hwnd;
}

void DrumGroover::OnDragResizeTimerFired()
{
  mDragResizePosted = false;
  DGG_Log("OnDragResizeTimerFired: requesting real resize to " + std::to_string(mPendingDragW) + "x" + std::to_string(mPendingDragH));
  mAwaitingSelfInitiatedResize = true;
  // Only ask the host for the frame. Not Resize(): it also sets the WebView bounds and takes the pixel size for a logical one.
  EditorResizeFromUI(mPendingDragW, mPendingDragH, true);
}
#endif // OS_WIN

void DrumGroover::CloseWindow()
{
#ifdef OS_WIN
  if (mResizeTimerWnd)
  {
    DestroyWindow(static_cast<HWND>(mResizeTimerWnd));
    mResizeTimerWnd = nullptr;
  }
#endif
  // The preview playback ends with the editor: without it there is no Stop button, and it would play on over the host's transport.
  mPreviewScheduler.Stop();
  WebViewEditorDelegate::CloseWindow();
}

void DrumGroover::UpdateWebViewBoundsForHostWindow()
{
#ifdef OS_WIN
  HWND hwnd = static_cast<HWND>(WebViewEditorDelegate::mView);
  RECT clientRect{};
  GetClientRect(hwnd, &clientRect);
  UINT dpi = GetDpiForWindow(hwnd);
  float hostScale = dpi / 96.0f;
  float logicalW = (clientRect.right - clientRect.left) / hostScale;
  float logicalH = (clientRect.bottom - clientRect.top) / hostScale;
  DGG_Log("Host window: client=" + std::to_string(clientRect.right - clientRect.left) + "x" + std::to_string(clientRect.bottom - clientRect.top)
    + " dpi=" + std::to_string(dpi) + " -> passing logicalW/H=" + std::to_string(logicalW) + "x" + std::to_string(logicalH));
  SetWebViewBounds(0.f, 0.f, logicalW, logicalH, 1.0f);
#else
  SetWebViewBounds(0.f, 0.f, static_cast<float>(PLUG_WIDTH), static_cast<float>(PLUG_HEIGHT), 1.0f);
#endif
}

bool DrumGroover::OnKeyDown(const IKeyPress& key)
{
#ifdef OS_WIN
  if (key.VK == kVK_SPACE)
  {
    if (!mInWebViewMessage)
      EvaluateJavaScript("(function(){var t=document.activeElement||document;t.dispatchEvent(new KeyboardEvent('keydown',{code:'Space',key:' ',keyCode:32,bubbles:true,cancelable:true}));})();");
    return true;
  }
#endif
  return WebViewEditorDelegate::OnKeyDown(key);
}

void DrumGroover::OnMessageFromWebView(const char* jsonStr)
{
  mInWebViewMessage = true;
  WebViewEditorDelegate::OnMessageFromWebView(jsonStr);
  mInWebViewMessage = false;
}

void DrumGroover::OnParentWindowResize(int width, int height)
{
  DGG_Log("OnParentWindowResize(" + std::to_string(width) + ", " + std::to_string(height) + ") — selfInitiated=" + std::string(mAwaitingSelfInitiatedResize ? "true" : "false"));

  if (mAwaitingSelfInitiatedResize)
  {
    mAwaitingSelfInitiatedResize = false;
    UpdateWebViewBoundsForHostWindow();
    EditorResizeFromUI(width, height, false);
    return;
  }

  // Host‑initiated resize: apply bounds and schedule a plugin‑initiated resize for proper frame update.
  float hostScale = 1.0f;
#ifdef OS_WIN
  HWND hwnd = static_cast<HWND>(WebViewEditorDelegate::mView);
  UINT dpi = GetDpiForWindow(hwnd);
  hostScale = dpi / 96.0f;
#endif
  const float logicalW = width / hostScale;
  const float logicalH = height / hostScale;

  SetWebViewBounds(0.f, 0.f, logicalW, logicalH, 1.0f);
  EditorResizeFromUI(width, height, false);

#ifdef OS_WIN
  mPendingDragW = width;
  mPendingDragH = height;
  EnsureResizeTimerWindow();
  if (mResizeTimerWnd && !mDragResizePosted)
  {
    mDragResizePosted = true;
    PostMessage(static_cast<HWND>(mResizeTimerWnd), kDragResizeMsg, 0, 0);
  }
#endif
}

bool DrumGroover::ConstrainEditorResize(int& w, int& h) const
{
  const int origW = w, origH = h;

  const double wRatio = static_cast<double>(w) / PLUG_WIDTH;
  const double hRatio = static_cast<double>(h) / PLUG_HEIGHT;
  const double scale = (wRatio + hRatio) / 2.0;

  w = static_cast<int>(std::lround(PLUG_WIDTH * scale));
  h = static_cast<int>(std::lround(PLUG_HEIGHT * scale));

  w = Clip(w, GetMinWidth(), GetMaxWidth());
  h = Clip(h, GetMinHeight(), GetMaxHeight());

  if (w != static_cast<int>(std::lround(PLUG_WIDTH * scale)))
    h = Clip(static_cast<int>(std::lround(PLUG_HEIGHT * (static_cast<double>(w) / PLUG_WIDTH))), GetMinHeight(), GetMaxHeight());

  return (w == origW && h == origH);
}

// --- Mixer state (see dsp/Mixer.h). ----------------------------------------
// Channel id strings must stay in sync with FIXED_CHANNELS in
// resources/web/mixer-tab.js (same order, same ids).
void DrumGroover::OnIdle()
{
  ServiceHostParams();

  // Deferred refresh after UnserializeState.
  if (mPendingStateRefresh.exchange(false, std::memory_order_relaxed))
  {
    DGG_Log("OnIdle: servicing deferred state refresh from UnserializeState");
    PushEngineAndProjectStateToUI();
  }

  // Meters and positions go to the UI only while there is something to show: a message on every idle tick costs a JSON round trip
  // into the WebView also with the song stopped. After the last level or playback the meters are sent on for kMeterTailTicks, so
  // the bars fall and the limiter graphs (one point per message, 240 points) run empty.
  constexpr int kMeterTailTicks = 300;
  constexpr int kPositionTailTicks = 10;
  constexpr double kSilentPeak = 1e-5;   // -100 dB, the floor the UI is sent for silence
  const bool hostPlaying = GetTransportIsRunning();
  const bool previewPlaying = mPreviewScheduler.IsPlaying();
  bool audible = hostPlaying || previewPlaying;
  for (int f = 0; f < 7; f++) audible = audible || mFocusPeak[f].load(std::memory_order_relaxed) > kSilentPeak;
  for (int i = 0; i < dgg::kMixerNumChannels; ++i)
    audible = audible || mMixerPeakL[i].load(std::memory_order_relaxed) > kSilentPeak || mMixerPeakR[i].load(std::memory_order_relaxed) > kSilentPeak
      || mMixerLimInL[i].load(std::memory_order_relaxed) > kSilentPeak || mMixerLimInR[i].load(std::memory_order_relaxed) > kSilentPeak;
  for (std::atomic<double>* a : { &mMixerMasterPeakL, &mMixerMasterPeakR, &mMixerRevPeakL, &mMixerRevPeakR, &mMixerDelPeakL, &mMixerDelPeakR, &mMixerKitInL, &mMixerKitInR })
    audible = audible || a->load(std::memory_order_relaxed) > kSilentPeak;
  mMeterQuietTicks = audible ? 0 : std::min(mMeterQuietTicks + 1, kMeterTailTicks + 1);
  const bool sendMeters = mMeterQuietTicks <= kMeterTailTicks;

  // Send level meter data.
  static const char* kFamilyNames[7] = { "kick", "snare", "hihat", "tom", "cymbal", "ride", "custom" };
  if (sendMeters)
  {
    nlohmann::json levels = nlohmann::json::object();
    for (int f = 0; f < 7; f++)
    {
      const double peak = mFocusPeak[f].exchange(0.0, std::memory_order_relaxed);
      const double db = peak > 0.0 ? 20.0 * std::log10(peak) : -100.0;
      levels[kFamilyNames[f]] = db;
    }
    SendBridgeMessage("levelMeter", { {"levels", levels} });
  }

  // Variant-pool bake progress (see 808VariantPoolBaker.h) -- polled here
  // like the meters above rather than pushed from the worker thread, so
  // the UI thread only ever reads SendBridgeMessage from OnIdle.
  {
    const auto snap = dgg::VariantPoolBaker808::Instance().GetSnapshot();
    PollApplyJob();
    DrainCacheMisses();
    // The first-run flag is latched in OnWebContentLoaded and must stay until the bake has actually finished; clearing it on a
    // merely idle baker would let the dialog show "Updating" instead of "Preparing" for the bakes running while the UI loads.
    // (cleared below, after the count of the default sounds: an idle baker alone is not "finished" -- after a Close and a reopen the
    // missing sounds are only queued a moment after the UI has loaded)
    // Only send when the progress changed (plus a slow refresh): a message on every idle tick queues up in the WebView
    // while the bake keeps the CPU busy and arrives as a burst.
    // Sounds of the factory-default sets that exist on disk / that there are: the numbers of the first-start dialog. They only ever grow, so Pause and Resume
    // (which reset and re-plan the baker's units) do not move them. Counted at most every 400 ms (about 500 file checks), also once after the last job ended.
    static int sDefReady = 0, sDefTotal = 0, sLastPending = 0;
    static auto sDefCounted = std::chrono::steady_clock::time_point{};
    {
      const auto t = std::chrono::steady_clock::now();
      if ((snap.pendingJobs > 0 || sLastPending > 0 || gFirstRunBake.load() || gDefaultEnqueueRunning.load() > 0) && t - sDefCounted > std::chrono::milliseconds(400))
      {
        CountFactoryDefaultFiles(GetSampleRate(), mCacheVariantCount.load(std::memory_order_relaxed), sDefReady, sDefTotal);
        sDefCounted = t;
      }
      sLastPending = snap.pendingJobs;
    }
    // The latch ends only when the bake is over AND every default sound is on disk (counted above): with sounds still missing the
    // bake has not been queued yet (reopened after Close) or is still to come, and the dialog has to be there for it.
    if (gFirstRunBake.load() && snap.pendingJobs == 0 && gDefaultEnqueueRunning.load() == 0
      && sDefTotal > 0 && sDefReady >= sDefTotal
      && std::filesystem::exists(GetCacheDir() / "default.index"))
      gFirstRunBake.store(false);
    const nlohmann::json progress = {
      {"active", snap.active}, {"done", snap.done}, {"total", snap.total}, {"label", snap.label},
      {"pendingJobs", snap.pendingJobs}, {"unitsDone", snap.unitsDone}, {"unitsTotal", snap.unitsPlanned}, {"labels", snap.labels}, {"order", snap.order},
      {"defaultsReady", sDefReady}, {"defaultsTotal", sDefTotal},
      {"firstRun", gFirstRunBake.load()}
    };
    static nlohmann::json sLastProgress;
    static auto sLastProgressSend = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (progress != sLastProgress || now - sLastProgressSend > std::chrono::seconds(1))
    {
      sLastProgress = progress;
      sLastProgressSend = now;
      SendBridgeMessage("cacheBakeProgress", progress);
    }
  }

  // Mixer strip meters: L/R peak dB per channel + master + buses.
  if (sendMeters)
  {
    auto db = [](std::atomic<double>& a) {
      const double peak = a.exchange(0.0, std::memory_order_relaxed);
      return peak > 0.0 ? 20.0 * std::log10(peak) : -100.0;
    };
    nlohmann::json mixLevels = nlohmann::json::object();
    for (int i = 0; i < dgg::kMixerNumChannels; ++i)
      mixLevels[kMixerChannelNames[i]] = { db(mMixerPeakL[i]), db(mMixerPeakR[i]) };
    mixLevels["master"]    = { db(mMixerMasterPeakL), db(mMixerMasterPeakR) };
    mixLevels["reverbBus"] = { db(mMixerRevPeakL),    db(mMixerRevPeakR) };
    mixLevels["delayBus"]  = { db(mMixerDelPeakL),     db(mMixerDelPeakR) };
    mixLevels["kit"]       = { db(mMixerKitInL),       db(mMixerKitInR) };

    // Pre-limiter input peaks (dB), so the UI can show how far above its ceiling
    // a limiter's input ran — i.e. whether/where it engaged. Same [L, R] shape as
    // `levels`; only channels + master carry limiters in practice.
    nlohmann::json mixLimIn = nlohmann::json::object();
    for (int i = 0; i < dgg::kMixerNumChannels; ++i)
      mixLimIn[kMixerChannelNames[i]] = { db(mMixerLimInL[i]), db(mMixerLimInR[i]) };
    mixLimIn["master"] = { db(mMixerMasterLimInL), db(mMixerMasterLimInR) };

    nlohmann::json mixLimOut = nlohmann::json::object();
    for (int i = 0; i < dgg::kMixerNumChannels; ++i)
      mixLimOut[kMixerChannelNames[i]] = { db(mMixerLimOutL[i]), db(mMixerLimOutR[i]) };
    mixLimOut["master"] = { db(mMixerMasterLimOutL), db(mMixerMasterLimOutR) };

    // Limiter gain reduction in dB (>= 0), measured on the limiter's own gain so it lines up with its output.
    auto grDb = [](std::atomic<double>& a) {
      const double r = a.exchange(0.0, std::memory_order_relaxed);
      return r > 0.0 ? -20.0 * std::log10(std::max(1.0 - r, 1e-5)) : 0.0;
    };
    nlohmann::json mixLimGr = nlohmann::json::object();
    for (int i = 0; i < dgg::kMixerNumChannels; ++i)
      mixLimGr[kMixerChannelNames[i]] = { grDb(mMixerLimGrL[i]), grDb(mMixerLimGrR[i]) };
    mixLimGr["master"] = { grDb(mMixerMasterLimGrL), grDb(mMixerMasterLimGrR) };

    SendBridgeMessage("mixerLevels", { {"levels", mixLevels}, {"limIn", mixLimIn}, {"limOut", mixLimOut}, {"limGr", mixLimGr} });
  }

  if (hostPlaying != mSentHostPlaying || previewPlaying != mSentPreviewPlaying)
  {
    mSentHostPlaying = hostPlaying;
    mSentPreviewPlaying = previewPlaying;
    mPositionTail = kPositionTailTicks;
  }

  // Preview position.
  if (previewPlaying || mPositionTail > 0)
    SendBridgeMessage("previewPosition", {
      {"playing", previewPlaying},
      {"beat", mPreviewScheduler.CurrentBeat()}
    });

  // Song position (host‑driven).
  if (hostPlaying || mPositionTail > 0 || NowMs() - mSongPosSentMs >= 1000)
  {
    mSongPosSentMs = NowMs();
    SendBridgeMessage("songPosition", {
      {"playing", hostPlaying},
      {"beat", mScheduler.CurrentPosition(GetPPQPos(),
        mLoopStartBeat.load(std::memory_order_relaxed),
        mLoopEndBeat.load(std::memory_order_relaxed))}
    });
  }
  if (mPositionTail > 0) --mPositionTail;
}
#endif

#if IPLUG_EDITOR
void DrumGroover::OnWebContentLoaded()
{
  DGG_Log("OnWebContentLoaded fired — page + scripts finished loading");
  WebViewEditorDelegate::OnWebContentLoaded();

  // First-start latch: no default.index on disk means the factory-default sets are not baked yet. Set it here, before any bake
  // path runs (the pattern sync during UI load can already enqueue bakes), so the dialog shows "Preparing the sound cache"
  // from its first frame. Cleared in OnIdle once that bake has finished and the index exists.
  const bool noIndex = !std::filesystem::exists(GetCacheDir() / "default.index");
  if (noIndex) gFirstRunBake.store(true);
  // A 909 default set that is not complete on disk (the factory sets of this sample rate) must show the dialog too: without it the sounds would be recalculated silently and stay missing for minutes.
  std::string missingSet;
  {
    const int target909 = mCacheVariantCount.load(std::memory_order_relaxed);
    for (const dgg::SetKey909& k : dgg::FactoryDefaultKeys909(static_cast<int>(std::lround(GetSampleRate()))))
    {
      const std::string base = dgg::SetBaseName909(k);
      for (int v = 1; v <= dgg::VariantTarget909(k.voice, target909) && missingSet.empty(); ++v)
        if (!VariantFileValid(VariantFilePath(base, v))) missingSet = base + " v" + std::to_string(v);
      if (!missingSet.empty()) break;
    }
    if (!missingSet.empty()) gFirstRunBake.store(true);
  }
  DggAppLog(std::string("UI loaded, version ") + PLUG_VERSION_STR
    + ", sample rate " + std::to_string(static_cast<int>(std::lround(GetSampleRate()))) + ", cache " + GetCacheDir().string()
    + "; default.index " + (noIndex ? "missing" : "present") + ", first-start dialog " + (gFirstRunBake.load() ? "ON" : "off")
    + (missingSet.empty() ? "" : "; 909 default set incomplete: " + missingSet));

  // Before the instance id: the UI's dggOnReady callbacks run on the id and may already need the table.
  { nlohmann::json table = dgg::InstrumentTableWithCustomsToJson(); dgg::AddControls909(table); SendBridgeMessage("instrumentTable", table); }
  SendBridgeMessage("instanceId", { {"id", mInstanceId} });

  PushEngineAndProjectStateToUI();
}

void DrumGroover::PushEngineAndProjectStateToUI()
{
  std::string cachedProjectJson;
  std::map<std::string, PadPos> padPositionsCopy;
  {
    std::lock_guard<std::mutex> lock(mStateMutex);
    cachedProjectJson = mCachedProjectJson;
    padPositionsCopy = mPadPositions;
  }

  if (!cachedProjectJson.empty())
  {
    DGG_Log("PushEngineAndProjectStateToUI: restoring cached state (" + std::to_string(cachedProjectJson.size()) + " bytes)");
    SendBridgeMessage("restoreState", { {"text", cachedProjectJson} });
  }

  SendBridgeMessage("polyphonyState", {
    {"snare", mSnareSdPools[0].GetPolyphony()},
    {"tom",   mTomPools[0].GetPolyphony()},
    {"ride",  mRidePools[0].GetPolyphony()},
  });

  SendBridgeMessage("cacheVariantCount", { {"value", mCacheVariantCount.load(std::memory_order_relaxed)} });
  SendBridgeMessage("accentAmount", { {"value", mAccentAmount.load(std::memory_order_relaxed)} });

  SendBridgeMessage("engineModeState", {
    {"engine", EngineModeName(mEngineMode.load(std::memory_order_relaxed))},
  });

  SendBridgeMessage("mutedState", {
    {"muted", mUserMuted.load(std::memory_order_relaxed)},
  });

  {
    const int engineMode = mEngineMode.load(std::memory_order_relaxed);
    const bool isLoFi = engineMode == static_cast<int>(EngineMode::LoFi);
    nlohmann::json articulationGains = BuildArticulationGainsJson(isLoFi);
    SendBridgeMessage("articulationLevelState", articulationGains);
  }

  {
    nlohmann::json voiceParams = BuildVoiceParamsJson();
    voiceParams["__configured"] = mVoiceParamsConfigured.load(std::memory_order_relaxed);
    SendBridgeMessage("voiceParamState", voiceParams);
  }

  {
    nlohmann::json padPositions = nlohmann::json::object();
    for (const auto& kv : padPositionsCopy) {
      padPositions[kv.first] = { {"x", kv.second.x}, {"y", kv.second.y}, {"synced", kv.second.synced} };
    }
    SendBridgeMessage("padPositionsState", padPositions);
  }

  // Mixer state — the UI applies it to its strips on load (see mixer-tab.js).
  SendBridgeMessage("mixerState", BuildMixerStateJson());
}

nlohmann::json DrumGroover::BuildVoiceParamsJson() const
{
  nlohmann::json voiceParams = nlohmann::json::object();
  ForEachKickPool([&](const dgg::InstrumentDef& d, const auto& pool) {
    for (auto& v : pool.Voices()) { voiceParams["kick:" + std::to_string(d.paramIndex)] = ParamsJsonOf(v); break; }
  });
  ForEachSnarePool([&](const dgg::InstrumentDef& d, const auto& pool) {
    for (auto& v : pool.Voices()) { voiceParams["snare:" + std::to_string(d.paramIndex)] = ParamsJsonOf(v); break; }
  });
  ForEachHiHatPool([&](const dgg::InstrumentDef& d, const auto& pool) {
    for (auto& v : pool.Voices()) { voiceParams["hihat:" + std::to_string(d.paramIndex)] = ParamsJsonOf(v); break; }
  });
  ForEachTomPool([&](const dgg::InstrumentDef& d, const auto& pool) {
    for (auto& v : pool.Voices()) { voiceParams["tom:" + std::to_string(d.paramIndex)] = ParamsJsonOf(v); break; }
  });
  for (int k = 0; k < dgg::kNumCustomInstruments; k++)
  {
    if (dgg::CustomInstrument(k).kind == dgg::CustomKind::Kit909)
      for (auto& v : m909CustomPools[k].Voices()) { voiceParams["custom:" + std::to_string(k)] = CustomParamsToJson909(v); break; }
    else if (dgg::CustomInstrument(k).kind == dgg::CustomKind::Conga)
      for (auto& v : mCustomPools[k].Voices()) { voiceParams["custom:" + std::to_string(k)] = TomVoiceParamsToJson(v); break; }
    else if (IsHcKind(dgg::CustomInstrument(k).kind))
      for (auto& v : mCustomHcPools[k].Voices()) { voiceParams["custom:" + std::to_string(k)] = HcVoiceParamsToJson(v); break; }
    else if (IsCbKind(dgg::CustomInstrument(k).kind))
      for (auto& v : mCustomCbPools[k].Voices()) { voiceParams["custom:" + std::to_string(k)] = CbVoiceParamsToJson(v); break; }
    else if (IsPc2Kind(dgg::CustomInstrument(k).kind))
      for (auto& v : mCustomPc2Pools[k].Voices()) { voiceParams["custom:" + std::to_string(k)] = Pc2VoiceParamsToJson(v); break; }
    else
      for (auto& v : mCustomRmPools[k].Voices()) { voiceParams["custom:" + std::to_string(k)] = RmVoiceParamsToJson(v); break; }
  }
  ForEachCymbalPool([&](const dgg::InstrumentDef& d, const auto& pool) {
    for (auto& v : pool.Voices()) { voiceParams["cymbal:" + std::to_string(d.paramIndex)] = RideVoiceParamsToJson(v); break; }
  });
  ForEachRidePool([&](const dgg::InstrumentDef& d, const auto& pool) {
    for (auto& v : pool.Voices()) { voiceParams["ride:" + std::to_string(d.paramIndex)] = RideVoiceParamsToJson(v); break; }
  });
  for (int i = 0; i < dgg::kNumInstruments; ++i)   // the pots of the 909 voice of a kit row are knobs of its card
  {
    const dgg::InstrumentDef& d = dgg::kInstruments[i];
    dgg::Voice909 v909;
    if (!dgg::VoiceForInstrument909(d, v909) || m909Pools[i].Voices().empty()) continue;
    nlohmann::json& card = voiceParams[std::string(d.family) + ":" + std::to_string(d.paramIndex)];
    const nlohmann::json pots = CustomParamsToJson909(m909Pools[i].Voices()[0]);   // items() does not keep a temporary alive
    for (auto& [key, value] : pots.items())
      if (dgg::CachedVoice909::IsPotName(key)) card[key] = value;
  }
  return voiceParams;
}

nlohmann::json DrumGroover::BuildArticulationGainsJson(bool loFi) const
{
  nlohmann::json gains = nlohmann::json::object();
  for (int note = 0; note < 128; ++note)
  {
    const double gain = loFi
        ? mArticulationGainLoFi[note].load(std::memory_order_relaxed)
        : mArticulationGain[note].load(std::memory_order_relaxed);
    gains[std::to_string(note)] = gain;
  }
  return gains;
}

void DrumGroover::ApplyVoiceParamsJson(const nlohmann::json& voiceParams)
{
  if (!voiceParams.is_object()) return;
  for (auto& [key, params] : voiceParams.items())
  {
    if (!params.is_object()) continue;
    const size_t colonPos = key.find(':');
    if (colonPos == std::string::npos) continue;
    const std::string family = key.substr(0, colonPos);
    int index = -1;
    try { index = std::stoi(key.substr(colonPos + 1)); } catch (...) { continue; }

    for (auto& [param, value] : params.items())
    {
      if (!value.is_number()) continue;
      HandleSetVoiceParam({ {"family", family}, {"param", param}, {"value", value.get<double>()}, {"index", index} });
    }
  }
}

void DrumGroover::ApplyArticulationGainsJson(const nlohmann::json& gains, bool loFi)
{
  if (!gains.is_object()) return;
  for (auto& [noteStr, value] : gains.items())
  {
    if (!value.is_number()) continue;
    int note = -1;
    try { note = std::stoi(noteStr); } catch (...) { continue; }
    if (note < 0 || note > 127) continue;
    if (loFi) mArticulationGainLoFi[note].store(value.get<double>(), std::memory_order_relaxed);
    else      mArticulationGain[note].store(value.get<double>(), std::memory_order_relaxed);
  }
}

void DrumGroover::SendBridgeMessage(const char* type, const nlohmann::json& payload)
{
  nlohmann::json msg;
  msg["type"] = type;
  msg["payload"] = payload;

  const size_t rawLen = msg.dump().size();
  const size_t base64Len = ((rawLen + 2) / 3) * 4;
  const size_t needed = base64Len + 64;

  if (needed > mMaxJSBufferSize)
  {
    constexpr size_t kMB = 1024 * 1024;
    size_t newLimit = ((needed / kMB) + 1) * kMB;
    constexpr size_t kAbsoluteCeiling = 256 * kMB;
    if (newLimit > kAbsoluteCeiling)
    {
      DGG_Log("SendBridgeMessage('" + std::string(type) + "'): needed " + std::to_string(needed)
        + " bytes, exceeds absolute ceiling " + std::to_string(kAbsoluteCeiling) + " — NOT growing, message will be truncated");
    }
    else
    {
      DGG_Log("SendBridgeMessage('" + std::string(type) + "'): growing JS buffer from " + std::to_string(mMaxJSBufferSize)
        + " to " + std::to_string(newLimit) + " bytes (needed " + std::to_string(needed) + ")");
      SetMaxJSStringLength(newLimit);
      mMaxJSBufferSize = newLimit;
    }
  }

  SendJSONFromDelegate(msg);
}

bool DrumGroover::OnMessage(int msgTag, int ctrlTag, int dataSize, const void* pData)
{
  if (msgTag != -1) return false;

  std::string jsonStr(static_cast<const char*>(pData), static_cast<size_t>(dataSize));
  auto json = nlohmann::json::parse(jsonStr, nullptr, false);
  if (json.is_discarded())
  {
    DGG_Log("OnMessage: JSON parse failed, raw jsonStr=" + jsonStr);
    return false;
  }

  const std::string type = json.value("type", "");
  const nlohmann::json payload = json.contains("payload") ? json["payload"] : nlohmann::json::object();

  try
  {
    if (type == "exportSong")            HandleExportSong(payload);
    else if (type == "exportBlock")      HandleExportBlock(payload);
    else if (type == "exportBlocks")     HandleExportBlocks(payload);
    else if (type == "startNativeDragExportBlock") HandleStartNativeDragExportBlock(payload);
    else if (type == "startNativeDragExportSelection") HandleStartNativeDragExportSelection(payload);
    else if (type == "syncPlaybackPattern") HandleSyncPlaybackPattern(payload);
    else if (type == "previewPlay")       HandlePreviewPlay(payload);
    else if (type == "previewStop")       HandlePreviewStop(payload);
    else if (type == "previewSeek")       HandlePreviewSeek(payload);
    else if (type == "previewVelocity")   HandlePreviewVelocity(payload);
    else if (type == "regenerateKickGroup") HandleRegenerateKickGroup(payload);
    else if (type == "regenerateSnareGroup") HandleRegenerateSnareGroup(payload);
    else if (type == "regenerateSnareGhostLayer") HandleRegenerateSnareGhostLayer(payload);
    else if (type == "regenerateHihatGroup") HandleRegenerateHihatGroup(payload);
    else if (type == "regenerateRideGroup") HandleRegenerateRideGroup(payload);
    else if (type == "regenerateTomsGroup") HandleRegenerateTomsGroup(payload);
    else if (type == "regenerateCymbalsGroup") HandleRegenerateCymbalsGroup(payload);
    else if (type == "regenerateCustomGroup") HandleRegenerateCustomGroup(payload);
    else if (type == "regenerateBreakBlock") HandleRegenerateBreakBlock(payload);
    else if (type == "regenerateBreakMain") HandleRegenerateBreakMain(payload);
    else if (type == "regenerateBreakKick") HandleRegenerateBreakKick(payload);
    else if (type == "regenerateFillBlock") HandleRegenerateFillBlock(payload);
    else if (type == "saveProject")      HandleSaveProject(payload);
    else if (type == "exportHowTo")      HandleExportHowTo(payload);
    else if (type == "requestLoadProject") HandleRequestLoadProject();
    else if (type == "projectIoGo")      HandleProjectIoGo();
    else if (type == "setUIScale")       HandleSetUIScale(payload);
    else if (type == "cacheState")       HandleCacheState(payload);
    else if (type == "midiNoteOn")       HandleMidiNoteOn(payload);
    else if (type == "midiNoteOff")      HandleMidiNoteOff(payload);
    else if (type == "setPolyphony")     HandleSetPolyphony(payload);
    else if (type == "setAccentAmount")  HandleSetAccentAmount(payload);
      else if (type == "commitVoiceParam") HandleCommitVoiceParam(payload);
    else if (type == "setCacheVariantCount") HandleSetCacheVariantCount(payload);
    else if (type == "queryCacheBakeEstimate") HandleQueryCacheBakeEstimate(payload);
    else if (type == "applyCacheVariantCount") HandleApplyCacheVariantCount(payload);
    else if (type == "cancelCacheBake") HandleCancelCacheBake(payload);
    else if (type == "resumeCacheBake") HandleResumeCacheBake(payload);
    else if (type == "abortCacheBake") HandleAbortCacheBake(payload);
    else if (type == "queryCacheInfo") SendCacheInfo();
    else if (type == "setCacheLimit") HandleSetCacheLimit(payload);
    else if (type == "setRebakeOnChange") HandleSetRebakeOnChange(payload);
    else if (type == "clearCache") HandleClearCache(payload);
    else if (type == "setFactoryDefaults") HandleSetFactoryDefaults(payload);
    else if (type == "setCustomInstruments") HandleSetCustomInstruments(payload);
    else if (type == "customPreview") HandleCustomPreview(payload);
    else if (type == "setCustomPreviewGain") HandleSetCustomPreviewGain(payload);
    else if (type == "setEngineMode")    HandleSetEngineMode(payload);
    else if (type == "mixerPresetList")    HandleMixerPresetList(payload);
    else if (type == "mixerPresetSave")    HandleMixerPresetSave(payload);
    else if (type == "mixerPresetLoad")    HandleMixerPresetLoad(payload);
    else if (type == "mixerPresetDelete")  HandleMixerPresetDelete(payload);
    else if (type == "mixerPresetRename")  HandleMixerPresetRename(payload);
    else if (type == "mixerPresetDefault") HandleMixerPresetDefault(payload);
    else if (type == "setMuted")         HandleSetMuted(payload);
    else if (type == "setDevTools")      HandleSetDevTools(payload);
    else if (type == "setRender808Live") HandleSetRender808Live(payload);
    else if (type == "setRender909Live") HandleSetRender909Live(payload);
    else if (type == "mixerState")       HandleMixerState(payload);
    else if (type == "setVoiceParam")    HandleSetVoiceParam(payload);
    else if (type == "setPadPos")         HandleSetPadPos(payload);
    else if (type == "setArticulationLevel") HandleSetArticulationLevel(payload);
    else
    {
      DGG_Log("OnMessage: unrecognized type='" + type + "'");
      return false;
    }

    if (type == "setVoiceParam" || type == "mixerState" || type == "setAccentAmount" || type == "setArticulationLevel" || type == "setCustomPreviewGain"
        || type == "setEngineMode" || type == "mixerPresetLoad" || type == "mixerPresetDefault" || type == "setCustomInstruments")
      SyncParamsFromState(true);
  }
  catch (const std::exception& ex)
  {
    DGG_Log("OnMessage: handler for type='" + type + "' threw: " + std::string(ex.what()));
    return false;
  }
  catch (...)
  {
    DGG_Log("OnMessage: handler for type='" + type + "' threw a non-std\u002Dexception value");
    return false;
  }

  return true;
}

#include "plugin/ProjectIo.inl"   // MIDI export, native drag, project save / load and the cached project state.

#include "plugin/PatternHandlers.inl"   // Pattern sync, preview transport and the regenerate requests of the editor.

void DrumGroover::HandleMidiNoteOn(const nlohmann::json& payload)
{
  const int note = payload.value("note", -1);
  if (note < 0 || note > 127) return;

  int velocity = payload.value("velocity", 127);
  velocity = std::max(1, std::min(127, velocity));

  IMidiMsg msg;
  mUiPreviewStrong.store(payload.value("st", false), std::memory_order_relaxed);   // instrument accent of the note (909)
  if (payload.contains("accent"))   // Drum Engine "Preview with accent" switch
  {
    mUiPreviewAccent.store(payload.value("accent", false), std::memory_order_relaxed);
    msg.MakeNoteOnMsg(note, velocity, 0, kUiPreviewMidiChannel);
  }
  else
  {
    mUiPreviewTotalAcc.store(std::clamp(payload.value("ta", 0), 0, dgg::kTotalAccSteps909), std::memory_order_relaxed);
    msg.MakeNoteOnMsg(note, velocity, 0);
  }
  if (!GetBypassed()) mPreviewQueue.Push(msg);
  DGG_Log("HandleMidiNoteOn: note=" + std::to_string(note) + " velocity=" + std::to_string(velocity));
}

void DrumGroover::HandleMidiNoteOff(const nlohmann::json& payload)
{
  const int note = payload.value("note", -1);
  if (note < 0 || note > 127) return;

  IMidiMsg msg;
  msg.MakeNoteOffMsg(note, 0);
  SendMidiMsgFromUI(msg);
  DGG_Log("HandleMidiNoteOff: note=" + std::to_string(note));
}

void DrumGroover::HandleSetUIScale(const nlohmann::json& payload)
{
  float scale = payload.value("scale", 1.0);
  scale = std::max(0.5f, std::min(3.0f, scale));

  DGG_Log("HandleSetUIScale: requesting scale=" + std::to_string(scale));

  const int w = static_cast<int>(PLUG_WIDTH * scale);
  const int h = static_cast<int>(PLUG_HEIGHT * scale);

  // Only request the window resize; do not call Resize(), which would also set the WebView bounds immediately. If the
  // host does not change the window (same size), no OnParentWindowResize() follows and the WebView would keep the
  // requested size while the real client area is smaller. The WebView bounds are instead synced from the actual
  // client rect in OnParentWindowResize() (UpdateWebViewBoundsForHostWindow()). The flag is set only when a resize is
  // really requested, so it cannot leak into the next host-initiated resize.
  const bool requestingNewSize = (w != GetEditorWidth()) || (h != GetEditorHeight());
  if (requestingNewSize)
    mAwaitingSelfInitiatedResize = true;

  EditorResizeFromUI(w, h, true);
}

void DrumGroover::HandleSetAccentAmount(const nlohmann::json& payload)
{
  const double value = std::clamp(payload.value("value", 0.0), 0.0, 1.0);
  mAccentAmount.store(value, std::memory_order_relaxed);
  DGG_Log("HandleSetAccentAmount: value=" + std::to_string(value));
}

void DrumGroover::HandleSetPolyphony(const nlohmann::json& payload)
{
  const std::string family = payload.value("family", "");
  const int value = payload.value("value", 1);
  const int before = family == "snare" ? mSnareSdPools[0].GetPolyphony() : family == "tom" ? mTomPools[0].GetPolyphony() : family == "ride" ? mRidePools[0].GetPolyphony() : value;
  if (before != value) MarkProjectDirty();

  if (family == "snare")
  {
    ForEachSnarePool([value](const dgg::InstrumentDef&, auto& pool) { pool.SetPolyphony(value); });
  }
  else if (family == "tom")   { for (auto& pool : mTomPools) pool.SetPolyphony(value); }
  else if (family == "ride")  { for (auto& p : mRidePools) p.SetPolyphony(value); }
  else DGG_Log("HandleSetPolyphony: unknown family='" + family + "'");

  DGG_Log("HandleSetPolyphony: family='" + family + "' value=" + std::to_string(value));
}

void DrumGroover::GetBusName(ERoute direction, int busIdx, int nBuses, WDL_String& str) const
{
  if (direction == ERoute::kOutput && busIdx >= 0 && busIdx <= dgg::kMixerNumChannels) str.Set(busIdx == 0 ? "Main" : dgg::kHostChannelNames[busIdx - 1]);
  else Plugin::GetBusName(direction, busIdx, nBuses, str);
}

void DrumGroover::MarkProjectDirty()
{
#ifdef VST3_API
  if (!mLoadingState) setDirty(true);   // IComponentHandler2; hosts without it ignore it
#endif
}

void DrumGroover::HandleSetEngineMode(const nlohmann::json& payload)
{
  const std::string engine = payload.value("engine", "internal");
  const int mode = EngineModeFromName(engine);
  if (mEngineMode.exchange(mode, std::memory_order_relaxed) != mode) MarkProjectDirty();
  Prepare909Rim();

  DGG_Log("HandleSetEngineMode: engine='" + engine + "' (global, whole kit)");

  {
    const bool isLoFi = mode == static_cast<int>(EngineMode::LoFi);
    nlohmann::json articulationGains = nlohmann::json::object();
    for (int note = 0; note < 128; ++note)
    {
      const double gain = isLoFi
          ? mArticulationGainLoFi[note].load(std::memory_order_relaxed)
          : mArticulationGain[note].load(std::memory_order_relaxed);
      articulationGains[std::to_string(note)] = gain;
    }
    SendBridgeMessage("articulationLevelState", articulationGains);
  }

  // The new engine starts with its own default mixer; unsaved changes of the old one are gone (the UI asks before it switches).
  ApplyDefaultMixerForEngine(mode);
  SendBridgeMessage("mixerState", BuildMixerStateJson());
  SendMixerPresetList();
  SendBridgeMessage("mixerPresetLoaded", { {"name", ""} });
}

void DrumGroover::HandleSetMuted(const nlohmann::json& payload)
{
  const bool muted = payload.value("muted", false);
  if (mUserMuted.exchange(muted, std::memory_order_relaxed) != muted) MarkProjectDirty();

  DGG_Log("HandleSetMuted: muted=" + std::string(muted ? "true" : "false"));
}

void DrumGroover::HandleSetDevTools(const nlohmann::json& payload)
{
  const bool enabled = payload.value("enabled", false);
#ifdef OS_WIN
  DggSetWebViewDevTools(this, enabled);
#else
  SetEnableDevTools(enabled);
#endif
}


#include "plugin/MixerHandlers.inl"   // Mixer state and presets from / to the editor, and host automation.

void DrumGroover::HandleSetVoiceParam(const nlohmann::json& payload)
{
  const std::string family = payload.value("family", "");
  const std::string param  = payload.value("param", "");
  const double value       = payload.value("value", 0.0);
  const int index          = payload.value("index", -1);

  DGG_Log("HandleSetVoiceParam: family='" + family + "' param='" + param + "' index=" + std::to_string(index) + " value=" + std::to_string(value));

  mVoiceParamsConfigured.store(true, std::memory_order_relaxed);
  if (dgg::CachedVoice909::IsPotName(param) && (family == "kick" || family == "snare" || family == "tom" || family == "custom" || family == "cymbal" || family == "ride" || family == "hihat") && mEngineMode.load(std::memory_order_relaxed) == static_cast<int>(EngineMode::Kit909)) Mark909Edit();
  if (family == "ride" || family == "hihat" || family == "cymbal")
  {
    mParamEditMs.store(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(), std::memory_order_relaxed);
    mParamDragging.store(true, std::memory_order_relaxed);
  }

  ApplyVoiceValue(family, param, value, index, true);
  Apply909DirtyReference(GetSampleRate());
}

void DrumGroover::ApplyVoiceValue(const std::string& family, const std::string& param, double value, int index, bool fromUi)
{
  if (family == "kick")
  {
    const int target = dgg::FindInstrument("kick", index) ? index : 0;   // an index outside the instances is the first one
    ForEachKickPool([&](const dgg::InstrumentDef& d, auto& pool) {
      if (d.paramIndex != target) return;
      for (auto& v : pool.Voices()) SetParamOn(v, param, value);
      dgg::Voice909 v909;
      if (dgg::VoiceForInstrument909(d, v909)) for (auto& v : m909Pools[&d - dgg::kInstruments].Voices()) SetCustomParam909(v, param, value, fromUi);   // the 909 kick of the row follows the card
    });
  }
  else if (family == "snare")
  {
    const int target = dgg::FindInstrument("snare", index) ? index : 0;   // an index outside the instances (-1: family-wide send) is the first one
    ForEachSnarePool([&](const dgg::InstrumentDef& d, auto& pool) {
      if (d.paramIndex != target) return;
      for (auto& v : pool.Voices()) SetParamOn(v, param, value);
      dgg::Voice909 v909;
      if (dgg::VoiceForInstrument909(d, v909)) for (auto& v : m909Pools[&d - dgg::kInstruments].Voices()) SetCustomParam909(v, param, value, fromUi);   // the 909 snare of the row follows the card
      if (dgg::RimLiveForInstrument909(d)) for (auto& v : m909RimPools[d.poolSlot].Voices()) Set909RimParam(v, param, value);   // the 909 Rim Shot of the row follows the card
    });
  }
  else if (family == "hihat")
  {
    const int target = dgg::FindInstrument("hihat", index) ? index : 0;   // an index outside the instances is the first one
    ForEachHiHatPool([&](const dgg::InstrumentDef& d, auto& pool) {
      if (d.paramIndex != target) return;
      for (auto& v : pool.Voices()) SetParamOn(v, param, value);
      dgg::Voice909 v909;
      if (dgg::VoiceForInstrument909(d, v909)) for (auto& v : m909Pools[&d - dgg::kInstruments].Voices()) SetCustomParam909(v, param, value, fromUi);   // the 909 hi-hat of the row follows the card (Level, Decay)
    });
  }
  else if (family == "tom")
  {
    ForEachTomPool([&](const dgg::InstrumentDef& d, auto& pool) {
      if (index >= 0 && index != d.paramIndex) return;
      for (auto& v : pool.Voices()) SetParamOn(v, param, value);
      dgg::Voice909 v909;
      if (dgg::VoiceForInstrument909(d, v909)) for (auto& v : m909Pools[&d - dgg::kInstruments].Voices()) SetCustomParam909(v, param, value, fromUi);   // the 909 tom of the row follows the card (Level, Tuning, Pitch)
    });
  }
  else if (family == "custom")
  {
    for (int k = 0; k < dgg::kNumCustomInstruments; k++)
    {
      if (index >= 0 && index != k) continue;
      if (dgg::CustomInstrument(k).kind == dgg::CustomKind::Kit909) { for (auto& v : m909CustomPools[k].Voices()) SetCustomParam909(v, param, value, fromUi); continue; }
      if (dgg::CustomInstrument(k).kind == dgg::CustomKind::Conga) { for (auto& v : mCustomPools[k].Voices()) SetTomVoiceParam(v, param, value); }
      else if (IsHcKind(dgg::CustomInstrument(k).kind)) { for (auto& v : mCustomHcPools[k].Voices()) SetHcVoiceParam(v, param, value); }
      else if (IsCbKind(dgg::CustomInstrument(k).kind)) { for (auto& v : mCustomCbPools[k].Voices()) SetCbVoiceParam(v, param, value); }
      else if (IsPc2Kind(dgg::CustomInstrument(k).kind)) { for (auto& v : mCustomPc2Pools[k].Voices()) SetPc2VoiceParam(v, param, value); }
      else { for (auto& v : mCustomRmPools[k].Voices()) SetRmVoiceParam(v, param, value); }
    }
  }
  else if (family == "cymbal")
  {
    const int idx = (index >= 0 && index < (int)mCymbalPools.size()) ? index : 0;
    for (auto& v : mCymbalPools[idx].Voices()) SetRideVoiceParam(v, param, value);
    ForEachCymbalPool([&](const dgg::InstrumentDef& d, auto&) {   // the 909 Crash of the row follows the card (Level)
      dgg::Voice909 v909;
      if ((index < 0 || d.paramIndex == index) && dgg::VoiceForInstrument909(d, v909)) for (auto& v : m909Pools[&d - dgg::kInstruments].Voices()) SetCustomParam909(v, param, value, fromUi);
    });
  }
  else if (family == "ride")
  {
    const int idx = (index >= 0 && index < (int)mRidePools.size()) ? index : 0;
    for (auto& v : mRidePools[idx].Voices()) SetRideVoiceParam(v, param, value);
    ForEachRidePool([&](const dgg::InstrumentDef& d, auto&) {   // the 909 Ride of the row follows the card (Level)
      dgg::Voice909 v909;
      if ((index < 0 || d.paramIndex == index) && dgg::VoiceForInstrument909(d, v909)) for (auto& v : m909Pools[&d - dgg::kInstruments].Voices()) SetCustomParam909(v, param, value, fromUi);
    });
  }
  else
  {
    DGG_Log("ApplyVoiceValue: unknown family='" + family + "'");
  }
}

// ---------------------------------------------------------------------
// Render-cache variant pool: lazy background baking (dsp/808VariantPoolCache.h, dsp/808VariantPoolBaker.h).
// A bake job renders variants of one (instrument, parameter-key) combination on a throwaway voice that is never
// reset between triggers, so the free-running oscillator bank lands at a different phase for each variant.
// ---------------------------------------------------------------------

void DrumGroover::HandleCommitVoiceParam(const nlohmann::json& payload)
{
  const std::string family = payload.value("family", "");
  const int index = payload.value("index", -1);
  const bool rebake = ReadRebakeOnChange();
  const BakeCardScope cardScope(payload.value("card", std::string()));
  // The normal set of the final values is always baked; with Preview accent on (and an Accent amount above 0 %) the accented set of the final values is baked as well.
  if (family == "kick" || family == "snare" || family == "tom" || family == "custom" || family == "cymbal" || family == "ride" || family == "hihat")
  {
    // The release of a 909 circuit pot: the preview file goes (the preview sample stays active until the next drag replaces it), the cache sets of the final pot state of the voice(s) of the card are baked.
    gDragging909.store(false, std::memory_order_relaxed);
    auto bakeVoice = [&](dgg::VoicePool<dgg::CachedVoice909, 4>& pool)
    {
      if (pool.Voices().empty()) return;
      const dgg::CachedVoice909& v0 = pool.Voices()[0];
      // Circuit voices: until the circuit render of the final state is in the cache, its hits play the sample composed from the reference hits (the release can come before OnIdle has composed it).
      dgg::SetKey909 k;
      if (v0.Params() != 0 && Preview909Key(v0.voice(), v0.Params(), GetSampleRate(), k)) Apply909KnobReference(k);
      Release909Preview(v0.voice());
      const int target = mCacheVariantCount.load(std::memory_order_relaxed);
      DropPendingBake909(&pool);
      if (payload.value("wheel", false))   // the wheel releases after every pause: queued by ServiceKnobPreview909 once the knobs rest
      {
        gPendingBake909.push_back({ &pool, v0.voice(), v0.Params(), gBakeCard });
        gPendingBakeTarget909 = target;
      }
      else
        Enqueue909Sets(dgg::KeysForParams909(v0.voice(), v0.Params(), static_cast<int>(std::lround(GetSampleRate()))),
          target, /*loadIfComplete=*/true, dgg::VariantPoolBaker808::Instance().CancelGeneration(), /*first=*/true);
    };
    if (mEngineMode.load(std::memory_order_relaxed) == static_cast<int>(EngineMode::Kit909))
    {
      if (family == "custom") { for (int k = 0; k < dgg::kNumCustomInstruments; ++k) if ((index < 0 || index == k) && dgg::CustomInstrument(k).kind == dgg::CustomKind::Kit909) bakeVoice(m909CustomPools[k]); }
      else
      {
        auto row = [&](const dgg::InstrumentDef& d, auto&) { dgg::Voice909 v909; if ((index < 0 || index == d.paramIndex) && dgg::VoiceForInstrument909(d, v909)) bakeVoice(m909Pools[&d - dgg::kInstruments]); };
        if (family == "kick") ForEachKickPool(row); else if (family == "snare") ForEachSnarePool(row); else if (family == "cymbal") ForEachCymbalPool(row); else if (family == "ride") ForEachRidePool(row); else if (family == "hihat") ForEachHiHatPool(row); else ForEachTomPool(row);
      }
    }
  }
  const int accentStep = payload.value("accent", false) ? dgg::QuantizeAccentStep(mAccentAmount.load(std::memory_order_relaxed)) : 0;

  // The drag is over: the misses of its preview hits belonged to moving knob values and are dropped; the bakes below are the ones of the final values. An accented set that is not baked here follows with the first accented hit (on demand).
  mParamDragging.store(false, std::memory_order_relaxed);
  for (int w = 0; w < 2; ++w) { mMissNoteBits[w].store(0, std::memory_order_relaxed); mMissAccentNoteBits[w].store(0, std::memory_order_relaxed); }

  if (family == "ride")
  {
    const int idx = (index >= 0 && index < dgg::CountInstruments("ride")) ? index : 0;
    EnqueueRideVariantBake(idx, rebake);
    if (accentStep > 0) EnqueueRideVariantBake(idx, rebake, accentStep);
  }
  else if (family == "hihat")
  {
    const int idx = (index >= 0 && index < dgg::CountInstruments("hihat")) ? index : 0;
    EnqueueHiHatVariantBake(idx, rebake);
    if (accentStep > 0) EnqueueHiHatVariantBake(idx, rebake, accentStep);
  }
  else if (family == "cymbal")
  {
    const int idx = (index >= 0 && index < dgg::CountInstruments("cymbal")) ? index : 0;
    EnqueueCrashVariantBake(idx, rebake);
    if (accentStep > 0) EnqueueCrashVariantBake(idx, rebake, accentStep);
  }
}

namespace { void Enqueue909FactoryDefaults(double sr, int target, uint64_t cancelGen); }   // defined with the other bake queues below

void DrumGroover::HandleSetCacheVariantCount(const nlohmann::json& payload)
{
  const int value = std::clamp(payload.value("value", 7), 1, 20);
  if (mCacheVariantCount.exchange(value, std::memory_order_relaxed) != value) MarkProjectDirty();
  dgg::RideVariantPool808::Instance().SetTargetVariantCount(value);
  dgg::HiHatVariantPool808::Instance().SetTargetVariantCount(value);
  SendBridgeMessage("cacheVariantCount", { {"value", value} });
}

// "Clear Cache" (Cache panel) has two separately-confirmed actions, chosen
// by payload.tier:
//   "cache"   -- deletes every baked set that is not a factory-default set
//                (per default.index), drops the in-memory pools and
//                re-enqueues every pool at its current knob values.
//   "default" -- deletes the factory-default sets and default.index, then
// bakes them again from the instrument table's defaults.
void DrumGroover::HandleClearCache(const nlohmann::json& payload)
{
  const std::string tier = payload.value("tier", "cache");
  const auto defaultNames = ReadDefaultIndex();
  const auto dir = GetCacheDir();

  // Deletes every set whose "is a default set" status equals wantDefault;
  // returns the bytes freed.
  auto deleteSets = [&](bool wantDefault) -> uintmax_t {
    std::vector<std::filesystem::path> victims;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
    {
      if (ec || !entry.is_regular_file()) continue;
      const auto& path = entry.path();
      if (path.extension() != ".f32") continue;
      const std::string stem = path.stem().string();
      const size_t vPos = stem.rfind("_v");
      if (vPos == std::string::npos) continue;
      if ((defaultNames.count(stem.substr(0, vPos)) > 0) == wantDefault) victims.push_back(path);
    }
    uintmax_t freed = 0;
    for (const auto& p : victims)
    {
      std::error_code sizeEc, removeEc;
      const auto size = std::filesystem::file_size(p, sizeEc);
      std::filesystem::remove(p, removeEc);
      if (!sizeEc && !removeEc) freed += size;
    }
    return freed;
  };

  if (tier == "cache")
  {
    // The in-memory pools don't record which resident variant belongs to a
    // default set, so they are dropped as a whole and refilled by the
    // re-enqueue below (default sets come straight back from disk).
    dgg::RideVariantPool808::Instance().ClearForTest();
    dgg::HiHatVariantPool808::Instance().ClearForTest();
    dgg::VariantPool909::Instance().ClearForTest();
    const uintmax_t freed = deleteSets(false);

    for (int i = 0; i < dgg::CountInstruments("ride"); i++)  EnqueueRideVariantBake(i);
    for (int i = 0; i < dgg::CountInstruments("hihat"); i++)  EnqueueHiHatVariantBake(i);
    for (int i = 0; i < dgg::CountInstruments("cymbal"); i++) EnqueueCrashVariantBake(i);
    Enqueue909FactoryDefaults(GetSampleRate(), mCacheVariantCount.load(std::memory_order_relaxed), dgg::VariantPoolBaker808::Instance().CancelGeneration());

    DGG_Log("HandleClearCache[cache]: freed " + std::to_string(freed) + " bytes");
    SendBridgeMessage("cacheCleared", { {"tier", "cache"}, {"bytesFreed", (double)freed} });
  }
  else if (tier == "default")
  {
    // Resident variants stay: they remain valid audio, and dropping them
    // would also throw away non-default sets that are still on disk.
    const uintmax_t freed = deleteSets(true);
    std::error_code ec;
    std::filesystem::remove(dir / "default.index", ec);
    dgg::KnobReference909::Instance().Clear();
    for (const dgg::Voice909 voice : dgg::KnobReference909::kVoices)
      std::filesystem::remove(Knob909ReferencePath(voice, static_cast<int>(std::lround(GetSampleRate()))), ec);
    ApplyFactoryDefaults();

    DGG_Log("HandleClearCache[default]: freed " + std::to_string(freed) + " bytes, rebaking defaults");
    SendBridgeMessage("cacheCleared", { {"tier", "default"}, {"bytesFreed", (double)freed} });
  }
}

#include "plugin/BakeQueue.inl"   // Cache size and eviction, the bake queues of the variant sets, previews and factory defaults.

#include "plugin/CacheAndCustomHandlers.inl"   // Cache panel requests, variant bakes on demand, custom instruments, pads and levels.

#endif

#include "plugin/Audio.inl"   // Triggering, MIDI, reset, state chunk and ProcessBlock.
