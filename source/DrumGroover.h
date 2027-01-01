// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
#pragma once

#include "IPlug_include_in_plug_hdr.h"

#include "dsp/GrooveGenerator.h"
#include "dsp/MidiExportService.h"
#include "dsp/Scheduler.h"
#include "dsp/PreviewScheduler.h"
#include "dsp/Types.h"
#include "dsp/808KickVoice.h"
#include <mutex>
#include "dsp/808SnareVoice.h"
#include "dsp/808HiHatVoice.h"
#include "dsp/808HiHatCircuit.h"
#include "dsp/808TomVoice.h"
#include "dsp/808InstrumentTable.h"
#include "dsp/909AccentPlan.h"
#include "dsp/909Kit.h"
#include "dsp/CustomInstrumentRegistry.h"
#include "dsp/808RmVoice.h"
#include "dsp/808HcVoice.h"
#include "dsp/808CbVoice.h"
#include "dsp/808Pc2Voice.h"
// Cymbal plays through 808RideVoice.h's RideVoice808 (see its
// Articulation::Crash).
#include "dsp/808RideVoice.h"
#include "dsp/LoFiVoice.h"
#include "dsp/Mixer.h"
#include "dsp/HostParams.h"
#include "dsp/VoicePool.h"
#include <array>
#include <atomic>
#include <map>
#include <set>
#include <string>

using namespace iplug;
using namespace igraphics;

// Global routing switch: Internal -> native 808 voices, LoFi -> placeholder synthesis (see LoFiVoice.h).
// Affects all families; it is a routing choice, not a per‑family sound selection.
enum class EngineMode : int { Internal = 0, LoFi = 1, Kit909 = 2 };   // Kit909: kick, SD, toms and hand clap play the TR-909 fast voices, the rest the 808 voices

namespace dgg
{
// One cache set that a bake order covers. kind: 0=ride, 1=hihat, 2=cymbal, 3=(unused: the kick is synthesised directly), 4=snare, 5=tom/conga, 6=rim shot, 7=claves, 8=hand clap, 9=maracas, 10=(unused: the cowbell is synthesised directly), 11=pc2, 12=TR-909 fast voice.
struct VariantBakeTarget { int kind; VariantKey128808 key; std::string baseName; SetKey909 key909 = {}; };   // kind 12: a TR-909 fast-voice set (key909)
}

class DrumGroover final : public Plugin
{
public:
  DrumGroover(const InstanceInfo& info);
  // The last instance to be destroyed stops the cache baker's worker threads.
  ~DrumGroover() override;

#if IPLUG_DSP
  void ProcessBlock(sample** inputs, sample** outputs, int nFrames) override;

  // Triggers the corresponding voice on MIDI Note‑On, independent of WebView UI.
  // Note mapping follows DemoTracks().
  void ProcessMidiMsg(const IMidiMsg& msg) override;

  // Overrides OnActivate to stop the Scheduler when the host deactivates the plugin.
  void OnActivate(bool active) override;

  // Hands the host's sample rate to every voice pool.
  void OnReset() override;

  // Names of the output buses: the main mix and one direct output per mixer channel.
  void GetBusName(ERoute direction, int busIdx, int nBuses, WDL_String& str) const override;

  // Marks a parameter the host changed (audio thread).
  void OnParamChange(int paramIdx, EParamSource source, int sampleOffset) override;

  // Overrides to save/load full plugin state (beyond IParams) via host project:
  // includes cached project JSON, voice params, gains, polyphony, engine mode, and mute.
  // UI navigation state is not saved.
  bool SerializeState(IByteChunk& chunk) const override;
  int UnserializeState(const IByteChunk& chunk, int startPos) override;
#endif

#if IPLUG_EDITOR
  // Handles bridge messages from the WebView UI.
  bool OnMessage(int msgTag, int ctrlTag, int dataSize, const void* pData) override;

  void OnWebContentLoaded() override;

  // Overrides to apply aspect‑lock and CSS transform on resize.
  void OnParentWindowResize(int width, int height) override;

  // Never forwards SPACE to the base delegate, which would re-post it into the WebView2 control: the injected keydown listener sends it back as SKPFUI, which re-enters OnKeyDown in an endless loop that starves the host UI thread. A host-routed SPACE (plugin window focused, WebView not) is replayed as a DOM keydown so the UI's own play/stop handler runs; a SPACE that already came from the DOM is left alone.
  bool OnKeyDown(const IKeyPress& key) override;

  // Marks key events that originate from the WebView's DOM so OnKeyDown can tell them from host-routed ones.
  void OnMessageFromWebView(const char* jsonStr) override;

