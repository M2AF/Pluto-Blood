#include "pluto_win_internal.h"
#include <stdio.h>
#include <process.h>

/* ── WinMain entry shim for /SUBSYSTEM:WINDOWS ───────────────────────── */
extern int main(int argc, char** argv);
extern int __argc;
extern char** __argv;

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nShowCmd) {
    (void)hInstance;
    (void)hPrevInstance;
    (void)lpCmdLine;
    (void)nShowCmd;
    return main(__argc, __argv);
}

/* ── UTF-8 / UTF-16 helpers ──────────────────────────────────────────── */

wchar_t* pluto_utf8_to_wide(const char* s) {
    if (!s) s = "";
    int len = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (len <= 0) {
        wchar_t* empty = (wchar_t*)calloc(1, sizeof(wchar_t));
        return empty;
    }
    wchar_t* out = (wchar_t*)malloc((size_t)len * sizeof(wchar_t));
    if (!out) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out, len);
    return out;
}

char* pluto_wide_to_utf8(const wchar_t* w) {
    if (!w) w = L"";
    int len = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (len <= 0) {
        char* empty = (char*)calloc(1, 1);
        return empty;
    }
    char* out = (char*)malloc((size_t)len);
    if (!out) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out, len, NULL, NULL);
    return out;
}

uint64_t pluto_copy_str_out(const char* src, uint8_t* out, uint64_t cap) {
    if (!src || !out || cap == 0) return 0;
    size_t n = strlen(src);
    if (n > (size_t)cap) n = (size_t)cap;
    memcpy(out, src, n);
    return (uint64_t)n;
}

uint64_t pluto_win_copy_to_raw(uint8_t* dst, uint64_t cap, const uint8_t* src, uint64_t len) {
    if (!dst || !src || cap == 0 || len == 0) return 0;
    uint64_t n = (len < cap) ? len : cap;
    memcpy(dst, src, (size_t)n);
    return n;
}

void pluto_win_copy_from_raw(const uint8_t* src, uint8_t* dst, uint64_t len) {
    if (!src || !dst || len == 0) return;
    memcpy(dst, src, (size_t)len);
}

/* ── Paths, process, clock ───────────────────────────────────────────── */

uint64_t pluto_sys_local_appdata(uint8_t* out, uint64_t cap) {
    wchar_t* wpath = NULL;
    if (FAILED(SHGetKnownFolderPath(&FOLDERID_LocalAppData, 0, NULL, &wpath)) || !wpath) {
        return 0;
    }
    char* u8 = pluto_wide_to_utf8(wpath);
    CoTaskMemFree(wpath);
    uint64_t n = pluto_copy_str_out(u8, out, cap);
    free(u8);
    return n;
}

uint64_t pluto_sys_downloads_dir(uint8_t* out, uint64_t cap) {
    wchar_t* wpath = NULL;
    if (FAILED(SHGetKnownFolderPath(&FOLDERID_Downloads, 0, NULL, &wpath)) || !wpath) {
        return 0;
    }
    char* u8 = pluto_wide_to_utf8(wpath);
    CoTaskMemFree(wpath);
    uint64_t n = pluto_copy_str_out(u8, out, cap);
    free(u8);
    return n;
}

