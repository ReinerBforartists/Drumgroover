// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
//
// Machine-wide settings, cache folder, default index and the variant files on disk.
// Part of DrumGroover.cpp: included there once, at this place in the translation unit; not compiled on its own.

namespace {
// One flat cache folder, %APPDATA%\DrumGroover\Cache\, holds every baked variant set as "<baseName>_v<k>.f32"
// (k = 1..N). The base name spells out the instrument and every quantized setting including the sample rate
// (VariantPoolBaseName() of the voices), so it is the key: one set per distinct setting.
// "default.index" in the same folder lists the factory-default sets; those are never evicted and never removed by
// "Clear Cache". Everything else is capped at the user's cache limit (Cache panel, stored machine-wide in
// %APPDATA%\DrumGroover\settings.json). The cache is machine-local and independent of the project.
constexpr int kDefaultCacheLimitGiB = 5;
constexpr int kMinCacheLimitGiB = 1;
constexpr int kMaxCacheLimitGiB = 1000;

// Variant k of a set renders after k-1 steps of this much free-running
// metal-bank warmup, so the variants of a set start from different
// oscillator phases. Every bake job adds one random extra warmup up to
// kBakeSaltMaxSec, so no two bakes of the same setting are identical and any
// single missing variant can be baked on its own.
constexpr double kBakeWarmupStepSec = 0.2173;
constexpr double kBakeSaltMaxSec = 5.0;

// GetCacheDir() is reachable from the audio thread during offline rendering
// (ProcessBlock -> WaitForCacheBeforeOfflineRender -> Enqueue*VariantBake ->
// ... -> VariantFilePath() -> GetCacheDir()), which has no try/catch anywhere
// in its call chain (unlike OnMessage()). std::filesystem::temp_directory_path()
// without an error_code argument throws on failure (e.g. TMP/TEMP pointing at
// a missing directory), so the non-throwing overload is used with a
// relative-path fallback: no exception can propagate out of ProcessBlock.
std::filesystem::path GetCacheDir()
{
  std::filesystem::path base;
  const char* appData = std::getenv("APPDATA");
  if (appData && *appData) base = std::filesystem::path(appData);
  else
  {
    std::error_code ec;
    base = std::filesystem::temp_directory_path(ec);
    if (ec) base = std::filesystem::path(".");
  }
  std::filesystem::path dir = base / "DrumGroover" / "Cache";
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  return dir;
}

// Always-on application log (Release builds too): <temp>\DrumGroover.log (next to DrumGroover_debug.log), one line per event, about 1 MB at most (the previous file becomes DrumGroover.log.old).
// DGG_Log() above is the developer log that exists only with -DDGG_DEBUG_LOG=1. This one is kept to a minimum: one line per UI load (version, sample rate,
// cache folder, first-start decision), failed bakes and references, Pause / Close / Resume, and the default sets when there is something to bake.
void DggAppLog(const std::string& msg)
{
  static std::mutex mu;
  try
  {
    std::lock_guard<std::mutex> lk(mu);
    std::error_code ec;
    std::filesystem::path path = std::filesystem::temp_directory_path(ec) / "DrumGroover.log";
    if (ec) path = GetCacheDir().parent_path() / "DrumGroover.log";
    ec.clear();
    if (std::filesystem::exists(path, ec) && std::filesystem::file_size(path, ec) > (1u << 20))
      std::filesystem::rename(path, std::filesystem::path(path.string() + ".old"), ec);
    std::ofstream f(path, std::ios::app);
    if (!f) return;
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    std::tm tmBuf;
    localtime_s(&tmBuf, &t);
    char timeBuf[40];
    sprintf_s(timeBuf, "%04d-%02d-%02d %02d:%02d:%02d.%03lld", tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday, tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec, (long long)ms);
    f << "[" << timeBuf << "] " << msg << "\n";
  }
  catch (...) { /* logging must never crash the plugin */ }
}


bool VariantFileValid(const std::filesystem::path& path);   // defined with the other cache helpers below (used by OnWebContentLoaded)
void CountFactoryDefaultFiles(double sr, int target, int& ready, int& total);   // defined behind FactoryDefaultEntries()

std::filesystem::path GetSettingsPath()
{
  std::filesystem::path base;
  const char* appData = std::getenv("APPDATA");
  if (appData && *appData) base = std::filesystem::path(appData);
  else
  {
    std::error_code ec;
    base = std::filesystem::temp_directory_path(ec);
    if (ec) base = std::filesystem::path(".");
  }
  std::filesystem::path dir = base / "DrumGroover";
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  return dir / "settings.json";
}

// Mixer presets: one JSON file per preset in %APPDATA%\DrumGroover\MixerPresets\<engine>\ ({"name": ..., "mixer": <mixer state>}).
std::string MixerPresetEngineName(int engineMode) { return engineMode == static_cast<int>(EngineMode::LoFi) ? "lofi" : "808"; }   // the 909 mode shares the 808 mixer presets
const char* EngineModeName(int engineMode) { return engineMode == static_cast<int>(EngineMode::LoFi) ? "lofi" : engineMode == static_cast<int>(EngineMode::Kit909) ? "909" : "internal"; }
// "tr909" is the legacy id of the 909 mode in saved states
int EngineModeFromName(const std::string& name) { return name == "lofi" ? static_cast<int>(EngineMode::LoFi) : name == "909" || name == "tr909" ? static_cast<int>(EngineMode::Kit909) : static_cast<int>(EngineMode::Internal); }

std::filesystem::path GetMixerPresetDir(const std::string& engine)
{
  const std::filesystem::path dir = GetSettingsPath().parent_path() / "MixerPresets" / engine;
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  return dir;
}

// A preset name as typed by the user -> the name that is stored (letters, digits, space and - _ ( ) . only, trimmed, at most 60 characters).
std::string SanitizeMixerPresetName(const std::string& in)
{
  std::string out;
  for (unsigned char c : in)
    if (std::isalnum(c) || c == ' ' || c == '-' || c == '_' || c == '(' || c == ')' || c == '.') out += static_cast<char>(c);
  while (!out.empty() && out.front() == ' ') out.erase(out.begin());
  while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
  if (out.size() > 60) out.resize(60);
  return out;
}

std::filesystem::path MixerPresetFile(const std::string& engine, const std::string& name)
{
  return GetMixerPresetDir(engine) / (name + ".json");
}

int ReadCacheLimitGiB()
{
  std::ifstream f(GetSettingsPath());
  if (!f) return kDefaultCacheLimitGiB;
  const nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
  if (!j.is_object() || !j.contains("cacheLimitGiB") || !j["cacheLimitGiB"].is_number_integer())
    return kDefaultCacheLimitGiB;
  return std::clamp(j["cacheLimitGiB"].get<int>(), kMinCacheLimitGiB, kMaxCacheLimitGiB);
}

void WriteSettingsField(const char* name, nlohmann::json value)
{
  nlohmann::json j = nlohmann::json::object();
  {
    std::ifstream f(GetSettingsPath());
    if (f)
    {
      nlohmann::json existing = nlohmann::json::parse(f, nullptr, false);
      if (existing.is_object()) j = std::move(existing);
    }
  }
  j[name] = std::move(value);
  std::ofstream out(GetSettingsPath(), std::ios::trunc);
  out << j.dump(2);
}

void WriteCacheLimitGiB(int gib)
{
  WriteSettingsField("cacheLimitGiB", std::clamp(gib, kMinCacheLimitGiB, kMaxCacheLimitGiB));
}

// When set, releasing a Ride/HiHat/Cymbal knob bakes a completely new set for
// the resulting setting even if one already exists (default: off).
bool ReadRebakeOnChange()
{
  std::ifstream f(GetSettingsPath());
  if (!f) return false;
  const nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
  return j.is_object() && j.contains("rebakeOnValueChange") && j["rebakeOnValueChange"].is_boolean()
    && j["rebakeOnValueChange"].get<bool>();
}

void WriteRebakeOnChange(bool on) { WriteSettingsField("rebakeOnValueChange", on); }

// Per-instrument cache switches (Cache panel): an instrument with its cache off neither plays nor bakes cached sounds, every hit is synthesised live.
// Ride and Cymbal share one engine and one pool, so they share one switch.
std::atomic<bool> gCacheOffHiHat{false}, gCacheOffRide{false};
// Options > "Render cached samples": on = an offline render (song export) plays the cached samples like the DAW does; off = the
// offline render synthesises Hi-Hat, Ride and Cymbal live from the physics model. The UI pushes the stored value at startup.
std::atomic<bool> gRenderCachedSamples{false};
bool ReadBoolSetting(const char* name)
{
  std::ifstream f(GetSettingsPath());
  if (!f) return false;
  const nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
  return j.is_object() && j.contains(name) && j[name].is_boolean() && j[name].get<bool>();
}

uintmax_t CacheMaxBytes() { return (uintmax_t)ReadCacheLimitGiB() * 1024ULL * 1024ULL * 1024ULL; }

std::filesystem::path VariantFilePath(const std::string& baseName, int k)
{
  return GetCacheDir() / (baseName + "_v" + std::to_string(k) + ".f32");
}

// The library files of a build without shipped reference hits, one per voice and sample rate.
std::filesystem::path Knob909ReferencePath(dgg::Voice909 voice, int sampleRateHz)
{
  return GetCacheDir() / ("909_" + std::string(dgg::VoiceName909(voice)) + "_ref_sr" + std::to_string(sampleRateHz) + ".bin");
}

// default.index: one base name per line -- the factory-default sets.
std::unordered_set<std::string> ReadDefaultIndex()
{
  std::unordered_set<std::string> names;
  std::ifstream f(GetCacheDir() / "default.index");
  std::string line;
  while (std::getline(f, line))
  {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    if (!line.empty()) names.insert(line);
  }
  return names;
}

// Rewrites default.index only when its content actually changes.
void WriteDefaultIndex(const std::set<std::string>& names)
{
  const auto existing = ReadDefaultIndex();
  if (existing.size() == names.size() && std::all_of(names.begin(), names.end(), [&](const std::string& n) { return existing.count(n) > 0; }))
    return;
  const auto path = GetCacheDir() / "default.index";
  const auto tmp = path.string() + ".tmp";
  {
    std::ofstream f(tmp, std::ios::trunc);
    for (const auto& n : names) f << n << "\n";
    if (!f) return;
  }
  std::error_code ec;
  std::filesystem::rename(tmp, path, ec);
  if (ec) std::filesystem::remove(tmp, ec);
}

// Variant file format: raw float32 samples, no header (sample count = file size / 4).
// Written to a ".tmp" sibling first and renamed onto `path` only after a successful write, so the final name
// never holds a truncated file; the existence of the final file is the validity proof.
bool SaveVariantToDisk(const std::filesystem::path& path, const std::vector<float>& buf)
{
  const auto tmp = path.string() + "." + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())) + ".tmp";   // per thread: a stopped job and a resumed one never share a temporary file
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(buf.data()), (std::streamsize)(buf.size() * sizeof(float)));
    if (!f) { std::error_code ec; std::filesystem::remove(tmp, ec); return false; }
  }  // f closed/flushed here, before the rename.
  std::error_code ec;
  std::filesystem::rename(tmp, path, ec);
  if (ec) { std::filesystem::remove(tmp, ec); return false; }
  return true;
}

bool LoadVariantFromDisk(const std::filesystem::path& path, std::vector<float>& outBuf)
{
  std::error_code ec;
  const auto sizeBytes = std::filesystem::file_size(path, ec);
  if (ec || sizeBytes == 0 || (sizeBytes % sizeof(float)) != 0) return false;
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  outBuf.resize(sizeBytes / sizeof(float));
  f.read(reinterpret_cast<char*>(outBuf.data()), (std::streamsize)sizeBytes);
  return (bool)f;
}
}
