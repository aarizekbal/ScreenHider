// ScreenHider — Milestone 1
// Lists top-level windows and attempts to hide a selected window from screen
// capture via SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE), plus removes it
// from the taskbar via ITaskbarList::DeleteTab.
//
// PURPOSE OF THIS MILESTONE: determine empirically whether the display-affinity
// call succeeds on a window owned by ANOTHER process (no injection yet). The
// status column reports TRUE/FALSE + GetLastError so we can see per-window.

#include <windows.h>
#include <commctrl.h>
#include <shobjidl_core.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <psapi.h>
#include <dwmapi.h>
#include <string>
#include <vector>
#include <map>
#include <set>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "uxtheme.lib")

#define IDI_APPICON 1   // matches app.rc

// Load the app icon from resources at the requested size (falls back to stock).
static HICON LoadAppIcon(int cx, int cy) {
    HICON h = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
        MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, cx, cy, LR_DEFAULTCOLOR));
    return h ? h : LoadIconW(nullptr, IDI_APPLICATION);
}

// Older SDKs / safety: ensure the constant exists.
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace {

struct WinInfo {
    HWND      hwnd;
    DWORD     pid;
    std::wstring title;
    std::wstring proc;
};

HWND         g_list      = nullptr;
HWND         g_status    = nullptr;
HWND         g_mainWnd   = nullptr;
HWND         g_btnHide   = nullptr;
HWND         g_btnUnhide = nullptr;
HWND         g_btnRefresh= nullptr;
HWND         g_btnReset  = nullptr;

// System-tray (notification area) state.
constexpr UINT WM_TRAYICON = WM_APP + 1;
constexpr UINT TRAY_UID    = 1;
NOTIFYICONDATAW g_nid = {0};
bool            g_trayShown = false;
std::vector<WinInfo> g_rows;

constexpr int ID_LIST      = 1001;
constexpr int ID_HIDE      = 1002;
constexpr int ID_UNHIDE    = 1003;
constexpr int ID_REFRESH   = 1004;
constexpr int ID_RESET       = 1007;
constexpr int ID_TRAY_OPEN   = 1010;
constexpr int ID_TRAY_RESET  = 1011;
constexpr int ID_TRAY_EXIT   = 1012;

inline HMENU MenuId(int id) { return reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)); }

// ---------------------------------------------------------------------------
// Injection engine
//
// SetWindowDisplayAffinity only works on a window owned by the calling process.
// To hide another app's window we load a small DLL into that window's thread
// with SetWindowsHookEx(WH_GETMESSAGE), then PostMessage a private registered
// message to the window. The hook runs inside the target process and makes the
// affinity call there, where the window is owned locally.
// ---------------------------------------------------------------------------

std::map<HWND, HHOOK> g_activeHooks;   // targets we currently have hooked
std::set<HWND>        g_hidden;        // windows currently hidden from capture
HMODULE               g_hookDll = nullptr;
HOOKPROC              g_hookProc = nullptr;
UINT                  g_affinityMsg = 0;

std::wstring ExeDir() {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring p(path);
    size_t slash = p.find_last_of(L'\\');
    return (slash == std::wstring::npos) ? L"." : p.substr(0, slash);
}

// True if pid is a 64-bit process (assumes host OS is 64-bit, which we require).
bool IsProcess64Bit(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return true;  // default assumption; will be reported on failure
    BOOL wow = FALSE;
    IsWow64Process(h, &wow);
    CloseHandle(h);
    return !wow;           // running under WOW64 => 32-bit process
}

bool EnsureHookLoaded(std::wstring& err) {
    if (g_hookProc) return true;
    if (!g_affinityMsg) g_affinityMsg = RegisterWindowMessageW(L"ScreenHider_SetAffinity_v1");
    std::wstring dll = ExeDir() + L"\\ScreenHiderHook64.dll";
    g_hookDll = LoadLibraryW(dll.c_str());
    if (!g_hookDll) { err = L"could not load " + dll + L" (err " + std::to_wstring(GetLastError()) + L")"; return false; }
    g_hookProc = reinterpret_cast<HOOKPROC>(GetProcAddress(g_hookDll, "GetMsgProc"));
    if (!g_hookProc) { err = L"GetMsgProc export not found in hook DLL"; return false; }
    return true;
}

