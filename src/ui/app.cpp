#include "app.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <span>
#include <unordered_map>

#include "ImWindow/ImwWindowManager.h"
#include "ImWindowDX11/ImwWindowManagerDX11.h"
#include "dnt/dnt_util.hpp"
#include "pak/pak_repacker.hpp"
#include "pak/shader_pack.hpp"
#include "ui/file_dialog.hpp"
#include "ui/log_view.hpp"
#include "ui/platform_win32.hpp"
#include "ui/precise_sleep.hpp"
#include "ui/theme.hpp"
#include "ui/tracy_profiler.hpp"
#include "viewers/act.hpp"
#include "viewers/ani.hpp"
#include "viewers/effect.hpp"
#include "viewers/msh.hpp"
#include "viewers/skn.hpp"

namespace app {

namespace {

// Opt-in performance log (env DNTOOL_PERF_LOG=<file>): appends one line per ACT action
// selection, scene reload and slow rendered frame. No file is opened unless the env var is set.
void perfLine(const std::string& line) {
    static const char* path = std::getenv("DNTOOL_PERF_LOG");
    if (path == nullptr || *path == '\0') return;
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    std::ofstream f(path, std::ios::app);
    if (f) f << line << "\n";
}

std::string lowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::string trimCopy(std::string_view s) {
    std::size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return std::string(s.substr(a, b - a));
}

std::string extensionLower(std::string_view path) {
    const std::size_t slash = path.rfind('\\');
    const std::size_t dot = path.rfind('.');
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) return {};
    return lowerAscii(path.substr(dot + 1));
}

std::string baseNameOf(std::string_view path) {
    const std::size_t slash = path.rfind('\\');
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

double prefWidthOf(const dnt::Column& c) {
    double w = std::max(70.0, 44.0 + static_cast<double>(c.name.size()) * 7.5);
    if (c.isString()) w = std::max(w, 120.0);
    const std::string low = lowerAscii(c.name);
    if (!c.isString() && (low.size() >= 2 && (low.compare(low.size() - 2, 2, "id") == 0 ||
                                              (low.size() >= 5 && low.compare(low.size() - 5, 5, "index") == 0)))) {
        w = std::max(w, 104.0);
    }
    if (low.find("explanation") != std::string::npos || low.find("description") != std::string::npos ||
        low.find("desc") != std::string::npos) {
        w = std::max(w, 260.0);
    } else if (low.find("title") != std::string::npos || low.find("name") != std::string::npos ||
               low.find("text") != std::string::npos) {
        w = std::max(w, 170.0);
    }
    return std::min(w, 280.0);
}

bool isTextLikeExtension(const std::string& ext) {
    static const char* kExts[] = {"xml", "lua", "txt", "ini", "dmv", "log", "csv", "json", "html", "htm",
                                  "yaml", "yml", "cfg", "conf", "def", "bat", "cmd", "h", "cpp", "md"};
    for (const char* e : kExts) {
        if (ext == e) return true;
    }
    return false;
}

std::wstring toWide(const std::string& s) { return dntui::utf8_to_wide(s.c_str()); }

// Cap for the hex+ASCII preview (default-file viewer and the rendered-viewer "Binary" mode).
constexpr std::size_t kHexPreviewBytes = 64u * 1024u;

// Text shown for the generic byte viewer and the Viewer panel's Binary toggle. Always states the
// true file size; only the first `cap` bytes are dumped and truncation is spelled out.
std::string buildHexPreview(const std::string& label, const std::uint8_t* data, std::size_t size,
                            std::size_t cap = kHexPreviewBytes) {
    const std::size_t n = std::min(size, cap);
    std::string text;
    text.reserve(192 + (n / 16 + 1) * 80);
    char line[160];
    if (size > n) {
        std::snprintf(line, sizeof(line),
                      "File: %s\nSize: %zu bytes\n\nHex preview (first %zu bytes; truncated, %zu bytes not shown):\n", label.c_str(),
                      size, n, size - n);
    } else {
        std::snprintf(line, sizeof(line), "File: %s\nSize: %zu bytes\n\nHex preview (all %zu bytes):\n", label.c_str(), size, n);
    }
    text += line;
    for (std::size_t off = 0; off < n; off += 16) {
        std::snprintf(line, sizeof(line), "%08zX  ", off);
        text += line;
        for (std::size_t i = 0; i < 16; ++i) {
            if (off + i < n) {
                std::snprintf(line, sizeof(line), "%02X ", static_cast<unsigned>(data[off + i]));
                text += line;
            } else {
                text += "   ";
            }
            if (i == 7) text += ' ';
        }
        text += ' ';
        for (std::size_t i = 0; i < 16 && off + i < n; ++i) {
            const unsigned char c = data[off + i];
            text += (c >= 32 && c < 127) ? static_cast<char>(c) : '.';
        }
        text += '\n';
    }
    if (size > n) {
        std::snprintf(line, sizeof(line), "... (%zu more bytes not shown)\n", size - n);
        text += line;
    }
    return text;
}

} // namespace

// ===========================================================================
// Panels (ImWindow wrappers)
// ===========================================================================

class FilesPanel : public ImWindow::ImwWindow {
public:
    explicit FilesPanel(DntApp* app) : m_app(app) {
        SetTitle("Files");
        SetClosable(false);
    }
    void OnGui() override { m_app->drawFilesPanel(); }

private:
    DntApp* m_app;
};

class ViewerPanel : public ImWindow::ImwWindow {
public:
    explicit ViewerPanel(DntApp* app) : m_app(app) {
        SetTitle("Viewer");
        SetClosable(false);
    }
    void OnGui() override { m_app->drawViewerPanel(); }

private:
    DntApp* m_app;
};

class LogPanel : public ImWindow::ImwWindow {
public:
    explicit LogPanel(DntApp* app) : m_app(app) {
        SetTitle("Logs");
        SetClosable(false);
    }
    void OnGui() override { m_app->drawLogPanel(); }

private:
    DntApp* m_app;
};

class AppMenu : public ImWindow::ImwMenu {
public:
    explicit AppMenu(DntApp* app) : ImwMenu(0, false), m_app(app) {}
    void OnMenu() override {
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("Open PAK(s)...", "Ctrl+O")) m_app->openPaksDialog();
            if (ImGui::MenuItem("Open folder of PAKs...")) m_app->openFolderDialog();
            ImGui::Separator();
            if (ImGui::MenuItem("Pack folder...")) m_app->requestPackDialog();
            ImGui::MenuItem("Repack / Strip encryption...", nullptr, false, pak::kRepackEnabled);
            if (!pak::kRepackEnabled && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s", pak::kRepackDisabledMessage);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Close all PAKs")) m_app->closeAll();
            if (ImGui::MenuItem("Exit")) m_app->requestExit();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View")) {
            ImGui::MenuItem("Files", nullptr, true, false);
            ImGui::MenuItem("Viewer", nullptr, true, false);
            ImGui::MenuItem("Logs", nullptr, true, false);
            ImGui::Separator();
            if (ImGui::MenuItem("Reset default layout")) m_app->requestResetLayout();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Re-dock Files / Viewer / Logs in the default split layout");
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Help")) {
            if (ImGui::MenuItem("About DNTool")) {
                dntui::app_log().info("DNTool C++ port - PAK/EwAF256/DNT viewer, DDS, ImGui + DX11 (ImWindow)");
            }
            ImGui::EndMenu();
        }
    }

private:
    DntApp* m_app;
};

class AppToolBar : public ImWindow::ImwToolBar {
public:
    explicit AppToolBar(DntApp* app) : ImwToolBar(0, false), m_app(app) {}
    void OnToolBar() override {
        if (ImGui::Button("Open PAKs")) m_app->openPaksDialog();
        ImGui::SameLine();
        if (ImGui::Button("Open Folder")) m_app->openFolderDialog();
        ImGui::SameLine();
        if (ImGui::Button("Pack...")) m_app->requestPackDialog();
        ImGui::SameLine();
        ImGui::BeginDisabled(!pak::kRepackEnabled);
        if (ImGui::Button("Repack...")) m_app->requestRepackDialog();
        if (!pak::kRepackEnabled && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", pak::kRepackDisabledMessage);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Close All")) m_app->closeAll();
    }

private:
    DntApp* m_app;
};

class AppStatusBar : public ImWindow::ImwStatusBar {
public:
    explicit AppStatusBar(DntApp* app) : ImwStatusBar(0, false), m_app(app) {}
    void OnStatusBar() override {
        const std::string s = m_app->statusText();
        ImGui::TextUnformatted(s.c_str());
    }

private:
    DntApp* m_app;
};

// ===========================================================================
// DntApp
// ===========================================================================

DntApp::DntApp() {
    m_grid.auto_fit_all_enabled = false;
    m_grid.set_callbacks(dntui::GridCallbacks{
        [this](int vr) -> std::uint32_t {
            if (!m_table) return 0;
            return static_cast<std::uint32_t>(m_table->rowId(static_cast<std::size_t>(m_grid.data_row(vr))));
        },
        [this](int vr, int dc) -> std::string {
            if (!m_view) return {};
            return m_view->displayText(static_cast<std::size_t>(m_grid.data_row(vr)), static_cast<std::size_t>(dc));
        },
        [this](int, int) { updateDetails(); },
        [this](int dc) { toggleTextMode(dc); },
        [this]() { toggleIdSort(); },
        nullptr,
        nullptr});
    m_effectSystem.set_asset_provider([this](const std::string& name) { return readAssetBytes(name); });
    m_effectSystem.set_logger([](const std::string& msg) { dntui::app_log().warn("%s", msg.c_str()); });
    m_audio.set_volume(m_audioVolumePct / 100.0f);
    m_audio.init();
    m_audioSched = std::make_unique<dnt::audio::ActAudioScheduler>(m_audio);
}

std::vector<std::uint8_t> DntApp::readAssetBytes(const std::string& rawName) const {
    std::string name = rawName;
    name.erase(std::remove(name.begin(), name.end(), '\0'), name.end());
    while (!name.empty() && (name.back() == ' ' || name.back() == '\t' || name.back() == '\r' || name.back() == '\n')) name.pop_back();
    for (char& c : name) {
        if (c == '/') c = '\\';
    }
    while (!name.empty() && name.front() == '\\') name.erase(name.begin());
    if (name.empty()) return {};
    const EntryRef ref = m_workspace.findAsset(name, m_meshDir);
    if (ref.pak < 0) return {};
    std::vector<std::uint8_t> out;
    if (!m_workspace.read(ref, out)) return {};
    return out;
}

DntApp::~DntApp() {
    cancelPakEncScan();
    stopAniIndexing();
    cancelDntJob();
    m_openGen.fetch_add(1);
    m_relations.waitForWarmUp();
    if (m_jobThread.joinable()) m_jobThread.join();
    if (m_audioSched) m_audioSched->shutdown();
    m_audio.shutdown();
    releaseImageTexture();
    releaseUiTextures();
}

void DntApp::init(ImWindow::ImwWindowManagerDX11* mgr) {
    m_mgr = mgr;
    m_device = mgr ? mgr->GetDX11Device() : nullptr;
    m_context = mgr ? mgr->GetDX11DeviceContext() : nullptr;
    m_relations.setProvider(m_workspace.familyProvider());
    m_meshRenderer.set_shader_pack_provider(
        [this](const std::string& name) -> std::vector<std::uint8_t> { return readAssetBytes(name); });

    // Logs panel Export button (save dialog -> LogView::export_to_file) and optional log file sink.
    dntui::app_log().set_export_callback([](std::string& out_path) {
        out_path = dntui::save_file_dialog(dntui::active_window(), L"Export logs",
                                           {{L"Text log (*.log;*.txt)", L"*.log;*.txt"}, {L"All Files (*.*)", L"*.*"}},
                                           L"log");
        return !out_path.empty();
    });
    const char* envLog = std::getenv("DNTOOL_LOG_FILE");
    if (envLog && *envLog) {
        if (!dntui::app_log().set_file_sink(envLog)) {
            dntui::app_log().warn("Could not open log file sink: %s", envLog);
        }
    } else if (const char* appData = std::getenv("APPDATA"); appData && *appData) {
        const std::string path = std::string(appData) + "\\dntool\\dntools.log";
        if (dntui::app_log().set_file_sink(path)) {
            dntui::app_log().info("Log file sink: %s", path.c_str());
        }
    }
    dntui::app_log().info("DNTool initialized (DX11 / ImGui / ImWindow)");
}

bool DntApp::wantsContinuousFrames() const {
    if (jobRunning() || m_dntJobRunning.load()) return true;
    if (m_kind == ViewerKind::Mesh && m_meshPlaying) return true;
    if (m_kind == ViewerKind::Act && m_meshPlaying) return true;
    if (m_etPropPreview && m_meshPlaying) return true;
    if (m_kind == ViewerKind::EtWorld && m_etWorldAnimateProps && !m_etPropPreview) return true;
    return false;
}

void DntApp::requestExit() {
    if (ImWindow::ImwWindowManager::GetInstance()) ImWindow::ImwWindowManager::GetInstance()->Destroy();
}

void DntApp::openPaksDialog() {
    std::vector<std::string> files = dntui::open_files_dialog(
        dntui::active_window(), L"Open PAK file(s)",
        {{L"Dragon Nest PAK (*.pak)", L"*.pak"}, {L"All Files (*.*)", L"*.*"}});
    if (!files.empty()) loadPaks(files);
}

void DntApp::openFolderDialog() {
    std::string dir = dntui::open_folder_dialog(dntui::active_window(), L"Open folder containing .pak files");
    if (!dir.empty()) loadPaks({dir});
}

void DntApp::closeAll() {
    cancelPakEncScan();
    if (jobRunning()) {
        dntui::app_log().warn("Cannot close PAKs while a pack/repack job is running");
        return;
    }
    m_openGen.fetch_add(1);
    m_relations.waitForWarmUp();
    clearViewer();
    m_relations.clearCache();
    m_relations.setUiStringLookup(nullptr);
    m_uistring = dnt::UiStringLookup();
    m_uistringAttempted = false;
    m_propTable.reset();
    m_propTableAttempted = false;
    m_workspace.clear();
    m_filterBuf[0] = 0;
    m_lastFilter.clear();
    m_filterResults.clear();
    m_filterTruncated = false;
    m_filterTree.reset();
    m_filterRows.clear();
    m_filterCollapsed.clear();
    m_filterRowsDirty = true;
    dntui::app_log().info("Closed all PAKs");
}

void DntApp::loadPaks(const std::vector<std::string>& paths) {
    DNTOOLS_TRACY_ZONE_N("App.loadPaks");
    cancelPakEncScan();
    if (jobRunning()) {
        dntui::app_log().warn("Cannot change loaded PAKs while a pack/repack job is running");
        return;
    }
    m_openGen.fetch_add(1);
    m_relations.waitForWarmUp();
    clearViewer();
    m_relations.clearCache();
    m_relations.setUiStringLookup(nullptr);
    m_uistring = dnt::UiStringLookup();
    m_uistringAttempted = false;
    m_propTable.reset();
    m_propTableAttempted = false;

    const auto t0 = std::chrono::steady_clock::now();
    std::string err;
    int loaded = 0;
    std::error_code ec;
    if (paths.size() == 1 && std::filesystem::is_directory(pak::utf8ToPath(paths[0]), ec)) {
        loaded = m_workspace.openPakFolder(paths[0], &err);
    } else {
        loaded = m_workspace.openPaks(paths, &err);
    }
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    m_filterBuf[0] = 0;
    m_lastFilter.clear();
    m_filterResults.clear();
    m_filterTruncated = false;
    m_filterTree.reset();
    m_filterRows.clear();
    m_filterCollapsed.clear();
    m_filterRowsDirty = true;
    if (loaded <= 0) {
        dntui::app_log().error("Failed to open PAK(s): %s", err.c_str());
    } else {
        dntui::app_log().info("Loaded %d PAK(s), %zu files in %lld ms%s%s", loaded, m_workspace.fileCount(), ms,
                              err.empty() ? "" : " - ", err.c_str());
    }
}

void DntApp::clearViewer() {
    cancelDntJob();
    stopAniIndexing();
    m_openGen.fetch_add(1);
    m_relationsReady.store(false);
    m_view.reset();
    m_table.reset();
    m_grid.clear();
    m_searchRows.clear();
    m_displayRows.clear();
    m_gridRowMap.clear();
    m_searchBuf[0] = 0;
    m_searchActive.clear();
    m_idSorted = false;
    m_idSortAsc = true;
    m_details.clear();
    m_textView.clear();
    releaseImageTexture();
    m_image = dnt::viewers::DdsImage{};
    m_imageInfo.clear();
    m_uiDoc.reset();
    m_uiDir.clear();
    m_uiSummary.clear();
    releaseUiTextures();
    m_viewerError.clear();
    m_binaryView = false;
    std::vector<std::uint8_t>().swap(m_binaryBytes);
    m_meshHasSkn = false;
    m_effectSystem.set_animation(nullptr, -1);
    m_effectSystem.set_actions({});
    if (m_audioSched) {
        m_audioSched->pause();
        m_audioSched->clear();
    }
    m_audio.stop_voices();
    m_meshAniChoices.clear();
    m_meshChoice = 0;
    m_meshAnimIndex = -1;
    m_meshFrame = 0.0f;
    m_meshPlaying = true;
    m_viewerLastWallTime = {};
    m_viewerWallTimeValid = false;
    m_meshInfo.clear();
    m_meshTexCache.clear();
    m_overrideAction = nullptr;
    m_actPath.clear();
    m_viewAct.reset();
    m_actChildChoices.clear();
    m_actChildIndex = -1;
    m_actActionIndex = -1;
    m_actPlaybackFrames = 0;
    m_actMeshLoaded = false;
    m_actMeshPath.clear();
    m_actSuppressAudio = false;
    m_actLib.reset();
    m_currentActActions.clear();
    m_meshActInfo.clear();
    m_meshDir.clear();
    m_meshFxSeek = true;
    m_etWorld.reset();
    m_etWorldScene = dnt::viewers::EtWorldScene{};
    m_etWorldGrids.clear();
    m_etWorldPath.clear();
    m_etWorldGrid.clear();
    m_etWorldSummary.clear();
    m_etWorldGridFilter[0] = 0;
    m_etWorldPreview = true;
    m_etWorldShowTerrain = true;
    m_etWorldShowProps = true;
    m_etWorldShowWater = true;
    m_etWorldShowRivers = true;
    m_etWorldShowEvents = false;
    m_etWorldShowDecals = false;
    m_etWorldShowNavmesh = false;
    m_etWorldShowTriggers = false;
    m_etWorldAnimateProps = false;
    m_etWorldSceneDirty = true;
    m_etWorldCameraNeedsReset = true;
    m_etAnimatedProps.clear();
    m_etAnimatedPropIndex = -1;
    m_etPropPreview = false;
    if (m_meshRendererInit) {
        m_meshRenderer.set_action_effects(nullptr);
        m_meshRenderer.clear_terrain();
    }
    m_kind = ViewerKind::None;
    m_currentPath.clear();
    m_currentName.clear();
    m_currentRef = EntryRef{};
}

