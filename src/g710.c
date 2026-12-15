/*
 * g710.exe - makes the Logitech G710+ G and M keys usable without Logitech's software.
 *
 * Three sets of G-key assignments, chosen with M1, M2, M3; the chosen M key lights up.
 *   - A plain key (F13, A, 7...) goes into the keyboard's own G-key table (vendor feature report
 *     0x09), so the keyboard itself sends it. The table resets to 1-6 when the keyboard is plugged
 *     in, so this program writes it again on start, after a replug, after the PC wakes up, and
 *     checks it every 30 s.
 *   - A key with Ctrl/Shift/Alt/Win can't go in that table: its slot is left empty and this
 *     program sends the combination itself when it reads the G key (input report 0x03).
 * MR sends one fixed key, Ctrl+F19 by default.
 *
 * What the Linux build shares with this one (key names, defaults, what a key report means): g710_core.c.
 * Protocol notes: PROTOCOL.md. How to build and use: README.md.
 */
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <wchar.h>
#include <stdio.h>

#include "g710_core.h"

#pragma comment(lib, "user32")
#pragma comment(lib, "gdi32")
#pragma comment(lib, "shell32")
#pragma comment(lib, "setupapi")
#pragma comment(lib, "hid")
#pragma comment(lib, "advapi32")

#define APP_NAME L"G710+ keys" /* what people read */
#define RUN_VALUE L"G710 keys" /* the logon entry's name: kept so existing installs keep working */
#define RUN_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define WM_APP_TRAY (WM_APP + 1)
#define WM_APP_STATUS (WM_APP + 2) /* wParam: 1 keyboard found, 0 not found; lParam: active set 0-2 */
#define CMD_LOGON 1
#define CMD_OPEN_INI 2
#define CMD_QUIT 3
#define CMD_UNINSTALL 4
#define WINDOW_CLASS L"G710KeysWindow"
#define CHECK_MS 30000
#define RETRY_MS 2000

static G710Key g_sets[G710_SETS][G710_GKEYS], g_mr;
static volatile LONG g_set; /* 0-2: M1-M3 */
static wchar_t g_exe[MAX_PATH], g_ini[MAX_PATH];
static HWND g_wnd;
static HANDLE g_quit, g_recheck;
static UINT g_taskbar_created;
static NOTIFYICONDATAW g_nid;
static BOOL g_found, g_uninstall;
static wchar_t g_install_dir[MAX_PATH], g_install_exe[MAX_PATH];

/* Reads one key from the settings file; the default when it's missing or not a key. The file's values are
 * ASCII, so a narrowing copy is enough for g710_parse_key. */
static void ReadKey(const char *section, const char *name, const char *def, G710Key *k)
{
    wchar_t wsection[16], wname[16], wdef[32], wbuf[64];
    char buf[64];
    MultiByteToWideChar(CP_ACP, 0, section, -1, wsection, ARRAYSIZE(wsection));
    MultiByteToWideChar(CP_ACP, 0, name, -1, wname, ARRAYSIZE(wname));
    MultiByteToWideChar(CP_ACP, 0, def, -1, wdef, ARRAYSIZE(wdef));
    GetPrivateProfileStringW(wsection, wname, wdef, wbuf, ARRAYSIZE(wbuf), g_ini);
    if (!WideCharToMultiByte(CP_ACP, 0, wbuf, -1, buf, sizeof buf, NULL, NULL) || !g710_parse_key(buf, k))
        g710_parse_key(def, k);
}

static void LoadKeys(void)
{
    for (int s = 0; s < G710_SETS; s++)
        for (int i = 0; i < G710_GKEYS; i++)
            ReadKey(G710_SET_NAMES[s], G710_G_NAMES[i], G710_DEFAULTS[s][i], &g_sets[s][i]);
    ReadKey("MR", "key", G710_MR_DEFAULT, &g_mr);
}