  // Overrides to clean up resize timer window before editor closes.
  void CloseWindow() override;

  // Locks editor resize to 16:9 aspect ratio (PLUG_WIDTH/PLUG_HEIGHT).
  bool ConstrainEditorResize(int& w, int& h) const override;

  // Sends peak levels for all families via 'levelMeter' bridge message.
  void OnIdle() override;
#endif


private:
#if IPLUG_EDITOR
  // Flag to distinguish plugin‑initiated resize from host drag resize.
  bool mAwaitingSelfInitiatedResize = false;

  // True while a message from the WebView is being dispatched (UI thread only).
  bool mInWebViewMessage = false;

  // Hidden window for deferred resize requests to avoid recursion during host drag;
  // stores pending size; coalescing flag.
  void* mResizeTimerWnd = nullptr;
  int mPendingDragW = 0, mPendingDragH = 0;
  bool mDragResizePosted = false;

  void EnsureResizeTimerWindow();
public:
  // Called by the window proc to re‑request pending drag resize.
  void OnDragResizeTimerFired();
private:

  // Handlers for bridge messages; payload is parsed JSON.
  void HandleExportSong(const nlohmann::json& payload);
  void HandleExportBlock(const nlohmann::json& payload);
  void HandleExportBlocks(const nlohmann::json& payload);
  // Exports MIDI and drags the file out of the plugin (Windows, macOS).
  void HandleStartNativeDragExportBlock(const nlohmann::json& payload);
  // Multi‑selection variant: exports combined MIDI for all selected clips.
  void HandleStartNativeDragExportSelection(const nlohmann::json& payload);
  // Hands the file to the OS drag and reports the outcome to the editor; a file nothing took is removed.
  // blockId is empty for a selection. Returns when the drag is over on Windows, at once on macOS.
  void RunNativeFileExportDrag(const std::string& path, const std::string& blockId, const char* logPrefix);
  void HandlePreviewVelocity(const nlohmann::json& payload);
  void UpdateExportTracks();
  void HandleSaveProject(const nlohmann::json& payload);

  // Saves the How-To as a standalone HTML file chosen in a save dialog; payload: { html, suggestedFilename }.
  void HandleExportHowTo(const nlohmann::json& payload);
  void HandleRequestLoadProject();
  void HandleProjectIoGo();

  // Updates the host‑sync scheduler with fullPattern JSON from JS; loopStart/End optional. Also used to restore the pattern of a host project (rebake false).
  void HandleSyncPlaybackPattern(const nlohmann::json& payload, bool rebake = true);

  // Handles internal preview play/stop; uses PreviewScheduler with host tempo.
  // Pattern JSON same as sync scheduler.
  void HandlePreviewPlay(const nlohmann::json& payload);
  void HandlePreviewStop(const nlohmann::json& payload);
  void HandlePreviewSeek(const nlohmann::json& payload);

  // Regenerates kick group data from block and knob values; returns updated tracks.
  void HandleRegenerateKickGroup(const nlohmann::json& payload);

  // Regenerates snare group data (including ghosts and rim variation).
  void HandleRegenerateSnareGroup(const nlohmann::json& payload);

  // Regenerates only the ghost layer for snare without rerolling main pattern.
  void HandleRegenerateSnareGhostLayer(const nlohmann::json& payload);

  // Shared dispatcher for pulse‑based groups (Hihat, Ride, Toms, Cymbals).
  void HandlePulseGroupRegen(const nlohmann::json& payload, const char* responseType,
                              const std::vector<std::string>& trackIds,
                              void (*applyFn)(dgg::Block&, const dgg::Grid&, double, double, int,
                                               dgg::Feel, int, dgg::TurnaroundFillCache&));
  void HandleRegenerateHihatGroup(const nlohmann::json& payload);
  void HandleRegenerateRideGroup(const nlohmann::json& payload);
  void HandleRegenerateTomsGroup(const nlohmann::json& payload);
  void HandleRegenerateCymbalsGroup(const nlohmann::json& payload);

  // Regenerates a custom instrument track (single articulation) from block and knob values.
  void HandleRegenerateCustomGroup(const nlohmann::json& payload);

  // Handlers for regenerating break/fill blocks. They take additional parent block info from JS;
  // may send RegenerateFailed if invalid.
  void HandleRegenerateBreakBlock(const nlohmann::json& payload);
  void HandleRegenerateBreakMain(const nlohmann::json& payload);
  void HandleRegenerateBreakKick(const nlohmann::json& payload);
  void HandleRegenerateFillBlock(const nlohmann::json& payload);

