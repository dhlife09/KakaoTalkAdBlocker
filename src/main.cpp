// SPDX-FileCopyrightText: 2026 dhlife09
// SPDX-License-Identifier: GPL-3.0-only

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <cwchar>
#include <cstdlib>
#include <cstring>
#include "app.h"

namespace {
using app::name;
constexpr UINT scanMessage = WM_APP + 1, trayMessage = WM_APP + 2;
constexpr UINT_PTR watchdog = 1;
constexpr UINT_PTR snapTimer = 2, verifyFrame = 3, moveTimer = 4;
constexpr UINT toggle = 101, startup = 102, quit = 103, github = 104, releases = 105, autoUpdate = 106;
constexpr UINT removeProgram = 107;
constexpr UINT placeFlags = SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER;
HWND controller, grip;
HWINEVENTHOOK events[7]{};
UINT taskbarCreated;
bool enabled = true, pending, trayReady, checkUpdates;
bool scanning;
NOTIFYICONDATAW tray{};
HICON activeIcon, pausedIcon;
wchar_t updateLabel[64]{};

struct Target {
    HWND window{}, ad{};
    DWORD pid{};
    bool hidden{}, clipped{}, skipClip{};
    RECT visible{}, expanded{}, zone{}, pendingZone{};
    DWM_WINDOW_CORNER_PREFERENCE corner{DWMWCP_DEFAULT};
    bool changedFrame{}, changedCorner{}, moving{}, waitSnap{};
    int border{}, lastAdHeight{};
    ULONGLONG lastDrag{};
    UINT dpi{};
} target;
struct Drag {
    POINT start{};
    RECT initial{};
    int edge{};
} drag;

LONG width(const RECT& r) { return r.right - r.left; }
LONG height(const RECT& r) { return r.bottom - r.top; }
DWORD processId(HWND h) {
    DWORD pid{};
    GetWindowThreadProcessId(h, &pid);
    return pid;
}

bool executable(DWORD pid, const wchar_t* expected) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    wchar_t path[1024];
    DWORD size = ARRAYSIZE(path);
    bool ok = QueryFullProcessImageNameW(process, 0, path, &size) != 0;
    CloseHandle(process);
    const auto file = ok ? wcsrchr(path, L'\\') : nullptr;
    return file && _wcsicmp(file + 1, expected) == 0;
}

bool qt(HWND h) {
    wchar_t buf[96];
    if (!GetClassNameW(h, buf, ARRAYSIZE(buf)) || wcsncmp(buf, L"Qt6", 3)) return false;
    const auto* p = buf + 3;
    while (*p >= L'0' && *p <= L'9') ++p;
    return wcscmp(p, L"QWindowIcon") == 0;
}

bool host(HWND h) {
    wchar_t buf[32];
    return qt(h) && GetWindowTextW(h, buf, ARRAYSIZE(buf)) && wcscmp(buf, L"KakaoTalkUI") == 0;
}

bool valid(const Target& t) {
    return t.pid && processId(t.window) == t.pid && processId(t.ad) == t.pid &&
        GetWindow(t.ad, GW_OWNER) == t.window && !GetWindow(t.window, GW_OWNER) &&
        qt(t.window) && host(t.ad);
}

bool adView(const Target& t) {
    // Match the owned Qt popup and its WebView2. Do not rely on a specific GPU renderer.
    HWND wrapper = FindWindowExW(t.ad, nullptr, nullptr, L"KakaoTalkUI");
    if (!wrapper) wrapper = t.ad;
    if (processId(wrapper) != t.pid || !host(wrapper)) return false;
    HWND chrome = FindWindowExW(wrapper, nullptr, L"Chrome_WidgetWin_0", nullptr);
    if (!chrome || processId(chrome) != t.pid) return false;
    HWND view = FindWindowExW(chrome, nullptr, L"Chrome_WidgetWin_1", nullptr);
    wchar_t title[64];
    return view && GetWindowTextW(view, title, ARRAYSIZE(title)) &&
        (!wcscmp(title, L"AdFit NAS Advertisement") || !wcscmp(title, L"MOMENT 광고")) &&
        executable(processId(view), L"msedgewebview2.exe");
}

