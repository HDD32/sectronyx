#pragma once
// Implementation header for the Sectronyx single-pass application translation unit.

static void PrintLastError(const wchar_t* what, DWORD err) {
    LPWSTR msg = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, err, 0, reinterpret_cast<LPWSTR>(&msg), 0, nullptr);

    std::wstring line = L"[ERROR] ";
    line += what;
    line += L". Code=" + std::to_wstring(err);

    std::wcerr << line;
    if (msg) {
        std::wcerr << L" - " << msg;
        line += L" - ";
        line += msg;
        LocalFree(msg);
    } else {
        std::wcerr << L"\n";
    }
    LogLine(line);
}

static void Step(const wchar_t* text) {
    std::wcout << L"\n";
    WriteColor(L"[STATUS] ", ConsoleColor::StatusTag);
    WriteColorLine(text, ConsoleColor::Info);
    LogLine(std::wstring(L"STEP: ") + text);
}

static bool IsElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    Handle ht(token);

    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    if (!GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size)) return false;
    return elevation.TokenIsElevated != 0;
}

static std::wstring PhysicalDrivePath(int index) {
    return L"\\\\.\\PhysicalDrive" + std::to_wstring(index);
}

static Handle OpenPhysicalDriveAccess(int index, DWORD access, DWORD flags = FILE_ATTRIBUTE_NORMAL) {
    DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    std::wstring path = PhysicalDrivePath(index);
    return Handle(CreateFileW(path.c_str(), access, share, nullptr, OPEN_EXISTING, flags, nullptr));
}

static Handle OpenPhysicalDrive(int index, bool write) {
    DWORD access = GENERIC_READ | (write ? GENERIC_WRITE : 0);
    return OpenPhysicalDriveAccess(index, access, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN);
}

static bool GetDiskLength(HANDLE disk, uint64_t& bytes) {
    GET_LENGTH_INFORMATION len{};
    DWORD ret = 0;
    if (!DeviceIoControl(disk, IOCTL_DISK_GET_LENGTH_INFO, nullptr, 0, &len, sizeof(len), &ret, nullptr)) {
        return false;
    }
    bytes = static_cast<uint64_t>(len.Length.QuadPart);
    return true;
}

static bool SetFilePointer64(HANDLE h, uint64_t offset) {
    LARGE_INTEGER li{};
    li.QuadPart = static_cast<LONGLONG>(offset);
    return SetFilePointerEx(h, li, nullptr, FILE_BEGIN) != FALSE;
}

static bool ReliableReadExactAt(HANDLE h, uint64_t offset, uint8_t* buffer, DWORD bytes, const wchar_t* label) {
    DWORD total = 0;
    const int maxRetries = 3;

    while (total < bytes) {
        DWORD remaining = bytes - total;
        bool success = false;
        DWORD lastErr = ERROR_SUCCESS;

        for (int attempt = 1; attempt <= maxRetries; ++attempt) {
            if (!SetFilePointer64(h, offset + total)) {
                PrintLastError(L"SetFilePointerEx before read failed");
                return false;
            }

            DWORD got = 0;
            if (ReadFile(h, buffer + total, remaining, &got, nullptr) && got > 0) {
                total += got;
                success = true;
                break;
            }

            lastErr = GetLastError();
            if (lastErr == ERROR_SUCCESS) lastErr = ERROR_HANDLE_EOF;
            Sleep(150 * attempt);
        }

        if (!success) {
            std::wcout << L"\n";
            std::wcerr << L"[READ ERROR] " << label << L" at byte offset "
                       << static_cast<unsigned long long>(offset + total)
                       << L" after " << maxRetries << L" retries.\n";
            PrintLastError(L"ReadFile failed", lastErr);
            return false;
        }
    }

    return true;
}

static bool FlushFileBuffersChecked(HANDLE h, const wchar_t* label) {
    if (!FlushFileBuffers(h)) {
        PrintLastError(label);
        return false;
    }
    return true;
}

