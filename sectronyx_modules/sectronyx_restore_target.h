#pragma once
// Implementation header for the Sectronyx single-pass application translation unit.

static bool VolumeBelongsToDisk(HANDLE volume, int diskIndex) {
    std::vector<DISK_EXTENT> extents;
    if (!QueryVolumeDiskExtents(volume, extents)) return false;
    for (const auto& e : extents) {
        if (static_cast<int>(e.DiskNumber) == diskIndex) return true;
    }
    return false;
}

struct TargetVolumeLockResult {
    std::vector<Handle> handles;
    int targetVolumes = 0;
    int failedOpen = 0;
    int failedLock = 0;
    int failedDismount = 0;
    bool enumerationFailed = false;

    bool ok() const {
        return !enumerationFailed && failedOpen == 0 && failedLock == 0 && failedDismount == 0;
    }
};

static TargetVolumeLockResult LockAndDismountVolumesOnDiskStrict(int diskIndex) {
    TargetVolumeLockResult result;

    wchar_t volumeName[MAX_PATH]{};
    HANDLE find = FindFirstVolumeW(volumeName, ARRAYSIZE(volumeName));
    if (find == INVALID_HANDLE_VALUE) {
        PrintLastError(L"FindFirstVolumeW failed");
        result.enumerationFailed = true;
        return result;
    }

    do {
        std::wstring openName = NormalizeVolumeNameForOpen(volumeName);

        Handle query(CreateFileW(openName.c_str(), 0,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!query.valid()) {
            // Ohne Handle koennen wir nicht sicher feststellen, ob das Volume zur Zieldisk gehoert.
            // Das ist nicht automatisch fatal, weil Windows auch leere/Recovery/kaputte Volume-Namen liefern kann.
            continue;
        }
        if (!VolumeBelongsToDisk(query.h, diskIndex)) continue;

        ++result.targetVolumes;
        std::wcout << L"Locking and dismounting target volume: " << volumeName << L"\n";
        LogLine(L"Locking and dismounting target volume: " + std::wstring(volumeName));

        query.reset();
        Handle lock(CreateFileW(openName.c_str(), GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!lock.valid()) {
            ++result.failedOpen;
            PrintLastError(L"Target volume could not be opened for lock", GetLastError());
            continue;
        }

        DWORD ret = 0;
        if (!DeviceIoControl(lock.h, FSCTL_LOCK_VOLUME, nullptr, 0, nullptr, 0, &ret, nullptr)) {
            ++result.failedLock;
            PrintLastError(L"FSCTL_LOCK_VOLUME failed for target volume", GetLastError());
            continue;
        }

        if (!DeviceIoControl(lock.h, FSCTL_DISMOUNT_VOLUME, nullptr, 0, nullptr, 0, &ret, nullptr)) {
            ++result.failedDismount;
            PrintLastError(L"FSCTL_DISMOUNT_VOLUME failed for target volume", GetLastError());
            continue;
        }

        // Wichtig: Handle offen halten. FSCTL_LOCK_VOLUME gilt nur solange dieser Handle lebt.
        result.handles.push_back(std::move(lock));
    } while (FindNextVolumeW(find, volumeName, ARRAYSIZE(volumeName)));

    DWORD findErr = GetLastError();
    if (findErr != ERROR_NO_MORE_FILES) {
        PrintLastError(L"FindNextVolumeW failed while locking target volumes", findErr);
        result.enumerationFailed = true;
    }

    FindVolumeClose(find);

    std::wcout << L"Target volumes found/locked: " << result.targetVolumes << L"/" << result.handles.size() << L"\n";
    LogLine(L"Target volumes found: " + std::to_wstring(result.targetVolumes) +
            L", locked: " + std::to_wstring(result.handles.size()) +
            L", failedOpen: " + std::to_wstring(result.failedOpen) +
            L", failedLock: " + std::to_wstring(result.failedLock) +
            L", failedDismount: " + std::to_wstring(result.failedDismount));
    return result;
}

static bool DiskpartCleanTargetDisk(int diskIndex) {
    std::wstring script =
        L"rescan\n"
        L"select disk " + std::to_wstring(diskIndex) + L"\n"
        L"online disk noerr\n"
        L"attributes disk clear readonly noerr\n"
        L"clean\n"
        L"rescan\n";

    std::wcout << L"Fallback: running diskpart clean on target disk.\n";
    LogLine(L"diskpart clean target disk " + std::to_wstring(diskIndex));
    return RunDiskpartScript(script);
}

static bool ClearDiskReadonlyOfflineAttributesApi(int diskIndex) {
#ifdef IOCTL_DISK_SET_DISK_ATTRIBUTES
    Handle disk = OpenPhysicalDriveAccess(diskIndex, GENERIC_READ | GENERIC_WRITE);
    if (!disk.valid()) {
        PrintLastError(L"Could not open target disk for IOCTL_DISK_SET_DISK_ATTRIBUTES", GetLastError());
        return false;
    }

    SET_DISK_ATTRIBUTES attrs{};
    attrs.Version = sizeof(attrs);
    attrs.Persist = FALSE;
    attrs.Attributes = 0;
    attrs.AttributesMask = DISK_ATTRIBUTE_OFFLINE | DISK_ATTRIBUTE_READ_ONLY;

    DWORD ret = 0;
    if (!DeviceIoControl(disk.h, IOCTL_DISK_SET_DISK_ATTRIBUTES,
                         &attrs, sizeof(attrs), nullptr, 0, &ret, nullptr)) {
        PrintLastError(L"IOCTL_DISK_SET_DISK_ATTRIBUTES failed", GetLastError());
        return false;
    }
    return true;
#else
    (void)diskIndex;
    return true;
#endif
}

static bool UpdateDiskPropertiesChecked(HANDLE disk, const wchar_t* label) {
    DWORD ret = 0;
    if (!DeviceIoControl(disk, IOCTL_DISK_UPDATE_PROPERTIES, nullptr, 0, nullptr, 0, &ret, nullptr)) {
        std::wstring msg = std::wstring(label) + L": IOCTL_DISK_UPDATE_PROPERTIES failed";
        PrintLastError(msg.c_str(), GetLastError());
        return false;
    }
    return true;
}

static bool DeleteDriveLayoutChecked(HANDLE disk) {
    DWORD ret = 0;
    if (!DeviceIoControl(disk, IOCTL_DISK_DELETE_DRIVE_LAYOUT, nullptr, 0, nullptr, 0, &ret, nullptr)) {
        DWORD err = GetLastError();
        // RAW/leere Datentraeger oder manche Controller koennen hier ERROR_INVALID_FUNCTION liefern.
        // Das ist nicht automatisch fatal; ERROR_NOT_READY/ACCESS_DENIED dagegen schon.
        if (err == ERROR_INVALID_FUNCTION || err == ERROR_NOT_SUPPORTED) {
            PrintLastError(L"IOCTL_DISK_DELETE_DRIVE_LAYOUT not supported", err);
            return false;
        }
        PrintLastError(L"IOCTL_DISK_DELETE_DRIVE_LAYOUT failed", err);
        return false;
    }
    return UpdateDiskPropertiesChecked(disk, L"After deleting old drive layout");
}

static bool EnsureDiskWritableChecked(HANDLE disk) {
#ifdef IOCTL_DISK_IS_WRITABLE
    DWORD ret = 0;
    if (!DeviceIoControl(disk, IOCTL_DISK_IS_WRITABLE, nullptr, 0, nullptr, 0, &ret, nullptr)) {
        DWORD err = GetLastError();
        if (err == ERROR_INVALID_FUNCTION || err == ERROR_NOT_SUPPORTED) {
            PrintLastError(L"IOCTL_DISK_IS_WRITABLE not supported, continuing", err);
            return true;
        }
        PrintLastError(L"Target disk is not writable", err);
        return false;
    }
#else
    (void)disk;
#endif
    return true;
}

static Handle OpenTargetDiskForRestoreRobust(int diskIndex) {
    for (int attempt = 1; attempt <= 3; ++attempt) {
        Handle dst = OpenPhysicalDrive(diskIndex, true);
        if (dst.valid()) return dst;

        DWORD err = GetLastError();
        PrintLastError(L"Target disk could not be opened for writing", err);
        if (err != ERROR_NOT_READY && err != ERROR_ACCESS_DENIED && err != ERROR_SHARING_VIOLATION) {
            return Handle();
        }

        std::wcerr << L"[WARNUNG] Retry " << attempt << L"/3 after API disk-state refresh.\n";
        ClearDiskReadonlyOfflineAttributesApi(diskIndex);
        Sleep(1000);
    }
    return Handle();
}

struct PreparedRestoreTarget {
    Handle disk;
    TargetVolumeLockResult volumeLocks;
    bool usedDiskpartFallback = false;

    bool ok() const {
        return disk.valid() && volumeLocks.ok();
    }
};

static bool TryApiPrepareDiskForRestore(int diskIndex, PreparedRestoreTarget& prepared) {
    prepared = PreparedRestoreTarget{};

    std::wcout << L"Preparing target disk via Windows APIs.\n";
    LogLine(L"API restore prepare target disk " + std::to_wstring(diskIndex));

    if (!ClearDiskReadonlyOfflineAttributesApi(diskIndex)) {
        std::wcerr << L"[WARNUNG] API could not clear offline/readonly disk attributes.\n";
        return false;
    }

    prepared.volumeLocks = LockAndDismountVolumesOnDiskStrict(diskIndex);
    if (!prepared.volumeLocks.ok()) {
        std::wcerr << L"[WARNUNG] API volume lock/dismount failed.\n";
        return false;
    }

    prepared.disk = OpenTargetDiskForRestoreRobust(diskIndex);
    if (!prepared.disk.valid()) {
        std::wcerr << L"[WARNUNG] API could not open target disk for writing.\n";
        return false;
    }

    if (!EnsureDiskWritableChecked(prepared.disk.h)) {
        std::wcerr << L"[WARNUNG] API reports target disk is not writable.\n";
        return false;
    }

    if (!DeleteDriveLayoutChecked(prepared.disk.h)) {
        std::wcerr << L"[WARNUNG] API drive-layout delete failed.\n";
        return false;
    }

    if (!UpdateDiskPropertiesChecked(prepared.disk.h, L"After API restore preparation")) {
        std::wcerr << L"[WARNUNG] API disk property refresh failed.\n";
        return false;
    }

    return true;
}

static bool TryDiskpartFallbackPrepareDiskForRestore(int diskIndex, PreparedRestoreTarget& prepared) {
    prepared = PreparedRestoreTarget{};
    prepared.usedDiskpartFallback = true;

    std::wcerr << L"[WARNUNG] API restore preparation failed. Falling back to diskpart clean.\n";
    LogLine(L"Fallback to diskpart clean for restore target disk " + std::to_wstring(diskIndex));

    if (!DiskpartCleanTargetDisk(diskIndex)) {
        std::wcerr << L"[ABORT] diskpart clean failed. Target disk is still not ready.\n";
        return false;
    }

    Sleep(1000);
    ClearDiskReadonlyOfflineAttributesApi(diskIndex);

    prepared.volumeLocks = LockAndDismountVolumesOnDiskStrict(diskIndex);
    if (!prepared.volumeLocks.ok()) {
        std::wcerr << L"[ABORT] Target volumes could not be locked after diskpart clean.\n";
        return false;
    }

    prepared.disk = OpenTargetDiskForRestoreRobust(diskIndex);
    if (!prepared.disk.valid()) {
        std::wcerr << L"[ABORT] Target disk could not be reopened after diskpart clean.\n";
        return false;
    }

    if (!EnsureDiskWritableChecked(prepared.disk.h)) {
        std::wcerr << L"[ABORT] Target disk is not writable after diskpart clean.\n";
        return false;
    }

    if (!UpdateDiskPropertiesChecked(prepared.disk.h, L"After diskpart clean restore preparation")) {
        std::wcerr << L"[WARNUNG] Disk property refresh after diskpart clean failed; continuing because disk is open and writable.\n";
    }

    return true;
}

static bool PrepareDiskForRestore(int diskIndex, PreparedRestoreTarget& prepared) {
    if (TryApiPrepareDiskForRestore(diskIndex, prepared)) {
        std::wcout << L"Target disk prepared via Windows APIs.\n";
        LogLine(L"Restore target prepared via API: " + std::to_wstring(diskIndex));
        return true;
    }

    prepared = PreparedRestoreTarget{};

    if (g_noDiskpartFallback) {
        std::wcerr << L"[ABORT] API restore preparation failed and --no-fallback is set.\n";
        LogLine(L"Restore target API prepare failed; diskpart fallback disabled: " + std::to_wstring(diskIndex));
        return false;
    }

    return TryDiskpartFallbackPrepareDiskForRestore(diskIndex, prepared);
}



static bool GetLogicalSectorSizeChecked(HANDLE disk, uint32_t& sectorSize, const wchar_t* label) {
    sectorSize = 0;

    DISK_GEOMETRY_EX geometry{};
    DWORD returned = 0;
    if (!DeviceIoControl(disk, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX,
                         nullptr, 0, &geometry, sizeof(geometry), &returned, nullptr)) {
        std::wstring msg = std::wstring(label ? label : L"Disk") + L": could not read logical sector size";
        PrintLastError(msg.c_str(), GetLastError());
        return false;
    }

    const DWORD bps = geometry.Geometry.BytesPerSector;
    if (bps != 512 && bps != 1024 && bps != 2048 && bps != 4096) {
        std::wcerr << L"[ABORT] " << (label ? label : L"Disk")
                   << L": unsupported logical sector size: " << bps << L" bytes.\n";
        LogLine(std::wstring(L"Unsupported logical sector size for ") +
                (label ? label : L"Disk") + L": " + std::to_wstring(bps));
        return false;
    }

    sectorSize = static_cast<uint32_t>(bps);
    return true;
}


static bool ZeroTargetTailAfterRestore(HANDLE disk, uint64_t startOffset, uint64_t targetSize) {
    if (targetSize <= startOffset) return true;

    const uint64_t bytesToZero = targetSize - startOffset;
    std::vector<uint8_t> zero(SERIAL_BUFFER_SIZE, 0);
    uint64_t done = 0;
    auto progressStart = std::chrono::steady_clock::now();

    std::wcout << L"Target disk is larger than image. Zeroing remaining tail area to remove stale partition/GPT data.\n";
    std::wcout << L"Tail offset  : " << static_cast<unsigned long long>(startOffset) << L"\n";
    std::wcout << L"Tail size    : " << FormatSize(bytesToZero) << L"\n";
    LogLine(L"Restore target larger than image; zeroing tail bytes=" + std::to_wstring(bytesToZero) +
            L" startOffset=" + std::to_wstring(startOffset));

    PrintProgress(0, bytesToZero, progressStart, true);
    while (done < bytesToZero) {
        DWORD chunk = static_cast<DWORD>(std::min<uint64_t>(SERIAL_BUFFER_SIZE, bytesToZero - done));
        if (!SetFilePointer64(disk, startOffset + done)) {
            std::wcout << L"\n";
            PrintLastError(L"SetFilePointerEx before tail zeroing failed");
            return false;
        }

        DWORD written = 0;
        if (!WriteFile(disk, zero.data(), chunk, &written, nullptr) || written != chunk) {
            std::wcout << L"\n";
            PrintLastError(L"WriteFile failed while zeroing target tail");
            return false;
        }

        done += chunk;
        PrintProgress(done, bytesToZero, progressStart);
    }

    PrintProgress(done, bytesToZero, progressStart, true);
    std::wcout << L"\nTail zeroing completed.\n";
    LogLine(L"Restore target tail zeroing completed bytes=" + std::to_wstring(bytesToZero));
    return true;
}