void DntApp::selectFile(const EntryRef& ref, const std::string& fullPath) {
    DNTOOLS_TRACY_ZONE_N("App.selectFile");
    clearViewer();
    m_currentRef = ref;
    m_currentPath = fullPath;
    m_currentName = baseNameOf(fullPath);

    std::vector<std::uint8_t> bytes;
    std::string err;
    if (!m_workspace.read(ref, bytes, &err)) {
        m_viewerError = err;
        m_kind = ViewerKind::Default;
        m_textView.set_text("Failed to read " + fullPath + ":\n" + err);
        dntui::app_log().error("Read failed: %s: %s", fullPath.c_str(), err.c_str());
        return;
    }
    if (bytes.empty()) {
        m_kind = ViewerKind::Default;
        m_textView.set_text("Empty file (tombstone or zero bytes): " + fullPath);
        return;
    }
    const std::size_t originalSize = bytes.size();

    const std::string ext = extensionLower(fullPath);
    const std::string baseLower = lowerAscii(m_currentName);
    const auto t0 = std::chrono::steady_clock::now();
    if (baseLower == "infomation" || baseLower == "gridinfo.ini") {
        if (openEtWorld(bytes, fullPath)) {
            m_kind = ViewerKind::EtWorld;
        } else {
            m_textView.set_text("EtWorld load error (" + m_currentName + "): " + m_viewerError);
            m_kind = ViewerKind::Text;
            dntui::app_log().error("EtWorld load error: %s: %s", m_currentName.c_str(), m_viewerError.c_str());
        }
    } else if (ext == "dnt" || ext == "ext") {
        if (openDnt(bytes, ext == "ext", m_currentName)) {
            m_kind = ViewerKind::Dnt;
        } else {
            m_kind = ViewerKind::Default;
            const std::string msg = "Not a valid DNT table (" + m_currentName + "): " + m_viewerError;
            m_textView.set_text(msg);
            dntui::app_log().error("%s", msg.c_str());
        }
    } else if (ext == "dds") {
        if (openDds(bytes)) {
            m_kind = ViewerKind::Image;
        } else {
            m_kind = ViewerKind::Default;
            m_textView.set_text("DDS decode failed (" + m_currentName + "): " + m_viewerError);
            dntui::app_log().error("DDS decode failed: %s: %s", m_currentName.c_str(), m_viewerError.c_str());
        }
    } else if (ext == "tga" || ext == "bmp" || ext == "png" || ext == "jpg" || ext == "jpeg") {
        if (openImageFormat(bytes)) {
            m_kind = ViewerKind::Image;
        } else {
            m_kind = ViewerKind::Default;
            m_textView.set_text("Image decode failed (" + m_currentName + "): " + m_viewerError);
            dntui::app_log().error("Image decode failed: %s: %s", m_currentName.c_str(), m_viewerError.c_str());
        }
    } else if (ext == "msh") {
        if (openMsh(bytes, fullPath)) {
            m_kind = ViewerKind::Mesh;
        } else {
            m_kind = ViewerKind::Default;
            m_textView.set_text("MSH load failed (" + m_currentName + "): " + m_viewerError);
        }
    } else if (ext == "act") {
        // A selected .act opens the playable ACT viewer: pick an action -> linked animation +
        // ACT-driven PTC/EFF effects + signal-11 audio in the 3D viewport. If no mesh/animation
        // can be resolved, fall back to the full ActViewer text dump.
        const dnt::viewers::ActParseResult r = dnt::viewers::parse_act(std::span<const std::uint8_t>(bytes.data(), bytes.size()));
        if (!r.ok()) {
            m_textView.set_text("ACT parse error (" + m_currentName + "): " + r.error);
            m_kind = ViewerKind::Text;
        } else if (openAct(bytes, fullPath)) {
            m_kind = ViewerKind::Act;
        } else {
            m_textView.set_text(dnt::viewers::build_act_text(*r.act));
            m_kind = ViewerKind::Text;
        }
    } else if (ext == "msh") {
        dnt::viewers::Msh msh;
        std::string perr;
        if (dnt::viewers::parse_msh(std::span<const std::uint8_t>(bytes.data(), bytes.size()), msh, &perr)) {
            std::string text;
            char buf[512];
            std::snprintf(buf, sizeof(buf), "MSH: %s\nVersion: %d\nHeader name: %s\nMeshes: %zu\nBones: %zu\n",
                          m_currentName.c_str(), msh.header.version, msh.header.name.c_str(), msh.meshes.size(), msh.bones.size());
            text += buf;
            text += "Bounding box: ";
            for (float f : msh.header.boundingBox) {
                std::snprintf(buf, sizeof(buf), "%.3f ", f);
                text += buf;
            }
            text += "\n\nBONES\n";
            for (std::size_t i = 0; i < msh.bones.size(); ++i) {
                std::snprintf(buf, sizeof(buf), "  [%zu] %s\n", i, msh.bones[i].name.c_str());
                text += buf;
            }
            text += "\nMESHES\n";
            for (std::size_t i = 0; i < msh.meshes.size(); ++i) {
                const dnt::viewers::Mesh& m = msh.meshes[i];
                const std::vector<std::uint32_t> faces = dnt::viewers::build_faces(m);
                std::snprintf(buf, sizeof(buf), "  [%zu] %s | scene %s | mode %d (%s) | verts %d | idx %d | tris %zu | bones %s\n",
                              i, m.meshName.c_str(), m.sceneName.c_str(), m.renderModeRaw,
                              std::string(dnt::viewers::to_string(m.renderMode)).c_str(), m.numVertex, m.numIndex,
                              faces.size() / 3, m.data.hasBones ? "yes" : "no");
                text += buf;
            }
            m_textView.set_text(std::move(text));
        } else {
            m_textView.set_text("MSH parse error (" + m_currentName + "): " + perr);
        }
        m_kind = ViewerKind::Text;
    } else if (ext == "skn") {
        // Selecting a .skn opens the 3D viewer through its sibling .msh (same folder + stem),
        // matching the MshViewer/SknViewer pairing; fall back to the text summary if no
        // sibling mesh exists or parsing fails.
        bool opened3d = false;
        {
            const std::size_t slash = fullPath.rfind('\\');
            const std::string dir = slash == std::string::npos ? std::string() : fullPath.substr(0, slash + 1);
            const std::string base = baseNameOf(fullPath);
            const std::size_t dot = base.rfind('.');
            const std::string stem = dot == std::string::npos ? base : base.substr(0, dot);
            const EntryRef mshRef = m_workspace.findIgnoreCase(dir + stem + ".msh");
            if (mshRef.pak >= 0) {
                std::vector<std::uint8_t> mbytes;
                std::string merr;
                if (m_workspace.read(mshRef, mbytes, &merr) && openMsh(mbytes, dir + stem + ".msh")) {
                    m_kind = ViewerKind::Mesh;
                    opened3d = true;
                }
            }
        }
        if (opened3d) {
            // handled as ViewerKind::Mesh
        } else {
        dnt::viewers::Skn skn;
        std::string perr;
        if (dnt::viewers::parse_skn(std::span<const std::uint8_t>(bytes.data(), bytes.size()), skn, &perr)) {
            std::string text;
            char buf[512];
            std::snprintf(buf, sizeof(buf), "SKN: %s\nHeader: %s\nMSH: %s\nVersion: %d\nEntries: %zu\n\n",
                          m_currentName.c_str(), skn.header.c_str(), skn.mshFileName.c_str(), skn.unknownA, skn.entries.size());
            text += buf;
            for (std::size_t i = 0; i < skn.entries.size(); ++i) {
                const dnt::viewers::SknEntry& e = skn.entries[i];
                std::snprintf(buf, sizeof(buf), "[%zu] %s\n    fx: %s\n    alpha: %.4f  params: %zu\n", i, e.entryName.c_str(),
                              e.fxFileName.c_str(), e.unknownA, e.parameters.size());
                text += buf;
                for (const dnt::viewers::SknParameter& p : e.parameters) {
                    if (p.type == dnt::viewers::SknParamType::Float) {
                        std::snprintf(buf, sizeof(buf), "      %s = %.4f\n", p.name.c_str(), p.floatVal);
                    } else if (p.type == dnt::viewers::SknParamType::Vec4) {
                        std::snprintf(buf, sizeof(buf), "      %s = (%.3f, %.3f, %.3f, %.3f)\n", p.name.c_str(), p.vec4[0],
                                      p.vec4[1], p.vec4[2], p.vec4[3]);
                    } else {
                        std::snprintf(buf, sizeof(buf), "      %s = \"%s\"\n", p.name.c_str(), p.stringVal.c_str());
                    }
                    text += buf;
                }
                text += '\n';
            }
            m_textView.set_text(std::move(text));
        } else {
            m_textView.set_text("SKN parse error (" + m_currentName + "): " + perr);
        }
        m_kind = ViewerKind::Text;
        }
    } else if (ext == "ani") {
        dnt::viewers::Ani ani;
        std::string perr;
        if (dnt::viewers::parse_ani(std::span<const std::uint8_t>(bytes.data(), bytes.size()), ani, &perr)) {
            std::string text;
            char buf[512];
            if (ani.compound) {
                std::snprintf(buf, sizeof(buf), "ANI compound playlist: %s\nChildren: %zu\n\n", m_currentName.c_str(), ani.childAnis.size());
                text += buf;
                for (const std::string& child : ani.childAnis) {
                    text += "  " + child + "\n";
                }
            } else {
                std::snprintf(buf, sizeof(buf), "ANI: %s\nMagic: %s\nVersion: %d\nBones: %d\nAnimations: %d\n\n",
                              m_currentName.c_str(), ani.magicString.c_str(), ani.header.version, ani.header.numBones,
                              ani.header.numAnimations);
                text += buf;
                for (std::size_t i = 0; i < ani.animations.size(); ++i) {
                    std::snprintf(buf, sizeof(buf), "  [%zu] %s  (%d frames)\n", i, ani.animations[i].name.c_str(), ani.animations[i].numFrames);
                    text += buf;
                }
            }
            m_textView.set_text(std::move(text));
        } else {
            m_textView.set_text("ANI parse error (" + m_currentName + "): " + perr);
        }
        m_kind = ViewerKind::Text;
    } else if (ext == "eff") {
        const dnt::viewers::EffParseResult r = dnt::viewers::parse_eff(std::span<const std::uint8_t>(bytes.data(), bytes.size()));
        if (r.ok()) {
            std::string text;
            char buf[512];
            const dnt::viewers::EffFile& eff = *r.file;
            std::snprintf(buf, sizeof(buf), "EFF: %s\nVersion: %d\nTotal frames: %d\nResources: %zu\nElements: %zu\n\n",
                          m_currentName.c_str(), eff.version, eff.total_frame, eff.resources.size(), eff.elements.size());
            text += buf;
            text += "RESOURCES\n";
            for (const auto& res : eff.resources) {
                std::snprintf(buf, sizeof(buf), "  type %d: %s\n", res.type, res.file_name.c_str());
                text += buf;
            }
            text += "\nELEMENTS\n";
            for (std::size_t i = 0; i < eff.elements.size(); ++i) {
                const dnt::viewers::EffElement& el = eff.elements[i];
                std::snprintf(buf, sizeof(buf), "  [%zu] type %d | %s | frames %d..%d | posInterp %d\n", i, el.type,
                              el.file_name.c_str(), el.start_frame, el.end_frame, el.pos_interp);
                text += buf;
            }
            m_textView.set_text(std::move(text));
        } else {
            m_textView.set_text("EFF parse error (" + m_currentName + "): " + r.error);
        }
        m_kind = ViewerKind::Text;
    } else if (ext == "ptc") {
        const dnt::viewers::PtcParseResult r = dnt::viewers::parse_ptc(std::span<const std::uint8_t>(bytes.data(), bytes.size()));
        if (r.ok()) {
            std::string text;
            char buf[512];
            const dnt::viewers::PtcFile& ptc = *r.file;
            std::snprintf(buf, sizeof(buf), "PTC: %s\nVersion: %d\nEmitters: %zu\n", m_currentName.c_str(), ptc.version,
                          ptc.emitters.size());
            text += buf;
            text += "Bounding box: ";
            for (float f : ptc.bounding_box) {
                std::snprintf(buf, sizeof(buf), "%.3f ", f);
                text += buf;
            }
            text += "\n\nEMITTERS\n";
            for (std::size_t i = 0; i < ptc.emitters.size(); ++i) {
                const dnt::viewers::PtcEmitter& em = ptc.emitters[i];
                std::snprintf(buf, sizeof(buf), "  [%zu] texture %s | count %d | life %d | begin %d\n", i, em.texture_name.c_str(),
                              em.generate_count, em.life_duration, em.beginning_time);
                text += buf;
            }
            m_textView.set_text(std::move(text));
        } else {
            m_textView.set_text("PTC parse error (" + m_currentName + "): " + r.error);
        }
        m_kind = ViewerKind::Text;
    } else if (ext == "dat") {
        // Dragon Nest compiled shader packs (SHD0 / SHD1) are .dat files: decode into a text summary.
        // Anything else falls back to the generic metadata + hex preview below.
        pak::ShaderPack pack;
        std::string perr;
        if (pak::parseShaderPack(std::span<const std::uint8_t>(bytes.data(), bytes.size()), pack, &perr)) {
            // formatShaderPackSummary() emits the header line followed by one formatShaderEntryLine() per entry.
            m_textView.set_text(pak::formatShaderPackSummary(pack, m_currentName));
            m_kind = ViewerKind::Text;
        } else {
            std::string text = "Not a SHD0/SHD1 shader pack";
            if (!perr.empty()) text += " (" + perr + ")";
            text += "\n\n";
            text += buildHexPreview(fullPath, bytes.data(), bytes.size());
            m_textView.set_text(std::move(text));
            m_kind = ViewerKind::Default;
        }
    } else if (ext == "ui") {
        // Eternity Engine UI File 0.3 (dialog layout: dialog info + templates + controls).
        if (openUi(bytes, fullPath)) {
            m_kind = ViewerKind::Ui;
        } else {
            m_textView.set_text("UI parse error (" + m_currentName + "): " + m_viewerError);
            m_kind = ViewerKind::Text;
            dntui::app_log().error("UI parse error: %s: %s", m_currentName.c_str(), m_viewerError.c_str());
        }
    } else if (ext == "ini" && dnt::viewers::is_stage_ini_file(m_currentName)) {
        // Binary stage/sector .ini files (default/grasstable/colbuild/navigation/copyinfo/...)
        const dnt::viewers::StageIniResult r = dnt::viewers::parse_stage_ini(m_currentName, bytes);
        if (r.ok) {
            m_textView.set_text(r.text);
            m_kind = ViewerKind::Text;
        } else {
            m_textView.set_bytes_auto(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
            m_kind = ViewerKind::Text;
        }
    } else if (isTextLikeExtension(ext)) {
        m_textView.set_bytes_auto(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
        m_kind = ViewerKind::Text;
    } else {
        // Generic viewer: metadata + hex preview of the first 64 KiB.
        m_textView.set_text(buildHexPreview(fullPath, bytes.data(), bytes.size()));
        m_kind = ViewerKind::Default;
    }
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    dntui::app_log().info("Opened %s (%zu bytes) in %lld ms", fullPath.c_str(), originalSize, ms);
}

// ---------------------------------------------------------------------------
// DNT viewer
// ---------------------------------------------------------------------------

void DntApp::ensureUistring() {
    if (m_uistringAttempted) return;
    m_uistringAttempted = true;
    EntryRef uref;
    std::string found;
    if (!m_workspace.findFile("resource\\uistring\\uistring.xml", uref, &found) &&
        !m_workspace.findFile("uistring.xml", uref, &found)) {
        m_relations.setUiStringLookup(&m_uistring);
        dntui::app_log().warn("uistring.xml not found in loaded PAKs - uistring text disabled");
        return;
    }
    std::vector<std::uint8_t> bytes;
    std::string err;
    if (!m_workspace.read(uref, bytes, &err)) {
        dntui::app_log().warn("Failed to read %s: %s", found.c_str(), err.c_str());
        return;
    }
    const auto t0 = std::chrono::steady_clock::now();
    m_uistring = dnt::UiStringLookup::loadFromBytes(bytes.data(), bytes.size());
    m_relations.setUiStringLookup(&m_uistring);
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    dntui::app_log().info("uistring.xml: %zu messages from %s (index %.1f MB) in %lld ms", m_uistring.size(), found.c_str(),
                          static_cast<double>(m_uistring.memoryBytes()) / 1048576.0, ms);
}

bool DntApp::openDnt(std::vector<std::uint8_t>& bytes, bool extHint, const std::string& fileName) {
    try {
        m_table.emplace(dnt::DntTable::parse(std::move(bytes), extHint ? std::optional<bool>(true) : std::nullopt));
    } catch (const std::exception& ex) {
        m_viewerError = ex.what();
        return false;
    }
    ensureUistring();
    m_relations.setProvider(m_workspace.familyProvider());
    m_view = std::make_unique<dnt::DntView>(*m_table, fileName, &m_uistring, &m_relations, m_connectIds);
    m_view->initTextModes();

    m_grid.auto_fit_all_enabled = false;
    buildDntColumns();
    m_grid.set_rows(static_cast<int>(m_table->rowCount()), {});
    m_grid.auto_fit_all_enabled = m_autoFitAll;
    if (m_autoFitAll) m_grid.auto_fit_all();
    m_grid.set_row_height(m_rowHeight); // restore the persisted row height after auto-fit
    m_rowHeight = m_grid.row_height();
    m_details = "Select a cell to see its full value and references.";

    std::vector<std::string> colNames;
    colNames.reserve(m_table->fieldCount());
    for (const dnt::Column& c : m_table->columns()) colNames.push_back(c.name);
    const std::uint64_t gen = ++m_openGen;
    m_relationsReady.store(false);
    dntui::app_log().info("DNT %s: %zu columns, %zu rows - warming up Connect IDs...", fileName.c_str(), m_table->fieldCount(),
                          m_table->rowCount());
    m_relations.warmUpAsync(fileName, colNames, [this, gen]() {
        if (m_openGen.load() == gen) m_relationsReady.store(true);
    });
    return true;
}

void DntApp::buildDntColumns() {
    if (!m_table || !m_view) return;
    const dnt::DntTable& t = *m_table;
    int maxDigits = 1;
    for (std::size_t r = 0; r < t.rowCount(); ++r) {
        const int v = t.rowId(r);
        int len = 1;
        if (v < 0) len = 11;
        else {
            int x = v;
            while (x >= 10) { x /= 10; ++len; }
        }
        if (len > maxDigits) maxDigits = len;
    }
    const float idW = std::max(70.0f, 48.0f + static_cast<float>(maxDigits) * 8.4f);

    std::vector<dntui::GridColumn> cols;
    cols.reserve(t.fieldCount() + 1);
    dntui::GridColumn idCol;
    idCol.title = "id";
    idCol.data_col = -1;
    idCol.badge = "#";
    idCol.badge_color = dntui::palette::badge_int;
    idCol.toggleable = false;
    idCol.numeric = true;
    idCol.pref_width = idW;
    idCol.min_width = 44.0f;
    idCol.tooltip = "ItemID (row key) - click to sort";
    cols.push_back(idCol);

    for (std::size_t ci = 0; ci < t.fieldCount(); ++ci) {
        const dnt::Column& c = t.column(ci);
        dntui::GridColumn gc;
        gc.title = dnt::DntView::cleanHeader(c.name);
        gc.data_col = static_cast<int>(ci);
        gc.numeric = !c.isString();
        gc.pref_width = static_cast<float>(prefWidthOf(c));
        gc.min_width = c.isString() ? 60.0f : 44.0f;
        applyBadge(gc, c, static_cast<int>(ci));
        cols.push_back(std::move(gc));
    }
    m_grid.set_columns(std::move(cols));
}

void DntApp::applyBadge(dntui::GridColumn& gc, const dnt::Column& c, int dataCol) {
    const bool toggleable = !c.isString() && c.type != dnt::TYPE_BOOL && !c.isFloat();
    const bool text = m_view && dataCol >= 0 && m_view->textMode(static_cast<std::size_t>(dataCol));
    gc.toggleable = toggleable;
    if (c.isString()) {
        gc.badge = "t";
        gc.badge_color = dntui::palette::badge_string;
        gc.toggleable = false;
        gc.tooltip = "STRING - {mid} placeholders are resolved via uistring.xml";
    } else if (c.type == dnt::TYPE_BOOL) {
        gc.badge = "b";
        gc.badge_color = dntui::palette::badge_bool;
        gc.toggleable = false;
        gc.tooltip = "BOOL";
    } else if (c.isFloat()) {
        gc.badge = "f";
        gc.badge_color = dntui::palette::badge_float;
        gc.toggleable = false;
        gc.tooltip = std::string(c.typeName()) + " (float)";
    } else if (text) {
        gc.badge = "t";
        gc.badge_color = dntui::palette::badge_uitext;
        gc.toggleable = true;
        gc.tooltip = std::string(c.typeName()) + " - uistring text mode (click to show raw numbers)";
    } else if (c.type == dnt::TYPE_INT64) {
        gc.badge = "l";
        gc.badge_color = dntui::palette::badge_int;
        gc.toggleable = true;
        gc.tooltip = "INT64 (click to enable uistring text mode)";
    } else {
        gc.badge = "#";
        gc.badge_color = dntui::palette::badge_int;
        gc.toggleable = true;
        gc.tooltip = std::string(c.typeName()) + " (click to enable uistring text mode)";
    }
    (void)toggleable;
}

void DntApp::cancelDntJob() {
    m_dntCancel.store(true);
    m_dntJobGen.fetch_add(1);
    m_dntJobStatus.clear();
    m_pendingSearchRows.clear();
    m_pendingSearchQuery.clear();
    m_pendingSearchGen = 0;
    if (m_dntThread.joinable()) m_dntThread.join();
    m_dntJobRunning.store(false);
}

// A read-only DntView snapshot for worker threads. Built on the UI thread so workers never read
// the UI-owned DntView (which can be mutated by badge toggles / Connect IDs).
struct DntViewSnapshot {
    std::string sourceName;
    std::vector<bool> textModes;
    bool connectIds = true;
};

static DntViewSnapshot snapshotDntView(const dnt::DntTable& table, const dnt::DntView& uiView, bool connectIds) {
    DntViewSnapshot s;
    s.sourceName = uiView.sourceName();
    s.connectIds = connectIds;
    s.textModes.resize(table.fieldCount());
    for (std::size_t c = 0; c < s.textModes.size(); ++c) s.textModes[c] = uiView.textMode(c);
    return s;
}

static std::unique_ptr<dnt::DntView> makeDntView(const dnt::DntTable& table, const DntViewSnapshot& snap,
                                                 const dnt::UiStringLookup& uistring, const dnt::DntRelations& relations) {
    auto v = std::make_unique<dnt::DntView>(table, snap.sourceName, &uistring, &relations, snap.connectIds);
    for (std::size_t c = 0; c < std::min(snap.textModes.size(), table.fieldCount()); ++c) {
        if (snap.textModes[c]) v->setTextMode(c, true);
    }
    return v;
}

void DntApp::applySearch(const char* query) {
    if (!m_view || !m_table) return;
    const std::string q = trimCopy(query ? query : "");
    cancelDntJob();
    if (q.empty()) {
        m_searchActive.clear();
        m_searchRows.clear();
        rebuildDisplayRows();
        updateDetails();
        return;
    }
    m_dntCancel.store(false);
    const std::uint64_t gen = m_dntJobGen.load();
    const dnt::DntTable* table = &*m_table;
    const DntViewSnapshot snap = snapshotDntView(*table, *m_view, m_connectIds);
    dntui::app_log().info("Search \"%s\" started (%zu rows)...", q.c_str(), table->rowCount());
    m_dntJobStatus = "Searching \"" + q + "\"...";
    m_dntJobRunning.store(true);
    m_dntThread = std::thread([this, gen, table, snap, q]() {
        const auto t0 = std::chrono::steady_clock::now();
        auto view = makeDntView(*table, snap, m_uistring, m_relations);
        const std::string qLower = lowerAscii(q);
        std::vector<std::uint32_t> found;
        const std::size_t rows = table->rowCount();
        bool cancelled = false;
        for (std::size_t r = 0; r < rows; ++r) {
            if ((r & 255) == 0 && (m_dntCancel.load() || m_dntJobGen.load() != gen)) {
                cancelled = true;
                break;
            }
            if (view->matchesRow(r, qLower)) found.push_back(static_cast<std::uint32_t>(r));
        }
        if (!cancelled && m_dntJobGen.load() == gen) {
            m_pendingSearchRows = std::move(found);
            m_pendingSearchQuery = q;
            m_pendingSearchGen = gen;
        }
        const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        if (cancelled) {
            dntui::app_log().info("Search \"%s\" cancelled (%lld ms)", q.c_str(), ms);
        } else if (m_dntJobGen.load() == gen) {
            dntui::app_log().info("Search \"%s\": %zu row(s) in %lld ms", q.c_str(), m_pendingSearchRows.size(), ms);
        }
        m_dntJobRunning.store(false);
    });
}

void DntApp::pollDntJob() {
    if (m_dntJobRunning.load() || m_pendingSearchGen == 0) return;
    const std::uint64_t gen = m_pendingSearchGen;
    m_pendingSearchGen = 0;
    if (gen != m_dntJobGen.load() || !m_table) return;
    m_searchRows = std::move(m_pendingSearchRows);
    m_pendingSearchRows.clear();
    m_searchActive = std::move(m_pendingSearchQuery);
    m_pendingSearchQuery.clear();
    if (m_dntThread.joinable()) m_dntThread.join();
    m_dntJobStatus.clear();
    rebuildDisplayRows();
    updateDetails();
}

void DntApp::rebuildDisplayRows() {
    if (!m_table) return;
    const bool filtered = !m_searchActive.empty();
    const std::size_t n = filtered ? m_searchRows.size() : m_table->rowCount();
    if (!filtered && !m_idSorted) {
        m_displayRows.clear();
        m_gridRowMap.clear();
        m_grid.set_rows(static_cast<int>(m_table->rowCount()), {});
        return;
    }
    if (n == 0) {
        m_displayRows.clear();
        m_gridRowMap.clear();
        m_grid.set_rows(0, {});
        return;
    }
    m_displayRows.resize(n);
    if (filtered) {
        m_displayRows = m_searchRows;
    } else {
        for (std::size_t i = 0; i < n; ++i) m_displayRows[i] = static_cast<std::uint32_t>(i);
    }
    if (m_idSorted) {
        std::sort(m_displayRows.begin(), m_displayRows.end(), [this](std::uint32_t a, std::uint32_t b) {
            const int32_t ia = m_table->rowId(a);
            const int32_t ib = m_table->rowId(b);
            if (ia != ib) return m_idSortAsc ? (ia < ib) : (ia > ib);
            return m_idSortAsc ? (a < b) : (a > b);
        });
    }
    m_gridRowMap.resize(n);
    for (std::size_t i = 0; i < n; ++i) m_gridRowMap[i] = static_cast<int>(m_displayRows[i]);
    m_grid.set_rows(static_cast<int>(m_table->rowCount()), m_gridRowMap);
}

void DntApp::toggleIdSort() {
    if (!m_table) return;
    if (!m_idSorted) {
        m_idSorted = true;
        m_idSortAsc = true;
    } else {
        m_idSortAsc = !m_idSortAsc;
    }
    rebuildDisplayRows();
    m_grid.set_sort_indicator(0, m_idSortAsc);
    updateDetails();
}

void DntApp::toggleTextMode(int dataCol) {
    if (!m_view || !m_table || dataCol < 0 || static_cast<std::size_t>(dataCol) >= m_table->fieldCount()) return;
    m_view->toggleTextMode(static_cast<std::size_t>(dataCol));
    if (dntui::GridColumn* gc = m_grid.column_by_data_col(dataCol)) {
        applyBadge(*gc, m_table->column(static_cast<std::size_t>(dataCol)), dataCol);
        m_grid.refresh();
    }
    updateDetails();
}

// Extracts a PAK-relative asset reference from a raw DNT cell value (quoted or bare path).
static std::string assetReferenceFromCell(std::string_view value) {
    static const char* const kExts[] = {
        "dds", "tga", "bmp", "png", "jpg", "jpeg", "skn", "msh", "ani", "act", "eff", "ptc",
        "dnt", "ext", "ui", "ini", "xml", "lua", "txt", "wav", "ogg", "mp3", "dat", "dmv", "csv"};
    std::string s = trimCopy(value);
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
        s = trimCopy(std::string_view(s).substr(1, s.size() - 2));
    }
    if (s.size() > 512) return {};
    for (char& c : s) {
        if (c == '/') c = '\\';
    }
    while (!s.empty() && (s.front() == '\\' || s.front() == '.')) s.erase(s.begin());
    const std::size_t dot = s.rfind('.');
    const std::size_t slash = s.rfind('\\');
    if (dot == std::string::npos || slash == std::string::npos || dot < slash) return {};
    const std::string ext = lowerAscii(std::string_view(s).substr(dot + 1));
    for (const char* e : kExts) {
        if (ext == e) return s;
    }
    return {};
}

void DntApp::updateDetails() {
    m_detailsRef.clear();
    if (!m_table || !m_view) {
        m_details.clear();
        return;
    }
    const int vr = m_grid.selected_row();
    const int gc = m_grid.selected_col();
    if (vr < 0 || gc < 0 || vr >= m_grid.row_count()) {
        m_details = "Select a cell to see its full value and references.";
        return;
    }
    const std::size_t dr = static_cast<std::size_t>(m_grid.data_row(vr));
    if (gc == 0) {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "Row %zu  \xE2\x80\xA2  ItemID %d  \xE2\x80\xA2  ItemID = %d", dr, m_table->rowId(dr),
                      m_table->rowId(dr));
        m_details = buf;
    } else {
        const std::size_t col = static_cast<std::size_t>(gc - 1);
        m_details = m_view->describeCell(dr, col);
        const std::string candidate = assetReferenceFromCell(m_table->format(dr, col));
        if (!candidate.empty()) {
            EntryRef ref{};
            std::string found;
            if (m_workspace.findFile(candidate, ref, &found)) {
                m_detailsRef = found;
            } else {
                const std::size_t base = candidate.rfind('\\');
                const std::string name = base == std::string::npos ? candidate : candidate.substr(base + 1);
                if (m_workspace.findFile(name, ref, &found)) m_detailsRef = found;
            }
        }
    }
}

void DntApp::openDetailsReference() {
    if (m_detailsRef.empty()) return;
    EntryRef ref = m_workspace.find(m_detailsRef);
    std::string path = m_detailsRef;
    if (ref.pak < 0) {
        std::string found;
        if (!m_workspace.findFile(m_detailsRef, ref, &found)) {
            dntui::app_log().warn("Referenced file not found: %s", path.c_str());
            return;
        }
        path = found;
    }
    dntui::app_log().info("Opening referenced file: %s", path.c_str());
    selectFile(ref, path);
}

std::string DntApp::dntInfoLine() const {
    if (!m_table) return {};
    char buf[512];
    const char* kind = m_table->isExt() ? ".ext" : ".dnt";
    if (!m_searchActive.empty()) {
        std::snprintf(buf, sizeof(buf), "%s  \xE2\x80\xA2  %s v%d  \xE2\x80\xA2  %zu columns  \xE2\x80\xA2  %zu rows  \xE2\x80\xA2  %zu match%s for \"%s\"%s",
                      m_currentName.c_str(), kind, m_table->version(), m_table->fieldCount(), m_table->rowCount(),
                      m_searchRows.size(), m_searchRows.size() == 1 ? "" : "es", m_searchActive.c_str(),
                      m_table->hasTrailer() ? "" : " (no THEND)");
    } else {
        std::snprintf(buf, sizeof(buf), "%s  \xE2\x80\xA2  %s v%d  \xE2\x80\xA2  %zu columns  \xE2\x80\xA2  %zu rows%s",
                      m_currentName.c_str(), kind, m_table->version(), m_table->fieldCount(), m_table->rowCount(),
                      m_table->hasTrailer() ? "" : "  (no THEND)");
    }
    return buf;
}

void DntApp::exportDnt(dnt::ExportFormat fmt) {
    if (!m_table) return;
    const std::string base = dnt::exportBaseName(m_currentName);
    const std::vector<std::uint32_t>* rows = nullptr;
    if (!m_searchActive.empty() || m_idSorted) rows = &m_displayRows;

    const wchar_t* title = fmt == dnt::ExportFormat::Csv ? L"Export DNT as CSV" : (fmt == dnt::ExportFormat::Xlsx ? L"Export DNT as Excel" : L"Export DNT as XML");
    std::string initial = base + (fmt == dnt::ExportFormat::Csv ? ".csv" : (fmt == dnt::ExportFormat::Xlsx ? ".xlsx" : ".xml"));
    std::wstring wname = toWide(initial);
    std::string path;
    if (fmt == dnt::ExportFormat::Csv) {
        path = dntui::save_file_dialog(dntui::active_window(), title,
                                       {{L"CSV (UTF-8 with BOM) (*.csv)", L"*.csv"}, {L"All Files (*.*)", L"*.*"}}, L"csv", wname.c_str());
    } else if (fmt == dnt::ExportFormat::Xlsx) {
        path = dntui::save_file_dialog(dntui::active_window(), title,
                                       {{L"Excel workbook (*.xlsx)", L"*.xlsx"}, {L"All Files (*.*)", L"*.*"}}, L"xlsx", wname.c_str());
    } else {
        path = dntui::save_file_dialog(dntui::active_window(), title,
                                       {{L"XML (*.xml)", L"*.xml"}, {L"All Files (*.*)", L"*.*"}}, L"xml", wname.c_str());
    }
    if (path.empty()) return;
    cancelDntJob();
    m_dntCancel.store(false);
    const std::uint64_t gen = m_dntJobGen.load();
    const dnt::DntTable* table = &*m_table;
    const DntViewSnapshot snap = snapshotDntView(*table, *m_view, m_connectIds);
    std::vector<std::uint32_t> rowCopy = rows ? *rows : std::vector<std::uint32_t>{};
    const bool hasRows = rows != nullptr;
    m_dntJobStatus = "Exporting " + base + "...";
    m_dntJobRunning.store(true);
    dntui::app_log().info("Export \"%s\" started...", path.c_str());
    m_dntThread = std::thread([this, gen, table, snap, fmt, hasRows, rowCopy, path, base]() {
        const auto t0 = std::chrono::steady_clock::now();
        try {
            auto view = makeDntView(*table, snap, m_uistring, m_relations);
            const std::string content = dnt::exportDnt(fmt, *table, view.get(), hasRows ? &rowCopy : nullptr, base);
            if (m_dntCancel.load() || m_dntJobGen.load() != gen) {
                dntui::app_log().info("Export cancelled: %s", path.c_str());
                m_dntJobRunning.store(false);
                return;
            }
            if (!dnt::writeFileBytes(path, content)) {
                dntui::app_log().error("Export failed: could not write %s", path.c_str());
                m_dntJobRunning.store(false);
                return;
            }
            const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            dntui::app_log().info("Exported %s (%.1f KB) in %lld ms", path.c_str(), static_cast<double>(content.size()) / 1024.0, ms);
        } catch (const std::exception& ex) {
            dntui::app_log().error("Export failed: %s", ex.what());
        }
        m_dntJobRunning.store(false);
    });
}

// ---------------------------------------------------------------------------
// DDS image viewer
// ---------------------------------------------------------------------------

void DntApp::releaseImageTexture() {
    if (m_srv) { m_srv->Release(); m_srv = nullptr; }
    if (m_tex) { m_tex->Release(); m_tex = nullptr; }
}

bool DntApp::openDds(std::vector<std::uint8_t>& bytes) {
    dnt::viewers::DdsDecodeOptions opt;
    opt.mip_mode = dnt::viewers::DdsMipMode::FirstOnly;
    opt.compute_average = true;
    dnt::viewers::DdsDecodeResult res = dnt::viewers::decode_dds(std::span<const std::uint8_t>(bytes.data(), bytes.size()), opt);
    if (!res.ok()) {
        m_viewerError = res.error;
        return false;
    }
    m_image = std::move(*res.image);
    if (!uploadImageTexture()) {
        m_viewerError = "DX11 texture upload failed";
        return false;
    }
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%u x %u  |  %.*s  |  mips %u  |  avg #%02X%02X%02X", m_image.width, m_image.height,
                  static_cast<int>(dnt::viewers::to_string(m_image.format).size()),
                  dnt::viewers::to_string(m_image.format).data(), m_image.file_mip_count,
                  static_cast<unsigned>(m_image.average_rgba[0] * 255.0f + 0.5f),
                  static_cast<unsigned>(m_image.average_rgba[1] * 255.0f + 0.5f),
                  static_cast<unsigned>(m_image.average_rgba[2] * 255.0f + 0.5f));
    m_imageInfo = buf;
    m_viewerError.clear();
    return true;
}

bool DntApp::openImageFormat(std::vector<std::uint8_t>& bytes) {
    const dnt::viewers::ImageDecodeResult res =
        dnt::viewers::decode_image(std::span<const std::uint8_t>(bytes.data(), bytes.size()));
    if (!res.ok) {
        m_viewerError = res.error;
        return false;
    }
    m_image = dnt::viewers::DdsImage{};
    m_image.width = res.width;
    m_image.height = res.height;
    m_image.format = dnt::viewers::DdsFormat::UncompressedRgba;
    m_image.mip_count = 1;
    m_image.file_mip_count = res.file_mip_count;
    m_image.average_rgba = res.average_rgba;
    m_image.mips.push_back({res.width, res.height, res.rgba});
    if (!uploadImageTexture()) {
        m_viewerError = "DX11 texture upload failed";
        return false;
    }
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%u x %u  |  %.*s  |  avg #%02X%02X%02X", m_image.width, m_image.height,
                  static_cast<int>(dnt::viewers::to_string(res.format).size()),
                  dnt::viewers::to_string(res.format).data(),
                  static_cast<unsigned>(m_image.average_rgba[0] * 255.0f + 0.5f),
                  static_cast<unsigned>(m_image.average_rgba[1] * 255.0f + 0.5f),
                  static_cast<unsigned>(m_image.average_rgba[2] * 255.0f + 0.5f));
    m_imageInfo = buf;
    m_viewerError.clear();
    return true;
}

bool DntApp::uploadImageTexture() {
    releaseImageTexture();
    if (m_device && !m_image.mips.empty()) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = m_image.width;
        desc.Height = m_image.height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd{};
        sd.pSysMem = m_image.rgba().data();
        sd.SysMemPitch = m_image.width * 4;
        if (SUCCEEDED(m_device->CreateTexture2D(&desc, &sd, &m_tex))) {
            D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
            srvd.Format = desc.Format;
            srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            srvd.Texture2D.MipLevels = 1;
            if (FAILED(m_device->CreateShaderResourceView(m_tex, &srvd, &m_srv))) {
                m_srv = nullptr;
            }
        } else {
            m_tex = nullptr;
        }
    }
    if (!m_device) return true; // drawImageView displays the "DX11 device unavailable" hint
    return m_tex != nullptr && m_srv != nullptr;
}

void DntApp::drawImageView() {
    dntui::push_ui_font();
    ImGui::TextUnformatted(m_imageInfo.c_str());
    dntui::pop_font();
    ImVec2 avail = ImGui::GetContentRegionAvail();
    if (!m_srv || m_image.width == 0 || m_image.height == 0) {
        ImGui::TextDisabled("No texture (DX11 device unavailable or decode failed)");
        return;
    }
    if (avail.x < 16 || avail.y < 16) return;
    const float sx = avail.x / static_cast<float>(m_image.width);
    const float sy = avail.y / static_cast<float>(m_image.height);
    float scale = std::min(sx, sy);
    if (scale > 4.0f) scale = 4.0f;
    if (scale <= 0.0f) scale = 1.0f;
    const ImVec2 sz(static_cast<float>(m_image.width) * scale, static_cast<float>(m_image.height) * scale);
    ImGui::Image(static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(m_srv)), sz);
}

// ---------------------------------------------------------------------------
// UI layout viewer (.ui Eternity Engine UI File 0.3)
// ---------------------------------------------------------------------------