  // Caches project state from JS in C++ so it survives editor WebView recreation.
  void HandleCacheState(const nlohmann::json& payload);

  // Handles MIDI note on/off from UI keyboard; sends to engine via SendMidiMsgFromUI(). Velocity fixed.
  void HandleMidiNoteOn(const nlohmann::json& payload);
  void HandleMidiNoteOff(const nlohmann::json& payload);

  // Resizes plugin window by scaling PLUG_WIDTH/HEIGHT; uses physical window resize, not CSS zoom.
  void HandleSetUIScale(const nlohmann::json& payload);

  // Sets polyphony for given family (tom sets all positions, ride sets all articulations).
  // Hi‑hat and cymbal have no slider.
  void HandleSetPolyphony(const nlohmann::json& payload);
  void HandleSetAccentAmount(const nlohmann::json& payload);

  // Sets voice parameter for a family; index specifies instance for per‑instance parameters
  // (e.g., Tom position, Cymbal tone).
  void HandleSetVoiceParam(const nlohmann::json& payload);

  // Fired once a knob's drag ends (see drum-engine-tab.js deSendVoiceParamCommit).
  // For Ride/HiHat/Crash: enqueues a lazy background bake of fresh render-
  // cache variants (see 808VariantPools.h/808VariantPoolBaker.h) for the
  // instrument's current parameter combination. No-op for other families.
  void HandleCommitVoiceParam(const nlohmann::json& payload);

  // Sets the target variant count (1-20) for the Ride/HiHat/Crash render-
  // cache pools -- see drum-engine-tab.js, Cache panel.
  // Only stores the value (also used when a project is loaded); it never
  // bakes anything.
  void HandleSetCacheVariantCount(const nlohmann::json& payload);

  // Cache panel "Apply…": payload.value is the pending variant count.
  // HandleQueryCacheBakeEstimate() replies "cacheBakeEstimate" with how many
  // sample files applying it would bake (default sets + the current knob
  // values of every Ride/HiHat/Cymbal pool), so the UI can warn first;
  // HandleApplyCacheVariantCount() stores the value and starts baking the
  // missing ones.
  void HandleQueryCacheBakeEstimate(const nlohmann::json& payload);
  void HandleApplyCacheVariantCount(const nlohmann::json& payload);
  void HandleCancelCacheBake(const nlohmann::json& payload);
  void HandleAbortCacheBake(const nlohmann::json& payload);   // "Close" of the paused bake dialog
  void HandleResumeCacheBake(const nlohmann::json& payload);   // continues the factory-default bake after a pause
  void EnqueueFactoryDefaultBakes();

  // Cache size limit (machine-wide, Cache panel): SendCacheInfo() reports
  // { usedBytes, files, limitGiB, rebakeOnChange }; HandleSetCacheLimit()
  // stores payload.gib and evicts down to it; HandleSetRebakeOnChange()
  // stores payload.on.
  void SendCacheInfo();
  void HandleSetCacheLimit(const nlohmann::json& payload);
  void HandleSetRebakeOnChange(const nlohmann::json& payload);
  void SetVoiceCacheUse(bool useCache);   // Hi-Hat, Ride and Cymbal voices; flags only (also called from the audio thread)
  void HandleSetRender808Live(const nlohmann::json& payload);   // Preferences > Render 808 Live
  void HandleSetRender909Live(const nlohmann::json& payload);   // Preferences > Render 909 Live
  void SetExportRender909(bool live);   // 909 voices: compute every hit instead of playing the cache (audio thread)
  std::vector<dgg::VariantBakeTarget> CurrentBakeTargets();
  void PollApplyJob();

  // "Clear Cache" actions (Cache panel, drum-engine-tab.js), payload.tier:
  // "cache" deletes every baked set that is not a factory-default set and
  // re-enqueues every Ride/HiHat/Cymbal pool at its current knob values;
  // "default" deletes the factory-default sets (and default.index) and bakes
  // them again from the UI's default tables. See DrumGroover.cpp.
  void HandleClearCache(const nlohmann::json& payload);

  // Sent once by the UI at startup: writes default.index and bakes the factory-default sets (ApplyFactoryDefaults()). The defaults are
  // the instrument table's (dsp/808InstrumentTable.h) -- not the live voices' values -- so the payload is empty.
  void HandleSetFactoryDefaults(const nlohmann::json& payload);

  // Writes default.index from the instrument table's defaults and bakes whichever default-set variants are missing, on a background thread.
  void ApplyFactoryDefaults();

