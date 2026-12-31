// app.hpp - DNTool C++ application: panels, DNT viewer, text/image viewers, pack/repack jobs.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ImWindow/ImwWindow.h"
#include "ImWindow/ImwMenu.h"
#include "ImWindow/ImwToolBar.h"
#include "ImWindow/ImwStatusBar.h"

#include "app_state.hpp"
#include "pak/pak_repacker.hpp"
#include "dnt/dnt_export.hpp"
#include "dnt/dnt_relations.hpp"
#include "dnt/dnt_table.hpp"
#include "dnt/dnt_view.hpp"
#include "dnt/uistring.hpp"
#include "ui/dnt_grid.hpp"
#include "ui/log_view.hpp"
#include "ui/persist.hpp"
#include "ui/text_view.hpp"
#include "audio/act_audio.hpp"
#include "audio/audio_player.hpp"
#include "viewers/act_library.hpp"
#include "viewers/dds.hpp"
#include "viewers/image_formats.hpp"
#include "viewers/stage_ini.hpp"
#include "viewers/prop_table.hpp"
#include "viewers/effect_system.hpp"
#include "viewers/msh.hpp"
#include "viewers/skn.hpp"
#include "viewers/ani.hpp"
#include "viewers/mesh_renderer.hpp"
#include "viewers/ui_layout.hpp"
#include "viewers/etworld.hpp"
#include "viewers/etworld_scene.hpp"

namespace ImWindow {
class ImwWindowManagerDX11;
}

namespace app {

class ViewerPanel;
class FilesPanel;
class LogPanel;
class AppMenu;
class AppToolBar;
class AppStatusBar;

class DntApp {
public:
    DntApp();
    ~DntApp();

    void init(ImWindow::ImwWindowManagerDX11* mgr);

    // ---- actions (menu/toolbar/files panel) ----
    void openPaksDialog();
    void openFolderDialog();
    void closeAll();
    void requestPackDialog() { m_requestPackDialog = true; }
    void requestRepackDialog() {
        if (!pak::kRepackEnabled) {
            dntui::app_log().warn("%s", pak::kRepackDisabledMessage);
            return;
        }
        m_requestRepackDialog = true;
    }
    // Deferred "Reset default layout" request (handled between frames by runApp so ImWindow
    // can rebuild the docking tree outside of a paint pass).
    void requestResetLayout() { m_requestResetLayout = true; }
    bool takeResetLayoutRequest() {
        const bool requested = m_requestResetLayout;
        m_requestResetLayout = false;
        return requested;
    }
    void resetDefaultLayout();
    void requestExit();
    // Startup helper (CLI --gui): defers loading PAKs + optional subfile (+ optional animation name) until the first OnGui frame.
    void openStartup(const std::vector<std::string>& pakPaths, const std::string& openFilePath,
                     const std::string& animName = {});
    // UI persistence: restore/save viewer settings, last PAKs and last opened file.
    void applyPersisted(const dntui::PersistedState& st);
    void syncPersisted(dntui::PersistedState& st) const;

    // ---- panel drawing (called from OnGui) ----
    void drawFilesPanel();
    void drawViewerPanel();
    void drawLogPanel();
    void drawDialogs();

    // ---- status bar ----
    std::string statusText() const;
    // True while the app has continuous visual work (3D mesh / ACT playback, pack/repack job)
    // and should not enter the idle power-saver throttle.
    bool wantsContinuousFrames() const;

    // ---- model state used by panels ----
    Workspace& workspace() { return m_workspace; }
    const Workspace& workspace() const { return m_workspace; }
    const std::string& currentPath() const { return m_currentPath; }
    const dntui::TextView& textView() const { return m_textView; }

private:
    friend class ViewerPanel;
    friend class FilesPanel;

    void loadPaks(const std::vector<std::string>& paths);
    void selectFile(const EntryRef& ref, const std::string& fullPath);
    void openCurrentFile();
    void clearViewer();
    void toggleBinaryView();

    // DNT
    void ensureUistring();
    bool openDnt(std::vector<std::uint8_t>& bytes, bool extHint, const std::string& fileName);
    void buildDntColumns();
    void applyBadge(dntui::GridColumn& gc, const dnt::Column& c, int dataCol);
    void applySearch(const char* query);
    void cancelDntJob();
    void pollDntJob();
    void rebuildDisplayRows();
    void toggleIdSort();
    void toggleTextMode(int dataCol);
    void updateDetails();
    void openDetailsReference();
    void exportDnt(dnt::ExportFormat fmt);
    void drawDntToolbar();
    void drawDntCanvas();
    std::string dntInfoLine() const;