uint64_t pluto_sys_current_exe(uint8_t* out, uint64_t cap) {
    wchar_t buf[MAX_PATH * 4];
    DWORD len = GetModuleFileNameW(NULL, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    if (len == 0 || len >= sizeof(buf) / sizeof(buf[0])) return 0;
    buf[len] = 0;
    char* u8 = pluto_wide_to_utf8(buf);
    uint64_t n = pluto_copy_str_out(u8, out, cap);
    free(u8);
    return n;
}

uint64_t pluto_sys_now_ms(void) {
    return (uint64_t)GetTickCount64();
}

uint64_t pluto_sys_load_rcdata(const char* name, uint8_t* out, uint64_t cap) {
    if (!name || !out || cap == 0) return 0;
    wchar_t* wname = pluto_utf8_to_wide(name);
    if (!wname) return 0;
    HMODULE mod = GetModuleHandleW(NULL);
    HRSRC res = FindResourceW(mod, wname, RT_RCDATA);
    free(wname);
    if (!res) return 0;
    DWORD sz = SizeofResource(mod, res);
    if (sz == 0 || (uint64_t)sz > cap) return 0;
    HGLOBAL h = LoadResource(mod, res);
    if (!h) return 0;
    const void* ptr = LockResource(h);
    if (!ptr) return 0;
    memcpy(out, ptr, sz);
    return (uint64_t)sz;
}

bool pluto_sys_spawn_exe(const char* exe_path) {
    wchar_t* wexe = pluto_utf8_to_wide(exe_path);
    if (!wexe) return false;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    ZeroMemory(&pi, sizeof(pi));
    si.cb = sizeof(si);
    BOOL ok = CreateProcessW(wexe, NULL, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    free(wexe);
    if (ok) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    }
    return false;
}

/* ── Single instance mutex & WM_COPYDATA handoff ─────────────────────── */

static HANDLE g_instance_mutex = NULL;

bool pluto_sys_claim_or_handoff(const char* class_name, const char* url) {
    wchar_t* wname = pluto_utf8_to_wide(class_name);
    wchar_t* wurl = pluto_utf8_to_wide(url ? url : "");
    if (!wname || !wurl) {
        free(wname);
        free(wurl);
        return true;
    }
    COPYDATASTRUCT cds;
    cds.dwData = PLUTO_HANDOFF_MAGIC;
    cds.cbData = (DWORD)(wcslen(wurl) * sizeof(wchar_t));
    cds.lpData = (void*)wurl;

    ULONGLONG end = GetTickCount64() + 8000;
    while (GetTickCount64() < end) {
        HANDLE m = CreateMutexW(NULL, FALSE, wname);
        if (!m) {
            free(wname);
            free(wurl);
            return true;
        }
        if (GetLastError() != ERROR_ALREADY_EXISTS) {
            g_instance_mutex = m;
            free(wname);
            free(wurl);
            return true;
        }
        CloseHandle(m);
        HWND existing = FindWindowW(wname, NULL);
        if (existing) {
            DWORD pid = 0;
            GetWindowThreadProcessId(existing, &pid);
            if (pid) AllowSetForegroundWindow(pid);
            DWORD_PTR taken = 0;
            if (SendMessageTimeoutW(existing, WM_COPYDATA, 0, (LPARAM)&cds, SMTO_ABORTIFHUNG, 2000, &taken) && taken == 1) {
                free(wname);
                free(wurl);
                return false;
            }
        }
        Sleep(60);
    }
    free(wname);
    free(wurl);
    return true;
}

/* ── DPAPI password encryption ───────────────────────────────────────── */

uint64_t pluto_dpapi_protect(const uint8_t* plain, uint64_t plain_len, uint8_t* out, uint64_t out_cap) {
    DATA_BLOB in_blob;
    DATA_BLOB out_blob;
    in_blob.cbData = (DWORD)plain_len;
    in_blob.pbData = (BYTE*)plain;
    ZeroMemory(&out_blob, sizeof(out_blob));
    if (!CryptProtectData(&in_blob, L"Pluto passwords", NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &out_blob)) {
        return 0;
    }
    uint64_t res = 0;
    if (out_blob.cbData <= out_cap) {
        memcpy(out, out_blob.pbData, out_blob.cbData);
        res = out_blob.cbData;
    }
    SecureZeroMemory(out_blob.pbData, out_blob.cbData);
    LocalFree(out_blob.pbData);
    return res;
}

uint64_t pluto_dpapi_unprotect(const uint8_t* cipher, uint64_t cipher_len, uint8_t* out, uint64_t out_cap) {
    DATA_BLOB in_blob;
    DATA_BLOB out_blob;
    in_blob.cbData = (DWORD)cipher_len;
    in_blob.pbData = (BYTE*)cipher;
    ZeroMemory(&out_blob, sizeof(out_blob));
    if (!CryptUnprotectData(&in_blob, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &out_blob)) {
        return 0;
    }
    uint64_t res = 0;
    if (out_blob.cbData <= out_cap) {
        memcpy(out, out_blob.pbData, out_blob.cbData);
        res = out_blob.cbData;
    }
    SecureZeroMemory(out_blob.pbData, out_blob.cbData);
    LocalFree(out_blob.pbData);
    return res;
}

/* ── SHA-256 via BCrypt ──────────────────────────────────────────────── */

uint64_t pluto_sha256_hex(const uint8_t* data, uint64_t len, uint8_t* out, uint64_t cap) {
    if (cap < 64) return 0;
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    uint8_t digest[32];
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) != 0) return 0;
    if (BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0) != 0) {
        BCryptCloseAlgorithmProvider(alg, 0);
        return 0;
    }
    NTSTATUS st = BCryptHashData(hash, (PUCHAR)data, (ULONG)len, 0);
    if (st == 0) st = BCryptFinishHash(hash, digest, 32, 0);
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (st != 0) return 0;
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2] = (uint8_t)hex[(digest[i] >> 4) & 0xf];
        out[i * 2 + 1] = (uint8_t)hex[digest[i] & 0xf];
    }
    return 64;
}

