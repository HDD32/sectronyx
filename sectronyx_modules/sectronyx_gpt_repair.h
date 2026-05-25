#pragma once
// Implementation header for the Sectronyx single-pass application translation unit.

// GPT repair helpers.
// Repairs GPT metadata after restoring a smaller disk image to a larger target disk.
// This does not resize partitions and does not change partition entries.
// It only relocates the secondary GPT structures to the real end of the target disk
// and updates the primary GPT header accordingly.

#ifndef SECTRONYX_GPT_REPAIR_INC
#define SECTRONYX_GPT_REPAIR_INC

#pragma pack(push, 1)
struct SxGptHeader {
    char     signature[8];
    uint32_t revision;
    uint32_t headerSize;
    uint32_t headerCRC32;
    uint32_t reserved;
    uint64_t currentLBA;
    uint64_t backupLBA;
    uint64_t firstUsableLBA;
    uint64_t lastUsableLBA;
    uint8_t  diskGUID[16];
    uint64_t partitionEntriesLBA;
    uint32_t numPartitionEntries;
    uint32_t sizeOfPartitionEntry;
    uint32_t partitionEntriesCRC32;
};
#pragma pack(pop)

static uint32_t SxGptCrc32Table[256] = {};
static bool SxGptCrc32TableReady = false;

static void SxGptInitCrc32() {
    if (SxGptCrc32TableReady) return;

    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int bit = 0; bit < 8; ++bit) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        SxGptCrc32Table[i] = c;
    }

    SxGptCrc32TableReady = true;
}

