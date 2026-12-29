// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
//
// Mixer state and presets from / to the editor, and host automation.
// Part of DrumGroover.cpp: included there once, at this place in the translation unit; not compiled on its own.

static int MixerChannelIndexFromId(const std::string& id)
{
  for (int i = 0; i < dgg::kMixerNumChannels; ++i)
    if (id == kMixerChannelNames[i]) return i;
  return -1;
}

static int FxTypeFromName(const std::string& name)
{
  if (name == "eq")     return static_cast<int>(dgg::FxType::Eq);
  if (name == "comp")   return static_cast<int>(dgg::FxType::Comp);
  if (name == "sat")    return static_cast<int>(dgg::FxType::Sat);
  if (name == "ts")     return static_cast<int>(dgg::FxType::Ts);
  if (name == "lim")    return static_cast<int>(dgg::FxType::Lim);
  if (name == "reverb") return static_cast<int>(dgg::FxType::Reverb);
  if (name == "delay")  return static_cast<int>(dgg::FxType::Delay);
  return -1;
}


static void ParseMixerSlot(const nlohmann::json& j, dgg::FxSlotState& out)
{
  if (!j.is_object()) return;
  out.type = FxTypeFromName(j.value("type", ""));
  out.on = j.value("on", true);
  if (j.contains("params") && j["params"].is_array())
    for (size_t i = 0; i < j["params"].size() && i < dgg::kFxMaxParams; ++i)
      if (j["params"][i].is_number()) out.p[i] = j["params"][i].get<double>();
}

static void ParseMixerChannel(const nlohmann::json& j, dgg::ChannelState& c)
{
  if (!j.is_object()) return;
  c.gainDb = std::max(-60.0, std::min(18.0, j.value("gainDb", c.gainDb)));
  c.pan = std::max(-1.0, std::min(1.0, j.value("pan", c.pan)));
  c.mute = j.value("mute", false);
  c.solo = j.value("solo", false);
  c.sendReverb = std::max(0.0, std::min(1.0, j.value("sendReverb", c.sendReverb)));
  c.sendDelay = std::max(0.0, std::min(1.0, j.value("sendDelay", c.sendDelay)));
  c.autoTargetDb = std::max(-60.0, std::min(18.0, j.value("autoTargetDb", c.autoTargetDb)));
  if (j.contains("fx") && j["fx"].is_array())
    for (size_t i = 0; i < j["fx"].size() && i < 4; ++i) ParseMixerSlot(j["fx"][i], c.fx[i]);
}

static void ParseMixerBus(const nlohmann::json& j, dgg::BusState& b)
{
  if (!j.is_object()) return;
  b.gainDb = std::max(-60.0, std::min(18.0, j.value("gainDb", b.gainDb)));
  b.pan = std::max(-1.0, std::min(1.0, j.value("pan", b.pan)));
  b.mute = j.value("mute", false);
  b.solo = j.value("solo", false);
  if (j.contains("fx") && j["fx"].is_array() && j["fx"].size() > 0) ParseMixerSlot(j["fx"][0], b.fx[0]);
}

void DrumGroover::HandleMixerState(const nlohmann::json& payload)
{
  // Defaults first, then overlay whatever the payload provides — partial
  // payloads keep the missing parts at sane values instead of zeroing them.
  dgg::MixerState st = dgg::MixerState{};
  st.kitGainDb = std::max(-24.0, std::min(24.0, payload.value("kitGainDb", 0.0)));
  st.kitAutoTargetDb = std::max(-60.0, std::min(18.0, payload.value("kitAutoTargetDb", 0.0)));

  if (payload.contains("channels") && payload["channels"].is_object())
    for (auto& [id, j] : payload["channels"].items())
    {
      const int idx = MixerChannelIndexFromId(id);
      if (idx >= 0) ParseMixerChannel(j, st.channels[idx]);
    }
  if (payload.contains("master") && payload["master"].is_object())
    ParseMixerChannel(payload["master"], st.master);
  if (payload.contains("reverbBus") && payload["reverbBus"].is_object())
    ParseMixerBus(payload["reverbBus"], st.reverbBus);
  if (payload.contains("delayBus") && payload["delayBus"].is_object())
    ParseMixerBus(payload["delayBus"], st.delayBus);

  const std::string before = BuildMixerStateJson().dump();
  {
    std::lock_guard<std::mutex> lk(mMixerMutex);
    mMixerState = st;
  }
  if (BuildMixerStateJson().dump() != before) MarkProjectDirty();   // FX slots, bypass and Auto targets are not parameters
  DGG_Log("HandleMixerState: applied (" + std::to_string(payload.dump().size()) + " bytes)");
}