namespace {

ImU32 uiArgbToImU32(std::uint32_t argb, float alphaMul = 1.0f) {
    const unsigned a = (argb >> 24) & 0xFFu;
    const unsigned r = (argb >> 16) & 0xFFu;
    const unsigned g = (argb >> 8) & 0xFFu;
    const unsigned b = argb & 0xFFu;
    float af = static_cast<float>(a) * alphaMul;
    if (af < 0.0f) af = 0.0f;
    if (af > 255.0f) af = 255.0f;
    return IM_COL32(static_cast<int>(r), static_cast<int>(g), static_cast<int>(b), static_cast<int>(af + 0.5f));
}

std::string uiTrimStr(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && (s[a] == '\0' || s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == '\0' || s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    std::string out = s.substr(a, b - a);
    for (char& c : out) {
        if (c == '/') c = '\\';
    }
    return out;
}

} // namespace

void DntApp::releaseUiTextures() {
    for (auto& kv : m_uiTextures) {
        if (kv.second.srv) kv.second.srv->Release();
        if (kv.second.tex) kv.second.tex->Release();
    }
    m_uiTextures.clear();
}

const DntApp::UiTextureEntry* DntApp::getUiTexture(const std::string& rawName) {
    const std::string name = uiTrimStr(rawName);
    if (name.empty()) return nullptr;
    const std::string key = lowerAscii(name);
    auto it = m_uiTextures.find(key);
    if (it != m_uiTextures.end()) return it->second.failed ? nullptr : &it->second;

    UiTextureEntry entry;
    EntryRef ref = m_workspace.findAsset(name, m_uiDir);
    if (ref.pak < 0 && !m_uiDir.empty()) ref = m_workspace.findAsset(name, "");
    if (ref.pak < 0) {
        entry.failed = true;
        auto ins = m_uiTextures.emplace(key, entry);
        return nullptr;
    }
    std::vector<std::uint8_t> bytes;
    std::string err;
    if (!m_workspace.read(ref, bytes, &err) ||
        !m_device || !m_context) {
        entry.failed = true;
        m_uiTextures.emplace(key, entry);
        return nullptr;
    }
    dnt::viewers::DdsDecodeOptions opt;
    opt.mip_mode = dnt::viewers::DdsMipMode::FirstOnly;
    opt.compute_average = false;
    dnt::viewers::DdsDecodeResult res = dnt::viewers::decode_dds(std::span<const std::uint8_t>(bytes.data(), bytes.size()), opt);
    if (!res.ok() || !res.image || res.image->mips.empty()) {
        entry.failed = true;
        m_uiTextures.emplace(key, entry);
        return nullptr;
    }
    const dnt::viewers::DdsImage& img = *res.image;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = img.width;
    desc.Height = img.height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd{};
    sd.pSysMem = img.rgba().data();
    sd.SysMemPitch = img.width * 4;
    if (SUCCEEDED(m_device->CreateTexture2D(&desc, &sd, &entry.tex))) {
        D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
        srvd.Format = desc.Format;
        srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvd.Texture2D.MipLevels = 1;
        if (SUCCEEDED(m_device->CreateShaderResourceView(entry.tex, &srvd, &entry.srv))) {
            entry.width = img.width;
            entry.height = img.height;
        } else {
            entry.srv = nullptr;
        }
    } else {
        entry.tex = nullptr;
    }
    if (!entry.srv) {
        if (entry.tex) {
            entry.tex->Release();
            entry.tex = nullptr;
        }
        entry.failed = true;
        m_uiTextures.emplace(key, entry);
        return nullptr;
    }
    auto ins = m_uiTextures.emplace(key, entry);
    return &ins.first->second;
}

bool DntApp::openUi(std::vector<std::uint8_t>& bytes, const std::string& fullPath) {
    dnt::viewers::UiParseResult res =
        dnt::viewers::parse_ui(std::span<const std::uint8_t>(bytes.data(), bytes.size()));
    if (!res.ok()) {
        m_viewerError = res.error;
        return false;
    }
    m_uiDoc = std::move(*res.document);
    ensureUistring();
    const std::size_t slash = fullPath.rfind('\\');
    m_uiDir = slash == std::string::npos ? std::string() : fullPath.substr(0, slash + 1);
    m_uiPreview = true;
    m_uiShowHidden = false;
    m_uiOutlines = false;
    releaseUiTextures();
    m_textView.set_text(dnt::viewers::build_ui_text(*m_uiDoc, m_currentName, &m_uistring));
    const dnt::viewers::UiDocument& doc = *m_uiDoc;
    char buf[320];
    std::snprintf(buf, sizeof(buf), "%zu templates | %zu controls | dialog %.1f x %.1f px | %s / %s",
                  doc.templates.size(), doc.controls.size(),
                  static_cast<double>(doc.dialog.coord.width * dnt::viewers::UI_DESIGN_WIDTH),
                  static_cast<double>(doc.dialog.coord.height * dnt::viewers::UI_DESIGN_HEIGHT),
                  dnt::viewers::to_string(doc.dialog.align_hori), dnt::viewers::to_string(doc.dialog.align_vert));
    m_uiSummary = buf;
    m_viewerError.clear();
    return true;
}

void DntApp::drawUiViewer() {
    DNTOOLS_TRACY_ZONE_N("UI.drawUiViewer");
    if (!m_uiDoc) return;
    const dnt::viewers::UiDocument& doc = *m_uiDoc;

    dntui::push_ui_font();
    if (ImGui::RadioButton("Preview", m_uiPreview)) m_uiPreview = true;
    ImGui::SameLine();
    if (ImGui::RadioButton("Structure", !m_uiPreview)) m_uiPreview = false;
    ImGui::SameLine();
    ImGui::TextDisabled("|  %s", m_uiSummary.c_str());
    if (m_uiPreview) {
        ImGui::SameLine();
        ImGui::Checkbox("Hidden", &m_uiShowHidden);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show controls with initState=1 (hidden when the dialog opens)");
        ImGui::SameLine();
        ImGui::Checkbox("Outlines", &m_uiOutlines);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Draw control bounding boxes");
    }
    dntui::pop_font();
    ImGui::Separator();

    if (!m_uiPreview) {
        m_textView.draw("##ui_structure", ImGui::GetContentRegionAvail());
        return;
    }

    // Design-space bounding box (dialog-relative pixels; 1024x768 design canvas).
    constexpr float W = dnt::viewers::UI_DESIGN_WIDTH;
    constexpr float H = dnt::viewers::UI_DESIGN_HEIGHT;
    float minx = 0.0f, miny = 0.0f, maxx = 0.0f, maxy = 0.0f;
    bool hasBounds = false;
    auto includeRect = [&](float x, float y, float w, float h) {
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || !std::isfinite(h)) return;
        if (w < 0.0f) { x += w; w = -w; }
        if (h < 0.0f) { y += h; h = -h; }
        const float x1 = x + w, y1 = y + h;
        if (!hasBounds) {
            minx = x; miny = y; maxx = x1; maxy = y1;
            hasBounds = true;
        } else {
            minx = std::min(minx, x);
            miny = std::min(miny, y);
            maxx = std::max(maxx, x1);
            maxy = std::max(maxy, y1);
        }
    };
    const float dlgW = doc.dialog.coord.width * W;
    const float dlgH = doc.dialog.coord.height * H;
    if (dlgW > 0.0f && dlgH > 0.0f) includeRect(0.0f, 0.0f, dlgW, dlgH);
    for (const auto& c : doc.controls) {
        includeRect(c.coord.x * W, c.coord.y * H, c.coord.width * W, c.coord.height * H);
    }
    if (!hasBounds) includeRect(0.0f, 0.0f, 100.0f, 100.0f);
    const float boundW = std::max(1.0f, maxx - minx);
    const float boundH = std::max(1.0f, maxy - miny);

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.x < 32.0f || avail.y < 32.0f) return;
    ImGui::BeginChild("##ui_preview", ImVec2(0, 0), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const ImVec2 canvasOrigin = ImGui::GetCursorScreenPos();
    const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
    if (canvasSize.x < 32.0f || canvasSize.y < 32.0f) {
        ImGui::EndChild();
        return;
    }
    ImGui::InvisibleButton("##ui_canvas_hit", canvasSize);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(canvasOrigin, ImVec2(canvasOrigin.x + canvasSize.x, canvasOrigin.y + canvasSize.y), true);
    dl->AddRectFilled(canvasOrigin, ImVec2(canvasOrigin.x + canvasSize.x, canvasOrigin.y + canvasSize.y),
                      IM_COL32(24, 24, 28, 255));

    const float pad = 12.0f;
    float scale = std::min((canvasSize.x - 2.0f * pad) / boundW, (canvasSize.y - 2.0f * pad) / boundH);
    scale = std::clamp(scale, 0.02f, 6.0f);
    const float offX = canvasOrigin.x + (canvasSize.x - boundW * scale) * 0.5f;
    const float offY = canvasOrigin.y + (canvasSize.y - boundH * scale) * 0.5f;
    auto sx = [&](float x) { return offX + (x - minx) * scale; };
    auto sy = [&](float y) { return offY + (y - miny) * scale; };
    auto pt = [&](float x, float y) { return ImVec2(sx(x), sy(y)); };

    auto drawImage = [&](const UiTextureEntry* tex, float x0, float y0, float x1, float y1, float u0, float v0, float u1,
                         float v1, ImU32 col) {
        if (!tex || !tex->srv) return;
        if (x1 <= x0 || y1 <= y0 || u1 <= u0 || v1 <= v0) return;
        dl->AddImage(static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(tex->srv)), pt(x0, y0), pt(x1, y1),
                     ImVec2(u0, v0), ImVec2(u1, v1), col);
    };

    auto stateColor = [](const dnt::viewers::UiColorEx& c, int state, float alphaMul) -> ImU32 {
        if (state < 0 || state >= dnt::viewers::UI_STATE_COUNT) state = 0;
        std::uint32_t col = c.states[static_cast<std::size_t>(state)];
        if ((col >> 24) == 0 && c.current != 0) col = c.current;
        return uiArgbToImU32(col, alphaMul);
    };

    // --- Dialog background (texture with optional 9-slice frame, or flat colour) ------------------
    {
        const dnt::viewers::UiDialogInfo& di = doc.dialog;
        const UiTextureEntry* dtex = getUiTexture(di.dlg_texture_name);
        const ImU32 tint = uiArgbToImU32(di.color);
        const bool hasFrame = di.frame_left > 0 || di.frame_right > 0 || di.frame_top > 0 || di.frame_bottom > 0;
        if (dtex && dtex->srv && dlgW > 0.0f && dlgH > 0.0f) {
            if (hasFrame && dtex->width > 0 && dtex->height > 0) {
                const float tw = static_cast<float>(dtex->width), th = static_cast<float>(dtex->height);
                const float fl = static_cast<float>(di.frame_left) / tw;
                const float ft = static_cast<float>(di.frame_top) / th;
                const float fr = static_cast<float>(di.frame_right) / tw;
                const float fb = static_cast<float>(di.frame_bottom) / th;
                const float mw = 1.0f - fl - fr;
                const float mh = 1.0f - ft - fb;
                if (mw > 0.0f && mh > 0.0f) {
                    const float ux[3] = {0.0f, fl, fl + mw};
                    const float uw[3] = {fl, mw, fr};
                    const float vy[3] = {0.0f, ft, ft + mh};
                    const float vh[3] = {ft, mh, fb};
                    const float dl_ = static_cast<float>(di.frame_left);
                    const float dt_ = static_cast<float>(di.frame_top);
                    const float dr_ = static_cast<float>(di.frame_right);
                    const float db_ = static_cast<float>(di.frame_bottom);
                    const float dx[3] = {0.0f, dl_, dlgW - dr_};
                    const float dw[3] = {dl_, dlgW - dl_ - dr_, dr_};
                    const float dy[3] = {0.0f, dt_, dlgH - db_};
                    const float dh[3] = {dt_, dlgH - dt_ - db_, db_};
                    for (int r = 0; r < 3; ++r) {
                        for (int c = 0; c < 3; ++c) {
                            if (uw[c] <= 0.0f || vh[r] <= 0.0f || dw[c] <= 0.0f || dh[r] <= 0.0f) continue;
                            drawImage(dtex, dx[c], dy[r], dx[c] + dw[c], dy[r] + dh[r], ux[c], vy[r], ux[c] + uw[c],
                                      vy[r] + vh[r], tint);
                        }
                    }
                } else {
                    drawImage(dtex, 0.0f, 0.0f, dlgW, dlgH, 0.0f, 0.0f, 1.0f, 1.0f, tint);
                }
            } else {
                drawImage(dtex, 0.0f, 0.0f, dlgW, dlgH, 0.0f, 0.0f, 1.0f, 1.0f, tint);
            }
        } else if (dlgW > 0.0f && dlgH > 0.0f && ((di.color >> 24) != 0)) {
            dl->AddRectFilled(pt(0.0f, 0.0f), pt(dlgW, dlgH), tint);
        }
    }

    // --- Controls ------------------------------------------------------------------------------
    for (const auto& ctl : doc.controls) {
        const bool hidden = ctl.init_state == 1;
        if (hidden && !m_uiShowHidden) continue;
        const int state = ctl.init_state == 2 ? 1 : 0; // 2 = disabled
        const float alphaMul = hidden ? 0.30f : 1.0f;

        const dnt::viewers::UiTemplate* tpl = dnt::viewers::ui_template_for(doc, ctl);
        const dnt::viewers::UiElement* elem =
            (tpl && !tpl->elements.empty()) ? &tpl->elements[0] : nullptr;

        float rx = ctl.coord.x * W;
        float ry = ctl.coord.y * H;
        float rw = ctl.coord.width * W;
        float rh = ctl.coord.height * H;

        if (m_uiOutlines || (hidden && m_uiShowHidden)) {
            const ImU32 oc = hidden ? IM_COL32(255, 200, 80, 120) : IM_COL32(100, 170, 255, 120);
            dl->AddRect(pt(rx, ry), pt(rx + rw, ry + rh), oc, 0.0f, 0, std::max(1.0f, scale));
        }

        // CheckBox / RadioButton split the control rect into a button/icon rect and a text rect.
        dnt::viewers::UiCoord spriteCoord = ctl.coord;
        dnt::viewers::UiCoord textCoord = ctl.coord;
        dnt::viewers::UiCoord iconCoord{};
        bool hasIcon = false;
        if (ctl.type == dnt::viewers::UiControlType::CheckBox ||
            (ctl.type == dnt::viewers::UiControlType::RadioButton && ctl.prop.icon_index <= 0)) {
            const int al = ctl.prop.align;
            const float btnW = ctl.coord.height * 0.75f;
            if (al == 0) {
                spriteCoord.width = btnW;
                textCoord.x = ctl.coord.x + btnW + ctl.prop.space;
                textCoord.width = ctl.coord.width - (btnW + ctl.prop.space);
            } else if (al == 1) {
                textCoord = ctl.coord;
            } else if (al == 2) {
                spriteCoord.x = ctl.coord.x + ctl.coord.width - btnW;
                spriteCoord.width = btnW;
                textCoord.x = ctl.coord.x;
                textCoord.width = ctl.coord.width - (btnW + ctl.prop.space);
            }
        } else if (ctl.type == dnt::viewers::UiControlType::RadioButton && ctl.prop.icon_index > 0 && tpl &&
                   ctl.prop.icon_index < static_cast<std::int32_t>(tpl->elements.size())) {
            const dnt::viewers::UiElement& ie = tpl->elements[static_cast<std::size_t>(ctl.prop.icon_index)];
            iconCoord.x = ctl.coord.x + (ctl.coord.width - ie.texture_width) * 0.5f;
            iconCoord.y = ctl.coord.y + ctl.coord.height - ie.texture_height - 0.008f;
            iconCoord.width = ie.texture_width;
            iconCoord.height = ie.texture_height;
            hasIcon = true;
            textCoord.x = iconCoord.x + iconCoord.width;
            textCoord.y = iconCoord.y;
            textCoord.width = ctl.coord.width - iconCoord.width - 0.01f;
            textCoord.height = ctl.coord.height;
        }

        auto elementSprite = [&](const dnt::viewers::UiElement& e, const dnt::viewers::UiCoord& c) {
            const bool useTplTex = tpl && tpl->exist_template_texture &&
                                   (e.template_uv.width != 0.0f || e.template_uv.height != 0.0f);
            const dnt::viewers::UiCoord& uv = useTplTex ? e.template_uv : e.uv;
            if (uv.width == 0.0f || uv.height == 0.0f) return;
            const UiTextureEntry* tex = nullptr;
            if (useTplTex) {
                tex = getUiTexture("UIT_" + tpl->name + ".dds");
            } else {
                tex = getUiTexture(doc.dialog.ui_texture_name);
            }
            if (!tex || !tex->srv) return;
            const ImU32 tint = stateColor(e.texture_color, state, alphaMul);
            if ((tint >> 24) == 0) return;

            const float x0 = c.x * W, y0 = c.y * H, cw = c.width * W, ch = c.height * H;
            const bool isStaticFrame = ctl.type == dnt::viewers::UiControlType::Static &&
                                       (ctl.prop.frame_left > 0 || ctl.prop.frame_top > 0 ||
                                        ctl.prop.frame_right > 0 || ctl.prop.frame_bottom > 0);
            const bool varWidth = (ctl.type == dnt::viewers::UiControlType::Button && ctl.prop.variable_width) ||
                                  (ctl.type == dnt::viewers::UiControlType::RadioButton &&
                                   ctl.prop.variable_width_length > 0.0f);

            if (isStaticFrame && tex->width > 0 && tex->height > 0) {
                const float tw = static_cast<float>(tex->width), th = static_cast<float>(tex->height);
                const float fl = static_cast<float>(ctl.prop.frame_left) / tw;
                const float ft = static_cast<float>(ctl.prop.frame_top) / th;
                const float fr = static_cast<float>(ctl.prop.frame_right) / tw;
                const float fb = static_cast<float>(ctl.prop.frame_bottom) / th;
                float mw = 0.0f, mh = 0.0f;
                if (e.texture_width > 0.0f && e.texture_height > 0.0f) {
                    mw = ((e.texture_width * W) / tw) - (fl + fr);
                    mh = ((e.texture_height * H) / th) - (ft + fb);
                } else {
                    mw = (c.width / tw) - (fl + fr);
                    mh = (c.height / th) - (ft + fb);
                }
                if (mw > 0.0f && mh > 0.0f) {
                    const float ux[3] = {uv.x, uv.x + fl, uv.x + fl + mw};
                    const float uw[3] = {fl, mw, fr};
                    const float vy[3] = {uv.y, uv.y + ft, uv.y + ft + mh};
                    const float vh[3] = {ft, mh, fb};
                    const float dx[3] = {x0, x0 + static_cast<float>(ctl.prop.frame_left),
                                         x0 + cw - static_cast<float>(ctl.prop.frame_right)};
                    const float dw[3] = {static_cast<float>(ctl.prop.frame_left),
                                         cw - static_cast<float>(ctl.prop.frame_left + ctl.prop.frame_right),
                                         static_cast<float>(ctl.prop.frame_right)};
                    const float dy[3] = {y0, y0 + static_cast<float>(ctl.prop.frame_top),
                                         y0 + ch - static_cast<float>(ctl.prop.frame_bottom)};
                    const float dh[3] = {static_cast<float>(ctl.prop.frame_top),
                                         ch - static_cast<float>(ctl.prop.frame_top + ctl.prop.frame_bottom),
                                         static_cast<float>(ctl.prop.frame_bottom)};
                    for (int r = 0; r < 3; ++r) {
                        for (int col = 0; col < 3; ++col) {
                            if (uw[col] <= 0.0f || vh[r] <= 0.0f || dw[col] <= 0.0f || dh[r] <= 0.0f) continue;
                            drawImage(tex, dx[col], dy[r], dx[col] + dw[col], dy[r] + dh[r], ux[col], vy[r],
                                      ux[col] + uw[col], vy[r] + vh[r], tint);
                        }
                    }
                    return;
                }
            }
            if (varWidth && tex->width > 0 && c.width > 0.0f) {
                const float len = ctl.prop.variable_width_length;
                const float mid = c.width - 2.0f * len;
                if (len > 0.0f && mid >= 0.0f) {
                    const float baseU = len * W / static_cast<float>(tex->width);
                    if (uv.width > 2.0f * baseU) {
                        drawImage(tex, x0, y0, x0 + len * W, y0 + ch, uv.x, uv.y, uv.x + baseU, uv.y + uv.height, tint);
                        drawImage(tex, x0 + len * W, y0, x0 + (len + mid) * W, y0 + ch, uv.x + baseU, uv.y,
                                  uv.x + uv.width - baseU, uv.y + uv.height, tint);
                        drawImage(tex, x0 + (len + mid) * W, y0, x0 + cw, y0 + ch, uv.x + uv.width - baseU, uv.y,
                                  uv.x + uv.width, uv.y + uv.height, tint);
                        return;
                    }
                }
            }
            drawImage(tex, x0, y0, x0 + cw, y0 + ch, uv.x, uv.y, uv.x + uv.width, uv.y + uv.height, tint);
        };

        if (elem) {
            if (ctl.type == dnt::viewers::UiControlType::TextureControl && !ctl.prop.texture_file.empty()) {
                const UiTextureEntry* pt = getUiTexture(ctl.prop.texture_file);
                if (pt && pt->srv) {
                    const ImU32 tint = stateColor(elem->texture_color, state, alphaMul);
                    drawImage(pt, spriteCoord.x * W, spriteCoord.y * H, (spriteCoord.x + spriteCoord.width) * W,
                              (spriteCoord.y + spriteCoord.height) * H, 0.0f, 0.0f, 1.0f, 1.0f, tint);
                }
            }
            elementSprite(*elem, spriteCoord);
        }
        if (hasIcon && tpl && ctl.prop.icon_index < static_cast<std::int32_t>(tpl->elements.size())) {
            elementSprite(tpl->elements[static_cast<std::size_t>(ctl.prop.icon_index)], iconCoord);
        }

        // --- Text (uistring.xml category 1 message ids) ------------------------------------------
        const std::string text = dnt::viewers::ui_resolve_text(ctl, &m_uistring);
        if (!text.empty() && elem) {
            std::uint32_t colorArgb = elem->font_color.states[static_cast<std::size_t>(state)];
            std::uint32_t shadowArgb = elem->shadow_font_color.states[static_cast<std::size_t>(state)];
            std::uint32_t fmt = elem->font_format;
            bool shadow = elem->shadow_font;
            dnt::viewers::UiCoord tc = textCoord;
            if (ctl.type == dnt::viewers::UiControlType::Static ||
                ctl.type == dnt::viewers::UiControlType::TextureControl) {
                colorArgb = ctl.prop.font_color;
                fmt = ctl.prop.font_format;
                shadow = ctl.prop.shadow_font;
                if (ctl.type == dnt::viewers::UiControlType::Static) shadowArgb = ctl.prop.shadow_font_color;
                tc = ctl.coord;
            }
            tc.x += elem->font_hori_offset;
            tc.y += elem->font_vert_offset;
            const float fx0 = sx(tc.x * W), fy0 = sy(tc.y * H);
            const float fw = tc.width * W * scale, fh = tc.height * H * scale;
            const float fontPx = std::clamp((elem->font_height > 0 ? static_cast<float>(elem->font_height) : 13.0f) * scale,
                                            6.0f, 96.0f);
            const float wrapW = std::max(1.0f, fw);
            ImFont* font = ImGui::GetFont();
            const ImVec2 ts = font->CalcTextSizeA(fontPx, 1e9f, wrapW, text.c_str());
            float tx = fx0;
            if (fmt & 0x0001u) tx = fx0 + (fw - ts.x) * 0.5f;       // DT_CENTER
            else if (fmt & 0x0002u) tx = fx0 + fw - ts.x;           // DT_RIGHT
            float ty = fy0;
            if (fmt & 0x0004u) ty = fy0 + (fh - ts.y) * 0.5f;       // DT_VCENTER
            else if (fmt & 0x0008u) ty = fy0 + fh - ts.y;           // DT_BOTTOM
            if (shadow) {
                dl->AddText(font, fontPx, ImVec2(tx + std::max(1.0f, scale), ty + std::max(1.0f, scale)),
                            uiArgbToImU32(shadowArgb, alphaMul), text.c_str(), nullptr, wrapW);
            }
            dl->AddText(font, fontPx, ImVec2(tx, ty), uiArgbToImU32(colorArgb, alphaMul), text.c_str(), nullptr, wrapW);
        }
    }

    dl->PopClipRect();
    ImGui::EndChild();
}

// ---------------------------------------------------------------------------
// EtWorld viewer (mapdata\Infomation / gridinfo.ini + sector terrain/props)
// ---------------------------------------------------------------------------

void DntApp::enumerateEtWorldGrids(const std::string& worldFolder) {
    m_etWorldGrids.clear();
    const std::string w = dnt::viewers::etworld_normalize_folder(worldFolder);
    if (w.empty()) return;
    const std::string prefix = w + "\\Grid\\";
    const std::string prefixLow = lowerAscii(prefix);
    const auto entries = m_workspace.listPrefix(prefix);
    const std::string suffix = "\\gridinfo.ini";
    for (const auto& kv : entries) {
        const std::string low = lowerAscii(kv.first);
        if (low.size() <= suffix.size() || low.compare(low.size() - suffix.size(), suffix.size(), suffix) != 0) continue;
        if (low.compare(0, prefixLow.size(), prefixLow) != 0) continue;
        const std::string rel = kv.first.substr(prefix.size(), kv.first.size() - prefix.size() - suffix.size());
        if (!rel.empty()) m_etWorldGrids.push_back(rel);
    }
    std::sort(m_etWorldGrids.begin(), m_etWorldGrids.end(), [](const std::string& a, const std::string& b) {
        return lowerAscii(a) < lowerAscii(b);
    });
    m_etWorldGrids.erase(std::unique(m_etWorldGrids.begin(), m_etWorldGrids.end()), m_etWorldGrids.end());
}

bool DntApp::openEtWorld(std::vector<std::uint8_t>&, const std::string& fullPath) {
    m_viewerError.clear();
    const std::string baseLow = lowerAscii(baseNameOf(fullPath));
    std::string worldFolder, gridName;
    if (baseLow == "infomation") {
        const std::size_t slash = fullPath.rfind('\\');
        worldFolder = slash == std::string::npos ? std::string() : fullPath.substr(0, slash);
        enumerateEtWorldGrids(worldFolder);
        if (m_etWorldGrids.empty()) {
            m_viewerError = "no grids (mapdata\\Grid\\*\\GridInfo.ini) found under " + worldFolder;
            return false;
        }
        for (const std::string& g : m_etWorldGrids) {
            if (lowerAscii(g) == "1-1a") {
                gridName = g;
                break;
            }
        }
        if (gridName.empty()) gridName = m_etWorldGrids.front();
    } else {
        if (!dnt::viewers::etworld_split_grid_info_path(fullPath, worldFolder, gridName)) {
            m_viewerError = "not a mapdata\\Grid\\<grid>\\GridInfo.ini path";
            return false;
        }
        enumerateEtWorldGrids(worldFolder);
        if (std::find(m_etWorldGrids.begin(), m_etWorldGrids.end(), gridName) == m_etWorldGrids.end()) {
            m_etWorldGrids.push_back(gridName);
            std::sort(m_etWorldGrids.begin(), m_etWorldGrids.end(), [](const std::string& a, const std::string& b) {
                return lowerAscii(a) < lowerAscii(b);
            });
        }
    }
    m_etWorldPath = fullPath;
    m_etWorldPreview = true;
    m_etWorldGridFilter[0] = 0;
    m_etWorldShowTerrain = true;
    m_etWorldShowProps = true;
    m_etWorldShowWater = true;
    m_etWorldShowRivers = true;
    m_etWorldShowEvents = false;
    m_etWorldShowDecals = false;
    m_etWorldShowNavmesh = false;
    m_etWorldShowTriggers = false;
    m_etWorldAnimateProps = false;
    m_meshGrid = false; // EtWorld map/grid preview: no reference grid by default (mesh/ACT viewers keep it ON)
    return loadEtWorldGrid(gridName);
}

void DntApp::resetEtWorldCamera() {
    dnt::viewers::MeshRenderer::reset_camera(m_meshCam);
    // 30% closer than the previous 175-unit world framing (zoom in by 30%).
    m_meshCam.distance = 122.5f;
    m_meshCam.pitch = -35.0f;
}

bool DntApp::loadEtWorldGrid(const std::string& gridName) {
    if (m_workspace.empty()) {
        m_viewerError = "no PAK loaded";
        return false;
    }
    const std::string baseLow = lowerAscii(baseNameOf(m_etWorldPath));
    std::string worldFolder;
    if (baseLow == "infomation") {
        const std::size_t slash = m_etWorldPath.rfind('\\');
        worldFolder = slash == std::string::npos ? std::string() : m_etWorldPath.substr(0, slash);
    } else {
        std::string g;
        if (!dnt::viewers::etworld_split_grid_info_path(m_etWorldPath, worldFolder, g)) {
            m_viewerError = "cannot determine world folder from " + m_etWorldPath;
            return false;
        }
    }
    dnt::viewers::EtWorldProvider provider = [this](const std::string& path) -> std::vector<std::uint8_t> {
        EntryRef ref = m_workspace.findIgnoreCase(path);
        if (ref.pak < 0) return {};
        std::vector<std::uint8_t> b;
        if (!m_workspace.read(ref, b)) return {};
        return b;
    };
    dnt::viewers::EtWorld world;
    std::string err;
    const auto t0 = std::chrono::steady_clock::now();
    if (!dnt::viewers::load_etworld_grid(worldFolder, gridName, provider, world, &err)) {
        m_viewerError = err;
        return false;
    }
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    m_etWorld = std::move(world);
    m_etWorldGrid = gridName;
    rebuildEtAnimatedProps();
    m_etWorldSceneDirty = true;
    m_etWorldCameraNeedsReset = true;
    m_textView.set_text(dnt::viewers::build_etworld_text(*m_etWorld, gridName));
    m_etWorldSummary = "loading...";
    dntui::app_log().info("EtWorld grid %s: %ux%u sectors, %u x %u units, tile %u (%lld ms, %zu warnings)",
                          gridName.c_str(), m_etWorld->grid.grid_x, m_etWorld->grid.grid_y, m_etWorld->grid.grid_width,
                          m_etWorld->grid.grid_height, m_etWorld->grid.tile_size, ms, m_etWorld->warnings.size());
    return true;
}

void DntApp::ensurePropTable() {
    if (m_propTableAttempted) return;
    m_propTableAttempted = true;
    EntryRef ref{};
    m_workspace.findFile("resource\\ext\\proptable.dnt", ref, nullptr);
    if (ref.pak < 0) {
        dntui::app_log().warn("proptable.dnt not found in loaded PAKs - EtWorld prop classes unknown");
        return;
    }
    std::vector<std::uint8_t> bytes;
    if (!m_workspace.read(ref, bytes)) return;
    auto parsed = dnt::viewers::PropTable::parse(bytes);
    if (!parsed.ok) {
        dntui::app_log().warn("proptable.dnt parse failed: %s", parsed.error.c_str());
        return;
    }
    m_propTable.emplace(std::move(parsed.table));
    dntui::app_log().info("proptable.dnt: %zu unique prop classes loaded", m_propTable->size());
}