/* ── Clipboard (plain & secret) ──────────────────────────────────────── */

static bool clip_put_bytes(UINT fmt, const void* data, size_t len) {
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, len);
    if (!mem) return false;
    void* dst = GlobalLock(mem);
    if (!dst) {
        GlobalFree(mem);
        return false;
    }
    memcpy(dst, data, len);
    GlobalUnlock(mem);
    if (!SetClipboardData(fmt, mem)) {
        GlobalFree(mem);
        return false;
    }
    return true;
}

uint32_t pluto_sys_copy_secret(const char* secret) {
    wchar_t* w = pluto_utf8_to_wide(secret);
    if (!w) return 0;
    if (!OpenClipboard(g_hwnd)) {
        free(w);
        return 0;
    }
    EmptyClipboard();
    uint32_t zero = 0;
    UINT f1 = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    UINT f2 = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
    UINT f3 = RegisterClipboardFormatW(L"CanUploadToCloudClipboard");
    if (f1) clip_put_bytes(f1, &zero, sizeof(zero));
    if (f2) clip_put_bytes(f2, &zero, sizeof(zero));
    if (f3) clip_put_bytes(f3, &zero, sizeof(zero));
    clip_put_bytes(CF_UNICODETEXT, w, (wcslen(w) + 1) * sizeof(wchar_t));
    CloseClipboard();
    SecureZeroMemory(w, wcslen(w) * sizeof(wchar_t));
    free(w);
    return (uint32_t)GetClipboardSequenceNumber();
}

void pluto_sys_clear_secret(uint32_t seq) {
    if (seq == 0) return;
    if ((uint32_t)GetClipboardSequenceNumber() == seq) {
        if (OpenClipboard(g_hwnd)) {
            EmptyClipboard();
            CloseClipboard();
        }
    }
}

/* ── Default browser registration ────────────────────────────────────── */

static bool reg_set_str(const wchar_t* subkey, const wchar_t* name, const wchar_t* val) {
    DWORD bytes = (DWORD)((wcslen(val) + 1) * sizeof(wchar_t));
    return RegSetKeyValueW(HKEY_CURRENT_USER, subkey, name, REG_SZ, val, bytes) == ERROR_SUCCESS;
}

