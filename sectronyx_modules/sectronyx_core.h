#pragma once
// Implementation header for the Sectronyx single-pass application translation unit.

// Sectronyx SBIX
// Konsolen-Tool fuer vollstaendige physische Datentraeger-Backups und Restores im SBIX-Format.
//
// Hinweise:
// - Als Administrator/System ausfuehren.
// - Arbeitet mit \\.\PhysicalDriveN.
// - Restore ueberschreibt die Zieldisk vollstaendig.
// - VHDX wird ausschliesslich fuer das temporaere Windows-Mounting verwendet.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <initguid.h>
#include <virtdisk.h>
#include <winioctl.h>
#include <wincrypt.h>
#include <shellapi.h>
#include <guiddef.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <condition_variable>
#include <deque>
#include <iomanip>
#include <map>
#include <optional>
#include <memory>
#include <limits>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <array>

#include "../deploy_winre_iso.h"

#ifndef DISK_ATTRIBUTE_OFFLINE
#define DISK_ATTRIBUTE_OFFLINE 0x0000000000000001ULL
#endif
#ifndef DISK_ATTRIBUTE_READ_ONLY
#define DISK_ATTRIBUTE_READ_ONLY 0x0000000000000002ULL
#endif

#pragma comment(lib, "virtdisk.lib")
#pragma comment(lib, "advapi32.lib")

static constexpr DWORD SERIAL_BUFFER_SIZE = 8 * 1024 * 1024;      // 8 MiB
static constexpr uint64_t MiB = 1024ull * 1024ull;

static constexpr const wchar_t* TOOL_NAME = L"Sectronyx SBIX";
static constexpr const wchar_t* TOOL_VERSION = L"0.1";
static constexpr const wchar_t* TOOL_VENDOR = L"HDD32";
static constexpr const wchar_t* TOOL_WEBSITE = L"";

static bool g_assumeYes = false;
static bool g_dryRun = false;
static bool g_restoreVerifyAfter = false;
static bool g_restoreSkipZeroChunks = false;
static bool g_noDiskpartFallback = false;
static int g_sbixZstdLevel = 1;
static bool g_sbixAuthKeySet = false;
static std::array<uint8_t, 32> g_sbixAuthKey{};
static bool g_mountReadOnly = true;
static std::wstring g_confirmWipeTarget;


static WORD g_defaultConsoleAttributes = 0;
static bool g_consoleAttributesKnown = false;

enum class ConsoleColor : WORD {
    Default = 0,
    Header = FOREGROUND_GREEN | FOREGROUND_BLUE | FOREGROUND_INTENSITY,
    Accent = FOREGROUND_BLUE | FOREGROUND_GREEN | FOREGROUND_INTENSITY,
    Info = FOREGROUND_GREEN | FOREGROUND_BLUE | FOREGROUND_INTENSITY,
    Success = FOREGROUND_GREEN | FOREGROUND_INTENSITY,
    Warning = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_INTENSITY,
    Error = FOREGROUND_RED | FOREGROUND_INTENSITY,
    Muted = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE,
    MenuNumber = FOREGROUND_GREEN | FOREGROUND_INTENSITY,
    ProgressDone = FOREGROUND_GREEN | FOREGROUND_INTENSITY,
    ProgressTodo = FOREGROUND_BLUE | FOREGROUND_INTENSITY,
    StatusTag = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE | BACKGROUND_BLUE | BACKGROUND_GREEN | FOREGROUND_INTENSITY
};

static void InitConsoleColors() {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out == INVALID_HANDLE_VALUE || out == nullptr) return;
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (GetConsoleScreenBufferInfo(out, &info)) {
        g_defaultConsoleAttributes = info.wAttributes;
        g_consoleAttributesKnown = true;
    }
}

static void SetColor(ConsoleColor color) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out == INVALID_HANDLE_VALUE || out == nullptr) return;
    if (color == ConsoleColor::Default) {
        if (g_consoleAttributesKnown) SetConsoleTextAttribute(out, g_defaultConsoleAttributes);
        return;
    }
    SetConsoleTextAttribute(out, static_cast<WORD>(color));
}

static void WriteColor(const std::wstring& text, ConsoleColor color) {
    SetColor(color);
    std::wcout << text;
    SetColor(ConsoleColor::Default);
}

