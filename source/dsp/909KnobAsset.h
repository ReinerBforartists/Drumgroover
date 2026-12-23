// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
//
// The reference hits of knob editing as they ship with the plugin: one packed file per voice (resources/ref909, 48 kHz), compiled into the Windows DLL as
// RCDATA and copied into the macOS bundle. Layout: header, then one zlib stream of
//   float scale per audio row of `samples` values; the audio rows and the packed 16 bit differences as int16, then the envelope gains (the 32 bit words of
//   the floats), both as zigzag coded second differences (the int16 rows each from 0, the gains as one row) in byte planes, lowest byte first; the warp
//   table (double).
#pragma once
#include "909KnobReference.h"
#include "zlib.h"
#ifndef _WIN32
#include <dlfcn.h>
#include <fstream>
#include <iterator>
#endif

namespace dgg {

constexpr int kKnobAssetRateHz909 = 48000;

struct KnobAssetHeader909 { char magic[8]; uint32_t voice, sampleRateHz, samples, hits; uint64_t rawBytes; };

// Fills data, packed and warp of `bank` (made for kKnobAssetRateHz909) from a packed file; false if it does not fit the bank.
inline bool DecodeKnobAsset909(const void* blob, size_t size, KnobBank909& bank)
{
  KnobAssetHeader909 h{};
  if (!blob || size < sizeof h) return false;
  std::memcpy(&h, blob, sizeof h);
  const size_t samples = bank.samples, gains = bank.GainSize(), perAnchor = bank.DataSize() / kAnchorCount909;
  const size_t audio = (perAnchor - gains) * kAnchorCount909, rows = audio / samples, ints = audio + bank.PackedSize(), nGain = gains * kAnchorCount909;
  const size_t need = rows * sizeof(float) + ints * 2 + nGain * sizeof(float) + bank.WarpSize() * sizeof(double);
  if (std::memcmp(h.magic, "909KRA02", 8) != 0 || h.voice != static_cast<uint32_t>(bank.voice) || h.sampleRateHz != static_cast<uint32_t>(bank.sampleRateHz)
      || h.samples != samples || h.hits != static_cast<uint32_t>(bank.Hits()) || h.rawBytes != need) return false;

  std::vector<uint8_t> raw(need);
  uLongf got = static_cast<uLongf>(need);
  if (uncompress(raw.data(), &got, static_cast<const Bytef*>(blob) + sizeof h, static_cast<uLong>(size - sizeof h)) != Z_OK || got != need) return false;

  const uint8_t* scales = raw.data();
  const uint8_t* lo = scales + rows * sizeof(float);
  const uint8_t* hi = lo + ints;
  const uint8_t* planes = hi + ints;
  const uint8_t* warp = planes + nGain * sizeof(float);

  bank.data.resize(bank.DataSize()); bank.packed.resize(bank.PackedSize()); bank.warp.resize(bank.WarpSize());
  size_t pos = 0;   // position in the int16 stream
  auto row = [&](auto&& put)
  {
    uint16_t q = 0, d = 0;   // value and first difference
    for (size_t n = 0; n < samples; ++n, ++pos)
    {
      const unsigned z = lo[pos] | (hi[pos] << 8);
      d = static_cast<uint16_t>(d + ((z >> 1) ^ (0u - (z & 1u))));
      q = static_cast<uint16_t>(q + d);
      put(n, static_cast<int16_t>(q));
    }
  };
  size_t r = 0;
  for (int a = 0; a < kAnchorCount909; ++a)
    for (size_t first = 0; first < perAnchor - gains; first += samples, ++r)
    {
      float scale; std::memcpy(&scale, scales + r * sizeof(float), sizeof(float));
      float* out = bank.data.data() + static_cast<size_t>(a) * perAnchor + first;
      row([&](size_t n, int16_t v) { out[n] = static_cast<float>(v) * scale; });
    }
  for (size_t first = 0; first < bank.packed.size(); first += samples)
    row([&](size_t n, int16_t v) { bank.packed[first + n] = v; });
  uint32_t u = 0, du = 0;
  for (size_t i = 0; i < nGain; ++i)
  {
    const uint32_t z = planes[i] | (static_cast<uint32_t>(planes[nGain + i]) << 8) | (static_cast<uint32_t>(planes[2 * nGain + i]) << 16) | (static_cast<uint32_t>(planes[3 * nGain + i]) << 24);
    du += (z >> 1) ^ (0u - (z & 1u));
    u += du;
    std::memcpy(&bank.data[(i / gains) * perAnchor + (perAnchor - gains) + i % gains], &u, sizeof u);
  }
  if (!bank.warp.empty()) std::memcpy(bank.warp.data(), warp, bank.warp.size() * sizeof(double));
  return true;
}

// The reference hits of a voice for knob editing as they ship with the plugin (909KnobAsset.h): RCDATA of the DLL on Windows, a file of the bundle on macOS.
inline bool LoadKnobAsset909(KnobBank909& bank)
{
#ifdef _WIN32
  HMODULE module = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&LoadKnobAsset909), &module)) return false;
  const std::string name = std::string("DGG_REF909_") + VoiceName909(bank.voice);
  HRSRC res = FindResourceA(module, name.c_str(), MAKEINTRESOURCEA(10));   // 10: RT_RCDATA
  if (!res) return false;
  HGLOBAL mem = LoadResource(module, res);
  return mem && DecodeKnobAsset909(LockResource(mem), SizeofResource(module, res), bank);
#else
  Dl_info info{};
  if (!dladdr(reinterpret_cast<const void*>(&LoadKnobAsset909), &info) || !info.dli_fname) return false;
  const auto file = std::filesystem::path(info.dli_fname).parent_path().parent_path() / "Resources" / "ref909" / (std::string(VoiceName909(bank.voice)) + ".kra");
  std::ifstream in(file, std::ios::binary);
  if (!in) return false;
  const std::vector<char> blob((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return DecodeKnobAsset909(blob.data(), blob.size(), bank);
#endif
}

}  // namespace dgg