// Physical pixels in the same coordinate space, including the invisible resize frame.
bool measure(const Target& t, RECT& frame, RECT& ad) {
    RECT client{};
    POINT origin{};
    if (!GetWindowRect(t.window, &frame) || !GetWindowRect(t.ad, &ad) ||
        !GetClientRect(t.window, &client) || !ClientToScreen(t.window, &origin)) return false;
    OffsetRect(&client, origin.x, origin.y);
    const int dpi = GetDpiForWindow(t.window);
    const int slack = MulDiv(4, dpi, 96);
    return dpi && width(client) > 0 && height(ad) >= MulDiv(40, dpi, 96) &&
        height(ad) <= MulDiv(160, dpi, 96) && height(ad) * 2 < height(client) &&
        abs(ad.left - client.left) <= slack && abs(ad.right - client.right) <= slack &&
        abs(ad.bottom - client.bottom) <= slack;
}

BOOL CALLBACK findBanner(HWND h, LPARAM param) {
    if (!IsWindowVisible(h)) return TRUE;
    HWND owner = GetWindow(h, GW_OWNER);
    if (!owner || !qt(h) || !IsWindowVisible(owner) || IsIconic(owner)) return TRUE;
    Target candidate{owner, h, processId(h)};
    RECT frame{}, ad{};
    if (!valid(candidate) || !executable(candidate.pid, L"KakaoTalkUI.exe") ||
        !measure(candidate, frame, ad) || !adView(candidate)) return TRUE;
    *reinterpret_cast<Target*>(param) = candidate;
    return FALSE;
}

void schedule() {
    if (enabled && !pending) pending = PostMessageW(controller, scanMessage, 0, 0) != 0;
}

void scan();
void CALLBACK changed(HWINEVENTHOOK, DWORD event, HWND h, LONG object, LONG child, DWORD, DWORD) {
    if (h == target.window && (event == EVENT_SYSTEM_MOVESIZESTART || event == EVENT_SYSTEM_MOVESIZEEND)) {
        target.moving = event == EVENT_SYSTEM_MOVESIZESTART;
        target.lastDrag = GetTickCount64();
        if (target.moving) SetTimer(controller, moveTimer, 10, nullptr);
        else KillTimer(controller, moveTimer);
        schedule();
        return;
    }
    if (object != OBJID_WINDOW || child || !h) return;
    // Unsnap can discard the region. Refit immediately using the last measured
    // height instead of waiting for the separate popup-location notification.
    if (event == EVENT_OBJECT_LOCATIONCHANGE && h == target.window && enabled &&
        target.clipped && !scanning && (target.moving || (GetAsyncKeyState(VK_LBUTTON) & 0x8000))) {
        scanning = true;
        scan();
        scanning = false;
        return;
    }
    if (h == target.window || h == target.ad ||
        (event == EVENT_OBJECT_SHOW && GetWindow(h, GW_OWNER) == target.window)) schedule();
}

void unwatch() {
    for (auto& hook : events) {
        if (hook) UnhookWinEvent(hook);
        hook = nullptr;
    }
}

void watch() {
    // Only observe KakaoTalkUI and coalesce events on our own message queue.
    constexpr DWORD ids[] = {EVENT_OBJECT_SHOW, EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_DESTROY,
        EVENT_OBJECT_HIDE, EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND};
    for (size_t i = 0; i < ARRAYSIZE(ids); ++i)
        events[i] = SetWinEventHook(ids[i], ids[i], nullptr, changed,
            target.pid, 0, WINEVENT_OUTOFCONTEXT);
}