static std::wstring FormatSize(uint64_t bytes) {
    wchar_t buf[128]{};
    double gib = static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0);
    swprintf_s(buf, L"%.2f GiB (%llu MiB)", gib, static_cast<unsigned long long>(bytes / MiB));
    return buf;
}

static std::wstring FormatTime(uint64_t seconds) {
    uint64_t h = seconds / 3600;
    uint64_t m = (seconds % 3600) / 60;
    uint64_t s = seconds % 60;

    wchar_t buf[64]{};
    if (h > 0) swprintf_s(buf, L"%lluh %02llum %02llus", h, m, s);
    else if (m > 0) swprintf_s(buf, L"%llum %02llus", m, s);
    else swprintf_s(buf, L"%llus", s);
    return buf;
}

static void PrintProgress(uint64_t done, uint64_t total, std::chrono::steady_clock::time_point start, bool force = false) {
    static auto last = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    auto msSinceLast = std::chrono::duration_cast<std::chrono::milliseconds>(now - last).count();

    if (!force && msSinceLast < 250 && done < total) return;
    last = now;

    double pct = total ? (100.0 * static_cast<double>(done) / static_cast<double>(total)) : 100.0;
    double elapsed = std::max(0.001, std::chrono::duration<double>(now - start).count());
    double mibDone = static_cast<double>(done) / static_cast<double>(MiB);
    double speed = mibDone / elapsed;

    uint64_t etaSec = 0;
    if (speed > 0.01 && total > done) {
        double remainingMiB = static_cast<double>(total - done) / static_cast<double>(MiB);
        etaSec = static_cast<uint64_t>(remainingMiB / speed);
    }

    const int width = 30;
    int filled = total ? static_cast<int>((done * width) / total) : width;
    if (filled > width) filled = width;

    if (force && done == 0) last = now;

    std::wcout << L"\r";
    WriteColor(L"[", ConsoleColor::Muted);
    SetColor(ConsoleColor::ProgressDone);
    for (int i = 0; i < filled; ++i) std::wcout << L'#';
    SetColor(ConsoleColor::ProgressTodo);
    for (int i = filled; i < width; ++i) std::wcout << L'.';
    SetColor(ConsoleColor::Default);
    WriteColor(L"] ", ConsoleColor::Muted);
    WriteColor(L"STATUS ", ConsoleColor::Info);
    std::wcout << std::fixed << std::setprecision(1) << pct << L"%  "
               << (done / MiB) << L"/" << (total / MiB) << L" MiB  ";
    WriteColor(L"Speed ", ConsoleColor::Muted);
    std::wcout << std::setprecision(1) << speed << L" MiB/s  ";
    WriteColor(L"ETA ", ConsoleColor::Muted);
    std::wcout << FormatTime(etaSec) << L"     " << std::flush;
}

static bool AskYesNo(const std::wstring& question) {
    if (g_assumeYes) {
        std::wcout << L"\n" << question << L"\nAutomatisch bestaetigt durch --yes.\n";
        LogLine(L"Automatisch bestaetigt: " + question);
        return true;
    }

    std::wcout << L"\n" << question << L"\nTippe JA und druecke ENTER: " << std::flush;

    std::wstring answer;
    std::getline(std::wcin, answer);
    std::transform(answer.begin(), answer.end(), answer.begin(), towlower);

    return answer == L"ja" || answer == L"j" || answer == L"yes" || answer == L"y";
}


static std::wstring TrimCopy(std::wstring value) {
    while (!value.empty() && iswspace(value.front())) value.erase(value.begin());
    while (!value.empty() && iswspace(value.back())) value.pop_back();
    return value;
}

