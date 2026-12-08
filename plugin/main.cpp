// hyprcapture-exclude: leave windows tagged `no_capture` out of monitor screen shares.
//
// Hyprland's monitor share (portal ScreenCast, wlr-screencopy, grim) copies the
// monitor's finished frame, so a window can only be blacked out (no_screen_share),
// never left out. KWin's "exclude from capture" leaves it out: the capture shows
// what is underneath. This plugin does the same:
//
//   * hooks Screenshare::CScreenshareFrame::renderMonitor. If a mapped window
//     tagged `no_capture` is on the shared monitor, the share frame is
//     re-rendered from the scene (as Hyprland already does for workspace
//     shares) instead of copied from the finished frame;
//   * hooks IHyprRenderer::renderWindow, and only during that re-render skips
//     windows tagged `no_capture`.
//
// With no tagged window on the monitor, the original code path runs untouched.
// Tag a window with a rule:  hl.window_rule({ match = {...}, tag = "+no_capture" })
//
// Built for Hyprland 0.57.2 (private API; rebuild for other versions).

#include <algorithm>
#include <any>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <format>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <regex>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <variant>
#include <vector>

#define private public
#define protected public
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/managers/screenshare/ScreenshareManager.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/Context.hpp>
#include <hyprland/src/render/scene/SceneSelection.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/rule/windowRule/WindowRuleApplicator.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/pointer/PointerManager.hpp>
#include <hyprland/src/managers/SessionLockManager.hpp>
#include <hyprland/src/helpers/time/Time.hpp>
#include <hyprland/src/ipc/s1/S1.hpp>
#undef private
#undef protected

inline HANDLE         PHANDLE = nullptr;
static CFunctionHook* g_hkRenderMonitor = nullptr;
static CFunctionHook* g_hkRenderWindow  = nullptr;
static bool           g_excluding       = false;
static const std::string TAG            = "no_capture";
static SP<IPC::Socket1::SCommand> g_cmd;

// Which monitors are being shared right now (seen in a share frame recently),
// so helpers can find the captured monitor: the portal does not always say.
struct SShareSeen {
    int             type = 0;
    bool            excluded = false;
    Time::steady_tp at;
};
static std::unordered_map<std::string, SShareSeen> g_seen;

static bool isExcluded(const PHLWINDOW& w) {
    if (!w || !w->m_isMapped || !w->m_ruleApplicator)
        return false;
    return w->m_ruleApplicator->m_tagKeeper.isTagged(TAG, false);
}

using FRenderMonitor = void (*)(Screenshare::CScreenshareFrame*, Render::CRenderContext&);
using FRenderWindow  = void (*)(Render::IHyprRenderer*, Render::CRenderContext&, PHLWINDOW, PHLMONITOR, const Render::SWindowRenderPresentation&, const Time::steady_tp&, bool,
                               Render::eRenderPassMode, bool, bool);

static void hkRenderWindow(Render::IHyprRenderer* self, Render::CRenderContext& ctx, PHLWINDOW w, PHLMONITOR m, const Render::SWindowRenderPresentation& p,
                           const Time::steady_tp& t, bool decorate, Render::eRenderPassMode mode, bool ignorePos, bool standalone) {
    if (g_excluding && isExcluded(w))
        return;
    ((FRenderWindow)g_hkRenderWindow->m_original)(self, ctx, w, m, p, t, decorate, mode, ignorePos, standalone);
}

static void dbg(const std::string& s) {
#ifdef HCE_DEBUG
    // Debug builds (-DHCE_DEBUG) log to $HCE_DEBUG_LOG when it is set.
    const char* path = getenv("HCE_DEBUG_LOG");
    if (FILE* f = path ? fopen(path, "a") : nullptr) {
        fprintf(f, "%s\n", s.c_str());
        fclose(f);
    }
#endif
}