bool pluto_sys_is_default(void) {
    IApplicationAssociationRegistration* apps = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_ApplicationAssociationRegistration, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IApplicationAssociationRegistration, (void**)&apps);
    if (FAILED(hr) || !apps) return false;
    bool ok = true;
    const wchar_t* schemes[2] = { L"http", L"https" };
    for (int i = 0; i < 2; i++) {
        LPWSTR prog = NULL;
        hr = IApplicationAssociationRegistration_QueryCurrentDefault(apps, schemes[i], AT_URLPROTOCOL, AL_EFFECTIVE, &prog);
        if (FAILED(hr) || !prog || wcscmp(prog, L"PlutoHTML") != 0) {
            ok = false;
        }
        if (prog) CoTaskMemFree(prog);
    }
    IApplicationAssociationRegistration_Release(apps);
    return ok;
}

bool pluto_sys_ask_default(void) {
    wchar_t exe[MAX_PATH * 2];
    DWORD len = GetModuleFileNameW(NULL, exe, (DWORD)(sizeof(exe) / sizeof(exe[0])));
    if (len == 0) return false;
    exe[len] = 0;

    wchar_t icon[MAX_PATH * 2 + 16];
    wchar_t open_arg[MAX_PATH * 2 + 32];
    wchar_t open_bare[MAX_PATH * 2 + 16];
    _snwprintf(icon, sizeof(icon)/sizeof(icon[0]), L"\"%ls\",0", exe);
    _snwprintf(open_arg, sizeof(open_arg)/sizeof(open_arg[0]), L"\"%ls\" \"%%1\"", exe);
    _snwprintf(open_bare, sizeof(open_bare)/sizeof(open_bare[0]), L"\"%ls\"", exe);

    const wchar_t* caps = L"Software\\Clients\\StartMenuInternet\\Pluto\\Capabilities";
    reg_set_str(L"Software\\Classes\\PlutoHTML", L"", L"Pluto HTML Document");
    reg_set_str(L"Software\\Classes\\PlutoHTML\\DefaultIcon", L"", icon);
    reg_set_str(L"Software\\Classes\\PlutoHTML\\Application", L"ApplicationName", L"Pluto");
    reg_set_str(L"Software\\Classes\\PlutoHTML\\Application", L"ApplicationIcon", icon);
    reg_set_str(L"Software\\Classes\\PlutoHTML\\shell\\open\\command", L"", open_arg);
    reg_set_str(L"Software\\Clients\\StartMenuInternet\\Pluto", L"", L"Pluto");
    reg_set_str(L"Software\\Clients\\StartMenuInternet\\Pluto\\DefaultIcon", L"", icon);
    reg_set_str(L"Software\\Clients\\StartMenuInternet\\Pluto\\shell\\open\\command", L"", open_bare);
    reg_set_str(caps, L"ApplicationName", L"Pluto");
    reg_set_str(caps, L"ApplicationIcon", icon);
    reg_set_str(caps, L"ApplicationDescription", L"A browser with no toolbar, with Magic Guard built in");
    reg_set_str(L"Software\\Clients\\StartMenuInternet\\Pluto\\Capabilities\\StartMenu", L"StartMenuInternet", L"Pluto");
    reg_set_str(L"Software\\Clients\\StartMenuInternet\\Pluto\\Capabilities\\URLAssociations", L"http", L"PlutoHTML");
    reg_set_str(L"Software\\Clients\\StartMenuInternet\\Pluto\\Capabilities\\URLAssociations", L"https", L"PlutoHTML");
    reg_set_str(L"Software\\Clients\\StartMenuInternet\\Pluto\\Capabilities\\FileAssociations", L".htm", L"PlutoHTML");
    reg_set_str(L"Software\\Clients\\StartMenuInternet\\Pluto\\Capabilities\\FileAssociations", L".html", L"PlutoHTML");
    reg_set_str(L"Software\\RegisteredApplications", L"Pluto", caps);

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
    HINSTANCE r = ShellExecuteW(g_hwnd, L"open", L"ms-settings:defaultapps?registeredAppUser=Pluto", NULL, NULL, SW_SHOWNORMAL);
    return (uintptr_t)r > 32;
}

/* ── File dialogs, ShellExecute, MessageBox ──────────────────────────── */