    // Image
    bool openDds(std::vector<std::uint8_t>& bytes);
    bool openImageFormat(std::vector<std::uint8_t>& bytes);
    bool uploadImageTexture();
    void releaseImageTexture();
    void drawImageView();

    // UI layout viewer (.ui Eternity Engine UI File 0.3)
    bool openUi(std::vector<std::uint8_t>& bytes, const std::string& fullPath);
    void drawUiViewer();
    void releaseUiTextures();
    struct UiTextureEntry {
        ID3D11Texture2D* tex = nullptr;
        ID3D11ShaderResourceView* srv = nullptr;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        bool failed = false;
    };
    const UiTextureEntry* getUiTexture(const std::string& name);

    // EtWorld map/grid viewer (Infomation / GridInfo.ini)
    bool openEtWorld(std::vector<std::uint8_t>& bytes, const std::string& fullPath);
    bool loadEtWorldGrid(const std::string& gridName);
    void rebuildEtWorldScene();
    void drawEtWorldViewer();
    void drawEtWorldCanvas();
    void resetEtWorldCamera();
    void enumerateEtWorldGrids(const std::string& worldFolder);
    void ensurePropTable();
    void rebuildEtAnimatedProps();
    bool openEtWorldAnimatedProp(int index);

    struct EtAnimatedPropChoice {
        std::string skin;
        int classId = 0;
        std::string aniName;
        std::string actName;
        std::string defaultAction;
        std::uint64_t seed = 0;
    };

    // Mesh / skeleton animation (MSH + SKN + ANI + ACT)
    bool openMsh(std::vector<std::uint8_t>& bytes, const std::string& fullPath);
    void reloadMeshScene();
    void updateActForAnimation();
    void drawMeshViewer();
    std::vector<std::uint8_t> readAssetBytes(const std::string& name) const;

    // Playable ACT viewer (choose an action -> linked animation + effects + audio)
    bool openAct(std::vector<std::uint8_t>& bytes, const std::string& fullPath);
    bool loadActChild(int index);
    bool prepareActScene(const std::string& dir);
    bool applyActAction(int index);
    bool selectActActionByName(const std::string& needle);
    bool ensureActMesh(const dnt::viewers::ActAction& action);
    bool loadActMesh(const std::string& mshPath);
    bool loadAniFileIntoChoices(const std::string& aniPath);
    bool findActAnimation(const dnt::viewers::ActAction& action, int& choiceOut, int& animOut);
    int playbackFrameCount() const;
    void drawActViewer();
    void draw3DControlsRow();
    void draw3DCanvas(int fc);

    // Files
    void drawFileTreeDir(const DirNode& dir, const std::string& pathPrefix);
    void startPakEncScan();
    void cancelPakEncScan();
    void updateFilterResults();
    // Filtered tree (keeps the directory hierarchy for search results)
    struct FilterNode {
        std::string name;
        std::string path; // folder path with trailing '\'; root is ""
        std::vector<std::unique_ptr<FilterNode>> dirs;
        std::vector<FileNode> files;
    };
    struct FilterRow {
        int depth = 0;
        const FilterNode* dir = nullptr;
        const FileNode* file = nullptr; // null for directory rows
    };
    void buildFilterTree();
    void flattenFilterTree();
    void flattenFilterNode(const FilterNode& dir, int depth);
    void extractFileDialog(const std::string& fullPath, const EntryRef& ref);
    void extractFolderDialog(const std::string& pathPrefix, const std::string& label);
    void startExtractJob(std::vector<std::pair<std::string, EntryRef>> items, const std::string& destRoot,
                         const std::string& singleDestFile, const std::string& label);

    // Pack / Repack jobs
    void startPackJob();
    void startRepackJob();
    void pollJob();
    void drawPackDialog();
    void drawRepackDialog();
    bool jobRunning() const { return m_jobState && m_jobState->running.load(); }

    struct JobState {
        std::atomic<bool> running{false};
        std::atomic<bool> done{false};
        std::mutex mutex;
        std::string kind;
        std::string summary;
        std::string error;
    };

    ImWindow::ImwWindowManagerDX11* m_mgr = nullptr;
    ID3D11Device* m_device = nullptr;
    ID3D11DeviceContext* m_context = nullptr;

    Workspace m_workspace;
    dnt::UiStringLookup m_uistring;
    bool m_uistringAttempted = false;
    dnt::DntRelations m_relations;
    std::atomic<std::uint64_t> m_openGen{0};