void PostAffinity(HWND target, DWORD tid, DWORD affinity) {
    if (!g_affinityMsg) g_affinityMsg = RegisterWindowMessageW(L"ScreenHider_SetAffinity_v1");
    PostMessageW(target, g_affinityMsg, static_cast<WPARAM>(affinity), 0);
    PostThreadMessageW(tid, WM_NULL, 0, 0);   // wake an idle thread so the hook fires
}

// Returns empty string on success, otherwise an error description.
std::wstring InjectSetAffinity(HWND target, DWORD affinity) {
    DWORD pid = 0;
    DWORD tid = GetWindowThreadProcessId(target, &pid);
    if (!tid) return L"could not get target thread";

    if (!IsProcess64Bit(pid))
        return L"target is a 32-bit app (not supported)";

    std::wstring err;
    if (!EnsureHookLoaded(err)) return err;

    auto it = g_activeHooks.find(target);
    if (it == g_activeHooks.end()) {
        HHOOK h = SetWindowsHookExW(WH_GETMESSAGE, g_hookProc, g_hookDll, tid);
        if (!h) return L"SetWindowsHookEx failed (err " + std::to_wstring(GetLastError()) +
                       L") — target may be elevated; try running ScreenHider as administrator";
        g_activeHooks[target] = h;
    }

    PostAffinity(target, tid, affinity);
    return L"";
}

void RemoveHook(HWND target) {
    auto it = g_activeHooks.find(target);
    if (it != g_activeHooks.end()) {
        UnhookWindowsHookEx(it->second);
        g_activeHooks.erase(it);
    }
}

std::wstring ProcessNameForPid(DWORD pid) {
    std::wstring name = L"?";
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h) {
        wchar_t buf[MAX_PATH];
        DWORD sz = MAX_PATH;
        if (QueryFullProcessImageNameW(h, 0, buf, &sz)) {
            std::wstring full(buf);
            size_t slash = full.find_last_of(L'\\');
            name = (slash == std::wstring::npos) ? full : full.substr(slash + 1);
        }
        CloseHandle(h);
    }
    return name;
}

// Filter: visible, has a title, is a genuine top-level app window (appears on
// the taskbar per the standard alt-tab heuristic).
bool IsAltTabWindow(HWND hwnd) {
    if (!IsWindowVisible(hwnd)) return false;
    if (GetWindowTextLengthW(hwnd) == 0) return false;

    HWND owner = GetWindow(hwnd, GW_OWNER);
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);

    if (ex & WS_EX_TOOLWINDOW) return false;
    if (owner != nullptr && !(ex & WS_EX_APPWINDOW)) return false;

    // Skip cloaked (e.g. background UWP) windows.
    int cloaked = 0;
    // DWMWA_CLOAKED = 14; use dwmapi lazily to avoid extra link if unavailable.
    typedef HRESULT (WINAPI *DwmGetAttrFn)(HWND, DWORD, PVOID, DWORD);
    static DwmGetAttrFn dwmGet = []() -> DwmGetAttrFn {
        HMODULE m = LoadLibraryW(L"dwmapi.dll");
        return m ? reinterpret_cast<DwmGetAttrFn>(GetProcAddress(m, "DwmGetWindowAttribute")) : nullptr;
    }();
    if (dwmGet && SUCCEEDED(dwmGet(hwnd, 14 /*DWMWA_CLOAKED*/, &cloaked, sizeof(cloaked))) && cloaked)
        return false;

    return true;
}

BOOL CALLBACK EnumProc(HWND hwnd, LPARAM) {
    if (hwnd == g_mainWnd) return TRUE;           // don't list ourselves in the picker
    if (!IsAltTabWindow(hwnd)) return TRUE;

    wchar_t title[512] = {0};
    GetWindowTextW(hwnd, title, 512);

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);

    g_rows.push_back({ hwnd, pid, title, ProcessNameForPid(pid) });
    return TRUE;
}

void SetStatus(const std::wstring& s) {
    if (g_status) SetWindowTextW(g_status, s.c_str());
}