// IsWindowArranged was added in Windows 10 1903. Keep it out of the import
// table so that the loader can start this executable on 1809 as well.
using SnapQuery = BOOL (WINAPI*)(HWND);
SnapQuery loadSnapQuery() {
    FARPROC proc = GetProcAddress(GetModuleHandleW(L"user32.dll"), "IsWindowArranged");
    SnapQuery query{};
    static_assert(sizeof(query) == sizeof(proc));
    std::memcpy(&query, &proc, sizeof(query));
    return query;
}

bool halfZone(const RECT& frame, const RECT& work, int tolerance, RECT& zone) {
    const LONG middle = work.left + width(work)/2;
    if (abs(frame.top-work.top) > tolerance || abs(frame.bottom-work.bottom) > tolerance) return false;
    const bool left = abs(frame.left - work.left) <= tolerance && abs(frame.right - middle) <= tolerance;
    const bool right = abs(frame.right - work.right) <= tolerance && abs(frame.left - middle) <= tolerance;
    if (!left && !right) return false;
    zone = left ? RECT{work.left,work.top,middle,work.bottom} : RECT{middle,work.top,work.right,work.bottom};
    return true;
}

bool monitorWork(HWND window, RECT& work) {
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return false;
    work = monitor.rcWork;
    return true;
}

bool arranged(const Target& t, const RECT* current = nullptr) {
    static const SnapQuery query = loadSnapQuery();
    if (query) return query(t.window) != FALSE;

    // On 1809, only adjust a half-screen window with a distinct restore size.
    // Compare sizes since placement and screen coordinates can have different origins.
    RECT frame{}, work{}, zone{};
    if (current) frame = *current;
    else if (!GetWindowRect(t.window, &frame)) return false;
    if (!IsRectEmpty(&t.expanded) && EqualRect(&frame, &t.expanded)) return true;
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);
    if (!GetWindowPlacement(t.window, &placement) || placement.showCmd != SW_SHOWNORMAL) return false;
    const RECT& normal = placement.rcNormalPosition;
    if (width(normal) == width(frame) && height(normal) == height(frame)) return false;
    return monitorWork(t.window, work) && halfZone(frame, work, MulDiv(16, GetDpiForWindow(t.window), 96), zone);
}

void unclip(Target& t) {
    KillTimer(controller, snapTimer);
    t.waitSnap = false;
    if (GetCapture() == grip) ReleaseCapture();
    ShowWindow(grip, SW_HIDE);
    if (t.clipped && processId(t.window) == t.pid) {
        SetWindowRgn(t.window, nullptr, TRUE);
    }
    if (t.changedFrame && processId(t.window) == t.pid) {
        RECT frame{};
        bool restore = !IsZoomed(t.window) && GetWindowRect(t.window, &frame) &&
            EqualRect(&frame, &t.expanded) && arranged(t, &frame);
        DWMNCRENDERINGPOLICY policy = DWMNCRP_USEWINDOWSTYLE;
        DwmSetWindowAttribute(t.window, DWMWA_NCRENDERING_POLICY, &policy, sizeof(policy));
        if (t.changedCorner)
            DwmSetWindowAttribute(t.window, DWMWA_WINDOW_CORNER_PREFERENCE, &t.corner, sizeof(t.corner));
        if (restore)
            SetWindowPos(t.window, nullptr, t.zone.left - t.border, t.zone.top,
                width(t.zone) + 2*t.border, height(t.zone) + t.border, placeFlags);
    }
    t.expanded = {};
    t.zone = {};
    t.pendingZone = {};
    t.changedFrame = false;
    t.changedCorner = false;
    t.clipped = false;
}

void release() {
    unwatch();
    KillTimer(controller, moveTimer);
    unclip(target);
    if (target.hidden && valid(target) && IsWindowVisible(target.window) &&
        !IsIconic(target.window) && adView(target))
        ShowWindowAsync(target.ad, SW_SHOWNA);
    target = {};
}