static void hkRenderMonitor(Screenshare::CScreenshareFrame* self, Render::CRenderContext& ctx) {
    const auto ORIG = (FRenderMonitor)g_hkRenderMonitor->m_original;
    dbg(std::format("renderMonitor valid={} type={}", self->m_session.valid(), self->m_session.valid() ? (int)self->m_session.get()->m_type : -1));

    // m_session is a weak ref over a CUniquePointer: borrow it, never lock() it
    // (lock() on such a ref is a hard assert in hyprutils).
    Screenshare::CScreenshareSession* session = self->m_session.valid() ? self->m_session.get() : nullptr;
    // Whole-output captures come as SHARE_MONITOR (grim, wlr capture_output) or
    // SHARE_REGION (capture_output_region; wf-recorder asks for the full output this way).
    if (!session || (session->m_type != Screenshare::SHARE_MONITOR && session->m_type != Screenshare::SHARE_REGION))
        return ORIG(self, ctx);

    const PHLMONITOR mon = session->monitor();
    if (!mon)
        return ORIG(self, ctx);
    auto& seen = g_seen[mon->m_name];
    seen.type     = (int)session->m_type;
    seen.at       = Time::steadyNow();
    seen.excluded = false;
    if (!mon->m_activeWorkspace || (g_pSessionLockManager && g_pSessionLockManager->isSessionLocked()))
        return ORIG(self, ctx);

    // Decide by where the window is drawn, not by w->m_monitor: a pinned floating
    // window moved onto another monitor can keep its old m_monitor, and the
    // mirror copy would then still contain it (a capture feedback loop).
    const CBox monBox = {mon->m_position, mon->m_size};
    bool       any    = false;
    for (const auto& w : Desktop::windowState()->windows()) {
#ifdef HCE_DEBUG
        if (w && w->m_ruleApplicator && w->m_ruleApplicator->m_tagKeeper.isTagged(TAG, false)) {
            const auto b = w->getWindowMainSurfaceBox();
            dbg(std::format("  tagged w mapped={} hidden={} box={},{} {}x{} mon={},{} {}x{}", w->m_isMapped, w->isHidden(), b.x, b.y, b.w, b.h, monBox.x, monBox.y, monBox.w,
                            monBox.h));
        }
#endif
        if (isExcluded(w) && !w->isHidden() && !w->getWindowMainSurfaceBox().intersection(monBox).empty()) {
            any = true;
            break;
        }
    }
    dbg(std::format("  mon={} any={}", mon->m_name, any));
    if (!any)
        return ORIG(self, ctx);

    // Same steps Hyprland uses for workspace shares (WORKSPACE_WITH_SHELL: windows + layer shell).
    // renderWorkspace() returns early for eSceneMode::MONITOR, and is otherwise
    // renderAllClientsForWorkspace(..., translate {0,0}, scale 1); call that directly
    // so a region capture can be shifted to its origin.
    Vector2D regionOff = {0, 0};
    if (session->m_type == Screenshare::SHARE_REGION)
        regionOff = session->m_captureBox.pos() - mon->m_position;

    seen.excluded  = true;
    const auto now = Time::steadyNow();
    g_pHyprRenderer->startRenderPass(ctx);
    g_excluding = true;
    g_pHyprRenderer->renderAllClientsForWorkspace(ctx, mon, mon->m_activeWorkspace, now, Render::eSceneMode::WORKSPACE_WITH_SHELL, -regionOff, 1.F);
    g_excluding = false;

    if (self->m_overlayCursor && Pointer::mgr()) {
        CRegion  fakeDamage{0, 0, INT16_MAX, INT16_MAX};
        Vector2D pos = Pointer::mgr()->untransformedPosition() - mon->m_position - regionOff;
        Pointer::mgr()->renderSoftwareCursorsFor(ctx, mon, now, fakeDamage, pos, true, false);
    }
}

static void* findFn(const std::string& name, const std::string& demangledPrefix) {
    for (const auto& m : HyprlandAPI::findFunctionsByName(PHANDLE, name)) {
        if (m.demangled.starts_with(demangledPrefix))
            return m.address;
    }
    return nullptr;
}

APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    PHANDLE = handle;

    const std::string HASH        = __hyprland_api_get_hash();
    const std::string CLIENT_HASH = __hyprland_api_get_client_hash();
    if (HASH != CLIENT_HASH) {
        HyprlandAPI::addNotification(PHANDLE, "[hyprcapture-exclude] built for a different Hyprland version, not loading", CHyprColor{1.0, 0.2, 0.2, 1.0}, 8000);
        throw std::runtime_error("[hyprcapture-exclude] version mismatch");
    }

    void* rm = findFn("renderMonitor", "Screenshare::CScreenshareFrame::renderMonitor(");
    void* rw = findFn("renderWindow", "Render::IHyprRenderer::renderWindow(");
    if (!rm || !rw)
        throw std::runtime_error("[hyprcapture-exclude] hook targets not found");

    g_hkRenderMonitor = HyprlandAPI::createFunctionHook(PHANDLE, rm, (void*)&hkRenderMonitor);
    g_hkRenderWindow  = HyprlandAPI::createFunctionHook(PHANDLE, rw, (void*)&hkRenderWindow);
    if (!g_hkRenderWindow->hook() || !g_hkRenderMonitor->hook())
        throw std::runtime_error("[hyprcapture-exclude] hooking failed");

    // `hyprctl capture-exclude`: JSON with the plugin version and the monitors
    // shared in the last 2 s (and whether a no_capture window was left out).
    g_cmd = HyprlandAPI::registerHyprCtlCommand(PHANDLE, IPC::Socket1::SCommand{"capture-exclude", IPC::Socket1::COMMAND_MATCH_EXACT,
        [](const IPC::Socket1::SRequest&) -> IPC::Socket1::SResponse {
            std::string out = std::format("{{\"plugin\":\"hyprcapture-exclude\",\"version\":\"0.2\",\"tag\":\"{}\",\"shares\":[", TAG);
            const auto  now   = Time::steadyNow();
            bool        first = true;
            for (const auto& [name, s] : g_seen) {
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - s.at).count();
                if (ms > 2000)
                    continue;
                out += std::format("{}{{\"monitor\":\"{}\",\"type\":\"{}\",\"ageMs\":{},\"excluding\":{}}}", first ? "" : ",", name,
                                   s.type == Screenshare::SHARE_REGION ? "region" : "monitor", ms, s.excluded ? "true" : "false");
                first = false;
            }
            return IPC::Socket1::SResponse(out + "]}");
        }});

    return {"hyprcapture-exclude", "Leave windows tagged no_capture out of monitor screen shares (like KWin's exclude-from-capture)", "sub-control-hyprland", "0.2"};
}

APICALL EXPORT void PLUGIN_EXIT() {
    // Hyprland removes this plugin's hooks itself on unload; drop the command
    // so hyprctl never calls into unloaded code.
    if (g_cmd)
        HyprlandAPI::unregisterHyprCtlCommand(PHANDLE, g_cmd);
    g_cmd.reset();
}
