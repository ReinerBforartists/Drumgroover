// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
//
// MIDI export, native drag, project save / load and the cached project state.
// Part of DrumGroover.cpp: included there once, at this place in the translation unit; not compiled on its own.

// The exported files carry the kit tracks and the custom tracks that have a note.
void DrumGroover::UpdateExportTracks()
{
  std::vector<dgg::Track> tracks = mTracks;
  std::lock_guard<std::mutex> lock(mCustomMutex);
  for (int k = 0; k < dgg::kNumCustomInstruments; k++)
  {
    const int note = mCustomNote[k].load(std::memory_order_relaxed);
    if (note >= 0 && !mCustomTrackId[k].empty()) tracks.push_back({mCustomTrackId[k], mCustomTrackId[k], note, dgg::CustomInstrument(k).name});
  }
  mMidiExport.SetTracks(std::move(tracks));
}

void DrumGroover::HandleExportSong(const nlohmann::json& payload)
{
  UpdateExportTracks();
  dgg::FullPattern fullPattern = FullPatternFromJson(payload.at("fullPattern"));
  dgg::ExportParams params     = ExportParamsFromJson(payload.at("params"), GetTempo());
  dgg::Grid grid                = GridFromJson(payload.at("grid"));

#ifdef OS_WIN
  const std::string suggested = "dgg-song-" + TimestampSlug() + ".mid";
  const std::string path = Win32SaveFileDialog(static_cast<HWND>(WebViewEditorDelegate::mView),
    L"MIDI File (*.mid)\0*.mid\0\0", L"mid", suggested);
#elif defined(OS_MAC)
  const std::string suggested = "dgg-song-" + TimestampSlug() + ".mid";
  const std::string path = MacSaveFileDialog(WebViewEditorDelegate::mView, "mid", "MIDI File", suggested);
#else
  const std::string path;
#endif

  if (path.empty()) return;

  bool ok = mMidiExport.exportSong(fullPattern, params, grid, path);
  if (ok) SendBridgeMessage("exportComplete", { {"filename", path} });
  else    SendBridgeMessage("exportFailed", { {"error", "MIDI export failed"} });
}

void DrumGroover::HandleExportBlock(const nlohmann::json& payload)
{
  UpdateExportTracks();
  dgg::Block block          = BlockFromJson(payload.at("block"));
  dgg::ExportParams params  = ExportParamsFromJson(payload.at("params"), GetTempo());
  dgg::Grid grid            = GridFromJson(payload.at("grid"));

#ifdef OS_WIN
  const std::string stamp = payload.value("stamp", "");
  const std::string suggested = "dgg-block-" + Slugify(block.name) + "-" + (stamp.empty() ? TimestampSlug() : stamp) + ".mid";
  const std::string path = Win32SaveFileDialog(static_cast<HWND>(WebViewEditorDelegate::mView),
    L"MIDI File (*.mid)\0*.mid\0\0", L"mid", suggested);
#elif defined(OS_MAC)
  const std::string stamp = payload.value("stamp", "");
  const std::string suggested = "dgg-block-" + Slugify(block.name) + "-" + (stamp.empty() ? TimestampSlug() : stamp) + ".mid";
  const std::string path = MacSaveFileDialog(WebViewEditorDelegate::mView, "mid", "MIDI File", suggested);
#else
  const std::string path;
#endif

  if (path.empty()) return;

  bool ok = mMidiExport.exportBlock(block, params, grid, path);
  if (ok) SendBridgeMessage("exportComplete", { {"filename", path} });
  else    SendBridgeMessage("exportFailed", { {"error", "MIDI export failed"} });
}