/* The Windows virtual-key code for a key's HID usage (the ones g710_parse_key gives). */
static WORD UsageVk(BYTE usage)
{
    if (usage >= 0x04 && usage <= 0x1D) return (WORD)('A' + usage - 0x04);
    if (usage >= 0x1E && usage <= 0x26) return (WORD)('1' + usage - 0x1E);
    if (usage == 0x27) return '0';
    if (usage >= 0x3A && usage <= 0x45) return (WORD)(VK_F1 + usage - 0x3A);
    if (usage >= 0x68 && usage <= 0x73) return (WORD)(VK_F13 + usage - 0x68);
    return 0;
}

static void SaveSet(int set)
{
    wchar_t v[4];
    swprintf(v, 4, L"%d", set + 1);
    WritePrivateProfileStringW(L"state", L"set", v, g_ini);
}

/* Opens the G710+ vendor collection (interface 1, usage page 0xFF00). Returns INVALID_HANDLE_VALUE if absent. */
static HANDLE OpenVendor(USHORT *in_len, USHORT *feat_len)
{
    GUID guid;
    HidD_GetHidGuid(&guid);
    HDEVINFO devs = SetupDiGetClassDevsW(&guid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devs == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;
    HANDLE found = INVALID_HANDLE_VALUE;
    SP_DEVICE_INTERFACE_DATA ifd = {sizeof ifd};
    for (DWORD i = 0; found == INVALID_HANDLE_VALUE && SetupDiEnumDeviceInterfaces(devs, NULL, &guid, i, &ifd); i++) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(devs, &ifd, NULL, 0, &need, NULL);
        SP_DEVICE_INTERFACE_DETAIL_DATA_W *det = (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)HeapAlloc(GetProcessHeap(), 0, need);
        if (!det) continue;
        det->cbSize = sizeof *det;
        if (SetupDiGetDeviceInterfaceDetailW(devs, &ifd, det, need, NULL, NULL)) {
            wchar_t low[512];
            wcsncpy_s(low, 512, det->DevicePath, _TRUNCATE);
            _wcslwr_s(low, 512);
            if (wcsstr(low, L"vid_046d&pid_c24d") && wcsstr(low, L"mi_01")) {
                HANDLE h = CreateFileW(det->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
                if (h != INVALID_HANDLE_VALUE) {
                    PHIDP_PREPARSED_DATA pp;
                    HIDP_CAPS caps;
                    BOOL ok = FALSE;
                    if (HidD_GetPreparsedData(h, &pp)) {
                        if (HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS && caps.UsagePage == 0xFF00) {
                            *in_len = caps.InputReportByteLength;
                            *feat_len = caps.FeatureReportByteLength;
                            ok = TRUE;
                        }
                        HidD_FreePreparsedData(pp);
                    }
                    if (ok) found = h; else CloseHandle(h);
                }
            }
        }
        HeapFree(GetProcessHeap(), 0, det);
    }
    SetupDiDestroyDeviceInfoList(devs);
    return found;
}

/* Brings the keyboard in line with the active set: its G-key table (report 0x09) and M lights (report 0x06,
 * 0x10 M1, 0x20 M2, 0x40 M3; 0x80 would be MR). Writes only what differs. */
static void ApplyDevice(HANDLE h, USHORT feat_len)
{
    BYTE buf[64];
    if (feat_len < 7 || feat_len > sizeof buf) return;
    int set = (int)g_set;

    ZeroMemory(buf, sizeof buf);
    buf[0] = G710_REPORT_TABLE;
    if (HidD_GetFeature(h, buf, feat_len)) {
        BOOL same = TRUE;
        for (int i = 0; i < G710_GKEYS; i++) {
            BYTE want = g710_table_usage(&g_sets[set][i]);
            if (buf[1 + i] != want) same = FALSE;
            buf[1 + i] = want;
        }
        if (!same) HidD_SetFeature(h, buf, feat_len);
    }

    BYTE leds = g710_lights(set);
    ZeroMemory(buf, sizeof buf);
    buf[0] = G710_REPORT_LIGHTS;
    if (!HidD_GetFeature(h, buf, feat_len) || buf[1] != leds) {
        ZeroMemory(buf, sizeof buf);
        buf[0] = G710_REPORT_LIGHTS;
        buf[1] = leds;
        HidD_SetFeature(h, buf, feat_len);
    }
}

/* Presses (up = 0) or releases a key with its modifiers in one SendInput call (a G710SendFn). */
static void SendCombo(void *unused, const G710Key *k, int up)
{
    static const struct { BYTE mod; WORD vk; } MODS[4] = {
        {G710_MOD_CTRL, VK_CONTROL}, {G710_MOD_SHIFT, VK_SHIFT}, {G710_MOD_ALT, VK_MENU}, {G710_MOD_WIN, VK_LWIN}};
    (void)unused;
    WORD key_vk = UsageVk(k->usage);
    if (!key_vk) return;
    INPUT in[5];
    int n = 0;
    WORD order[5];
    for (int i = 0; i < 4; i++)
        if (k->mods & MODS[i].mod) order[n++] = MODS[i].vk;
    order[n++] = key_vk;
    for (int i = 0; i < n; i++) {
        WORD vk = up ? order[n - 1 - i] : order[i];
        ZeroMemory(&in[i], sizeof in[i]);
        in[i].type = INPUT_KEYBOARD;
        in[i].ki.wVk = vk;
        in[i].ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
        in[i].ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (vk == VK_LWIN ? KEYEVENTF_EXTENDEDKEY : 0);
    }
    SendInput((UINT)n, in, sizeof in[0]);
}

static DWORD WINAPI ReaderThread(LPVOID unused)
{
    (void)unused;
    while (WaitForSingleObject(g_quit, 0) != WAIT_OBJECT_0) {
        USHORT in_len = 0, feat_len = 0;
        HANDLE h = OpenVendor(&in_len, &feat_len);
        if (h == INVALID_HANDLE_VALUE) {
            PostMessageW(g_wnd, WM_APP_STATUS, 0, g_set);
            WaitForSingleObject(g_quit, RETRY_MS);
            continue;
        }
        LoadKeys();
        ApplyDevice(h, feat_len);
        PostMessageW(g_wnd, WM_APP_STATUS, 1, g_set);

        OVERLAPPED ov = {0};
        ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        BYTE buf[64];
        G710Input input = {0};
        BOOL quit = FALSE;
        while (!quit && in_len >= 3 && in_len <= sizeof buf) {
            DWORD n = 0;
            ResetEvent(ov.hEvent);
            if (!ReadFile(h, buf, in_len, NULL, &ov) && GetLastError() != ERROR_IO_PENDING) break;
            HANDLE waits[3] = {ov.hEvent, g_quit, g_recheck};
            DWORD r = WaitForMultipleObjects(3, waits, FALSE, CHECK_MS);
            if (r != WAIT_OBJECT_0) CancelIoEx(h, &ov);
            BOOL got = GetOverlappedResult(h, &ov, &n, TRUE);
            if (!got && GetLastError() != ERROR_OPERATION_ABORTED) break; /* keyboard unplugged */
            if (got && n >= 3 && buf[0] == G710_REPORT_KEYS) {
                int set = (int)g_set, m_changed;
                int chosen = g710_handle_keys(&input, g_sets[set], &g_mr, set, buf + 1, n - 1, &m_changed, SendCombo, NULL);
                if (chosen >= 0) {
                    InterlockedExchange(&g_set, chosen);
                    SaveSet(chosen);
                    PostMessageW(g_wnd, WM_APP_STATUS, 1, chosen);
                }
                if (m_changed) ApplyDevice(h, feat_len);
            }
            if (r == WAIT_OBJECT_0 + 1) quit = TRUE;
            else if (r != WAIT_OBJECT_0) { LoadKeys(); ApplyDevice(h, feat_len); } /* recheck or 30 s timeout */
        }
        g710_release_held(&input, SendCombo, NULL);
        CloseHandle(ov.hEvent);
        CloseHandle(h);
        if (quit) break;
    }
    return 0;
}

static BOOL LogonEnabled(void)
{
    wchar_t val[MAX_PATH + 4];
    DWORD size = sizeof val;
    return RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, RUN_VALUE, RRF_RT_REG_SZ, NULL, val, &size) == ERROR_SUCCESS;
}

