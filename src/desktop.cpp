// SPDX-FileCopyrightText: 2026 dhlife09
// SPDX-License-Identifier: GPL-3.0-only

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "app.h"
#include <shellapi.h>
#include <shlobj.h>
#include <winhttp.h>
#include <winver.h>
#include <cwchar>
#include <memory>

namespace app {
namespace {
constexpr wchar_t runKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t preferences[] = L"Software\\KakaoTalkAdBlocker";
#define REPO_PATH L"/dhlife09/KakaoTalkAdBlocker"
constexpr wchar_t repo[] = L"https://github.com" REPO_PATH;
constexpr wchar_t latest[] = L"https://github.com" REPO_PATH L"/releases/latest";
constexpr wchar_t tagPath[] = REPO_PATH L"/releases/tag/";

// Use only the stable release redirect. Never navigate to a URL from the response.
ULONGLONG releaseVersion(const wchar_t* location) {
    constexpr wchar_t origin[] = L"https://github.com";
    if (!_wcsnicmp(location, origin, ARRAYSIZE(origin) - 1)) location += ARRAYSIZE(origin) - 1;
    if (_wcsnicmp(location, tagPath, ARRAYSIZE(tagPath) - 1)) return 0;
    const wchar_t* p = location + ARRAYSIZE(tagPath) - 1;
    if (*p == L'v' || *p == L'V') ++p;
    ULONGLONG version = 0;
    for (int i = 0; i < 3; ++i) {
        if (i && *p++ != L'.') return 0;
        if (*p < L'0' || *p > L'9') return 0;
        unsigned value = 0;
        do {
            value = value * 10 + (*p++ - L'0');
            if (value > 65535) return 0;
        } while (*p >= L'0' && *p <= L'9');
        version = (version << 16) | value;
    }
    return *p ? 0 : version;
}

struct HttpHandle {
    HINTERNET handle;
    ~HttpHandle() { if (handle) WinHttpCloseHandle(handle); }
};

DWORD WINAPI queryLatest(void* context) {
    HttpHandle session{WinHttpOpen(name, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.handle || !WinHttpSetTimeouts(session.handle, 3000, 3000, 3000, 4000)) return 0;
    HttpHandle server{WinHttpConnect(session.handle, L"github.com", INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!server.handle) return 0;
    HttpHandle request{WinHttpOpenRequest(server.handle, L"HEAD", REPO_PATH L"/releases/latest",
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
    DWORD disable = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    if (!request.handle || !WinHttpSetOption(request.handle, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable)) ||
        !WinHttpSendRequest(request.handle, nullptr, 0, nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.handle, nullptr)) return 0;
    DWORD status{}, bytes = sizeof(status);
    if (!WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        nullptr, &status, &bytes, nullptr) || status < 300 || status >= 400) return 0;
    wchar_t location[256]{};
    bytes = sizeof(location);
    if (!WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_LOCATION, nullptr, location, &bytes, nullptr)) return 0;
    const auto version = releaseVersion(location);
    if (version > versionNumber)
        PostMessageW(static_cast<HWND>(context), updateMessage, static_cast<WPARAM>(version), 0);
    return 0;
}

ULONGLONG productVersion(const wchar_t* path) {
    const DWORD size = GetFileVersionInfoSizeW(path, nullptr);
    if (!size || size > 1024 * 1024) return 0;
    std::unique_ptr<BYTE[]> data(new (std::nothrow) BYTE[size]);
    if (!data || !GetFileVersionInfoW(path, 0, size, data.get())) return 0;
    void* field{};
    UINT count{};
    if (!VerQueryValueW(data.get(), L"\\StringFileInfo\\040904B0\\ProductName", &field, &count) ||
        count != ARRAYSIZE(name) || wmemcmp(static_cast<const wchar_t*>(field), name, count)) return 0;
    if (!VerQueryValueW(data.get(), L"\\", &field, &count) || count < sizeof(VS_FIXEDFILEINFO)) return 0;
    const auto* info = static_cast<const VS_FIXEDFILEINFO*>(field);
    return (ULONGLONG{info->dwFileVersionMS} << 16) | HIWORD(info->dwFileVersionLS);
}

// Versions through 0.5.6 do not answer versionMessage.
ULONGLONG legacyVersion(HANDLE process) {
    wchar_t path[1024];
    DWORD length = ARRAYSIZE(path);
    return QueryFullProcessImageNameW(process, 0, path, &length) ? productVersion(path) : 0;
}

bool readSetting(const wchar_t* key) {
    DWORD value{}, bytes = sizeof(value);
    const auto result = RegGetValueW(HKEY_CURRENT_USER, preferences, key,
        RRF_RT_REG_DWORD, nullptr, &value, &bytes);
    return result == ERROR_FILE_NOT_FOUND || (result == ERROR_SUCCESS && value != 0);
}

bool writeSetting(const wchar_t* key, bool enabled) {
    const DWORD value = enabled ? 1 : 0;
    return RegSetKeyValueW(HKEY_CURRENT_USER, preferences, key,
        REG_DWORD, &value, sizeof(value)) == ERROR_SUCCESS;
}
}

bool blockingEnabled() { return readSetting(L"BlockAds"); }
bool setBlocking(bool enabled) { return writeSetting(L"BlockAds", enabled); }
bool updateCheckEnabled() { return readSetting(L"AutoUpdateCheck"); }
bool setUpdateCheck(bool enabled) { return writeSetting(L"AutoUpdateCheck", enabled); }

bool replaceOlderInstance() {
    const HWND window = FindWindowW(name, name);
    DWORD pid{};
    if (!window || !GetWindowThreadProcessId(window, &pid)) return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!process) return false;
    DWORD_PTR running{};
    bool replaced = false;
    if (SendMessageTimeoutW(window, versionMessage, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 1500, &running)) {
        if (!running) running = legacyVersion(process);
        DWORD owner{};
        if (running && running < versionNumber && GetWindowThreadProcessId(window, &owner) && owner == pid) {
            // Normal shutdown restores the KakaoTalk frame and removes the old tray icon.
            replaced = PostMessageW(window, WM_CLOSE, 0, 0) &&
                WaitForSingleObject(process, 5000) == WAIT_OBJECT_0;
        }
    }
    CloseHandle(process);
    return replaced;
}

void checkForUpdate(HWND recipient) {
    HANDLE worker = CreateThread(nullptr, 0, queryLatest, recipient, 0, nullptr);
    if (worker) CloseHandle(worker);
}

void openGitHub(HWND owner, bool releases) {
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", releases ? latest : repo,
            nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        MessageBoxW(owner, L"기본 브라우저에서 GitHub를 열 수 없습니다.", name, MB_OK | MB_ICONWARNING);
}

bool startupEnabled() {
    DWORD bytes{};
    return RegGetValueW(HKEY_CURRENT_USER, runKey, name, RRF_RT_REG_SZ, nullptr, nullptr, &bytes)
        == ERROR_SUCCESS && bytes > sizeof(wchar_t);
}

namespace {
bool removeOnExit = false;

struct StartupCopy {
    wchar_t directory[MAX_PATH]{};
    wchar_t path[MAX_PATH]{};
    wchar_t source[1024]{};