// One save dialog for the whole batch: the chosen folder and file name stem apply to
// every block, written as <stem>-<block name>.mid.
void DrumGroover::HandleExportBlocks(const nlohmann::json& payload)
{
  UpdateExportTracks();
  dgg::ExportParams params = ExportParamsFromJson(payload.at("params"), GetTempo());
  dgg::Grid grid           = GridFromJson(payload.at("grid"));
  const auto& blocksJson   = payload.at("blocks");
  if (!blocksJson.is_array() || blocksJson.empty()) return;

  const std::string suggested = "dgg-blocks-" + TimestampSlug() + ".mid";
#ifdef OS_WIN
  const std::string chosen = Win32SaveFileDialog(static_cast<HWND>(WebViewEditorDelegate::mView),
    L"MIDI File (*.mid)\0*.mid\0\0", L"mid", suggested, L"Export ALL blocks - one .mid file per block (the name is only the prefix)");
#elif defined(OS_MAC)
  const std::string chosen = MacSaveFileDialog(WebViewEditorDelegate::mView, "mid", "MIDI File", suggested);
#else
  const std::string chosen;
#endif
  if (chosen.empty()) return;

  // Split the UTF-8 path as text (dir incl. trailing separator, name stem without ".mid").
  const size_t sep = chosen.find_last_of("\\/");
  const std::string dir = (sep == std::string::npos) ? std::string() : chosen.substr(0, sep + 1);
  std::string stem = (sep == std::string::npos) ? chosen : chosen.substr(sep + 1);
  if (stem.size() > 4)
  {
    std::string ext = stem.substr(stem.size() - 4);
    for (char& c : ext) c = (char)std::tolower((unsigned char)c);
    if (ext == ".mid") stem.resize(stem.size() - 4);
  }

  std::set<std::string> used;
  int failed = 0;
  for (const auto& bj : blocksJson)
  {
    dgg::Block block = BlockFromJson(bj);
    std::string name = Slugify(block.name);
    std::string unique = name;
    for (int n = 2; !used.insert(unique).second; ++n) unique = name + "-" + std::to_string(n);
    const std::string path = dir + stem + "-" + unique + ".mid";

    if (!mMidiExport.exportBlock(block, params, grid, path)) ++failed;
  }

  if (failed == 0) SendBridgeMessage("exportComplete", { {"filename", std::to_string(blocksJson.size()) + " block files in " + dir} });
  else             SendBridgeMessage("exportFailed", { {"error", "MIDI export failed for " + std::to_string(failed) + " block(s)"} });
}