  // Bake whichever variants of the set for pool `poolIndex`'s CURRENT knob
  // values are missing from the cache folder, and load the set into the
  // in-memory pool (see DrumGroover.cpp).
  // rebakeAll: bake a completely new set even if one exists (Cache panel
  // "Rebake at value change").
  void EnqueueRideVariantBake(int poolIndex, bool rebakeAll = false, int accentStep = 0);   // accentStep > 0: the accented set (on demand), 0: the normal set
  void EnqueueHiHatVariantBake(int poolIndex, bool rebakeAll = false, int accentStep = 0);
  void EnqueueCrashVariantBake(int poolIndex, bool rebakeAll = false, int accentStep = 0);

  // Scans `fp` for which Ride/HiHat/Cymbal pools are actually used (via
  // mTracks' trackId->gm lookup + NoteToVariantPoolTargets(), see
  // DrumGroover.cpp), and enqueues a bake for exactly those -- not every
  // pool unconditionally. Called whenever the played pattern changes
  // (HandleSyncPlaybackPattern).
  void RebakeRequiredVariantPools(const dgg::FullPattern& fp);

  // Stores pad cursor position for later save/restore.
  void HandleSetPadPos(const nlohmann::json& payload);

  // Sets per‑note volume gain applied at trigger time (multiplied into velocity).
  void HandleSetArticulationLevel(const nlohmann::json& payload);

  // Sets global engine mode (Internal/LoFi) from JS.
  void HandleSetEngineMode(const nlohmann::json& payload);

  // Sets user mute state (independent of host activate).
  void HandleSetMuted(const nlohmann::json& payload);

  // Options menu "Developer tools": enables the WebView's right-click Inspect / DevTools.
  void HandleSetDevTools(const nlohmann::json& payload);

  // Sets the full mixer state (15 channels + master + reverb/delay buses,
  // incl. FX slots) from JS — see dsp/Mixer.h and resources/web/mixer-tab.js.
  void HandleMixerState(const nlohmann::json& payload);
  void ApplyDefaultMixerForEngine(int engineMode);   // the mixer state a freshly selected engine starts with
  void SendMixerPresetList();
  void HandleMixerPresetList(const nlohmann::json& payload);
  void HandleMixerPresetSave(const nlohmann::json& payload);
  void HandleMixerPresetLoad(const nlohmann::json& payload);
  void HandleMixerPresetDelete(const nlohmann::json& payload);
  void HandleMixerPresetRename(const nlohmann::json& payload);
  void HandleMixerPresetDefault(const nlohmann::json& payload);

  // Sends a bridge message to JS via SendJSONFromDelegate.
  void SendBridgeMessage(const char* type, const nlohmann::json& payload);

  // Updates WebView bounds to match host window client size; used for plugin‑initiated resize.
  void UpdateWebViewBoundsForHostWindow();

  // Tracks max JS string length; grows as needed.
  size_t mMaxJSBufferSize = 8 * 1024 * 1024;

  // Cached project JSON from JS; survives editor recreation.
  std::string mCachedProjectJson;
  // The last syncPlaybackPattern payload; part of the host state, so a reloaded project plays without the editor being opened.
  std::string mPlaybackPatternJson;

  // Stores pad cursor positions (x,y) and synced flag per family:index.
  struct PadPos { double x = 0.5, y = 0.5; bool synced = true; };
  std::map<std::string, PadPos> mPadPositions;

  // Per‑instance ID for localStorage namespacing.
  std::string mInstanceId;
#endif

  // Flag set by UnserializeState to request UI state refresh on the UI thread (via OnIdle).
  std::atomic<bool> mPendingStateRefresh{false};

  // Guards mCachedProjectJson and mPadPositions: the UI thread writes them, while the host may call SerializeState/UnserializeState
  // from its own thread.
  // Project file work waits here between the busy note and the page's go-ahead, so the note is drawn before the host blocks.
  std::string mPendingIoPath;
  std::string mPendingIoJson;
  bool mPendingIoIsSave = false;
  mutable std::mutex mStateMutex;

  std::vector<dgg::Track> mTracks;
  dgg::MidiExportService  mMidiExport;

  // Scheduler for host‑sync playback; thread‑safe for cross‑thread use.
  dgg::Scheduler mScheduler;

  // PreviewScheduler for internal preview playback; thread‑safe.
  dgg::PreviewScheduler mPreviewScheduler;

  // Loop range beats; -1.0 means no range.
  std::atomic<double> mLoopStartBeat{ -1.0 };
  std::atomic<double> mLoopEndBeat{ -1.0 };

#if IPLUG_DSP
  // One pool per kick instance (dsp/808InstrumentTable.h, family "kick": High Stack, Open), monophonic: one voice is one circuit, a hit on a ringing kick continues it.
  // Pool index = poolSlot = paramIndex.
  std::array<dgg::VoicePool<dgg::KickVoice808, 1>, dgg::CountInstruments("kick")> mKickPools;
  // Calls f(instrumentRow, pool) for every kick instance, in table order.
  template <typename F> void ForEachKickPool(F&& f);
  template <typename F> void ForEachKickPool(F&& f) const;