void DntApp::rebuildEtAnimatedProps() {
    m_etAnimatedProps.clear();
    m_etAnimatedPropIndex = -1;
    m_etPropPreview = false;
    ensurePropTable();
    if (!m_etWorld || !m_propTable || m_propTable->empty()) return;
    std::unordered_set<std::string> seen;
    for (const auto& sec : m_etWorld->sectors) {
        for (const auto& p : sec.prop_info.props) {
            if (!dnt::viewers::is_act_prop_class(m_propTable->classIdFor(p.name))) continue;
            const dnt::viewers::PropTableRow* row = m_propTable->find(p.name);
            if (!row || (row->aniName.empty() && row->actName.empty())) continue;
            const std::string key = lowerAscii(p.name);
            if (!seen.insert(key).second) continue;
            EtAnimatedPropChoice c;
            c.skin = p.name;
            c.classId = row->classId;
            c.aniName = row->aniName;
            c.actName = row->actName;
            c.defaultAction = row->defaultAction;
            const float* pos = p.position.data();
            c.seed = static_cast<std::uint64_t>(static_cast<std::uint32_t>(p.unique_id)) * 0x9E3779B97F4A7C15ULL ^
                     (static_cast<std::uint64_t>(static_cast<std::uint32_t>(pos[0] * 100.0f)) << 17) ^
                     static_cast<std::uint64_t>(static_cast<std::uint32_t>(pos[2] * 100.0f));
            m_etAnimatedProps.push_back(std::move(c));
        }
    }
    std::sort(m_etAnimatedProps.begin(), m_etAnimatedProps.end(),
              [](const EtAnimatedPropChoice& a, const EtAnimatedPropChoice& b) { return lowerAscii(a.skin) < lowerAscii(b.skin); });
}

// Focuses one proptable-driven ActProp in the shared 3D viewer (ANI + ACT + FX + signal-11 audio),
// replicating CDnWorldActProp::CreateObject (sub_140AF0BB0) with this app's existing mesh/ACT pipeline.
bool DntApp::openEtWorldAnimatedProp(int index) {
    if (index < 0 || index >= static_cast<int>(m_etAnimatedProps.size()) || !m_propTable) return false;
    const EtAnimatedPropChoice& c = m_etAnimatedProps[static_cast<std::size_t>(index)];
    const dnt::viewers::PropTableRow* row = m_propTable->find(c.skin);
    if (!row) return false;
    const auto t0 = std::chrono::steady_clock::now();
    m_effectSystem.set_animation(nullptr, -1);
    m_effectSystem.set_actions({});
    if (m_audioSched) { m_audioSched->pause(); m_audioSched->clear(); }
    m_audio.stop_voices();
    m_meshTexCache.clear();
    m_meshAniChoices.clear();
    m_meshChoice = 0;
    m_meshAnimIndex = -1;
    m_meshFrame = 0.0f;
    m_meshPlaying = true;
    m_viewerWallTimeValid = false;
    m_overrideAction = nullptr;
    m_viewAct.reset();
    m_actLib.reset();
    m_currentActActions.clear();
    m_actPlaybackFrames = 0;
    m_meshActInfo.clear();

    // 1) SKN + sibling MSH (client CreateAniObject loads SKN first, then ANI).
    std::string propDir = "mapdata\\resource\\prop";
    EntryRef skinRef = m_workspace.findAsset(c.skin, propDir);
    std::vector<std::uint8_t> sknBytes;
    dnt::viewers::Skn skn;
    std::string perr;
    bool hasSkn = skinRef.pak >= 0 && m_workspace.read(skinRef, sknBytes) &&
                  dnt::viewers::parse_skn(std::span<const std::uint8_t>(sknBytes.data(), sknBytes.size()), skn, &perr);
    if (const pak::Entry* e = skinRef.pak >= 0 ? m_workspace.entry(skinRef) : nullptr) {
        const std::size_t slash = e->fullPath.rfind('\\');
        if (slash != std::string::npos) propDir = e->fullPath.substr(0, slash + 1);
    }
    std::string mshPath;
    EntryRef mshRef{};
    if (hasSkn) {
        const std::string stem = c.skin.size() > 4 ? c.skin.substr(0, c.skin.size() - 4) : c.skin;
        mshRef = m_workspace.findIgnoreCase(propDir + stem + ".msh");
        if (mshRef.pak < 0) mshRef = m_workspace.findAsset(skn.mshFileName, propDir);
        if (mshRef.pak >= 0) {
            if (const pak::Entry* e = m_workspace.entry(mshRef)) {
                mshPath = e->fullPath;
                std::vector<std::uint8_t> mshBytes;
                dnt::viewers::Msh msh;
                if (m_workspace.read(mshRef, mshBytes) && dnt::viewers::parse_msh(std::span<const std::uint8_t>(mshBytes.data(), mshBytes.size()), msh, &perr)) {
                    m_mesh = std::move(msh);
                    m_meshSkn = std::move(skn);
                    m_meshHasSkn = true;
                    m_meshDir = propDir;
                } else {
                    hasSkn = false;
                }
            }
        } else {
            hasSkn = false;
        }
    }
    if (!hasSkn) {
        m_mesh = dnt::viewers::Msh{};
        m_meshSkn = dnt::viewers::Skn{};
        m_meshHasSkn = false;
        m_meshDir = propDir;
    }

    // 2) _AniName (bare filename or path; missing is non-fatal and yields rest pose).
    if (!row->aniName.empty()) {
        EntryRef aniRef = m_workspace.findAsset(row->aniName, propDir);
        if (aniRef.pak < 0) aniRef = m_workspace.findAsset(row->aniName, "mapdata\\resource\\prop");
        if (aniRef.pak >= 0) {
            std::vector<std::uint8_t> aniBytes;
            dnt::viewers::Ani ani;
            if (const pak::Entry* e = m_workspace.entry(aniRef); e && m_workspace.read(aniRef, aniBytes) &&
                dnt::viewers::parse_ani(std::span<const std::uint8_t>(aniBytes.data(), aniBytes.size()), ani, &perr)) {
                m_meshAniChoices.emplace_back(e->fullPath, std::move(ani));
                m_meshChoice = 0;
            }
        }
    }

    // 3) _ActName (compound text playlists flattened by ActLibrary).
    if (!row->actName.empty()) {
        EntryRef actRef = m_workspace.findAsset(row->actName, propDir);
        if (actRef.pak < 0) actRef = m_workspace.findAsset(row->actName, "mapdata\\resource\\prop");
        if (actRef.pak >= 0) {
            std::vector<std::uint8_t> actBytes;
            if (m_workspace.read(actRef, actBytes)) {
                dnt::viewers::ActLibrary::FileProvider provider = [this, propDir](const std::string& name) -> std::optional<std::vector<std::uint8_t>> {
                    EntryRef r = m_workspace.findAsset(name, propDir);
                    if (r.pak < 0) return std::nullopt;
                    std::vector<std::uint8_t> out;
                    if (!m_workspace.read(r, out)) return std::nullopt;
                    return out;
                };
                dnt::viewers::ActLibrary lib = dnt::viewers::ActLibrary::load_from_bytes(row->actName, std::move(actBytes), propDir, provider);
                if (!lib.empty()) {
                    m_actLib.emplace(std::move(lib));
                    if (!m_actLib->acts().empty()) m_viewAct = m_actLib->acts().front();
                    const auto& acts = m_actLib->actions();
                    const std::string want = dnt::viewers::PropTable::pickDefaultAction(row->defaultAction, c.seed);
                    const dnt::viewers::ActAction* chosen = nullptr;
                    for (const dnt::viewers::ActAction* a : acts) {
                        if (!want.empty() && lowerAscii(a->name) == lowerAscii(want)) { chosen = a; break; }
                    }
                    if (!chosen) {
                        for (const dnt::viewers::ActAction* a : acts) if (!a->signals.empty()) { chosen = a; break; }
                    }
                    if (!chosen && !acts.empty()) chosen = acts.front();
                    if (chosen) {
                        m_overrideAction = chosen;
                        int endFrame = chosen->length;
                        for (const auto& sig : chosen->signals) endFrame = std::max(endFrame, sig.end_frame + 1);
                        m_actPlaybackFrames = std::min(6000, std::max(1, endFrame));
                        // Match action.link_ani_name against the loaded ANI's animation names.
                        if (!m_meshAniChoices.empty()) {
                            const auto& anims = m_meshAniChoices[0].second.animations;
                            const std::string target = lowerAscii(chosen->link_ani_name);
                            for (std::size_t i = 0; i < anims.size(); ++i) {
                                if (!target.empty() && lowerAscii(anims[i].name) == target) {
                                    m_meshAnimIndex = static_cast<int>(i);
                                    break;
                                }
                            }
                            if (m_meshAnimIndex < 0 && !anims.empty()) m_meshAnimIndex = 0;
                        }
                    }
                }
            }
        }
    }

    if (!m_meshRendererInit) {
        m_meshRendererInit = m_meshRenderer.init(m_device, m_context);
        if (!m_meshRendererInit) {
            m_viewerError = "MeshRenderer init failed: " + m_meshRenderer.last_error();
            return false;
        }
    }
    m_meshRenderer.clear_terrain();
    m_meshCam = dnt::viewers::Camera{};
    m_meshCam.distance = 140.0f; // prop assets are smaller than a full character mesh
    m_meshCam.pitch = -25.0f;
    m_meshRenderer.set_background(m_meshBg[0], m_meshBg[1], m_meshBg[2]);
    m_meshRenderer.set_show_grid(m_meshGrid);
    m_meshRenderer.set_wireframe(m_meshWire);
    m_meshRenderer.set_action_effects(&m_effectSystem);
    m_meshRenderer.set_show_effects(m_showEffects);
    reloadMeshScene();
    m_etAnimatedPropIndex = index;
    m_etPropPreview = true;
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    dntui::app_log().info("EtWorld animated prop %s: class %d (%s), ANI '%s', ACT '%s', action '%s', %lld ms",
                          c.skin.c_str(), c.classId, dnt::viewers::to_string(static_cast<dnt::viewers::PropClass>(c.classId)).c_str(),
                          c.aniName.c_str(), c.actName.c_str(), m_overrideAction ? m_overrideAction->name.c_str() : "(none)", ms);
    return true;
}

void DntApp::rebuildEtWorldScene() {
    if (!m_etWorld) return;
    if (!m_meshRendererInit) {
        m_meshRendererInit = m_meshRenderer.init(m_device, m_context);
        if (!m_meshRendererInit) {
            dntui::app_log().error("EtWorld renderer init failed: %s", m_meshRenderer.last_error().c_str());
            return;
        }
    }
    const std::string baseLow = lowerAscii(baseNameOf(m_etWorldPath));
    std::string worldFolder;
    if (baseLow == "infomation") {
        const std::size_t slash = m_etWorldPath.rfind('\\');
        worldFolder = slash == std::string::npos ? std::string() : m_etWorldPath.substr(0, slash);
    } else {
        std::string g;
        dnt::viewers::etworld_split_grid_info_path(m_etWorldPath, worldFolder, g);
    }
    worldFolder = dnt::viewers::etworld_normalize_folder(worldFolder);
    const auto read_path = [this](const std::string& path) -> std::vector<std::uint8_t> {
        EntryRef ref = m_workspace.findIgnoreCase(path);
        if (ref.pak < 0) return {};
        std::vector<std::uint8_t> b;
        if (!m_workspace.read(ref, b)) return {};
        return b;
    };
    const auto resolve_asset = [this](const std::string& name, const std::string& prefer_dir) -> std::string {
        std::string clean = name;
        while (!clean.empty() && (clean.back() == ' ' || clean.back() == '\t' || clean.back() == '\r' || clean.back() == '\n')) {
            clean.pop_back();
        }
        for (char& c : clean) {
            if (c == '/') c = '\\';
        }
        if (clean.empty()) return {};
        if (!prefer_dir.empty()) {
            const std::string exact = dnt::viewers::etworld_normalize_folder(prefer_dir) + "\\" + clean;
            EntryRef ref = m_workspace.findIgnoreCase(exact);
            if (ref.pak >= 0) {
                if (const pak::Entry* e = m_workspace.entry(ref)) return e->fullPath;
            }
        }
        const EntryRef ref = m_workspace.findAsset(clean, prefer_dir);
        if (ref.pak >= 0) {
            if (const pak::Entry* e = m_workspace.entry(ref)) return e->fullPath;
        }
        return {};
    };
    dnt::viewers::EtWorldSceneOptions opts;
    opts.terrain = m_etWorldShowTerrain;
    opts.props = m_etWorldShowProps;
    opts.water = m_etWorldShowWater;
    opts.show_rivers = m_etWorldShowRivers;
    opts.show_event_areas = m_etWorldShowEvents;
    opts.show_decals = m_etWorldShowDecals;
    opts.show_navmesh = m_etWorldShowNavmesh;
    opts.show_triggers = m_etWorldShowTriggers;
    opts.animate_props = m_etWorldAnimateProps && !m_etPropPreview;
    opts.prop_table = m_propTable ? &*m_propTable : nullptr;
    dnt::viewers::EtWorldScene scene;
    std::string err;
    const auto t0 = std::chrono::steady_clock::now();
    if (!dnt::viewers::build_etworld_scene(*m_etWorld, opts, read_path, resolve_asset, scene, &err)) {
        dntui::app_log().error("EtWorld scene build failed: %s", err.c_str());
        return;
    }
    m_etWorldScene = std::move(scene);
    const auto texProvider = [this](const std::string& raw) -> std::vector<std::uint8_t> {
        std::string name = raw;
        while (!name.empty() && (name.back() == ' ' || name.back() == '\t' || name.back() == '\r' || name.back() == '\n')) {
            name.pop_back();
        }
        const std::string key = lowerAscii(name);
        auto it = m_etWorldScene.textures.find(key);
        if (it != m_etWorldScene.textures.end()) return it->second;
        return {};
    };
    if (!m_meshRenderer.set_scene(&m_etWorldScene.msh, &m_etWorldScene.skn, nullptr, -1, texProvider)) {
        dntui::app_log().error("EtWorld renderer scene failed: %s", m_meshRenderer.last_error().c_str());
    }
    if (!m_meshRenderer.set_terrain(m_etWorldScene.terrain, texProvider)) {
        dntui::app_log().error("EtWorld renderer terrain failed: %s", m_meshRenderer.last_error().c_str());
    }
    if (!m_etWorldScene.dynamic_slots.empty()) {
        std::vector<int> indices;
        indices.reserve(m_etWorldScene.dynamic_slots.size());
        for (const auto& slot : m_etWorldScene.dynamic_slots) indices.push_back(slot.mesh_index);
        m_meshRenderer.set_dynamic_meshes(indices);
        dnt::viewers::update_etworld_animated(m_etWorldScene, 0.0f);
        for (const auto& slot : m_etWorldScene.dynamic_slots) {
            m_meshRenderer.update_dynamic_mesh(slot.mesh_index, slot.vertex_offset, slot.vertex_count, slot.vertices.data());
        }
        m_etWorldAnimStart = std::chrono::steady_clock::now();
    }
    // MeshRenderer copies the scene and uploads terrain/textures synchronously; release the CPU
    // staging copies so large maps (sainthaven: 1,478 props, 256 terrain blocks) don't keep both.
    m_etWorldScene.msh = dnt::viewers::Msh{};
    m_etWorldScene.skn = dnt::viewers::Skn{};
    std::vector<dnt::viewers::TerrainBatch>().swap(m_etWorldScene.terrain);
    std::unordered_map<std::string, std::vector<std::uint8_t>>().swap(m_etWorldScene.textures);
    m_meshRenderer.set_wireframe(m_meshWire);
    m_meshRenderer.set_show_grid(m_meshGrid);
    m_meshRenderer.set_background(m_meshBg[0], m_meshBg[1], m_meshBg[2]);
    if (m_etWorldCameraNeedsReset) {
        resetEtWorldCamera();
        m_etWorldCameraNeedsReset = false;
    }
    m_etWorldSceneDirty = false;
    const auto& st = m_etWorldScene.stats;
    char buf[512];
    std::snprintf(buf, sizeof(buf),
                  "%s | %ux%u sectors, %u x %u units | terrain %d blocks / %d tris | props %d/%d (missing %d, failed %d) | water %d (+%d rivers, %d quads) | textures %d/%d",
                  m_etWorldGrid.c_str(), m_etWorld->grid.grid_x, m_etWorld->grid.grid_y, m_etWorld->grid.grid_width,
                  m_etWorld->grid.grid_height, st.terrain_blocks, st.terrain_triangles, st.props_loaded, st.props_total,
                  st.props_missing_asset, st.props_failed, st.water_planes, st.river_count, st.river_quads,
                  st.textures_resolved, st.textures_resolved + st.textures_missing);
    if (st.event_area_overlays || st.trigger_boxes || st.decal_overlays || st.navmesh_cells || st.props_animated_loaded) {
        char extra[256];
        std::snprintf(extra, sizeof(extra), " | overlays: events %d, triggers %d (%d refs), decals %d, navmesh %d cells | animated props %d/%d (%d skins)",
                      st.event_area_overlays, st.trigger_boxes, st.trigger_refs_matched, st.decal_overlays,
                      st.navmesh_cells, st.props_animated_loaded, st.props_animated, st.animated_prop_skins);
        std::strncat(buf, extra, sizeof(buf) - std::strlen(buf) - 1);
    }
    m_etWorldSummary = buf;
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    dntui::app_log().info("EtWorld scene: %d terrain blocks (%d verts), %d/%d props (animated %d/%d, %d skins), water %d (+%d rivers), alpha %d, overlays %d/%d/%d/%d, textures %d/%d, %lld ms",
                          st.terrain_blocks, st.terrain_vertices, st.props_loaded, st.props_total,
                          st.props_animated_loaded, st.props_animated, st.animated_prop_skins,
                          st.water_planes, st.river_count, st.water_alpha_textures, st.event_area_overlays,
                          st.trigger_boxes, st.decal_overlays, st.navmesh_cells,
                          st.textures_resolved, st.textures_resolved + st.textures_missing, ms);
}

void DntApp::drawEtWorldCanvas() {
    if (!m_meshRendererInit) {
        ImGui::TextUnformatted("DX11 mesh renderer unavailable");
        return;
    }
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const int w = std::max(64, static_cast<int>(avail.x));
    const int h = std::max(64, static_cast<int>(avail.y));
    if (!m_meshRenderer.resize(w, h)) {
        ImGui::TextUnformatted(("MeshRenderer resize failed: " + m_meshRenderer.last_error()).c_str());
        return;
    }
    if (!m_etWorldScene.dynamic_slots.empty() && m_etWorldAnimateProps) {
        const float frame60 = static_cast<float>(
            std::chrono::duration<double>(std::chrono::steady_clock::now() - m_etWorldAnimStart).count() * 60.0);
        if (dnt::viewers::update_etworld_animated(m_etWorldScene, frame60)) {
            for (const auto& slot : m_etWorldScene.dynamic_slots) {
                m_meshRenderer.update_dynamic_mesh(slot.mesh_index, slot.vertex_offset, slot.vertex_count, slot.vertices.data());
            }
        }
    }
    m_meshRenderer.set_wireframe(m_meshWire);
    m_meshRenderer.set_show_grid(m_meshGrid);
    m_meshRenderer.set_background(m_meshBg[0], m_meshBg[1], m_meshBg[2]);
    m_meshRenderer.render(m_meshCam);

    const auto wallNow = std::chrono::steady_clock::now();
    double wallDelta = 0.0;
    if (m_viewerWallTimeValid) wallDelta = std::chrono::duration<double>(wallNow - m_viewerLastWallTime).count();
    m_viewerLastWallTime = wallNow;
    m_viewerWallTimeValid = true;
    if (!(wallDelta > 0.0)) wallDelta = 0.0;

    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 sz(static_cast<float>(w), static_cast<float>(h));
    ImGui::GetWindowDrawList()->AddImage(
        static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(m_meshRenderer.color_srv())), p,
        ImVec2(p.x + sz.x, p.y + sz.y));
    ImGui::SetCursorScreenPos(p);
    ImGui::InvisibleButton("##etworld_canvas", sz,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    ImGuiIO& io = ImGui::GetIO();
    const bool canvasHovered = ImGui::IsItemHovered();
    const bool canvasActive = ImGui::IsItemActive();
    if (canvasHovered && io.MouseWheel != 0.0f) dnt::viewers::MeshRenderer::zoom_camera(m_meshCam, io.MouseWheel);
    if (canvasActive) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
            dnt::viewers::MeshRenderer::look_camera(m_meshCam, io.MouseDelta.x, io.MouseDelta.y);
        } else if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            dnt::viewers::MeshRenderer::orbit_camera(m_meshCam, io.MouseDelta.x, io.MouseDelta.y);
        } else if (ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
            dnt::viewers::MeshRenderer::pan_camera(m_meshCam, io.MouseDelta.x, io.MouseDelta.y);
        }
    }
    const bool popupOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    if ((canvasHovered || canvasActive) && !io.WantTextInput && !popupOpen) {
        float fwd = 0.0f, right = 0.0f, up = 0.0f;
        if (ImGui::IsKeyDown(ImGuiKey_W)) fwd += 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_S)) fwd -= 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_D)) right += 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_A)) right -= 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_E) || ImGui::IsKeyDown(ImGuiKey_Space)) up += 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_Q) || ImGui::IsKeyDown(ImGuiKey_LeftCtrl)) up -= 1.0f;
        if (ImGui::IsKeyPressed(ImGuiKey_F, false)) resetEtWorldCamera();
        if (fwd != 0.0f || right != 0.0f || up != 0.0f) {
            const float moveDt = static_cast<float>(std::min(wallDelta, 0.25));
            const float speed = 60.0f * moveDt * (io.KeyShift ? 3.0f : 1.0f);
            dnt::viewers::MeshRenderer::move_camera(m_meshCam, fwd, right, up, speed);
        }
    }
    if (!m_meshRenderer.last_error().empty()) ImGui::TextUnformatted(m_meshRenderer.last_error().c_str());
}

void DntApp::drawEtWorldViewer() {
    DNTOOLS_TRACY_ZONE_N("UI.drawEtWorldViewer");
    if (!m_etWorld) return;
    dntui::push_ui_font();
    if (ImGui::RadioButton("Preview", m_etWorldPreview)) {
        m_etWorldPreview = true;
        m_etWorldSceneDirty = true;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("Structure", !m_etWorldPreview)) m_etWorldPreview = false;
    ImGui::SameLine();
    ImGui::TextDisabled("| Grid");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(240.0f);
    if (ImGui::BeginCombo("##etworld_grid_combo", m_etWorldGrid.c_str())) {
        ImGui::InputTextWithHint("##etworld_grid_filter", "Filter grids...", m_etWorldGridFilter, sizeof(m_etWorldGridFilter));
        if (ImGui::SmallButton("Clear filter")) m_etWorldGridFilter[0] = 0;
        ImGui::SameLine();
        ImGui::TextDisabled("%zu grids", m_etWorldGrids.size());
        ImGui::BeginChild("##etworld_grid_list", ImVec2(320.0f, 320.0f), false);
        const std::string filter = lowerAscii(m_etWorldGridFilter);
        std::string pick;
        for (const std::string& g : m_etWorldGrids) {
            if (!filter.empty() && lowerAscii(g).find(filter) == std::string::npos) continue;
            const bool sel = (g == m_etWorldGrid);
            if (ImGui::Selectable(g.c_str(), sel)) pick = g;
            if (sel) ImGui::SetItemDefaultFocus();
        }
        if (!pick.empty()) {
            if (loadEtWorldGrid(pick)) ImGui::CloseCurrentPopup();
        }
        ImGui::EndChild();
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Grid under mapdata\\Grid (select Infomation or a GridInfo.ini file)");
    if (m_etWorldPreview) {
        // Map controls are hidden in single-prop preview: draw3DControlsRow() provides
        // Wire/Grid/Reset view/BG there, so drawing both would create duplicate ImGui IDs.
        if (!m_etPropPreview) {
        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();
        if (ImGui::Checkbox("Terrain", &m_etWorldShowTerrain)) m_etWorldSceneDirty = true;
        ImGui::SameLine();
        if (ImGui::Checkbox("Props", &m_etWorldShowProps)) m_etWorldSceneDirty = true;
        ImGui::SameLine();
        if (ImGui::Checkbox("Water", &m_etWorldShowWater)) m_etWorldSceneDirty = true;
        ImGui::SameLine();
        ImGui::Checkbox("Wire", &m_meshWire);
        ImGui::SameLine();
        ImGui::Checkbox("Grid", &m_meshGrid);
        ImGui::SameLine();
        if (ImGui::Button("Reset view")) resetEtWorldCamera();
        ImGui::SameLine();
        ImGui::SetNextItemWidth(100.0f);
        ImGui::ColorEdit3("BG", m_meshBg, ImGuiColorEditFlags_NoInputs);
        if (ImGui::Checkbox("Rivers", &m_etWorldShowRivers)) m_etWorldSceneDirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Water river strips from Water.ini (WATE v1)");
        ImGui::SameLine();
        if (ImGui::Checkbox("Event Areas", &m_etWorldShowEvents)) m_etWorldSceneDirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Low-alpha spatial boxes for EventAreaInfo regions, colored by control id");
        ImGui::SameLine();
        if (ImGui::Checkbox("Decals", &m_etWorldShowDecals)) m_etWorldSceneDirty = true;
        ImGui::SameLine();
        if (ImGui::Checkbox("Navmesh", &m_etWorldShowNavmesh)) m_etWorldSceneDirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Faint navigation.ini triangle overlay");
        ImGui::SameLine();
        if (ImGui::Checkbox("Triggers", &m_etWorldShowTriggers)) m_etWorldSceneDirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Trigger hitboxes associated with EventArea/Trigger.ini regions");
        if (!m_etPropPreview) {
            ImGui::SameLine();
            if (ImGui::Checkbox("Animate props", &m_etWorldAnimateProps)) m_etWorldSceneDirty = true;
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Animate all proptable.dnt ActProp instances in the world at 60 fps (CPU skinning)");
            }
        }
        }
        if (!m_etAnimatedProps.empty()) {
            int pendingProp = -2; // -2 = none, -1 = back to map, >=0 = prop choice
            std::string propLabel = "Animate prop (" + std::to_string(m_etAnimatedProps.size()) + ")...";
            if (m_etPropPreview && m_etAnimatedPropIndex >= 0 &&
                m_etAnimatedPropIndex < static_cast<int>(m_etAnimatedProps.size())) {
                propLabel = m_etAnimatedProps[static_cast<std::size_t>(m_etAnimatedPropIndex)].skin;
            }
            if (!m_etPropPreview) ImGui::SameLine();
            ImGui::SetNextItemWidth(260.0f);
            if (ImGui::BeginCombo("##etworld_anim_prop", propLabel.c_str())) {
                if (ImGui::Selectable("<< Back to full map", !m_etPropPreview)) pendingProp = -1;
                for (std::size_t i = 0; i < m_etAnimatedProps.size(); ++i) {
                    const auto& c = m_etAnimatedProps[i];
                    const std::string item = c.skin + "  [class " + std::to_string(c.classId) + "]";
                    if (ImGui::Selectable(item.c_str(), m_etPropPreview && static_cast<int>(i) == m_etAnimatedPropIndex)) {
                        pendingProp = static_cast<int>(i);
                    }
                }
                ImGui::EndCombo();
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Preview one proptable.dnt ActProp with its ANI + ACT actions, FX and audio");
            }
            if (pendingProp == -1) {
                m_etPropPreview = false;
                m_etAnimatedPropIndex = -1;
                m_overrideAction = nullptr;
                m_viewAct.reset();
                m_actLib.reset();
                m_currentActActions.clear();
                m_effectSystem.set_animation(nullptr, -1);
                m_effectSystem.set_actions({});
                if (m_audioSched) { m_audioSched->pause(); m_audioSched->clear(); }
                m_audio.stop_voices();
                m_etWorldSceneDirty = true;
                if (m_meshRendererInit) m_meshRenderer.set_action_effects(nullptr);
            } else if (pendingProp >= 0) {
                if (!openEtWorldAnimatedProp(pendingProp)) {
                    dntui::app_log().warn("Animated prop preview failed for %s", m_etAnimatedProps[static_cast<std::size_t>(pendingProp)].skin.c_str());
                }
            }
        }
    }
    dntui::pop_font();
    if (!m_etWorldSummary.empty()) {
        dntui::push_ui_font();
        ImGui::TextWrapped("%s", m_etWorldSummary.c_str());
        dntui::pop_font();
    }
    ImGui::Separator();

    if (!m_etWorldPreview) {
        m_textView.draw("##etworld_structure", ImGui::GetContentRegionAvail());
        return;
    }
    if (m_etPropPreview) {
        dntui::push_mono_font();
        ImGui::TextUnformatted(m_meshInfo.c_str());
        dntui::pop_font();
        draw3DControlsRow();
        draw3DCanvas(playbackFrameCount());
        return;
    }
    if (m_etWorldSceneDirty) rebuildEtWorldScene();
    drawEtWorldCanvas();
}

// ---------------------------------------------------------------------------
// 3D mesh viewer (MSH + sibling SKN / ANI)
// ---------------------------------------------------------------------------