#ifdef OS_WIN
bool DrumGroover::RunNativeFileExportDrag(const std::string& path, const char* logPrefix)
{
  using namespace DragAndDropHelpers;
  OleInitialize(nullptr);

  FORMATETC format = { CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
  DataObject* dataObj = new DataObject(&format, path.c_str());
  DropSource* dropSource = new DropSource();

  DGG_Log(std::string(logPrefix) + ": calling DoDragDrop...");
  DWORD dropEffect = 0;
  HRESULT hr = DoDragDrop(dataObj, dropSource, DROPEFFECT_COPY, &dropEffect);
  DGG_Log(std::string(logPrefix) + ": DoDragDrop returned hr=0x" + [&]{ char b[16]; sprintf_s(b, "%08lX", (unsigned long)hr); return std::string(b); }()
    + " (" + (hr == DRAGDROP_S_DROP ? "DRAGDROP_S_DROP" : hr == DRAGDROP_S_CANCEL ? "DRAGDROP_S_CANCEL" : "other") + ") dropEffect=" + std::to_string(dropEffect));

  dataObj->Release();
  dropSource->Release();
  OleUninitialize();
  ReleaseCapture();

  return hr == DRAGDROP_S_DROP;
}
#endif

void DrumGroover::HandleStartNativeDragExportBlock(const nlohmann::json& payload)
{
  UpdateExportTracks();
  dgg::Block block          = BlockFromJson(payload.at("block"));
  dgg::ExportParams params  = ExportParamsFromJson(payload.at("params"), GetTempo());
  dgg::Grid grid            = GridFromJson(payload.at("grid"));
  DGG_Log("HandleStartNativeDragExportBlock: block.id='" + block.id + "'");

#ifdef OS_WIN
  std::error_code ec;
  std::filesystem::path exportsDir = std::filesystem::temp_directory_path(ec) / "DrumGrooverExports";
  if (!ec) std::filesystem::create_directories(exportsDir, ec);
  const std::string path = (exportsDir / ("dgg-drag-" + block.id + ".mid")).string();

  bool ok = mMidiExport.exportBlockSingleTrack(block, params, grid, path);
  DGG_Log("HandleStartNativeDragExportBlock: exportBlockSingleTrack('" + path + "') -> " + (ok ? "OK" : "FAILED"));
  if (!ok)
  {
    SendBridgeMessage("dragExportFailed", { {"blockId", block.id}, {"error", "MIDI export failed"} });
    return;
  }

  if (RunNativeFileExportDrag(path, "HandleStartNativeDragExportBlock"))
  {
    SendBridgeMessage("dragExportReady", { {"blockId", block.id}, {"filename", "dgg-drag-" + block.id + ".mid"} });
  }
  else
  {
    std::error_code ec2;
    std::filesystem::remove(path, ec2);
    DGG_Log("HandleStartNativeDragExportBlock: drop not accepted, removed '" + path + "' -> " + (ec2 ? ("ERROR: " + ec2.message()) : "OK"));
    SendBridgeMessage("dragExportFailed", { {"blockId", block.id}, {"error", "drag cancelled or rejected"} });
  }
#else
  DGG_Log("HandleStartNativeDragExportBlock: not OS_WIN, unsupported");
#endif
}

void DrumGroover::HandleStartNativeDragExportSelection(const nlohmann::json& payload)
{
  UpdateExportTracks();
  dgg::FullPattern fullPattern = FullPatternFromJson(payload.at("fullPattern"));
  dgg::ExportParams params     = ExportParamsFromJson(payload.at("params"), GetTempo());
  dgg::Grid grid                = GridFromJson(payload.at("grid"));
  DGG_Log("HandleStartNativeDragExportSelection: events=" + std::to_string(fullPattern.events.size()) + " totalBeats=" + std::to_string(fullPattern.totalBeats));

#ifdef OS_WIN
  std::error_code ec;
  std::filesystem::path exportsDir = std::filesystem::temp_directory_path(ec) / "DrumGrooverExports";
  if (!ec) std::filesystem::create_directories(exportsDir, ec);
  const std::string path = (exportsDir / "dgg-drag-selection.mid").string();

  bool ok = mMidiExport.exportFullPatternSingleTrack(fullPattern, params, grid, "Selection", path);
  DGG_Log("HandleStartNativeDragExportSelection: exportFullPatternSingleTrack('" + path + "') -> " + (ok ? "OK" : "FAILED"));
  if (!ok)
  {
    SendBridgeMessage("dragExportFailed", { {"error", "MIDI export failed"} });
    return;
  }

  if (RunNativeFileExportDrag(path, "HandleStartNativeDragExportSelection"))
  {
    SendBridgeMessage("dragExportReady", { {"filename", "dgg-drag-selection.mid"} });
  }
  else
  {
    std::error_code ec2;
    std::filesystem::remove(path, ec2);
    DGG_Log("HandleStartNativeDragExportSelection: drop not accepted, removed '" + path + "' -> " + (ec2 ? ("ERROR: " + ec2.message()) : "OK"));
    SendBridgeMessage("dragExportFailed", { {"error", "drag cancelled or rejected"} });
  }
#else
  DGG_Log("HandleStartNativeDragExportSelection: not OS_WIN, unsupported");
#endif
}

void DrumGroover::HandleSaveProject(const nlohmann::json& payload)
{
  std::string json = payload.value("json", "");
  std::string suggestedFilename = payload.value("suggestedFilename", "project.json");

#ifdef OS_WIN
  const std::string path = Win32SaveFileDialog(static_cast<HWND>(WebViewEditorDelegate::mView),
    L"DGG Project (*.json)\0*.json\0\0", L"json", suggestedFilename);
#elif defined(OS_MAC)
  const std::string path = MacSaveFileDialog(WebViewEditorDelegate::mView, "json", "DGG Project", suggestedFilename);
#else
  const std::string path;
#endif

  if (path.empty())
  {
    SendBridgeMessage("projectIoDone", {});
    return;
  }

  mPendingIoPath = path;
  mPendingIoJson = std::move(json);
  mPendingIoIsSave = true;
  SendBridgeMessage("projectIoBusy", { {"text", "Saving project..."} });
}

void DrumGroover::HandleExportHowTo(const nlohmann::json& payload)
{
  const std::string html = payload.value("html", "");
  const std::string suggestedFilename = payload.value("suggestedFilename", "DrumGroover-HowTo.html");
  if (html.empty()) return;

#ifdef OS_WIN
  const std::string path = Win32SaveFileDialog(static_cast<HWND>(WebViewEditorDelegate::mView),
    L"HTML Document (*.html)\0*.html\0\0", L"html", suggestedFilename);
#elif defined(OS_MAC)
  const std::string path = MacSaveFileDialog(WebViewEditorDelegate::mView, "html", "HTML Document", suggestedFilename);
#else
  const std::string path;
#endif

  if (path.empty()) return;

  std::ofstream out(path, std::ios::binary);
  if (!out) return;
  out << html;
}

void DrumGroover::HandleRequestLoadProject()
{
#ifdef OS_WIN
  const std::string path = Win32OpenFileDialog(static_cast<HWND>(WebViewEditorDelegate::mView),
    L"DGG Project (*.json)\0*.json\0\0", L"json");
#elif defined(OS_MAC)
  const std::string path = MacOpenFileDialog(WebViewEditorDelegate::mView, "json", "DGG Project");
#else
  const std::string path;
#endif

  if (path.empty())
  {
    DGG_Log("HandleRequestLoadProject: dialog cancelled or failed");
    SendBridgeMessage("projectIoDone", {});
    return;
  }

  mPendingIoPath = path;
  mPendingIoJson.clear();
  mPendingIoIsSave = false;
  SendBridgeMessage("projectIoBusy", { {"text", "Loading project..."} });
}

// Second half of project save/load: the page has drawn its busy note and asks for the actual file work.
void DrumGroover::HandleProjectIoGo()
{
  const std::string path = std::move(mPendingIoPath);
  mPendingIoPath.clear();
  if (path.empty()) return;

  if (mPendingIoIsSave)
  {
    std::string json = std::move(mPendingIoJson);
    mPendingIoJson.clear();
    std::ofstream out(path, std::ios::binary);
    if (!out)
    {
      SendBridgeMessage("projectIoDone", {});
      return;
    }
    out << json;
    out.close();
    SendBridgeMessage("projectSaved", {});
    return;
  }

  std::ifstream in(path, std::ios::binary);
  if (!in)
  {
    DGG_Log("HandleRequestLoadProject: could not open file: " + path);
    SendBridgeMessage("projectIoDone", {});
    return;
  }

  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  DGG_Log("HandleRequestLoadProject: read " + std::to_string(text.size()) + " bytes from " + path);

  SendBridgeMessage("projectLoaded", { {"text", text} });
  DGG_Log("HandleRequestLoadProject: SendBridgeMessage('projectLoaded') call returned");
}

void DrumGroover::HandleCacheState(const nlohmann::json& payload)
{
  std::string json = payload.value("json", "");
  const size_t size = json.size();
  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(mStateMutex);
    changed = json != mCachedProjectJson;
    mCachedProjectJson = std::move(json);
  }
  if (changed && mProjectJsonSeen) MarkProjectDirty();
  mProjectJsonSeen = true;
  DGG_Log("HandleCacheState: cached " + std::to_string(size) + " bytes");
}
