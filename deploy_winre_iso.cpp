#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "deploy_winre_iso.h"

#include <windows.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Shlwapi.lib")
#pragma comment(lib, "Advapi32.lib")

// WinRE -> custom WinPE ISO deploy module for Sectronyx.
// It intentionally uses only files from the user's locally installed Windows/WinRE.
// External ADK tools such as oscdimg.exe are not required.

namespace DeployIso {

static const std::wstring VOL_LABEL = L"WINPE_TOOL";

static std::wstring win32ErrorText(DWORD code) {
    if (code == 0) return L"";
    wchar_t* buf = nullptr;
    DWORD len = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        code,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buf),
        0,
        nullptr);
    std::wstring msg = (len && buf) ? std::wstring(buf, len) : L"Unbekannter Win32-Fehler";
    if (buf) LocalFree(buf);
    while (!msg.empty() && (msg.back() == L'\r' || msg.back() == L'\n' || msg.back() == L' ' || msg.back() == L'.')) msg.pop_back();
    return msg + L" (Code " + std::to_wstring(code) + L")";
}

static void die(const std::wstring& msg) {
    std::wcerr << L"FEHLER: " << msg << L"\n";
    throw std::runtime_error("fatal");
}

static bool isRunningAsAdmin() {
    BOOL isAdmin = FALSE;
    PSID adminGroup = nullptr;

    SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
    if (AllocateAndInitializeSid(
            &ntAuthority,
            2,
            SECURITY_BUILTIN_DOMAIN_RID,
            DOMAIN_ALIAS_RID_ADMINS,
            0, 0, 0, 0, 0, 0,
            &adminGroup)) {
        CheckTokenMembership(nullptr, adminGroup, &isAdmin);
        FreeSid(adminGroup);
    }

    return isAdmin == TRUE;
}