uint64_t pluto_sys_pick_csv_open(uint8_t* out, uint64_t cap) {
    IFileOpenDialog* dlg = NULL;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void**)&dlg)) || !dlg) {
        return 0;
    }
    COMDLG_FILTERSPEC spec[2] = {
        { L"Password export (*.csv)", L"*.csv" },
        { L"All files", L"*.*" }
    };
    IFileOpenDialog_SetTitle(dlg, L"Import passwords");
    IFileOpenDialog_SetFileTypes(dlg, 2, spec);
    DWORD opts = 0;
    if (SUCCEEDED(IFileOpenDialog_GetOptions(dlg, &opts))) {
        IFileOpenDialog_SetOptions(dlg, opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_DONTADDTORECENT);
    }
    uint64_t written = 0;
    if (SUCCEEDED(IFileOpenDialog_Show(dlg, g_hwnd))) {
        IShellItem* item = NULL;
        if (SUCCEEDED(IFileOpenDialog_GetResult(dlg, &item)) && item) {
            PWSTR wpath = NULL;
            if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &wpath)) && wpath) {
                char* u8 = pluto_wide_to_utf8(wpath);
                written = pluto_copy_str_out(u8, out, cap);
                free(u8);
                CoTaskMemFree(wpath);
            }
            IShellItem_Release(item);
        }
    }
    IFileOpenDialog_Release(dlg);
    return written;
}

uint64_t pluto_sys_pick_csv_save(uint8_t* out, uint64_t cap) {
    IFileSaveDialog* dlg = NULL;
    if (FAILED(CoCreateInstance(&CLSID_FileSaveDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileSaveDialog, (void**)&dlg)) || !dlg) {
        return 0;
    }
    COMDLG_FILTERSPEC spec[1] = {
        { L"Password export (*.csv)", L"*.csv" }
    };
    IFileSaveDialog_SetTitle(dlg, L"Export passwords");
    IFileSaveDialog_SetFileTypes(dlg, 1, spec);
    IFileSaveDialog_SetDefaultExtension(dlg, L"csv");
    IFileSaveDialog_SetFileName(dlg, L"pluto-passwords.csv");
    DWORD opts = 0;
    if (SUCCEEDED(IFileSaveDialog_GetOptions(dlg, &opts))) {
        IFileSaveDialog_SetOptions(dlg, opts | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_DONTADDTORECENT);
    }
    uint64_t written = 0;
    if (SUCCEEDED(IFileSaveDialog_Show(dlg, g_hwnd))) {
        IShellItem* item = NULL;
        if (SUCCEEDED(IFileSaveDialog_GetResult(dlg, &item)) && item) {
            PWSTR wpath = NULL;
            if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &wpath)) && wpath) {
                char* u8 = pluto_wide_to_utf8(wpath);
                written = pluto_copy_str_out(u8, out, cap);
                free(u8);
                CoTaskMemFree(wpath);
            }
            IShellItem_Release(item);
        }
    }
    IFileSaveDialog_Release(dlg);
    return written;
}

void pluto_sys_open_path(const char* path) {
    wchar_t* w = pluto_utf8_to_wide(path);
    if (!w) return;
    ShellExecuteW(g_hwnd, L"open", w, NULL, NULL, SW_SHOWNORMAL);
    free(w);
}

void pluto_sys_show_in_folder(const char* path) {
    wchar_t* w = pluto_utf8_to_wide(path);
    if (!w) return;
    size_t n = wcslen(w) + 16;
    wchar_t* arg = (wchar_t*)malloc(n * sizeof(wchar_t));
    if (arg) {
        _snwprintf(arg, n, L"/select,\"%ls\"", w);
        ShellExecuteW(g_hwnd, L"open", L"explorer.exe", arg, NULL, SW_SHOWNORMAL);
        free(arg);
    }
    free(w);
}