static void WriteColorLine(const std::wstring& text, ConsoleColor color) {
    WriteColor(text + L"\n", color);
}

static void PrintDivider(ConsoleColor color = ConsoleColor::Muted) {
    WriteColorLine(L"------------------------------------------------------------", color);
}

static void PrintThinDivider() {
    WriteColorLine(L"............................................................", ConsoleColor::Muted);
}

static void PrintStatusLine(const std::wstring& label, const std::wstring& text, ConsoleColor color) {
    WriteColor(L" ", ConsoleColor::Muted);
    WriteColor(L"[", ConsoleColor::Muted);
    WriteColor(label, color);
    WriteColor(L"] ", ConsoleColor::Muted);
    WriteColorLine(text, ConsoleColor::Default);
}

static bool StartsWithInsensitive(const std::wstring& s, const std::wstring& prefix) {
    if (s.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (towlower(s[i]) != towlower(prefix[i])) return false;
    }
    return true;
}

static bool EndsWithInsensitive(std::wstring s, std::wstring suffix) {
    std::transform(s.begin(), s.end(), s.begin(), towlower);
    std::transform(suffix.begin(), suffix.end(), suffix.begin(), towlower);
    if (s.size() < suffix.size()) return false;
    return s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

static bool IsVhdxPath(const std::wstring& path) {
    return EndsWithInsensitive(path, L".vhdx");
}


enum ExitCode {
    EXIT_OK = 0,
    EXIT_USAGE = 1,
    EXIT_BAD_ARGUMENTS = 2,
    EXIT_BACKUP_FAILED = 3,
    EXIT_RESTORE_FAILED = 4,
    EXIT_VERIFY_FAILED = 5,
    EXIT_LIST_FAILED = 6,
    EXIT_RESIZE_FAILED = 8,
    EXIT_MENU_FAILED = 9,
    EXIT_NOT_ELEVATED = 10,
    EXIT_DEPLOY_FAILED = 11
};


struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;

    Handle() = default;
    explicit Handle(HANDLE x) : h(x) {}
    ~Handle() { reset(); }

    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;

    Handle(Handle&& o) noexcept : h(o.h) { o.h = INVALID_HANDLE_VALUE; }
    Handle& operator=(Handle&& o) noexcept {
        if (this != &o) {
            reset();
            h = o.h;
            o.h = INVALID_HANDLE_VALUE;
        }
        return *this;
    }

    void reset() {
        if (h != INVALID_HANDLE_VALUE && h != nullptr) {
            CloseHandle(h);
            h = INVALID_HANDLE_VALUE;
        }
    }

    bool valid() const { return h != INVALID_HANDLE_VALUE && h != nullptr; }
};


struct VirtualDiskAttachGuard {
    HANDLE vdisk = INVALID_HANDLE_VALUE;
    bool attached = false;

    VirtualDiskAttachGuard() = default;
    explicit VirtualDiskAttachGuard(HANDLE h) : vdisk(h), attached(true) {}
    ~VirtualDiskAttachGuard() { detachSilent(); }

    VirtualDiskAttachGuard(const VirtualDiskAttachGuard&) = delete;
    VirtualDiskAttachGuard& operator=(const VirtualDiskAttachGuard&) = delete;

