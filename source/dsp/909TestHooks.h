// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
//
// Environment switches of the 909 engine for test programs. A test program defines DGG_TEST_HOOKS before the first include; without it (the plugin)
// every lookup is the constant nullptr, so the switched paths are compiled out and no environment variable can change the sound.
#pragma once
#include <cstdlib>

namespace dgg {
#ifdef DGG_TEST_HOOKS
inline const char* TestHookEnv(const char* name) { return std::getenv(name); }
#else
constexpr const char* TestHookEnv(const char*) { return nullptr; }
#endif
}  // namespace dgg
