#pragma once
// Implementation header for the Sectronyx single-pass application translation unit.

static std::wstring BusTypeToString(STORAGE_BUS_TYPE bus) {
    switch (bus) {
    case BusTypeScsi: return L"SCSI";
    case BusTypeAtapi: return L"ATAPI";
    case BusTypeAta: return L"ATA";
    case BusType1394: return L"1394";
    case BusTypeUsb: return L"USB";
    case BusTypeRAID: return L"RAID";
    case BusTypeiScsi: return L"iSCSI";
    case BusTypeSas: return L"SAS";
    case BusTypeSata: return L"SATA";
    case BusTypeSd: return L"SD";
    case BusTypeMmc: return L"MMC";
    case BusTypeVirtual: return L"Virtual";
    case BusTypeFileBackedVirtual: return L"FileBackedVirtual";
    case BusTypeSpaces: return L"StorageSpaces";
    case BusTypeNvme: return L"NVMe";
    default: return L"Unknown";
    }
}

static bool QueryDiskInfo(int diskIndex, DiskInfo& info) {
    info = DiskInfo{};
    Handle disk = OpenPhysicalDrive(diskIndex, false);
    if (!disk.valid()) return false;
    info.present = true;
    GetDiskLength(disk.h, info.size);

    STORAGE_PROPERTY_QUERY query{};
    query.PropertyId = StorageDeviceProperty;
    query.QueryType = PropertyStandardQuery;

    BYTE buffer[4096]{};
    DWORD ret = 0;
    if (DeviceIoControl(disk.h, IOCTL_STORAGE_QUERY_PROPERTY,
                        &query, sizeof(query), buffer, sizeof(buffer), &ret, nullptr)) {
        auto* desc = reinterpret_cast<STORAGE_DEVICE_DESCRIPTOR*>(buffer);
        if (desc->ProductIdOffset && desc->ProductIdOffset < sizeof(buffer)) {
            info.model = AnsiToWide(reinterpret_cast<const char*>(buffer + desc->ProductIdOffset));
        }
        if (desc->SerialNumberOffset && desc->SerialNumberOffset < sizeof(buffer)) {
            info.serial = AnsiToWide(reinterpret_cast<const char*>(buffer + desc->SerialNumberOffset));
        }
        info.bus = BusTypeToString(desc->BusType);
    }

    if (info.model.empty()) info.model = L"unknown";
    if (info.serial.empty()) info.serial = L"unknown";
    if (info.bus.empty()) info.bus = L"unknown";
    return true;
}

static std::wstring PartitionStyleName(PARTITION_STYLE style) {
    switch (style) {
    case PARTITION_STYLE_MBR: return L"MBR";
    case PARTITION_STYLE_GPT: return L"GPT";
    case PARTITION_STYLE_RAW: return L"RAW";
    default: return L"unbekannt";
    }
}

static bool QueryVolumeDiskExtents(HANDLE volume, std::vector<DISK_EXTENT>& extents) {
    extents.clear();

    DWORD outSize = sizeof(VOLUME_DISK_EXTENTS) + sizeof(DISK_EXTENT) * 16;
    std::vector<BYTE> out(outSize);
    DWORD ret = 0;

    for (;;) {
        if (DeviceIoControl(volume, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
                            nullptr, 0, out.data(), outSize, &ret, nullptr)) {
            break;
        }

        DWORD err = GetLastError();
        if (err != ERROR_MORE_DATA && err != ERROR_INSUFFICIENT_BUFFER) return false;

        outSize *= 2;
        if (outSize > 1024 * 1024) return false;
        out.assign(outSize, 0);
    }

    auto* vde = reinterpret_cast<VOLUME_DISK_EXTENTS*>(out.data());
    if (vde->NumberOfDiskExtents > 4096) return false;

    extents.reserve(vde->NumberOfDiskExtents);
    for (DWORD i = 0; i < vde->NumberOfDiskExtents; ++i) {
        extents.push_back(vde->Extents[i]);
    }
    return true;
}

