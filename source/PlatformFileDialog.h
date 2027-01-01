// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
#pragma once
#include <functional>
#include <string>
#include "IPlugPlatform.h"   // defines OS_MAC

// Native macOS Save/Open panels (NSSavePanel/NSOpenPanel).
// nsView: WebViewEditorDelegate::mView (void*) — currently unused, kept for parity with Win32.
// extension: file extension without leading dot (e.g., "mid").
// typeDescription: panel prompt text (e.g., "MIDI File").
// suggestedFilename: pre-filled name for save dialog.
// Returns the chosen path (UTF-8), or empty string if cancelled.
#ifdef OS_MAC
std::string MacSaveFileDialog(void* nsView, const char* extension, const char* typeDescription, const std::string& suggestedFilename);
std::string MacOpenFileDialog(void* nsView, const char* extension, const char* typeDescription);
// Starts an AppKit dragging session with the file while the left mouse button is held over nsView's window.
// Returns false if no session was started. Otherwise it returns at once and onEnd runs on the main thread
// when the drag is over; accepted tells whether a target took the file.
bool MacStartFileDrag(void* nsView, const std::string& path, std::function<void(bool accepted)> onEnd);
#endif