bool DntApp::openMsh(std::vector<std::uint8_t>& bytes, const std::string& fullPath) {
    if (!m_device || !m_context) {
        m_viewerError = "DX11 device/context unavailable";
        return false;
    }
    std::string perr;
    dnt::viewers::Msh msh;
    if (!dnt::viewers::parse_msh(std::span<const std::uint8_t>(bytes.data(), bytes.size()), msh, &perr)) {
        m_viewerError = "MSH parse error: " + perr;
        return false;
    }
    m_effectSystem.set_animation(nullptr, -1);
    m_effectSystem.set_actions({});
    if (m_audioSched) {
        m_audioSched->pause();
        m_audioSched->clear();
    }
    m_audio.stop_voices();
    m_mesh = std::move(msh);
    m_meshSkn = dnt::viewers::Skn{};
    m_meshHasSkn = false;
    m_meshAniChoices.clear();
    m_meshChoice = 0;
    m_meshAnimIndex = -1;
    m_meshFrame = 0.0f;
    m_meshPlaying = true;
    m_meshWire = false;
    m_meshGrid = true;
    m_meshTexCache.clear();

    const std::size_t slash = fullPath.rfind('\\');
    const std::string dir = slash == std::string::npos ? std::string() : fullPath.substr(0, slash + 1);
    const std::string base = baseNameOf(fullPath);
    const std::size_t dot = base.rfind('.');
    const std::string stem = dot == std::string::npos ? base : base.substr(0, dot);
    m_meshDir = dir;
    m_effectSystem.set_base_dir(dir);

    // Sibling SKN (same folder, same stem).
    {
        const EntryRef sknRef = m_workspace.findIgnoreCase(dir + stem + ".skn");
        if (sknRef.pak >= 0) {
            std::vector<std::uint8_t> sb;
            std::string e;
            if (m_workspace.read(sknRef, sb, &e) &&
                dnt::viewers::parse_skn(std::span<const std::uint8_t>(sb.data(), sb.size()), m_meshSkn, &e)) {
                m_meshHasSkn = true;
            } else {
                dntui::app_log().warn("Sibling SKN %s%s.skn could not be loaded: %s", dir.c_str(), stem.c_str(), e.c_str());
            }
        }
    }

    // Sibling ANI / compound playlist.
    auto loadAniEntry = [this, &dir](const EntryRef& ref, const std::string& label) {
        std::vector<std::uint8_t> ab;
        std::string e;
        if (!m_workspace.read(ref, ab, &e)) return;
        dnt::viewers::Ani a;
        if (!dnt::viewers::parse_ani(std::span<const std::uint8_t>(ab.data(), ab.size()), a, &e)) return;
        if (a.compound) {
            for (const std::string& rawChild : a.childAnis) {
                const std::string child = trimCopy(rawChild);
                if (child.empty()) continue;
                EntryRef cr = m_workspace.findAsset(child, dir);
                if (cr.pak < 0) continue;
                std::vector<std::uint8_t> cb;
                if (!m_workspace.read(cr, cb)) continue;
                dnt::viewers::Ani ca;
                if (dnt::viewers::parse_ani(std::span<const std::uint8_t>(cb.data(), cb.size()), ca, &e) && !ca.compound) {
                    m_meshAniChoices.emplace_back(child, std::move(ca));
                }
            }
        } else {
            m_meshAniChoices.emplace_back(label, std::move(a));
        }
    };
    {
        const EntryRef aniRef = m_workspace.findIgnoreCase(dir + stem + ".ani");
        if (aniRef.pak >= 0) {
            loadAniEntry(aniRef, stem + ".ani");
        } else {
            EntryRef fallback;
            if (m_workspace.findFile(stem + ".ani", fallback)) loadAniEntry(fallback, stem + ".ani");
        }
    }

    // Sibling ACT library (same folder + stem, compound playlists resolved through the workspace).
    m_actLib.reset();
    m_currentActActions.clear();
    {
        EntryRef actRef = m_workspace.findIgnoreCase(dir + stem + ".act");
        if (actRef.pak < 0) {
            EntryRef fallback;
            if (m_workspace.findFile(stem + ".act", fallback)) actRef = fallback;
        }
        if (actRef.pak >= 0) {
            std::vector<std::uint8_t> ab;
            std::string e;
            if (m_workspace.read(actRef, ab, &e)) {
                dnt::viewers::ActLibrary::FileProvider provider = [this, dir](const std::string& name) -> std::optional<std::vector<std::uint8_t>> {
                    const EntryRef ref = m_workspace.findAsset(name, dir);
                    if (ref.pak < 0) return std::nullopt;
                    std::vector<std::uint8_t> out;
                    if (!m_workspace.read(ref, out)) return std::nullopt;
                    return out;
                };
                dnt::viewers::ActLibrary lib = dnt::viewers::ActLibrary::load_from_bytes(stem + ".act", std::move(ab), dir, provider);
                if (!lib.empty() || !lib.errors().empty()) {
                    m_actLib.emplace(std::move(lib));
                    dntui::app_log().info("ACT %s: %zu file(s), %zu action(s)%s", m_currentName.c_str(),
                                          m_actLib->loaded_files().size(), m_actLib->action_count(),
                                          m_actLib->errors().empty() ? "" : " (some files failed)");
                }
            }
        }
    }

    if (!m_meshRendererInit) {
        m_meshRendererInit = m_meshRenderer.init(m_device, m_context);
        if (!m_meshRendererInit) {
            m_viewerError = "MeshRenderer init failed: " + m_meshRenderer.last_error();
            return false;
        }
    }
    m_meshCam = dnt::viewers::Camera{};
    m_meshRenderer.set_background(m_meshBg[0], m_meshBg[1], m_meshBg[2]);
    m_meshRenderer.set_show_grid(m_meshGrid);
    m_meshRenderer.set_wireframe(m_meshWire);
    m_meshRenderer.set_action_effects(&m_effectSystem);
    m_meshRenderer.set_show_effects(m_showEffects);
    reloadMeshScene();
    dntui::app_log().info("Mesh %s: %zu meshes, %zu bones, %s, %d animations, %d/%d textures", m_currentName.c_str(),
                          m_mesh.meshes.size(), m_mesh.bones.size(), m_meshHasSkn ? "SKN ok" : "no SKN",
                          m_meshAniChoices.empty() ? 0 : static_cast<int>(m_meshAniChoices[m_meshChoice].second.animations.size()),
                          m_meshRenderer.loaded_texture_count(),
                          m_meshRenderer.loaded_texture_count() + m_meshRenderer.missing_texture_count());
    return true;
}

namespace {

// MshRenderer.nameTokens / chooseAction port: choose the ACT action whose action name best
// matches the ANI animation name (avoids stacking all variants).
std::set<std::string> actNameTokens(std::string_view s) {
    std::set<std::string> out;
    std::string low;
    low.reserve(s.size());
    for (char c : s) {
        if (c == '\0') continue;
        low.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
    }
    std::size_t i = 0;
    while (i < low.size()) {
        while (i < low.size() && !((low[i] >= 'a' && low[i] <= 'z') || (low[i] >= '0' && low[i] <= '9'))) ++i;
        std::size_t j = i;
        while (j < low.size() && ((low[j] >= 'a' && low[j] <= 'z') || (low[j] >= '0' && low[j] <= '9'))) ++j;
        if (j > i) {
            std::string tok = low.substr(i, j - i);
            i = j;
            if (tok == "wa" || tok == "cl" || tok == "skill" || tok == "ch" || tok == "dnl" || tok == "ex" || tok == "bubble") continue;
            while (!tok.empty() && tok.back() >= '0' && tok.back() <= '9') tok.pop_back();
            if (tok.empty()) continue;
            if (tok == "landing2" || tok == "landing3") tok = "landing";
            else if (tok == "attack1" || tok == "attack2" || tok == "attack3") tok = "attack";
            out.insert(tok);
        } else {
            ++i;
        }
    }
    return out;
}

const dnt::viewers::ActAction* chooseActAction(const std::vector<const dnt::viewers::ActAction*>& acts, std::string_view aniName) {
    if (acts.empty()) return nullptr;
    if (acts.size() == 1) return acts[0];
    const std::set<std::string> aniTok = actNameTokens(aniName);
    const dnt::viewers::ActAction* best = acts[0];
    double bestScore = -1.0;
    for (const dnt::viewers::ActAction* a : acts) {
        if (!a) continue;
        const std::set<std::string> aTok = actNameTokens(a->name);
        int common = 0;
        for (const std::string& t : aniTok) {
            if (aTok.count(t)) ++common;
        }
        const double score = (2.0 * common) / std::max<std::size_t>(1, aniTok.size() + aTok.size());
        if (score > bestScore + 1e-9) {
            bestScore = score;
            best = a;
        }
    }
    return best;
}

} // namespace

void DntApp::updateActForAnimation() {
    m_currentActActions.clear();
    m_meshActInfo.clear();
    const dnt::viewers::Ani* aniPtr = nullptr;
    int animIndex = -1;
    if (m_meshChoice >= 0 && m_meshChoice < static_cast<int>(m_meshAniChoices.size())) {
        aniPtr = &m_meshAniChoices[static_cast<std::size_t>(m_meshChoice)].second;
        if (m_meshAnimIndex >= 0 && m_meshAnimIndex < static_cast<int>(aniPtr->animations.size())) animIndex = m_meshAnimIndex;
    }
    if (m_overrideAction != nullptr) {
        // Playable ACT viewer: the user explicitly chose this action.
        m_currentActActions.push_back(m_overrideAction);
        m_meshActInfo = "ACT \"" + m_overrideAction->name + "\" (" + std::to_string(m_overrideAction->signals.size()) + " signals)";
    } else if (m_actLib && aniPtr && animIndex >= 0) {
        const std::string& aniName = aniPtr->animations[static_cast<std::size_t>(animIndex)].name;
        const std::vector<const dnt::viewers::ActAction*> acts = m_actLib->find_actions(aniName);
        if (const dnt::viewers::ActAction* chosen = chooseActAction(acts, aniName)) {
            m_currentActActions.push_back(chosen);
            m_meshActInfo = "ACT \"" + chosen->name + "\" (" + std::to_string(chosen->signals.size()) + " signals)";
        } else {
            m_meshActInfo = acts.empty() ? "ACT: no match" : "ACT: ?";
        }
    }
    m_effectSystem.set_animation(aniPtr, animIndex);
    m_effectSystem.set_actions(m_currentActActions);
    if (m_audioSched) {
        m_audioSched->configure(m_currentActActions, [this](const std::string& name) { return readAssetBytes(name); });
    }
}

void DntApp::reloadMeshScene() {
    const auto perfT0 = std::chrono::steady_clock::now();
    const dnt::viewers::Ani* ani = nullptr;
    if (!m_meshAniChoices.empty()) {
        if (m_meshChoice < 0 || m_meshChoice >= static_cast<int>(m_meshAniChoices.size())) m_meshChoice = 0;
        const dnt::viewers::Ani& a = m_meshAniChoices[static_cast<std::size_t>(m_meshChoice)].second;
        if (!a.animations.empty()) {
            if (m_meshAnimIndex < 0 || m_meshAnimIndex >= static_cast<int>(a.animations.size())) {
                // Playable ACT viewer: an action without a matching animation keeps the static pose
                // (its FX/audio still play on the action's own frame length). Mesh viewer: first anim.
                m_meshAnimIndex = m_overrideAction != nullptr ? -1 : 0;
            }
            if (m_meshAnimIndex >= 0) ani = &a;
        } else {
            m_meshAnimIndex = -1;
        }
    } else {
        m_meshAnimIndex = -1;
    }
    dnt::viewers::TextureProvider provider = [this](const std::string& ddsName) -> std::vector<std::uint8_t> {
        const std::string key = lowerAscii(ddsName);
        auto it = m_meshTexCache.find(key);
        if (it != m_meshTexCache.end()) return it->second;
        const EntryRef ref = m_workspace.findAsset(ddsName, m_meshDir);
        std::vector<std::uint8_t> out;
        if (ref.pak >= 0) m_workspace.read(ref, out);
        m_meshTexCache.emplace(key, out);
        return out;
    };
    if (!m_meshRenderer.set_scene(&m_mesh, m_meshHasSkn ? &m_meshSkn : nullptr, ani, m_meshAnimIndex, provider)) {
        dntui::app_log().error("Mesh scene setup failed: %s", m_meshRenderer.last_error().c_str());
    }
    const int fc = m_meshRenderer.frame_count();
    const int playFrames = std::max(fc, std::max(0, m_actPlaybackFrames));
    if (playFrames <= 0) {
        m_meshFrame = 0.0f;
    } else if (m_meshFrame >= static_cast<float>(playFrames) || m_meshFrame < 0.0f) {
        m_meshFrame = std::fmod(std::max(0.0f, m_meshFrame), static_cast<float>(playFrames));
    }
    m_meshRenderer.set_frame(m_meshFrame);
    if (m_audioSched) m_audioSched->pause();
    updateActForAnimation();
    m_effectSystem.set_time(m_meshFrame, playFrames);
    m_meshFxSeek = false;
    if (m_audioSched && m_meshPlaying && !m_actSuppressAudio) m_audioSched->start(m_meshFrame, playFrames, 1.0f);
    char buf[768];
    const int animCount = m_meshAniChoices.empty()
                              ? 0
                              : static_cast<int>(m_meshAniChoices[static_cast<std::size_t>(m_meshChoice)].second.animations.size());
    std::snprintf(buf, sizeof(buf), "%zu meshes  |  %zu bones  |  %s  |  %d animation%s  |  %d/%d textures  |  %s%s%s",
                  m_mesh.meshes.size(), m_mesh.bones.size(), m_meshHasSkn ? "SKN ok" : "no SKN", animCount,
                  animCount == 1 ? "" : "s", m_meshRenderer.loaded_texture_count(),
                  m_meshRenderer.loaded_texture_count() + m_meshRenderer.missing_texture_count(),
                  m_meshAniChoices.empty() ? "static pose" : "animated",
                  m_meshActInfo.empty() ? "" : "  |  ", m_meshActInfo.c_str());
    m_meshInfo = buf;
    {
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - perfT0).count();
        char pbuf[256];
        std::snprintf(pbuf, sizeof(pbuf), "reload_scene ms=%.1f frame_count=%d meshes=%zu", ms, m_meshRenderer.frame_count(),
                      m_mesh.meshes.size());
        perfLine(pbuf);
    }
}

void DntApp::drawMeshViewer() {
    DNTOOLS_TRACY_ZONE_N("UI.drawMeshViewer");
    if (!m_meshRendererInit) {
        ImGui::TextUnformatted("DX11 mesh renderer unavailable");
        return;
    }
    dntui::push_ui_font();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(m_meshInfo.c_str());

    // Row 2: animation / playback controls (wrapped onto their own row so nothing is clipped).
    bool row2 = false;
    auto same2 = [&row2]() {
        if (row2) ImGui::SameLine();
        row2 = true;
    };
    if (m_meshAniChoices.size() > 1) {
        same2();
        ImGui::SetNextItemWidth(170.0f);
        if (ImGui::BeginCombo("##mesh_ani_file", m_meshAniChoices[static_cast<std::size_t>(m_meshChoice)].first.c_str())) {
            for (int i = 0; i < static_cast<int>(m_meshAniChoices.size()); ++i) {
                const bool sel = i == m_meshChoice;
                if (ImGui::Selectable(m_meshAniChoices[static_cast<std::size_t>(i)].first.c_str(), sel)) {
                    m_meshChoice = i;
                    m_meshAnimIndex = 0;
                    m_meshFrame = 0.0f;
                    reloadMeshScene();
                }
                if (sel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
    }
    if (!m_meshAniChoices.empty()) {
        const auto& anims = m_meshAniChoices[static_cast<std::size_t>(m_meshChoice)].second.animations;
        if (!anims.empty() && m_meshAnimIndex >= 0 && m_meshAnimIndex < static_cast<int>(anims.size())) {
            same2();
            ImGui::SetNextItemWidth(250.0f);
            char cur[320];
            std::snprintf(cur, sizeof(cur), "[%d] %s (%d f)", m_meshAnimIndex, anims[static_cast<std::size_t>(m_meshAnimIndex)].name.c_str(),
                          anims[static_cast<std::size_t>(m_meshAnimIndex)].numFrames);
            if (ImGui::BeginCombo("##mesh_anim", cur)) {
                for (int i = 0; i < static_cast<int>(anims.size()); ++i) {
                    char item[320];
                    std::snprintf(item, sizeof(item), "[%d] %s (%d f)", i, anims[static_cast<std::size_t>(i)].name.c_str(),
                                  anims[static_cast<std::size_t>(i)].numFrames);
                    const bool sel = i == m_meshAnimIndex;
                    if (ImGui::Selectable(item, sel)) {
                        m_meshAnimIndex = i;
                        m_meshFrame = 0.0f;
                        reloadMeshScene();
                    }
                    if (sel) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            same2();
            if (ImGui::Button(m_meshPlaying ? "Pause" : "Play")) {
                m_meshPlaying = !m_meshPlaying;
                const int fc2 = m_meshRenderer.frame_count();
                if (m_meshPlaying) {
                    if (fc2 > 0 && m_meshFrame >= static_cast<float>(fc2) - 1e-3f) {
                        m_meshFrame = 0.0f;
                        m_meshFxSeek = true;
                    }
                    m_viewerWallTimeValid = false;
                }
                if (m_audioSched) {
                    if (m_meshPlaying) m_audioSched->start(m_meshFrame, fc2, 1.0f);
                    else m_audioSched->pause();
                }
            }
            same2();
            const bool loopToggled = ImGui::Checkbox("Loop", &m_meshLoop);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Loop animation at the end (off: stop at last frame)");
            const int fc = m_meshRenderer.frame_count();
            // Turning Loop back on while stopped on the end frame resumes playback from frame 0.
            if (loopToggled && m_meshLoop && !m_meshPlaying && fc > 0 &&
                m_meshFrame >= static_cast<float>(fc - 1) - 1e-3f) {
                m_meshFrame = 0.0f;
                m_meshFxSeek = true;
                m_meshPlaying = true;
                m_viewerWallTimeValid = false;
                if (m_audioSched) {
                    m_audioSched->pause();
                    m_audioSched->start(0.0f, fc, 1.0f);
                }
            }
            if (fc > 0) {
                same2();
                ImGui::SetNextItemWidth(150.0f);
                const float maxF = static_cast<float>(std::max(0, fc - 1));
                // Only clamp when paused: while playing the frame may sit between maxF and fc
                // before wrapping; clamping every frame stalled the loop at non-60 Hz FPS.
                if (!m_meshPlaying && m_meshFrame > maxF) m_meshFrame = maxF;
                if (ImGui::SliderFloat("##mesh_frame", &m_meshFrame, 0.0f, maxF, "%.0f")) {
                    m_meshPlaying = false;
                    m_meshFxSeek = true;
                    if (m_audioSched) m_audioSched->pause();
                }
                ImGui::SameLine();
                ImGui::TextDisabled("/ %d f", fc);
            }
        }
    }
    draw3DControlsRow();
    dntui::pop_font();
    ImGui::Separator();
    draw3DCanvas(m_meshRenderer.frame_count());
}

// Shared 3D view row: wireframe / grid / FX toggles, camera reset, audio volume and FX stats.
void DntApp::draw3DControlsRow() {
    if (ImGui::Checkbox("Wire", &m_meshWire)) m_meshRenderer.set_wireframe(m_meshWire);
    ImGui::SameLine();
    if (ImGui::Checkbox("Grid", &m_meshGrid)) m_meshRenderer.set_show_grid(m_meshGrid);
    ImGui::SameLine();
    if (ImGui::Checkbox("FX", &m_showEffects)) m_meshRenderer.set_show_effects(m_showEffects);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("ACT-driven particles / effects / decals (.ptc / .eff)");
    ImGui::SameLine();
    if (ImGui::Button("Reset view")) dnt::viewers::MeshRenderer::reset_camera(m_meshCam);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("LMB orbit, RMB look, MMB pan, WASD/QE move, Shift 3x, wheel zoom, F reset");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    if (ImGui::SliderFloat("##audio_vol", &m_audioVolumePct, 0.0f, 100.0f, "Vol %.0f%%")) {
        m_audio.set_volume(m_audioVolumePct / 100.0f);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("ACT sound volume (default 10%%)");
    ImGui::SameLine();
    if (ImGui::ColorEdit3("BG", m_meshBg, ImGuiColorEditFlags_NoInputs)) {
        m_meshRenderer.set_background(m_meshBg[0], m_meshBg[1], m_meshBg[2]);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Viewport background color");
    {
        const dnt::viewers::FxFrame& f = m_effectSystem.frame();
        if (f.active_instances > 0 || f.particle_count > 0 || f.mesh_card_count() > 0 || f.decal_count > 0) {
            ImGui::SameLine();
            ImGui::TextDisabled("FX: %d inst, %d part, %d cards", f.active_instances, f.particle_count, f.mesh_card_count());
        }
    }
}

// Shared 3D viewport: advances the playhead (60 fps, loops at `fc`), updates the ACT FX clock
// and audio position, renders the scene and handles Unity Scene-view camera controls.
void DntApp::draw3DCanvas(int fc) {
    DNTOOLS_TRACY_ZONE_N("UI.draw3DCanvas");
    const auto perfT0 = std::chrono::steady_clock::now();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const int w = std::max(64, static_cast<int>(avail.x));
    const int h = std::max(64, static_cast<int>(avail.y));
    if (!m_meshRenderer.resize(w, h)) {
        ImGui::TextUnformatted(("MeshRenderer resize failed: " + m_meshRenderer.last_error()).c_str());
        return;
    }
    // Animation/FX/audio playhead advances from the wall clock (steady_clock), NOT from
    // ImGui::GetIO().DeltaTime accumulated per GUI frame: timing stays real-time at any
    // GUI FPS (5 FPS power saver, 60 Hz, 100 Hz, stalls) and never catches up/doubles.
    const auto wallNow = std::chrono::steady_clock::now();
    double wallDelta = 0.0;
    if (m_viewerWallTimeValid) {
        wallDelta = std::chrono::duration<double>(wallNow - m_viewerLastWallTime).count();
    }
    m_viewerLastWallTime = wallNow;
    m_viewerWallTimeValid = true;
    if (!(wallDelta > 0.0)) wallDelta = 0.0;

    bool wrapped = false;
    if (m_meshPlaying && fc > 0) {
        m_meshFrame += static_cast<float>(wallDelta * 60.0);
        if (m_meshFrame >= static_cast<float>(fc)) {
            if (m_meshLoop) {
                m_meshFrame = std::fmod(m_meshFrame, static_cast<float>(fc));
                m_meshFxSeek = true;
                wrapped = true;
            } else {
                // Loop off: stop on the last frame and pause audio.
                m_meshFrame = static_cast<float>(std::max(0, fc - 1));
                m_meshPlaying = false;
                if (m_audioSched) m_audioSched->pause();
            }
        }
    }
    if (m_audioSched) {
        if (wrapped) m_audioSched->on_loop_wrap();
        m_audioSched->update_frame_position(m_meshFrame, fc);
    }
    if (m_meshFxSeek) {
        m_effectSystem.set_time(m_meshFrame, fc);
        m_meshFxSeek = false;
    } else {
        m_effectSystem.update(m_meshFrame, fc);
    }
    m_meshRenderer.set_frame(m_meshFrame);
    m_meshRenderer.render(m_meshCam);

    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 sz(static_cast<float>(w), static_cast<float>(h));
    ImGui::GetWindowDrawList()->AddImage(
        static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(m_meshRenderer.color_srv())), p,
        ImVec2(p.x + sz.x, p.y + sz.y));
    ImGui::SetCursorScreenPos(p);
    ImGui::InvisibleButton("##mesh_canvas", sz,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    ImGuiIO& io = ImGui::GetIO();
    const bool canvasHovered = ImGui::IsItemHovered();
    const bool canvasActive = ImGui::IsItemActive();
    if (canvasHovered && io.MouseWheel != 0.0f) {
        dnt::viewers::MeshRenderer::zoom_camera(m_meshCam, io.MouseWheel);
    }
    if (canvasActive) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
            // Unity Scene-view FPS look in place (eye stays fixed while the view rotates).
            dnt::viewers::MeshRenderer::look_camera(m_meshCam, io.MouseDelta.x, io.MouseDelta.y);
        } else if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            dnt::viewers::MeshRenderer::orbit_camera(m_meshCam, io.MouseDelta.x, io.MouseDelta.y);
        } else if (ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
            dnt::viewers::MeshRenderer::pan_camera(m_meshCam, io.MouseDelta.x, io.MouseDelta.y);
        }
    }
    // Unity Scene-view keyboard fly: WASD move, Q/E (or Ctrl/Space) down/up, Shift = 3x, F reset.
    // Works while the mouse is over the viewport (or while dragging), even when paused, and is
    // disabled while a text box / popup has keyboard focus.
    const bool popupOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    if ((canvasHovered || canvasActive) && !io.WantTextInput && !popupOpen) {
        float fwd = 0.0f, right = 0.0f, up = 0.0f;
        if (ImGui::IsKeyDown(ImGuiKey_W)) fwd += 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_S)) fwd -= 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_D)) right += 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_A)) right -= 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_E) || ImGui::IsKeyDown(ImGuiKey_Space)) up += 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_Q) || ImGui::IsKeyDown(ImGuiKey_LeftCtrl)) up -= 1.0f;
        if (ImGui::IsKeyPressed(ImGuiKey_F, false)) {
            dnt::viewers::MeshRenderer::reset_camera(m_meshCam);
        }
        if (fwd != 0.0f || right != 0.0f || up != 0.0f) {
            // Fixed wall-clock movement speed too, clamped so a long stall does not teleport.
            const float moveDt = static_cast<float>(std::min(wallDelta, 0.25));
            const float speed = 60.0f * moveDt * (io.KeyShift ? 3.0f : 1.0f);
            dnt::viewers::MeshRenderer::move_camera(m_meshCam, fwd, right, up, speed);
        }
    }
    if (!m_meshRenderer.last_error().empty()) {
        ImGui::TextUnformatted(m_meshRenderer.last_error().c_str());
    }
    const double perfMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - perfT0).count();
    if (perfMs > 20.0) {
        const dnt::viewers::FxFrame& f = m_effectSystem.frame();
        char pbuf[320];
        std::snprintf(pbuf, sizeof(pbuf), "slow_frame ms=%.1f frame=%.1f fc=%d inst=%d part=%d cards=%d eff=%d mesh=%d tex=%d", perfMs,
                      m_meshFrame, fc, f.active_instances, f.particle_count, f.mesh_card_count(),
                      m_effectSystem.loaded_effect_asset_count(), m_effectSystem.loaded_mesh_asset_count(),
                      m_effectSystem.loaded_texture_count());
        perfLine(pbuf);
    }
}

// ---------------------------------------------------------------------------
// Playable ACT viewer (.act selected -> pick an action -> linked animation +
// ACT-driven PTC/EFF effects + signal-11 audio in the 3D viewport)
// ---------------------------------------------------------------------------

namespace {

std::string dirWithSlash(std::string_view path) {
    const std::size_t slash = path.rfind('\\');
    return slash == std::string_view::npos ? std::string() : std::string(path.substr(0, slash + 1));
}

std::string stemOfBase(std::string_view base) {
    const std::size_t dot = base.rfind('.');
    return std::string(dot == std::string_view::npos ? base : base.substr(0, dot));
}

// Timeline length for an action when no linked animation supplies the frame count:
// action.length and the signal frame ranges, clamped to 6000 frames (100 s).
int actActionFrames(const dnt::viewers::ActAction& action) {
    constexpr int kMaxFrames = 6000;
    int frames = static_cast<int>(std::min<std::uint32_t>(action.length, static_cast<std::uint32_t>(kMaxFrames)));
    for (const dnt::viewers::ActSignal& s : action.signals) {
        if (s.end_frame > 0) frames = std::max(frames, std::min(s.end_frame + 1, kMaxFrames));
        else if (s.start_frame > 0) frames = std::max(frames, std::min(s.start_frame + 1, kMaxFrames));
    }
    return std::max(1, frames);
}

// Default action when an ACT is opened: the first action that has signals and a linked
// animation, else the first with signals, else index 0.
int firstPlayableAction(const dnt::viewers::Act& act) {
    if (act.actions.empty()) return -1;
    for (int i = 0; i < static_cast<int>(act.actions.size()); ++i) {
        const dnt::viewers::ActAction& a = act.actions[static_cast<std::size_t>(i)];
        if (!a.signals.empty() && !trimCopy(a.link_ani_name).empty()) return i;
    }
    for (int i = 0; i < static_cast<int>(act.actions.size()); ++i) {
        if (!act.actions[static_cast<std::size_t>(i)].signals.empty()) return i;
    }
    return 0;
}

// Normalized names an action can be linked to: linkAniName first, then the action name.
std::vector<std::string> actAnimTargets(const dnt::viewers::ActAction& action) {
    std::vector<std::string> out;
    auto add = [&out](std::string_view raw) {
        std::string n = dnt::viewers::act_norm_key(raw);
        if (n.empty() || n == "0" || n == "none") return;
        if (std::find(out.begin(), out.end(), n) == out.end()) out.push_back(std::move(n));
    };
    add(action.link_ani_name);
    add(action.name);
    return out;
}

bool matchAnimIn(const dnt::viewers::Ani& ani, const std::vector<std::string>& targets, int& animOut) {
    for (int i = 0; i < static_cast<int>(ani.animations.size()); ++i) {
        const std::string n = dnt::viewers::act_norm_key(ani.animations[static_cast<std::size_t>(i)].name);
        for (const std::string& t : targets) {
            if (n == t) {
                animOut = i;
                return true;
            }
        }
    }
    return false;
}

} // namespace

bool DntApp::prepareActScene(const std::string& dir) {
    m_effectSystem.set_animation(nullptr, -1);
    m_effectSystem.set_actions({});
    if (m_audioSched) {
        m_audioSched->pause();
        m_audioSched->clear();
    }
    m_audio.stop_voices();
    m_mesh = dnt::viewers::Msh{};
    m_meshSkn = dnt::viewers::Skn{};
    m_meshHasSkn = false;
    m_meshAniChoices.clear();
    m_meshChoice = 0;
    m_meshAnimIndex = -1;
    m_meshFrame = 0.0f;
    m_meshPlaying = true;
    m_meshWire = false;
    m_meshGrid = true;
    m_meshFxSeek = true;
    m_meshInfo.clear();
    m_meshActInfo.clear();
    m_meshTexCache.clear();
    m_currentActActions.clear();
    m_actPlaybackFrames = 0;
    m_actMeshLoaded = false;
    m_actMeshPath.clear();
    m_meshDir = dir;
    m_effectSystem.set_base_dir(dir);
    if (!m_meshRendererInit) {
        m_meshRendererInit = m_meshRenderer.init(m_device, m_context);
    }
    if (!m_meshRendererInit) {
        m_viewerError = "MeshRenderer init failed: " + m_meshRenderer.last_error();
        return false;
    }
    m_meshCam = dnt::viewers::Camera{};
    m_meshRenderer.set_background(m_meshBg[0], m_meshBg[1], m_meshBg[2]);
    m_meshRenderer.set_show_grid(m_meshGrid);
    m_meshRenderer.set_wireframe(m_meshWire);
    m_meshRenderer.set_action_effects(&m_effectSystem);
    m_meshRenderer.set_show_effects(m_showEffects);
    return true;
}

