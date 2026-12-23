// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
//
// Native Win32 file dialogs.
// Part of DrumGroover.cpp: included there once, at this place in the translation unit; not compiled on its own.

#ifdef OS_WIN
namespace {
// Win32 file dialog helpers.
std::wstring Utf8ToWide(const std::string& s)
{
  if (s.empty()) return std::wstring();
  int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
  std::wstring result(len, 0);
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &result[0], len);
  return result;
}

std::string WideToUtf8(const std::wstring& s)
{
  if (s.empty()) return std::string();
  int len = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
  std::string result(len, 0);
  WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &result[0], len, nullptr, nullptr);
  return result;
}

std::string Win32SaveFileDialog(HWND owner, const wchar_t* filter, const wchar_t* defExt, const std::string& suggestedFilename, const wchar_t* title = nullptr)
{
  wchar_t fileBuf[MAX_PATH] = {};
  std::wstring suggestedWide = Utf8ToWide(suggestedFilename);
  wcsncpy_s(fileBuf, suggestedWide.c_str(), _TRUNCATE);

  OPENFILENAMEW ofn = { sizeof(OPENFILENAMEW) };
  ofn.hwndOwner = owner;
  ofn.lpstrFilter = filter;
  ofn.lpstrFile = fileBuf;
  ofn.nMaxFile = MAX_PATH;
  ofn.lpstrDefExt = defExt;
  ofn.lpstrTitle = title;
  ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

  if (GetSaveFileNameW(&ofn))
    return WideToUtf8(fileBuf);
  return "";
}

std::string Win32OpenFileDialog(HWND owner, const wchar_t* filter, const wchar_t* defExt)
{
  wchar_t fileBuf[MAX_PATH] = {};

  OPENFILENAMEW ofn = { sizeof(OPENFILENAMEW) };
  ofn.hwndOwner = owner;
  ofn.lpstrFilter = filter;
  ofn.lpstrFile = fileBuf;
  ofn.nMaxFile = MAX_PATH;
  ofn.lpstrDefExt = defExt;
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

  if (GetOpenFileNameW(&ofn))
    return WideToUtf8(fileBuf);
  return "";
}
}
#endif