    DWORD detachNow() {
        if (!attached || vdisk == INVALID_HANDLE_VALUE || vdisk == nullptr) {
            attached = false;
            vdisk = INVALID_HANDLE_VALUE;
            return ERROR_SUCCESS;
        }
        DWORD rc = DetachVirtualDisk(vdisk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
        if (rc == ERROR_SUCCESS) {
            attached = false;
            vdisk = INVALID_HANDLE_VALUE;
        }
        return rc;
    }

private:
    void detachSilent() {
        if (attached && vdisk != INVALID_HANDLE_VALUE && vdisk != nullptr) {
            DetachVirtualDisk(vdisk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
        }
        attached = false;
        vdisk = INVALID_HANDLE_VALUE;
    }
};

static bool FileExists(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static bool IsRunningInWinPE() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\MiniNT", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        RegCloseKey(hKey);
        return true;
    }
    wchar_t systemRoot[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"SystemRoot", systemRoot, ARRAYSIZE(systemRoot));
    if (n > 0 && n < ARRAYSIZE(systemRoot)) {
        std::wstring root(systemRoot);
        std::transform(root.begin(), root.end(), root.begin(), towlower);
        if (root.rfind(L"x:\\windows", 0) == 0) return true;
    }
    return false;
}

static FILE* g_logFile = nullptr;
static std::wstring g_logPath;
static constexpr uint64_t LOG_ROTATE_LIMIT_BYTES = 10ull * 1024ull * 1024ull;

static std::wstring GetExeDirectory() {
    wchar_t path[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (n == 0 || n >= ARRAYSIZE(path)) return L".";
    std::wstring s(path);
    size_t pos = s.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L".";
    return s.substr(0, pos);
}

static void LogLine(const std::wstring& line) {
    if (!g_logFile) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    fwprintf(g_logFile, L"[%04u-%02u-%02u %02u:%02u:%02u] %ls\n",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, line.c_str());
    fflush(g_logFile);
}

static void RotateLogIfNeeded(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return;

    ULARGE_INTEGER size{};
    size.HighPart = fad.nFileSizeHigh;
    size.LowPart = fad.nFileSizeLow;
    if (size.QuadPart < LOG_ROTATE_LIMIT_BYTES) return;

    std::wstring oldPath = path + L".old";
    DeleteFileW(oldPath.c_str());
    MoveFileW(path.c_str(), oldPath.c_str());
}

static std::wstring MakeTimestampForFile() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[64]{};
    swprintf_s(buf, L"%04u-%02u-%02u_%02u%02u%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

static void EnsureDirectoryBestEffort(const std::wstring& dir) {
    if (dir.empty()) return;
    CreateDirectoryW(dir.c_str(), nullptr);
}

static void InitLog(const std::wstring& jobName) {
    if (g_logFile) return;
    std::wstring logDir = GetExeDirectory() + L"\\logs";
    EnsureDirectoryBestEffort(logDir);
    std::wstring safeJob = jobName.empty() ? L"run" : jobName;
    for (wchar_t& ch : safeJob) {
        if (ch == L'\\' || ch == L'/' || ch == L':' || ch == L'*' || ch == L'?' || ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|') ch = L'_';
    }
    g_logPath = logDir + L"\\sectronyx_" + MakeTimestampForFile() + L"_" + safeJob + L".log";
    RotateLogIfNeeded(g_logPath);
    if (_wfopen_s(&g_logFile, g_logPath.c_str(), L"a, ccs=UTF-8") == 0 && g_logFile) {
        LogLine(L"------------------------------------------------------------");
        LogLine(std::wstring(TOOL_NAME) + L" v" + TOOL_VERSION + L" gestartet");
        std::wcout << L"Logdatei: " << g_logPath << L"\n";
    }
}

static void CloseLog() {
    if (g_logFile) {
        LogLine(std::wstring(TOOL_NAME) + L" v" + TOOL_VERSION + L" beendet");
        fclose(g_logFile);
        g_logFile = nullptr;
    }
}

static std::wstring PhysicalDrivePath(int index);

static Handle OpenPhysicalDrive(int index, bool write);
static bool GetDiskLength(HANDLE disk, uint64_t& bytes);
static bool GetLogicalSectorSizeChecked(HANDLE disk, uint32_t& sectorSize, const wchar_t* label);
static std::wstring FormatSize(uint64_t bytes);
static void Step(const wchar_t* text);
static void PrintLastError(const wchar_t* what, DWORD err = GetLastError());
static bool AskYesNoDefault(const std::wstring& question, bool defaultYes);
static bool RunDiskpartScript(const std::wstring& script);

static std::wstring AnsiToWide(const char* s) {
    if (!s || !*s) return L"";
    int needed = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
    if (needed <= 0) return L"";
    std::vector<wchar_t> buf(static_cast<size_t>(needed));
    MultiByteToWideChar(CP_ACP, 0, s, -1, buf.data(), needed);
    return buf.data();
}

struct DiskInfo {
    bool present = false;
    uint64_t size = 0;
    std::wstring model;
    std::wstring serial;
    std::wstring bus;
};