void RefreshList() {
    g_rows.clear();
    ListView_DeleteAllItems(g_list);
    EnumWindows(EnumProc, 0);

    for (int i = 0; i < static_cast<int>(g_rows.size()); ++i) {
        LVITEMW it = {0};
        it.mask = LVIF_TEXT | LVIF_PARAM;
        it.iItem = i;
        it.lParam = i;
        it.pszText = const_cast<LPWSTR>(g_rows[i].title.c_str());
        int row = ListView_InsertItem(g_list, &it);

        ListView_SetItemText(g_list, row, 1, const_cast<LPWSTR>(g_rows[i].proc.c_str()));
        // Preserve hidden state across refreshes.
        const wchar_t* status = g_hidden.count(g_rows[i].hwnd) ? L"HIDDEN" : L"";
        ListView_SetItemText(g_list, row, 2, const_cast<LPWSTR>(status));
    }
    int hiddenCount = static_cast<int>(g_hidden.size());
    SetStatus(L"Listed " + std::to_wstring(g_rows.size()) + L" windows"
              + (hiddenCount ? L" (" + std::to_wstring(hiddenCount) + L" currently hidden)" : L"")
              + L". Select one and click Hide.");
}

int SelectedRow() {
    return ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
}

void ReportOnRow(int row, const std::wstring& text) {
    ListView_SetItemText(g_list, row, 2, const_cast<LPWSTR>(text.c_str()));
}

// Apply hide/unhide to a single row; returns empty on success else an error.
std::wstring ApplyToRow(int row, bool hide) {
    LVITEMW it = {0};
    it.mask = LVIF_PARAM;
    it.iItem = row;
    ListView_GetItem(g_list, &it);
    const WinInfo& w = g_rows[static_cast<int>(it.lParam)];

    DWORD affinity = hide ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE;
    // The injected DLL applies both the capture-hide and the taskbar button.
    std::wstring err = InjectSetAffinity(w.hwnd, affinity);

    if (err.empty()) {
        if (hide) g_hidden.insert(w.hwnd);
        else      g_hidden.erase(w.hwnd);
    }

    ReportOnRow(row, err.empty() ? (hide ? L"HIDDEN" : L"") : (L"FAILED: " + err));
    return err;
}

// Hide or unhide every selected window in the list.
void ApplyAffinity(bool hide) {
    if (ListView_GetSelectedCount(g_list) == 0) {
        SetStatus(L"Select one or more windows in the list first "
                  L"(Ctrl-click to add, Shift-click for a range).");
        return;
    }

    int ok = 0, fail = 0;
    std::wstring lastErr;
    int row = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
    while (row >= 0) {
        std::wstring err = ApplyToRow(row, hide);
        if (err.empty()) ++ok; else { ++fail; lastErr = err; }
        row = ListView_GetNextItem(g_list, row, LVNI_SELECTED);
    }

    std::wstring verb = hide ? L"Hidden " : L"Restored ";
    std::wstring msg = verb + std::to_wstring(ok) + L" window(s).";
    if (fail) msg += L" " + std::to_wstring(fail) + L" failed (" + lastErr + L").";
    SetStatus(msg);
}

// Keep this app's own window permanently excluded from capture.
void SelfHide() {
    SetWindowDisplayAffinity(g_mainWnd, WDA_EXCLUDEFROMCAPTURE);
}

// Unhide every window this app has hidden (capture + taskbar) and drop injections.
void ResetAll() {
    // Restore every currently-hidden window (both 32- and 64-bit paths). The
    // injected DLL handles capture + taskbar when it sees the "show" message.
    std::vector<HWND> hidden(g_hidden.begin(), g_hidden.end());
    int restored = 0;
    for (HWND h : hidden) {
        if (!IsWindow(h)) continue;
        InjectSetAffinity(h, WDA_NONE);   // post "show" while hook/helper is alive
        ++restored;
    }

    // Let target threads process the posted "show" messages before we tear the
    // injections down (unloading the DLL from them).
    if (!hidden.empty()) Sleep(180);

    for (auto& kv : g_activeHooks) UnhookWindowsHookEx(kv.second);
    g_activeHooks.clear();
    g_hidden.clear();
    // This app itself intentionally stays hidden from capture.

    // Clear the Status column.
    int n = ListView_GetItemCount(g_list);
    for (int i = 0; i < n; ++i)
        ListView_SetItemText(g_list, i, 2, const_cast<LPWSTR>(L""));

    SetStatus(L"Reset complete. Restored " + std::to_wstring(restored) +
              L" window(s) — all other windows are visible to capture again.");
}

// Base (96-DPI) layout metrics; scaled per-monitor in DoLayout.
namespace layout {
    constexpr int MARGIN   = 10;
    constexpr int BTN_H    = 32;
    constexpr int STATUS_H = 60;
    constexpr int GAP      = 8;
    // Button widths at 96 DPI, in creation order.
    constexpr int BTN_W[4] = { 120, 130, 110, 110 };
    constexpr int MIN_CLIENT_W = MARGIN*2 + 120+130+110+110 + GAP*3; // fits one row
    constexpr int MIN_CLIENT_H = 260;
}