    bool resolve() {
        wchar_t root[MAX_PATH];
        const DWORD n = GetModuleFileNameW(nullptr, source, ARRAYSIZE(source));
        if (!n || n >= ARRAYSIZE(source) ||
            FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, root))) return false;
        return _snwprintf_s(directory, _TRUNCATE, L"%s\\%s", root, name) > 0 &&
            _snwprintf_s(path, _TRUNCATE, L"%s\\%s.exe", directory, name) > 0 && wcslen(path) <= 258;
    }

    bool isSource() const { return !_wcsicmp(path, source); }

    // Only touch the file created by this app. Never follow a directory junction
    // or treat an arbitrary Run entry as a path to remove.
    bool inspect(ULONGLONG& version) const {
        version = 0;
        const DWORD attrs = GetFileAttributesW(directory);
        if (attrs == INVALID_FILE_ATTRIBUTES) return GetLastError() == ERROR_FILE_NOT_FOUND;
        if (!(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        WIN32_FILE_ATTRIBUTE_DATA file{};
        if (!GetFileAttributesExW(path, GetFileExInfoStandard, &file))
            return GetLastError() == ERROR_FILE_NOT_FOUND;
        if (file.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        FILETIME stamp{};
        DWORD bytes = sizeof(stamp);
        if (RegGetValueW(HKEY_CURRENT_USER, preferences, L"StartupCopyCreated", RRF_RT_REG_QWORD,
                nullptr, &stamp, &bytes) != ERROR_SUCCESS || CompareFileTime(&stamp, &file.ftCreationTime)) return false;
        version = productVersion(path);
        return version != 0;
    }

    bool install(ULONGLONG current) const {
        if (current >= versionNumber) return true;
        if (isSource() || (!CreateDirectoryW(directory, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS))
            return false;
        wchar_t stage[MAX_PATH];
        if (_snwprintf_s(stage, _TRUNCATE, L"%s\\%lu.tmp", directory, GetCurrentProcessId()) < 0 ||
            !CopyFileW(source, stage, TRUE)) return false;
        if (productVersion(stage) != versionNumber ||
            !MoveFileExW(stage, path, current ? MOVEFILE_REPLACE_EXISTING : 0)) {
            DeleteFileW(stage);
            return false;
        }
        WIN32_FILE_ATTRIBUTE_DATA file{};
        return GetFileAttributesExW(path, GetFileExInfoStandard, &file) &&
            RegSetKeyValueW(HKEY_CURRENT_USER, preferences, L"StartupCopyCreated", REG_QWORD,
                &file.ftCreationTime, sizeof(FILETIME)) == ERROR_SUCCESS;
    }

    bool remove() const {
        DWORD size{};
        const auto marker = RegGetValueW(HKEY_CURRENT_USER, preferences, L"StartupCopyCreated",
            RRF_RT_REG_QWORD, nullptr, nullptr, &size);
        if (marker == ERROR_FILE_NOT_FOUND) return true;
        if (marker != ERROR_SUCCESS) return false;
        ULONGLONG current{};
        if (!inspect(current)) return false;
        if (current && isSource()) {
            removeOnExit = true;
            return true;
        }
        if (current && !DeleteFileW(path)) return false;
        RemoveDirectoryW(directory); // Only succeeds for an empty folder.
        const auto result = RegDeleteKeyValueW(HKEY_CURRENT_USER, preferences, L"StartupCopyCreated");
        return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
    }
};
}

bool setStartup(bool enabled) {
    StartupCopy copy;
    if (!enabled) {
        const auto result = RegDeleteKeyValueW(HKEY_CURRENT_USER, runKey, name);
        if (result != ERROR_SUCCESS && result != ERROR_FILE_NOT_FOUND) return false;
        return copy.resolve() && copy.remove();
    }

    ULONGLONG current{};
    if (!copy.resolve() || !copy.inspect(current) || !copy.install(current)) return false;
    wchar_t command[261];
    swprintf_s(command, L"\"%s\"", copy.path);
    wchar_t previous[ARRAYSIZE(command)]{};
    DWORD bytes = sizeof(previous);
    const bool registered = RegGetValueW(HKEY_CURRENT_USER, runKey, name, RRF_RT_REG_SZ, nullptr, previous,
        &bytes) == ERROR_SUCCESS && !_wcsicmp(previous, command);
    if (!registered && RegSetKeyValueW(HKEY_CURRENT_USER, runKey, name, REG_SZ, command,
            static_cast<DWORD>((wcslen(command) + 1) * sizeof(wchar_t))) != ERROR_SUCCESS) {
        if (!current) copy.remove();
        return false;
    }
    removeOnExit = false;
    return true;
}

bool initializeStartup() {
    // Honor removal from Run, including removal outside the app.
    DWORD configured{}, bytes = sizeof(configured);
    const auto result = RegGetValueW(HKEY_CURRENT_USER, preferences, L"StartupConfigured",
        RRF_RT_REG_DWORD, nullptr, &configured, &bytes);
    if (result == ERROR_SUCCESS && configured) {
        DWORD runSize{};
        const auto run = RegGetValueW(HKEY_CURRENT_USER, runKey, name, RRF_RT_REG_SZ, nullptr, nullptr, &runSize);
        if (run == ERROR_SUCCESS && runSize > sizeof(wchar_t)) return setStartup(true);
        if (run != ERROR_FILE_NOT_FOUND && run != ERROR_SUCCESS) return false;
        StartupCopy copy;
        return copy.resolve() && copy.remove();
    }
    if (result != ERROR_SUCCESS && result != ERROR_FILE_NOT_FOUND) return false;
    if (!setStartup(true)) return false;
    return writeSetting(L"StartupConfigured", true);
}

namespace {
bool queueCopyRemoval() {
    // Windows locks an executable until its process exits. Run a one-shot
    // cleanup only when disabling startup from the managed copy itself.
    wchar_t system[MAX_PATH], powershell[MAX_PATH];
    const UINT n = GetSystemDirectoryW(system, ARRAYSIZE(system));
    if (!n || n >= ARRAYSIZE(system) || _snwprintf_s(powershell, _TRUNCATE,
            L"%s\\WindowsPowerShell\\v1.0\\powershell.exe", system) < 0) return false;
    // Fixed script, no command text from paths, the registry or the caller.
    wchar_t command[] = LR"(powershell.exe -NoProfile -NonInteractive -Command "
        $ErrorActionPreference = 'Stop'
        $dir = Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) 'KakaoTalkAdBlocker'
        $path = Join-Path $dir 'KakaoTalkAdBlocker.exe'
        $prefs = 'HKCU:\Software\KakaoTalkAdBlocker'
        $run = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
        $gate = [Threading.Mutex]::new($false, 'Local\KakaoTalkAdBlocker.Start')
        if (!$gate.WaitOne(5000)) { exit }
        try {
            if ((Test-Path -LiteralPath $run) -and (Get-Item -LiteralPath $run).GetValue('KakaoTalkAdBlocker')) { exit }
            $stamp = Get-ItemPropertyValue -LiteralPath $prefs -Name StartupCopyCreated
            if ((Get-Item -LiteralPath $dir).Attributes -band [IO.FileAttributes]::ReparsePoint) { exit }
            for ($i = 0; $i -lt 20; $i++) {
                $file = Get-Item -LiteralPath $path
                if ($file.Attributes -band [IO.FileAttributes]::ReparsePoint -or
                    $file.CreationTimeUtc.ToFileTimeUtc() -ne $stamp -or
                    $file.VersionInfo.ProductName -ne 'KakaoTalkAdBlocker') { exit }
                try { Remove-Item -LiteralPath $path; break }
                catch [System.UnauthorizedAccessException], [System.IO.IOException] { Start-Sleep -Milliseconds 100 }
            }
            if (Test-Path -LiteralPath $path) { exit }
            Remove-ItemProperty -LiteralPath $prefs -Name StartupCopyCreated
            $key = Get-Item -LiteralPath $prefs
            if (!$key.ValueCount -and !$key.SubKeyCount) { Remove-Item -LiteralPath $prefs }
            if (!(Get-ChildItem -LiteralPath $dir -Force)) { [IO.Directory]::Delete($dir) }
        } finally { $gate.ReleaseMutex() }
    ")";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(powershell, command, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, system, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        removeOnExit = false;
        return true;
    }
    return false;
}
}

void finishStartupCleanup() {
    if (removeOnExit && !startupEnabled()) queueCopyRemoval();
}

bool uninstall() {
    if (!setStartup(false)) return false;
    if (!removeOnExit) {
        const auto result = RegDeleteKeyW(HKEY_CURRENT_USER, preferences);
        return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
    }

    // Keep only the ownership stamp until the running copy can be deleted.
    // Its cleanup removes the key once empty. Ordinary startup-off keeps settings.
    constexpr const wchar_t* settings[] = {L"BlockAds", L"AutoUpdateCheck", L"StartupConfigured"};
    for (const auto* key : settings) {
        const auto result = RegDeleteKeyValueW(HKEY_CURRENT_USER, preferences, key);
        if (result != ERROR_SUCCESS && result != ERROR_FILE_NOT_FOUND) return false;
    }
    return queueCopyRemoval();
}
}