nlohmann::json DrumGroover::BuildMixerStateJson() const
{
  dgg::MixerState state;
  { std::lock_guard<std::mutex> lk(mMixerMutex); state = mMixerState; }

  auto slotToJson = [](const dgg::FxSlotState& s) -> nlohmann::json {
    if (s.type < 0) return nullptr; // empty slot
    nlohmann::json j;
    j["type"] = FxTypeName(s.type);
    j["on"] = s.on;
    j["params"] = std::vector<double>(s.p, s.p + dgg::kFxMaxParams);
    return j;
  };

  auto chanToJson = [&](const dgg::ChannelState& c) {
    nlohmann::json j;
    j["gainDb"] = c.gainDb;
    j["pan"] = c.pan;
    j["mute"] = c.mute;
    j["solo"] = c.solo;
    j["sendReverb"] = c.sendReverb;
    j["sendDelay"] = c.sendDelay;
    j["autoTargetDb"] = c.autoTargetDb;
    nlohmann::json fx = nlohmann::json::array();
    for (int i = 0; i < 4; ++i) fx.push_back(slotToJson(c.fx[i]));
    j["fx"] = fx;
    return j;
  };

  auto busToJson = [&](const dgg::BusState& b) {
    nlohmann::json j;
    j["gainDb"] = b.gainDb;
    j["pan"] = b.pan;
    j["mute"] = b.mute;
    j["solo"] = b.solo;
    nlohmann::json fx = nlohmann::json::array();
    fx.push_back(slotToJson(b.fx[0]));
    j["fx"] = fx;
    return j;
  };

  nlohmann::json out;
  out["kitGainDb"] = state.kitGainDb;
  out["kitAutoTargetDb"] = state.kitAutoTargetDb;
  nlohmann::json chans = nlohmann::json::object();
  for (int i = 0; i < dgg::kMixerNumChannels; ++i)
    chans[kMixerChannelNames[i]] = chanToJson(state.channels[i]);
  out["channels"] = chans;
  out["master"] = chanToJson(state.master);
  out["reverbBus"] = busToJson(state.reverbBus);
  out["delayBus"] = busToJson(state.delayBus);
  return out;
}

void DrumGroover::ApplyDefaultMixerForEngine(int engineMode)
{
  const dgg::MixerState st = DefaultMixerForEngine(engineMode);
  std::lock_guard<std::mutex> lk(mMixerMutex);
  mMixerState = st;
}

void DrumGroover::SendMixerPresetList()
{
  const std::string engine = MixerPresetEngineName(mEngineMode.load(std::memory_order_relaxed));
  std::vector<std::string> names;
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator(GetMixerPresetDir(engine), ec))
  {
    if (!entry.is_regular_file() || entry.path().extension() != ".json") continue;
    names.push_back(entry.path().stem().string());
  }
  std::sort(names.begin(), names.end());
  nlohmann::json builtin = nlohmann::json::array();
  const int mode = mEngineMode.load(std::memory_order_relaxed);
  if (const char* own = BuiltinMixerPreset(mode))
  {
    builtin.push_back(own);
    names.erase(std::remove(names.begin(), names.end(), std::string(own)), names.end());
  }
  SendBridgeMessage("mixerPresetList", { {"engine", engine}, {"presets", names}, {"builtin", builtin} });
}