void positionGrip(const RECT& visible, int dpi) {
    // The native bottom resize border is below the clipped banner. Include a
    // few logical pixels inside the visible edge so it can be grabbed directly.
    const bool framed = (GetWindowLongW(target.window, GWL_STYLE) & WS_THICKFRAME) != 0;
    HWND above = GetWindow(target.window, GW_HWNDPREV);
    const int band = MulDiv(5, dpi, 96);
    const int inside = MulDiv(4, dpi, 96);
    RECT goal = visible;
    InflateRect(&goal, band, band);
    RECT old{};
    GetWindowRect(grip, &old);
    static int previousDpi{};
    static bool previousFrame{};
    const bool rebuild = previousDpi != dpi || previousFrame != framed || !IsWindowVisible(grip) ||
        width(old) != width(goal) || height(old) != height(goal);
    if (!rebuild && above == grip && EqualRect(&old, &goal)) return;
    if (rebuild) {
        // Custom Qt frames need only the missing bottom edge. Keep all other
        // sides and the interior available to KakaoTalk.
        const int bottom = height(goal) - band - inside;
        HRGN ring = CreateRectRgn(0, framed ? 0 : bottom, width(goal), height(goal));
        bool ok = ring != nullptr;
        if (ok && framed) {
            HRGN hole = CreateRectRgn(band + 1, band + 1, width(goal) - band - 1, bottom);
            ok = hole && CombineRgn(ring, ring, hole, RGN_DIFF) != ERROR;
            if (hole) DeleteObject(hole);
        }
        if (!ok || !SetWindowRgn(grip, ring, FALSE)) {
            if (ring) DeleteObject(ring);
            ShowWindow(grip, SW_HIDE);
            return;
        }
        previousDpi = dpi;
        previousFrame = framed;
    }
    SetWindowPos(grip, above == grip ? nullptr : above, goal.left, goal.top, width(goal), height(goal),
        SWP_NOACTIVATE | SWP_SHOWWINDOW | (above == grip ? SWP_NOZORDER : 0));
}

bool hasRegion(HWND h, const RECT* wanted = nullptr) {
    HRGN r = CreateRectRgn(0, 0, 0, 0);
    if (!r) return true;
    int result = GetWindowRgn(h, r);
    RECT bounds{};
    bool match = result != ERROR && (!wanted || (GetRgnBox(r, &bounds) != ERROR && EqualRect(&bounds, wanted)));
    DeleteObject(r);
    return match;
}

// The snap zone is a screen rectangle, separate from the deliberately larger
// Qt client. Never derive it by adding to our previous adjustment.
bool fillHalf(Target& t, const RECT& frame, const RECT& visible) {
    if (EqualRect(&frame, &t.expanded)) return false;
    RECT work{}, zone{};
    if (!monitorWork(t.window, work)) return false;
    const int tolerance = MulDiv(16, GetDpiForWindow(t.window), 96);
    if (!halfZone(frame, work, tolerance, zone)) {
        t.zone = t.expanded = t.pendingZone = {};
        return false;
    }
    if (!EqualRect(&frame, &t.pendingZone)) {
        t.pendingZone = frame;
        t.waitSnap = true;
        SetTimer(controller, snapTimer, 190, nullptr);
        return false;
    }
    if (t.waitSnap || t.moving) return false;
    // Windows interprets an expanded half as a floating window on Win+Arrow.
    // Preserve the native intermediate restore step, but never redirect a drag.
    if (!IsRectEmpty(&t.zone) && t.zone.top == work.top && t.zone.bottom == work.bottom &&
        (t.zone.left == work.left || t.zone.right == work.right) &&
        (zone.left == t.zone.right || zone.right == t.zone.left) &&
        GetTickCount64() - t.lastDrag > 700) {
        t.expanded = t.zone = t.pendingZone = {};
        ShowWindowAsync(t.window, SW_RESTORE);
        return true;
    }
    RECT next{frame.left + zone.left - visible.left, frame.top + zone.top - visible.top,
        frame.right + zone.right - visible.right, frame.bottom + zone.bottom - visible.bottom};
    if (!SetWindowPos(t.window, nullptr, next.left, next.top, width(next), height(next), placeFlags)) return false;
    t.expanded = next;
    t.zone = zone;
    t.pendingZone = {};
    schedule();
    return true;
}