static std::wstring NormalizeVolumeNameForOpen(std::wstring volumeName) {
    if (!volumeName.empty() && (volumeName.back() == L'\\' || volumeName.back() == L'/')) {
        volumeName.pop_back();
    }
    return volumeName;
}

static Handle OpenVolumeForExtentQuery(const std::wstring& volumeName) {
    std::wstring openName = NormalizeVolumeNameForOpen(volumeName);

    Handle h(CreateFileW(openName.c_str(), 0,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (h.valid()) return h;

    return Handle(CreateFileW(openName.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
}

static std::wstring GetVolumeMountPointList(const std::wstring& volumeName) {
    DWORD charsNeeded = 0;
    BOOL ok = GetVolumePathNamesForVolumeNameW(volumeName.c_str(), nullptr, 0, &charsNeeded);
    if (!ok) {
        DWORD err = GetLastError();
        if (err != ERROR_MORE_DATA || charsNeeded == 0) {
            return L"-";
        }
    }

    std::vector<wchar_t> buffer(charsNeeded + 2, L'\0');
    if (!GetVolumePathNamesForVolumeNameW(volumeName.c_str(), buffer.data(),
                                          static_cast<DWORD>(buffer.size()), &charsNeeded)) {
        return L"-";
    }

    std::wstring out;
    const wchar_t* p = buffer.data();
    while (*p) {
        if (!out.empty()) out += L", ";
        out += p;
        p += wcslen(p) + 1;
    }

    return out.empty() ? L"-" : out;
}

static std::wstring TrimDisplay(std::wstring s) {
    while (!s.empty() && iswspace(s.front())) s.erase(s.begin());
    while (!s.empty() && iswspace(s.back())) s.pop_back();
    return s.empty() ? L"-" : s;
}

static std::wstring DriveRootFromMountList(const std::wstring& mountList) {
    // Nimmt den ersten klassischen Laufwerksbuchstaben aus einer Mountpoint-Liste.
    // Beispiel: "C:\\, D:\\" -> "C:\\".
    for (size_t i = 0; i + 2 < mountList.size(); ++i) {
        if (iswalpha(mountList[i]) && mountList[i + 1] == L':' &&
            (mountList[i + 2] == L'\\' || mountList[i + 2] == L'/')) {
            return mountList.substr(i, 3);
        }
    }
    return L"";
}

static bool TryGetVolumeUsage(const std::wstring& volumeName, const std::wstring& mountList,
                              uint64_t& totalBytes, uint64_t& usedBytes) {
    totalBytes = 0;
    usedBytes = 0;

    std::wstring path = DriveRootFromMountList(mountList);
    if (path.empty()) path = volumeName;

    ULARGE_INTEGER freeToCaller{}, total{}, freeBytes{};
    if (!GetDiskFreeSpaceExW(path.c_str(), &freeToCaller, &total, &freeBytes)) return false;
    totalBytes = total.QuadPart;
    usedBytes = total.QuadPart >= freeBytes.QuadPart ? total.QuadPart - freeBytes.QuadPart : 0;
    return true;
}

struct PartitionDisplayInfo {
    DWORD number = 0;
    uint64_t offset = 0;
    uint64_t size = 0;
    std::wstring typeName;
    std::wstring mountPoints = L"-";
    bool hasUsage = false;
    uint64_t volumeTotal = 0;
    uint64_t volumeUsed = 0;
};

static std::wstring GuidToStringSimple(const GUID& g) {
    wchar_t buf[64]{};
    swprintf_s(buf, L"{%08lX-%04hX-%04hX-%02X%02X-%02X%02X%02X%02X%02X%02X}",
               g.Data1, g.Data2, g.Data3,
               static_cast<unsigned>(g.Data4[0]), static_cast<unsigned>(g.Data4[1]),
               static_cast<unsigned>(g.Data4[2]), static_cast<unsigned>(g.Data4[3]),
               static_cast<unsigned>(g.Data4[4]), static_cast<unsigned>(g.Data4[5]),
               static_cast<unsigned>(g.Data4[6]), static_cast<unsigned>(g.Data4[7]));
    return buf;
}

static bool GuidEquals(const GUID& a, const GUID& b) {
    return memcmp(&a, &b, sizeof(GUID)) == 0;
}

static std::wstring PartitionTypeDisplay(const PARTITION_INFORMATION_EX& p) {
    if (p.PartitionStyle == PARTITION_STYLE_GPT) {
        std::wstring name = TrimDisplay(p.Gpt.Name);
        if (name != L"-") return name;

        // Bekannte GPT-Typen. Konstanten sind nicht in jedem SDK gleich benannt/verfuegbar,
        // deshalb werden die GUIDs hier explizit definiert.
        static const GUID GPT_BASIC_DATA = {0xEBD0A0A2,0xB9E5,0x4433,{0x87,0xC0,0x68,0xB6,0xB7,0x26,0x99,0xC7}};
        static const GUID GPT_EFI_SYSTEM = {0xC12A7328,0xF81F,0x11D2,{0xBA,0x4B,0x00,0xA0,0xC9,0x3E,0xC9,0x3B}};
        static const GUID GPT_MS_RESERVED = {0xE3C9E316,0x0B5C,0x4DB8,{0x81,0x7D,0xF9,0x2D,0xF0,0x02,0x15,0xAE}};
        static const GUID GPT_RECOVERY = {0xDE94BBA4,0x06D1,0x4D40,{0xA1,0x6A,0xBF,0xD5,0x01,0x79,0xD6,0xAC}};
        if (GuidEquals(p.Gpt.PartitionType, GPT_EFI_SYSTEM)) return L"EFI-System";
        if (GuidEquals(p.Gpt.PartitionType, GPT_MS_RESERVED)) return L"Microsoft Reserved";
        if (GuidEquals(p.Gpt.PartitionType, GPT_RECOVERY)) return L"Recovery";
        if (GuidEquals(p.Gpt.PartitionType, GPT_BASIC_DATA)) return L"Basic Data";
        return L"GPT " + GuidToStringSimple(p.Gpt.PartitionType);
    }

    if (p.PartitionStyle == PARTITION_STYLE_MBR) {
        wchar_t buf[32]{};
        swprintf_s(buf, L"MBR 0x%02X", static_cast<unsigned>(p.Mbr.PartitionType));
        return buf;
    }

    return L"RAW/Unbekannt";
}

static bool QueryPartitionDisplayInfo(int diskIndex, PARTITION_STYLE& style,
                                      std::vector<PartitionDisplayInfo>& partitions) {
    style = PARTITION_STYLE_RAW;
    partitions.clear();

    Handle disk = OpenPhysicalDrive(diskIndex, false);
    if (!disk.valid()) return false;

    DWORD bytes = 64 * 1024;
    std::vector<BYTE> buffer(bytes);
    DWORD ret = 0;
    while (!DeviceIoControl(disk.h, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, nullptr, 0,
                            buffer.data(), bytes, &ret, nullptr)) {
        DWORD err = GetLastError();
        if (err != ERROR_INSUFFICIENT_BUFFER && err != ERROR_MORE_DATA) return false;
        bytes *= 2;
        if (bytes > 16 * 1024 * 1024) return false;
        buffer.assign(bytes, 0);
    }

    auto* layout = reinterpret_cast<DRIVE_LAYOUT_INFORMATION_EX*>(buffer.data());
    style = static_cast<PARTITION_STYLE>(layout->PartitionStyle);
    for (DWORD i = 0; i < layout->PartitionCount; ++i) {
        const auto& p = layout->PartitionEntry[i];
        if (p.PartitionNumber == 0 || p.PartitionLength.QuadPart <= 0) continue;

        PartitionDisplayInfo row;
        row.number = p.PartitionNumber;
        row.offset = static_cast<uint64_t>(p.StartingOffset.QuadPart);
        row.size = static_cast<uint64_t>(p.PartitionLength.QuadPart);
        row.typeName = PartitionTypeDisplay(p);
        partitions.push_back(row);
    }
    return true;
}

static int FindPartitionNumberInRows(const std::vector<PartitionDisplayInfo>& rows, const DISK_EXTENT& extent) {
    const uint64_t start = static_cast<uint64_t>(extent.StartingOffset.QuadPart);
    const uint64_t end = start + static_cast<uint64_t>(extent.ExtentLength.QuadPart);
    for (const auto& r : rows) {
        const uint64_t pStart = r.offset;
        const uint64_t pEnd = r.offset + r.size;
        if (start >= pStart && end <= pEnd) return static_cast<int>(r.number);
    }
    return -1;
}

static void EnrichPartitionsWithVolumes(int diskIndex, std::vector<PartitionDisplayInfo>& rows,
                                        uint64_t& knownUsedBytes) {
    knownUsedBytes = 0;

    wchar_t volumeName[MAX_PATH]{};
    HANDLE find = FindFirstVolumeW(volumeName, ARRAYSIZE(volumeName));
    if (find == INVALID_HANDLE_VALUE) return;

    do {
        Handle volume = OpenVolumeForExtentQuery(volumeName);
        if (!volume.valid()) continue;

        std::vector<DISK_EXTENT> extents;
        if (!QueryVolumeDiskExtents(volume.h, extents)) continue;

        std::wstring mountList = GetVolumeMountPointList(volumeName);
        uint64_t volTotal = 0, volUsed = 0;
        bool hasUsage = TryGetVolumeUsage(volumeName, mountList, volTotal, volUsed);

        for (const auto& e : extents) {
            if (e.ExtentLength.QuadPart <= 0 || e.StartingOffset.QuadPart < 0) continue;
            if (static_cast<int>(e.DiskNumber) != diskIndex) continue;

            int partNo = FindPartitionNumberInRows(rows, e);
            for (auto& row : rows) {
                if (static_cast<int>(row.number) != partNo) continue;
                row.mountPoints = mountList;
                if (hasUsage) {
                    row.hasUsage = true;
                    row.volumeTotal = volTotal;
                    row.volumeUsed = volUsed;
                    knownUsedBytes += volUsed;
                }
                break;
            }
        }
    } while (FindNextVolumeW(find, volumeName, ARRAYSIZE(volumeName)));

    FindVolumeClose(find);
}

static std::vector<DWORD> DetectWindowsDiskNumbers() {
    std::vector<DWORD> result;
    auto addUnique = [&](DWORD n) {
        if (std::find(result.begin(), result.end(), n) == result.end()) result.push_back(n);
    };

    auto addDiskNumbersForRoot = [&](const std::wstring& root) {
        if (root.size() < 3) return;
        wchar_t volumeName[MAX_PATH]{};
        if (!GetVolumeNameForVolumeMountPointW(root.c_str(), volumeName, ARRAYSIZE(volumeName))) return;
        Handle volume = OpenVolumeForExtentQuery(volumeName);
        if (!volume.valid()) return;
        std::vector<DISK_EXTENT> extents;
        if (!QueryVolumeDiskExtents(volume.h, extents)) return;
        for (const auto& e : extents) {
            if (e.ExtentLength.QuadPart > 0) addUnique(e.DiskNumber);
        }
    };

    // Laufendes Windows markieren, falls es auf einem physischen Datentraeger liegt.
    wchar_t winDir[MAX_PATH]{};
    if (GetWindowsDirectoryW(winDir, ARRAYSIZE(winDir)) > 0 && iswalpha(winDir[0]) && winDir[1] == L':') {
        std::wstring root;
        root += towupper(winDir[0]);
        root += L":\\";
        addDiskNumbersForRoot(root);
    }

    // In WinPE ist X:\ normalerweise RAM-Disk. Deshalb zusaetzlich gemountete Windows-Installationen suchen.
    DWORD drives = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if ((drives & (1u << i)) == 0) continue;
        wchar_t letter = static_cast<wchar_t>(L'A' + i);
        if (letter == L'X') continue;
        std::wstring root;
        root += letter;
        root += L":\\";
        std::wstring marker = root + L"Windows\\System32\\config\\SYSTEM";
        if (GetFileAttributesW(marker.c_str()) != INVALID_FILE_ATTRIBUTES) addDiskNumbersForRoot(root);
    }

    return result;
}

static bool DiskNumberInList(int diskIndex, const std::vector<DWORD>& list) {
    return std::find(list.begin(), list.end(), static_cast<DWORD>(diskIndex)) != list.end();
}

static void PrintKeyValue(const wchar_t* key, const std::wstring& value, ConsoleColor valueColor = ConsoleColor::Default) {
    WriteColor(std::wstring(key), ConsoleColor::Muted);
    std::wcout << L" : ";
    WriteColorLine(value, valueColor);
}

static void PrintDiskBlock(int diskIndex, bool highlightWindows) {
    DiskInfo info;
    if (!QueryDiskInfo(diskIndex, info)) {
        WriteColorLine(L"============================================================", ConsoleColor::Muted);
        WriteColor(L"Datentraeger " + std::to_wstring(diskIndex), ConsoleColor::Header);
        WriteColorLine(L"  |  nicht zugreifbar", ConsoleColor::Error);
        WriteColorLine(L"============================================================", ConsoleColor::Muted);
        return;
    }

    PARTITION_STYLE style = PARTITION_STYLE_RAW;
    std::vector<PartitionDisplayInfo> partitions;
    bool layoutOk = QueryPartitionDisplayInfo(diskIndex, style, partitions);
    uint64_t knownUsedBytes = 0;
    if (layoutOk) EnrichPartitionsWithVolumes(diskIndex, partitions, knownUsedBytes);

    WriteColorLine(L"============================================================", ConsoleColor::Muted);
    WriteColor(L"Datentraeger " + std::to_wstring(diskIndex), ConsoleColor::Header);
    if (highlightWindows) WriteColor(L"  |  SYSTEM/WINDOWS", ConsoleColor::Warning);
    std::wcout << L"\n";
    WriteColorLine(L"============================================================", ConsoleColor::Muted);

    PrintKeyValue(L"Pfad             ", PhysicalDrivePath(diskIndex));
    PrintKeyValue(L"Modell           ", TrimDisplay(info.model));
    PrintKeyValue(L"Seriennummer     ", TrimDisplay(info.serial));
    PrintKeyValue(L"Bus              ", TrimDisplay(info.bus));
    PrintKeyValue(L"Groesse gesamt   ", FormatSize(info.size));
    if (knownUsedBytes > 0) PrintKeyValue(L"Belegt erkannt   ", FormatSize(knownUsedBytes));
    else PrintKeyValue(L"Belegt erkannt   ", L"nicht ermittelbar", ConsoleColor::Muted);
    PrintKeyValue(L"Partitionsstil   ", layoutOk ? PartitionStyleName(style) : L"nicht ermittelbar");
    if (highlightWindows) {
        PrintStatusLine(L"WARNUNG", L"Auf diesem Datentraeger wurde eine Windows-Installation erkannt.", ConsoleColor::Warning);
    }

    std::wcout << L"\n";
    WriteColorLine(L"Partitionen:", ConsoleColor::Accent);
    if (!layoutOk) {
        WriteColorLine(L"  Partitionslayout konnte nicht gelesen werden.", ConsoleColor::Warning);
        return;
    }
    if (partitions.empty()) {
        WriteColorLine(L"  Keine Partitionen erkannt.", ConsoleColor::Muted);
        return;
    }

    WriteColorLine(L"  Nr.  Typ/Name                  Groesse       Belegt       Laufwerk/Mountpoint", ConsoleColor::Muted);
    WriteColorLine(L"  ---  ------------------------  ------------  -----------  ------------------", ConsoleColor::Muted);
    for (const auto& part : partitions) {
        std::wstring type = part.typeName;
        if (type.size() > 24) type = type.substr(0, 21) + L"...";
        std::wstring used = part.hasUsage ? FormatSize(part.volumeUsed) : L"-";
        std::wcout << L"  "
                   << std::setw(3) << part.number << L"  "
                   << std::left << std::setw(24) << type << std::right << L"  "
                   << std::setw(12) << FormatSize(part.size) << L"  "
                   << std::setw(11) << used << L"  "
                   << part.mountPoints << L"\n";
    }
    std::wcout << L"\n";
}

static void PrintDiskInfo(int diskIndex, const wchar_t* prefix = L"Datentraeger") {
    (void)prefix;
    std::vector<DWORD> windowsDisks = DetectWindowsDiskNumbers();
    PrintDiskBlock(diskIndex, DiskNumberInList(diskIndex, windowsDisks));
}







static bool ListPhysicalDisks() {
    Step(L"Datentraeger werden gesucht");
    bool any = false;
    std::vector<DWORD> windowsDisks = DetectWindowsDiskNumbers();
    for (int i = 0; i < 64; ++i) {
        DiskInfo info;
        if (!QueryDiskInfo(i, info)) continue;
        any = true;
        PrintDiskBlock(i, DiskNumberInList(i, windowsDisks));
    }
    if (!any) WriteColorLine(L"[FEHLER] Keine zugreifbaren physischen Datentraeger gefunden.", ConsoleColor::Error);
    return any;
}

static std::wstring PhysicalDrivePath(int index);

static std::wstring JoinDiskNumbers(const std::vector<DWORD>& disks) {
    if (disks.empty()) return L"unknown";
    std::wstring out;
    for (size_t i = 0; i < disks.size(); ++i) {
        if (i) out += L", ";
        out += L"PhysicalDrive" + std::to_wstring(disks[i]);
    }
    return out;
}

static bool IsLikelyNetworkPath(const std::wstring& path) {
    return StartsWithInsensitive(path, L"\\\\") &&
           !StartsWithInsensitive(path, L"\\\\.\\") &&
           !StartsWithInsensitive(path, L"\\\\?\\");
}

static bool GetFullPathSafe(const std::wstring& path, std::wstring& fullPath) {
    DWORD needed = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (needed == 0) return false;

    std::vector<wchar_t> buffer(needed + 2);
    DWORD got = GetFullPathNameW(path.c_str(), static_cast<DWORD>(buffer.size()), buffer.data(), nullptr);
    if (got == 0 || got >= buffer.size()) return false;

    fullPath.assign(buffer.data());
    return true;
}

static bool GetDiskNumbersForPath(const std::wstring& path, std::vector<DWORD>& diskNumbers, std::wstring& reason, bool& networkPath) {
    diskNumbers.clear();
    reason.clear();
    networkPath = false;

    std::wstring fullPath;
    if (!GetFullPathSafe(path, fullPath)) {
        reason = L"GetFullPathNameW failed";
        return false;
    }

    if (IsLikelyNetworkPath(fullPath)) {
        networkPath = true;
        reason = L"network path";
        return true;
    }

    DWORD rootLen = static_cast<DWORD>(std::max<size_t>(MAX_PATH + 4, fullPath.size() + MAX_PATH + 4));
    std::vector<wchar_t> root(rootLen);
    if (!GetVolumePathNameW(fullPath.c_str(), root.data(), rootLen)) {
        reason = L"GetVolumePathNameW failed";
        return false;
    }

    std::vector<wchar_t> volumeName(MAX_PATH + 64);
    if (!GetVolumeNameForVolumeMountPointW(root.data(), volumeName.data(), static_cast<DWORD>(volumeName.size()))) {
        reason = L"GetVolumeNameForVolumeMountPointW failed";
        return false;
    }

    std::wstring volumeDevice = volumeName.data();
    if (!volumeDevice.empty() && (volumeDevice.back() == L'\\' || volumeDevice.back() == L'/')) {
        volumeDevice.pop_back();
    }

    Handle volume(CreateFileW(volumeDevice.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!volume.valid()) {
        reason = L"Could not open volume for disk extent query";
        return false;
    }

    DWORD outSize = sizeof(VOLUME_DISK_EXTENTS) + sizeof(DISK_EXTENT) * 32;
    std::vector<BYTE> out(outSize);
    DWORD ret = 0;

    while (!DeviceIoControl(volume.h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
                            nullptr, 0, out.data(), outSize, &ret, nullptr)) {
        DWORD err = GetLastError();
        if (err != ERROR_MORE_DATA && err != ERROR_INSUFFICIENT_BUFFER) {
            reason = L"IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS failed";
            return false;
        }
        outSize *= 2;
        if (outSize > 1024 * 1024) {
            reason = L"Too many disk extents";
            return false;
        }
        out.resize(outSize);
    }

    auto* extents = reinterpret_cast<VOLUME_DISK_EXTENTS*>(out.data());
    for (DWORD i = 0; i < extents->NumberOfDiskExtents; ++i) {
        DWORD n = extents->Extents[i].DiskNumber;
        if (std::find(diskNumbers.begin(), diskNumbers.end(), n) == diskNumbers.end()) {
            diskNumbers.push_back(n);
        }
    }

    std::sort(diskNumbers.begin(), diskNumbers.end());
    if (diskNumbers.empty()) {
        reason = L"No disk extents returned";
        return false;
    }

    return true;
}

static bool PathUsesPhysicalDisk(const std::wstring& path, int diskIndex, bool& usesDisk, std::vector<DWORD>& pathDisks, bool& networkPath) {
    usesDisk = false;
    pathDisks.clear();
    networkPath = false;

    std::wstring reason;
    if (!GetDiskNumbersForPath(path, pathDisks, reason, networkPath)) {
        std::wcerr << L"[ERROR] Could not determine physical disk for image path: " << path << L"\n";
        std::wcerr << L"        Reason: " << reason << L"\n";
        return false;
    }

    if (networkPath) {
        std::wcout << L"Image path appears to be a network path. Local disk self-check skipped.\n";
        return true;
    }

    usesDisk = std::find(pathDisks.begin(), pathDisks.end(), static_cast<DWORD>(diskIndex)) != pathDisks.end();
    return true;
}

static bool EnsureImagePathNotOnDisk(const std::wstring& imagePath, int diskIndex, const wchar_t* operation) {
    bool usesDisk = false;
    bool networkPath = false;
    std::vector<DWORD> pathDisks;

    if (!PathUsesPhysicalDisk(imagePath, diskIndex, usesDisk, pathDisks, networkPath)) {
        std::wcerr << L"[ABORT] Safety check failed. Refusing to continue because the image location cannot be mapped safely.\n";
        return false;
    }

    if (!networkPath) {
        std::wcout << L"Image path disk(s): " << JoinDiskNumbers(pathDisks) << L"\n";
    }

    if (usesDisk) {
        std::wcerr << L"[ABORT] Unsafe " << operation << L" request.\n";
        std::wcerr << L"        Image path is located on " << PhysicalDrivePath(diskIndex) << L".\n";
        if (wcscmp(operation, L"backup") == 0) {
            std::wcerr << L"        You cannot store the backup image on the same disk that is being backed up.\n";
        } else {
            std::wcerr << L"        You cannot restore to the same disk that contains the image file.\n";
        }
        return false;
    }

    return true;
}