static bool AskDeleteConfirmation(const std::wstring& targetLabel) {
    const std::wstring expected = L"WIPE " + targetLabel;

    std::wstring normalizedConfirm = TrimCopy(g_confirmWipeTarget);
    std::transform(normalizedConfirm.begin(), normalizedConfirm.end(), normalizedConfirm.begin(), towupper);
    if (!normalizedConfirm.empty()) {
        if (normalizedConfirm == targetLabel || normalizedConfirm == expected) {
            std::wcout << L"\nRestore-Loeschbestaetigung per --confirm-wipe akzeptiert: " << expected << L"\n";
            LogLine(L"Restore-Loeschbestaetigung per --confirm-wipe: " + targetLabel);
            return true;
        }
        std::wcerr << L"[ABBRUCH] --confirm-wipe passt nicht zum Ziel. Erwartet: " << expected << L"\n";
        LogLine(L"Restore abgebrochen: falsches --confirm-wipe fuer " + targetLabel);
        return false;
    }

    if (g_assumeYes) {
        std::wcerr << L"\n[ABBRUCH] --yes reicht fuer Restore nicht mehr aus.\n";
        std::wcerr << L"Restore braucht eine zielgenaue Bestaetigung: --confirm-wipe \"" << expected << L"\"\n";
        LogLine(L"Restore abgebrochen: --yes ohne --confirm-wipe fuer " + targetLabel);
        return false;
    }

    std::wcout << L"\n";
    WriteColorLine(L"[KRITISCH] Der ausgewaehlte Datentraeger wird vollstaendig ueberschrieben.", ConsoleColor::Error);
    std::wcout << L"Ziel: " << targetLabel << L"\n";
    WriteColorLine(L"Alle vorhandenen Daten gehen unwiederbringlich verloren.", ConsoleColor::Error);

    if (!AskYesNo(L"Restore wirklich vorbereiten?")) {
        LogLine(L"Restore durch erste Sicherheitsabfrage abgebrochen: " + targetLabel);
        return false;
    }

    std::wcout << L"\nLetzte Sicherheitsabfrage.\n"
               << L"Tippe exakt: " << expected << L"\n> " << std::flush;

    std::wstring answer;
    std::getline(std::wcin, answer);
    answer = TrimCopy(answer);
    std::transform(answer.begin(), answer.end(), answer.begin(), towupper);

    if (answer != expected) {
        LogLine(L"Restore durch zweite Sicherheitsabfrage abgebrochen: " + targetLabel);
        return false;
    }

    LogLine(L"Restore-Loeschbestaetigung erhalten: " + targetLabel);
    return true;
}


static bool CreateVirtualDiskFile(const std::wstring& path, uint64_t sizeBytes, bool vhdx, uint32_t logicalSectorSize, HANDLE& outHandle) {
    if (!vhdx) {
        std::wcerr << L"[FEHLER] VHD wird nicht mehr unterstuetzt. Bitte .vhdx verwenden.\n";
        return false;
    }

    VIRTUAL_STORAGE_TYPE storage{};
    storage.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_VHDX;
    storage.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT;

    // Version 1 ist fuer WinPE deutlich unproblematischer als Version 2.
    // Version 2 kann in reduzierten WinPE-Umgebungen mit ERROR_INVALID_PARAMETER / Code 87 scheitern.
    CREATE_VIRTUAL_DISK_PARAMETERS params{};
    params.Version = CREATE_VIRTUAL_DISK_VERSION_1;
    params.Version1.MaximumSize = sizeBytes;
    params.Version1.BlockSizeInBytes = CREATE_VIRTUAL_DISK_PARAMETERS_DEFAULT_BLOCK_SIZE;
    if (logicalSectorSize != 512 && logicalSectorSize != 4096) {
        std::wcerr << L"[FEHLER] Ungueltige logische Sektorgroesse fuer VHDX: " << logicalSectorSize << L" Bytes.\n";
        return false;
    }
    params.Version1.SectorSizeInBytes = logicalSectorSize;
    params.Version1.ParentPath = nullptr;
    params.Version1.SourcePath = nullptr;

    CREATE_VIRTUAL_DISK_FLAG flags = CREATE_VIRTUAL_DISK_FLAG_NONE;

    DWORD rc = CreateVirtualDisk(&storage, path.c_str(), VIRTUAL_DISK_ACCESS_ALL,
                                 nullptr, flags, 0, &params, nullptr, &outHandle);
    if (rc != ERROR_SUCCESS) {
        PrintLastError(L"CreateVirtualDisk failed", rc);
        return false;
    }
    return true;
}