void layout(Target& t, const RECT& frame, const RECT& ad) {
    if (t.skipClip || IsZoomed(t.window)) {
        unclip(t);
        return;
    }
    if (!t.clipped && hasRegion(t.window)) {
        t.skipClip = true; // Never overwrite another application's existing region.
        return;
    }
    const UINT dpi = GetDpiForWindow(t.window);
    const bool snapped = arranged(t, &frame);
    POINT origin{};
    RECT client{};
    if (!ClientToScreen(t.window, &origin) || !GetClientRect(t.window, &client)) return;
    RECT visible{origin.x, origin.y, origin.x + width(client), origin.y + height(client) - height(ad)};
    if (!snapped) {
        t.zone = t.expanded = t.pendingZone = {};
    } else if (fillHalf(t, frame, visible)) return;
    RECT relative = visible;
    OffsetRect(&relative, -frame.left, -frame.top);
    if (!t.changedFrame) {
        RECT bounds{};
        if (SUCCEEDED(DwmGetWindowAttribute(t.window, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds))))
            t.border = bounds.left - frame.left;
        if (t.border <= 0 || t.border > 48) t.border = GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) +
            GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi) - 2;
        // Windows 10 has no corner preference. Only change a value we can restore.
        const bool hasCorners = SUCCEEDED(DwmGetWindowAttribute(t.window,
            DWMWA_WINDOW_CORNER_PREFERENCE, &t.corner, sizeof(t.corner)));
        DWMNCRENDERINGPOLICY policy = DWMNCRP_DISABLED;
        DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_DONOTROUND;
        t.changedFrame = SUCCEEDED(DwmSetWindowAttribute(t.window, DWMWA_NCRENDERING_POLICY, &policy, sizeof(policy)));
        if (!t.changedFrame) { t.skipClip = true; return; }
        t.changedCorner = hasCorners && SUCCEEDED(DwmSetWindowAttribute(t.window,
            DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner)));
        // DWM can replace the application region asynchronously during the transition.
        SetTimer(controller, verifyFrame, 100, nullptr);
    }
    if (!t.clipped || !EqualRect(&relative, &t.visible) || t.dpi != dpi || !hasRegion(t.window, &relative)) {
        int diameter = MulDiv(14, dpi, 96);
        HRGN region = (snapped || !t.changedCorner) ? CreateRectRgnIndirect(&relative) :
            CreateRoundRectRgn(relative.left, relative.top, relative.right + 1, relative.bottom + 1, diameter, diameter);
        if (!region || !SetWindowRgn(t.window, region, TRUE)) {
            if (region) DeleteObject(region);
            unclip(t);
            t.skipClip = true;
            return;
        }
        t.clipped = true;
        t.visible = relative;
        t.dpi = dpi;
    }
    if (snapped || t.moving) ShowWindow(grip, SW_HIDE);
    else positionGrip(visible, dpi);
}

const wchar_t* status() {
    if (!enabled) return L"차단 일시 중지";
    if (!target.hidden) return L"하단 광고 대기 중";
    return L"광고 차단 중";
}

void updateTip() {
    wchar_t tip[128];
    swprintf_s(tip, L"%s · %s", name, status());
    if (!wcscmp(tray.szTip, tip)) return;
    wcscpy_s(tray.szTip, tip);
    tray.hIcon = enabled ? activeIcon : pausedIcon;
    if (trayReady) Shell_NotifyIconW(NIM_MODIFY, &tray);
}

void addTray() {
    trayReady = Shell_NotifyIconW(NIM_ADD, &tray) != FALSE;
}

