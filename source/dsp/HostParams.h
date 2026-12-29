// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
#pragma once
// The parameters the host can automate: accent amount, the mixer, the FX modules and every knob of every instrument card. An FX parameter
// belongs to (strip, module type), not to a slot position, as in the UI; it acts while the strip holds that module. The list is generated from the instrument table, in a fixed order; a parameter's index is its position in it.
// The plugin state (mixer, voices, gains) stays the source of truth; the parameters mirror it.
#include "Mixer.h"
#if __has_include(<nlohmann/json.hpp>)
#include <nlohmann/json.hpp>
#else
#include "json.hpp"
#endif

#include <string>
#include <vector>

namespace dgg {

struct HostParam
{
  enum class Target { Accent, Kit, Channel, Master, ReverbBus, DelayBus, Fx, Voice, Volume };
  enum class Field { Value, Gain, Pan, Mute, Solo, SendReverb, SendDelay };
  Target target = Target::Voice;
  Field field = Field::Value;
  std::string name, group;
  double min = 0.0, max = 1.0, def = 0.0;
  bool isBool = false;
  double step = 0.0001;
  int channel = 0;            // Channel: mixer channel; Fx: strip (kHostStripMaster, ...); Volume of a custom instrument: its registry index
  int fxType = -1, fxParam = 0;   // Fx: module type and position in FxSlotState::p
  std::string family, key;    // Voice: the 'setVoiceParam' address (with index)
  int index = 0;
  int note = -1;              // Volume of a kit row: its GM note; -1: a custom instrument (note assigned per track)
};

inline constexpr const char* kHostChannelNames[kMixerNumChannels] = {
  "Kick", "Snare", "Hi-Hat", "Rack Tom 1", "Rack Tom 2", "Rack Tom 3", "Floor Tom 1", "Floor Tom 2",
  "Cymbal 1", "Cymbal 2", "Cymbal 3", "Cymbal 4", "Cymbal 5", "Ride", "Custom",
};

// Strips of the FX parameters: the mixer channels, then master and the two buses.
inline constexpr int kHostStripMaster = kMixerNumChannels, kHostStripReverb = kMixerNumChannels + 1, kHostStripDelay = kMixerNumChannels + 2;

struct HostFxParamDef { const char* name; double min, max, def, step; };
struct HostFxModuleDef { FxType type; const char* name; int numParams; HostFxParamDef params[9]; };

// MUST stay in sync with FX_DEFS of resources/web/mixer-tab.js (same order, ranges and defaults).
inline constexpr HostFxModuleDef kHostFxModules[] = {
  {FxType::Eq, "EQ", 9, {{"Low Freq", 20, 1000, 250, 0.0001}, {"Low Gain", -18, 18, 0, 0.0001}, {"Low Q", 0.3, 4, 3, 0.0001},
                         {"Mid Freq", 200, 8000, 1000, 0.0001}, {"Mid Gain", -18, 18, 0, 0.0001}, {"Mid Q", 0.3, 12, 1, 0.0001},
                         {"High Freq", 1000, 16000, 4000, 0.0001}, {"High Gain", -18, 18, 0, 0.0001}, {"High Q", 0.3, 4, 3, 0.0001}}},
  {FxType::Comp, "Comp", 5, {{"Threshold", -40, 0, -18, 0.0001}, {"Ratio", 1, 20, 4, 0.0001}, {"Attack", 0.1, 100, 10, 0.0001}, {"Release", 10, 1000, 150, 0.0001}, {"Makeup", 0, 24, 0, 0.0001}}},
  {FxType::Sat, "Saturation", 1, {{"Drive", 0, 100, 20, 0.0001}}},
  {FxType::Ts, "Transient", 2, {{"Attack", -100, 100, 0, 0.0001}, {"Sustain", -100, 100, 0, 0.0001}}},
  {FxType::Lim, "Limiter", 3, {{"Ceiling", -32, 12, -0.3, 0.0001}, {"Attack", 0, 5, 0.5, 0.0001}, {"Release", 1, 500, 50, 0.0001}}},
  {FxType::Reverb, "Reverb", 4, {{"Size", 0, 100, 50, 0.0001}, {"Decay", 0.1, 10, 2, 0.0001}, {"Damping", 0, 100, 40, 0.0001}, {"Mix", 0, 100, 100, 0.0001}}},
  {FxType::Delay, "Delay", 4, {{"Time", 1, 1000, 250, 0.0001}, {"Feedback", 0, 95, 30, 0.0001}, {"Mix", 0, 100, 25, 0.0001}, {"Mode", 0, 3, 1, 1.0}}},
};

// table: InstrumentTableWithCustomsToJson() with AddControls909(); mix: the mixer the parameter defaults come from.
inline std::vector<HostParam> BuildHostParams(const nlohmann::json& table, const MixerState& mix)
{
  using P = HostParam;
  std::vector<P> out;
  auto add = [&](P::Target t, P::Field f, std::string name, std::string group, double min, double max, double def) -> P& {
    P p; p.target = t; p.field = f; p.name = std::move(name); p.group = std::move(group); p.min = min; p.max = max; p.def = def;
    p.isBool = f == P::Field::Mute || f == P::Field::Solo;
    out.push_back(std::move(p));
    return out.back();
  };

  add(P::Target::Accent, P::Field::Value, "Accent Amount", "Global", 0.0, 1.0, 0.0);
  add(P::Target::Kit, P::Field::Gain, "Kit Gain", "Mixer", -24.0, 24.0, mix.kitGainDb);

  auto strip = [&](P::Target t, int channel, const std::string& label, const ChannelState& c, bool sends, bool solo) {
    auto one = [&](P::Field f, const char* what, double min, double max, double def) { add(t, f, label + " " + what, "Mixer", min, max, def).channel = channel; };
    one(P::Field::Gain, "Fader", -60.0, 18.0, c.gainDb);
    one(P::Field::Pan, "Pan", -1.0, 1.0, c.pan);
    one(P::Field::Mute, "Mute", 0.0, 1.0, 0.0);
    if (solo) one(P::Field::Solo, "Solo", 0.0, 1.0, 0.0);
    if (sends) { one(P::Field::SendReverb, "Reverb Send", 0.0, 1.0, c.sendReverb); one(P::Field::SendDelay, "Delay Send", 0.0, 1.0, c.sendDelay); }
  };
  for (int i = 0; i < kMixerNumChannels; ++i) strip(P::Target::Channel, i, kHostChannelNames[i], mix.channels[i], true, true);
  strip(P::Target::Master, 0, "Master", mix.master, false, false);
  auto bus = [&](P::Target t, const char* label, const BusState& b) {
    add(t, P::Field::Gain, std::string(label) + " Fader", "Mixer", -60.0, 18.0, b.gainDb);
    add(t, P::Field::Pan, std::string(label) + " Pan", "Mixer", -1.0, 1.0, b.pan);
    add(t, P::Field::Mute, std::string(label) + " Mute", "Mixer", 0.0, 1.0, 0.0);
    add(t, P::Field::Solo, std::string(label) + " Solo", "Mixer", 0.0, 1.0, 0.0);
  };
  bus(P::Target::ReverbBus, "Reverb Return", mix.reverbBus);
  bus(P::Target::DelayBus, "Delay Return", mix.delayBus);

  for (int strip = 0; strip <= kHostStripDelay; ++strip)
  {
    const std::string label = strip < kMixerNumChannels ? kHostChannelNames[strip] : strip == kHostStripMaster ? "Master" : strip == kHostStripReverb ? "Reverb Return" : "Delay Return";
    for (const HostFxModuleDef& m : kHostFxModules)
    {
      if (strip == kHostStripReverb ? m.type != FxType::Reverb : strip == kHostStripDelay ? m.type != FxType::Delay : (m.type == FxType::Reverb || m.type == FxType::Delay)) continue;
      for (int i = 0; i < m.numParams; ++i)
      {
        const HostFxParamDef& d = m.params[i];
        P& p = add(P::Target::Fx, P::Field::Value, label + " " + m.name + " " + d.name, "FX " + label, d.min, d.max, d.def);
        p.channel = strip; p.fxType = static_cast<int>(m.type); p.fxParam = i; p.step = d.step;
      }
    }
  }

  for (const auto& row : table.at("instruments"))
  {
    const std::string rowName = row.at("name").get<std::string>();
    const std::string family = row.at("family").get<std::string>();
    const int index = row.at("paramIndex").get<int>();
    const auto& defaults = row.at("defaults");

    // The knobs of the card: the circuit knobs of the row, then the pots of its 909 voice (a key both have is one parameter).
    std::vector<nlohmann::json> knobs;
    for (const char* list : { "controls", "controls909" })
    {
      if (!row.contains(list)) continue;
      for (const auto& c : row.at(list))
      {
        bool known = false;
        for (const auto& k : knobs) known = known || k.at("key") == c.at("key");
        if (!known) knobs.push_back(c);
      }
    }
    for (const auto& c : knobs)
    {
      const std::string key = c.at("key").get<std::string>();
      const std::string label = c.at("label").get<std::string>();
      const bool pot909 = key.size() > 3 && key.compare(key.size() - 3, 3, "909") == 0;
      int sameLabel = 0;
      for (const auto& k : knobs) sameLabel += k.at("label") == c.at("label") && (k.at("key").get<std::string>().find("909") != std::string::npos) == pot909;
      std::string name = rowName + " ";
      if (pot909 && rowName.find("909") == std::string::npos) name += "909 ";
      if (sameLabel > 1) name += c.at("group").get<std::string>() + " ";
      name += label;
      const double def = defaults.contains(key) ? defaults.at(key).get<double>() : c.at("min").get<double>();
      P& p = add(P::Target::Voice, P::Field::Value, name, rowName, c.at("min").get<double>(), c.at("max").get<double>(), def);
      p.family = family; p.key = key; p.index = index; p.isBool = c.at("step").get<double>() >= 1.0;
    }

    const bool custom = family == "custom";
    const bool hasNote = row.contains("gm") && row.at("gm").is_number();
    if (custom || hasNote)
    {
      P& p = add(P::Target::Volume, P::Field::Value, rowName + " Volume", rowName, 0.0, 3.0, defaults.value("volume", 1.0));
      if (custom) p.channel = index; else p.note = row.at("gm").get<int>();
    }
  }
  return out;
}

}  // namespace dgg