static void SetLogon(BOOL on)
{
    if (on) {
        wchar_t val[MAX_PATH + 4];
        swprintf(val, MAX_PATH + 4, L"\"%s\"", g_exe);
        RegSetKeyValueW(HKEY_CURRENT_USER, RUN_KEY, RUN_VALUE, REG_SZ, val, (DWORD)((wcslen(val) + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, RUN_KEY, RUN_VALUE);
    }
}

/* The blue "G" (src/g710.ico, resource 1) at the tray's size. */
static HICON LoadTrayIcon(HINSTANCE inst)
{
    HICON icon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                   GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    return icon ? icon : LoadIconW(NULL, IDI_APPLICATION);
}

static void TrayUpdate(DWORD op)
{
    if (g_found)
        swprintf(g_nid.szTip, ARRAYSIZE(g_nid.szTip), L"%s: set M%d active", APP_NAME, (int)g_set + 1);
    else
        swprintf(g_nid.szTip, ARRAYSIZE(g_nid.szTip), L"%s: G710+ not found", APP_NAME);
    Shell_NotifyIconW(op, &g_nid);
}

static void ShowMenu(void)
{
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | (LogonEnabled() ? MF_CHECKED : 0), CMD_LOGON, L"Start at logon");
    AppendMenuW(menu, MF_STRING, CMD_OPEN_INI, L"Open settings file");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, CMD_UNINSTALL, L"Uninstall...");
    AppendMenuW(menu, MF_STRING, CMD_QUIT, L"Quit");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g_wnd);
    UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_wnd, NULL);
    DestroyMenu(menu);
    if (cmd == CMD_LOGON) SetLogon(!LogonEnabled());
    else if (cmd == CMD_OPEN_INI) ShellExecuteW(NULL, L"open", L"notepad.exe", g_ini, NULL, SW_SHOWNORMAL);
    else if (cmd == CMD_QUIT) DestroyWindow(g_wnd);
    else if (cmd == CMD_UNINSTALL &&
             MessageBoxW(g_wnd,
                         L"Remove G710+ keys from this PC?",
                         APP_NAME, MB_YESNO | MB_ICONQUESTION) == IDYES) {
        g_uninstall = TRUE;
        DestroyWindow(g_wnd);
    }
}