  // One pool per snare instance (dsp/808InstrumentTable.h, family "snare"): the instances of kind SnareSd (Center, Off Center, Edge,
  // Sidestick) play the SD circuit, those of kind RmRim (Rimshot, Rim Only) the Rim Shot circuit (RM sheet, RmVoice808). The
  // instance's poolSlot is its index in the array of its kind.
  std::array<dgg::VoicePool<dgg::SnareVoice808, 8>, dgg::CountInstruments("snare", dgg::EngineKind::SnareSd)> mSnareSdPools;
  std::array<dgg::VoicePool<dgg::RmVoice808, 6>, dgg::CountInstruments("snare", dgg::EngineKind::RmRim)> mSnareRmPools;
  // Calls f(instrumentRow, pool) for every snare instance, in table order.
  template <typename F> void ForEachSnarePool(F&& f);
  template <typename F> void ForEachSnarePool(F&& f) const;
  void TriggerInstrument(const dgg::InstrumentDef& inst, double velocity01, double gain = 1.0, bool accent = false);
  void Setup909Pools(double sampleRate);                 // voice identity and sample rate of the TR-909 pools
  void Trigger909(const dgg::InstrumentDef& inst, double velocity01, double gain);   // TR-909 mode: the row plays its 909 voice
  void SetTotalAccent909(int steps, bool accented, bool dacDirect = false, bool strong = false);   // audio thread, before a trigger: how the 909 gets its DAC code
  void Prepare909Rim();                                  // TR-909 mode: builds the live Rim Shot hosts (worker thread, about 1.4 s), once per sample rate

  // One voice pool per Hi‑Hat instance (dsp/808InstrumentTable.h, family "hihat": Closed Edge, Tight Edge, Open Edge 0/4, Closed Tip,
  // Tight Tip); pool index = poolSlot = paramIndex. Choke: a hit of the Closed circuit chokes the pools of the Open circuit.
  std::array<dgg::VoicePool<dgg::HiHat808Voice, 8>, dgg::CountInstruments("hihat")> mHiHatPools;
  dgg::HiHatCircuit808 mHiHatCircuit;   // audio thread: the trigger rules of the hi-hat circuits
  template <typename F> void ForEachHiHatPool(F&& f);
  template <typename F> void ForEachHiHatPool(F&& f) const;

  // Five voice pools for Tom positions (Hi, Rack2, Mid, Floor1, Low). Shared polyphony slider.
  // One pool per tom articulation, in the order of the Note Editor: Rack Tom 1 (HT, tom position) Center/Rimshot/Rim Only (notes 48/82/81),
  // Rack Tom 2 (MT) 47/80/79, Rack Tom 3 (LT) 45/78/77, Floor Tom 1 (MC, conga position) 43/75/74, Floor Tom 2 (LC) 41/73/72.
  // The HT conga is the Custom-tab conga (no pool yet).
  std::array<dgg::VoicePool<dgg::TomVoice808, 6>, dgg::CountInstruments("tom")> mTomPools;
  std::array<dgg::VoicePool<dgg::RimLiveVoice909, 1>, dgg::CountInstruments("snare", dgg::EngineKind::RmRim)> m909RimPools;   // TR-909 mode: the Rim Shot rows (pool index = poolSlot), live model, one voice per row (a retrigger continues the circuit)
  std::array<dgg::VoicePool<dgg::CachedVoice909, 4>, dgg::kNumInstruments> m909Pools;   // TR-909 mode: one pool per table row (only the rows of VoiceForInstrument909 are used), played into the row's mixer channel
  // Calls f(instrumentRow, pool) for every tom instance, in table order (pool index = poolSlot = paramIndex).
  template <typename F> void ForEachTomPool(F&& f);
  template <typename F> void ForEachTomPool(F&& f) const;