    enum class ViewerKind { None, Dnt, Text, Image, Mesh, Act, Ui, EtWorld, Default };
    ViewerKind m_kind = ViewerKind::None;
    EntryRef m_currentRef;
    std::string m_currentPath;
    std::string m_currentName;
    std::string m_viewerError;
    // Viewer header "Binary" toggle: shows a hex+ASCII dump of the raw file for rendered viewers
    // (DNT / Image / Mesh / Act) without touching their decoded state; m_kind is left unchanged.
    bool m_binaryView = false;
    std::vector<std::uint8_t> m_binaryBytes;

    // DNT viewer state
    std::optional<dnt::DntTable> m_table;
    std::unique_ptr<dnt::DntView> m_view;
    dntui::DntGrid m_grid;
    std::vector<std::uint32_t> m_searchRows;
    std::vector<std::uint32_t> m_displayRows; // view order (all rows, sorted/filtered)
    std::vector<int> m_gridRowMap;            // copy for DntGrid (empty = identity)
    bool m_connectIds = true;
    bool m_autoFitAll = true;
    float m_rowHeight = 26.0f;
    char m_searchBuf[256] = {};
    std::string m_searchActive; // query currently applied
    bool m_idSorted = false;
    bool m_idSortAsc = true;
    std::string m_details;
    std::string m_detailsRef; // workspace path extracted from the selected cell (file-reference Open)
    std::atomic<bool> m_relationsReady{false};
    // Background DNT search / export job (UI-thread ownership of m_table/m_view; worker gets a
    // read-only DntView copy). clearViewer/loadPaks join m_dntThread before touching the table.
    // Per-PAK EwAF256 encryption statistics (Files panel "Info" popup), computed in background.
    struct PakEncInfo {
        std::string name;
        std::size_t files = 0;
        std::size_t encrypted = 0;
        std::atomic<bool> done{false};
    };
    std::unique_ptr<PakEncInfo[]> m_pakEncStats;
    std::size_t m_pakEncCount = 0;
    std::atomic<bool> m_pakEncScanRunning{false};
    std::atomic<bool> m_pakEncCancel{false};
    std::atomic<std::size_t> m_pakEncScanDone{0};
    std::thread m_pakEncThread;

    std::thread m_dntThread;
    std::atomic<bool> m_dntJobRunning{false};
    std::atomic<bool> m_dntCancel{false};
    std::atomic<std::uint64_t> m_dntJobGen{0};
    std::string m_dntJobStatus;
    std::vector<std::uint32_t> m_pendingSearchRows;
    std::string m_pendingSearchQuery;
    std::uint64_t m_pendingSearchGen = 0;

    // Text / default viewer state
    dntui::TextView m_textView;

    // Image viewer state
    dnt::viewers::DdsImage m_image;
    ID3D11Texture2D* m_tex = nullptr;
    ID3D11ShaderResourceView* m_srv = nullptr;
    std::string m_imageInfo;

    // UI layout viewer state (.ui)
    std::optional<dnt::viewers::UiDocument> m_uiDoc;
    std::string m_uiDir;
    std::string m_uiSummary;
    bool m_uiPreview = true;
    bool m_uiShowHidden = false;
    bool m_uiOutlines = false;
    std::unordered_map<std::string, UiTextureEntry> m_uiTextures;

    // EtWorld viewer state
    std::optional<dnt::viewers::EtWorld> m_etWorld;
    dnt::viewers::EtWorldScene m_etWorldScene;
    std::vector<std::string> m_etWorldGrids;
    std::string m_etWorldPath;
    std::string m_etWorldGrid;
    std::string m_etWorldSummary;
    char m_etWorldGridFilter[128] = {};
    bool m_etWorldPreview = true;
    bool m_etWorldShowTerrain = true;
    bool m_etWorldShowProps = true;
    bool m_etWorldShowWater = true;
    bool m_etWorldShowRivers = true;
    bool m_etWorldShowEvents = false;
    bool m_etWorldShowDecals = false;
    bool m_etWorldShowNavmesh = false;
    bool m_etWorldShowTriggers = false;
    bool m_etWorldAnimateProps = false;
    std::chrono::steady_clock::time_point m_etWorldAnimStart{};
    bool m_etWorldSceneDirty = true;
    bool m_etWorldCameraNeedsReset = true;
    std::optional<dnt::viewers::PropTable> m_propTable;
    bool m_propTableAttempted = false;
    std::vector<EtAnimatedPropChoice> m_etAnimatedProps;
    int m_etAnimatedPropIndex = -1;
    bool m_etPropPreview = false;