static LRESULT CALLBACK WndProc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_APP_TRAY:
        if (lp == WM_RBUTTONUP || lp == WM_LBUTTONUP) ShowMenu();
        return 0;
    case WM_APP_STATUS:
        g_found = (BOOL)wp;
        TrayUpdate(NIM_MODIFY);
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) SetEvent(g_recheck);
        return TRUE;
    case WM_DESTROY:
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
        return 0;
    }
    if (g_taskbar_created && msg == g_taskbar_created) { TrayUpdate(NIM_ADD); return 0; }
    return DefWindowProcW(w, msg, wp, lp);
}

/* Settings file: g710.ini next to the exe if one is there (portable use), otherwise %APPDATA%\G710 keys\g710.ini.
 * Returns TRUE for portable use. */
static BOOL FindIni(void)
{
    wcscpy_s(g_ini, MAX_PATH, g_exe);
    wchar_t *slash = wcsrchr(g_ini, L'\\');
    if (slash) wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - g_ini), L"g710.ini");
    if (GetFileAttributesW(g_ini) != INVALID_FILE_ATTRIBUTES) return TRUE;
    wchar_t dir[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, SHGFP_TYPE_CURRENT, dir)) &&
        wcscat_s(dir, MAX_PATH, L"\\G710 keys") == 0) {
        CreateDirectoryW(dir, NULL);
        swprintf(g_ini, MAX_PATH, L"%s\\g710.ini", dir);
    }
    return FALSE;
}