void DrumGroover::HandleMixerPresetList(const nlohmann::json&) { SendMixerPresetList(); }

void DrumGroover::HandleMixerPresetSave(const nlohmann::json& payload)
{
  const std::string name = SanitizeMixerPresetName(payload.value("name", ""));
  if (name.empty()) return;
  const std::string engine = MixerPresetEngineName(mEngineMode.load(std::memory_order_relaxed));
  nlohmann::json file;
  file["name"] = name;
  file["mixer"] = BuildMixerStateJson();
  {
    std::ofstream out(MixerPresetFile(engine, name), std::ios::trunc);
    if (!out) { DGG_Log("HandleMixerPresetSave: cannot write '" + name + "'"); return; }
    out << file.dump(1);
  }
  SendMixerPresetList();
  SendBridgeMessage("mixerPresetLoaded", { {"name", name} });
}

void DrumGroover::HandleMixerPresetLoad(const nlohmann::json& payload)
{
  const std::string name = SanitizeMixerPresetName(payload.value("name", ""));
  if (name.empty()) return;
  const std::string engine = MixerPresetEngineName(mEngineMode.load(std::memory_order_relaxed));
  const int mode = mEngineMode.load(std::memory_order_relaxed);
  if (const char* own = BuiltinMixerPreset(mode); own && name == own)
  {
    const dgg::MixerState st = own == kPreset909Stereo ? Mixer909Stereo() : DefaultMixerForEngine(mode);
    {
      std::lock_guard<std::mutex> lk(mMixerMutex);
      mMixerState = st;
    }
    MarkProjectDirty();
    SendBridgeMessage("mixerState", BuildMixerStateJson());
    SendBridgeMessage("mixerPresetLoaded", { {"name", name} });
    return;
  }
  std::ifstream in(MixerPresetFile(engine, name));
  if (!in) { DGG_Log("HandleMixerPresetLoad: no preset '" + name + "'"); SendMixerPresetList(); return; }
  const nlohmann::json file = nlohmann::json::parse(in, nullptr, false);
  if (file.is_discarded() || !file.contains("mixer") || !file["mixer"].is_object()) { DGG_Log("HandleMixerPresetLoad: unreadable preset '" + name + "'"); return; }
  HandleMixerState(file["mixer"]);
  SendBridgeMessage("mixerState", BuildMixerStateJson());
  SendBridgeMessage("mixerPresetLoaded", { {"name", name} });
}

void DrumGroover::HandleMixerPresetDelete(const nlohmann::json& payload)
{
  const std::string name = SanitizeMixerPresetName(payload.value("name", ""));
  if (name.empty()) return;
  const std::string engine = MixerPresetEngineName(mEngineMode.load(std::memory_order_relaxed));
  std::error_code ec;
  std::filesystem::remove(MixerPresetFile(engine, name), ec);
  SendMixerPresetList();
}

void DrumGroover::HandleMixerPresetRename(const nlohmann::json& payload)
{
  const std::string name = SanitizeMixerPresetName(payload.value("name", ""));
  const std::string newName = SanitizeMixerPresetName(payload.value("newName", ""));
  if (name.empty() || newName.empty() || name == newName) return;
  const std::string engine = MixerPresetEngineName(mEngineMode.load(std::memory_order_relaxed));
  const auto from = MixerPresetFile(engine, name), to = MixerPresetFile(engine, newName);
  std::error_code ec;
  if (!std::filesystem::exists(from, ec) || std::filesystem::exists(to, ec)) { SendMixerPresetList(); return; }
  nlohmann::json file;
  { std::ifstream in(from); file = nlohmann::json::parse(in, nullptr, false); }
  if (file.is_discarded() || !file.is_object()) return;
  file["name"] = newName;
  { std::ofstream out(to, std::ios::trunc); if (!out) return; out << file.dump(1); }
  std::filesystem::remove(from, ec);
  SendMixerPresetList();
  SendBridgeMessage("mixerPresetRenamed", { {"name", name}, {"newName", newName} });
}

