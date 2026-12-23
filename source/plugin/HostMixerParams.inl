// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
//
// Mixer defaults and presets built in, and the mapping of host parameters to mixer values.
// Part of DrumGroover.cpp: included there once, at this place in the translation unit; not compiled on its own.

static const char* kMixerChannelNames[dgg::kMixerNumChannels] = {
  "kick", "snare", "hihat",
  "rackTom1", "rackTom2", "rackTom3", "floorTom1", "floorTom2",
  "cymbal1", "cymbal2", "cymbal3", "cymbal4", "cymbal5",
  "ride", "custom"
};

namespace { constexpr int kUiPreviewMidiChannel = 14; }   // MIDI channel 15: UI auditioning of the kit notes; accented only if the payload says so (live MIDI uses velocity >= 100)
namespace { constexpr int kCustomPreviewMidiChannel = 15; }   // MIDI channel 16: reserved for the UI preview of custom instruments
static const char* FxTypeName(int type)
{
  switch (type)
  {
    case 0: return "eq";     case 1: return "comp";   case 2: return "sat";
    case 3: return "ts";     case 4: return "lim";    case 5: return "reverb";
    case 6: return "delay";  default: return "";
  }
}

// The mixer of an engine before the user changed anything.
dgg::MixerState DefaultMixerForEngine(int engineMode)
{
  dgg::MixerState st;
  st.ApplyDefaults();   // per-engine defaults go below
  if (engineMode != static_cast<int>(EngineMode::LoFi))   // 808 (and the 909 mode, whose other instruments are 808 voices): kit gain and the channel faders (dB)
  {
    st.kitGainDb = 0.0;
    auto fader = [&st](dgg::MixerChannel c, double db) { st.channels[static_cast<int>(c)].gainDb = db; };
    fader(dgg::MixerChannel::Kick, 8.0);
    fader(dgg::MixerChannel::Snare, 9.0);
    fader(dgg::MixerChannel::HiHat, -2.0);
    fader(dgg::MixerChannel::RackTom1, -2.0);
    fader(dgg::MixerChannel::RackTom2, 2.0);
    fader(dgg::MixerChannel::RackTom3, 1.0);
    fader(dgg::MixerChannel::FloorTom1, 3.0);
    fader(dgg::MixerChannel::FloorTom2, -3.0);
    fader(dgg::MixerChannel::Cymbal1, 9.0);
    fader(dgg::MixerChannel::Cymbal2, 13.0);
    fader(dgg::MixerChannel::Cymbal3, 12.0);
    fader(dgg::MixerChannel::Cymbal4, 11.0);
    fader(dgg::MixerChannel::Cymbal5, 10.0);
    fader(dgg::MixerChannel::Ride, 15.0);
    fader(dgg::MixerChannel::Custom, -7.6);
    // Auto gain target peaks (fader values relative to the kick, source: Valgaray): Kick 0, Snare -2.5, all others -10.
    // Hand Clap shares the Custom channel with Cowbell, Claves, Rim Shot, Maracas and PC-2, so Custom gets -10.
    for (int i = 0; i < static_cast<int>(dgg::MixerChannel::Count); ++i) st.channels[i].autoTargetDb = -10.0;
    st.channels[static_cast<int>(dgg::MixerChannel::Kick)].autoTargetDb = 0.0;
    st.channels[static_cast<int>(dgg::MixerChannel::Snare)].autoTargetDb = -2.5;
    // Stereo placement from the drummer's seat (right-handed kit), at most 50 % to either side (-1 = left, +1 = right).
    auto pan = [&st](dgg::MixerChannel c, double p) { st.channels[static_cast<int>(c)].pan = p; };
    pan(dgg::MixerChannel::HiHat, -0.35);
    pan(dgg::MixerChannel::RackTom1, -0.30);
    pan(dgg::MixerChannel::RackTom2, -0.10);
    pan(dgg::MixerChannel::RackTom3, 0.10);
    pan(dgg::MixerChannel::FloorTom1, 0.30);
    pan(dgg::MixerChannel::FloorTom2, 0.50);
    pan(dgg::MixerChannel::Cymbal1, -0.45);
    pan(dgg::MixerChannel::Cymbal2, -0.225);
    pan(dgg::MixerChannel::Cymbal3, 0.0);
    pan(dgg::MixerChannel::Cymbal4, 0.225);
    pan(dgg::MixerChannel::Cymbal5, 0.45);
    pan(dgg::MixerChannel::Ride, 0.35);
  }
  return st;
}