/* Where the program installs itself: %LOCALAPPDATA%\Programs\G710 keys\g710.exe, the usual per-user place. */
static void FindInstallPaths(void)
{
    wchar_t base[MAX_PATH];
    g_install_dir[0] = g_install_exe[0] = 0;
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, SHGFP_TYPE_CURRENT, base))) return;
    swprintf(g_install_dir, MAX_PATH, L"%s\\Programs\\G710 keys", base);
    swprintf(g_install_exe, MAX_PATH, L"%s\\g710.exe", g_install_dir);
}

/* Copies this exe to the install folder (closing a running copy first), sets start at logon, starts the copy. */
static BOOL InstallAndLaunch(void)
{
    HWND running = FindWindowW(WINDOW_CLASS, NULL);
    if (running) {
        DWORD pid = 0;
        GetWindowThreadProcessId(running, &pid);
        HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
        PostMessageW(running, WM_CLOSE, 0, 0);
        if (p) { WaitForSingleObject(p, 5000); CloseHandle(p); }
    }
    SHCreateDirectoryExW(NULL, g_install_dir, NULL);
    if (!CopyFileW(g_exe, g_install_exe, FALSE)) {
        wchar_t msg[MAX_PATH + 64];
        swprintf(msg, ARRAYSIZE(msg), L"Couldn't copy G710+ keys to\n%s", g_install_exe);
        MessageBoxW(NULL, msg, APP_NAME, MB_ICONERROR);
        return FALSE;
    }
    wcscpy_s(g_exe, MAX_PATH, g_install_exe);
    SetLogon(TRUE);
    ShellExecuteW(NULL, L"open", g_install_exe, NULL, NULL, SW_SHOWNORMAL);
    return TRUE;
}