  // Custom instruments (Drum Engine > Custom tab, dsp/CustomInstrumentRegistry.h): one pool per implementation kind and registry index, played into the Custom channel.
  // The track a custom instrument is assigned to (Add Track dialog) gives its GM note and track id (setCustomInstruments).
  std::array<dgg::VoicePool<dgg::TomVoice808, 6>, dgg::kNumCustomInstruments> mCustomPools;      // the instruments of kind Tom
  std::array<dgg::VoicePool<dgg::RmVoice808, 6>, dgg::kNumCustomInstruments> mCustomRmPools;     // the instruments of kind RmClaves (RM sheet); the pool of the other kind stays idle
  std::array<dgg::VoicePool<dgg::HcVoice808, 6>, dgg::kNumCustomInstruments> mCustomHcPools;     // the instruments of kind HcClap / HcMaracas (HC sheet); the pools of the other kinds stay idle
  std::array<dgg::VoicePool<dgg::Pc2Voice808, 1>, dgg::kNumCustomInstruments> mCustomPc2Pools;   // the instrument of kind Pc2 (PC-2 sheet, one circuit: a hit retriggers it); the pools of the other kinds stay idle
  std::array<dgg::VoicePool<dgg::CbVoice808, 6>, dgg::kNumCustomInstruments> mCustomCbPools;     // the instrument of kind Cowbell (CB sheet); the pools of the other kinds stay idle
  std::array<dgg::VoicePool<dgg::CachedVoice909, 4>, dgg::kNumCustomInstruments> m909CustomPools;   // the instruments of kind Kit909 (909 voice from the baked sets); the pools of the other kinds stay idle
  std::atomic<int> mCustomNote[dgg::kNumCustomInstruments];   // GM note of the assigned track, -1: none
  std::atomic<bool> mUiPreviewAccent{false};   // Drum Engine "Preview with accent" switch, set with each UI preview note
  std::atomic<bool> mUiPreviewStrong{false};   // instrument accent of the previewed note
  std::atomic<int> mUiPreviewTotalAcc{0};   // Total Accent of the open block, set with each Note Editor preview note
  std::atomic<double> mCustomPreviewGain[dgg::kNumCustomInstruments];   // volume knob of a card without a track: scales the preview velocity (unity = 1)
  void HandleSetCustomPreviewGain(const nlohmann::json& payload);
  std::mutex mCustomMutex;
  std::string mCustomTrackId[dgg::kNumCustomInstruments];     // its track id (guarded by mCustomMutex)
  void HandleSetCustomInstruments(const nlohmann::json& payload);
  void HandleCustomPreview(const nlohmann::json& payload);   // UI preview of a custom instrument: MIDI note-on on kCustomPreviewMidiChannel, note = registry index
  int CustomInstrumentForTrack(const std::string& trackId);   // audio thread (try-lock): index or -1
  void TriggerCustom(int k, double velocity01, double gain = 1.0, bool accent = false);

  // One voice pool per Cymbal instance (dsp/808InstrumentTable.h, family "cymbal": Crash and Mute of each of the five cymbals, pool
  // index = poolSlot = paramIndex, even = Crash, odd = Mute); a Mute hit triggers ChokeAll on the Crash pool of its cymbal.
  // Cymbal plays through the same engine as Ride (see dsp/808RideVoice.h Articulation::Crash).
  std::array<dgg::VoicePool<dgg::RideVoice808, 3>, dgg::CountInstruments("cymbal")> mCymbalPools;
  template <typename F> void ForEachCymbalPool(F&& f);
  template <typename F> void ForEachCymbalPool(F&& f) const;

  // Six voice pools for Ride articulations (BowTip, BowShank, BellTip, BellShank, Edge, Mute). Mute chokes others.
  std::array<dgg::VoicePool<dgg::RideVoice808, 3>, dgg::CountInstruments("ride")> mRidePools;
  template <typename F> void ForEachRidePool(F&& f);
  template <typename F> void ForEachRidePool(F&& f) const;

  // Per‑note gain multipliers applied at trigger time. Separate for Internal and LoFi engines. Default 1.0.
  std::atomic<double> mArticulationGain[128];
  std::atomic<double> mArticulationGainLoFi[128];

  // Peak level accumulators per family for VU meter, read by OnIdle.
  std::atomic<double> mFocusPeak[7] = { 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 };

  // Global engine mode (Internal=0, LoFi=1).
  std::atomic<int> mEngineMode{0};