// Built-in mixer preset of the 909 mode.
constexpr const char* kPreset909Stereo = "TR-909 Stereo";

// The default mixer with the pan positions of the TR-909 MIX OUT: each voice feeds the left and the right bus over one
// resistor each (Multi Jack Board R501-R529, same values on the Nava), so tan(theta) of the equal-power pan is Rleft / Rright.
// Voices with equal resistors (BD, SD, MT, RS, HC) stay in the centre; so does the Custom channel, which the Hand Clap shares.
dgg::MixerState Mixer909Stereo()
{
  dgg::MixerState st = DefaultMixerForEngine(static_cast<int>(EngineMode::Kit909));
  for (auto& c : st.channels) c.pan = 0.0;
  auto pan = [&st](dgg::MixerChannel c, double rLeft, double rRight) {
    st.channels[static_cast<int>(c)].pan = std::atan2(rLeft, rRight) * 4.0 / 3.14159265358979323846 - 1.0;
  };
  pan(dgg::MixerChannel::HiHat, 8.2, 15.0);
  pan(dgg::MixerChannel::RackTom1, 8.2, 15.0);    // HT
  pan(dgg::MixerChannel::RackTom3, 15.0, 8.2);    // LT
  pan(dgg::MixerChannel::FloorTom1, 15.0, 8.2);   // LT, pitched down
  pan(dgg::MixerChannel::FloorTom2, 15.0, 8.2);   // LT, pitched down
  for (const auto c : { dgg::MixerChannel::Cymbal1, dgg::MixerChannel::Cymbal2, dgg::MixerChannel::Cymbal3, dgg::MixerChannel::Cymbal4, dgg::MixerChannel::Cymbal5 })
    pan(c, 10.0, 12.0);                           // Crash
  pan(dgg::MixerChannel::Ride, 15.0, 8.2);
  return st;
}

// The host parameters (dsp/HostParams.h), built once from the instrument table and the default mixer of the 808 engine.
const std::vector<dgg::HostParam>& HostParamList()
{
  static const std::vector<dgg::HostParam> list = [] {
    nlohmann::json table = dgg::InstrumentTableWithCustomsToJson();
    dgg::AddControls909(table);
    return dgg::BuildHostParams(table, DefaultMixerForEngine(static_cast<int>(EngineMode::Internal)));
  }();
  return list;
}

bool IsMixerParam(const dgg::HostParam& p)
{
  using T = dgg::HostParam::Target;
  return p.target == T::Kit || p.target == T::Channel || p.target == T::Master || p.target == T::ReverbBus || p.target == T::DelayBus || p.target == T::Fx;
}

double StripValue(const dgg::MixerState& m, const dgg::HostParam& p)
{
  using T = dgg::HostParam::Target;
  using F = dgg::HostParam::Field;
  if (p.target == T::Kit) return m.kitGainDb;
  if (p.target == T::ReverbBus || p.target == T::DelayBus)
  {
    const dgg::BusState& b = p.target == T::ReverbBus ? m.reverbBus : m.delayBus;
    return p.field == F::Gain ? b.gainDb : p.field == F::Pan ? b.pan : (b.mute ? 1.0 : 0.0);
  }
  const dgg::ChannelState& c = p.target == T::Master ? m.master : m.channels[p.channel];
  switch (p.field)
  {
    case F::Gain: return c.gainDb;
    case F::Pan: return c.pan;
    case F::Mute: return c.mute ? 1.0 : 0.0;
    case F::Solo: return c.solo ? 1.0 : 0.0;
    case F::SendReverb: return c.sendReverb;
    case F::SendDelay: return c.sendDelay;
    default: return 0.0;
  }
}