/* After Uninstall: G1-G6 back to 1-6, lights off, logon entry, settings and installed copy removed. */
static void Uninstall(BOOL portable)
{
    SetLogon(FALSE);
    USHORT in_len, feat_len;
    HANDLE h = OpenVendor(&in_len, &feat_len);
    if (h != INVALID_HANDLE_VALUE) {
        BYTE buf[64] = {G710_REPORT_TABLE};
        if (feat_len >= 7 && feat_len <= sizeof buf && HidD_GetFeature(h, buf, feat_len)) {
            for (int i = 0; i < G710_GKEYS; i++) buf[1 + i] = (BYTE)(0x1E + i);
            HidD_SetFeature(h, buf, feat_len);
            ZeroMemory(buf, sizeof buf);
            buf[0] = G710_REPORT_LIGHTS;
            HidD_SetFeature(h, buf, feat_len);
        }
        CloseHandle(h);
    }
    if (!portable) {
        DeleteFileW(g_ini);
        wchar_t *slash = wcsrchr(g_ini, L'\\');
        if (slash) { *slash = 0; RemoveDirectoryW(g_ini); }
    }
    if (g_install_dir[0] && GetFileAttributesW(g_install_dir) != INVALID_FILE_ATTRIBUTES) {
        /* This exe may be the installed one, still running: a short-lived cmd removes the folder after it exits. */
        wchar_t cmdline[MAX_PATH + 96];
        swprintf(cmdline, ARRAYSIZE(cmdline), L"cmd.exe /c ping -n 3 127.0.0.1 >nul & rmdir /s /q \"%s\"", g_install_dir);
        STARTUPINFOW si = {sizeof si};
        PROCESS_INFORMATION pi;
        if (CreateProcessW(NULL, cmdline, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
}

static void Balloon(const wchar_t *title, const wchar_t *text, DWORD icon)
{
    g_nid.uFlags |= NIF_INFO;
    g_nid.dwInfoFlags = icon;
    wcscpy_s(g_nid.szInfoTitle, ARRAYSIZE(g_nid.szInfoTitle), title);
    wcscpy_s(g_nid.szInfo, ARRAYSIZE(g_nid.szInfo), text);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
    g_nid.uFlags &= ~NIF_INFO;
}

/* Logitech Gaming Software writes its own G-key table and would undo ours: say so in the tray.
 * G Hub isn't listed: it doesn't support the G710+ as far as known (not tested). */
static void WarnIfLogitechRuns(void)
{
    static const wchar_t *NAMES[] = {L"LCore.exe"};
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe = {sizeof pe};
    const wchar_t *found = NULL;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe))
        for (int i = 0; i < ARRAYSIZE(NAMES); i++)
            if (!_wcsicmp(pe.szExeFile, NAMES[i])) found = NAMES[i];
    CloseHandle(snap);
    if (!found) return;
    wchar_t text[256];
    swprintf(text, ARRAYSIZE(text),
             L"%s changes the G keys too, so the two will undo each other. Quit it, or stop it starting with Windows.", found);
    Balloon(L"Logitech software is running", text, NIIF_WARNING);
}

/* Returns TRUE when it created the file, i.e. on first run. */
static BOOL WriteDefaultIni(void)
{
    if (GetFileAttributesW(g_ini) != INVALID_FILE_ATTRIBUTES) return FALSE;
    static const char state[] = "; The active set, remembered by g710.exe.\n[state]\nset=1\n";
    HANDLE f = CreateFileW(g_ini, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    /* Notepad and the profile functions expect Windows line ends, so each "\n" is written as "\r\n". */
    char text[2048];
    DWORD len = 0, written;
    const char *parts[2] = {G710_DEFAULT_SETTINGS, state};
    for (int p = 0; p < 2; p++)
        for (const char *c = parts[p]; *c && len + 2 <= sizeof text; c++) {
            if (*c == '\n') text[len++] = '\r';
            text[len++] = *c;
        }
    WriteFile(f, text, len, &written, NULL);
    CloseHandle(f);
    return TRUE;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show)
{
    (void)prev; (void)cmd; (void)show;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    GetModuleFileNameW(NULL, g_exe, MAX_PATH);
    BOOL portable = FindIni();
    FindInstallPaths();

    /* Started from anywhere but the install folder (a download, say): offer to install. */
    if (!portable && g_install_exe[0] && _wcsicmp(g_exe, g_install_exe) != 0) {
        int answer = MessageBoxW(NULL,
                                 L"Install G710+ keys?\n\nYes: installs it and starts it with Windows. You can delete "
                                 L"this file afterwards.\n\nNo: runs it from here, this time only.",
                                 APP_NAME, MB_YESNOCANCEL | MB_ICONQUESTION);
        if (answer == IDCANCEL) return 0;
        if (answer == IDYES) return InstallAndLaunch() ? 0 : 1;
    }

    HANDLE single = CreateMutexW(NULL, FALSE, L"Local\\G710KeysListener");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(NULL, L"G710+ keys is already running (blue G in the tray).", APP_NAME, MB_ICONINFORMATION);
        return 0;
    }

    BOOL first_run = WriteDefaultIni();
    LoadKeys();
    int set = (int)GetPrivateProfileIntW(L"state", L"set", 1, g_ini) - 1;
    g_set = (set >= 0 && set <= 2) ? set : 0;

    WNDCLASSW wc = {0};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = WINDOW_CLASS;
    RegisterClassW(&wc);
    /* A hidden top-level window: message-only windows don't get WM_POWERBROADCAST or TaskbarCreated. */
    g_wnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, APP_NAME, WS_POPUP, 0, 0, 0, 0, NULL, NULL, inst, NULL);
    g_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    ChangeWindowMessageFilterEx(g_wnd, g_taskbar_created, MSGFLT_ALLOW, NULL);

    g_nid.cbSize = sizeof g_nid;
    g_nid.hWnd = g_wnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_APP_TRAY;
    g_nid.hIcon = LoadTrayIcon(inst);
    TrayUpdate(NIM_ADD);

    g_quit = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_recheck = CreateEventW(NULL, FALSE, FALSE, NULL);
    HANDLE thread = CreateThread(NULL, 64 * 1024, ReaderThread, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);

    if (first_run)
        Balloon(APP_NAME L" is running", L"G1-G6 now send F13-F18; M1-M3 switch sets. Click the blue G to change keys or quit.",
                NIIF_INFO);
    WarnIfLogitechRuns();

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    SetEvent(g_quit);
    WaitForSingleObject(thread, 5000);
    if (g_uninstall) Uninstall(portable);
    CloseHandle(single);
    return 0;
}