  // Active flag set by host OnActivate; if false, ProcessBlock skips processing.
  std::atomic<bool> mActive{true};
  uint64_t mStreamBlockStart = 0;   // sample position of the start of the current block since the start of processing: the clock of the shared 909 noise stream (dsp/909NoiseStream.h); audio thread
  // Host automation (dsp/HostParams.h). The plugin state is the source of truth, the parameters mirror it: a value the host changed is
  // written into the state by the audio thread (sample blocks) and then taken over by the main thread (UI, cache bakes); an edit of the UI
  // is reported to the host. mUiValue is the value UI, state and host last agreed on.
  void ApplyHostParamsToAudio();                 // audio thread
  void ServiceHostParams();                      // main thread, OnIdle
  void SyncParamsFromState(bool fromUser);       // after the UI or a load changed the state; fromUser: report the changes to the host
  void ApplyVoiceValue(const std::string& family, const std::string& param, double value, int index, bool fromUi);
  std::unique_ptr<std::atomic<bool>[]> mHostDirty, mHostGesture;
  std::atomic<bool> mAnyHostDirty{false};
  std::vector<double> mUiValue, mUiPrevValue;    // main thread
  std::vector<int64_t> mGestureMs;               // main thread
  std::map<std::pair<std::string, int>, int64_t> mHostCommitMs;   // cards the host moved: committed like a released knob once they rest

  void MarkProjectDirty();           // tells the host that saved state changed outside of the parameters (parameter edits report themselves)
  bool mLoadingState = false;        // UnserializeState runs: what it sets is the saved state
  bool mProjectJsonSeen = false;     // the first project JSON of the UI after a load is the loaded one, re-serialized: no change

  IMidiQueue mMidiQueue;            // host note-ons, hi-hat pedal and cymbal grabs, applied at their sample offset inside ProcessBlock; audio thread
  void HandleMidiEvent(const IMidiMsg& msg);
  void GrabCymbal(int note);        // choke: every sounding hit of the cymbal of this note
  bool mPedalClosed = false;        // hi-hat pedal (CC4); audio thread
  IPlugQueue<IMidiMsg> mPreviewQueue{64};   // auditioning of the UI (not host MIDI: its channels carry a meaning), triggered at the next block
  void TriggerPreviewNote(const IMidiMsg& msg);

  // User‑controlled mute flag, independent of host activation.
  std::atomic<bool> mUserMuted{false};

  // Flag indicating voice parameters have been configured; prevents overwriting with defaults.
  std::atomic<bool> mVoiceParamsConfigured{false};





  // Hits that found no baked variant, written on the audio thread, serviced in OnIdle() by DrainCacheMisses():
  // Ride/HiHat/Cymbal by GM note (keys carry no velocity: the pool's current key is loaded or baked).
  std::atomic<uint64_t> mMissNoteBits[2]{{0}, {0}};
  std::atomic<uint64_t> mMissAccentNoteBits[2]{{0}, {0}};   // the same for accented hits (their accented set is baked on demand)
  // A knob of a Ride / HiHat / Cymbal is being dragged: set by every setVoiceParam of these families, cleared by the commitVoiceParam at the mouse release (a watchdog ends a drag whose release never arrived).
  // While it is set, DrainCacheMisses() bakes nothing: the preview hits of the drag run through moving knob values and every one of them is a different key; the release bakes the final values.
  std::atomic<bool> mParamDragging{false};
  std::atomic<int64_t> mParamEditMs{0};   // steady_clock milliseconds of the last setVoiceParam of these families
  void DrainCacheMisses();
  void TriggerGmNoteVoices(int note, double velocity01, bool accent = false);

  // Target variant count (1-20) for the Ride/HiHat/Crash render-cache
  // pools (see 808VariantPoolCache.h) -- part of the persisted project
  // state (SerializeState()), NOT the baked audio itself (that lives in
  // %APPDATA%\DrumGroover\Cache\..., see GetCacheDir()).
  std::atomic<int> mCacheVariantCount{7};
  std::atomic<double> mAccentAmount{0.0};   // 0..1, Drum Engine setting: the trigger amplitude of an accented note (0 = 4.09 V like a normal note, 1 = 14 V); 0 = accent has no effect

  // Offline render (bounce/export): audio thread, called at the start of
  // every block. On the first offline block it loads every pool's set for
  // its current knob values (queueing whatever is missing), and on every
  // offline block it waits until the baker is idle -- so the render never
  // plays a live-synthesised hit for a set that is merely not loaded
  // yet or still baking, and sounds like playback. Blocking is fine here,
  // an offline render is not real time.
  void WaitForCacheBeforeOfflineRender();
  bool mOfflineCachePrepared = false;
  std::atomic<bool> mOfflineLiveActive{false};   // audio thread: voices are switched to live synthesis for an offline render
  bool mOffline909Live = false;   // audio thread: the 909 voices compute every hit (offline render)

  // Voice pools for Lo‑Fi engine, one per family.
  std::array<dgg::VoicePool<dgg::LoFiVoice, 4>, 6> mLoFiPools;

  // --- Mixer (see dsp/Mixer.h). --------------------------------------------
  // Full mixer state; UI thread writes via HandleMixerState, ProcessBlock
  // snapshots it under the lock at block start.
  mutable std::mutex mMixerMutex;
  dgg::MixerState mMixerState;