void showUpdate(WPARAM version) {
    swprintf_s(updateLabel, L"새 버전 v%u.%u.%u 보기", static_cast<unsigned>(version >> 32),
        static_cast<unsigned>((version >> 16) & 65535), static_cast<unsigned>(version & 65535));
    NOTIFYICONDATAW notification = tray;
    notification.uFlags = NIF_INFO;
    notification.dwInfoFlags = NIIF_INFO | NIIF_RESPECT_QUIET_TIME;
    wcscpy_s(notification.szInfoTitle, name);
    swprintf_s(notification.szInfo, L"업데이트가 있습니다. 클릭하여 GitHub에서 %s", updateLabel);
    Shell_NotifyIconW(NIM_MODIFY, &notification);
}

void startupError() {
    MessageBoxW(controller, L"시작 프로그램 설정을 변경할 수 없습니다. 실행 파일 경로와 권한을 확인하세요.",
        name, MB_OK | MB_ICONWARNING);
}

void scan() {
    if (!enabled) return;
    if (target.pid && !valid(target)) release();
    if (!target.pid) {
        EnumWindows(findBanner, reinterpret_cast<LPARAM>(&target));
        if (!target.pid) return;
        watch();
    }
    if (IsIconic(target.window) || !IsWindowVisible(target.window)) {
        ShowWindow(grip, SW_HIDE);
        return;
    }
    RECT frame{}, ad{};
    if (measure(target, frame, ad)) target.lastAdHeight = height(ad);
    else {
        // Owner and popup move separately. During the drag only the client
        // origin and the validated banner height are needed.
        if (target.hidden && target.lastAdHeight > 0 && !IsRectEmpty(&frame) && target.dpi == GetDpiForWindow(target.window)) {
            RECT prior{0, 0, 1, target.lastAdHeight};
            layout(target, frame, prior);
        } else if (IsZoomed(target.window)) unclip(target);
        return;
    }
    if (IsWindowVisible(target.ad)) {
        if (!adView(target) || !ShowWindowAsync(target.ad, SW_HIDE)) {
            target.hidden = false;
            unclip(target);
            return;
        }
        target.hidden = true;
    }
    if (target.hidden) layout(target, frame, ad);
}

void command(UINT id) {
    switch (id) {
    case toggle:
        if (!app::setBlocking(!enabled)) {
            MessageBoxW(controller, L"광고 차단 설정을 저장할 수 없습니다.", name, MB_OK | MB_ICONWARNING);
            break;
        }
        enabled = !enabled;
        if (!enabled) release();
        else schedule();
        break;
    case startup:
        if (!app::setStartup(!app::startupEnabled())) startupError();
        break;
    case autoUpdate:
        if (!app::setUpdateCheck(!checkUpdates)) {
            MessageBoxW(controller, L"자동 업데이트 확인 설정을 저장할 수 없습니다.", name, MB_OK | MB_ICONWARNING);
            break;
        }
        checkUpdates = !checkUpdates;
        if (!checkUpdates && *updateLabel) {
            *updateLabel = 0;
            NOTIFYICONDATAW dismiss = tray;
            dismiss.uFlags = NIF_INFO;
            Shell_NotifyIconW(NIM_MODIFY, &dismiss);
        }
        break;
    case github:
    case releases:
        app::openGitHub(controller, id == releases);
        break;
    case removeProgram:
        if (MessageBoxW(controller,
            L"KakaoTalkAdBlocker를 제거하시겠습니까?\n\n"
            L"자동 실행 등록과 복사본, 저장된 설정을 삭제합니다.\n"
            L"다운로드한 원본 파일은 그대로 남습니다.",
            name, MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION | MB_SETFOREGROUND) != IDYES) break;
        if (!app::uninstall()) {
            MessageBoxW(controller, L"제거를 완료하지 못했습니다. 파일과 설정에 대한 접근 권한을 확인한 뒤 다시 시도하세요.",
                name, MB_OK | MB_ICONWARNING);
            break;
        }
        SendMessageW(controller, WM_CLOSE, 0, 0);
        return;
    case quit:
        PostMessageW(controller, WM_CLOSE, 0, 0);
        break;
    }
    updateTip();
}