void pluto_sys_alert(const char* title, const char* text) {
    wchar_t* wt = pluto_utf8_to_wide(title);
    wchar_t* wm = pluto_utf8_to_wide(text);
    MessageBoxW(g_hwnd, wm ? wm : L"", wt ? wt : L"Pluto", MB_OK | MB_ICONWARNING);
    free(wt);
    free(wm);
}

bool pluto_sys_ask_yes_no(const char* title, const char* text) {
    wchar_t* wt = pluto_utf8_to_wide(title);
    wchar_t* wm = pluto_utf8_to_wide(text);
    int r = MessageBoxW(g_hwnd, wm ? wm : L"", wt ? wt : L"Pluto", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
    free(wt);
    free(wm);
    return r == IDYES;
}

/* ── Windows Hello (UserConsentVerifier) ─────────────────────────────── */

typedef struct HelloCompleted {
    __FIAsyncOperationCompletedHandler_1_Windows__CSecurity__CCredentials__CUI__CUserConsentVerificationResultVtbl* lpVtbl;
    LONG refs;
    HWND hwnd;
} HelloCompleted;

static HRESULT STDMETHODCALLTYPE hello_qi(
    __FIAsyncOperationCompletedHandler_1_Windows__CSecurity__CCredentials__CUI__CUserConsentVerificationResult* self,
    REFIID riid, void** ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IAgileObject) ||
        IsEqualIID(riid, &IID___FIAsyncOperationCompletedHandler_1_Windows__CSecurity__CCredentials__CUI__CUserConsentVerificationResult)) {
        *ppv = self;
        self->lpVtbl->AddRef(self);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE hello_addref(
    __FIAsyncOperationCompletedHandler_1_Windows__CSecurity__CCredentials__CUI__CUserConsentVerificationResult* self)
{
    return (ULONG)InterlockedIncrement(&((HelloCompleted*)self)->refs);
}

static ULONG STDMETHODCALLTYPE hello_release(
    __FIAsyncOperationCompletedHandler_1_Windows__CSecurity__CCredentials__CUI__CUserConsentVerificationResult* self)
{
    ULONG r = (ULONG)InterlockedDecrement(&((HelloCompleted*)self)->refs);
    if (r == 0) free(self);
    return r;
}

static HRESULT STDMETHODCALLTYPE hello_invoke(
    __FIAsyncOperationCompletedHandler_1_Windows__CSecurity__CCredentials__CUI__CUserConsentVerificationResult* self,
    __FIAsyncOperation_1_Windows__CSecurity__CCredentials__CUI__CUserConsentVerificationResult* op,
    AsyncStatus status)
{
    HelloCompleted* hc = (HelloCompleted*)self;
    int ok = 0;
    if (status == Completed && op) {
        enum __x_ABI_CWindows_CSecurity_CCredentials_CUI_CUserConsentVerificationResult res = 0;
        if (SUCCEEDED(op->lpVtbl->GetResults(op, &res))) {
            if (res == UserConsentVerificationResult_Verified ||
                res == UserConsentVerificationResult_DeviceNotPresent ||
                res == UserConsentVerificationResult_NotConfiguredForUser ||
                res == UserConsentVerificationResult_DisabledByPolicy) {
                ok = 1;
            }
        }
    }
    if (hc->hwnd) {
        PostMessageW(hc->hwnd, PLUTO_WM_HELLO_DONE, (WPARAM)ok, 0);
    }
    return S_OK;
}

static __FIAsyncOperationCompletedHandler_1_Windows__CSecurity__CCredentials__CUI__CUserConsentVerificationResultVtbl g_hello_vtbl = {
    hello_qi, hello_addref, hello_release, hello_invoke
};

void pluto_hello_verify(void) {
    HSTRING cls = NULL;
    HSTRING msg = NULL;
    const wchar_t* cls_name = L"Windows.Security.Credentials.UI.UserConsentVerifier";
    const wchar_t* prompt = L"Pluto needs to know it's you before using a password.";
    if (FAILED(WindowsCreateString(cls_name, (UINT32)wcslen(cls_name), &cls))) {
        PostMessageW(g_hwnd, PLUTO_WM_HELLO_DONE, 1, 0);
        return;
    }
    IUserConsentVerifierInterop* interop = NULL;
    HRESULT hr = RoGetActivationFactory(cls, &IID_IUserConsentVerifierInterop, (void**)&interop);
    WindowsDeleteString(cls);
    if (FAILED(hr) || !interop) {
        PostMessageW(g_hwnd, PLUTO_WM_HELLO_DONE, 1, 0);
        return;
    }
    if (FAILED(WindowsCreateString(prompt, (UINT32)wcslen(prompt), &msg))) {
        IUserConsentVerifierInterop_Release(interop);
        PostMessageW(g_hwnd, PLUTO_WM_HELLO_DONE, 1, 0);
        return;
    }
    __FIAsyncOperation_1_Windows__CSecurity__CCredentials__CUI__CUserConsentVerificationResult* op = NULL;
    hr = IUserConsentVerifierInterop_RequestVerificationForWindowAsync(
        interop, g_hwnd, msg,
        &IID___FIAsyncOperation_1_Windows__CSecurity__CCredentials__CUI__CUserConsentVerificationResult,
        (void**)&op);
    WindowsDeleteString(msg);
    IUserConsentVerifierInterop_Release(interop);
    if (FAILED(hr) || !op) {
        PostMessageW(g_hwnd, PLUTO_WM_HELLO_DONE, 1, 0);
        return;
    }
    HelloCompleted* hc = (HelloCompleted*)calloc(1, sizeof(HelloCompleted));
    hc->lpVtbl = &g_hello_vtbl;
    hc->refs = 1;
    hc->hwnd = g_hwnd;
    hr = op->lpVtbl->put_Completed(
        op,
        (__FIAsyncOperationCompletedHandler_1_Windows__CSecurity__CCredentials__CUI__CUserConsentVerificationResult*)hc);
    hc->lpVtbl->Release(
        (__FIAsyncOperationCompletedHandler_1_Windows__CSecurity__CCredentials__CUI__CUserConsentVerificationResult*)hc);
    op->lpVtbl->Release(op);
    if (FAILED(hr)) {
        PostMessageW(g_hwnd, PLUTO_WM_HELLO_DONE, 1, 0);
    }
}

void pluto_util_handle_hello_msg(WPARAM wp, LPARAM lp) {
    (void)lp;
    if (g_cb.hello) g_cb.hello(g_cb.ctx, (int32_t)wp);
}

/* ── Async WinHTTP GET ───────────────────────────────────────────────── */

typedef struct HttpReq {
    uint64_t req_id;
    char* url;
    uint64_t max_bytes;
    HWND hwnd;
} HttpReq;

typedef struct HttpDonePayload {
    uint64_t req_id;
    int32_t status;
    uint8_t* data;
    uint64_t len;
    char* err;
} HttpDonePayload;

typedef struct HttpProgPayload {
    uint64_t req_id;
    uint64_t got;
} HttpProgPayload;

static unsigned __stdcall http_worker(void* arg) {
    HttpReq* req = (HttpReq*)arg;
    HttpDonePayload* done = (HttpDonePayload*)calloc(1, sizeof(HttpDonePayload));
    done->req_id = req->req_id;

    wchar_t* wurl = pluto_utf8_to_wide(req->url);
    URL_COMPONENTS uc;
    ZeroMemory(&uc, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256];
    wchar_t path[2048];
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;

    if (!wurl || !WinHttpCrackUrl(wurl, 0, 0, &uc)) {
        done->err = _strdup("Invalid URL");
        goto finish;
    }

    HINTERNET hSession = WinHttpOpen(L"Pluto", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        done->err = _strdup("WinHttpOpen failed");
        goto finish;
    }
    WinHttpSetTimeouts(hSession, 15000, 15000, 30000, 30000);
    HINTERNET hConnect = WinHttpConnect(hSession, host, uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        done->err = _strdup("Could not connect");
        goto finish;
    }
    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        done->err = _strdup("WinHttpOpenRequest failed");
        goto finish;
    }
    if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hRequest, NULL)) {
        char buf[64];
        snprintf(buf, sizeof(buf), "Network error (0x%08lx)", GetLastError());
        done->err = _strdup(buf);
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        goto finish;
    }
    DWORD status = 0;
    DWORD st_len = sizeof(status);
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &st_len, WINHTTP_NO_HEADER_INDEX);
    done->status = (int32_t)status;
    if (status != 200) {
        char buf[64];
        snprintf(buf, sizeof(buf), "HTTP %lu", status);
        done->err = _strdup(buf);
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        goto finish;
    }

    uint64_t cap = 65536;
    uint8_t* body = (uint8_t*)malloc((size_t)cap);
    uint64_t total = 0;
    uint64_t last_reported = 0;
    uint8_t chunk[65536];
    for (;;) {
        DWORD got = 0;
        if (!WinHttpReadData(hRequest, chunk, sizeof(chunk), &got)) {
            free(body);
            done->err = _strdup("Read failed");
            break;
        }
        if (got == 0) {
            done->data = body;
            done->len = total;
            break;
        }
        if (total + got > req->max_bytes) {
            free(body);
            done->err = _strdup("Too large");
            break;
        }
        if (total + got > cap) {
            while (total + got > cap) cap *= 2;
            uint8_t* next = (uint8_t*)realloc(body, (size_t)cap);
            if (!next) {
                free(body);
                done->err = _strdup("Out of memory");
                break;
            }
            body = next;
        }
        memcpy(body + total, chunk, got);
        total += got;
        if (total - last_reported >= 65536 && req->hwnd) {
            last_reported = total;
            HttpProgPayload* pp = (HttpProgPayload*)malloc(sizeof(HttpProgPayload));
            if (pp) {
                pp->req_id = req->req_id;
                pp->got = total;
                PostMessageW(req->hwnd, PLUTO_WM_HTTP_PROG, 0, (LPARAM)pp);
            }
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

finish:
    free(wurl);
    free(req->url);
    HWND hwnd = req->hwnd;
    free(req);
    if (hwnd) {
        PostMessageW(hwnd, PLUTO_WM_HTTP_DONE, 0, (LPARAM)done);
    } else {
        free(done->data);
        free(done->err);
        free(done);
    }
    return 0;
}

void pluto_http_get_async(uint64_t req_id, const char* url, uint64_t max_bytes) {
    HttpReq* req = (HttpReq*)calloc(1, sizeof(HttpReq));
    req->req_id = req_id;
    req->url = _strdup(url ? url : "");
    req->max_bytes = max_bytes;
    req->hwnd = g_hwnd;
    uintptr_t th = _beginthreadex(NULL, 0, http_worker, req, 0, NULL);
    if (th) {
        CloseHandle((HANDLE)th);
    } else {
        free(req->url);
        free(req);
        if (g_cb.http_done) g_cb.http_done(g_cb.ctx, req_id, 0, NULL, 0, "Could not start download thread");
    }
}

void pluto_util_handle_http_msg(UINT msg, WPARAM wp, LPARAM lp) {
    (void)wp;
    if (msg == PLUTO_WM_HTTP_PROG) {
        HttpProgPayload* pp = (HttpProgPayload*)lp;
        if (pp) {
            if (g_cb.http_prog) g_cb.http_prog(g_cb.ctx, pp->req_id, pp->got);
            free(pp);
        }
    } else if (msg == PLUTO_WM_HTTP_DONE) {
        HttpDonePayload* dp = (HttpDonePayload*)lp;
        if (dp) {
            if (g_cb.http_done) {
                g_cb.http_done(g_cb.ctx, dp->req_id, dp->status, dp->data, dp->len, dp->err ? dp->err : "");
            }
            free(dp->data);
            free(dp->err);
            free(dp);
        }
    }
}