static bool exists(const std::wstring& p) {
    return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static bool isDir(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static void ensureDir(const std::wstring& p) {
    if (isDir(p)) return;
    int rc = SHCreateDirectoryExW(nullptr, p.c_str(), nullptr);
    if (rc != ERROR_SUCCESS && !isDir(p)) {
        die(L"Ordner konnte nicht erstellt werden: " + p);
    }
}

static void removeTree(const std::wstring& path) {
    if (!exists(path)) return;

    SHFILEOPSTRUCTW op{};
    std::wstring from = path;
    from.push_back(L'\0');
    from.push_back(L'\0');
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    int rc = SHFileOperationW(&op);
    if (rc != 0 || exists(path)) {
        die(L"Arbeitsordner konnte nicht geloescht werden: " + path + L"; SHFileOperation=" + std::to_wstring(rc));
    }
}

static bool tryCopyFileStrict(const std::wstring& src, const std::wstring& dst, std::wstring* errorText = nullptr) {
    if (!exists(src)) {
        if (errorText) *errorText = L"Quelle nicht erreichbar: " + src;
        return false;
    }
    size_t slash = dst.find_last_of(L"\\/");
    if (slash != std::wstring::npos) ensureDir(dst.substr(0, slash));
    SetFileAttributesW(dst.c_str(), FILE_ATTRIBUTE_NORMAL);
    if (!CopyFileW(src.c_str(), dst.c_str(), FALSE)) {
        DWORD e = GetLastError();
        if (errorText) *errorText = L"Kopieren fehlgeschlagen: " + src + L" -> " + dst + L"; " + win32ErrorText(e);
        return false;
    }
    SetFileAttributesW(dst.c_str(), FILE_ATTRIBUTE_NORMAL);
    return true;
}

static void copyFileStrict(const std::wstring& src, const std::wstring& dst) {
    std::wstring err;
    if (!tryCopyFileStrict(src, dst, &err)) die(err);
}




static std::wstring quote(const std::wstring& s) { return L"\"" + s + L"\""; }

static std::wstring system32Exe(const wchar_t* exe) {
    wchar_t sys[MAX_PATH];
    UINT len = GetSystemDirectoryW(sys, MAX_PATH);
    if (!len || len >= MAX_PATH) die(L"System32-Pfad konnte nicht ermittelt werden.");
    std::wstring p = sys;
    p += L"\\";
    p += exe;
    return p;
}

static int runCommand(const std::wstring& exe, const std::wstring& args = L"", bool print = true) {
    std::wstring cmdline = L"\"" + exe + L"\"";
    if (!args.empty()) cmdline += L" " + args;
    if (print) std::wcout << L"> " << cmdline << L"\n";

    STARTUPINFOW si{};
    PROCESS_INFORMATION pi{};
    si.cb = sizeof(si);

    std::wstring mutableCmd = cmdline;
    if (!CreateProcessW(exe.c_str(), mutableCmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        DWORD e = GetLastError();
        die(L"Prozess konnte nicht gestartet werden: " + cmdline + L"\n" + win32ErrorText(e));
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}

static int runDism(const std::wstring& args, bool print = true) {
    return runCommand(system32Exe(L"dism.exe"), args, print);
}

struct CapturedCommand {
    int exitCode = 1;
    std::string output;
};

static CapturedCommand runCaptureAnsiWithExit(const std::wstring& exe, const std::wstring& args = L"") {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE readPipe = nullptr;
    HANDLE writePipe = nullptr;

    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) {
        die(L"Pipe konnte nicht erstellt werden.");
    }

    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    PROCESS_INFORMATION pi{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = writePipe;
    si.hStdError = writePipe;

    std::wstring cmdline = L"\"" + exe + L"\"";
    if (!args.empty()) cmdline += L" " + args;
    std::wstring mutableCmd = cmdline;

    if (!CreateProcessW(exe.c_str(), mutableCmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        DWORD e = GetLastError();
        CloseHandle(readPipe);
        CloseHandle(writePipe);
        die(L"Befehl konnte nicht ausgefuehrt werden: " + cmdline + L"\n" + win32ErrorText(e));
    }

    CloseHandle(writePipe);

    CapturedCommand result;
    char buf[4096];
    DWORD read = 0;

    while (ReadFile(readPipe, buf, sizeof(buf), &read, nullptr) && read > 0) {
        result.output.append(buf, buf + read);
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    result.exitCode = static_cast<int>(code);

    CloseHandle(readPipe);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    return result;
}

static std::string runCaptureAnsi(const std::wstring& exe, const std::wstring& args = L"") {
    return runCaptureAnsiWithExit(exe, args).output;
}


static void writeTextFileAnsi(const std::wstring& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary);
    if (!f) die(L"Datei konnte nicht geschrieben werden: " + path);
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
}

static std::wstring tempFile(const std::wstring& prefix, const std::wstring& ext) {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    wchar_t name[MAX_PATH];
    GetTempFileNameW(tmp, prefix.c_str(), 0, name);
    std::wstring p = name;
    if (!ext.empty()) {
        size_t dot = p.find_last_of(L'.');
        if (dot != std::wstring::npos) {
            p = p.substr(0, dot);
        }
        p += ext;
        MoveFileExW(name, p.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    return p;
}

static std::wstring widenAnsi(const std::string& s) {
    if (s.empty()) return L"";
    int len = MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) {
        std::wstring w;
        for (unsigned char c : s) w.push_back(static_cast<wchar_t>(c));
        return w;
    }
    std::wstring w(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), &w[0], len);
    return w;
}

static std::wstring trimWide(std::wstring s) {
    while (!s.empty() && (s.back() == L'\r' || s.back() == L'\n' || s.back() == L' ' || s.back() == L'\t')) s.pop_back();
    size_t first = 0;
    while (first < s.size() && (s[first] == L' ' || s[first] == L'\t')) ++first;
    return first ? s.substr(first) : s;
}

struct ReInfo {
    int disk = -1;
    int part = -1;
    std::wstring rel;       // e.g. Recovery\WindowsRE
    std::wstring rawPath;   // raw reagentc path when available
};

static std::wstring globalRootWinReWim(const ReInfo& ri) {
    if (ri.disk < 0 || ri.part < 0 || ri.rel.empty()) return L"";
    std::wstring rel = ri.rel;
    while (!rel.empty() && (rel.front() == L'\\' || rel.front() == L'/')) rel.erase(rel.begin());
    return L"\\\\?\\GLOBALROOT\\device\\harddisk" + std::to_wstring(ri.disk) +
           L"\\partition" + std::to_wstring(ri.part) + L"\\" + rel + L"\\winre.wim";
}

static ReInfo getWinReInfo() {
    std::string out = runCaptureAnsi(system32Exe(L"reagentc.exe"), L"/info");
    std::regex r(R"(harddisk([0-9]+)\\partition([0-9]+)\\([^\r\n]+))", std::regex::icase);
    std::smatch m;
    if (!std::regex_search(out, m, r)) {
        std::wcerr << L"reagentc /info Ausgabe:\n";
        std::cout << out << "\n";
        die(L"Windows-RE-Pfad konnte nicht erkannt werden. Empfehlung: reagentc /info pruefen oder WinRE aktivieren.");
    }
    ReInfo ri;
    ri.disk = std::stoi(m[1].str());
    ri.part = std::stoi(m[2].str());
    ri.rel  = trimWide(widenAnsi(m[3].str()));
    ri.rawPath = trimWide(widenAnsi(m[0].str()));
    return ri;
}

static std::string diskpartScriptCapture(const std::string& script, int* exitCode = nullptr) {
    std::wstring path = tempFile(L"dp", L".txt");
    writeTextFileAnsi(path, script);
    CapturedCommand r = runCaptureAnsiWithExit(system32Exe(L"diskpart.exe"), L"/s " + quote(path));
    DeleteFileW(path.c_str());
    if (exitCode) *exitCode = r.exitCode;
    return r.output;
}

static void diskpartScript(const std::string& script) {
    int rc = 1;
    std::string out = diskpartScriptCapture(script, &rc);
    if (rc != 0) {
        std::wcerr << L"DiskPart-Ausgabe:\n";
        std::cout << out << "\n";
        die(L"DiskPart fehlgeschlagen. Empfehlung: Tool als Administrator starten oder WinRE/ADK-Fallback verwenden.");
    }
}


static std::wstring findFreeMountLetter() {
    if (!exists(L"R:\\")) return L"R";
    if (!exists(L"Z:\\")) return L"Z";
    for (wchar_t c = L'Y'; c >= L'D'; --c) {
        std::wstring root; root += c; root += L":\\";
        if (!exists(root)) { std::wstring s; s += c; return s; }
    }
    die(L"Kein freier Laufwerksbuchstabe gefunden.");
    return L"R";
}

static void copyDirectoryRecursive(const std::wstring& src, const std::wstring& dst) {
    if (!isDir(src)) return;
    ensureDir(dst);
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((src + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        std::wstring s = src + L"\\" + n;
        std::wstring d = dst + L"\\" + n;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) copyDirectoryRecursive(s, d);
        else copyFileStrict(s, d);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static std::wstring findFirstRecursive(const std::wstring& root, const std::wstring& pattern) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((root + L"\\" + pattern).c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                std::wstring result = root + L"\\" + fd.cFileName;
                FindClose(h);
                return result;
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }

    h = FindFirstFileW((root + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return L"";
    do {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            std::wstring r = findFirstRecursive(root + L"\\" + n, pattern);
            if (!r.empty()) { FindClose(h); return r; }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return L"";
}

// ----------------------------- ISO writer -----------------------------------

static constexpr uint32_t SECTOR = 2048;

static uint64_t fileSize(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) die(L"Dateigroesse konnte nicht gelesen werden: " + path);
    ULARGE_INTEGER u{};
    u.LowPart = fad.nFileSizeLow;
    u.HighPart = fad.nFileSizeHigh;
    return u.QuadPart;
}

static std::string narrowUpper(const std::wstring& w) {
    std::string s;
    for (wchar_t ch : w) {
        wchar_t u = towupper(ch);
        if (u >= 0x20 && u <= 0x7E) s.push_back(static_cast<char>(u));
        else s.push_back('_');
    }
    return s;
}

static std::string isoName(const std::wstring& name, bool dir) {
    std::string s = narrowUpper(name);
    std::string out;
    for (char c : s) {
        bool ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.';
        out.push_back(ok ? c : '_');
    }
    if (out.size() > 30) out = out.substr(0, 30);
    if (!dir) out += ";1";
    return out;
}

struct IsoNode {
    std::wstring name;
    std::wstring path;
    bool dir = false;
    uint64_t size = 0;
    uint32_t lba = 0;
    uint32_t dirDataSize = 0;
    uint16_t pathIndex = 0;
    IsoNode* parent = nullptr;
    std::vector<std::unique_ptr<IsoNode>> children;
};

static std::unique_ptr<IsoNode> buildTree(const std::wstring& rootPath) {
    auto root = std::make_unique<IsoNode>();
    root->name = L"";
    root->path = rootPath;
    root->dir = true;
    root->parent = root.get();

    std::function<void(IsoNode*)> rec = [&](IsoNode* node) {
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((node->path + L"\\*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return;
        do {
            std::wstring n = fd.cFileName;
            if (n == L"." || n == L"..") continue;
            auto child = std::make_unique<IsoNode>();
            child->name = n;
            child->path = node->path + L"\\" + n;
            child->dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            child->parent = node;
            if (!child->dir) child->size = fileSize(child->path);
            IsoNode* raw = child.get();
            node->children.push_back(std::move(child));
            if (raw->dir) rec(raw);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        std::sort(node->children.begin(), node->children.end(), [](const auto& a, const auto& b) {
            if (a->dir != b->dir) return a->dir > b->dir;
            return narrowUpper(a->name) < narrowUpper(b->name);
        });
    };
    rec(root.get());
    return root;
}

static size_t dirRecordLen(const std::string& name) {
    size_t len = 33 + name.size();
    if (len & 1) ++len;
    return len;
}

static uint32_t calcDirDataSize(IsoNode* dir) {
    uint32_t bytes = 0;
    auto add = [&](const std::string& n) {
        uint32_t l = static_cast<uint32_t>(dirRecordLen(n));
        if ((bytes % SECTOR) + l > SECTOR) bytes = ((bytes + SECTOR - 1) / SECTOR) * SECTOR;
        bytes += l;
    };
    add(std::string(1, '\0'));
    add(std::string(1, '\1'));
    for (auto& c : dir->children) add(isoName(c->name, c->dir));
    return ((bytes + SECTOR - 1) / SECTOR) * SECTOR;
}

static void collectDirs(IsoNode* n, std::vector<IsoNode*>& dirs) {
    if (!n->dir) return;
    dirs.push_back(n);
    for (auto& c : n->children) collectDirs(c.get(), dirs);
}

static void collectFiles(IsoNode* n, std::vector<IsoNode*>& files) {
    if (!n->dir) { files.push_back(n); return; }
    for (auto& c : n->children) collectFiles(c.get(), files);
}

static void putBoth16(uint8_t* p, uint16_t v) {
    p[0] = v & 0xFF; p[1] = v >> 8; p[2] = v >> 8; p[3] = v & 0xFF;
}
static void putBoth32(uint8_t* p, uint32_t v) {
    p[0]=v&0xFF; p[1]=(v>>8)&0xFF; p[2]=(v>>16)&0xFF; p[3]=(v>>24)&0xFF;
    p[4]=(v>>24)&0xFF; p[5]=(v>>16)&0xFF; p[6]=(v>>8)&0xFF; p[7]=v&0xFF;
}
static void putLE16(uint8_t* p, uint16_t v) { p[0]=v&0xFF; p[1]=v>>8; }
static void putLE32(uint8_t* p, uint32_t v) { p[0]=v&0xFF; p[1]=(v>>8)&0xFF; p[2]=(v>>16)&0xFF; p[3]=(v>>24)&0xFF; }
static void putBE16(uint8_t* p, uint16_t v) { p[0]=v>>8; p[1]=v&0xFF; }
static void putBE32(uint8_t* p, uint32_t v) { p[0]=(v>>24)&0xFF; p[1]=(v>>16)&0xFF; p[2]=(v>>8)&0xFF; p[3]=v&0xFF; }

static void date7(uint8_t* p) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    p[0] = static_cast<uint8_t>(st.wYear - 1900);
    p[1] = static_cast<uint8_t>(st.wMonth);
    p[2] = static_cast<uint8_t>(st.wDay);
    p[3] = static_cast<uint8_t>(st.wHour);
    p[4] = static_cast<uint8_t>(st.wMinute);
    p[5] = static_cast<uint8_t>(st.wSecond);
    p[6] = 0;
}

static std::string date17() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char b[18];
    snprintf(b, sizeof(b), "%04u%02u%02u%02u%02u%02u00", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return std::string(b, 16) + std::string(1, '\0');
}

static std::vector<uint8_t> makeDirRecord(IsoNode* n, const std::string& name, bool forceDir = false) {
    bool d = forceDir || n->dir;
    uint32_t dataLen = d ? n->dirDataSize : static_cast<uint32_t>(n->size);
    size_t len = dirRecordLen(name);
    std::vector<uint8_t> r(len, 0);
    r[0] = static_cast<uint8_t>(len);
    r[1] = 0;
    putBoth32(&r[2], n->lba);
    putBoth32(&r[10], dataLen);
    date7(&r[18]);
    r[25] = d ? 2 : 0;
    r[26] = 0; r[27] = 0;
    putBoth16(&r[28], 1);
    r[32] = static_cast<uint8_t>(name.size());
    memcpy(&r[33], name.data(), name.size());
    return r;
}

static std::vector<uint8_t> makeDirData(IsoNode* dir) {
    std::vector<uint8_t> out(dir->dirDataSize, 0);
    uint32_t pos = 0;
    auto append = [&](const std::vector<uint8_t>& rec) {
        if ((pos % SECTOR) + rec.size() > SECTOR) pos = ((pos + SECTOR - 1) / SECTOR) * SECTOR;
        memcpy(out.data() + pos, rec.data(), rec.size());
        pos += static_cast<uint32_t>(rec.size());
    };
    append(makeDirRecord(dir, std::string(1, '\0'), true));
    append(makeDirRecord(dir->parent ? dir->parent : dir, std::string(1, '\1'), true));
    for (auto& c : dir->children) append(makeDirRecord(c.get(), isoName(c->name, c->dir)));
    return out;
}

static std::vector<uint8_t> makePathTable(const std::vector<IsoNode*>& dirs, bool bigEndian) {
    std::vector<uint8_t> out;
    for (IsoNode* d : dirs) {
        std::string name = d->parent == d ? std::string(1, '\0') : isoName(d->name, true);
        uint8_t len = static_cast<uint8_t>(name.size());
        size_t old = out.size();
        out.resize(old + 8 + len + ((len & 1) ? 1 : 0), 0);
        uint8_t* p = out.data() + old;
        p[0] = len; p[1] = 0;
        if (bigEndian) { putBE32(p + 2, d->lba); putBE16(p + 6, d->parent ? d->parent->pathIndex : 1); }
        else           { putLE32(p + 2, d->lba); putLE16(p + 6, d->parent ? d->parent->pathIndex : 1); }
        memcpy(p + 8, name.data(), len);
    }
    return out;
}

static void padSector(std::ofstream& f) {
    std::streamoff pos = f.tellp();
    uint32_t rem = static_cast<uint32_t>(pos % SECTOR);
    if (rem) {
        std::vector<char> z(SECTOR - rem, 0);
        f.write(z.data(), z.size());
    }
}

static void writeZeros(std::ofstream& f, uint64_t bytes) {
    std::vector<char> z(SECTOR, 0);
    while (bytes) {
        uint64_t n = std::min<uint64_t>(bytes, z.size());
        f.write(z.data(), static_cast<std::streamsize>(n));
        bytes -= n;
    }
}

static void writeFilePadded(std::ofstream& out, const std::wstring& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) die(L"Datei kann nicht gelesen werden: " + path);
    std::vector<char> buf(1024 * 1024);
    while (in) {
        in.read(buf.data(), buf.size());
        std::streamsize n = in.gcount();
        if (n > 0) out.write(buf.data(), n);
    }
    padSector(out);
}

static void writePaddedAscii(uint8_t* dst, size_t len, const std::string& s) {
    memset(dst, ' ', len);
    memcpy(dst, s.data(), std::min(len, s.size()));
}

static std::vector<uint8_t> makePvd(IsoNode* root, uint32_t volumeSectors, uint32_t pathTableSize, uint32_t lPathLba, uint32_t mPathLba) {
    std::vector<uint8_t> p(SECTOR, 0);
    p[0] = 1;
    memcpy(&p[1], "CD001", 5);
    p[6] = 1;
    writePaddedAscii(&p[8], 32, "WINPE_TOOL_BUILDER");
    writePaddedAscii(&p[40], 32, "WINPE_TOOL");
    putBoth32(&p[80], volumeSectors);
    putBoth16(&p[120], 1);
    putBoth16(&p[124], 1);
    putBoth16(&p[128], SECTOR);
    putBoth32(&p[132], pathTableSize);
    putLE32(&p[140], lPathLba);
    putLE32(&p[144], 0);
    putBE32(&p[148], mPathLba);
    putBE32(&p[152], 0);
    auto rr = makeDirRecord(root, std::string(1, '\0'), true);
    memcpy(&p[156], rr.data(), rr.size());
    writePaddedAscii(&p[190], 128, "");
    writePaddedAscii(&p[318], 128, "");
    writePaddedAscii(&p[446], 128, "");
    writePaddedAscii(&p[574], 128, "");
    std::string d = date17();
    memcpy(&p[813], d.data(), 17);
    memcpy(&p[830], d.data(), 17);
    p[881] = 1;
    return p;
}

static std::vector<uint8_t> makeBootRecord(uint32_t catalogLba) {
    std::vector<uint8_t> b(SECTOR, 0);
    b[0] = 0;
    memcpy(&b[1], "CD001", 5);
    b[6] = 1;
    memcpy(&b[7], "EL TORITO SPECIFICATION", 23);
    putLE32(&b[71], catalogLba);
    return b;
}

static std::vector<uint8_t> makeTerminator() {
    std::vector<uint8_t> t(SECTOR, 0);
    t[0] = 255;
    memcpy(&t[1], "CD001", 5);
    t[6] = 1;
    return t;
}

static void putBootEntry(uint8_t* e, uint8_t bootIndicator, uint8_t mediaType, uint16_t loadSeg, uint8_t systemType, uint16_t sectors512, uint32_t imageLba) {
    memset(e, 0, 32);
    e[0] = bootIndicator;
    e[1] = mediaType;
    putLE16(e + 2, loadSeg);
    e[4] = systemType;
    putLE16(e + 6, sectors512);
    putLE32(e + 8, imageLba);
}

enum class IsoBootMode {
    BiosOnly,
    UefiOnly,
    Hybrid
};

static const wchar_t* isoBootModeName(IsoBootMode mode) {
    switch (mode) {
    case IsoBootMode::BiosOnly: return L"BIOS/Legacy";
    case IsoBootMode::UefiOnly: return L"UEFI";
    case IsoBootMode::Hybrid:   return L"BIOS/UEFI Hybrid";
    }
    return L"unbekannt";
}

static std::vector<uint8_t> makeBootCatalog(
    IsoBootMode mode,
    uint32_t biosLba,
    uint16_t biosSectors512,
    uint32_t efiLba,
    uint16_t efiSectors512) {

    std::vector<uint8_t> c(SECTOR, 0);

    const bool hasBios = (mode == IsoBootMode::BiosOnly || mode == IsoBootMode::Hybrid);
    const bool hasEfi  = (mode == IsoBootMode::UefiOnly || mode == IsoBootMode::Hybrid);

    if (!hasBios && !hasEfi) {
        die(L"Interner Fehler: ISO-Bootmodus ohne BIOS- und ohne UEFI-Bootimage.");
    }

    // Validation entry. For UEFI-only media use platform 0xEF, otherwise x86.
    c[0] = 0x01;
    c[1] = hasBios ? 0x00 : 0xEF;
    memcpy(&c[4], "WINPE TOOL", 9);
    c[30] = 0x55;
    c[31] = 0xAA;
    uint32_t sum = 0;
    for (int i = 0; i < 32; i += 2) sum += c[i] | (c[i + 1] << 8);
    uint16_t checksum = static_cast<uint16_t>(0 - sum);
    putLE16(&c[28], checksum);

    if (hasBios) {
        // Initial/default BIOS boot entry.
        putBootEntry(&c[32], 0x88, 0x00, 0x0000, 0x00, biosSectors512, biosLba);

        if (hasEfi) {
            // UEFI section for hybrid media.
            c[64] = 0x91;
            c[65] = 0xEF;
            putLE16(&c[66], 1);
            memcpy(&c[68], "UEFI", 4);
            putBootEntry(&c[96], 0x88, 0x00, 0x0000, 0x00, efiSectors512, efiLba);
        }
    } else {
        // UEFI-only ISO: use the initial/default boot entry as EFI no-emulation image.
        putBootEntry(&c[32], 0x88, 0x00, 0x0000, 0xEF, efiSectors512, efiLba);
    }

    return c;
}

static uint16_t sectors512(uint64_t bytes, uint16_t fallback) {
    uint64_t s = (bytes + 511) / 512;
    if (s == 0) s = fallback;
    if (s > 0xFFFF) s = 0xFFFF;
    return static_cast<uint16_t>(s);
}

static IsoNode* findNodeByRelative(IsoNode* n, const std::vector<std::wstring>& parts, size_t idx = 0) {
    if (idx >= parts.size()) return n;
    for (auto& c : n->children) {
        if (_wcsicmp(c->name.c_str(), parts[idx].c_str()) == 0) return findNodeByRelative(c.get(), parts, idx + 1);
    }
    return nullptr;
}

static void createIso(const std::wstring& sourceRoot, const std::wstring& isoPath) {
    std::wcout << L"Erzeuge ISO intern: " << isoPath << L"\n";

    auto root = buildTree(sourceRoot);
    std::vector<IsoNode*> dirs;
    std::vector<IsoNode*> files;
    collectDirs(root.get(), dirs);
    collectFiles(root.get(), files);

    for (size_t i = 0; i < dirs.size(); ++i) dirs[i]->pathIndex = static_cast<uint16_t>(i + 1);
    for (IsoNode* d : dirs) d->dirDataSize = calcDirDataSize(d);

    IsoNode* bios = findNodeByRelative(root.get(), {L"boot", L"etfsboot.com"});
    IsoNode* efi  = findNodeByRelative(root.get(), {L"boot", L"efisys.bin"});

    if (!bios && !efi) {
        die(L"Keine ISO-Bootimages in der DVD-Struktur gefunden. Erwartet wird boot\\etfsboot.com fuer BIOS oder boot\\efisys.bin fuer UEFI.");
    }

    IsoBootMode bootMode = IsoBootMode::Hybrid;
    if (bios && efi) {
        bootMode = IsoBootMode::Hybrid;
    } else if (bios) {
        bootMode = IsoBootMode::BiosOnly;
        std::wcout << L"Hinweis: boot\\efisys.bin fehlt. ISO wird nur BIOS/Legacy-bootfaehig erstellt.\n";
    } else {
        bootMode = IsoBootMode::UefiOnly;
        std::wcout << L"Hinweis: boot\\etfsboot.com fehlt. ISO wird nur UEFI-bootfaehig erstellt.\n";
    }

    std::wcout << L"ISO-Bootmodus: " << isoBootModeName(bootMode) << L"\n";

    uint32_t bootCatalogLba = 19;

    auto lPath = makePathTable(dirs, false); // temporary, LBAs not set yet but size known enough after path indexes only? extent uses lba -> size unaffected.
    auto mPath = makePathTable(dirs, true);
    uint32_t lPathSizeSectors = static_cast<uint32_t>((lPath.size() + SECTOR - 1) / SECTOR);
    uint32_t mPathSizeSectors = static_cast<uint32_t>((mPath.size() + SECTOR - 1) / SECTOR);
    uint32_t lPathLba = 20;
    uint32_t mPathLba = lPathLba + lPathSizeSectors;
    uint32_t cur = mPathLba + mPathSizeSectors;

    for (IsoNode* d : dirs) {
        d->lba = cur;
        cur += (d->dirDataSize + SECTOR - 1) / SECTOR;
    }
    for (IsoNode* f : files) {
        f->lba = cur;
        cur += static_cast<uint32_t>((f->size + SECTOR - 1) / SECTOR);
    }

    // Rebuild path tables with final directory LBAs.
    lPath = makePathTable(dirs, false);
    mPath = makePathTable(dirs, true);

    uint32_t volumeSectors = cur;

    std::ofstream out(isoPath, std::ios::binary);
    if (!out) die(L"ISO-Datei konnte nicht erstellt werden: " + isoPath);

    writeZeros(out, 16ULL * SECTOR);
    auto pvd = makePvd(root.get(), volumeSectors, static_cast<uint32_t>(lPath.size()), lPathLba, mPathLba);
    out.write(reinterpret_cast<const char*>(pvd.data()), SECTOR);
    auto br = makeBootRecord(bootCatalogLba);
    out.write(reinterpret_cast<const char*>(br.data()), SECTOR);
    auto term = makeTerminator();
    out.write(reinterpret_cast<const char*>(term.data()), SECTOR);

    auto bc = makeBootCatalog(
        bootMode,
        bios ? bios->lba : 0,
        bios ? sectors512(bios->size, 8) : 0,
        efi ? efi->lba : 0,
        efi ? sectors512(efi->size, 1) : 0);
    out.write(reinterpret_cast<const char*>(bc.data()), SECTOR);

    out.write(reinterpret_cast<const char*>(lPath.data()), lPath.size());
    padSector(out);
    out.write(reinterpret_cast<const char*>(mPath.data()), mPath.size());
    padSector(out);

    for (IsoNode* d : dirs) {
        auto dd = makeDirData(d);
        out.write(reinterpret_cast<const char*>(dd.data()), dd.size());
    }

    for (IsoNode* f : files) writeFilePadded(out, f->path);
    out.close();

    if (!exists(isoPath)) die(L"ISO wurde nicht erstellt.");
    std::wcout << L"ISO erstellt: " << isoPath << L"\n";
}

struct DeployOptions {
    std::wstring toolPath;
    std::wstring isoPath;
    std::wstring workRoot;
    std::wstring dvdDir;
    std::wstring mountDir;
    bool keepWork = false;
    bool launchCmdAfterTool = true;
    std::wstring startup = L"menu";
};

static std::wstring getExePath() {
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) die(L"Eigener EXE-Pfad konnte nicht ermittelt werden.");
        if (n < buf.size() - 1) return std::wstring(buf.data(), n);
        buf.resize(buf.size() * 2);
    }
}

static std::wstring getDirectoryOf(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    if (p == std::wstring::npos) return L".";
    return path.substr(0, p);
}

static bool startsWithInsensitive(std::wstring s, std::wstring prefix) {
    std::transform(s.begin(), s.end(), s.begin(), towlower);
    std::transform(prefix.begin(), prefix.end(), prefix.begin(), towlower);
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

static bool isProbablyWinPE() {
    wchar_t winDir[MAX_PATH]{};
    if (GetWindowsDirectoryW(winDir, MAX_PATH) > 0) {
        if (startsWithInsensitive(winDir, L"X:\\Windows")) return true;
    }
    wchar_t sysDrive[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"SystemDrive", sysDrive, MAX_PATH);
    if (n > 0 && startsWithInsensitive(sysDrive, L"X:")) return true;
    return exists(L"X:\\Windows\\System32\\winpeshl.ini");
}


static std::wstring getInstalledWindowsDir() {
    wchar_t winDir[MAX_PATH]{};
    DWORD n = GetWindowsDirectoryW(winDir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) die(L"Windows-Verzeichnis konnte nicht ermittelt werden.");

    std::wstring dir(winDir);
    while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();

    if (startsWithInsensitive(dir, L"X:\\Windows")) {
        die(L"deploy muss aus dem installierten Windows laufen; erkannt wurde Windows PE: " + dir);
    }
    if (!exists(dir + L"\\Boot")) {
        die(L"Windows-Bootordner fehlt oder ist nicht lesbar: " + dir + L"\\Boot");
    }
    return dir;
}

static std::wstring winPath(const std::wstring& windowsDir, const wchar_t* relative) {
    return windowsDir + L"\\" + relative;
}

static std::wstring defaultTempWorkRoot() {
    wchar_t tmp[MAX_PATH]{};
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    if (n == 0 || n >= MAX_PATH) return getDirectoryOf(getExePath()) + L"\\deploy-work";
    return std::wstring(tmp) + L"sectronyx_deploy_" + std::to_wstring(GetCurrentProcessId());
}

static void printDeployUsage(const wchar_t* toolVersion) {
    std::wcout <<
        L"\nSectronyx v" << (toolVersion ? toolVersion : L"0.9.7") << L" - Deploy\n\n"
        L"Verwendung:\n"
        L"  sectronyx.exe deploy\n"
        L"  sectronyx.exe deploy --out <iso-pfad>\n"
        L"  sectronyx.exe deploy --work <arbeitsordner> [--keep-work]\n"
        L"  sectronyx.exe deploy --startup menu|cmd [--no-cmd]\n\n"
        L"Standard:\n"
        L"  ISO landet neben der EXE. Arbeitsdaten liegen in %%TEMP%% und werden geloescht.\n";
}

static DeployOptions parseDeployOptions(int argc, wchar_t** argv, const wchar_t* toolVersion) {
    DeployOptions opt;
    opt.toolPath = getExePath();
    std::wstring exeDir = getDirectoryOf(opt.toolPath);
    std::wstring v = toolVersion ? toolVersion : L"0.9.7";
    for (wchar_t& ch : v) if (ch == L'.') ch = L'_';
    opt.isoPath = exeDir + L"\\sectronyx_v" + v + L".iso";
    opt.workRoot = defaultTempWorkRoot();

    for (int i = 2; i < argc; ++i) {
        std::wstring a = argv[i] ? argv[i] : L"";
        std::wstring l = a;
        std::transform(l.begin(), l.end(), l.begin(), towlower);
        auto needValue = [&](const wchar_t* name) -> std::wstring {
            if (i + 1 >= argc) die(std::wstring(L"Option erwartet einen Wert: ") + name);
            return argv[++i];
        };
        if (l == L"--help" || l == L"/help" || l == L"/?") {
            printDeployUsage(toolVersion);
            throw std::runtime_error("usage");
        } else if (l == L"--out" || l == L"/out") {
            opt.isoPath = needValue(L"--out");
        } else if (l == L"--work" || l == L"/work") {
            opt.workRoot = needValue(L"--work");
        } else if (l == L"--keep-work" || l == L"/keep-work") {
            opt.keepWork = true;
        } else if (l == L"--no-cmd" || l == L"/no-cmd") {
            opt.launchCmdAfterTool = false;
        } else if (l == L"--startup" || l == L"/startup") {
            std::wstring startupValue = needValue(L"--startup");
            std::transform(startupValue.begin(), startupValue.end(), startupValue.begin(), towlower);
            if (startupValue != L"menu" && startupValue != L"cmd") die(L"--startup erlaubt nur menu oder cmd.");
            opt.startup = startupValue;
        } else {
            die(L"Unbekannte deploy-Option: " + a);
        }
    }

    opt.dvdDir = opt.workRoot + L"\\dvd";
    opt.mountDir = opt.workRoot + L"\\wim_mount";
    return opt;
}

struct AssignedRecoveryLetter {
    int disk = -1;
    int part = -1;
    std::wstring letter;
    bool active = false;

    void assign(int d, int p, const std::wstring& l) {
        disk = d; part = p; letter = l;
        std::string letterA(1, static_cast<char>(letter[0]));
        std::string script = "select disk " + std::to_string(disk) + "\n" +
                             "select partition " + std::to_string(part) + "\n" +
                             "assign letter=" + letterA + "\n" +
                             "exit\n";
        diskpartScript(script);
        active = true;
    }

    void remove() {
        if (!active) return;
        std::string letterA(1, static_cast<char>(letter[0]));
        std::string script = "select disk " + std::to_string(disk) + "\n" +
                             "select partition " + std::to_string(part) + "\n" +
                             "remove letter=" + letterA + "\n" +
                             "exit\n";
        diskpartScript(script);
        active = false;
    }

    ~AssignedRecoveryLetter() {
        if (!active) return;
        try { remove(); } catch (...) {}
    }
};

static std::vector<std::wstring> buildWinReWimCandidates(const ReInfo& ri) {
    std::vector<std::wstring> candidates;
    auto add = [&](const std::wstring& p) {
        if (!p.empty() && std::find(candidates.begin(), candidates.end(), p) == candidates.end()) candidates.push_back(p);
    };

    add(globalRootWinReWim(ri));

    wchar_t systemDrive[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"SystemDrive", systemDrive, MAX_PATH);
    std::wstring drive = (n > 0 && n < MAX_PATH) ? std::wstring(systemDrive) : L"C:";
    add(drive + L"\\Recovery\\WindowsRE\\winre.wim");
    add(drive + L"\\Windows\\System32\\Recovery\\winre.wim");
    add(drive + L"\\Windows\\System32\\Recovery\\Winre.wim");

    std::wstring windowsDir;
    try { windowsDir = getInstalledWindowsDir(); } catch (...) { windowsDir.clear(); }
    if (!windowsDir.empty()) {
        add(windowsDir + L"\\System32\\Recovery\\winre.wim");
        add(windowsDir + L"\\System32\\Recovery\\Winre.wim");
    }

    return candidates;
}

static bool copyWinReWimDirect(const ReInfo& ri, const std::wstring& dst, std::wstring* report) {
    std::vector<std::wstring> candidates = buildWinReWimCandidates(ri);
    std::wstringstream log;
    log << L"Direkte WinRE-Suche:\n";
    for (const std::wstring& src : candidates) {
        log << L"  pruefe: " << src << L"\n";
        std::wstring err;
        if (tryCopyFileStrict(src, dst, &err)) {
            log << L"  verwendet: " << src << L"\n";
            if (report) *report = log.str();
            return true;
        }
        log << L"  nicht nutzbar: " << err << L"\n";
    }
    if (report) *report = log.str();
    return false;
}

static void copyWinReWimViaDiskpartFallback(const ReInfo& ri, const std::wstring& dst) {
    AssignedRecoveryLetter recLetter;
    std::wstring letter = findFreeMountLetter();
    std::wcout << L"Direkter Zugriff nicht moeglich. Versuche kontrollierten DiskPart-Fallback mit Laufwerk " << letter << L":\\ ...\n";
    recLetter.assign(ri.disk, ri.part, letter);

    std::wstring sourceWim = letter + L":\\" + ri.rel + L"\\winre.wim";
    copyFileStrict(sourceWim, dst);
    recLetter.remove();
}

static void copyWinReWimRobust(const ReInfo& ri, const std::wstring& dst) {
    std::wstring directReport;
    if (copyWinReWimDirect(ri, dst, &directReport)) {
        std::wcout << directReport;
        return;
    }

    std::wcout << directReport;
    try {
        copyWinReWimViaDiskpartFallback(ri, dst);
        return;
    } catch (...) {
        std::wcerr << L"\n[FEHLER] Aktion fehlgeschlagen.\n"
                   << L"Ursache: winre.wim konnte weder direkt noch per DiskPart-Fallback kopiert werden.\n"
                   << L"Empfehlung: Tool als Administrator starten, reagentc /info pruefen oder WinRE aktivieren.\n";
        throw;
    }
}


struct BootAssetSearchResult {
    std::wstring source;
    std::wstring label;
};

static bool addUniquePath(std::vector<std::wstring>& paths, const std::wstring& p) {
    if (p.empty()) return false;
    if (std::find(paths.begin(), paths.end(), p) != paths.end()) return false;
    paths.push_back(p);
    return true;
}

static std::wstring findFirstExisting(const std::vector<std::wstring>& candidates) {
    for (const std::wstring& p : candidates) {
        if (exists(p)) return p;
    }
    return L"";
}

static std::wstring findBootFileRecursive(const std::wstring& windowsDir, const std::vector<std::wstring>& roots, const std::wstring& pattern) {
    for (const std::wstring& relRoot : roots) {
        std::wstring root = winPath(windowsDir, relRoot.c_str());
        if (!isDir(root)) continue;
        std::wstring found = findFirstRecursive(root, pattern);
        if (!found.empty()) return found;
    }
    return L"";
}

static BootAssetSearchResult findBootAsset(
    const std::wstring& windowsDir,
    const std::wstring& name,
    const std::vector<std::wstring>& relativeCandidates,
    const std::vector<std::wstring>& recursiveRoots,
    const std::wstring& recursivePattern,
    bool required) {

    std::vector<std::wstring> candidates;
    for (const std::wstring& rel : relativeCandidates) {
        addUniquePath(candidates, winPath(windowsDir, rel.c_str()));
    }

    std::wstring found = findFirstExisting(candidates);
    if (found.empty() && !recursivePattern.empty()) {
        found = findBootFileRecursive(windowsDir, recursiveRoots, recursivePattern);
    }

    if (!found.empty()) {
        std::wcout << L"  " << name << L": " << found << L"\n";
        return {found, name};
    }

    if (required) {
        std::wstringstream msg;
        msg << L"Bootdatei nicht gefunden: " << name << L"\n"
            << L"Gepruefte Standardpfade:\n";
        for (const std::wstring& p : candidates) msg << L"  " << p << L"\n";
        if (!recursivePattern.empty()) {
            msg << L"Rekursive Suche: ";
            for (size_t i = 0; i < recursiveRoots.size(); ++i) {
                if (i) msg << L", ";
                msg << winPath(windowsDir, recursiveRoots[i].c_str());
            }
            msg << L" nach " << recursivePattern;
        }
        die(msg.str());
    }

    std::wcout << L"  " << name << L": nicht verfuegbar, optionaler Teil wird ausgelassen.\n";
    return {L"", name};
}

static void copyBootAssetRequired(
    const std::wstring& windowsDir,
    const std::wstring& name,
    const std::vector<std::wstring>& relativeCandidates,
    const std::vector<std::wstring>& recursiveRoots,
    const std::wstring& recursivePattern,
    const std::wstring& dst) {

    BootAssetSearchResult r = findBootAsset(windowsDir, name, relativeCandidates, recursiveRoots, recursivePattern, true);
    copyFileStrict(r.source, dst);
}

static bool copyBootAssetOptional(
    const std::wstring& windowsDir,
    const std::wstring& name,
    const std::vector<std::wstring>& relativeCandidates,
    const std::vector<std::wstring>& recursiveRoots,
    const std::wstring& recursivePattern,
    const std::wstring& dst) {

    BootAssetSearchResult r = findBootAsset(windowsDir, name, relativeCandidates, recursiveRoots, recursivePattern, false);
    if (r.source.empty()) return false;
    copyFileStrict(r.source, dst);
    return true;
}

static void buildDvdStructure(const DeployOptions& opt) {
    if (!exists(opt.toolPath)) die(L"Programmdatei fehlt: " + opt.toolPath);

    std::wcout << L"Raeume alte Arbeitsdaten auf...\n";
    runDism(L"/English /Cleanup-Wim", false);
    removeTree(opt.mountDir);
    removeTree(opt.dvdDir);
    DeleteFileW(opt.isoPath.c_str());

    ensureDir(opt.dvdDir + L"\\sources");
    ensureDir(opt.dvdDir + L"\\boot");
    ensureDir(opt.dvdDir + L"\\EFI\\Boot");
    ensureDir(opt.dvdDir + L"\\EFI\\Microsoft\\Boot");
    ensureDir(opt.mountDir);

    ReInfo ri = getWinReInfo();
    std::wcout << L"Windows RE: disk " << ri.disk << L", partition " << ri.part << L", rel " << ri.rel.c_str() << L"\n";

    copyWinReWimRobust(ri, opt.dvdDir + L"\\sources\\boot.wim");

    std::wstring windowsDir = getInstalledWindowsDir();
    std::wcout << L"Kopiere Bootdateien aus dem installierten Windows: " << windowsDir << L"\n";

    const std::vector<std::wstring> bootRoots = { L"Boot", L"Boot\\DVD", L"Boot\\DVD\\PCAT", L"Boot\\PCAT" };
    const std::vector<std::wstring> efiRoots  = { L"Boot", L"Boot\\DVD", L"Boot\\DVD\\EFI", L"Boot\\EFI" };

    copyBootAssetRequired(
        windowsDir,
        L"boot.sdi",
        { L"Boot\\DVD\\PCAT\\boot.sdi", L"Boot\\PCAT\\boot.sdi", L"Boot\\boot.sdi" },
        bootRoots,
        L"boot.sdi",
        opt.dvdDir + L"\\boot\\boot.sdi");

    const bool biosBootMgrOk = copyBootAssetOptional(
        windowsDir,
        L"BIOS bootmgr",
        { L"Boot\\PCAT\\bootmgr", L"Boot\\bootmgr" },
        bootRoots,
        L"bootmgr",
        opt.dvdDir + L"\\bootmgr");

    const bool biosBcdOk = copyBootAssetOptional(
        windowsDir,
        L"BIOS-BCD",
        { L"Boot\\DVD\\PCAT\\BCD", L"Boot\\PCAT\\BCD" },
        { L"Boot\\DVD\\PCAT", L"Boot\\PCAT" },
        L"BCD",
        opt.dvdDir + L"\\boot\\BCD");

    const bool biosEtfsOk = copyBootAssetOptional(
        windowsDir,
        L"etfsboot.com",
        { L"Boot\\DVD\\PCAT\\etfsboot.com", L"Boot\\PCAT\\etfsboot.com", L"Boot\\etfsboot.com" },
        bootRoots,
        L"etfsboot.com",
        opt.dvdDir + L"\\boot\\etfsboot.com");

    bool biosOk = biosBootMgrOk && biosBcdOk && biosEtfsOk;

    copyDirectoryRecursive(winPath(windowsDir, L"Boot\\Fonts"), opt.dvdDir + L"\\boot\\Fonts");
    copyDirectoryRecursive(winPath(windowsDir, L"Boot\\Fonts"), opt.dvdDir + L"\\EFI\\Microsoft\\Boot\\Fonts");

    bool efiOk = true;
    efiOk = copyBootAssetOptional(
        windowsDir,
        L"UEFI bootx64.efi",
        { L"Boot\\EFI\\bootmgfw.efi", L"Boot\\EFI\\bootx64.efi" },
        efiRoots,
        L"bootmgfw.efi",
        opt.dvdDir + L"\\EFI\\Boot\\bootx64.efi") && efiOk;

    efiOk = copyBootAssetOptional(
        windowsDir,
        L"UEFI bootmgr.efi",
        { L"Boot\\EFI\\bootmgr.efi" },
        efiRoots,
        L"bootmgr.efi",
        opt.dvdDir + L"\\bootmgr.efi") && efiOk;

    efiOk = copyBootAssetOptional(
        windowsDir,
        L"UEFI-BCD",
        { L"Boot\\DVD\\EFI\\BCD", L"Boot\\EFI\\BCD" },
        { L"Boot\\DVD\\EFI", L"Boot\\EFI" },
        L"BCD",
        opt.dvdDir + L"\\EFI\\Microsoft\\Boot\\BCD") && efiOk;

    efiOk = copyBootAssetOptional(
        windowsDir,
        L"efisys.bin",
        { L"Boot\\DVD\\EFI\\efisys.bin", L"Boot\\DVD\\EFI\\efisys_noprompt.bin", L"Boot\\EFI\\efisys.bin", L"Boot\\EFI\\efisys_noprompt.bin" },
        efiRoots,
        L"efisys*.bin",
        opt.dvdDir + L"\\boot\\efisys.bin") && efiOk;

    if (!biosOk) {
        DeleteFileW((opt.dvdDir + L"\\bootmgr").c_str());
        DeleteFileW((opt.dvdDir + L"\\boot\\BCD").c_str());
        DeleteFileW((opt.dvdDir + L"\\boot\\etfsboot.com").c_str());
        std::wcout << L"Hinweis: BIOS/Legacy-Bootdateien sind nicht vollstaendig vorhanden. BIOS-Boot wird ausgelassen.\n";
    }

    if (!efiOk) {
        DeleteFileW((opt.dvdDir + L"\\EFI\\Boot\\bootx64.efi").c_str());
        DeleteFileW((opt.dvdDir + L"\\bootmgr.efi").c_str());
        DeleteFileW((opt.dvdDir + L"\\EFI\\Microsoft\\Boot\\BCD").c_str());
        DeleteFileW((opt.dvdDir + L"\\boot\\efisys.bin").c_str());
        std::wcout << L"Hinweis: UEFI-Bootdateien sind nicht vollstaendig vorhanden. UEFI-Boot wird ausgelassen.\n";
    }

    if (!biosOk && !efiOk) {
        die(L"Keine vollstaendige ISO-Bootvariante verfuegbar. Fuer BIOS werden bootmgr, BCD und etfsboot.com benoetigt; fuer UEFI bootx64.efi, bootmgr.efi, BCD und efisys.bin.");
    }

    std::wcout << L"Mount boot.wim...\n";
    int rc = runDism(L"/English /Mount-Wim /WimFile:" + quote(opt.dvdDir + L"\\sources\\boot.wim") + L" /Index:1 /MountDir:" + quote(opt.mountDir));
    if (rc != 0) die(L"DISM Mount-Wim fehlgeschlagen.");

    bool mounted = true;
    try {
        ensureDir(opt.mountDir + L"\\Tools");
        copyFileStrict(opt.toolPath, opt.mountDir + L"\\Tools\\sectronyx.exe");

        std::string winpeshl = "[LaunchApps]\r\n";
        if (opt.startup == L"cmd") {
            winpeshl += "X:\\Windows\\System32\\cmd.exe\r\n";
        } else {
            winpeshl += "X:\\Tools\\sectronyx.exe,menu\r\n";
            if (opt.launchCmdAfterTool) winpeshl += "X:\\Windows\\System32\\cmd.exe\r\n";
        }
        writeTextFileAnsi(opt.mountDir + L"\\Windows\\System32\\Winpeshl.ini", winpeshl);

        std::wcout << L"Commit boot.wim...\n";
        rc = runDism(L"/English /Unmount-Wim /MountDir:" + quote(opt.mountDir) + L" /Commit");
        mounted = false;
        if (rc != 0) die(L"DISM Unmount-Wim /Commit fehlgeschlagen.");
    } catch (...) {
        if (mounted) runDism(L"/English /Unmount-Wim /MountDir:" + quote(opt.mountDir) + L" /Discard", false);
        throw;
    }

    removeTree(opt.mountDir);
}

} // namespace DeployIso

int RunDeployCommand(int argc, wchar_t** argv, const wchar_t* toolVersion) {
    using namespace DeployIso;
    try {
        if (isProbablyWinPE()) die(L"deploy muss unter dem installierten Windows laufen, nicht in Windows PE.");
        if (!isRunningAsAdmin()) die(L"Bitte als Administrator starten.");
        DeployOptions opt = parseDeployOptions(argc, argv, toolVersion);

        std::wcout << L"\nISO-Erstellung wird vorbereitet:\n"
                   << L"  ISO-Ziel      : " << opt.isoPath << L"\n"
                   << L"  Arbeitsordner : " << opt.workRoot << L"\n"
                   << L"  Programm      : " << opt.toolPath << L"\n\n";

        buildDvdStructure(opt);
        createIso(opt.dvdDir, opt.isoPath);

        if (!opt.keepWork) {
            removeTree(opt.workRoot);
        } else {
            std::wcout << L"Arbeitsordner behalten: " << opt.workRoot << L"\n";
        }

        std::wcout << L"\nFertig. ISO: " << opt.isoPath << L"\n";
        return 0;
    } catch (const std::runtime_error& e) {
        if (std::string(e.what()) == "usage") return 0;
        std::wcerr << L"\nVorgang abgebrochen. Fuehre DISM Cleanup aus.\n";
        if (std::string(e.what()) != "fatal") {
            std::wcerr << L"Interner Fehler: " << e.what() << L"\n";
        }
        try { DeployIso::runDism(L"/English /Cleanup-Wim", false); } catch (...) {}
        return 1;
    } catch (const std::exception& e) {
        std::wcerr << L"\nVorgang abgebrochen. Fuehre DISM Cleanup aus.\n";
        std::wcerr << L"Interner Fehler: " << e.what() << L"\n";
        try { DeployIso::runDism(L"/English /Cleanup-Wim", false); } catch (...) {}
        return 1;
    } catch (...) {
        std::wcerr << L"\nVorgang abgebrochen. Fuehre DISM Cleanup aus.\n";
        std::wcerr << L"Interner Fehler: unbekannte Exception.\n";
        try { DeployIso::runDism(L"/English /Cleanup-Wim", false); } catch (...) {}
        return 1;
    }
}