void DrumGroover::HandleMixerPresetDefault(const nlohmann::json&)
{
  ApplyDefaultMixerForEngine(mEngineMode.load(std::memory_order_relaxed));
  SendBridgeMessage("mixerState", BuildMixerStateJson());
  SendBridgeMessage("mixerPresetLoaded", { {"name", ""} });
}

void DrumGroover::OnParamChange(int paramIdx, EParamSource source, int)
{
  if (source != kHost || paramIdx < 0 || paramIdx >= NParams()) return;
  mHostDirty[paramIdx].store(true, std::memory_order_release);
  mAnyHostDirty.store(true, std::memory_order_release);
}

void DrumGroover::ApplyHostParamsToAudio()
{
  if (!mAnyHostDirty.exchange(false, std::memory_order_acquire)) return;
  const auto& list = HostParamList();
  for (int i = 0; i < static_cast<int>(list.size()); ++i)
  {
    if (!mHostDirty[i].exchange(false, std::memory_order_acquire)) continue;
    if (mHostGesture[i].load(std::memory_order_relaxed)) continue;   // the user holds the knob
    const dgg::HostParam& p = list[i];
    const double v = GetParam(i)->Value();
    if (IsMixerParam(p))
    {
      std::unique_lock<std::mutex> lk(mMixerMutex, std::try_to_lock);
      if (lk.owns_lock()) SetMixerValue(mMixerState, p, v);
      else { mHostDirty[i].store(true, std::memory_order_release); mAnyHostDirty.store(true, std::memory_order_release); }   // next block
    }
    else if (p.target == dgg::HostParam::Target::Accent) mAccentAmount.store(v, std::memory_order_relaxed);
    else if (p.target == dgg::HostParam::Target::Voice) ApplyVoiceValue(p.family, p.key, v, p.index, false);
    else
    {
      auto* gains = mEngineMode.load(std::memory_order_relaxed) == static_cast<int>(EngineMode::LoFi) ? mArticulationGainLoFi : mArticulationGain;
      const int note = p.note >= 0 ? p.note : mCustomNote[p.channel].load(std::memory_order_relaxed);
      if (note >= 0 && note < 128) gains[note].store(v, std::memory_order_relaxed);
      else mCustomPreviewGain[p.channel].store(v, std::memory_order_relaxed);
    }
  }
}

void DrumGroover::SyncParamsFromState(bool fromUser)
{
  const auto& list = HostParamList();
  const nlohmann::json voices = BuildVoiceParamsJson();
  dgg::MixerState mix;
  { std::lock_guard<std::mutex> lk(mMixerMutex); mix = mMixerState; }
  const bool loFi = mEngineMode.load(std::memory_order_relaxed) == static_cast<int>(EngineMode::LoFi);
  for (int i = 0; i < static_cast<int>(list.size()); ++i)
  {
    const dgg::HostParam& p = list[i];
    double cur = 0.0;
    if (IsMixerParam(p)) { if (!MixerValue(mix, p, cur)) continue; }
    else if (p.target == dgg::HostParam::Target::Accent) cur = mAccentAmount.load(std::memory_order_relaxed);
    else if (p.target == dgg::HostParam::Target::Voice)
    {
      const auto card = voices.find(p.family + ":" + std::to_string(p.index));
      if (card == voices.end() || !card->contains(p.key)) continue;
      cur = (*card)[p.key].get<double>();
    }
    else
    {
      const int note = p.note >= 0 ? p.note : mCustomNote[p.channel].load(std::memory_order_relaxed);
      cur = note >= 0 && note < 128 ? (loFi ? mArticulationGainLoFi : mArticulationGain)[note].load(std::memory_order_relaxed)
                                     : mCustomPreviewGain[p.channel].load(std::memory_order_relaxed);
    }

    IParam* param = GetParam(i);
    if (!fromUser)
    {
      param->Set(cur);
      mUiValue[i] = mUiPrevValue[i] = param->Value();
      continue;
    }
    if (SameValue(cur, param->Value())) continue;
    if (SameValue(cur, mUiValue[i]) || SameValue(cur, mUiPrevValue[i]))
    {
      // Not edited by the user: the host moved it and the UI had not seen that yet. A full mixer state of the UI must not undo it.
      if (IsMixerParam(p)) { std::lock_guard<std::mutex> lk(mMixerMutex); SetMixerValue(mMixerState, p, param->Value()); }
      continue;
    }
    if (!mHostGesture[i].exchange(true, std::memory_order_relaxed)) BeginInformHostOfParamChangeFromUI(i);
    SendParameterValueFromUI(i, param->ToNormalized(cur));
    mGestureMs[i] = NowMs();
    mUiValue[i] = mUiPrevValue[i] = param->Value();
  }
}

