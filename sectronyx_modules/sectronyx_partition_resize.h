#pragma once
// Implementation header for the Sectronyx single-pass application translation unit.

struct LastPartitionInfo {
    DWORD partitionNumber = 0;
    uint64_t start = 0;
    uint64_t length = 0;
    uint64_t freeAfter = 0;
    bool extendableType = false;
    std::wstring typeName;
};

static bool IsBasicDataGuid(const GUID& g) {
    static const GUID basicData = {0xebd0a0a2, 0xb9e5, 0x4433, {0x87, 0xc0, 0x68, 0xb6, 0xb7, 0x26, 0x99, 0xc7}};
    return IsEqualGUID(g, basicData);
}

static bool IsRecoveryGuid(const GUID& g) {
    static const GUID recovery = {0xde94bba4, 0x06d1, 0x4d40, {0xa1, 0x6a, 0xbf, 0xd5, 0x01, 0x79, 0xd6, 0xac}};
    return IsEqualGUID(g, recovery);
}

static std::wstring PartitionTypeName(const DRIVE_LAYOUT_INFORMATION_EX* layout, const PARTITION_INFORMATION_EX& p, bool& extendable) {
    extendable = false;
    if (layout->PartitionStyle == PARTITION_STYLE_GPT) {
        if (IsBasicDataGuid(p.Gpt.PartitionType)) {
            extendable = true;
            return L"GPT Basic Data";
        }
        if (IsRecoveryGuid(p.Gpt.PartitionType)) return L"GPT Recovery";
        return L"GPT Non-Basic";
    }
    if (layout->PartitionStyle == PARTITION_STYLE_MBR) {
        BYTE t = p.Mbr.PartitionType;
        if (t == 0x07) {
            extendable = true;
            return L"MBR NTFS/exFAT/IFS";
        }
        wchar_t buf[64]{};
        swprintf_s(buf, L"MBR type 0x%02X", t);
        return buf;
    }
    return L"RAW/unknown";
};

static bool FindLastPartitionWithFreeSpace(HANDLE disk, uint64_t diskSize, LastPartitionInfo& info) {
    DWORD bytes = 1024 * 1024;
    std::vector<BYTE> buffer(bytes);
    DWORD ret = 0;

    while (!DeviceIoControl(disk, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, nullptr, 0, buffer.data(), bytes, &ret, nullptr)) {
        DWORD err = GetLastError();
        if (err != ERROR_INSUFFICIENT_BUFFER && err != ERROR_MORE_DATA) {
            PrintLastError(L"IOCTL_DISK_GET_DRIVE_LAYOUT_EX failed", err);
            return false;
        }
        bytes *= 2;
        buffer.resize(bytes);
        if (bytes > 16 * 1024 * 1024) return false;
    }

    auto* layout = reinterpret_cast<DRIVE_LAYOUT_INFORMATION_EX*>(buffer.data());
    bool found = false;
    uint64_t lastEnd = 0;
    PARTITION_INFORMATION_EX last{};

    for (DWORD i = 0; i < layout->PartitionCount; ++i) {
        const auto& p = layout->PartitionEntry[i];
        if (p.PartitionLength.QuadPart <= 0 || p.PartitionNumber == 0) continue;
        uint64_t start = static_cast<uint64_t>(p.StartingOffset.QuadPart);
        uint64_t len = static_cast<uint64_t>(p.PartitionLength.QuadPart);
        uint64_t end = start + len;
        if (!found || end > lastEnd) {
            found = true;
            lastEnd = end;
            last = p;
        }
    }

    if (!found || lastEnd >= diskSize) return false;
    info.partitionNumber = last.PartitionNumber;
    info.start = static_cast<uint64_t>(last.StartingOffset.QuadPart);
    info.length = static_cast<uint64_t>(last.PartitionLength.QuadPart);
    info.freeAfter = diskSize - lastEnd;
    info.typeName = PartitionTypeName(layout, last, info.extendableType);
    return info.freeAfter > MiB;
}

static bool RunDiskpartScript(const std::wstring& script) {
    wchar_t tempPath[MAX_PATH]{};
    if (!GetTempPathW(ARRAYSIZE(tempPath), tempPath)) {
        PrintLastError(L"GetTempPathW failed");
        return false;
    }

    wchar_t tempFile[MAX_PATH]{};
    if (!GetTempFileNameW(tempPath, L"dvp", 0, tempFile)) {
        PrintLastError(L"GetTempFileNameW failed");
        return false;
    }

    {
        FILE* fp = nullptr;
        if (_wfopen_s(&fp, tempFile, L"w, ccs=UTF-8") != 0 || !fp) {
            std::wcerr << L"[ERROR] Could not write diskpart script.\n";
            DeleteFileW(tempFile);
            return false;
        }
        fputws(script.c_str(), fp);
        fclose(fp);
    }

    std::wstring cmd = L"diskpart.exe /s \"" + std::wstring(tempFile) + L"\"";
    STARTUPINFOW si{};
    PROCESS_INFORMATION pi{};
    si.cb = sizeof(si);

    std::vector<wchar_t> cmdline(cmd.begin(), cmd.end());
    cmdline.push_back(0);

    if (!CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        PrintLastError(L"CreateProcessW diskpart failed");
        DeleteFileW(tempFile);
        return false;
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    DeleteFileW(tempFile);

    if (exitCode != 0) {
        std::wcerr << L"[ERROR] diskpart failed with exit code " << exitCode << L".\n";
        return false;
    }
    return true;
}

static bool ResizeLastPartitionOnDisk(int diskIndex) {
    Step(L"Preparing explicit resize operation");
    PrintDiskInfo(diskIndex, L"Target");

    Handle disk = OpenPhysicalDrive(diskIndex, true);
    if (!disk.valid()) {
        PrintLastError(L"Could not open disk for resize");
        return false;
    }

    uint64_t diskSize = 0;
    if (!GetDiskLength(disk.h, diskSize)) {
        PrintLastError(L"Could not read disk size");
        return false;
    }

    LastPartitionInfo lp{};
    if (!FindLastPartitionWithFreeSpace(disk.h, diskSize, lp)) {
        std::wcerr << L"[ABORT] No extendable last partition with free trailing space found.\n";
        return false;
    }

    std::wcout << L"Last partition : " << lp.partitionNumber << L"\n";
    std::wcout << L"Partition type : " << lp.typeName << L"\n";
    std::wcout << L"Partition size : " << FormatSize(lp.length) << L"\n";
    std::wcout << L"Free after     : " << FormatSize(lp.freeAfter) << L"\n";

    if (!lp.extendableType) {
        std::wcerr << L"[ABORT] Last partition is not a normal data partition. Refusing to extend it.\n";
        std::wcerr << L"        This prevents accidentally extending EFI/MSR/Recovery partitions.\n";
        return false;
    }

    std::wcout << L"\nWARNUNG: Diese Funktion fuehrt DISKPART EXTEND auf der letzten Partition aus.\n";
    std::wcout << L"Only continue if this is the restored Windows/data partition you want to grow.\n";

    if (!AskYesNo(L"Letzte Partition auf den freien Platz am Ende erweitern?")) {
        std::wcout << L"Aborted by user.\n";
        return false;
    }

    std::wstring script = L"select disk " + std::to_wstring(diskIndex) + L"\n" +
                          L"select partition " + std::to_wstring(lp.partitionNumber) + L"\n" +
                          L"extend\n" +
                          L"exit\n";

    disk.reset();
    bool ok = RunDiskpartScript(script);
    std::wcout << (ok ? L"Resize completed.\n" : L"Resize failed.\n");
    return ok;
}