    // 3D mesh / animation viewer state
    dnt::viewers::MeshRenderer m_meshRenderer;
    bool m_meshRendererInit = false;
    dnt::viewers::Camera m_meshCam;
    dnt::viewers::Msh m_mesh;
    dnt::viewers::Skn m_meshSkn;
    bool m_meshHasSkn = false;
    std::vector<std::pair<std::string, dnt::viewers::Ani>> m_meshAniChoices;
    int m_meshChoice = 0;
    int m_meshAnimIndex = -1;
    float m_meshFrame = 0.0f;
    bool m_meshPlaying = true;
    bool m_meshLoop = true; // Loop animation when reaching the end (mesh + ACT viewer checkbox)
    // Wall-clock timestamp for the 3D/ACT playhead/FX/audio timeline so animation timing is
    // independent of GUI FPS (no ImGui::GetIO().DeltaTime accumulation).
    std::chrono::steady_clock::time_point m_viewerLastWallTime{};
    bool m_viewerWallTimeValid = false;
    bool m_meshWire = false;
    bool m_meshGrid = true;
    float m_meshBg[3] = {0x33 / 255.0f, 0x33 / 255.0f, 0x33 / 255.0f}; // 3D viewport background color (RGB)
    std::string m_meshInfo;
    std::unordered_map<std::string, std::vector<std::uint8_t>> m_meshTexCache;
    std::optional<dnt::viewers::ActLibrary> m_actLib;
    std::vector<const dnt::viewers::ActAction*> m_currentActActions;
    std::string m_meshActInfo;
    std::string m_meshDir;
    dnt::viewers::EffectSystem m_effectSystem;
    bool m_showEffects = true;
    bool m_meshFxSeek = true;
    dnt::audio::AudioPlayer m_audio;
    std::unique_ptr<dnt::audio::ActAudioScheduler> m_audioSched;
    float m_audioVolumePct = 10.0f;

    // Persistent ANI animation-name index (small strings only) shared across ACT loads, plus a
    // background worker that pre-indexes the .ani files of the current folder so later skill
    // selections only parse the one ANI that contains the target animation.
    struct AniNameEntry {
        std::string lowerPath;
        std::vector<std::string> lowerNames;
    };
    std::mutex m_aniIndexMutex;
    std::unordered_map<std::string, std::vector<AniNameEntry>> m_aniIndex; // key: lowercase dir with trailing '\'
    std::thread m_aniIndexThread;
    std::atomic<bool> m_aniIndexStop{false};
    std::atomic<bool> m_aniIndexRunning{false};
    std::string m_aniIndexDir;
    void rememberAniNames(const std::string& fullPath, const dnt::viewers::Ani& ani);
    void startAniIndexing(const std::string& dir);
    void stopAniIndexing();

    // Playable ACT viewer state (action chosen from the .act action list)
    std::string m_actPath; // workspace full path of the binary ACT currently loaded
    std::optional<dnt::viewers::Act> m_viewAct;
    std::vector<std::pair<std::string, EntryRef>> m_actChildChoices;
    int m_actChildIndex = -1;
    int m_actActionIndex = -1;
    const dnt::viewers::ActAction* m_overrideAction = nullptr;
    int m_actPlaybackFrames = 0;
    bool m_actMeshLoaded = false;
    std::string m_actMeshPath;
    bool m_actSuppressAudio = false;

    // Files panel state
    char m_filterBuf[256] = {};
    std::string m_lastFilter;
    std::vector<std::pair<std::string, EntryRef>> m_filterResults;
    bool m_filterTruncated = false;
    std::unique_ptr<FilterNode> m_filterTree;
    std::vector<FilterRow> m_filterRows;
    std::unordered_set<std::string> m_filterCollapsed;
    bool m_filterRowsDirty = true;

    // Pack / Repack dialogs
    bool m_requestPackDialog = false;
    bool m_requestRepackDialog = false;
    bool m_requestResetLayout = false;
    char m_packFolder[1024] = {};
    char m_packOutput[1024] = {};
    int m_packLevel = 12;
    bool m_packEncrypt = false;
    std::vector<std::string> m_repackInputs;
    char m_repackOutput[1024] = {};
    int m_repackLevel = 12;
    bool m_repackEncrypt = false;
    bool m_repackMultiThread = false; // persisted; default OFF = single-threaded repack
    std::shared_ptr<JobState> m_jobState;
    std::thread m_jobThread;
    std::string m_jobLastMessage;

    // Deferred startup (must run inside OnGui so ImGui text measurement has an active frame/font).
    std::vector<std::string> m_pendingStartupPaks;
    std::string m_pendingStartupFile;
    std::string m_pendingStartupAnim;
    bool m_pendingStartup = false;
};

// Creates the application panels, docks them in the ImWindow manager and runs the UI loop.
int runApp(ImWindow::ImwWindowManagerDX11& mgr, const std::vector<std::string>& startupPaks = {},
           const std::string& openFilePath = {}, const std::string& startupAnim = {});

} // namespace app