void DrumGroover::ServiceHostParams()
{
  constexpr int64_t kGestureEndMs = 500;   // no edit of the UI for this long: the gesture is over
  constexpr int64_t kCommitRestMs = 400;   // a card the host moves is committed (cache bake) once it rests this long
  const auto& list = HostParamList();
  const int64_t now = NowMs();
  nlohmann::json voice = nlohmann::json::array(), mixer = nlohmann::json::object(), gains = nlohmann::json::object();
  for (int i = 0; i < static_cast<int>(list.size()); ++i)
  {
    if (mHostGesture[i].load(std::memory_order_relaxed))
    {
      if (now - mGestureMs[i] < kGestureEndMs) continue;
      EndInformHostOfParamChangeFromUI(i);
      mHostGesture[i].store(false, std::memory_order_relaxed);
    }
    const double v = GetParam(i)->Value();
    if (SameValue(v, mUiValue[i])) continue;
    const dgg::HostParam& p = list[i];
    if (IsMixerParam(p))
    {
      { std::lock_guard<std::mutex> lk(mMixerMutex); SetMixerValue(mMixerState, p, v); }
      AddMixerChange(mixer, p, v);
    }
    else if (p.target == dgg::HostParam::Target::Accent)
    {
      mAccentAmount.store(v, std::memory_order_relaxed);
      SendBridgeMessage("accentAmount", { {"value", v} });
    }
    else if (p.target == dgg::HostParam::Target::Voice)
    {
      HandleSetVoiceParam({ {"family", p.family}, {"param", p.key}, {"value", v}, {"index", p.index} });
      mHostCommitMs[{p.family, p.index}] = now;
      voice.push_back({ {"family", p.family}, {"index", p.index}, {"key", p.key}, {"value", v} });
    }
    else
    {
      const int note = p.note >= 0 ? p.note : mCustomNote[p.channel].load(std::memory_order_relaxed);
      if (note >= 0 && note < 128) { HandleSetArticulationLevel({ {"note", note}, {"value", v} }); gains[std::to_string(note)] = v; }
      else HandleSetCustomPreviewGain({ {"index", p.channel}, {"value", v} });
    }
    mUiPrevValue[i] = mUiValue[i];
    mUiValue[i] = v;
  }
  if (!voice.empty()) SendBridgeMessage("hostVoiceValues", voice);
  if (!mixer.empty()) SendBridgeMessage("hostMixerValues", mixer);
  if (!gains.empty()) SendBridgeMessage("hostVolumeValues", gains);

  for (auto it = mHostCommitMs.begin(); it != mHostCommitMs.end();)
  {
    if (now - it->second < kCommitRestMs) { ++it; continue; }
    HandleCommitVoiceParam({ {"family", it->first.first}, {"index", it->first.second} });
    it = mHostCommitMs.erase(it);
  }
}