void contextMenu() {
    POINT pt{};
    GetCursorPos(&pt);
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | (enabled ? MF_CHECKED : 0), toggle, L"광고 차단");
    AppendMenuW(menu, MF_STRING | (app::startupEnabled() ? MF_CHECKED : 0), startup, L"Windows 시작 시 실행");
    AppendMenuW(menu, MF_STRING | (checkUpdates ? MF_CHECKED : 0), autoUpdate, L"자동 업데이트 확인");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    if (*updateLabel) AppendMenuW(menu, MF_STRING, releases, updateLabel);
    AppendMenuW(menu, MF_STRING, github, L"GitHub 열기\tv" APP_VERSION);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, removeProgram, L"프로그램 제거...");
    AppendMenuW(menu, MF_STRING, quit, L"종료");
    SetForegroundWindow(controller);
    UINT id = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, controller, nullptr);
    DestroyMenu(menu);
    PostMessageW(controller, WM_NULL, 0, 0);
    command(id);
}

LRESULT CALLBACK trayProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (taskbarCreated && msg == taskbarCreated) {
        addTray();
        return 0;
    }
    switch (msg) {
    case WM_TIMER:
        if (w == watchdog && !trayReady) addTray();
        if (w == snapTimer) {
            KillTimer(h, snapTimer);
            target.waitSnap = false;
        }
        if (w == moveTimer && !(GetAsyncKeyState(VK_LBUTTON) & 0x8000)) {
            KillTimer(h, moveTimer);
            target.moving = false;
        }
        if (w == verifyFrame) KillTimer(h, verifyFrame);
        schedule();
        return 0;
    case scanMessage:
        pending = false;
        if (scanning) return 0;
        scanning = true;
        scan();
        scanning = false;
        updateTip();
        return 0;
    case app::versionMessage:
        return static_cast<LRESULT>(app::versionNumber);
    case app::updateMessage:
        if (checkUpdates) showUpdate(w);
        return 0;
    case trayMessage:
        if (l == WM_LBUTTONDBLCLK) command(toggle);
        if (l == WM_RBUTTONUP) contextMenu();
        if (l == NIN_BALLOONUSERCLICK && *updateLabel) command(releases);
        return 0;
    case WM_COMMAND:
        command(LOWORD(w));
        return 0;
    case WM_ENDSESSION:
        if (!w) return 0;
        [[fallthrough]];
    case WM_CLOSE:
        enabled = false;
        release();
        Shell_NotifyIconW(NIM_DELETE, &tray);
        DestroyWindow(grip);
        DestroyWindow(h);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

int edgeAt(HWND h, POINT p) {
    RECT r{};
    GetWindowRect(h, &r);
    int corner = MulDiv(14, GetDpiForWindow(h), 96);
    const bool left = p.x < r.left + corner, right = p.x >= r.right - corner;
    if (p.y < r.top + corner) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
    if (p.y >= r.bottom - corner) return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
    return left ? HTLEFT : HTRIGHT;
}

LRESULT CALLBACK gripProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_SETCURSOR) {
        POINT p{};
        GetCursorPos(&p);
        int edge = edgeAt(h, p);
        SetCursor(LoadCursorW(nullptr, edge == HTBOTTOMLEFT || edge == HTTOPRIGHT ? IDC_SIZENESW :
            edge == HTBOTTOMRIGHT || edge == HTTOPLEFT ? IDC_SIZENWSE :
            edge == HTLEFT || edge == HTRIGHT ? IDC_SIZEWE : IDC_SIZENS));
        return TRUE;
    }
    if (msg == WM_LBUTTONDOWN && target.clipped && valid(target)) {
        if (!GetWindowRect(target.window, &drag.initial)) return 0;
        const DWORD pos = GetMessagePos();
        drag.start = {GET_X_LPARAM(pos), GET_Y_LPARAM(pos)};
        drag.edge = edgeAt(h, drag.start);
        SetForegroundWindow(target.window);
        SetCapture(h);
        return 0;
    }
    if ((msg == WM_MOUSEMOVE || msg == WM_LBUTTONUP) && GetCapture() == h) {
        if (msg == WM_LBUTTONUP) ReleaseCapture();
        if ((msg == WM_MOUSEMOVE && !(w & MK_LBUTTON)) || !target.clipped || !valid(target) ||
            arranged(target) || IsZoomed(target.window)) {
            ReleaseCapture();
            return 0;
        }
        // The cursor can already be somewhere else when this message is dispatched.
        const DWORD pos = GetMessagePos();
        POINT p{GET_X_LPARAM(pos), GET_Y_LPARAM(pos)};
        RECT r = drag.initial;
        int edge = drag.edge;
        if (edge == HTBOTTOM || edge == HTBOTTOMLEFT || edge == HTBOTTOMRIGHT) r.bottom += p.y - drag.start.y;
        if (edge == HTTOP || edge == HTTOPLEFT || edge == HTTOPRIGHT) r.top += p.y - drag.start.y;
        if (edge == HTLEFT || edge == HTTOPLEFT || edge == HTBOTTOMLEFT) r.left += p.x - drag.start.x;
        if (edge == HTRIGHT || edge == HTTOPRIGHT || edge == HTBOTTOMRIGHT) r.right += p.x - drag.start.x;
        if (width(r) < 1 || height(r) < 1) return 0;
        SetWindowPos(target.window, nullptr, r.left, r.top, width(r), height(r), placeFlags);
        schedule();
        return 0;
    }
    if (msg == WM_CANCELMODE) {
        if (GetCapture() == h) ReleaseCapture();
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    // Serialize launches until the next controller can answer version queries.
    // Keep the original Tray handle open across the handoff for older builds.
    HANDLE gate = CreateMutexW(nullptr, FALSE, L"Local\\KakaoTalkAdBlocker.Start");
    if (!gate) return 1;
    const DWORD entered = WaitForSingleObject(gate, 8000);
    if (entered != WAIT_OBJECT_0 && entered != WAIT_ABANDONED) return 1;
    HANDLE lock = CreateMutexW(nullptr, FALSE, L"Local\\KakaoTalkAdBlocker.Tray");
    if (!lock) return 1;
    const bool existing = GetLastError() == ERROR_ALREADY_EXISTS;
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = trayProc;
    wc.lpszClassName = name;
    if (!RegisterClassW(&wc)) return 1;
    // Prepare the windows and icons before closing the running version.
    // Give this controller its discoverable title only after the switch.
    controller = CreateWindowExW(WS_EX_TOOLWINDOW, name, nullptr, WS_POPUP,
        0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    wc.lpfnWndProc = gripProc;
    wc.lpszClassName = L"KakaoTalkAdBlocker.Resize";
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    if (!controller || !RegisterClassW(&wc)) return 1;
    grip = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        wc.lpszClassName, nullptr, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (!grip || !SetLayeredWindowAttributes(grip, 0, 1, LWA_ALPHA)) return 1;

    taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    tray.cbSize = sizeof(tray);
    tray.hWnd = controller;
    tray.uID = 1;
    tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    tray.uCallbackMessage = trayMessage;
    const int size = GetSystemMetrics(SM_CXSMICON);
    activeIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, size, size, LR_SHARED));
    pausedIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(2), IMAGE_ICON, size, size, LR_SHARED));
    if (!activeIcon || !pausedIcon) return 1;
    if (existing && !app::replaceOlderInstance()) {
        CloseHandle(lock);
        ReleaseMutex(gate);
        CloseHandle(gate);
        return 0;
    }
    SetWindowTextW(controller, name);
    enabled = app::blockingEnabled();
    updateTip();
    addTray();
    SetTimer(controller, watchdog, 2000, nullptr);
    schedule();
    if (!app::initializeStartup()) startupError();
    checkUpdates = app::updateCheckEnabled();
    if (checkUpdates) app::checkForUpdate(controller);
    ReleaseMutex(gate);
    CloseHandle(gate);
    MSG m{};
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    app::finishStartupCleanup();
    CloseHandle(lock);
    return 0;
}
