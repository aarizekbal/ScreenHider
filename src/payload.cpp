// ScreenHider injection payload. Compiled twice: ScreenHiderHook64.dll (x64)
// and ScreenHiderHook32.dll (x86), matching the target process bitness.
//
// Loaded into a target window's thread via SetWindowsHookEx(WH_GETMESSAGE).
// The host app PostMessage()s a private registered message carrying the desired
// display-affinity value; this hook — running INSIDE the target — applies both:
//   * SetWindowDisplayAffinity (hide/show from screen capture), and
//   * ITaskbarList Delete/AddTab (hide/show the taskbar button)
// in-process, which is the reliable path for modern apps (Chrome, Windows
// Terminal) where a cross-process AddTab fails to restore the button.
//
// Self-healing: the DLL remembers which windows it hid. If the host app goes
// away without sending "show" first (crash / force-kill), the hook is removed
// and the DLL is unloaded from the still-alive target, triggering
// DLL_PROCESS_DETACH — where we un-hide those windows so nothing is stranded.

#include <windows.h>
#include <shobjidl_core.h>
#include <vector>

#ifndef WDA_NONE
#define WDA_NONE 0x00000000
#endif
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

// Same string in every process => same message id.
static UINT AffinityMsg() {
    static UINT m = 0;
    if (!m) m = RegisterWindowMessageW(L"ScreenHider_SetAffinity_v1");
    return m;
}

static CRITICAL_SECTION g_cs;
static bool              g_ready = false;
static std::vector<HWND> g_hidden;   // windows currently set to EXCLUDEFROMCAPTURE

static void TrackAdd(HWND h) {
    EnterCriticalSection(&g_cs);
    for (HWND x : g_hidden) if (x == h) { LeaveCriticalSection(&g_cs); return; }
    g_hidden.push_back(h);
    LeaveCriticalSection(&g_cs);
}
static void TrackRemove(HWND h) {
    EnterCriticalSection(&g_cs);
    for (size_t i = 0; i < g_hidden.size(); ++i)
        if (g_hidden[i] == h) { g_hidden.erase(g_hidden.begin() + i); break; }
    LeaveCriticalSection(&g_cs);
}

// Toggle the window's taskbar button using in-process COM (safe on the UI thread).
static void SetTaskbarButton(HWND h, bool visible) {
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ITaskbarList* tb = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_ITaskbarList, reinterpret_cast<void**>(&tb))) && tb) {
        tb->HrInit();
        if (visible) tb->AddTab(h); else tb->DeleteTab(h);
        tb->Release();
    }
    if (co == S_OK) CoUninitialize();   // only balance a fresh initialization
}

static void ApplyAffinity(HWND h, DWORD aff) {
    bool hide = (aff == WDA_EXCLUDEFROMCAPTURE);
    SetWindowDisplayAffinity(h, aff);
    SetTaskbarButton(h, !hide);
    if (hide) TrackAdd(h); else TrackRemove(h);
}

// Exported via payload.def as an undecorated name ("GetMsgProc") so it resolves
// identically on x64 and x86 (x86 __stdcall would otherwise decorate it).
extern "C"
LRESULT CALLBACK GetMsgProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION && lParam) {
        MSG* m = reinterpret_cast<MSG*>(lParam);
        if (m->message == AffinityMsg() && m->hwnd)
            ApplyAffinity(m->hwnd, static_cast<DWORD>(m->wParam));
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        InitializeCriticalSection(&g_cs);
        g_ready = true;
    } else if (reason == DLL_PROCESS_DETACH) {
        // reserved == NULL => dynamic unload (host removed the hook); target is
        //                     alive, so restore capture for anything still hidden.
        // reserved != NULL => the target process itself is exiting; do nothing.
        // Only SetWindowDisplayAffinity (user32) is called here — no COM in
        // DllMain (loader lock). Taskbar restore travels the normal "show"
        // message path before unload, so it is not attempted here.
        if (reserved == nullptr && g_ready) {
            EnterCriticalSection(&g_cs);
            for (HWND h : g_hidden) SetWindowDisplayAffinity(h, WDA_NONE);
            g_hidden.clear();
            LeaveCriticalSection(&g_cs);
        }
    }
    return TRUE;
}