// The slots of an FX strip.
template <class Mixer, class F>
void ForEachFxSlot(Mixer& m, int strip, F&& f)
{
  if (strip == dgg::kHostStripReverb) f(m.reverbBus.fx[0]);
  else if (strip == dgg::kHostStripDelay) f(m.delayBus.fx[0]);
  else for (auto& slot : (strip == dgg::kHostStripMaster ? m.master : m.channels[strip]).fx) f(slot);
}

// False: the parameter has no value in the mixer (the strip does not hold the FX module).
bool MixerValue(const dgg::MixerState& m, const dgg::HostParam& p, double& out)
{
  if (p.target != dgg::HostParam::Target::Fx) { out = StripValue(m, p); return true; }
  bool found = false;
  ForEachFxSlot(m, p.channel, [&](const dgg::FxSlotState& slot) { if (!found && slot.type == p.fxType) { out = slot.p[p.fxParam]; found = true; } });
  return found;
}

void SetMixerValue(dgg::MixerState& m, const dgg::HostParam& p, double v)
{
  using T = dgg::HostParam::Target;
  using F = dgg::HostParam::Field;
  if (p.target == T::Fx) { ForEachFxSlot(m, p.channel, [&](dgg::FxSlotState& slot) { if (slot.type == p.fxType) slot.p[p.fxParam] = v; }); return; }
  if (p.target == T::Kit) { m.kitGainDb = v; return; }
  if (p.target == T::ReverbBus || p.target == T::DelayBus)
  {
    dgg::BusState& b = p.target == T::ReverbBus ? m.reverbBus : m.delayBus;
    if (p.field == F::Gain) b.gainDb = v; else if (p.field == F::Pan) b.pan = v; else b.mute = v > 0.5;
    return;
  }
  dgg::ChannelState& c = p.target == T::Master ? m.master : m.channels[p.channel];
  switch (p.field)
  {
    case F::Gain: c.gainDb = v; break;
    case F::Pan: c.pan = v; break;
    case F::Mute: c.mute = v > 0.5; break;
    case F::Solo: c.solo = v > 0.5; break;
    case F::SendReverb: c.sendReverb = v; break;
    case F::SendDelay: c.sendDelay = v; break;
    default: break;
  }
}

// The mixer change of one parameter in the shape of the 'mixerState' message (a partial one).
void AddMixerChange(nlohmann::json& out, const dgg::HostParam& p, double v)
{
  using T = dgg::HostParam::Target;
  using F = dgg::HostParam::Field;
  if (p.target == T::Kit) { out["kitGainDb"] = v; return; }
  if (p.target == T::Fx)
  {
    const char* id = p.channel == dgg::kHostStripMaster ? "master" : p.channel == dgg::kHostStripReverb ? "reverbBus" : p.channel == dgg::kHostStripDelay ? "delayBus" : kMixerChannelNames[p.channel];
    out["fx"].push_back({ {"id", id}, {"type", FxTypeName(p.fxType)}, {"index", p.fxParam}, {"value", v} });
    return;
  }
  nlohmann::json& strip = p.target == T::Master ? out["master"] : p.target == T::ReverbBus ? out["reverbBus"]
    : p.target == T::DelayBus ? out["delayBus"] : out["channels"][kMixerChannelNames[p.channel]];
  const char* key = p.field == F::Gain ? "gainDb" : p.field == F::Pan ? "pan" : p.field == F::Mute ? "mute" : p.field == F::Solo ? "solo"
    : p.field == F::SendReverb ? "sendReverb" : "sendDelay";
  if (p.isBool) strip[key] = v > 0.5; else strip[key] = v;
}

constexpr double kHostValueTolerance = 0.0002;   // the parameters have a step of 0.0001
bool SameValue(double a, double b) { return std::abs(a - b) <= kHostValueTolerance; }