bool DntApp::openAct(std::vector<std::uint8_t>& bytes, const std::string& fullPath) {
    if (!m_device || !m_context) {
        m_viewerError = "DX11 device/context unavailable";
        return false;
    }
    const dnt::viewers::ActParseResult r =
        dnt::viewers::parse_act(std::span<const std::uint8_t>(bytes.data(), bytes.size()));
    if (!r.ok()) return false;

    if (r.act->compound) {
        // Compound ACT playlist: resolve/flatten every child into a binary leaf the user can pick.
        const std::string dir = dirWithSlash(fullPath);
        std::set<std::string> visited;
        std::function<void(const dnt::viewers::Act&, int)> collect = [&](const dnt::viewers::Act& cur, int depth) {
            if (depth > 8) return;
            for (std::string_view raw : cur.compound_children()) {
                const std::string child(raw);
                const EntryRef ref = m_workspace.findAsset(child, dir);
                if (ref.pak < 0) {
                    dntui::app_log().warn("ACT playlist: child not found: %s", child.c_str());
                    continue;
                }
                const std::string key = std::to_string(ref.pak) + ":" + std::to_string(ref.entry);
                if (!visited.insert(key).second) continue;
                std::vector<std::uint8_t> cb;
                if (!m_workspace.read(ref, cb)) continue;
                const dnt::viewers::ActParseResult cr =
                    dnt::viewers::parse_act(std::span<const std::uint8_t>(cb.data(), cb.size()));
                if (!cr.ok()) {
                    dntui::app_log().warn("ACT playlist child parse failed: %s: %s", child.c_str(), cr.error.c_str());
                    continue;
                }
                if (cr.act->compound) {
                    collect(*cr.act, depth + 1);
                    continue;
                }
                if (cr.act->actions.empty()) continue;
                const pak::Entry* e = m_workspace.entry(ref);
                m_actChildChoices.emplace_back(e ? e->fullPath : child, ref);
            }
        };
        collect(*r.act, 0);
        if (m_actChildChoices.empty()) return false;
        dntui::app_log().info("ACT playlist %s: %zu playable file(s)", baseNameOf(fullPath).c_str(), m_actChildChoices.size());
        return loadActChild(0);
    }

    if (r.act->actions.empty()) return false;
    m_actPath = fullPath;
    m_viewAct = std::move(*r.act);
    m_actChildIndex = -1;
    m_overrideAction = nullptr;
    m_actActionIndex = -1;
    if (!prepareActScene(dirWithSlash(m_actPath))) return false;
    const int initial = firstPlayableAction(*m_viewAct);
    if (initial < 0) return false;
    return applyActAction(initial);
}

bool DntApp::loadActChild(int index) {
    if (index < 0 || index >= static_cast<int>(m_actChildChoices.size())) return false;
    const std::string& path = m_actChildChoices[static_cast<std::size_t>(index)].first;
    const EntryRef ref = m_actChildChoices[static_cast<std::size_t>(index)].second;
    std::vector<std::uint8_t> bytes;
    std::string err;
    if (!m_workspace.read(ref, bytes, &err)) {
        dntui::app_log().error("ACT child read failed: %s: %s", path.c_str(), err.c_str());
        return false;
    }
    const dnt::viewers::ActParseResult r =
        dnt::viewers::parse_act(std::span<const std::uint8_t>(bytes.data(), bytes.size()));
    if (!r.ok() || r.act->compound || r.act->actions.empty()) {
        dntui::app_log().error("ACT child unusable: %s", path.c_str());
        return false;
    }
    m_actChildIndex = index;
    m_actPath = path;
    m_overrideAction = nullptr;
    m_viewAct = std::move(*r.act);
    m_actActionIndex = -1;
    if (!prepareActScene(dirWithSlash(m_actPath))) return false;
    const int initial = firstPlayableAction(*m_viewAct);
    if (initial < 0) return false;
    return applyActAction(initial);
}

bool DntApp::applyActAction(int index) {
    if (!m_viewAct || index < 0 || index >= static_cast<int>(m_viewAct->actions.size())) return false;
    const auto perfT0 = std::chrono::steady_clock::now();
    m_actActionIndex = index;
    const dnt::viewers::ActAction& act = m_viewAct->actions[static_cast<std::size_t>(index)];
    m_overrideAction = &act; // stable: m_viewAct is only replaced in openAct/loadActChild
    m_meshFrame = 0.0f;
    m_meshPlaying = true;
    m_viewerWallTimeValid = false;
    m_meshFxSeek = true;
    m_actPlaybackFrames = actActionFrames(act);
    if (m_audioSched) m_audioSched->pause();
    ensureActMesh(act);
    // Index the other .ani files of this folder in the background so later skill selections
    // only parse the one ANI that holds the target animation (no heavy first-select stutter).
    startAniIndexing(m_meshDir);
    char buf[640];
    std::snprintf(buf, sizeof(buf), "ACT action [%d/%zu] \"%s\": link \"%s\", %u frames, %zu signals", index + 1,
                  m_viewAct->actions.size(), act.name.c_str(), trimCopy(act.link_ani_name).c_str(), act.length,
                  act.signals.size());
    dntui::app_log().info("%s", buf);
    {
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - perfT0).count();
        char pbuf[512];
        std::snprintf(pbuf, sizeof(pbuf), "act_action index=%d name=\"%s\" ms=%.1f", index, act.name.c_str(), ms);
        perfLine(pbuf);
    }
    return true;
}

// Selects the first action whose name contains `needle` (case-insensitive); searches the other
// compound-playlist child .act files too (restoring the original child if nothing matches).
bool DntApp::selectActActionByName(const std::string& needleRaw) {
    const std::string needle = lowerAscii(trimCopy(needleRaw));
    if (needle.empty()) return false;
    auto findIn = [this, &needle]() -> int {
        if (!m_viewAct) return -1;
        for (int ai = 0; ai < static_cast<int>(m_viewAct->actions.size()); ++ai) {
            if (lowerAscii(m_viewAct->actions[static_cast<std::size_t>(ai)].name).find(needle) != std::string::npos) return ai;
        }
        return -1;
    };
    int ai = findIn();
    if (ai >= 0) {
        applyActAction(ai);
        return true;
    }
    if (m_actChildChoices.size() > 1) {
        const int startChild = m_actChildIndex;
        for (int ci = 0; ci < static_cast<int>(m_actChildChoices.size()); ++ci) {
            if (ci == startChild) continue;
            if (!loadActChild(ci)) continue;
            ai = findIn();
            if (ai >= 0) {
                applyActAction(ai);
                return true;
            }
        }
        if (startChild >= 0) loadActChild(startChild);
    }
    return false;
}

bool DntApp::loadActMesh(const std::string& mshPath) {
    if (mshPath.empty()) return false;
    const EntryRef ref = m_workspace.findIgnoreCase(mshPath);
    if (ref.pak < 0) return false;
    std::vector<std::uint8_t> bytes;
    if (!m_workspace.read(ref, bytes)) return false;
    dnt::viewers::Msh msh;
    std::string err;
    if (!dnt::viewers::parse_msh(std::span<const std::uint8_t>(bytes.data(), bytes.size()), msh, &err)) {
        dntui::app_log().warn("ACT mesh %s could not be parsed: %s", mshPath.c_str(), err.c_str());
        return false;
    }
    const std::string dir = dirWithSlash(mshPath);
    const std::string stem = stemOfBase(baseNameOf(mshPath));
    dnt::viewers::Skn skn;
    bool hasSkn = false;
    const EntryRef sknRef = m_workspace.findIgnoreCase(dir + stem + ".skn");
    if (sknRef.pak >= 0) {
        std::vector<std::uint8_t> sb;
        std::string e;
        if (m_workspace.read(sknRef, sb, &e) &&
            dnt::viewers::parse_skn(std::span<const std::uint8_t>(sb.data(), sb.size()), skn, &e)) {
            hasSkn = true;
        }
    }
    m_mesh = std::move(msh);
    m_meshSkn = std::move(skn);
    m_meshHasSkn = hasSkn;
    m_meshDir = dir;
    m_effectSystem.set_base_dir(dir);
    m_meshTexCache.clear();
    m_meshAniChoices.clear();
    m_meshChoice = 0;
    m_meshAnimIndex = -1;
    m_actMeshPath = mshPath;
    dntui::app_log().info("ACT mesh: %s (%zu meshes, %zu bones, SKN %s)", baseNameOf(mshPath).c_str(), m_mesh.meshes.size(),
                          m_mesh.bones.size(), hasSkn ? "ok" : "missing");
    return true;
}

bool DntApp::loadAniFileIntoChoices(const std::string& aniPath) {
    if (aniPath.empty()) return false;
    const EntryRef ref = m_workspace.findIgnoreCase(aniPath);
    if (ref.pak < 0) return false;
    std::vector<std::uint8_t> bytes;
    if (!m_workspace.read(ref, bytes)) return false;
    dnt::viewers::Ani a;
    std::string e;
    if (!dnt::viewers::parse_ani(std::span<const std::uint8_t>(bytes.data(), bytes.size()), a, &e)) return false;
    auto alreadyLoaded = [this](const std::string& path) {
        const std::string low = lowerAscii(path);
        for (const auto& c : m_meshAniChoices) {
            if (lowerAscii(c.first) == low) return true;
        }
        return false;
    };
    bool added = false;
    if (a.compound) {
        const std::string dir = dirWithSlash(aniPath);
        for (const std::string& raw : a.childAnis) {
            const std::string child = trimCopy(raw);
            if (child.empty()) continue;
            const EntryRef cr = m_workspace.findAsset(child, dir);
            if (cr.pak < 0) continue;
            const pak::Entry* ce = m_workspace.entry(cr);
            if (!ce || alreadyLoaded(ce->fullPath)) continue;
            std::vector<std::uint8_t> cb;
            if (!m_workspace.read(cr, cb)) continue;
            dnt::viewers::Ani ca;
            if (dnt::viewers::parse_ani(std::span<const std::uint8_t>(cb.data(), cb.size()), ca, &e) && !ca.compound &&
                !ca.animations.empty()) {
                rememberAniNames(ce->fullPath, ca);
                m_meshAniChoices.emplace_back(ce->fullPath, std::move(ca));
                added = true;
            }
        }
    } else if (!a.animations.empty()) {
        rememberAniNames(aniPath, a);
        m_meshAniChoices.emplace_back(aniPath, std::move(a));
        added = true;
    }
    return added;
}

void DntApp::rememberAniNames(const std::string& fullPath, const dnt::viewers::Ani& ani) {
    if (ani.compound || ani.animations.empty()) return;
    const std::string dirKey = lowerAscii(dirWithSlash(fullPath));
    const std::string lowPath = lowerAscii(fullPath);
    std::vector<std::string> names;
    names.reserve(ani.animations.size());
    for (const auto& a : ani.animations) names.push_back(dnt::viewers::act_norm_key(a.name));
    std::lock_guard<std::mutex> lock(m_aniIndexMutex);
    auto& list = m_aniIndex[dirKey];
    for (auto& entry : list) {
        if (entry.lowerPath == lowPath) {
            entry.lowerNames = std::move(names);
            return;
        }
    }
    list.push_back(AniNameEntry{lowPath, std::move(names)});
}

void DntApp::stopAniIndexing() {
    m_aniIndexStop.store(true);
    if (m_aniIndexThread.joinable()) m_aniIndexThread.join();
    m_aniIndexRunning.store(false);
    m_aniIndexDir.clear();
}

void DntApp::startAniIndexing(const std::string& dir) {
    if (dir.empty() || m_workspace.empty()) return;
    const std::string dirKey = lowerAscii(dir);
    if (m_aniIndexRunning.load() && m_aniIndexDir == dirKey) return;
    stopAniIndexing();
    m_aniIndexDir = dirKey;
    m_aniIndexStop.store(false);
    m_aniIndexRunning.store(true);
    m_aniIndexThread = std::thread([this, dir, dirKey]() {
        const std::vector<std::string> files = m_workspace.listDirectory(dir, ".ani");
        for (const std::string& p : files) {
            if (m_aniIndexStop.load()) break;
            const std::string lowPath = lowerAscii(p);
            {
                std::lock_guard<std::mutex> lock(m_aniIndexMutex);
                auto it = m_aniIndex.find(dirKey);
                if (it != m_aniIndex.end()) {
                    bool known = false;
                    for (const auto& e : it->second) {
                        if (e.lowerPath == lowPath) {
                            known = true;
                            break;
                        }
                    }
                    if (known) continue;
                }
            }
            const EntryRef ref = m_workspace.findIgnoreCase(p);
            if (ref.pak < 0) continue;
            std::vector<std::uint8_t> bytes;
            if (!m_workspace.read(ref, bytes)) continue;
            if (m_aniIndexStop.load()) break;
            dnt::viewers::Ani a;
            std::string e;
            if (!dnt::viewers::parse_ani(std::span<const std::uint8_t>(bytes.data(), bytes.size()), a, &e)) continue;
            if (a.compound || a.animations.empty()) continue;
            rememberAniNames(p, a);
        }
        m_aniIndexRunning.store(false);
    });
}

bool DntApp::findActAnimation(const dnt::viewers::ActAction& action, int& choiceOut, int& animOut) {
    const std::vector<std::string> targets = actAnimTargets(action);
    if (targets.empty()) return false;
    auto checkRange = [this, &targets, &choiceOut, &animOut](std::size_t from) -> bool {
        for (std::size_t c = from; c < m_meshAniChoices.size(); ++c) {
            int ai = -1;
            if (matchAnimIn(m_meshAniChoices[c].second, targets, ai)) {
                choiceOut = static_cast<int>(c);
                animOut = ai;
                return true;
            }
        }
        return false;
    };
    if (checkRange(0)) return true;

    // Returns true when the persistent ANI name index knows this file; `matched` tells whether
    // one of the target animation names is inside (so files known not to contain it are skipped
    // without inflating/parsing them).
    auto indexCheck = [this, &targets](const std::string& path, bool& matched) -> bool {
        const std::string dirKey = lowerAscii(dirWithSlash(path));
        const std::string lowPath = lowerAscii(path);
        std::lock_guard<std::mutex> lock(m_aniIndexMutex);
        auto it = m_aniIndex.find(dirKey);
        if (it == m_aniIndex.end()) return false;
        for (const auto& e : it->second) {
            if (e.lowerPath != lowPath) continue;
            matched = false;
            for (const auto& n : e.lowerNames) {
                for (const auto& t : targets) {
                    if (n == t) {
                        matched = true;
                        break;
                    }
                }
                if (matched) break;
            }
            return true;
        }
        return false;
    };
    auto tryPath = [this, &checkRange, &indexCheck](const std::string& path) -> bool {
        const std::string low = lowerAscii(path);
        for (const auto& c : m_meshAniChoices) {
            if (lowerAscii(c.first) == low) return false; // already scanned
        }
        bool knownMatch = false;
        if (indexCheck(path, knownMatch) && !knownMatch) return false; // indexed: target is not inside
        const std::size_t before = m_meshAniChoices.size();
        if (!loadAniFileIntoChoices(path)) return false;
        return checkRange(before);
    };

    // 1) explicit .ani references carried by the action's string tables.
    const dnt::viewers::ActLibrary::AssetRefs refs = dnt::viewers::ActLibrary::refs(action);
    for (const std::string& tok : refs.meshes) {
        if (extensionLower(tok) != "ani") continue;
        const EntryRef r = m_workspace.findAsset(tok, m_meshDir);
        if (r.pak < 0) continue;
        const pak::Entry* e = m_workspace.entry(r);
        if (e && tryPath(e->fullPath)) return true;
    }
    // 2) every .ani in the mesh directory and in the ACT directory (usually the same folder).
    //    Candidates are ordered by name-token overlap with the target (wa_skill*.ani before
    //    wa_event/normal/social) to reduce the cold first-search parse cost.
    std::string targetJoin;
    for (const std::string& t : targets) {
        if (!targetJoin.empty()) targetJoin.push_back('|');
        targetJoin += t;
    }
    auto aniNameScore = [&targetJoin](const std::string& path) -> int {
        const std::string stem = lowerAscii(stemOfBase(baseNameOf(path)));
        int score = 0;
        std::size_t i = 0;
        while (i < stem.size()) {
            std::size_t j = i;
            while (j < stem.size() && stem[j] != '_') ++j;
            std::string tok = stem.substr(i, j - i);
            while (!tok.empty() && tok.back() >= '0' && tok.back() <= '9') tok.pop_back();
            if (tok.size() >= 2 && targetJoin.find(tok) != std::string::npos) score += 10 + static_cast<int>(tok.size());
            i = j + 1;
        }
        return score;
    };
    std::vector<std::string> dirs;
    dirs.push_back(m_meshDir);
    const std::string actDir = dirWithSlash(m_actPath);
    if (lowerAscii(actDir) != lowerAscii(m_meshDir)) dirs.push_back(actDir);
    for (const std::string& d : dirs) {
        std::vector<std::string> files = m_workspace.listDirectory(d, ".ani");
        std::stable_sort(files.begin(), files.end(), [&aniNameScore](const std::string& a, const std::string& b) {
            return aniNameScore(a) > aniNameScore(b);
        });
        for (const std::string& p : files) {
            if (tryPath(p)) return true;
        }
    }
    return false;
}

bool DntApp::ensureActMesh(const dnt::viewers::ActAction& action) {
    if (!m_actMeshLoaded) {
        m_actMeshLoaded = true;
        const std::string actDir = dirWithSlash(m_actPath);
        const std::string actStem = lowerAscii(stemOfBase(baseNameOf(m_actPath)));
        m_mesh = dnt::viewers::Msh{};
        m_meshSkn = dnt::viewers::Skn{};
        m_meshHasSkn = false;
        m_actMeshPath.clear();
        m_meshAniChoices.clear();
        m_meshChoice = 0;
        m_meshAnimIndex = -1;
        m_meshTexCache.clear();

        auto pathOfRef = [this](const EntryRef& r) -> std::string {
            const pak::Entry* e = r.pak >= 0 ? m_workspace.entry(r) : nullptr;
            return e ? e->fullPath : std::string();
        };
        auto fullOf = [this, &pathOfRef](const std::string& p) -> std::string {
            if (p.empty()) return {};
            return pathOfRef(m_workspace.findIgnoreCase(p));
        };
        // Resolve the .msh paired with a .skn (same stem, else the SKN header's mshFileName).
        auto mshFromSkn = [this, &pathOfRef](const std::string& sknFull) -> std::string {
            const std::string sdir = dirWithSlash(sknFull);
            const std::string sstem = stemOfBase(baseNameOf(sknFull));
            if (const std::string m = pathOfRef(m_workspace.findIgnoreCase(sdir + sstem + ".msh")); !m.empty()) return m;
            const EntryRef sr = m_workspace.findIgnoreCase(sknFull);
            std::vector<std::uint8_t> sb;
            if (sr.pak < 0 || !m_workspace.read(sr, sb)) return {};
            dnt::viewers::Skn sk;
            std::string e;
            if (!dnt::viewers::parse_skn(std::span<const std::uint8_t>(sb.data(), sb.size()), sk, &e)) return {};
            const std::string mn = baseNameOf(trimCopy(sk.mshFileName));
            if (mn.empty()) return {};
            return pathOfRef(m_workspace.findAsset(mn, sdir));
        };
        auto tryLoadList = [this](const std::vector<std::string>& list) -> bool {
            for (const std::string& p : list) {
                if (loadActMesh(p)) return true;
            }
            return false;
        };
        bool loaded = false;

        // 1) Explicit .msh / .skn references in the action's string tables.
        {
            const dnt::viewers::ActLibrary::AssetRefs refs = dnt::viewers::ActLibrary::refs(action);
            std::vector<std::string> candidates;
            for (const std::string& tok : refs.meshes) {
                const std::string ext = extensionLower(tok);
                if (ext == "msh") {
                    candidates.push_back(pathOfRef(m_workspace.findAsset(tok, actDir)));
                } else if (ext == "skn") {
                    const std::string sknFull = pathOfRef(m_workspace.findAsset(tok, actDir));
                    if (!sknFull.empty()) candidates.push_back(mshFromSkn(sknFull));
                }
            }
            loaded = tryLoadList(candidates);
        }
        // 2) Sibling <act stem>.msh / .skn next to the ACT file.
        if (!loaded) {
            std::vector<std::string> candidates;
            candidates.push_back(fullOf(actDir + stemOfBase(baseNameOf(m_actPath)) + ".msh"));
            const std::string sibSkn = fullOf(actDir + stemOfBase(baseNameOf(m_actPath)) + ".skn");
            if (!sibSkn.empty()) candidates.push_back(mshFromSkn(sibSkn));
            loaded = tryLoadList(candidates);
        }
        // 3) Any .msh in the ACT directory with the most similar stem (e.g. cleric_skill.act -> cleric.msh).
        if (!loaded) {
            std::vector<std::string> candidates;
            const std::vector<std::string> mshs = m_workspace.listDirectory(actDir, ".msh");
            if (!mshs.empty()) {
                std::size_t best = 0, bestScore = 0;
                for (std::size_t i = 0; i < mshs.size(); ++i) {
                    const std::string st = lowerAscii(stemOfBase(baseNameOf(mshs[i])));
                    std::size_t cp = 0;
                    while (cp < st.size() && cp < actStem.size() && st[cp] == actStem[cp]) ++cp;
                    const bool prefix = cp == st.size() || cp == actStem.size();
                    const std::size_t score = (prefix ? 1000 : 0) + cp;
                    if (score > bestScore) {
                        bestScore = score;
                        best = i;
                    }
                }
                candidates.push_back(mshs[best]);
            }
            loaded = tryLoadList(candidates);
        }
        if (!loaded) {
            m_meshDir = actDir;
            m_effectSystem.set_base_dir(actDir);
            dntui::app_log().info("ACT %s: no mesh resolved - playing effects/audio only", baseNameOf(m_actPath).c_str());
        }
    }

    if (m_actMeshPath.empty() || m_mesh.meshes.empty()) {
        m_meshAniChoices.clear();
        m_meshChoice = 0;
        m_meshAnimIndex = -1;
        reloadMeshScene();
        return false;
    }
    int ch = 0, ai = -1;
    if (findActAnimation(action, ch, ai)) {
        m_meshChoice = ch;
        m_meshAnimIndex = ai;
    } else {
        m_meshChoice = 0;
        m_meshAnimIndex = -1;
    }
    reloadMeshScene();
    return true;
}

int DntApp::playbackFrameCount() const {
    const int animFc = m_meshRenderer.frame_count();
    if (m_kind == ViewerKind::Act || m_etPropPreview) return std::max({1, animFc, m_actPlaybackFrames});
    return animFc;
}