static uint32_t SxGptCrc32(const uint8_t* data, size_t size) {
    SxGptInitCrc32();

    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) {
        crc = SxGptCrc32Table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

static bool SxGptReadExactAt(HANDLE h, uint64_t offset, void* buffer, DWORD bytes, const wchar_t* label) {
    if (!SetFilePointer64(h, offset)) {
        PrintLastError(label);
        return false;
    }

    uint8_t* out = static_cast<uint8_t*>(buffer);
    DWORD done = 0;
    while (done < bytes) {
        DWORD got = 0;
        DWORD want = bytes - done;
        if (!ReadFile(h, out + done, want, &got, nullptr)) {
            PrintLastError(label);
            return false;
        }
        if (got == 0) {
            std::wcerr << L"[ERROR] Short read during GPT repair.\n";
            LogLine(L"GPT repair failed: short read");
            return false;
        }
        done += got;
    }
    return true;
}

static bool SxGptWriteExactAt(HANDLE h, uint64_t offset, const void* buffer, DWORD bytes, const wchar_t* label) {
    if (!SetFilePointer64(h, offset)) {
        PrintLastError(label);
        return false;
    }

    const uint8_t* in = static_cast<const uint8_t*>(buffer);
    DWORD done = 0;
    while (done < bytes) {
        DWORD written = 0;
        DWORD want = bytes - done;
        if (!WriteFile(h, in + done, want, &written, nullptr)) {
            PrintLastError(label);
            return false;
        }
        if (written == 0) {
            std::wcerr << L"[ERROR] Short write during GPT repair.\n";
            LogLine(L"GPT repair failed: short write");
            return false;
        }
        done += written;
    }
    return true;
}

static bool SxGptZeroExactAt(HANDLE h, uint64_t offset, uint64_t bytes, const wchar_t* label) {
    if (bytes == 0) return true;

    const DWORD chunkSize = 1024u * 1024u;
    std::vector<uint8_t> zero(chunkSize, 0);

    uint64_t done = 0;
    while (done < bytes) {
        const DWORD want = static_cast<DWORD>(std::min<uint64_t>(chunkSize, bytes - done));
        if (!SxGptWriteExactAt(h, offset + done, zero.data(), want, label)) {
            return false;
        }
        done += want;
    }

    return true;
}


static uint32_t SxGptReadLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

static void SxGptWriteLe32(uint8_t* p, uint32_t value) {
    p[0] = static_cast<uint8_t>(value & 0xFFu);
    p[1] = static_cast<uint8_t>((value >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((value >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((value >> 24) & 0xFFu);
}

static bool SxGptUpdateProtectiveMbrIfPure(HANDLE targetDisk, uint32_t sectorSize, uint64_t targetLastLBA) {
    std::vector<uint8_t> mbr(sectorSize, 0);
    if (!SxGptReadExactAt(targetDisk, 0, mbr.data(), sectorSize, L"Read protective MBR failed")) {
        return false;
    }

    if (mbr.size() < 512 || mbr[510] != 0x55 || mbr[511] != 0xAA) {
        LogLine(L"GPT repair: protective MBR not updated because MBR signature is missing");
        return true;
    }

    const size_t part0 = 446;
    const size_t entrySize = 16;
    const uint8_t type0 = mbr[part0 + 4];
    const uint32_t start0 = SxGptReadLe32(&mbr[part0 + 8]);

    bool otherEntriesEmpty = true;
    for (size_t e = 1; e < 4; ++e) {
        const size_t off = part0 + e * entrySize;
        for (size_t i = 0; i < entrySize; ++i) {
            if (mbr[off + i] != 0) {
                otherEntriesEmpty = false;
                break;
            }
        }
        if (!otherEntriesEmpty) break;
    }

    if (type0 != 0xEE || start0 != 1 || !otherEntriesEmpty) {
        LogLine(L"GPT repair: protective MBR not updated because it is not a pure protective MBR");
        return true;
    }

    const uint32_t protectiveSectors =
        (targetLastLBA > 0xFFFFFFFFull) ? 0xFFFFFFFFu : static_cast<uint32_t>(targetLastLBA);

    SxGptWriteLe32(&mbr[part0 + 12], protectiveSectors);

    if (!SxGptWriteExactAt(targetDisk, 0, mbr.data(), sectorSize, L"Write updated protective MBR failed")) {
        return false;
    }

    LogLine(L"GPT repair: protective MBR size updated to " + std::to_wstring(protectiveSectors) + L" sectors");
    return true;
}

static bool SxGptGetLogicalSectorSize(HANDLE disk, uint32_t& sectorSize) {
    sectorSize = 512;

    DISK_GEOMETRY_EX geometry{};
    DWORD returned = 0;
    if (!DeviceIoControl(disk, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX,
                         nullptr, 0, &geometry, sizeof(geometry), &returned, nullptr)) {
        LogLine(L"GPT repair: IOCTL_DISK_GET_DRIVE_GEOMETRY_EX failed; using 512-byte logical sectors");
        return true;
    }

    const DWORD bps = geometry.Geometry.BytesPerSector;
    if (bps == 512 || bps == 1024 || bps == 2048 || bps == 4096) {
        sectorSize = static_cast<uint32_t>(bps);
        return true;
    }

    LogLine(L"GPT repair: unusual logical sector size " + std::to_wstring(bps) + L"; using 512-byte fallback");
    sectorSize = 512;
    return true;
}

static bool SxGptHeaderLooksBasicValid(const SxGptHeader& h, uint32_t sectorSize) {
    if (memcmp(h.signature, "EFI PART", 8) != 0) return false;
    if (h.headerSize < 92) return false;
    if (h.headerSize > sectorSize) return false;
    if (h.currentLBA != 1) return false;
    if (h.partitionEntriesLBA == 0) return false;
    if (h.numPartitionEntries == 0) return false;
    if (h.sizeOfPartitionEntry < 128) return false;
    if ((h.sizeOfPartitionEntry % 8) != 0) return false;
    return true;
}

static bool SxGptValidateHeaderCrc(const std::vector<uint8_t>& sector, const SxGptHeader& header) {
    if (header.headerSize > sector.size()) return false;

    std::vector<uint8_t> tmp(sector.begin(), sector.begin() + header.headerSize);
    SxGptHeader* tmpHeader = reinterpret_cast<SxGptHeader*>(tmp.data());
    const uint32_t expected = tmpHeader->headerCRC32;
    tmpHeader->headerCRC32 = 0;

    const uint32_t actual = SxGptCrc32(tmp.data(), tmp.size());
    return actual == expected;
}

static bool SxGptValidateFinalRelocation(HANDLE targetDisk, uint32_t sectorSize, uint64_t targetLastLBA) {
    std::vector<uint8_t> primarySector(sectorSize, 0);
    std::vector<uint8_t> backupSector(sectorSize, 0);

    if (!SxGptReadExactAt(targetDisk, static_cast<uint64_t>(sectorSize), primarySector.data(), sectorSize,
                          L"Read back primary GPT header failed")) {
        return false;
    }

    if (!SxGptReadExactAt(targetDisk, targetLastLBA * static_cast<uint64_t>(sectorSize), backupSector.data(), sectorSize,
                          L"Read back backup GPT header failed")) {
        return false;
    }

    SxGptHeader primary{};
    SxGptHeader backup{};
    memcpy(&primary, primarySector.data(), sizeof(primary));
    memcpy(&backup, backupSector.data(), sizeof(backup));

    if (!SxGptHeaderLooksBasicValid(primary, sectorSize)) {
        LogLine(L"GPT repair validation failed: primary GPT header invalid after repair");
        return false;
    }

    if (!SxGptValidateHeaderCrc(primarySector, primary)) {
        LogLine(L"GPT repair validation failed: primary GPT header CRC invalid after repair");
        return false;
    }

    if (memcmp(backup.signature, "EFI PART", 8) != 0) {
        LogLine(L"GPT repair validation failed: backup GPT signature missing after repair");
        return false;
    }

    if (backup.headerSize < 92 || backup.headerSize > sectorSize) {
        LogLine(L"GPT repair validation failed: backup GPT header size invalid after repair");
        return false;
    }

    if (!SxGptValidateHeaderCrc(backupSector, backup)) {
        LogLine(L"GPT repair validation failed: backup GPT header CRC invalid after repair");
        return false;
    }

    if (primary.backupLBA != targetLastLBA || backup.currentLBA != targetLastLBA || backup.backupLBA != primary.currentLBA) {
        LogLine(L"GPT repair validation failed: GPT LBA links inconsistent after repair");
        return false;
    }

    if (primary.firstUsableLBA != backup.firstUsableLBA || primary.lastUsableLBA != backup.lastUsableLBA) {
        LogLine(L"GPT repair validation failed: usable LBA range mismatch after repair");
        return false;
    }

    if (primary.numPartitionEntries != backup.numPartitionEntries ||
        primary.sizeOfPartitionEntry != backup.sizeOfPartitionEntry ||
        primary.partitionEntriesCRC32 != backup.partitionEntriesCRC32) {
        LogLine(L"GPT repair validation failed: partition entry metadata mismatch after repair");
        return false;
    }

    return true;
}

// Returns true if no GPT repair is needed, no GPT is present, or repair succeeded.
// Returns false if GPT is present but unsafe to repair or repair failed.
static bool RepairGptAfterRestoreToLargerTarget(HANDLE targetDisk, uint64_t imageSize, uint64_t targetSize) {
    if (targetDisk == INVALID_HANDLE_VALUE || targetDisk == nullptr) {
        std::wcerr << L"[ERROR] GPT repair failed: invalid target disk handle.\n";
        LogLine(L"GPT repair failed: invalid target disk handle");
        return false;
    }

    if (targetSize <= imageSize) return true;

    uint32_t sectorSize = 512;
    SxGptGetLogicalSectorSize(targetDisk, sectorSize);
    if (sectorSize == 0) sectorSize = 512;

    if (targetSize < static_cast<uint64_t>(sectorSize) * 34ull) {
        LogLine(L"GPT repair skipped: target disk too small for GPT structures");
        return true;
    }

    const uint64_t targetLastLBA = (targetSize / sectorSize) - 1ull;

    std::vector<uint8_t> primarySector(sectorSize, 0);
    if (!SxGptReadExactAt(targetDisk, static_cast<uint64_t>(sectorSize), primarySector.data(), sectorSize,
                          L"Read primary GPT header failed")) {
        return false;
    }

    SxGptHeader primary{};
    memcpy(&primary, primarySector.data(), sizeof(primary));

    if (memcmp(primary.signature, "EFI PART", 8) != 0) {
        LogLine(L"GPT repair skipped: target image is not GPT");
        return true;
    }

    if (!SxGptHeaderLooksBasicValid(primary, sectorSize)) {
        std::wcerr << L"[ERROR] GPT repair aborted: primary GPT header is invalid.\n";
        LogLine(L"GPT repair failed: invalid primary GPT header");
        return false;
    }

    if (!SxGptValidateHeaderCrc(primarySector, primary)) {
        std::wcerr << L"[ERROR] GPT repair aborted: primary GPT header CRC is invalid.\n";
        LogLine(L"GPT repair failed: primary GPT header CRC invalid");
        return false;
    }

    if (primary.backupLBA == targetLastLBA) {
        LogLine(L"GPT repair skipped: backup GPT already at target disk end");
        return true;
    }

    const uint64_t entryArraySize =
        static_cast<uint64_t>(primary.numPartitionEntries) *
        static_cast<uint64_t>(primary.sizeOfPartitionEntry);

    if (entryArraySize == 0 || entryArraySize > 16ull * 1024ull * 1024ull) {
        std::wcerr << L"[ERROR] GPT repair aborted: partition entry array size is invalid.\n";
        LogLine(L"GPT repair failed: invalid partition entry array size " + std::to_wstring(entryArraySize));
        return false;
    }

    const uint64_t entrySectors = (entryArraySize + sectorSize - 1ull) / sectorSize;
    if (entrySectors == 0 || targetLastLBA <= entrySectors + 1ull) {
        std::wcerr << L"[ERROR] GPT repair aborted: target disk has no room for backup GPT.\n";
        LogLine(L"GPT repair failed: insufficient target space for backup GPT");
        return false;
    }

    const uint64_t imageLastLBA = (imageSize / sectorSize) - 1ull;
    const uint64_t oldBackupHeaderLBA = primary.backupLBA;

    if (oldBackupHeaderLBA <= entrySectors + 1ull || oldBackupHeaderLBA > imageLastLBA || oldBackupHeaderLBA >= targetLastLBA) {
        std::wcerr << L"[ERROR] GPT repair aborted: old backup GPT location is invalid.\n";
        LogLine(L"GPT repair failed: invalid old backup GPT location");
        return false;
    }

    const uint64_t oldBackupEntriesLBA = oldBackupHeaderLBA - entrySectors;
    if (oldBackupEntriesLBA <= primary.lastUsableLBA) {
        std::wcerr << L"[ERROR] GPT repair aborted: old backup GPT overlaps usable GPT range.\n";
        LogLine(L"GPT repair failed: old backup GPT overlaps usable GPT range");
        return false;
    }

    const uint64_t newBackupEntriesLBA = targetLastLBA - entrySectors;
    const uint64_t newBackupHeaderLBA = targetLastLBA;
    const uint64_t newLastUsableLBA = newBackupEntriesLBA - 1ull;

    if (newLastUsableLBA < primary.firstUsableLBA) {
        std::wcerr << L"[ERROR] GPT repair aborted: computed GPT usable range is invalid.\n";
        LogLine(L"GPT repair failed: invalid computed usable GPT range");
        return false;
    }

    if (oldBackupHeaderLBA >= newBackupEntriesLBA) {
        std::wcerr << L"[ERROR] GPT repair aborted: old and new backup GPT areas overlap.\n";
        LogLine(L"GPT repair failed: old and new backup GPT areas overlap");
        return false;
    }

    std::vector<uint8_t> entries(static_cast<size_t>(entryArraySize), 0);
    const uint64_t primaryEntriesOffset = primary.partitionEntriesLBA * static_cast<uint64_t>(sectorSize);

    if (!SxGptReadExactAt(targetDisk, primaryEntriesOffset, entries.data(), static_cast<DWORD>(entryArraySize),
                          L"Read primary GPT partition entries failed")) {
        return false;
    }

    const uint32_t entriesCrc = SxGptCrc32(entries.data(), entries.size());
    if (entriesCrc != primary.partitionEntriesCRC32) {
        std::wcerr << L"[ERROR] GPT repair aborted: GPT partition entry CRC is invalid.\n";
        LogLine(L"GPT repair failed: GPT partition entry CRC invalid");
        return false;
    }

    std::vector<uint8_t> backupEntryArea(static_cast<size_t>(entrySectors * sectorSize), 0);
    memcpy(backupEntryArea.data(), entries.data(), entries.size());

    const uint64_t backupEntriesOffset = newBackupEntriesLBA * static_cast<uint64_t>(sectorSize);
    if (!SxGptWriteExactAt(targetDisk, backupEntriesOffset, backupEntryArea.data(), static_cast<DWORD>(backupEntryArea.size()),
                           L"Write relocated backup GPT partition entries failed")) {
        return false;
    }

    std::vector<uint8_t> backupSector(sectorSize, 0);
    memcpy(backupSector.data(), primarySector.data(), std::min<size_t>(primarySector.size(), backupSector.size()));
    SxGptHeader* backup = reinterpret_cast<SxGptHeader*>(backupSector.data());
    backup->currentLBA = newBackupHeaderLBA;
    backup->backupLBA = primary.currentLBA;
    backup->lastUsableLBA = newLastUsableLBA;
    backup->partitionEntriesLBA = newBackupEntriesLBA;
    backup->partitionEntriesCRC32 = entriesCrc;
    backup->headerCRC32 = 0;
    backup->headerCRC32 = SxGptCrc32(backupSector.data(), backup->headerSize);

    const uint64_t backupHeaderOffset = newBackupHeaderLBA * static_cast<uint64_t>(sectorSize);
    if (!SxGptWriteExactAt(targetDisk, backupHeaderOffset, backupSector.data(), sectorSize,
                           L"Write relocated backup GPT header failed")) {
        return false;
    }

    std::vector<uint8_t> newPrimarySector = primarySector;
    SxGptHeader* newPrimary = reinterpret_cast<SxGptHeader*>(newPrimarySector.data());
    newPrimary->backupLBA = newBackupHeaderLBA;
    newPrimary->lastUsableLBA = newLastUsableLBA;
    newPrimary->partitionEntriesCRC32 = entriesCrc;
    newPrimary->headerCRC32 = 0;
    newPrimary->headerCRC32 = SxGptCrc32(newPrimarySector.data(), newPrimary->headerSize);

    if (!SxGptWriteExactAt(targetDisk, static_cast<uint64_t>(sectorSize), newPrimarySector.data(), sectorSize,
                           L"Write updated primary GPT header failed")) {
        return false;
    }

    if (!SxGptUpdateProtectiveMbrIfPure(targetDisk, sectorSize, targetLastLBA)) {
        return false;
    }

    const uint64_t oldBackupOffset = oldBackupEntriesLBA * static_cast<uint64_t>(sectorSize);
    const uint64_t oldBackupBytes = (entrySectors + 1ull) * static_cast<uint64_t>(sectorSize);
    if (!SxGptZeroExactAt(targetDisk, oldBackupOffset, oldBackupBytes, L"Clear old backup GPT area failed")) {
        return false;
    }
    LogLine(L"GPT repair: old backup GPT area cleared at LBA " + std::to_wstring(oldBackupEntriesLBA) +
            L".." + std::to_wstring(oldBackupHeaderLBA));

    if (!FlushFileBuffersChecked(targetDisk, L"Flush target disk after GPT repair")) {
        return false;
    }

    if (!SxGptValidateFinalRelocation(targetDisk, sectorSize, targetLastLBA)) {
        std::wcerr << L"[ERROR] GPT repair validation failed after write.\n";
        LogLine(L"GPT repair failed: post-write validation failed");
        return false;
    }

    std::wcout << L"GPT metadata repaired for larger target disk. Backup GPT moved to real disk end and old backup GPT cleared.\n";
    LogLine(L"GPT repair completed: backupLBA=" + std::to_wstring(newBackupHeaderLBA) +
            L" backupEntriesLBA=" + std::to_wstring(newBackupEntriesLBA) +
            L" oldBackupClearedLBA=" + std::to_wstring(oldBackupEntriesLBA) + L".." + std::to_wstring(oldBackupHeaderLBA) +
            L" lastUsableLBA=" + std::to_wstring(newLastUsableLBA));

    return true;
}

#endif // SECTRONYX_GPT_REPAIR_INC