  // Mixer DSP module state — audio thread only (ProcessBlock).
  dgg::MixerProcessor mMixerProc;

  // One mono buffer per mixer channel, reused by every ProcessBlock (grown in OnReset / when a larger block arrives) so the audio
  // thread does not allocate per block. Audio thread only.
  std::array<std::vector<double>, dgg::kMixerNumChannels> mChanBuf;

  // Further buffers of ProcessBlock, reused the same way. Audio thread only.
  std::vector<dgg::DueEvent> mDueEvents;                       // events of the host and the preview scheduler in this block
  std::shared_ptr<const dgg::FullPattern> mDuePattern[2];      // the patterns mDueEvents points into
  std::vector<double> mMonoR;                                  // right channel of the mixer when the host is mono
  dgg::MixerState mMixBlock;                                   // the mixer state of the last block; kept while the UI thread holds the lock

  // What OnIdle last told the UI, so that nothing is sent while nothing happens. UI thread only.
  int mMeterQuietTicks = 0;                                    // idle ticks without a level and without playback
  int mPositionTail = 0;                                       // ticks the positions are still sent after playback started or stopped
  bool mSentHostPlaying = false, mSentPreviewPlaying = false;
  int64_t mSongPosSentMs = 0;

  // Per-block peak accumulators for the mixer strip meters (L/R), read by
  // OnIdle() in the 'mixerLevels' bridge message. Same CAS pattern as mFocusPeak.
  std::atomic<double> mMixerPeakL[dgg::kMixerNumChannels] = {};
  std::atomic<double> mMixerPeakR[dgg::kMixerNumChannels] = {};
  std::atomic<double> mMixerMasterPeakL{0.0}, mMixerMasterPeakR{0.0};
  std::atomic<double> mMixerRevPeakL{0.0},    mMixerRevPeakR{0.0};
  std::atomic<double> mMixerDelPeakL{0.0},    mMixerDelPeakR{0.0};
  // Peak of the signal ENTERING a Lim slot (pre-limiting), per channel + master.
  // Read by OnIdle() in 'mixerLevels' so the UI can show how far above its
  // ceiling a limiter's input ran (i.e. whether it engaged). Same CAS pattern.
  std::atomic<double> mMixerLimInL[dgg::kMixerNumChannels] = {};
  std::atomic<double> mMixerLimInR[dgg::kMixerNumChannels] = {};
  std::atomic<double> mMixerMasterLimInL{0.0}, mMixerMasterLimInR{0.0};
  // Peak of the signal LEAVING a Lim slot (post-limiting), same layout.
  std::atomic<double> mMixerLimOutL[dgg::kMixerNumChannels] = {};
  std::atomic<double> mMixerLimOutR[dgg::kMixerNumChannels] = {};
  std::atomic<double> mMixerMasterLimOutL{0.0}, mMixerMasterLimOutR{0.0};
  // Deepest limiter gain reduction (1 - gain) since the last read, same layout.
  std::atomic<double> mMixerLimGrL[dgg::kMixerNumChannels] = {};
  std::atomic<double> mMixerLimGrR[dgg::kMixerNumChannels] = {};
  std::atomic<double> mMixerMasterLimGrL{0.0}, mMixerMasterLimGrR{0.0};
  // Loudest audible channel input after Kit Gain (Kit Gain strip meter). Same CAS pattern.
  std::atomic<double> mMixerKitInL{0.0}, mMixerKitInR{0.0};

  // Shared dispatch for triggering a GM note; handles internal or LoFi engine routing based on mEngineMode.
  void TriggerGmNote(int note, double velocity01, bool accent = false);
  // Accent of a hit, 0..1 of the 808 trigger range (4.09 V .. 14 V trigger amplitude at the circuit): 0 for a normal note, the Accent amount for an accented one;
  // at amount 0 every note plays as before. Only the circuit voices with an accent stage use it.
  double AccentFor(bool accent) const;

  // Mixer state as JSON (bridge push + host project save). Locks mMixerMutex.
  nlohmann::json BuildMixerStateJson() const;

  // Helpers to build/apply voice params and articulation gains JSON for serialization.
  nlohmann::json BuildVoiceParamsJson() const;
  nlohmann::json BuildArticulationGainsJson(bool loFi) const;
  void ApplyVoiceParamsJson(const nlohmann::json& voiceParams);
  void ApplyArticulationGainsJson(const nlohmann::json& gains, bool loFi);

  // Pushes engine and project state to UI.
  void PushEngineAndProjectStateToUI();
#endif
};