void ApplyFontToChildren(HWND parent, HFONT font) {
    for (HWND c = GetWindow(parent, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT))
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
}

// Position every child based on the current client size and this monitor's DPI,
// so controls stay visible and correctly sized on any screen / scaling factor.
void DoLayout(HWND hwnd) {
    UINT dpi = GetDpiForWindow(hwnd);
    double s = dpi / 96.0;
    auto S = [&](int v) { return static_cast<int>(v * s + 0.5); };

    RECT rc; GetClientRect(hwnd, &rc);
    int cw = rc.right, ch = rc.bottom;

    int margin  = S(layout::MARGIN);
    int btnH    = S(layout::BTN_H);
    int statusH = S(layout::STATUS_H);
    int gap     = S(layout::GAP);

    int statusY = ch - margin - statusH;
    int btnY    = statusY - gap - btnH;
    int listH   = btnY - gap - margin;
    if (listH < S(80)) listH = S(80);

    MoveWindow(g_list, margin, margin, cw - margin*2, listH, TRUE);

    // Refresh the app font to match this monitor's DPI.
    static HFONT s_font = nullptr; static UINT s_fontDpi = 0;
    if (dpi != s_fontDpi) {
        NONCLIENTMETRICSW ncm = { sizeof(ncm) };
        SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
        HFONT nf = CreateFontIndirectW(&ncm.lfMessageFont);
        if (nf) {
            if (s_font) DeleteObject(s_font);
            s_font = nf; s_fontDpi = dpi;
            ApplyFontToChildren(hwnd, s_font);
        }
    }

    HWND btns[4] = { g_btnHide, g_btnUnhide, g_btnRefresh, g_btnReset };
    int x = margin;
    for (int i = 0; i < 4; ++i) {
        int w = S(layout::BTN_W[i]);
        MoveWindow(btns[i], x, btnY, w, btnH, TRUE);
        x += w + gap;
    }

    MoveWindow(g_status, margin, statusY, cw - margin*2, statusH, TRUE);
}