static bool AttachVirtualDiskFile(HANDLE vdisk, bool readOnly, bool noDriveLetter = true, bool permanentLifetime = false) {
    ATTACH_VIRTUAL_DISK_PARAMETERS params{};
    params.Version = ATTACH_VIRTUAL_DISK_VERSION_1;

    ATTACH_VIRTUAL_DISK_FLAG flags = noDriveLetter ? ATTACH_VIRTUAL_DISK_FLAG_NO_DRIVE_LETTER : ATTACH_VIRTUAL_DISK_FLAG_NONE;
    if (readOnly) flags = static_cast<ATTACH_VIRTUAL_DISK_FLAG>(flags | ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY);
    if (permanentLifetime) flags = static_cast<ATTACH_VIRTUAL_DISK_FLAG>(flags | ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME);

    DWORD rc = AttachVirtualDisk(vdisk, nullptr, flags, 0, &params, nullptr);
    if (rc != ERROR_SUCCESS) {
        PrintLastError(L"AttachVirtualDisk failed", rc);
        return false;
    }
    return true;
}

static bool GetAttachedVirtualDiskPhysicalPath(HANDLE vdisk, std::wstring& physicalPath) {
    DWORD chars = 0;
    DWORD rc = GetVirtualDiskPhysicalPath(vdisk, &chars, nullptr);
    if (rc != ERROR_INSUFFICIENT_BUFFER || chars == 0) {
        PrintLastError(L"GetVirtualDiskPhysicalPath size failed", rc);
        return false;
    }

    std::vector<wchar_t> buffer(chars + 1);
    rc = GetVirtualDiskPhysicalPath(vdisk, &chars, buffer.data());
    if (rc != ERROR_SUCCESS) {
        PrintLastError(L"GetVirtualDiskPhysicalPath failed", rc);
        return false;
    }

    physicalPath.assign(buffer.data());
    return true;
}

static Handle OpenVirtualDiskImage(const std::wstring& path, bool write) {
    VIRTUAL_STORAGE_TYPE storage{};
    storage.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN;
    storage.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_UNKNOWN;

    OPEN_VIRTUAL_DISK_PARAMETERS params{};
    params.Version = OPEN_VIRTUAL_DISK_VERSION_1;

    std::vector<VIRTUAL_DISK_ACCESS_MASK> attempts;

    if (write) {
        attempts.push_back(VIRTUAL_DISK_ACCESS_ALL);
    } else {
        // Manche WinPE-Umgebungen reagieren auf minimale Rechte mit ERROR_ACCESS_DENIED.
        // Darum mehrere sinnvolle Varianten versuchen.
        attempts.push_back(static_cast<VIRTUAL_DISK_ACCESS_MASK>(
            VIRTUAL_DISK_ACCESS_ATTACH_RO |
            VIRTUAL_DISK_ACCESS_GET_INFO |
            VIRTUAL_DISK_ACCESS_DETACH));

        attempts.push_back(static_cast<VIRTUAL_DISK_ACCESS_MASK>(
            VIRTUAL_DISK_ACCESS_ATTACH_RO |
            VIRTUAL_DISK_ACCESS_GET_INFO));

        attempts.push_back(VIRTUAL_DISK_ACCESS_ALL);
    }

    DWORD lastRc = ERROR_SUCCESS;

    for (auto access : attempts) {
        HANDLE h = INVALID_HANDLE_VALUE;
        DWORD rc = OpenVirtualDisk(&storage, path.c_str(), access, OPEN_VIRTUAL_DISK_FLAG_NONE, &params, &h);
        if (rc == ERROR_SUCCESS) {
            return Handle(h);
        }
        lastRc = rc;
    }

    PrintLastError(L"OpenVirtualDisk failed", lastRc);
    return Handle();
}