void DntApp::drawActViewer() {
    DNTOOLS_TRACY_ZONE_N("UI.drawActViewer");
    if (!m_meshRendererInit) {
        ImGui::TextUnformatted("DX11 mesh renderer unavailable");
        return;
    }
    dntui::push_ui_font();
    const int total = m_viewAct ? static_cast<int>(m_viewAct->actions.size()) : 0;
    const dnt::viewers::ActAction* cur = (m_viewAct && m_actActionIndex >= 0 && m_actActionIndex < total)
                                             ? &m_viewAct->actions[static_cast<std::size_t>(m_actActionIndex)]
                                             : nullptr;
    const int fc = playbackFrameCount();

    // Info line: selected action, linked animation name, resolved mesh/animation.
    {
        char info[1024];
        if (cur) {
            const std::string link = trimCopy(cur->link_ani_name);
            const std::string meshLbl = m_actMeshPath.empty() ? std::string("none (FX/audio only)") : baseNameOf(m_actMeshPath);
            std::string animLbl;
            if (m_meshAnimIndex >= 0 && m_meshChoice >= 0 && m_meshChoice < static_cast<int>(m_meshAniChoices.size())) {
                const auto& a = m_meshAniChoices[static_cast<std::size_t>(m_meshChoice)].second;
                if (m_meshAnimIndex < static_cast<int>(a.animations.size())) {
                    animLbl = a.animations[static_cast<std::size_t>(m_meshAnimIndex)].name;
                }
            }
            if (animLbl.empty()) animLbl = m_actMeshPath.empty() ? "-" : "static pose (no matching ANI)";
            std::snprintf(info, sizeof(info), "[%d/%d] \"%s\"  |  link ANI: %s  |  %u f, %zu signals  |  mesh: %s  |  anim: %s",
                          m_actActionIndex + 1, total, cur->name.c_str(), link.empty() ? "-" : link.c_str(), cur->length,
                          cur->signals.size(), meshLbl.c_str(), animLbl.c_str());
        } else {
            std::snprintf(info, sizeof(info), "ACT: no action selected");
        }
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(info);
    }

    int pendingChild = -1;
    int pendingAction = -1;
    // Row 1: ACT file (compound playlist) + action picker + playback.
    if (m_actChildChoices.size() > 1) {
        ImGui::SetNextItemWidth(200.0f);
        const std::string curChild = (m_actChildIndex >= 0 && m_actChildIndex < static_cast<int>(m_actChildChoices.size()))
                                         ? baseNameOf(m_actChildChoices[static_cast<std::size_t>(m_actChildIndex)].first)
                                         : std::string("(playlist)");
        if (ImGui::BeginCombo("##act_child", curChild.c_str())) {
            for (int i = 0; i < static_cast<int>(m_actChildChoices.size()); ++i) {
                const std::string lbl = baseNameOf(m_actChildChoices[static_cast<std::size_t>(i)].first);
                const bool sel = i == m_actChildIndex;
                if (ImGui::Selectable(lbl.c_str(), sel)) pendingChild = i;
                if (sel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("ACT playlist file");
        ImGui::SameLine();
    }
    {
        char curLbl[448];
        if (cur) {
            std::snprintf(curLbl, sizeof(curLbl), "[%d] %s  (%u f, %zu sig)", m_actActionIndex, cur->name.c_str(), cur->length,
                          cur->signals.size());
        } else {
            std::snprintf(curLbl, sizeof(curLbl), "No actions");
        }
        ImGui::SetNextItemWidth(340.0f);
        if (ImGui::BeginCombo("##act_action", curLbl)) {
            if (m_viewAct) {
                for (int i = 0; i < total; ++i) {
                    const dnt::viewers::ActAction& a = m_viewAct->actions[static_cast<std::size_t>(i)];
                    char item[512];
                    std::snprintf(item, sizeof(item), "[%d] %s  (%u f, %zu sig)", i, a.name.c_str(), a.length, a.signals.size());
                    const bool sel = i == m_actActionIndex;
                    if (ImGui::Selectable(item, sel)) pendingAction = i;
                    if (sel) ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Choose an ACT action to play (linked animation + effects + audio)");
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(m_actActionIndex <= 0);
    if (ImGui::Button("< Prev")) pendingAction = m_actActionIndex - 1;
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Previous action");
    ImGui::SameLine();
    ImGui::BeginDisabled(m_actActionIndex + 1 >= total);
    if (ImGui::Button("Next >")) pendingAction = m_actActionIndex + 1;
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Next action");
    ImGui::SameLine();
    if (ImGui::Button(m_meshPlaying ? "Pause" : "Play")) {
        m_meshPlaying = !m_meshPlaying;
        if (m_meshPlaying) {
            if (fc > 0 && m_meshFrame >= static_cast<float>(fc) - 1e-3f) {
                m_meshFrame = 0.0f;
                m_meshFxSeek = true;
            }
            m_viewerWallTimeValid = false;
        }
        if (m_audioSched) {
            if (m_meshPlaying) m_audioSched->start(m_meshFrame, fc, 1.0f);
            else m_audioSched->pause();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Restart")) {
        m_meshFrame = 0.0f;
        m_meshFxSeek = true;
        m_meshPlaying = true;
        m_viewerWallTimeValid = false;
        if (m_audioSched) {
            m_audioSched->pause();
            m_audioSched->start(0.0f, fc, 1.0f);
        }
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Replay the selected action from frame 0");
    ImGui::SameLine();
    const bool loopToggled = ImGui::Checkbox("Loop", &m_meshLoop);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Loop action at the end (off: stop at last frame)");
    // Turning Loop back on while stopped on the end frame resumes playback from frame 0.
    if (loopToggled && m_meshLoop && !m_meshPlaying && fc > 0 &&
        m_meshFrame >= static_cast<float>(fc - 1) - 1e-3f) {
        m_meshFrame = 0.0f;
        m_meshFxSeek = true;
        m_meshPlaying = true;
        m_viewerWallTimeValid = false;
        if (m_audioSched) {
            m_audioSched->pause();
            m_audioSched->start(0.0f, fc, 1.0f);
        }
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(150.0f);
    {
        const float maxF = static_cast<float>(std::max(0, fc - 1));
        if (!m_meshPlaying && m_meshFrame > maxF) m_meshFrame = maxF;
        if (ImGui::SliderFloat("##act_frame", &m_meshFrame, 0.0f, maxF, "%.0f")) {
            m_meshPlaying = false;
            m_meshFxSeek = true;
            if (m_audioSched) m_audioSched->pause();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("/ %d f", fc);
    }
    // Row 2: view toggles / camera / volume / FX stats.
    draw3DControlsRow();
    dntui::pop_font();

    if (pendingChild >= 0 && pendingChild != m_actChildIndex) {
        if (!loadActChild(pendingChild)) dntui::app_log().error("ACT playlist: failed to load child %d", pendingChild);
    } else if (pendingAction >= 0 && pendingAction != m_actActionIndex) {
        applyActAction(pendingAction);
    }
    ImGui::Separator();
    draw3DCanvas(playbackFrameCount());
}

// ---------------------------------------------------------------------------
// Pack / Repack
// ---------------------------------------------------------------------------

void DntApp::startPackJob() {
    if (jobRunning()) return;
    if (m_jobThread.joinable()) m_jobThread.join();
    const std::string folder = m_packFolder;
    const std::string out = m_packOutput;
    const int level = m_packLevel;
    const bool encrypt = m_packEncrypt;
    if (folder.empty() || out.empty()) {
        m_jobLastMessage = "Select an input folder and an output .pak path first";
        return;
    }
    auto st = std::make_shared<JobState>();
    st->kind = "Pack";
    st->running.store(true);
    m_jobState = st;
    m_jobLastMessage = "Packing...";
    dntui::app_log().info("Pack: '%s' -> '%s' (level %d, encrypt %s)", folder.c_str(), out.c_str(), level, encrypt ? "yes" : "no");
    m_jobThread = std::thread([st, folder, out, level, encrypt]() {
        const auto t0 = std::chrono::steady_clock::now();
        try {
            pak::Stats s = pak::packFolder(pak::utf8ToPath(folder), pak::utf8ToPath(out), level, encrypt);
            const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            std::string msg = s.toString() + " (" + std::to_string(ms) + " ms)";
            {
                std::lock_guard<std::mutex> lk(st->mutex);
                st->summary = msg;
            }
            dntui::app_log().info("Pack finished: %s", msg.c_str());
        } catch (const std::exception& ex) {
            {
                std::lock_guard<std::mutex> lk(st->mutex);
                st->error = ex.what();
            }
            dntui::app_log().error("Pack failed: %s", ex.what());
        }
        st->running.store(false);
        st->done.store(true);
    });
}

void DntApp::startRepackJob() {
    if (!pak::kRepackEnabled) {
        dntui::app_log().warn("%s", pak::kRepackDisabledMessage);
        return;
    }
    if (jobRunning()) return;
    if (m_jobThread.joinable()) m_jobThread.join();
    const std::vector<std::string> inputs = m_repackInputs;
    const std::string outDirUtf8 = m_repackOutput;
    const int level = m_repackLevel;
    const bool encrypt = m_repackEncrypt;
    const unsigned workers = m_repackMultiThread ? 0u : 1u; // 0 = CPU+RAM auto, 1 = single-threaded
    if (inputs.empty() || outDirUtf8.empty()) {
        m_jobLastMessage = "Add input .pak(s) and an output folder first";
        return;
    }
    auto st = std::make_shared<JobState>();
    st->kind = "Repack";
    st->running.store(true);
    m_jobState = st;
    m_jobLastMessage = "Repacking...";
    dntui::app_log().info("Repack: %zu input(s) -> '%s' (keep filenames, level %d, encrypt %s, %u worker(s), CPU %u)",
                          inputs.size(), outDirUtf8.c_str(), level, encrypt ? "yes" : "no",
                          workers ? pak::suggestRepackWorkers() : 1u, std::max(1u, std::thread::hardware_concurrency()));
    m_jobThread = std::thread([st, inputs, outDirUtf8, level, encrypt, workers]() {
        const auto t0 = std::chrono::steady_clock::now();
        try {
            const std::filesystem::path outDir = pak::utf8ToPath(outDirUtf8);
            std::vector<std::filesystem::path> paths;
            paths.reserve(inputs.size());
            for (const std::string& s : inputs) paths.push_back(pak::utf8ToPath(s));
            const std::vector<std::filesystem::path> resolved = pak::resolveInputs(paths);
            pak::Stats total;
            std::size_t done = 0;
            for (const std::filesystem::path& in : resolved) {
                const std::filesystem::path out = outDir / in.filename();
                dntui::app_log().info("Repack [%zu/%zu]: %s -> %s", done + 1, resolved.size(),
                                      pak::pathToUtf8(in).c_str(), pak::pathToUtf8(out).c_str());
                const pak::Stats s = pak::repack({in}, out, level, encrypt, pak::ewaf::DEFAULT_KEY_ID, workers);
                total.files += s.files;
                total.encryptedStripped += s.encryptedStripped;
                total.encryptedOutput += s.encryptedOutput;
                total.inputBytes += s.inputBytes;
                total.outputBytes += s.outputBytes;
                total.decompressedBytes += s.decompressedBytes;
                ++done;
            }
            const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            std::string msg = total.toString() + " (" + std::to_string(done) + " PAKs, " + std::to_string(ms) + " ms)";
            {
                std::lock_guard<std::mutex> lk(st->mutex);
                st->summary = msg;
            }
            dntui::app_log().info("Repack finished: %s", msg.c_str());
        } catch (const std::exception& ex) {
            {
                std::lock_guard<std::mutex> lk(st->mutex);
                st->error = ex.what();
            }
            dntui::app_log().error("Repack failed: %s", ex.what());
        }
        st->running.store(false);
        st->done.store(true);
    });
}

void DntApp::pollJob() {
    if (!m_jobState) return;
    if (m_jobState->done.exchange(false)) {
        std::string summary, error;
        {
            std::lock_guard<std::mutex> lk(m_jobState->mutex);
            summary = m_jobState->summary;
            error = m_jobState->error;
        }
        if (m_jobThread.joinable()) m_jobThread.join();
        if (!error.empty()) m_jobLastMessage = "Failed: " + error;
        else m_jobLastMessage = "Done: " + summary;
    }
}

// ---- Extract to disk (Files panel right-click) -------------------------------------------
void DntApp::extractFileDialog(const std::string& fullPath, const EntryRef& ref) {
    if (jobRunning()) {
        dntui::app_log().warn("Cannot extract while another job is running");
        return;
    }
    const std::size_t slash = fullPath.find_last_of('\\');
    const std::string base = slash == std::string::npos ? fullPath : fullPath.substr(slash + 1);
    std::wstring wideName = dntui::utf8_to_wide(base.c_str());
    std::string dest = dntui::save_file_dialog(dntui::active_window(), L"Extract file",
                                               {{L"All Files (*.*)", L"*.*"}}, L"", wideName.c_str());
    if (dest.empty()) return;
    startExtractJob({{fullPath, ref}}, "", dest, base);
}

void DntApp::extractFolderDialog(const std::string& pathPrefix, const std::string& label) {
    if (jobRunning()) {
        dntui::app_log().warn("Cannot extract while another job is running");
        return;
    }
    std::string dest = dntui::open_folder_dialog(dntui::active_window(), L"Select folder to extract into");
    if (dest.empty()) return;
    auto items = m_workspace.listPrefix(pathPrefix);
    if (items.empty()) {
        dntui::app_log().warn("Extract: no files under '%s'", label.c_str());
        return;
    }
    startExtractJob(std::move(items), dest, "", label);
}

void DntApp::startExtractJob(std::vector<std::pair<std::string, EntryRef>> items, const std::string& destRoot,
                             const std::string& singleDestFile, const std::string& label) {
    if (jobRunning()) return;
    if (m_jobThread.joinable()) m_jobThread.join();
    if (items.empty()) return;
    auto st = std::make_shared<JobState>();
    st->kind = "Extract";
    st->running.store(true);
    m_jobState = st;
    m_jobLastMessage = "Extracting...";
    dntui::app_log().info("Extract: %s (%zu file(s)) -> '%s'", label.c_str(), items.size(),
                          singleDestFile.empty() ? destRoot.c_str() : singleDestFile.c_str());
    const Workspace* ws = &m_workspace;
    m_jobThread = std::thread([st, items = std::move(items), destRoot, singleDestFile, label, ws]() {
        const auto t0 = std::chrono::steady_clock::now();
        try {
            std::size_t ok = 0, failed = 0;
            std::uint64_t bytesTotal = 0;
            std::vector<std::uint8_t> bytes;
            std::string firstError;
            for (const auto& item : items) {
                std::string err;
                if (!ws->read(item.second, bytes, &err)) {
                    if (firstError.empty()) firstError = item.first + ": " + err;
                    ++failed;
                    continue;
                }
                std::filesystem::path dst;
                if (!singleDestFile.empty()) {
                    dst = pak::utf8ToPath(singleDestFile);
                } else {
                    // Keep PAK folder structure under destRoot; strip leading slashes and reject
                    // '..' components so a malformed entry cannot escape the destination.
                    std::filesystem::path rel;
                    std::size_t start = 0;
                    while (start < item.first.size()) {
                        std::size_t end = item.first.find_first_of("\\/", start);
                        if (end == std::string::npos) end = item.first.size();
                        const std::string comp = item.first.substr(start, end - start);
                        if (!comp.empty() && comp != "." && comp != "..") rel /= pak::utf8ToPath(comp);
                        start = end + 1;
                    }
                    if (rel.empty()) {
                        if (firstError.empty()) firstError = item.first + ": invalid destination path";
                        ++failed;
                        continue;
                    }
                    dst = pak::utf8ToPath(destRoot) / rel;
                }
                try {
                    pak::writeFileBytes(dst, bytes.data(), bytes.size(), true);
                    bytesTotal += bytes.size();
                    ++ok;
                } catch (const std::exception& ex) {
                    if (firstError.empty()) firstError = item.first + ": " + ex.what();
                    ++failed;
                }
            }
            const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            std::string msg = std::to_string(ok) + " file(s), " + std::to_string(bytesTotal) + " bytes";
            if (failed != 0) msg += ", " + std::to_string(failed) + " failed";
            msg += " (" + std::to_string(ms) + " ms)";
            {
                std::lock_guard<std::mutex> lk(st->mutex);
                if (failed != 0 && ok == 0) st->error = firstError.empty() ? "extract failed" : firstError;
                else st->summary = msg;
            }
            if (failed != 0) {
                dntui::app_log().warn("Extract finished with %zu failure(s): %s%s%s", failed, msg.c_str(),
                                      firstError.empty() ? "" : " | first: ", firstError.c_str());
            } else {
                dntui::app_log().info("Extract finished: %s", msg.c_str());
            }
        } catch (const std::exception& ex) {
            {
                std::lock_guard<std::mutex> lk(st->mutex);
                st->error = ex.what();
            }
            dntui::app_log().error("Extract failed: %s", ex.what());
        }
        st->running.store(false);
        st->done.store(true);
    });
}

// ---------------------------------------------------------------------------
// Panel drawing
// ---------------------------------------------------------------------------

void DntApp::cancelPakEncScan() {
    m_pakEncCancel.store(true);
    if (m_pakEncThread.joinable()) m_pakEncThread.join();
    m_pakEncStats.reset();
    m_pakEncCount = 0;
    m_pakEncScanRunning.store(false);
    m_pakEncScanDone.store(0);
}

// Counts EwAF256-encrypted effective files per PAK using 16-byte header probes (8 worker threads).
// This touches ~0.4-1 s worth of I/O for all 32 client PAKs; batched 64 KiB reads would be ~75 s.
void DntApp::startPakEncScan() {
    if (m_pakEncScanRunning.load() || m_workspace.empty() || m_pakEncStats) return;
    const std::size_t count = m_workspace.pakCount();
    m_pakEncStats.reset(new PakEncInfo[count]);
    m_pakEncCount = count;
    for (std::size_t i = 0; i < count; ++i) {
        m_pakEncStats[i].name = m_workspace.pakNames()[i];
    }
    m_pakEncCancel.store(false);
    m_pakEncScanDone.store(0);
    m_pakEncScanRunning.store(true);
    const auto t0 = std::chrono::steady_clock::now();
    m_pakEncThread = std::thread([this, t0]() {
        std::atomic<std::size_t> next{0};
        const unsigned workers = std::max(1u, std::min(8u, std::thread::hardware_concurrency()));
        auto worker = [&]() {
            for (;;) {
                const std::size_t pi = next.fetch_add(1, std::memory_order_relaxed);
                if (pi >= m_pakEncCount || m_pakEncCancel.load(std::memory_order_relaxed)) break;
                const pak::PakFile* pf = m_workspace.pakFile(static_cast<int>(pi));
                PakEncInfo& out = m_pakEncStats[pi];
                if (pf) {
                    std::size_t files = 0, enc = 0;
                    for (std::size_t idx : pf->effectiveEntryIndices()) {
                        const pak::Entry& e = pf->entry(idx);
                        if (e.isTombstone()) continue;
                        ++files;
                        if (pf->isEncrypted(e)) ++enc;
                    }
                    out.files = files;
                    out.encrypted = enc;
                }
                out.done = true;
                m_pakEncScanDone.fetch_add(1, std::memory_order_relaxed);
            }
        };
        std::vector<std::thread> pool;
        pool.reserve(workers - 1);
        for (unsigned w = 0; w + 1 < workers; ++w) pool.emplace_back(worker);
        worker();
        for (auto& w : pool) w.join();
        if (!m_pakEncCancel.load()) {
            std::size_t total = 0, encrypted = 0;
            for (std::size_t i = 0; i < m_pakEncCount; ++i) {
                total += m_pakEncStats[i].files;
                encrypted += m_pakEncStats[i].encrypted;
            }
            const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            dntui::app_log().info("Encryption scan: %zu/%zu files (%.2f%%) in %lld ms", encrypted, total,
                                  total ? 100.0 * static_cast<double>(encrypted) / static_cast<double>(total) : 0.0, ms);
        }
        m_pakEncScanRunning.store(false);
    });
}

void DntApp::drawFilesPanel() {
    DNTOOLS_TRACY_ZONE_N("UI.drawFilesPanel");
    // NOTE: no action-button row here: Open/Folder/Pack/Repack/Close live in the main toolbar
    // and File menu; duplicating them inside the Files panel was redundant.
    if (m_pendingStartup) {
        m_pendingStartup = false;
        const std::vector<std::string> paks = std::move(m_pendingStartupPaks);
        const std::string file = std::move(m_pendingStartupFile);
        const std::string anim = std::move(m_pendingStartupAnim);
        m_pendingStartupPaks.clear();
        m_pendingStartupFile.clear();
        m_pendingStartupAnim.clear();
        if (!paks.empty()) loadPaks(paks);
        if (!file.empty() && !m_workspace.empty()) {
            EntryRef ref = m_workspace.find(file);
            if (ref.pak >= 0) {
                selectFile(ref, file);
            } else {
                EntryRef fref;
                std::string found;
                if (m_workspace.findFile(file, fref, &found)) selectFile(fref, found);
                else dntui::app_log().warn("Startup file not found in loaded PAKs: %s", file.c_str());
            }
            if (!anim.empty() && m_kind == ViewerKind::Mesh && !m_meshAniChoices.empty()) {
                const std::string needle = lowerAscii(anim);
                bool foundAnim = false;
                for (int ci = 0; ci < static_cast<int>(m_meshAniChoices.size()) && !foundAnim; ++ci) {
                    const auto& anims = m_meshAniChoices[static_cast<std::size_t>(ci)].second.animations;
                    for (int ai = 0; ai < static_cast<int>(anims.size()); ++ai) {
                        if (lowerAscii(anims[static_cast<std::size_t>(ai)].name).find(needle) != std::string::npos) {
                            m_meshChoice = ci;
                            m_meshAnimIndex = ai;
                            m_meshFrame = 0.0f;
                            reloadMeshScene();
                            foundAnim = true;
                            break;
                        }
                    }
                }
                if (!foundAnim) {
                    for (int ci = 0; ci < static_cast<int>(m_meshAniChoices.size()); ++ci) {
                        if (lowerAscii(m_meshAniChoices[static_cast<std::size_t>(ci)].first).find(needle) != std::string::npos) {
                            m_meshChoice = ci;
                            m_meshAnimIndex = 0;
                            m_meshFrame = 0.0f;
                            reloadMeshScene();
                            foundAnim = true;
                            break;
                        }
                    }
                }
                if (!foundAnim) dntui::app_log().warn("Startup animation '%s' not found", anim.c_str());
            }
            if (!anim.empty() && m_kind == ViewerKind::Act && m_viewAct) {
                if (!selectActActionByName(anim)) dntui::app_log().warn("Startup ACT action '%s' not found", anim.c_str());
            }
        }
    }
    dntui::push_ui_font();
    if (!m_workspace.empty()) {
        char info[256];
        std::snprintf(info, sizeof(info), "%zu PAK%s  \xE2\x80\xA2  %zu files", m_workspace.pakCount(), m_workspace.pakCount() == 1 ? "" : "s",
                      m_workspace.fileCount());
        ImGui::TextUnformatted(info);
        if (ImGui::BeginPopupContextItem("##files_info_ctx")) {
            if (ImGui::MenuItem("Extract all files...")) extractFolderDialog("", "all files");
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Extensions...")) ImGui::OpenPopup("##ext_stats");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show total file count for each extension (click one to filter)");
        ImGui::SameLine();
        if (ImGui::Button("Info")) {
            ImGui::OpenPopup("##pak_info");
            startPakEncScan();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Per-PAK EwAF256 encryption percentage");
        if (ImGui::BeginPopup("##pak_info")) {
            const bool scanning = m_pakEncScanRunning.load();
            std::size_t total = 0, encrypted = 0;
            for (std::size_t i = 0; i < m_pakEncCount; ++i) {
                total += m_pakEncStats[i].files;
                encrypted += m_pakEncStats[i].encrypted;
            }
            ImGui::TextUnformatted("EwAF256 encryption by PAK");
            ImGui::Separator();
            if (scanning) {
                ImGui::TextDisabled("Scanning %zu / %zu PAKs...", m_pakEncScanDone.load(), m_pakEncCount);
                ImGui::SameLine();
                if (ImGui::SmallButton("Cancel")) m_pakEncCancel.store(true);
            } else if (m_pakEncStats) {
                ImGui::Text("%zu / %zu files (%.2f%%)", encrypted, total,
                            total ? 100.0 * static_cast<double>(encrypted) / static_cast<double>(total) : 0.0);
            }
            ImGui::Separator();
            ImGui::SetNextWindowScroll(ImVec2(0.0f, 0.0f)); // start at Resource00, not at the bottom
            ImGui::BeginChild("##pak_info_list", ImVec2(340.0f, 360.0f), false);
            for (std::size_t i = 0; i < m_pakEncCount; ++i) {
                const PakEncInfo& s = m_pakEncStats[i];
                char line[256];
                if (s.done) {
                    std::snprintf(line, sizeof(line), "%-18s  %6.1f%%  (%zu / %zu)", s.name.c_str(),
                                  s.files ? 100.0 * static_cast<double>(s.encrypted) / static_cast<double>(s.files) : 0.0,
                                  s.encrypted, s.files);
                } else {
                    std::snprintf(line, sizeof(line), "%-18s  scanning...", s.name.c_str());
                }
                ImGui::TextUnformatted(line);
            }
            ImGui::EndChild();
            ImGui::EndPopup();
        }
        if (ImGui::BeginPopup("##ext_stats")) {
            const auto& counts = m_workspace.extensionCounts();
            ImGui::TextDisabled("%zu files in %zu types", m_workspace.fileCount(), counts.size());
            ImGui::Separator();
            ImGui::BeginChild("##ext_list", ImVec2(260.0f, 360.0f), false);
            for (const auto& kv : counts) {
                const std::string& key = kv.first;
                char line[320];
                std::snprintf(line, sizeof(line), "%s  (%zu)", key.c_str(), kv.second);
                ImGui::PushID(key.c_str());
                if (ImGui::Selectable(line)) {
                    const std::string pat = (!key.empty() && key[0] == '.') ? ("*" + key) : key;
                    std::snprintf(m_filterBuf, sizeof(m_filterBuf), "%s", pat.c_str());
                    ImGui::CloseCurrentPopup();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Filter by %s", key.c_str());
                ImGui::PopID();
            }
            ImGui::EndChild();
            ImGui::EndPopup();
        }
    } else {
        ImGui::TextDisabled("No PAK loaded. Use Open PAK / Open Folder (or Open Folder of PAKs).");
    }

    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##file_filter", "Filter: *.skn  *.dds;*.msh  name?  (; = OR)", m_filterBuf,
                             sizeof(m_filterBuf));
    dntui::pop_font();

    if (m_workspace.empty()) return;

    const std::string current = m_filterBuf;
    if (current != m_lastFilter) updateFilterResults();

    if (!m_lastFilter.empty()) {
        if (m_filterResults.empty()) {
            ImGui::TextDisabled("No matching files");
            return;
        }
        char note[128];
        std::snprintf(note, sizeof(note), "%zu match%s%s", m_filterResults.size(), m_filterResults.size() == 1 ? "" : "es",
                      m_filterTruncated ? " (first 50000 shown)" : "");
        ImGui::TextDisabled("%s", note);
        if (m_filterRowsDirty) flattenFilterTree();
        ImGui::BeginChild("##filter_tree", ImVec2(0, 0), false, ImGuiWindowFlags_HorizontalScrollbar);
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(m_filterRows.size()));
        const float baseX = ImGui::GetCursorPosX();
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const FilterRow& row = m_filterRows[static_cast<std::size_t>(i)];
                ImGui::SetCursorPosX(baseX + static_cast<float>(row.depth) * 14.0f);
                if (row.file) {
                    const FileNode& f = *row.file;
                    const std::string fullPath = row.dir->path + f.name;
                    const bool selected = f.ref.pak == m_currentRef.pak && f.ref.entry == m_currentRef.entry && fullPath == m_currentPath;
                    ImGui::PushID(fullPath.c_str());
                    if (ImGui::Selectable(f.name.c_str(), selected, ImGuiSelectableFlags_SpanAvailWidth)) {
                        selectFile(f.ref, fullPath);
                    }
                    if (ImGui::BeginPopupContextItem("##filter_file_ctx")) {
                        if (ImGui::MenuItem("Extract file...")) extractFileDialog(fullPath, f.ref);
                        ImGui::EndPopup();
                    }
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("%s\n%llu bytes", fullPath.c_str(), static_cast<unsigned long long>(f.size));
                    }
                    ImGui::PopID();
                } else {
                    const FilterNode& d = *row.dir;
                    const bool collapsed = m_filterCollapsed.count(d.path) != 0;
                    const std::string label = (collapsed ? "> " : "v ") + d.name;
                    ImGui::PushID(d.path.c_str());
                    if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_SpanAvailWidth)) {
                        if (collapsed) m_filterCollapsed.erase(d.path);
                        else m_filterCollapsed.insert(d.path);
                        m_filterRowsDirty = true;
                    }
                    if (ImGui::BeginPopupContextItem("##filter_dir_ctx")) {
                        if (ImGui::MenuItem("Extract folder...")) extractFolderDialog(d.path, d.name);
                        ImGui::EndPopup();
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", d.path.c_str());
                    ImGui::PopID();
                }
            }
        }
        ImGui::EndChild();
        return;
    }

    ImGui::BeginChild("##file_tree", ImVec2(0, 0), false, ImGuiWindowFlags_HorizontalScrollbar);
    const DirNode* root = m_workspace.root();
    if (root) drawFileTreeDir(*root, "");
    if (ImGui::BeginPopupContextWindow("##tree_ctx", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
        if (ImGui::MenuItem("Extract all files...")) extractFolderDialog("", "all files");
        ImGui::EndPopup();
    }
    ImGui::EndChild();
}

void DntApp::drawFileTreeDir(const DirNode& dir, const std::string& pathPrefix) {
    for (const auto& childPtr : dir.dirs) {
        const DirNode& child = *childPtr;
        ImGui::PushID(&child);
        // Single click anywhere on the row toggles the folder: no OpenOnArrow (that limits toggling
        // to the arrow itself) and no OpenOnDoubleClick. SpanAvailWidth stretches the item's hit
        // rect (and hover highlight) across the full available row width, including empty space to
        // the right of the name. The arrow still toggles on mouse-down; the rest on click-release.
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth;
        if (child.dirs.empty() && child.files.empty()) flags |= ImGuiTreeNodeFlags_Leaf;
        const std::string label = child.name.empty() ? "/" : child.name;
        const std::string childPath = pathPrefix + child.name + "\\";
        const bool nodeOpen = ImGui::TreeNodeEx("##dir", flags, "%s", label.c_str());
        if (ImGui::BeginPopupContextItem("##dir_ctx")) {
            if (ImGui::MenuItem("Extract folder...")) extractFolderDialog(childPath, child.name);
            ImGui::EndPopup();
        }
        if (nodeOpen) {
            drawFileTreeDir(child, childPath);
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    const std::size_t maxFiles = 5000;
    const std::size_t fileCount = std::min(dir.files.size(), maxFiles);
    for (std::size_t i = 0; i < fileCount; ++i) {
        const FileNode& f = dir.files[i];
        const std::string fullPath = pathPrefix + f.name;
        const bool selected = f.ref.pak == m_currentRef.pak && f.ref.entry == m_currentRef.entry && fullPath == m_currentPath;
        ImGui::PushID(&f);
        if (ImGui::Selectable(f.name.c_str(), selected)) {
            selectFile(f.ref, fullPath);
        }
        if (ImGui::BeginPopupContextItem("##file_ctx")) {
            if (ImGui::MenuItem("Extract file...")) extractFileDialog(fullPath, f.ref);
            ImGui::EndPopup();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s\n%llu bytes", fullPath.c_str(), static_cast<unsigned long long>(f.size));
        }
        ImGui::PopID();
    }
    if (dir.files.size() > maxFiles) {
        ImGui::TextDisabled("... %zu more files (use the filter box)", dir.files.size() - maxFiles);
    }
}

void DntApp::updateFilterResults() {
    m_lastFilter = m_filterBuf;
    const std::string q = trimCopy(m_lastFilter);
    m_filterResults.clear();
    m_filterTruncated = false;
    m_filterTree.reset();
    m_filterRows.clear();
    m_filterCollapsed.clear();
    m_filterRowsDirty = true;
    if (q.empty()) return;
    constexpr std::size_t kFilterLimit = 50000;
    m_filterResults = m_workspace.search(q, kFilterLimit);
    if (m_filterResults.size() >= kFilterLimit) m_filterTruncated = true;
    buildFilterTree();
    flattenFilterTree();
}

void DntApp::buildFilterTree() {
    m_filterTree = std::make_unique<FilterNode>();
    for (const auto& item : m_filterResults) {
        const std::string& path = item.first;
        FilterNode* node = m_filterTree.get();
        std::size_t pos = 0;
        while (pos < path.size()) {
            const std::size_t sep = path.find('\\', pos);
            if (sep == std::string::npos) {
                FileNode fn;
                fn.name = path.substr(pos);
                fn.ref = item.second;
                const pak::Entry* e = m_workspace.entry(item.second);
                fn.size = e ? e->decompressedSize : 0;
                node->files.push_back(std::move(fn));
                break;
            }
            const std::string dirName = path.substr(pos, sep - pos);
            FilterNode* child = nullptr;
            for (auto& c : node->dirs) {
                if (c->name == dirName) {
                    child = c.get();
                    break;
                }
            }
            if (!child) {
                auto nc = std::make_unique<FilterNode>();
                nc->name = dirName;
                nc->path = path.substr(0, sep + 1);
                child = nc.get();
                node->dirs.push_back(std::move(nc));
            }
            node = child;
            pos = sep + 1;
        }
    }
    // Sort dirs before files like the main tree (iterative stack keeps deep trees safe).
    std::vector<FilterNode*> stack;
    stack.push_back(m_filterTree.get());
    while (!stack.empty()) {
        FilterNode* n = stack.back();
        stack.pop_back();
        std::sort(n->dirs.begin(), n->dirs.end(),
                  [](const std::unique_ptr<FilterNode>& a, const std::unique_ptr<FilterNode>& b) {
                      return a->name < b->name;
                  });
        std::sort(n->files.begin(), n->files.end(),
                  [](const FileNode& a, const FileNode& b) { return a.name < b.name; });
        for (auto& c : n->dirs) stack.push_back(c.get());
    }
}

void DntApp::flattenFilterTree() {
    m_filterRows.clear();
    if (m_filterTree) flattenFilterNode(*m_filterTree, 0);
    m_filterRowsDirty = false;
}

void DntApp::flattenFilterNode(const FilterNode& dir, int depth) {
    for (const auto& c : dir.dirs) {
        m_filterRows.push_back(FilterRow{depth, c.get(), nullptr});
        if (m_filterCollapsed.count(c->path) == 0) flattenFilterNode(*c, depth + 1);
    }
    for (const auto& f : dir.files) {
        m_filterRows.push_back(FilterRow{depth, &dir, &f});
    }
}

void DntApp::drawDntToolbar() {
    m_rowHeight = m_grid.row_height(); // keep slider in sync when row height was dragged in the grid
    dntui::push_ui_font();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(m_dntJobRunning.load() ? m_dntJobStatus.c_str() : dntInfoLine().c_str());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(200.0f);
    const bool enter = ImGui::InputTextWithHint("##dnt_search", "Search all columns...", m_searchBuf, sizeof(m_searchBuf),
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (m_dntJobRunning.load()) {
        if (ImGui::Button("Cancel")) cancelDntJob();
    } else if (ImGui::Button("Clear")) {
        m_searchBuf[0] = 0;
        applySearch("");
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("Connect IDs", &m_connectIds)) {
        if (m_view) m_view->setConnectIds(m_connectIds);
        m_grid.refresh();
        updateDetails();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Resolve ids that reference rows of other DNT tables (inter-table links)");
    ImGui::SameLine();
    if (ImGui::Checkbox("Auto-fit all", &m_autoFitAll)) {
        m_grid.auto_fit_all_enabled = m_autoFitAll;
        if (m_autoFitAll) m_grid.auto_fit_all();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Fit all columns to their content widths (sampled for speed).\nDouble-click any header separator to fit one column; drag separators to resize.");
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(92.0f);
    if (ImGui::SliderFloat("##rowh", &m_rowHeight, 16.0f, 48.0f, "Row %.0f")) {
        m_grid.set_row_height(m_rowHeight);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Row height (vertical); drag the header's bottom border too; double-click it to reset");
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f);
    if (ImGui::BeginCombo("##export", "Export")) {
        if (ImGui::Selectable("CSV (.csv)...")) exportDnt(dnt::ExportFormat::Csv);
        if (ImGui::Selectable("Excel (.xlsx)...")) exportDnt(dnt::ExportFormat::Xlsx);
        if (ImGui::Selectable("XML (.xml)...")) exportDnt(dnt::ExportFormat::Xml);
        ImGui::EndCombo();
    }
    dntui::pop_font();
    if (enter) applySearch(m_searchBuf);
}

void DntApp::drawDntCanvas() {
    DNTOOLS_TRACY_ZONE_N("UI.drawDntCanvas");
    const float lineH = ImGui::GetTextLineHeightWithSpacing();
    const float detailsH = std::max(34.0f, lineH * 2.2f + 12.0f);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float gridH = std::max(80.0f, avail.y - detailsH);
    m_grid.draw("##dnt_grid", ImVec2(avail.x, gridH));
    ImGui::Separator();
    dntui::push_mono_font();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(dntui::palette::detail));
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(m_details.empty() ? "Select a cell to see its full value and references." : m_details.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    dntui::pop_font();
    if (!m_detailsRef.empty()) {
        const std::string base = baseNameOf(m_detailsRef);
        ImGui::SameLine();
        if (ImGui::Button(("Open " + base + "##dnt_ref").c_str())) openDetailsReference();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open referenced file in DNTool:\n%s", m_detailsRef.c_str());
    }
}

// Toggles the rendered-viewer "Binary" inspection mode. The decoded viewer state (m_kind and
// all viewer data) is left untouched; only m_binaryView switches the body to the hex view.
void DntApp::toggleBinaryView() {
    if (m_binaryView) {
        m_binaryView = false;
        std::vector<std::uint8_t>().swap(m_binaryBytes);
        return;
    }
    m_binaryBytes.clear();
    std::string err;
    if (!m_workspace.read(m_currentRef, m_binaryBytes, &err)) {
        m_binaryBytes.clear();
        m_textView.set_text("Failed to read " + m_currentPath + ":\n" + err);
        dntui::app_log().error("Binary view read failed: %s: %s", m_currentPath.c_str(), err.c_str());
    } else {
        m_textView.set_text(buildHexPreview(m_currentPath, m_binaryBytes.data(), m_binaryBytes.size()));
    }
    m_binaryView = true;
}

void DntApp::drawViewerPanel() {
    DNTOOLS_TRACY_ZONE_N("UI.drawViewerPanel");
    pollJob();
    if (m_kind == ViewerKind::None) {
        dntui::push_ui_font();
        ImGui::TextDisabled("Select a file in the Files panel, or open a PAK (File > Open PAK / Open folder of PAKs).");
        dntui::pop_font();
        drawDialogs();
        return;
    }

    // Rendered/decoded viewers can switch to a raw hex+ASCII inspection of the file.
    const bool canBinary = m_kind == ViewerKind::Dnt || m_kind == ViewerKind::Image || m_kind == ViewerKind::Mesh ||
                           m_kind == ViewerKind::Act || m_kind == ViewerKind::Ui || m_kind == ViewerKind::EtWorld;
    const char* binLabel = m_binaryView ? "Back to viewer" : "Binary";
    dntui::push_ui_font();
    ImGui::AlignTextToFramePadding();
    {
        const ImGuiStyle& style = ImGui::GetStyle();
        const float spacing = style.ItemSpacing.x;
        const float binW = canBinary ? ImGui::CalcTextSize(binLabel).x + style.FramePadding.x * 2.0f + spacing : 0.0f;
        std::string pakTag;
        if (const std::string* pn = m_workspace.pakName(m_currentRef)) pakTag = "[" + *pn + "]";
        const float pakW = pakTag.empty() ? 0.0f : ImGui::CalcTextSize(pakTag.c_str()).x + spacing;
        const float availW = ImGui::GetContentRegionAvail().x;
        // Keep the [pak] tag and the toggle visible: left-truncate a path that would push them off-panel.
        float pathBudget = availW - binW - pakW;
        std::string shownPath = m_currentPath;
        if (pathBudget >= 60.0f && ImGui::CalcTextSize(shownPath.c_str()).x > pathBudget) {
            const float ellipsisW = ImGui::CalcTextSize("...").x;
            std::size_t cut = 0;
            while (cut < shownPath.size() &&
                   ImGui::CalcTextSize(shownPath.c_str() + cut).x + ellipsisW > pathBudget) {
                const unsigned char c = static_cast<unsigned char>(shownPath[cut]);
                std::size_t step = 1;
                if ((c & 0xE0) == 0xC0) step = 2;
                else if ((c & 0xF0) == 0xE0) step = 3;
                else if ((c & 0xF8) == 0xF0) step = 4;
                cut += std::min(step, shownPath.size() - cut);
            }
            shownPath = "..." + shownPath.substr(cut);
        }
        ImGui::TextUnformatted(shownPath.c_str());
        if (!pakTag.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", pakTag.c_str());
        }
        if (canBinary) {
            ImGui::SameLine();
            if (ImGui::Button(binLabel)) toggleBinaryView();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Inspect the raw file bytes (hex + ASCII, first 64 KiB)");
        }
    }
    dntui::pop_font();
    ImGui::Separator();

    if (m_binaryView) {
        m_textView.draw("##binary_view", ImGui::GetContentRegionAvail());
        drawDialogs();
        return;
    }

    if (m_kind == ViewerKind::Dnt) {
        pollDntJob();
        if (m_relationsReady.exchange(false)) {
            m_grid.refresh();
            if (m_autoFitAll) m_grid.auto_fit_all();
            updateDetails();
        }
        drawDntToolbar();
        ImGui::Separator();
        drawDntCanvas();
    } else if (m_kind == ViewerKind::Image) {
        drawImageView();
    } else if (m_kind == ViewerKind::Mesh) {
        drawMeshViewer();
    } else if (m_kind == ViewerKind::Act) {
        drawActViewer();
    } else if (m_kind == ViewerKind::Ui) {
        drawUiViewer();
    } else if (m_kind == ViewerKind::EtWorld) {
        drawEtWorldViewer();
    } else {
        m_textView.draw("##text_view", ImGui::GetContentRegionAvail());
    }
    drawDialogs();
}

void DntApp::drawLogPanel() {
    dntui::app_log().draw("##app_log", ImGui::GetContentRegionAvail());
}

void DntApp::drawPackDialog() {
    if (m_requestPackDialog) {
        m_requestPackDialog = false;
        m_jobLastMessage.clear();
        ImGui::OpenPopup("Pack folder into PAK##pack_dlg");
    }
    bool open = true;
    if (ImGui::BeginPopupModal("Pack folder into PAK##pack_dlg", &open, ImGuiWindowFlags_AlwaysAutoResize)) {
        dntui::push_ui_font();
        ImGui::SetNextItemWidth(520.0f);
        ImGui::InputText("Source folder", m_packFolder, sizeof(m_packFolder));
        ImGui::SameLine();
        if (ImGui::Button("Select...")) {
            std::string dir = dntui::open_folder_dialog(dntui::active_window(), L"Select folder to pack");
            if (!dir.empty()) {
                std::snprintf(m_packFolder, sizeof(m_packFolder), "%s", dir.c_str());
                if (m_packOutput[0] == 0) {
                    std::string out = dir + ".pak";
                    std::snprintf(m_packOutput, sizeof(m_packOutput), "%s", out.c_str());
                }
            }
        }
        ImGui::SetNextItemWidth(520.0f);
        ImGui::InputText("Output .pak", m_packOutput, sizeof(m_packOutput));
        ImGui::SameLine();
        if (ImGui::Button("Browse...")) {
            std::string p = dntui::save_file_dialog(dntui::active_window(), L"Save PAK as",
                                                    {{L"Dragon Nest PAK (*.pak)", L"*.pak"}}, L"pak");
            if (!p.empty()) std::snprintf(m_packOutput, sizeof(m_packOutput), "%s", p.c_str());
        }
        ImGui::SliderInt("Compression level", &m_packLevel, 0, 12);
        ImGui::Checkbox("Encrypt with EwAF256", &m_packEncrypt);
        const bool running = jobRunning();
        ImGui::BeginDisabled(running);
        if (ImGui::Button("Pack")) startPackJob();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(running);
        if (ImGui::Button("Close") || !open) ImGui::CloseCurrentPopup();
        ImGui::EndDisabled();
        if (running) ImGui::TextUnformatted("Packing...");
        else if (!m_jobLastMessage.empty()) ImGui::TextWrapped("%s", m_jobLastMessage.c_str());
        dntui::pop_font();
        ImGui::EndPopup();
    }
}

void DntApp::drawRepackDialog() {
    if (!pak::kRepackEnabled) return;
    if (m_requestRepackDialog) {
        m_requestRepackDialog = false;
        m_jobLastMessage.clear();
        ImGui::OpenPopup("Repack / strip encryption##repack_dlg");
    }
    bool open = true;
    if (ImGui::BeginPopupModal("Repack / strip encryption##repack_dlg", &open, ImGuiWindowFlags_AlwaysAutoResize)) {
        dntui::push_ui_font();
        // Prominent caution for the destructive Repack / strip-encryption workflow.
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.68f, 0.22f, 1.0f));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 560.0f);
        ImGui::TextUnformatted("Backup your files before testing this unless you know what you're doing.");
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        ImGui::Spacing();
        ImGui::Text("Inputs: %zu .pak file(s)", m_repackInputs.size());
        if (ImGui::Button("Add PAKs...")) {
            auto files = dntui::open_files_dialog(dntui::active_window(), L"Add input PAKs",
                                                  {{L"Dragon Nest PAK (*.pak)", L"*.pak"}});
            for (const std::string& f : files) {
                if (std::find(m_repackInputs.begin(), m_repackInputs.end(), f) == m_repackInputs.end()) m_repackInputs.push_back(f);
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Add Folder...")) {
            std::string dir = dntui::open_folder_dialog(dntui::active_window(), L"Add PAKs from folder");
            if (!dir.empty()) {
                std::error_code ec;
                std::filesystem::path d = pak::utf8ToPath(dir);
                if (std::filesystem::is_directory(d, ec)) {
                    std::vector<std::string> found;
                    for (const auto& de : std::filesystem::directory_iterator(d, ec)) {
                        if (!de.is_regular_file(ec)) continue;
                        if (lowerAscii(pak::pathToUtf8(de.path().extension())) == ".pak") found.push_back(pak::pathToUtf8(de.path()));
                    }
                    std::sort(found.begin(), found.end());
                    for (const std::string& f : found) {
                        if (std::find(m_repackInputs.begin(), m_repackInputs.end(), f) == m_repackInputs.end()) m_repackInputs.push_back(f);
                    }
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear")) m_repackInputs.clear();
        if (ImGui::BeginChild("##repack_inputs", ImVec2(520.0f, 90.0f), true)) {
            for (std::size_t i = 0; i < m_repackInputs.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                ImGui::TextUnformatted(m_repackInputs[i].c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("x")) {
                    m_repackInputs.erase(m_repackInputs.begin() + static_cast<std::ptrdiff_t>(i));
                    ImGui::PopID();
                    break;
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        ImGui::SetNextItemWidth(520.0f);
        ImGui::InputText("Output folder", m_repackOutput, sizeof(m_repackOutput));
        ImGui::SameLine();
        if (ImGui::Button("Browse...")) {
            std::string p = dntui::open_folder_dialog(dntui::active_window(), L"Select output folder for repacked PAKs");
            if (!p.empty()) std::snprintf(m_repackOutput, sizeof(m_repackOutput), "%s", p.c_str());
        }
        ImGui::TextDisabled("Each input keeps its name: Resource01.pak -> <folder>\\Resource01.pak (no combined PAK)");
        ImGui::SliderInt("Compression level", &m_repackLevel, 0, 12);
        ImGui::Checkbox("Multi-threaded (uses all available CPU)", &m_repackMultiThread);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("WARNING: auto-selects CPU+memory-aware worker count (up to 16 threads) to speed up repacking.\n"
                              "This will push CPU usage to 100%% and increases RAM usage (roughly 25 MB per worker + batch buffers).\n"
                              "Off (default) = single-threaded streaming with minimal memory.\n"
                              "Setting is saved automatically.");
        }
        ImGui::Checkbox("Encrypt with EwAF256 (unchecked = strip encryption)", &m_repackEncrypt);
        const bool running = jobRunning();
        ImGui::BeginDisabled(running);
        if (ImGui::Button("Repack / Strip")) startRepackJob();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(running);
        if (ImGui::Button("Close") || !open) ImGui::CloseCurrentPopup();
        ImGui::EndDisabled();
        if (running) ImGui::TextUnformatted("Repacking...");
        else if (!m_jobLastMessage.empty()) ImGui::TextWrapped("%s", m_jobLastMessage.c_str());
        dntui::pop_font();
        ImGui::EndPopup();
    }
}

void DntApp::drawDialogs() {
    drawPackDialog();
    drawRepackDialog();
}

std::string DntApp::statusText() const {
    char buf[512];
    const char* view = "none";
    switch (m_kind) {
        case ViewerKind::None: view = "none"; break;
        case ViewerKind::Dnt: view = "DNT"; break;
        case ViewerKind::Text: view = "text"; break;
        case ViewerKind::Image: view = "DDS image"; break;
        case ViewerKind::Mesh: view = "3D mesh"; break;
        case ViewerKind::Act: view = "ACT"; break;
        case ViewerKind::Ui: view = "UI layout"; break;
        case ViewerKind::EtWorld: view = "EtWorld"; break;
        case ViewerKind::Default: view = "bytes"; break;
    }
    if (jobRunning()) {
        std::snprintf(buf, sizeof(buf), "PAKs: %zu  |  Files: %zu  |  Viewer: %s  |  Job running...", m_workspace.pakCount(),
                      m_workspace.fileCount(), view);
    } else {
        std::snprintf(buf, sizeof(buf), "PAKs: %zu  |  Files: %zu  |  Viewer: %s  |  %s", m_workspace.pakCount(),
                      m_workspace.fileCount(), view, m_currentName.empty() ? "-" : m_currentName.c_str());
    }
    return buf;
}

// ===========================================================================
// Entry point used by main.cpp
// ===========================================================================

void DntApp::openStartup(const std::vector<std::string>& pakPaths, const std::string& openFilePath,
                         const std::string& animName) {
    m_pendingStartupPaks = pakPaths;
    m_pendingStartupFile = openFilePath;
    m_pendingStartupAnim = animName;
    m_pendingStartup = !pakPaths.empty() || !openFilePath.empty();
}

void DntApp::applyPersisted(const dntui::PersistedState& st) {
    m_connectIds = st.connect_ids;
    m_autoFitAll = st.auto_fit_all;
    m_rowHeight = std::clamp(st.row_height, dntui::kMinRowHeight, dntui::kMaxRowHeight);
    m_meshGrid = st.mesh_grid;
    m_repackMultiThread = st.repack_multi_thread;
    dntui::app_log().wrap = st.log_wrap;
}

void DntApp::syncPersisted(dntui::PersistedState& st) const {
    st.connect_ids = m_connectIds;
    st.auto_fit_all = m_autoFitAll;
    st.row_height = m_rowHeight;
    st.mesh_grid = m_meshGrid;
    st.repack_multi_thread = m_repackMultiThread;
    st.log_wrap = dntui::app_log().wrap;
}

// Restores the first-run docking layout: Files | Viewer split (Files 22% / Viewer 78%), with Logs
// docked under Files (Files 68% / Logs 32%). Rebuilds the whole ImWindow docking tree from a
// default layout JSON, so it works no matter how panels are currently docked/floated/tabbed and
// also clears any dragged splitter ratios. Called between frames by runApp (see requestResetLayout).
void DntApp::resetDefaultLayout() {
    ImWindow::ImwWindowManager* mgr = ImWindow::ImwWindowManager::GetInstance();
    if (!mgr || !mgr->GetMainPlatformWindow()) return;
    ImWindow::ImwPlatformWindow* mainWin = mgr->GetMainPlatformWindow();

    // ImWindow's layout JSON carries the main window bounds; temporarily return to the normal
    // state so the JSON records the true restore rectangle (EasyWindow has no restore-bounds getter).
    const bool wasMaximized = mainWin->IsWindowMaximized();
    const bool wasMinimized = mainWin->IsWindowMinimized();
    if (wasMinimized) mainWin->SetWindowMinimized(false);
    if (wasMaximized) mainWin->SetWindowMaximized(false);
    const ImVec2 sz = mainWin->GetNormalSize();
    const ImVec2 pos = mainWin->GetNormalPosition();
    const int w = std::max(dntui::kMinWindowWidth, static_cast<int>(std::lround(sz.x)));
    const int h = std::max(dntui::kMinWindowHeight, static_cast<int>(std::lround(sz.y)));
    const int x = static_cast<int>(std::lround(pos.x));
    const int y = static_cast<int>(std::lround(pos.y));

    // Same ratios as the first-run DockWith calls in runApp:
    //   root  : Vertical=false SplitRatio=0.22 -> [0] left column (Files+Logs) 22% | [1] Viewer 78%
    //   column: Vertical=true  SplitRatio=0.68 -> [0] Files 68% | [1] Logs 32%
    char layout[1536];
    std::snprintf(layout, sizeof(layout),
                  "{"
                  "\"MainPlatformWindow\":{"
                  "\"Width\":%d,\"Height\":%d,\"Left\":%d,\"Top\":%d,\"Maximized\":false,\"Minimized\":false,"
                  "\"Container\":{"
                  "\"Vertical\":false,\"SplitRatio\":0.22,\"Splits\":["
                  "{\"Vertical\":true,\"SplitRatio\":0.68,\"Splits\":["
                  "{\"Vertical\":false,\"SplitRatio\":0.5,\"CurrentWindow\":0,\"Windows\":[{\"Class\":\"Files\"}]},"
                  "{\"Vertical\":false,\"SplitRatio\":0.5,\"CurrentWindow\":0,\"Windows\":[{\"Class\":\"Logs\"}]}"
                  "]},"
                  "{\"Vertical\":false,\"SplitRatio\":0.5,\"CurrentWindow\":0,\"Windows\":[{\"Class\":\"Viewer\"}]}"
                  "]"
                  "}"
                  "}"
                  ",\"PlatformWindows\":[]"
                  "}",
                  w, h, x, y);

    // LoadLayoutFromString validates first, then replaces the container trees and re-creates the
    // panels through the installed ClassNameFunctions (create_panel -> new FilesPanel/ViewerPanel/LogPanel),
    // deleting any old panels and secondary (floating) platform windows.
    if (!mgr->LoadLayoutFromString(layout)) {
        dntui::app_log().warn("Reset default layout failed");
    } else {
        dntui::app_log().info("Reset panel layout to default");
    }
    if (wasMaximized) mainWin->SetWindowMaximized(true);
    if (wasMinimized) mainWin->SetWindowMinimized(true);
}

namespace {
DntApp* g_panel_app = nullptr;

const char* panel_class_name(ImWindow::ImwWindow* w) {
    if (dynamic_cast<FilesPanel*>(w)) return "Files";
    if (dynamic_cast<ViewerPanel*>(w)) return "Viewer";
    if (dynamic_cast<LogPanel*>(w)) return "Logs";
    return nullptr;
}

bool can_create_panel(const char* n) {
    return n && (std::strcmp(n, "Files") == 0 || std::strcmp(n, "Viewer") == 0 || std::strcmp(n, "Logs") == 0);
}

ImWindow::ImwWindow* create_panel(const char* n) {
    if (!g_panel_app || !n) return nullptr;
    if (std::strcmp(n, "Files") == 0) return new FilesPanel(g_panel_app);
    if (std::strcmp(n, "Viewer") == 0) return new ViewerPanel(g_panel_app);
    if (std::strcmp(n, "Logs") == 0) return new LogPanel(g_panel_app);
    return nullptr;
}
} // namespace

int runApp(ImWindow::ImwWindowManagerDX11& mgr, const std::vector<std::string>& startupPaks,
           const std::string& openFilePath, const std::string& startupAnim) {
    dntui::PersistedState state;
    std::string stateErr;
    const bool hadState = dntui::load_state(state, &stateErr);
    if (!stateErr.empty()) dntui::app_log().warn("State load: %s", stateErr.c_str());

    dntui::apply_theme();
    dntui::apply_window_manager_theme(mgr);
    dntui::install_win32_clipboard_all(mgr);
    mgr.SetMainTitle("DNTool - PAK / DNT / DDS viewer");
    if (mgr.GetMainPlatformWindow()) mgr.GetMainPlatformWindow()->SetSize(1600, 900);

    DntApp app;
    app.init(&mgr);
    g_panel_app = &app;
    app.applyPersisted(state);

    // ImWindow layout serialization maps panels by class name through these callbacks.
    ImWindow::ImwWindowManager::ClassNameFunctions cls;
    cls.m_pGetClassName = &panel_class_name;
    cls.m_pCanCreateWindowByClassName = &can_create_panel;
    cls.m_pCreateWindowByClassName = &create_panel;
    mgr.SetClassNameFunctions(&cls);

    // Create global chrome after Init() and before the first frame.
    AppMenu menu(&app);
    AppToolBar toolbar(&app);
    AppStatusBar status(&app);

    // Restore dock layout + clamped window rectangle before creating default panels / first Run.
    bool layoutRestored = false;
    dntui::apply_state(mgr, state, &layoutRestored);
    if (!layoutRestored) {
        auto* files = new FilesPanel(&app);
        auto* viewer = new ViewerPanel(&app);
        auto* log = new LogPanel(&app);
        // Dock ratio = share of the new window (verified in ImwContainer::Dock: RIGHT/BOTTOM
        // use 1 - fRatio for the existing split, the new window gets fRatio).
        mgr.Dock(files);
        mgr.DockWith(viewer, files, ImWindow::E_DOCK_ORIENTATION_RIGHT, 0.78f); // files 22% | viewer 78%
        mgr.DockWith(log, files, ImWindow::E_DOCK_ORIENTATION_BOTTOM, 0.32f);   // files 68% | logs 32%
    }

    // CLI arguments only: with no --gui PAKs / --file the session starts with an empty workspace
    // (nothing from the previous session is reopened).
    if (!startupPaks.empty() || !openFilePath.empty()) {
        app.openStartup(startupPaks, openFilePath, startupAnim);
    }

    dntui::PersistedState live = state;
    bool warnedSave = false;
    std::string lastSavedJson; // skip redundant 1 s autosaves when nothing changed
    auto persistNow = [&]() {
        app.syncPersisted(live);
        dntui::capture_state(mgr, live); // layout JSON + main window rect/maximized
        const std::string json = dntui::serialize_state(live);
        if (json == lastSavedJson) return;
        std::string err;
        if (dntui::save_state(live, &err)) {
            lastSavedJson = json;
        } else if (!err.empty() && !warnedSave) {
            warnedSave = true;
            dntui::app_log().warn("State save failed: %s", err.c_str());
        }
    };
    // Save synchronously when the title-bar X / WM_CLOSE arrives (window still alive here).
    mgr.SetMainWindowCloseCallback([&]() { persistNow(); });
    // Main loop: frame pacing follows the refresh rate of the monitor the window is on
    // (re-queried when the window moves to another monitor / once per second), with an
    // idle power-saver (event-woken low-FPS throttle) when there is no input and no
    // continuous 3D/ACT/job work. Sleep is replaced by dntui::precise_sleep.
    using Clock = std::chrono::steady_clock;
    const double kDefaultRefreshHz = 60.0;
    const double kPowerSaverIdleHz = 5.0;
    const double kPowerSaverIdleSeconds = 1.0;
    ImWindow::ImwPlatformWindow* mainWin = mgr.GetMainPlatformWindow();
    void* mainHwnd = mainWin ? mainWin->GetWindowHandle() : nullptr;
    double refreshHz = kDefaultRefreshHz;
    void* lastMonitor = nullptr;
    void* lastTimingHwnd = nullptr;
    Clock::time_point lastRefreshQuery{};
    auto nextAutosave = Clock::now() + std::chrono::seconds(1);
    bool exitSaved = false;
    auto lastInputTime = Clock::now();
    uint64_t lastInputHash = 0;
    bool haveInputHash = false;
    auto nextFrame = Clock::now();
    double lastPeriod = 1.0 / refreshHz;

    // Every platform window (main + floating Viewer/Files/etc.) has its own ImGuiContext/IO.
    // Input in a floating window only updates that context, so power-saver/input detection must
    // aggregate all of them; otherwise floating-viewport camera movement is throttled to 5 FPS.
    auto each_platform_io = [&](auto&& fn) {
        if (mainWin && mainWin->HasContext()) fn(mainWin->GetContext()->IO);
        const ImWindow::ImwPlatformWindowVector& secondaries = mgr.GetSecondariesPlatformWindows();
        for (int i = 0; i < secondaries.Size; ++i) {
            ImWindow::ImwPlatformWindow* w = secondaries[i];
            if (w != nullptr && w->HasContext()) fn(w->GetContext()->IO);
        }
    };
    auto mix_io = [](uint64_t& h, ImGuiIO& io) {
        auto mix = [&](uint64_t v) { h ^= v; h *= 1099511628211ull; };
        mix(static_cast<uint64_t>(static_cast<int64_t>(io.MousePos.x * 16.0f)));
        mix(static_cast<uint64_t>(static_cast<int64_t>(io.MousePos.y * 16.0f)));
        for (int i = 0; i < 5; ++i) mix(io.MouseDown[i] ? static_cast<uint64_t>(i + 1) : 0ull);
        mix(static_cast<uint64_t>(static_cast<int64_t>(io.MouseWheel * 1000.0f)));
        mix(static_cast<uint64_t>(static_cast<int64_t>(io.MouseWheelH * 1000.0f)));
        for (int i = 0; i < ImGuiKey_NamedKey_COUNT; ++i)
            if (io.KeysData[i].Down) mix(static_cast<uint64_t>(i + 1) * 2654435761ull);
        if (io.WantTextInput) mix(0x12345678ull);
    };

    DNTOOLS_TRACY_SET_THREAD_NAME("Main Thread");
    DNTOOLS_TRACY_MESSAGE("DNTool GUI started");
    while (true) {
        const auto frameStart = Clock::now();
        if (!mgr.Run(false)) break;
        if (!mgr.Run(true)) break;
        DNTOOLS_TRACY_FRAME();
        // Deferred layout reset: handled between frames (no active paint/ImGui context switch)
        // so ImWindow can safely rebuild the containers and recreate the panels.
        if (app.takeResetLayoutRequest()) {
            app.resetDefaultLayout();
            persistNow();
        }
        const auto now = Clock::now();
        if (mgr.IsExiting()) {
            // File > Exit path: window/containers are still alive here; next Run(false) destroys.
            if (!exitSaved) {
                persistNow();
                exitSaved = true;
            }
        } else {
            // Maximize / restore is a discrete transition: persist immediately.
            if (ImWindow::ImwPlatformWindow* mw = mgr.GetMainPlatformWindow()) {
                if (mw->IsWindowMaximized() != live.win_maximized) persistNow();
            }
            if (now >= nextAutosave) {
                persistNow();
                nextAutosave = now + std::chrono::seconds(1);
            }
        }

        const bool syncResized = mgr.WasResizedSynchronously();
        uint64_t inputHash = 1469598103934665603ull;
        each_platform_io([&](ImGuiIO& io) { mix_io(inputHash, io); });
        if (!haveInputHash || inputHash != lastInputHash) {
            haveInputHash = true;
            lastInputHash = inputHash;
            lastInputTime = now;
        }

        // Follow the monitor of the focused platform window (a floating Viewer may be on a
        // different monitor/refresh rate than the main window).
        ImWindow::ImwPlatformWindow* timingWin = mgr.GetFocusedPlatformWindow();
        if (timingWin == nullptr) timingWin = mainWin;
        void* timingHwnd = timingWin ? timingWin->GetWindowHandle() : mainHwnd;
        if (timingHwnd != nullptr) {
            void* mon = dntui::window_monitor(timingHwnd);
            if (timingHwnd != lastTimingHwnd || mon != lastMonitor ||
                now - lastRefreshQuery >= std::chrono::seconds(1)) {
                lastTimingHwnd = timingHwnd;
                lastMonitor = mon;
                lastRefreshQuery = now;
                const int hz = dntui::window_refresh_rate_hz(timingHwnd);
                if (hz > 0) refreshHz = static_cast<double>(hz);
            }
        }

        // Only treat the app as minimized when every platform window is minimized; a floating
        // Viewer keeps full-rate interactive updates even if the main window is minimized.
        bool minimized = mainWin != nullptr && mainWin->IsWindowMinimized();
        if (minimized) {
            const ImWindow::ImwPlatformWindowVector& secondaries = mgr.GetSecondariesPlatformWindows();
            for (int i = 0; i < secondaries.Size; ++i) {
                ImWindow::ImwPlatformWindow* w = secondaries[i];
                if (w != nullptr && !w->IsWindowMinimized()) {
                    minimized = false;
                    break;
                }
            }
        }
        bool inputActive = (now - lastInputTime) < std::chrono::duration<double>(kPowerSaverIdleSeconds);
        each_platform_io([&](ImGuiIO& io) {
            if (io.WantTextInput || io.NavActive) inputActive = true;
            for (int i = 0; i < 5; ++i) if (io.MouseDown[i]) inputActive = true;
        });
        const bool active = app.wantsContinuousFrames() || inputActive;
        const double targetHz = (minimized || !active)
            ? std::min(refreshHz, kPowerSaverIdleHz)
            : refreshHz;
        const double period = 1.0 / (targetHz > 0.0 ? targetHz : kDefaultRefreshHz);

        if (syncResized) {
            // A synchronous resize frame already waited on the compositor; process queued
            // resize messages back-to-back without an extra sleep.
            nextFrame = Clock::now();
            lastPeriod = period;
            continue;
        }
        if (std::abs(period - lastPeriod) > 1e-9 || nextFrame < frameStart) {
            nextFrame = frameStart;
            lastPeriod = period;
        }
        nextFrame += std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(period));
        const auto sleepDur = nextFrame - Clock::now();
        if (sleepDur > Clock::duration::zero()) {
            const double seconds = std::chrono::duration<double>(sleepDur).count();
            if (minimized || !active) {
                // Idle power saver: block until a message/input arrives (or the idle timeout).
                dntui::wait_for_message_or_timeout(seconds);
            } else {
                dntui::precise_sleep(seconds);
            }
        }
    }
    mgr.SetMainWindowCloseCallback(nullptr);
    (void)hadState;
    (void)menu;
    (void)toolbar;
    (void)status;
    g_panel_app = nullptr;
    return 0;
}

} // namespace app