void CreateControls(HWND hwnd) {
    HINSTANCE inst = GetModuleHandleW(nullptr);

    g_list = CreateWindowExW(0, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SHOWSELALWAYS,
        0, 0, 10, 10, hwnd, MenuId(ID_LIST), inst, nullptr);   // multi-select (no LVS_SINGLESEL)
    ListView_SetExtendedListViewStyle(g_list,
        LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    SetWindowTheme(g_list, L"Explorer", nullptr);              // modern selection styling

    auto addCol = [&](int i, const wchar_t* txt, int cx) {
        LVCOLUMNW c = {0};
        c.mask = LVCF_TEXT | LVCF_WIDTH;
        c.pszText = const_cast<LPWSTR>(txt);
        c.cx = cx;
        ListView_InsertColumn(g_list, i, &c);
    };
    addCol(0, L"Window title", 420);
    addCol(1, L"Process",      170);
    addCol(2, L"Status",       120);

    auto mkBtn = [&](const wchar_t* txt, int id) {
        return CreateWindowExW(0, L"BUTTON", txt, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            0, 0, 10, 10, hwnd, MenuId(id), inst, nullptr);
    };
    g_btnHide    = mkBtn(L"Hide selected",   ID_HIDE);
    g_btnUnhide  = mkBtn(L"Unhide selected", ID_UNHIDE);
    g_btnRefresh = mkBtn(L"Refresh",         ID_REFRESH);
    g_btnReset   = mkBtn(L"Reset all",       ID_RESET);

    g_status = CreateWindowExW(0, L"STATIC", L"",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        0, 0, 10, 10, hwnd, nullptr, inst, nullptr);
}

// ---------------------------------------------------------------------------
// System tray (notification area)
// ---------------------------------------------------------------------------
void TrayAdd(HWND hwnd) {
    if (g_trayShown) return;
    g_nid = {0};
    g_nid.cbSize           = sizeof(g_nid);
    g_nid.hWnd             = hwnd;
    g_nid.uID              = TRAY_UID;
    g_nid.uFlags           = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon            = LoadAppIcon(GetSystemMetrics(SM_CXSMICON),
                                        GetSystemMetrics(SM_CYSMICON));
    wcscpy_s(g_nid.szTip, L"ScreenHider — running (click to open)");
    Shell_NotifyIconW(NIM_ADD, &g_nid);
    g_trayShown = true;
}

void TrayRemove() {
    if (!g_trayShown) return;
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    g_trayShown = false;
}

void ShowMainWindow(HWND hwnd) {
    ShowWindow(hwnd, SW_SHOW);
    ShowWindow(hwnd, SW_RESTORE);
    SetForegroundWindow(hwnd);
    TrayRemove();
}

void ShowTrayMenu(HWND hwnd) {
    POINT pt; GetCursorPos(&pt);
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, ID_TRAY_OPEN,  L"Open ScreenHider");
    AppendMenuW(m, MF_STRING, ID_TRAY_RESET, L"Reset all (unhide everything)");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_TRAY_EXIT,  L"Exit");
    SetForegroundWindow(hwnd);   // so the menu dismisses on outside click
    TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(m);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        g_mainWnd = hwnd;
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL,
            reinterpret_cast<LPARAM>(LoadAppIcon(GetSystemMetrics(SM_CXSMICON),
                                                 GetSystemMetrics(SM_CYSMICON))));
        SendMessageW(hwnd, WM_SETICON, ICON_BIG,
            reinterpret_cast<LPARAM>(LoadAppIcon(GetSystemMetrics(SM_CXICON),
                                                 GetSystemMetrics(SM_CYICON))));
        CreateControls(hwnd);
        DoLayout(hwnd);
        SelfHide();          // keep our own window out of all captures
        RefreshList();
        return 0;
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) {
            // Minimize to the notification area instead of the taskbar.
            ShowWindow(hwnd, SW_HIDE);
            TrayAdd(hwnd);
            return 0;
        }
        if (g_list) DoLayout(hwnd);
        return 0;
    case WM_TRAYICON:
        if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_LBUTTONDBLCLK)
            ShowMainWindow(hwnd);
        else if (LOWORD(lp) == WM_RBUTTONUP)
            ShowTrayMenu(hwnd);
        return 0;
    case WM_GETMINMAXINFO: {
        // Enforce a minimum client size (scaled) so buttons can never be clipped.
        UINT dpi = GetDpiForWindow(hwnd);
        double s = dpi / 96.0;
        RECT r = { 0, 0,
                   static_cast<LONG>(layout::MIN_CLIENT_W * s),
                   static_cast<LONG>(layout::MIN_CLIENT_H * s) };
        AdjustWindowRectExForDpi(&r, static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE)),
                                 FALSE, 0, dpi);
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = r.right - r.left;
        mmi->ptMinTrackSize.y = r.bottom - r.top;
        return 0;
    }
    case WM_DPICHANGED: {
        // Windows supplies the correct new window rect for the target monitor.
        RECT* nr = reinterpret_cast<RECT*>(lp);
        SetWindowPos(hwnd, nullptr, nr->left, nr->top,
                     nr->right - nr->left, nr->bottom - nr->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        DoLayout(hwnd);
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_HIDE:       ApplyAffinity(true);       return 0;
        case ID_UNHIDE:     ApplyAffinity(false);      return 0;
        case ID_REFRESH:    RefreshList();             return 0;
        case ID_RESET:      ResetAll(); RefreshList(); return 0;
        case ID_TRAY_OPEN:  ShowMainWindow(hwnd);      return 0;
        case ID_TRAY_RESET: ResetAll(); RefreshList(); return 0;
        case ID_TRAY_EXIT:  DestroyWindow(hwnd);       return 0;
        }
        return 0;
    case WM_CLOSE:
        // Closing the app unhides everything and removes all injections first.
        ResetAll();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        // Safety net: release any hooks/helpers still installed, remove tray icon.
        for (auto& kv : g_activeHooks) UnhookWindowsHookEx(kv.second);
        g_activeHooks.clear();
        TrayRemove();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nCmdShow) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);   // for shell theming / tray

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES };
    InitCommonControlsEx(&icc);

    WNDCLASSW wc = {0};
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInst;
    wc.lpszClassName = L"ScreenHiderMainWnd";
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.hIcon         = LoadAppIcon(0, 0);   // large icon for taskbar/alt-tab
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"ScreenHider",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 820, 560,
        nullptr, nullptr, hInst, nullptr);

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }

    CoUninitialize();
    return static_cast<int>(m.wParam);
}
