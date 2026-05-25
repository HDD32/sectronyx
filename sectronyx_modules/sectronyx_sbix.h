#pragma once
// Implementation header for the Sectronyx single-pass application translation unit.

// SBIX image format, backup, restore and mount workflow.
// SBIX v1 chunk backend for WinPE.
// Native backup format: .sbix. Mount format only: temporary dynamic .vhdx.
// Compression path: Zstandard.
// Checksum path: BLAKE3, 32 bytes per chunk, statically linked from third_party\BLAKE3.

#include "../third_party/zstd/lib/zstd.h"
#include "../third_party/BLAKE3/c/blake3.h"

static constexpr uint32_t SBIX_DEFAULT_CHUNK_SIZE = 16u * 1024u * 1024u;
static constexpr uint32_t SBIX_COMPRESSION_NONE = 0;
static constexpr uint32_t SBIX_COMPRESSION_ZSTD = 1;
static constexpr int SBIX_ZSTD_DEFAULT_LEVEL = 1;
static constexpr int SBIX_ZSTD_MIN_LEVEL = 0;
static constexpr int SBIX_ZSTD_MAX_LEVEL = 7;
static constexpr DWORD SBIX_WRITE_BUFFER_SIZE = 16u * 1024u * 1024u;
static constexpr uint32_t SBIX_CHECKSUM_BLAKE3 = 1;
static constexpr uint32_t SBIX_FLAG_COMPRESSED = 0x00000001u;
static constexpr uint32_t SBIX_FLAG_ZERO       = 0x00000002u;
static constexpr uint32_t SBIX_FLAG_RAW        = 0x00000004u;
static constexpr uint32_t SBIX_FLAG_ENCRYPTED  = 0x00000008u; // reserved by SBIX v1 handout; not written by this build
static constexpr uint32_t SBIX_FOOTER_FLAG_COMPLETE = 0x00000001u;
static constexpr uint32_t SBIX_FOOTER_FLAG_MANIFEST_BLAKE3 = 0x00000002u;
static constexpr uint32_t SBIX_RECOVERY_VERSION = 1;
static constexpr uint32_t SBIX_INTEGRITY_NONE = 0;
static constexpr uint32_t SBIX_INTEGRITY_MANIFEST_BLAKE3 = 1;
static constexpr uint32_t SBIX_SIGNATURE_NONE = 0;
static constexpr uint32_t SBIX_SIGNATURE_BLAKE3_KEYED = 1;


static int ClampSbixZstdLevel(int level) {
    if (level < SBIX_ZSTD_MIN_LEVEL) return SBIX_ZSTD_MIN_LEVEL;
    if (level > SBIX_ZSTD_MAX_LEVEL) return SBIX_ZSTD_MAX_LEVEL;
    return level;
}

static bool SbixCompressionDisabled() {
    return ClampSbixZstdLevel(g_sbixZstdLevel) == 0;
}

static std::wstring SbixCompressionModeText() {
    int level = ClampSbixZstdLevel(g_sbixZstdLevel);
    if (level == 0) return L"RAW / no ZSTD compression";
    return L"ZSTD Level " + std::to_wstring(level);
}

static std::wstring SbixUtf8ToWide(const char* text) {
    if (!text || !*text) return L"";
    int needed = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (needed <= 0) return L"unknown";
    std::wstring out(static_cast<size_t>(needed - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text, -1, out.data(), needed);
    return out;
}

#pragma pack(push, 1)
struct SbixHeader {
    char Magic[8];
    uint32_t HeaderSize;
    uint32_t VersionMajor;
    uint32_t VersionMinor;
    uint64_t DiskSizeBytes;
    uint32_t LogicalSectorSize;
    uint32_t PhysicalSectorSize;
    uint32_t ChunkSizeBytes;
    uint32_t Compression;
    uint32_t Checksum;
    uint64_t MetadataOffset;
    uint64_t MetadataLength;
    uint64_t IndexOffset;
    uint64_t IndexLength;
    uint64_t FooterOffset;
};

struct SbixChunkHeader {
    char Magic[4];
    uint64_t LogicalOffset;
    uint32_t UncompressedSize;
    uint32_t CompressedSize;
    uint32_t Flags;
    uint8_t Blake3[32];
};

struct SbixIndexEntry {
    uint64_t LogicalOffset;
    uint64_t FileOffset;
    uint32_t LogicalSize;
    uint32_t CompressedSize;
    uint32_t Flags;
    uint8_t Blake3[32];
};

struct SbixMetadataBlock {
    char Magic[8];
    uint32_t MetadataSize;
    uint32_t FormatVersion;
    uint32_t ToolVersionMajor;
    uint32_t ToolVersionMinor;
    uint32_t ToolVersionPatch;
    uint32_t Reserved;
};

struct SbixFooter {
    char Magic[8];
    uint32_t FooterSize;
    uint32_t VersionMajor;
    uint32_t VersionMinor;
    uint32_t Flags;
    uint64_t DiskSizeBytes;
    uint64_t IndexOffset;
    uint64_t IndexLength;
    uint64_t ChunkCount;
    uint64_t FileSize;
    uint32_t IntegrityMode;
    uint32_t SignatureMode;
    uint8_t ManifestBlake3[32];
    uint8_t Signature[64]; // BLAKE3 keyed auth tag in first 32 bytes; remaining bytes must be zero
};

struct SbixRecoveryTrailer {
    char Magic[8];
    uint32_t TrailerSize;
    uint32_t RecoveryVersion;
    SbixHeader BackupHeader;
    SbixFooter BackupFooter;
    uint64_t CompletedLogicalBytes;
    uint64_t CompletedChunks;
    uint8_t TrailerBlake3[32];
};

struct SbixResumeState {
    char Magic[8];
    uint32_t StateSize;
    uint32_t StateVersion;
    uint64_t DiskSizeBytes;
    uint64_t CompletedLogicalBytes;
    uint64_t CompletedChunks;
    uint64_t PartialFileBytes;
    uint8_t HeaderBlake3[32];
};
#pragma pack(pop)

static bool IsSbixPath(const std::wstring& path) {
    std::wstring s = path;
    std::wstring suffix = L".sbix";
    std::transform(s.begin(), s.end(), s.begin(), towlower);
    if (s.size() < suffix.size()) return false;
    return s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}


static bool SbixWriteAll(HANDLE h, const void* data, DWORD bytes, const wchar_t* label) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    DWORD done = 0;
    while (done < bytes) {
        DWORD written = 0;
        DWORD want = bytes - done;
        if (!WriteFile(h, p + done, want, &written, nullptr) || written == 0) {
            PrintLastError(label);
            return false;
        }
        done += written;
    }
    return true;
}

static bool SbixReadAll(HANDLE h, void* data, DWORD bytes, const wchar_t* label) {
    uint8_t* p = static_cast<uint8_t*>(data);
    DWORD done = 0;
    while (done < bytes) {
        DWORD got = 0;
        DWORD want = bytes - done;
        if (!ReadFile(h, p + done, want, &got, nullptr) || got == 0) {
            PrintLastError(label);
            return false;
        }
        done += got;
    }
    return true;
}

struct SbixAsyncWriteSlot {
    OVERLAPPED Ov{};
    HANDLE Event = nullptr;
    std::vector<uint8_t> Buffer;
    DWORD Bytes = 0;
    uint64_t Offset = 0;
    bool Active = false;
};

class SbixBufferedWriter {
    HANDLE h_ = INVALID_HANDLE_VALUE;
    const DWORD bufferSize_ = SBIX_WRITE_BUFFER_SIZE;
    std::vector<uint8_t> buffer_;
    size_t used_ = 0;
    uint64_t pos_ = 0;
    uint64_t bufferOffset_ = 0;
    std::vector<SbixAsyncWriteSlot> slots_;

    bool completeSlot(size_t i, const wchar_t* label, bool wait) {
        SbixAsyncWriteSlot& slot = slots_[i];
        if (!slot.Active) return true;
        if (wait) {
            DWORD w = WaitForSingleObject(slot.Event, INFINITE);
            if (w != WAIT_OBJECT_0) {
                std::wcerr << L"\n[FEHLER] WaitForSingleObject failed in SBIX async writer.\n";
                return false;
            }
        }
        DWORD written = 0;
        if (!GetOverlappedResult(h_, &slot.Ov, &written, FALSE)) {
            PrintLastError(label);
            return false;
        }
        if (written != slot.Bytes) {
            std::wcerr << L"\n[WRITE ERROR] Async SBIX target write returned " << written
                       << L" bytes, expected " << slot.Bytes
                       << L" at file offset " << static_cast<unsigned long long>(slot.Offset) << L".\n";
            return false;
        }
        slot.Active = false;
        slot.Bytes = 0;
        slot.Offset = 0;
        ResetEvent(slot.Event);
        return true;
    }

    bool waitForFreeSlot(size_t& index, const wchar_t* label) {
        for (;;) {
            for (size_t i = 0; i < slots_.size(); ++i) {
                if (!slots_[i].Active) { index = i; return true; }
            }
            HANDLE events[8]{};
            size_t map[8]{};
            DWORD count = 0;
            for (size_t i = 0; i < slots_.size() && count < 8; ++i) {
                if (slots_[i].Active) {
                    events[count] = slots_[i].Event;
                    map[count] = i;
                    ++count;
                }
            }
            if (count == 0) { index = 0; return true; }
            DWORD w = WaitForMultipleObjects(count, events, FALSE, INFINITE);
            if (w < WAIT_OBJECT_0 || w >= WAIT_OBJECT_0 + count) {
                std::wcerr << L"\n[FEHLER] WaitForMultipleObjects failed in SBIX async writer.\n";
                return false;
            }
            if (!completeSlot(map[w - WAIT_OBJECT_0], label, false)) return false;
        }
    }

    bool submitCurrentBuffer(const wchar_t* label) {
        if (used_ == 0) return true;
        size_t slotIndex = 0;
        if (!waitForFreeSlot(slotIndex, label)) return false;
        SbixAsyncWriteSlot& slot = slots_[slotIndex];
        if (slot.Buffer.size() < used_) slot.Buffer.resize(bufferSize_);
        memcpy(slot.Buffer.data(), buffer_.data(), used_);
        slot.Bytes = static_cast<DWORD>(used_);
        slot.Offset = bufferOffset_;
        memset(&slot.Ov, 0, sizeof(slot.Ov));
        slot.Ov.Offset = static_cast<DWORD>(slot.Offset & 0xFFFFFFFFull);
        slot.Ov.OffsetHigh = static_cast<DWORD>((slot.Offset >> 32) & 0xFFFFFFFFull);
        slot.Ov.hEvent = slot.Event;
        ResetEvent(slot.Event);
        BOOL ok = WriteFile(h_, slot.Buffer.data(), slot.Bytes, nullptr, &slot.Ov);
        if (!ok) {
            DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING) {
                PrintLastError(label, err);
                return false;
            }
        }
        slot.Active = true;
        used_ = 0;
        return true;
    }

public:
    explicit SbixBufferedWriter(HANDLE h, size_t queueDepth = 4) : h_(h), buffer_(SBIX_WRITE_BUFFER_SIZE) {
        queueDepth = std::max<size_t>(2, std::min<size_t>(queueDepth, 8));
        slots_.resize(queueDepth);
        for (auto& slot : slots_) {
            slot.Event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (slot.Event) slot.Buffer.resize(bufferSize_);
        }
    }

    ~SbixBufferedWriter() {
        for (auto& slot : slots_) {
            if (slot.Event) CloseHandle(slot.Event);
            slot.Event = nullptr;
        }
    }

    uint64_t tell() const { return pos_; }

    bool write(const void* data, DWORD bytes, const wchar_t* label) {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        DWORD left = bytes;
        while (left > 0) {
            if (used_ == 0) bufferOffset_ = pos_;
            if (used_ == buffer_.size()) {
                if (!submitCurrentBuffer(label)) return false;
                bufferOffset_ = pos_;
            }
            const size_t space = buffer_.size() - used_;
            const DWORD take = static_cast<DWORD>(std::min<size_t>(space, left));
            memcpy(buffer_.data() + used_, p, take);
            used_ += take;
            p += take;
            left -= take;
            pos_ += take;
        }
        return true;
    }

    bool flush(const wchar_t* label) {
        if (!submitCurrentBuffer(label)) return false;
        for (size_t i = 0; i < slots_.size(); ++i) {
            if (!completeSlot(i, label, true)) return false;
        }
        return true;
    }
};

static bool SbixWriteAllAtOverlapped(HANDLE h, uint64_t offset, const void* data, DWORD bytes, const wchar_t* label) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    DWORD done = 0;
    Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event.valid()) { PrintLastError(L"CreateEvent for SBIX positioned write failed"); return false; }
    while (done < bytes) {
        OVERLAPPED ov{};
        const uint64_t at = offset + done;
        ov.Offset = static_cast<DWORD>(at & 0xFFFFFFFFull);
        ov.OffsetHigh = static_cast<DWORD>((at >> 32) & 0xFFFFFFFFull);
        ov.hEvent = event.h;
        ResetEvent(event.h);
        const DWORD want = bytes - done;
        BOOL ok = WriteFile(h, p + done, want, nullptr, &ov);
        if (!ok) {
            DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING) { PrintLastError(label, err); return false; }
        }
        DWORD written = 0;
        if (!GetOverlappedResult(h, &ov, &written, TRUE)) { PrintLastError(label); return false; }
        if (written == 0) { std::wcerr << L"\n[WRITE ERROR] Zero-byte positioned SBIX write.\n"; return false; }
        done += written;
    }
    return true;
}



static bool SbixBlake3(const uint8_t* data, DWORD bytes, uint8_t out[32]) {
    blake3_hasher hasher;
    blake3_hasher_init(&hasher);
    blake3_hasher_update(&hasher, data, static_cast<size_t>(bytes));
    blake3_hasher_finalize(&hasher, out, BLAKE3_OUT_LEN);
    return true;
}

static bool SbixBlake3ZeroBytes(uint64_t bytes, uint8_t out[32]) {
    blake3_hasher hasher;
    blake3_hasher_init(&hasher);
    uint8_t zero[4096]{};
    uint64_t left = bytes;
    while (left > 0) {
        size_t n = static_cast<size_t>(std::min<uint64_t>(left, sizeof(zero)));
        blake3_hasher_update(&hasher, zero, n);
        left -= n;
    }
    blake3_hasher_finalize(&hasher, out, BLAKE3_OUT_LEN);
    return true;
}

static bool SbixBytesAreZero(const uint8_t* data, size_t bytes) {
    for (size_t i = 0; i < bytes; ++i) {
        if (data[i] != 0) return false;
    }
    return true;
}

static bool SbixComputeManifestBlake3(const SbixHeader& header, const SbixMetadataBlock& metadata,
                                      const std::vector<SbixIndexEntry>& index, const SbixFooter& footer,
                                      uint8_t out[32]) {
    SbixFooter normalizedFooter = footer;
    memset(normalizedFooter.ManifestBlake3, 0, sizeof(normalizedFooter.ManifestBlake3));
    memset(normalizedFooter.Signature, 0, sizeof(normalizedFooter.Signature));

    blake3_hasher hasher;
    blake3_hasher_init(&hasher);
    blake3_hasher_update(&hasher, &header, sizeof(header));
    blake3_hasher_update(&hasher, &metadata, sizeof(metadata));
    if (!index.empty()) {
        blake3_hasher_update(&hasher, index.data(), index.size() * sizeof(SbixIndexEntry));
    }
    blake3_hasher_update(&hasher, &normalizedFooter, sizeof(normalizedFooter));
    blake3_hasher_finalize(&hasher, out, BLAKE3_OUT_LEN);
    return true;
}

static bool SbixComputeKeyedAuthentication(const uint8_t key[32], const uint8_t manifest[32], uint8_t out[32]) {
    blake3_hasher hasher;
    blake3_hasher_init_keyed(&hasher, key);
    static constexpr char domain[] = "SECTRONYX-SBIX-AUTH-v1";
    blake3_hasher_update(&hasher, domain, sizeof(domain) - 1);
    blake3_hasher_update(&hasher, manifest, 32);
    blake3_hasher_finalize(&hasher, out, BLAKE3_OUT_LEN);
    return true;
}


static bool SbixComputeRecoveryTrailerHash(const SbixRecoveryTrailer& trailer, uint8_t out[32]) {
    SbixRecoveryTrailer normalized = trailer;
    memset(normalized.TrailerBlake3, 0, sizeof(normalized.TrailerBlake3));
    blake3_hasher hasher;
    blake3_hasher_init(&hasher);
    blake3_hasher_update(&hasher, &normalized, sizeof(normalized));
    blake3_hasher_finalize(&hasher, out, BLAKE3_OUT_LEN);
    return true;
}

static bool SbixFooterStructLooksValid(const SbixFooter& footer, const SbixHeader& header, size_t indexCount, uint64_t fileSize) {
    return memcmp(footer.Magic, "SBIXF001", 8) == 0 &&
           footer.FooterSize == sizeof(SbixFooter) &&
           footer.VersionMajor == header.VersionMajor && footer.VersionMinor == header.VersionMinor &&
           footer.DiskSizeBytes == header.DiskSizeBytes && footer.IndexOffset == header.IndexOffset &&
           footer.IndexLength == header.IndexLength && footer.ChunkCount == static_cast<uint64_t>(indexCount) &&
           footer.FileSize == fileSize && footer.IntegrityMode == SBIX_INTEGRITY_MANIFEST_BLAKE3 &&
           (footer.SignatureMode == SBIX_SIGNATURE_NONE || footer.SignatureMode == SBIX_SIGNATURE_BLAKE3_KEYED) &&
           (footer.Flags & (SBIX_FOOTER_FLAG_COMPLETE | SBIX_FOOTER_FLAG_MANIFEST_BLAKE3)) == (SBIX_FOOTER_FLAG_COMPLETE | SBIX_FOOTER_FLAG_MANIFEST_BLAKE3);
}

static bool SbixReadRecoveryTrailer(HANDLE file, uint64_t fileSize, SbixRecoveryTrailer& trailer) {
    if (fileSize < sizeof(SbixRecoveryTrailer)) {
        std::wcerr << L"[FEHLER] SBIX-Datei ist zu klein fuer einen Recovery-Trailer.\n";
        return false;
    }
    uint64_t trailerOffset = fileSize - sizeof(SbixRecoveryTrailer);
    if (!SetFilePointer64(file, trailerOffset)) { PrintLastError(L"Seek to SBIX recovery trailer failed"); return false; }
    if (!SbixReadAll(file, &trailer, sizeof(trailer), L"Read SBIX recovery trailer failed")) return false;
    if (memcmp(trailer.Magic, "SBIXRCV1", 8) != 0 || trailer.TrailerSize != sizeof(SbixRecoveryTrailer) || trailer.RecoveryVersion != SBIX_RECOVERY_VERSION) {
        std::wcerr << L"[FEHLER] SBIX-Recovery-Trailer fehlt oder ist ungueltig.\n";
        return false;
    }
    uint8_t expected[32]{};
    if (!SbixComputeRecoveryTrailerHash(trailer, expected) || memcmp(expected, trailer.TrailerBlake3, 32) != 0) {
        std::wcerr << L"[VERIFY FAILED] SBIX-Recovery-Trailer-BLAKE3 mismatch.\n";
        return false;
    }
    return true;
}

static std::wstring SbixPartialPathFor(const std::wstring& finalPath) { return finalPath + L".partial"; }
static std::wstring SbixResumePathFor(const std::wstring& finalPath) { return finalPath + L".resume"; }

static bool SbixWriteResumeStateFile(const std::wstring& resumePath, const SbixHeader& header, uint64_t completedBytes, uint64_t completedChunks, uint64_t partialBytes) {
    SbixResumeState st{};
    memcpy(st.Magic, "SBIXRS01", 8);
    st.StateSize = sizeof(SbixResumeState);
    st.StateVersion = 1;
    st.DiskSizeBytes = header.DiskSizeBytes;
    st.CompletedLogicalBytes = completedBytes;
    st.CompletedChunks = completedChunks;
    st.PartialFileBytes = partialBytes;
    SbixBlake3(reinterpret_cast<const uint8_t*>(&header), sizeof(header), st.HeaderBlake3);
    Handle h(CreateFileW(resumePath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!h.valid()) { PrintLastError(L"Create SBIX resume state failed"); return false; }
    if (!SbixWriteAll(h.h, &st, sizeof(st), L"Write SBIX resume state failed")) return false;
    return FlushFileBuffersChecked(h.h, L"Flush SBIX resume state");
}

static void SbixDeleteIfExistsQuiet(const std::wstring& path) {
    if (path.empty()) return;
    if (!DeleteFileW(path.c_str())) {
        DWORD err = GetLastError();
        if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND) {
            PrintLastError((L"Could not remove stale file: " + path).c_str(), err);
        }
    }
}

static int SbixHexValue(wchar_t c) {
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return 10 + (c - L'a');
    if (c >= L'A' && c <= L'F') return 10 + (c - L'A');
    return -1;
}

static bool SbixParseAuthKeyHex(const wchar_t* text, std::array<uint8_t, 32>& key) {
    if (!text || wcslen(text) != 64) return false;
    for (size_t i = 0; i < 32; ++i) {
        int hi = SbixHexValue(text[i * 2]);
        int lo = SbixHexValue(text[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        key[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

[[maybe_unused]] static bool SbixLikelyIncompressibleHighEntropy(const uint8_t* data, DWORD bytes) {
    // Fast pre-check for BitLocker/LUKS/already-compressed/random-looking chunks.
    // It deliberately only skips compression when the sample is very high entropy.
    // SBIX still stores the chunk as RAW and protects it with BLAKE3.
    if (bytes < 1024u * 1024u) return false;

    constexpr DWORD SAMPLE_TARGET = 64u * 1024u;
    DWORD step = bytes / SAMPLE_TARGET;
    if (step == 0) step = 1;

    uint32_t hist[256]{};
    DWORD samples = 0;
    for (DWORD i = 0; i < bytes && samples < SAMPLE_TARGET; i += step) {
        ++hist[data[i]];
        ++samples;
    }
    if (samples < 4096) return false;

    DWORD distinct = 0;
    uint32_t maxBucket = 0;
    for (uint32_t c : hist) {
        if (c) ++distinct;
        if (c > maxBucket) maxBucket = c;
    }

    // Random/encrypted data normally has almost all byte values present and no dominant byte.
    // Compressible data usually has fewer distinct symbols or a visibly dominant bucket.
    const bool almostAllSymbols = distinct >= 240;
    const bool noDominantBucket = maxBucket < (samples / 24u); // < ~4.1%
    const bool noZeroBias = hist[0] < (samples / 64u);         // < ~1.6%
    return almostAllSymbols && noDominantBucket && noZeroBias;
}

static bool SbixCompressedPayloadWorthKeeping(DWORD compressedSize, DWORD rawSize) {
    if (compressedSize == 0 || compressedSize >= rawSize) return false;
    // Avoid compressed chunks that save almost nothing. They cost CPU on verify/restore/mount
    // and often do not help on USB targets. Keep compressed payloads only when they save at least 1% or 64 KiB.
    DWORD minSavings = std::max<DWORD>(64u * 1024u, rawSize / 100u);
    return (rawSize - compressedSize) >= minSavings;
}

[[maybe_unused]] static bool SbixIsZeroBlock(const uint8_t* data, DWORD bytes) {
    const uint64_t* q = reinterpret_cast<const uint64_t*>(data);
    DWORD qwords = bytes / sizeof(uint64_t);
    for (DWORD i = 0; i < qwords; ++i) if (q[i] != 0) return false;
    for (DWORD i = qwords * sizeof(uint64_t); i < bytes; ++i) if (data[i] != 0) return false;
    return true;
}

class SbixZstdCompressor {
    ZSTD_CCtx* cctx_ = nullptr;
    int configuredLevel_ = -999;
public:
    SbixZstdCompressor() = default;
    SbixZstdCompressor(const SbixZstdCompressor&) = delete;
    SbixZstdCompressor& operator=(const SbixZstdCompressor&) = delete;
    ~SbixZstdCompressor() { if (cctx_) ZSTD_freeCCtx(cctx_); }

    bool compress(const uint8_t* src, DWORD srcSize, std::vector<uint8_t>& dst, DWORD& dstSize) {
        size_t bound = ZSTD_compressBound(static_cast<size_t>(srcSize));
        if (bound == 0 || bound > 0xFFFFFFFFull) {
            std::wcerr << L"[FEHLER] ZSTD_compressBound fehlgeschlagen.\n";
            return false;
        }
        if (dst.size() < bound) dst.resize(bound);
        if (!cctx_) {
            cctx_ = ZSTD_createCCtx();
            if (!cctx_) {
                std::wcerr << L"[FEHLER] ZSTD_createCCtx fehlgeschlagen.\n";
                return false;
            }
        }
        const int level = ClampSbixZstdLevel(g_sbixZstdLevel);
        if (configuredLevel_ != level) {
            size_t rc = ZSTD_CCtx_setParameter(cctx_, ZSTD_c_compressionLevel, level);
            if (ZSTD_isError(rc)) {
                const char* msg = ZSTD_getErrorName(rc);
                std::wcerr << L"[FEHLER] ZSTD level setup fehlgeschlagen: " << SbixUtf8ToWide(msg ? msg : "unknown") << L"\n";
                return false;
            }
            configuredLevel_ = level;
        }
        size_t outSize = ZSTD_compress2(cctx_, dst.data(), dst.size(), src, static_cast<size_t>(srcSize));
        if (ZSTD_isError(outSize)) {
            const char* msg = ZSTD_getErrorName(outSize);
            std::wcerr << L"[FEHLER] ZSTD-Kompression fehlgeschlagen: " << SbixUtf8ToWide(msg ? msg : "unknown") << L"\n";
            return false;
        }
        if (outSize == 0 || outSize > 0xFFFFFFFFull) return false;
        dstSize = static_cast<DWORD>(outSize);
        return true;
    }
};

struct SbixChunkAnalysis {
    bool IsZero = false;
    bool LikelyIncompressible = false;
};

static SbixChunkAnalysis SbixAnalyzeChunk(const uint8_t* data, DWORD bytes) {
    SbixChunkAnalysis out{};
    if (!data || bytes == 0) return out;

    bool isZero = true;
    constexpr DWORD SAMPLE_TARGET = 64u * 1024u;
    DWORD step = bytes / SAMPLE_TARGET;
    if (step == 0) step = 1;
    uint32_t hist[256]{};
    DWORD samples = 0;
    DWORD nextSample = 0;

    const uint64_t* q = reinterpret_cast<const uint64_t*>(data);
    DWORD qwords = bytes / sizeof(uint64_t);
    for (DWORD i = 0; i < qwords; ++i) {
        if (q[i] != 0) isZero = false;
        DWORD byteEnd = (i + 1u) * static_cast<DWORD>(sizeof(uint64_t));
        while (nextSample < byteEnd && samples < SAMPLE_TARGET) {
            ++hist[data[nextSample]];
            ++samples;
            nextSample += step;
        }
    }
    for (DWORD i = qwords * sizeof(uint64_t); i < bytes; ++i) {
        if (data[i] != 0) isZero = false;
        if (i == nextSample && samples < SAMPLE_TARGET) {
            ++hist[data[i]];
            ++samples;
            nextSample += step;
        }
    }
    out.IsZero = isZero;
    if (isZero || bytes < 1024u * 1024u || samples < 4096) return out;

    DWORD distinct = 0;
    uint32_t maxBucket = 0;
    for (uint32_t c : hist) {
        if (c) ++distinct;
        if (c > maxBucket) maxBucket = c;
    }
    out.LikelyIncompressible = distinct >= 240 && maxBucket < (samples / 24u) && hist[0] < (samples / 64u);
    return out;
}


static bool SbixDecompressChunk(const uint8_t* src, DWORD srcSize, uint8_t* dst, DWORD dstSize) {
    size_t outSize = ZSTD_decompress(dst, static_cast<size_t>(dstSize), src, static_cast<size_t>(srcSize));
    if (ZSTD_isError(outSize)) {
        const char* msg = ZSTD_getErrorName(outSize);
        std::wcerr << L"[FEHLER] ZSTD-Dekompression fehlgeschlagen: " << SbixUtf8ToWide(msg ? msg : "unknown") << L"\n";
        return false;
    }
    if (outSize != static_cast<size_t>(dstSize)) {
        std::wcerr << L"[FEHLER] ZSTD decompressed size mismatch. Erwartet=" << dstSize << L" Ist=" << static_cast<unsigned long long>(outSize) << L"\n";
        return false;
    }
    return true;
}

static SbixHeader SbixMakeHeader(uint64_t diskSize, uint32_t logicalSector, uint32_t physicalSector) {
    SbixHeader h{};
    memcpy(h.Magic, "SBIX0001", 8);
    h.HeaderSize = sizeof(SbixHeader);
    h.VersionMajor = 1;
    h.VersionMinor = 2;
    h.DiskSizeBytes = diskSize;
    h.LogicalSectorSize = logicalSector;
    h.PhysicalSectorSize = physicalSector;
    h.ChunkSizeBytes = SBIX_DEFAULT_CHUNK_SIZE;
    h.Compression = SBIX_COMPRESSION_ZSTD;
    h.Checksum = SBIX_CHECKSUM_BLAKE3;
    return h;
}

static constexpr uint64_t SBIX_MAX_METADATA_LENGTH = 1024ull * 1024ull;       // 1 MiB hard cap for SBIX v1 metadata
static constexpr uint64_t SBIX_MAX_INDEX_LENGTH = 256ull * 1024ull * 1024ull; // 256 MiB hard cap for SBIX v1 index
static constexpr uint64_t SBIX_MAX_CHUNK_SIZE = 1024ull * 1024ull * 1024ull;  // defensive reader cap, writer uses 16 MiB

static bool SbixCheckedAddU64(uint64_t a, uint64_t b, uint64_t& out) {
    if (a > UINT64_MAX - b) return false;
    out = a + b;
    return true;
}

static bool SbixRangeInsideFile(uint64_t offset, uint64_t length, uint64_t fileSize, const wchar_t* label) {
    uint64_t end = 0;
    if (!SbixCheckedAddU64(offset, length, end) || end > fileSize) {
        std::wcerr << L"[FEHLER] SBIX-Range ausserhalb der Datei: " << label
                   << L" Offset=" << static_cast<unsigned long long>(offset)
                   << L" Laenge=" << static_cast<unsigned long long>(length)
                   << L" Datei=" << static_cast<unsigned long long>(fileSize) << L"\n";
        return false;
    }
    return true;
}

static bool SbixValidateHeader(const SbixHeader& h, uint64_t fileSize) {
    if (memcmp(h.Magic, "SBIX0001", 8) != 0) {
        std::wcerr << L"[FEHLER] Keine SBIX0001-Datei.\n";
        return false;
    }
    if (h.HeaderSize != sizeof(SbixHeader) || h.VersionMajor != 1 || h.VersionMinor != 2 || h.ChunkSizeBytes == 0 || h.DiskSizeBytes == 0) {
        std::wcerr << L"[FEHLER] Ungueltiger SBIX-Header.\n";
        return false;
    }
    if (fileSize < sizeof(SbixHeader) + sizeof(SbixMetadataBlock) + sizeof(SbixFooter)) {
        std::wcerr << L"[FEHLER] SBIX-Datei ist zu klein.\n";
        return false;
    }
    if (h.Checksum != SBIX_CHECKSUM_BLAKE3) {
        std::wcerr << L"[FEHLER] Diese Version erwartet SBIX v1 mit BLAKE3-Pruefsumme.\n";
        return false;
    }
    if (h.Compression != SBIX_COMPRESSION_ZSTD) {
        std::wcerr << L"[FEHLER] Unbekannter SBIX-Kompressionsmodus.\n";
        return false;
    }
    if (h.ChunkSizeBytes > SBIX_MAX_CHUNK_SIZE) {
        std::wcerr << L"[FEHLER] SBIX-Chunkgroesse ueberschreitet das Reader-Limit.\n";
        return false;
    }
    if (h.MetadataOffset != sizeof(SbixHeader) || h.MetadataLength != sizeof(SbixMetadataBlock) || h.MetadataLength > SBIX_MAX_METADATA_LENGTH) {
        std::wcerr << L"[FEHLER] SBIX-Metadata-Block fehlt oder entspricht nicht SBIX v1.\n";
        return false;
    }
    if (h.IndexOffset == 0 || h.IndexLength == 0 || (h.IndexLength % sizeof(SbixIndexEntry)) != 0 || h.IndexLength > SBIX_MAX_INDEX_LENGTH) {
        std::wcerr << L"[FEHLER] SBIX-Index fehlt, ist ungueltig oder ueberschreitet das Reader-Limit.\n";
        return false;
    }
    if (h.IndexLength > static_cast<uint64_t>(std::numeric_limits<DWORD>::max())) {
        std::wcerr << L"[FEHLER] SBIX-Index ist fuer diesen Reader zu gross.\n";
        return false;
    }
    if (h.FooterOffset == 0) {
        std::wcerr << L"[FEHLER] SBIX-Footer fehlt.\n";
        return false;
    }
    uint64_t expectedFileSize = 0;
    if (!SbixCheckedAddU64(h.FooterOffset, sizeof(SbixFooter) + sizeof(SbixRecoveryTrailer), expectedFileSize) || expectedFileSize != fileSize) {
        std::wcerr << L"[FEHLER] SBIX-Footer/Recovery-Trailer liegen nicht exakt am Dateiende.\n";
        return false;
    }
    if (!SbixRangeInsideFile(0, h.HeaderSize, fileSize, L"Header") ||
        !SbixRangeInsideFile(h.MetadataOffset, h.MetadataLength, fileSize, L"Metadata") ||
        !SbixRangeInsideFile(h.IndexOffset, h.IndexLength, fileSize, L"Index") ||
        !SbixRangeInsideFile(h.FooterOffset, sizeof(SbixFooter), fileSize, L"Footer") ||
        !SbixRangeInsideFile(h.FooterOffset + sizeof(SbixFooter), sizeof(SbixRecoveryTrailer), fileSize, L"RecoveryTrailer")) {
        return false;
    }
    uint64_t metadataEnd = 0;
    uint64_t indexEnd = 0;
    if (!SbixCheckedAddU64(h.MetadataOffset, h.MetadataLength, metadataEnd) ||
        !SbixCheckedAddU64(h.IndexOffset, h.IndexLength, indexEnd) ||
        h.MetadataOffset < h.HeaderSize || h.IndexOffset < metadataEnd || h.FooterOffset < indexEnd) {
        std::wcerr << L"[FEHLER] SBIX-Header enthaelt unsortierte oder ueberlappende Metadata/Index/Footer-Bereiche.\n";
        return false;
    }
    return true;
}

static bool SbixValidateIndex(const SbixHeader& header, const std::vector<SbixIndexEntry>& index, uint64_t fileSize) {
    if (index.empty()) {
        std::wcerr << L"[FEHLER] SBIX-Index ist leer.\n";
        return false;
    }

    uint64_t expected = 0;
    uint64_t previousPhysicalEnd = sizeof(SbixHeader) + sizeof(SbixMetadataBlock);
    bool previousPhysicalSeen = false;

    for (size_t i = 0; i < index.size(); ++i) {
        const auto& e = index[i];
        const uint32_t typeFlags = e.Flags & (SBIX_FLAG_ZERO | SBIX_FLAG_RAW | SBIX_FLAG_COMPRESSED);

        if (e.Flags & SBIX_FLAG_ENCRYPTED) {
            std::wcerr << L"[FEHLER] Verschluesselte SBIX-Chunks werden von dieser Version nicht unterstuetzt.\n";
            return false;
        }
        if ((e.Flags & ~(SBIX_FLAG_ZERO | SBIX_FLAG_RAW | SBIX_FLAG_COMPRESSED | SBIX_FLAG_ENCRYPTED)) != 0) {
            std::wcerr << L"[FEHLER] SBIX-Index enthaelt unbekannte Chunk-Flags.\n";
            return false;
        }
        if (typeFlags != SBIX_FLAG_ZERO && typeFlags != SBIX_FLAG_RAW && typeFlags != SBIX_FLAG_COMPRESSED) {
            std::wcerr << L"[FEHLER] SBIX-Chunk muss exakt einen Typ haben: zero, raw oder compressed.\n";
            return false;
        }
        if (e.LogicalOffset != expected || e.LogicalSize == 0 || e.LogicalSize > header.ChunkSizeBytes) {
            std::wcerr << L"[FEHLER] SBIX-Index ist nicht zusammenhaengend oder enthaelt ungueltige Chunkgroessen.\n";
            return false;
        }
        if (!SbixCheckedAddU64(expected, e.LogicalSize, expected) || expected > header.DiskSizeBytes) {
            std::wcerr << L"[FEHLER] SBIX-Index verursacht einen Integer-Overflow oder ueberschreitet die Imagegroesse.\n";
            return false;
        }

        if (e.Flags & SBIX_FLAG_ZERO) {
            if (e.FileOffset != 0 || e.CompressedSize != 0) {
                std::wcerr << L"[FEHLER] Ungueltiger Zero-Chunk im SBIX-Index.\n";
                return false;
            }
            uint8_t zeroDigest[32]{};
            if (!SbixBlake3ZeroBytes(e.LogicalSize, zeroDigest) || memcmp(zeroDigest, e.Blake3, 32) != 0) {
                std::wcerr << L"[FEHLER] Zero-Chunk-Digest fehlt oder passt nicht.\n";
                return false;
            }
            continue;
        }

        if ((e.Flags & SBIX_FLAG_RAW) && e.CompressedSize != e.LogicalSize) {
            std::wcerr << L"[FEHLER] Ungueltiger Raw-Chunk im SBIX-Index.\n";
            return false;
        }
        if ((e.Flags & SBIX_FLAG_COMPRESSED) && (e.CompressedSize == 0 || e.CompressedSize > e.LogicalSize)) {
            std::wcerr << L"[FEHLER] Ungueltiger komprimierter Chunk im SBIX-Index.\n";
            return false;
        }
        if (e.FileOffset < sizeof(SbixHeader) + sizeof(SbixMetadataBlock)) {
            std::wcerr << L"[FEHLER] SBIX-Chunk zeigt in Header/Metadata.\n";
            return false;
        }
        uint64_t chunkPayloadOffset = 0;
        uint64_t chunkEnd = 0;
        if (!SbixCheckedAddU64(e.FileOffset, sizeof(SbixChunkHeader), chunkPayloadOffset) ||
            !SbixCheckedAddU64(chunkPayloadOffset, e.CompressedSize, chunkEnd)) {
            std::wcerr << L"[FEHLER] SBIX-Chunk-Offset verursacht Integer-Overflow.\n";
            return false;
        }
        if (chunkEnd > fileSize) {
            std::wcerr << L"[FEHLER] SBIX-Chunk-Payload liegt ausserhalb der Datei.\n";
            return false;
        }
        if (chunkEnd > header.IndexOffset) {
            std::wcerr << L"[FEHLER] SBIX-Chunk ueberlappt Index/Footer-Bereich.\n";
            return false;
        }
        if (previousPhysicalSeen && e.FileOffset < previousPhysicalEnd) {
            std::wcerr << L"[FEHLER] SBIX-Chunk-Dateibereiche sind unsortiert oder ueberlappen sich.\n";
            return false;
        }
        previousPhysicalEnd = chunkEnd;
        previousPhysicalSeen = true;
    }

    if (expected != header.DiskSizeBytes) {
        std::wcerr << L"[FEHLER] SBIX-Index deckt die Imagegroesse nicht exakt ab.\n";
        return false;
    }
    return true;
}

static bool SbixReadHeaderAndIndex(const std::wstring& path, Handle& file, SbixHeader& header, std::vector<SbixIndexEntry>& index) {
    file.reset();
    file = Handle(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (!file.valid()) { PrintLastError(L"SBIX image could not be opened"); return false; }

    LARGE_INTEGER liSize{};
    if (!GetFileSizeEx(file.h, &liSize) || liSize.QuadPart < 0) {
        PrintLastError(L"SBIX file size could not be read");
        return false;
    }
    const uint64_t fileSize = static_cast<uint64_t>(liSize.QuadPart);

    SbixRecoveryTrailer trailer{};
    const bool trailerOk = SbixReadRecoveryTrailer(file.h, fileSize, trailer);

    SbixHeader diskHeader{};
    if (!SetFilePointer64(file.h, 0)) { PrintLastError(L"Seek to SBIX header failed"); return false; }
    if (!SbixReadAll(file.h, &diskHeader, sizeof(diskHeader), L"Read SBIX header failed")) return false;

    if (SbixValidateHeader(diskHeader, fileSize)) {
        header = diskHeader;
    } else if (trailerOk && SbixValidateHeader(trailer.BackupHeader, fileSize)) {
        std::wcerr << L"[WARNUNG] Primaerer SBIX-Header ist beschaedigt. Verwende Backup-Header aus Recovery-Trailer.\n";
        header = trailer.BackupHeader;
    } else {
        std::wcerr << L"[FEHLER] Weder primaerer Header noch Backup-Header sind verwendbar.\n";
        return false;
    }
    if (!trailerOk) return false;
    if (memcmp(&trailer.BackupHeader, &header, sizeof(SbixHeader)) != 0) {
        std::wcerr << L"[FEHLER] SBIX-Backup-Header passt nicht zum aktiven Header.\n";
        return false;
    }

    SbixMetadataBlock metadata{};
    if (!SetFilePointer64(file.h, header.MetadataOffset)) { PrintLastError(L"Seek to SBIX metadata failed"); return false; }
    if (!SbixReadAll(file.h, &metadata, sizeof(metadata), L"Read SBIX metadata failed")) return false;
    if (memcmp(metadata.Magic, "SBIXMETA", 8) != 0 || metadata.MetadataSize != sizeof(SbixMetadataBlock) || metadata.FormatVersion != 1) {
        std::wcerr << L"[FEHLER] SBIX-Metadata-Block ist ungueltig.\n";
        return false;
    }

    const uint64_t count64 = header.IndexLength / sizeof(SbixIndexEntry);
    if (count64 > static_cast<uint64_t>(std::numeric_limits<size_t>::max())) {
        std::wcerr << L"[FEHLER] SBIX-Index ist fuer diesen Prozess zu gross.\n";
        return false;
    }
    size_t count = static_cast<size_t>(count64);
    index.assign(count, SbixIndexEntry{});

    if (!SetFilePointer64(file.h, header.IndexOffset)) { PrintLastError(L"Seek to SBIX index failed"); return false; }
    if (!index.empty() && !SbixReadAll(file.h, index.data(), static_cast<DWORD>(header.IndexLength), L"Read SBIX index failed")) return false;

    if (!SbixValidateIndex(header, index, fileSize)) return false;

    SbixFooter primaryFooter{};
    if (!SetFilePointer64(file.h, header.FooterOffset)) { PrintLastError(L"Seek to SBIX footer failed"); return false; }
    if (!SbixReadAll(file.h, &primaryFooter, sizeof(primaryFooter), L"Read SBIX footer failed")) return false;

    const bool primaryFooterOk = SbixFooterStructLooksValid(primaryFooter, header, index.size(), fileSize);
    const bool backupFooterOk = SbixFooterStructLooksValid(trailer.BackupFooter, header, index.size(), fileSize);
    if (!primaryFooterOk && !backupFooterOk) {
        std::wcerr << L"[FEHLER] Weder primaerer Footer noch Recovery-Footer passen zu Header/Index/Dateigroesse.\n";
        return false;
    }
    SbixFooter footer = primaryFooterOk ? primaryFooter : trailer.BackupFooter;
    if (!primaryFooterOk && backupFooterOk) {
        std::wcerr << L"[WARNUNG] Primaerer SBIX-Footer ist beschaedigt. Verwende Recovery-Footer.\n";
    }
    if (primaryFooterOk && backupFooterOk && memcmp(&primaryFooter, &trailer.BackupFooter, sizeof(SbixFooter)) != 0) {
        std::wcerr << L"[FEHLER] Primaerer Footer und Recovery-Footer widersprechen sich.\n";
        return false;
    }

    uint8_t expectedManifest[32]{};
    if (!SbixComputeManifestBlake3(header, metadata, index, footer, expectedManifest) || memcmp(expectedManifest, footer.ManifestBlake3, 32) != 0) {
        std::wcerr << L"[VERIFY FAILED] SBIX Manifest-BLAKE3 mismatch. Header/Metadata/Index/Footer wurden veraendert oder sind beschaedigt.\n";
        return false;
    }
    if (footer.SignatureMode == SBIX_SIGNATURE_BLAKE3_KEYED) {
        if (!g_sbixAuthKeySet) {
            std::wcerr << L"[FEHLER] SBIX-Image ist authentifiziert. Zum Pruefen ist --auth-key-hex <64 Hex-Zeichen> erforderlich.\n";
            return false;
        }
        uint8_t expectedAuth[32]{};
        if (!SbixComputeKeyedAuthentication(g_sbixAuthKey.data(), footer.ManifestBlake3, expectedAuth) || memcmp(expectedAuth, footer.Signature, 32) != 0) {
            std::wcerr << L"[VERIFY FAILED] SBIX keyed authentication mismatch. Falscher Key oder manipuliertes Image.\n";
            return false;
        }
        if (!SbixBytesAreZero(footer.Signature + 32, sizeof(footer.Signature) - 32)) {
            std::wcerr << L"[FEHLER] SBIX-Footer enthaelt nicht-null reservierte Authentifizierungsbytes.\n";
            return false;
        }
    } else if (!SbixBytesAreZero(footer.Signature, sizeof(footer.Signature))) {
        std::wcerr << L"[FEHLER] SBIX-Footer enthaelt Signaturdaten, aber SignatureMode ist NONE.\n";
        return false;
    }

    if (trailer.CompletedLogicalBytes != header.DiskSizeBytes || trailer.CompletedChunks != index.size()) {
        std::wcerr << L"[FEHLER] SBIX-Recovery-Trailer meldet kein vollstaendig abgeschlossenes Backup.\n";
        return false;
    }
    return true;
}



[[maybe_unused]] static bool SbixReadChunkPayload(HANDLE sbixFile, const SbixIndexEntry& e, std::vector<uint8_t>& payload, std::vector<uint8_t>& plain) {
    if (e.Flags & SBIX_FLAG_ZERO) {
        uint8_t zeroDigest[32]{};
        if (!SbixBlake3ZeroBytes(e.LogicalSize, zeroDigest) || memcmp(zeroDigest, e.Blake3, 32) != 0) {
            std::wcerr << L"\n[VERIFY FAILED] Zero-Chunk-BLAKE3 mismatch.\n";
            return false;
        }
        plain.assign(e.LogicalSize, 0);
        return true;
    }
    if (!SetFilePointer64(sbixFile, e.FileOffset)) { PrintLastError(L"Seek SBIX chunk failed"); return false; }
    SbixChunkHeader ch{};
    if (!SbixReadAll(sbixFile, &ch, sizeof(ch), L"Read SBIX chunk header failed")) return false;
    if (memcmp(ch.Magic, "CHK1", 4) != 0 || ch.LogicalOffset != e.LogicalOffset || ch.UncompressedSize != e.LogicalSize || ch.CompressedSize != e.CompressedSize || ch.Flags != e.Flags) {
        std::wcerr << L"\n[FEHLER] SBIX chunk/index mismatch.\n";
        return false;
    }
    if (e.CompressedSize == 0 || e.CompressedSize > SBIX_DEFAULT_CHUNK_SIZE) {
        std::wcerr << L"\n[FEHLER] Ungueltige SBIX Payloadgroesse.\n";
        return false;
    }
    if (payload.size() < e.CompressedSize) payload.resize(e.CompressedSize);
    if (!SbixReadAll(sbixFile, payload.data(), e.CompressedSize, L"Read SBIX chunk data failed")) return false;

    uint8_t digest[32]{};
    if (!SbixBlake3(payload.data(), e.CompressedSize, digest)) return false;
    if (memcmp(digest, e.Blake3, 32) != 0 || memcmp(digest, ch.Blake3, 32) != 0) {
        std::wcerr << L"\n[VERIFY FAILED] SBIX chunk BLAKE3 mismatch before decompression/write.\n";
        return false;
    }

    if (plain.size() < e.LogicalSize) plain.resize(e.LogicalSize);
    if (e.Flags & SBIX_FLAG_RAW) {
        if (e.CompressedSize != e.LogicalSize) {
            std::wcerr << L"\n[FEHLER] Raw-Chunk-Groesse passt nicht.\n";
            return false;
        }
        memcpy(plain.data(), payload.data(), e.LogicalSize);
        return true;
    }
    if (e.Flags & SBIX_FLAG_COMPRESSED) {
        return SbixDecompressChunk(payload.data(), e.CompressedSize, plain.data(), e.LogicalSize);
    }

    std::wcerr << L"\n[FEHLER] SBIX-Chunk ist weder zero, raw noch compressed.\n";
    return false;
}



static constexpr uint64_t SBIX_RESUME_INTERVAL_BYTES = 1024ull * 1024ull * 1024ull; // 1 GiB
static constexpr int64_t SBIX_RESUME_INTERVAL_SECONDS = 10;

static constexpr int64_t SBIX_PROGRESS_INTERVAL_MS = 200; // max. 5 console updates/s; WinPE console writes are slow

static void SbixPrintProgressThrottled(uint64_t done, uint64_t total, const std::chrono::steady_clock::time_point& start,
                                      std::chrono::steady_clock::time_point& lastPrint, bool force = false) {
    const auto now = std::chrono::steady_clock::now();
    if (force || done == 0 || done >= total || std::chrono::duration_cast<std::chrono::milliseconds>(now - lastPrint).count() >= SBIX_PROGRESS_INTERVAL_MS) {
        PrintProgress(done, total, start, force);
        lastPrint = now;
    }
}


struct SbixBackupReadJob {
    uint64_t Seq = 0;
    uint64_t LogicalOffset = 0;
    DWORD LogicalSize = 0;
    std::vector<uint8_t> Data;
};

struct SbixBackupWriteJob {
    uint64_t Seq = 0;
    SbixIndexEntry Entry{};
    std::vector<uint8_t> Payload;
};

struct SbixBackupSharedState {
    std::mutex Mutex;
    bool Failed = false;
    std::wstring Error;
};

static void SbixSetPipelineError(SbixBackupSharedState& state, const std::wstring& error) {
    std::lock_guard<std::mutex> lock(state.Mutex);
    if (!state.Failed) {
        state.Failed = true;
        state.Error = error;
    }
}

static bool SbixPipelineFailed(SbixBackupSharedState& state) {
    std::lock_guard<std::mutex> lock(state.Mutex);
    return state.Failed;
}

static std::wstring SbixPipelineError(SbixBackupSharedState& state) {
    std::lock_guard<std::mutex> lock(state.Mutex);
    return state.Error;
}


struct SbixAsyncReadSlot {
    OVERLAPPED Ov{};
    HANDLE Event = nullptr;
    SbixBackupReadJob Job;
    bool Active = false;
};

static bool SbixSubmitAsyncRead(HANDLE h, SbixAsyncReadSlot& slot, uint64_t offset, DWORD bytes, uint64_t seq) {
    if (!slot.Event) {
        slot.Event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!slot.Event) { PrintLastError(L"CreateEvent for async SBIX read failed"); return false; }
    }
    ResetEvent(slot.Event);
    memset(&slot.Ov, 0, sizeof(slot.Ov));
    slot.Ov.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFull);
    slot.Ov.OffsetHigh = static_cast<DWORD>((offset >> 32) & 0xFFFFFFFFull);
    slot.Ov.hEvent = slot.Event;
    slot.Job = SbixBackupReadJob{};
    slot.Job.Seq = seq;
    slot.Job.LogicalOffset = offset;
    slot.Job.LogicalSize = bytes;
    slot.Job.Data.resize(bytes);

    DWORD got = 0;
    BOOL ok = ReadFile(h, slot.Job.Data.data(), bytes, &got, &slot.Ov);
    if (!ok) {
        DWORD err = GetLastError();
        if (err != ERROR_IO_PENDING) {
            PrintLastError(L"Submit overlapped SBIX source read failed", err);
            return false;
        }
    }
    slot.Active = true;
    return true;
}

static bool SbixCompleteAsyncRead(HANDLE h, SbixAsyncReadSlot& slot) {
    DWORD got = 0;
    if (!GetOverlappedResult(h, &slot.Ov, &got, FALSE)) {
        PrintLastError(L"Complete overlapped SBIX source read failed");
        return false;
    }
    if (got != slot.Job.LogicalSize) {
        std::wcerr << L"\n[READ ERROR] Overlapped SBIX source read returned " << got
                   << L" bytes, expected " << slot.Job.LogicalSize
                   << L" at offset " << static_cast<unsigned long long>(slot.Job.LogicalOffset) << L".\n";
        return false;
    }
    slot.Active = false;
    return true;
}

static void SbixCloseAsyncReadSlots(std::vector<SbixAsyncReadSlot>& slots) {
    for (auto& slot : slots) {
        if (slot.Event) {
            CloseHandle(slot.Event);
            slot.Event = nullptr;
        }
    }
}


static bool SbixProbeOverlappedRead(HANDLE h, uint64_t diskSize) {
    if (diskSize == 0) return false;
    const DWORD bytes = static_cast<DWORD>(std::min<uint64_t>(64u * 1024u, diskSize));
    std::vector<uint8_t> tmp(bytes);
    Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event.valid()) return false;
    OVERLAPPED ov{};
    ov.hEvent = event.h;
    DWORD gotNow = 0;
    BOOL ok = ReadFile(h, tmp.data(), bytes, &gotNow, &ov);
    if (!ok) {
        DWORD err = GetLastError();
        if (err != ERROR_IO_PENDING) return false;
    }
    DWORD got = 0;
    if (!GetOverlappedResult(h, &ov, &got, TRUE)) return false;
    return got == bytes;
}


template <typename T>
class SbixBoundedQueue {
public:
    explicit SbixBoundedQueue(size_t capacity) : capacity_(capacity ? capacity : 1) {}

    bool push(T&& value, SbixBackupSharedState& state) {
        std::unique_lock<std::mutex> lock(mutex_);
        cvNotFull_.wait(lock, [&]() { return closed_ || queue_.size() < capacity_ || SbixPipelineFailed(state); });
        if (closed_ || SbixPipelineFailed(state)) return false;
        queue_.push_back(std::move(value));
        cvNotEmpty_.notify_one();
        return true;
    }

    bool pop(T& value, SbixBackupSharedState& state) {
        std::unique_lock<std::mutex> lock(mutex_);
        cvNotEmpty_.wait(lock, [&]() { return closed_ || !queue_.empty() || SbixPipelineFailed(state); });
        if (queue_.empty()) return false;
        value = std::move(queue_.front());
        queue_.pop_front();
        cvNotFull_.notify_one();
        return true;
    }

    void close() {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
        cvNotEmpty_.notify_all();
        cvNotFull_.notify_all();
    }

private:
    const size_t capacity_;
    std::deque<T> queue_;
    std::mutex mutex_;
    std::condition_variable cvNotEmpty_;
    std::condition_variable cvNotFull_;
    bool closed_ = false;
};

static bool SbixBuildBackupWriteJob(SbixBackupReadJob&& readJob, SbixBackupWriteJob& writeJob, SbixZstdCompressor& zstd) {
    writeJob = SbixBackupWriteJob{};
    writeJob.Seq = readJob.Seq;
    writeJob.Entry.LogicalOffset = readJob.LogicalOffset;
    writeJob.Entry.LogicalSize = readJob.LogicalSize;

    const SbixChunkAnalysis analysis = SbixAnalyzeChunk(readJob.Data.data(), readJob.LogicalSize);
    if (analysis.IsZero) {
        DWORD chunk = readJob.LogicalSize;
        SbixIndexEntry& entry = writeJob.Entry;
        entry.FileOffset = 0;
        entry.CompressedSize = 0;
        entry.Flags = SBIX_FLAG_ZERO;
        return SbixBlake3ZeroBytes(chunk, entry.Blake3);
    }

    uint32_t storedFlags = SBIX_FLAG_RAW;
    std::vector<uint8_t> compressed;
    const bool compressionDisabled = SbixCompressionDisabled();
    const bool skipCompressionForEntropy = compressionDisabled || analysis.LikelyIncompressible;
    if (!skipCompressionForEntropy) {
        DWORD compressedSize = 0;
        if (!zstd.compress(readJob.Data.data(), readJob.LogicalSize, compressed, compressedSize)) return false;
        if (SbixCompressedPayloadWorthKeeping(compressedSize, readJob.LogicalSize)) {
            compressed.resize(compressedSize);
            writeJob.Payload = std::move(compressed);
            storedFlags = SBIX_FLAG_COMPRESSED;
        }
    }

    if (writeJob.Payload.empty()) {
        readJob.Data.resize(readJob.LogicalSize);
        writeJob.Payload = std::move(readJob.Data);
        storedFlags = SBIX_FLAG_RAW;
    }

    uint8_t digest[32]{};
    if (!SbixBlake3(writeJob.Payload.data(), static_cast<DWORD>(writeJob.Payload.size()), digest)) return false;
    writeJob.Entry.CompressedSize = static_cast<uint32_t>(writeJob.Payload.size());
    writeJob.Entry.Flags = storedFlags;
    memcpy(writeJob.Entry.Blake3, digest, 32);
    return true;
}

struct SbixRestoreReadJob {
    uint64_t Seq = 0;
    SbixIndexEntry Entry{};
    std::vector<uint8_t> Payload;
};

struct SbixRestoreWriteJob {
    uint64_t Seq = 0;
    uint64_t LogicalOffset = 0;
    DWORD LogicalSize = 0;
    bool Zero = false;
    std::vector<uint8_t> Plain;
};

static bool SbixReadRestorePayloadOnly(HANDLE sbixFile, const SbixIndexEntry& e, std::vector<uint8_t>& payload) {
    payload.clear();
    if (e.Flags & SBIX_FLAG_ZERO) {
        uint8_t zeroDigest[32]{};
        if (!SbixBlake3ZeroBytes(e.LogicalSize, zeroDigest) || memcmp(zeroDigest, e.Blake3, 32) != 0) {
            std::wcerr << L"\n[VERIFY FAILED] Zero-Chunk-BLAKE3 mismatch.\n";
            return false;
        }
        return true;
    }
    if (!SetFilePointer64(sbixFile, e.FileOffset)) { PrintLastError(L"Seek SBIX chunk failed"); return false; }
    SbixChunkHeader ch{};
    if (!SbixReadAll(sbixFile, &ch, sizeof(ch), L"Read SBIX chunk header failed")) return false;
    if (memcmp(ch.Magic, "CHK1", 4) != 0 || ch.LogicalOffset != e.LogicalOffset || ch.UncompressedSize != e.LogicalSize || ch.CompressedSize != e.CompressedSize || ch.Flags != e.Flags) {
        std::wcerr << L"\n[FEHLER] SBIX chunk/index mismatch.\n";
        return false;
    }
    if (e.CompressedSize == 0 || e.CompressedSize > SBIX_DEFAULT_CHUNK_SIZE) {
        std::wcerr << L"\n[FEHLER] Ungueltige SBIX Payloadgroesse.\n";
        return false;
    }
    payload.resize(e.CompressedSize);
    return SbixReadAll(sbixFile, payload.data(), e.CompressedSize, L"Read SBIX chunk data failed");
}

static bool SbixBuildRestoreWriteJob(SbixRestoreReadJob&& readJob, SbixRestoreWriteJob& writeJob) {
    writeJob = SbixRestoreWriteJob{};
    writeJob.Seq = readJob.Seq;
    writeJob.LogicalOffset = readJob.Entry.LogicalOffset;
    writeJob.LogicalSize = readJob.Entry.LogicalSize;

    if (readJob.Entry.Flags & SBIX_FLAG_ZERO) {
        writeJob.Zero = true;
        return true;
    }

    uint8_t digest[32]{};
    if (!SbixBlake3(readJob.Payload.data(), readJob.Entry.CompressedSize, digest)) return false;
    if (memcmp(digest, readJob.Entry.Blake3, 32) != 0) {
        std::wcerr << L"\n[VERIFY FAILED] SBIX chunk BLAKE3 mismatch before decompression/write.\n";
        return false;
    }

    writeJob.Plain.resize(readJob.Entry.LogicalSize);
    if (readJob.Entry.Flags & SBIX_FLAG_RAW) {
        if (readJob.Entry.CompressedSize != readJob.Entry.LogicalSize) {
            std::wcerr << L"\n[FEHLER] Raw-Chunk-Groesse passt nicht.\n";
            return false;
        }
        memcpy(writeJob.Plain.data(), readJob.Payload.data(), readJob.Entry.LogicalSize);
        return true;
    }
    if (readJob.Entry.Flags & SBIX_FLAG_COMPRESSED) {
        return SbixDecompressChunk(readJob.Payload.data(), readJob.Entry.CompressedSize, writeJob.Plain.data(), readJob.Entry.LogicalSize);
    }

    std::wcerr << L"\n[FEHLER] SBIX-Chunk ist weder zero, raw noch compressed.\n";
    return false;
}


template <typename T>
class SbixOrderedWindow {
    std::vector<std::optional<T>> slots_;
    uint64_t base_ = 0;
public:
    explicit SbixOrderedWindow(size_t capacity) : slots_(std::max<size_t>(capacity, 1)) {}

    bool put(uint64_t seq, T&& value) {
        if (seq < base_) return false;
        uint64_t delta = seq - base_;
        if (delta >= slots_.size()) slots_.resize(static_cast<size_t>(delta + 1));
        auto& slot = slots_[static_cast<size_t>(delta)];
        if (slot.has_value()) return false;
        slot.emplace(std::move(value));
        return true;
    }

    T* front(uint64_t expectedSeq) {
        if (expectedSeq != base_ || slots_.empty() || !slots_[0].has_value()) return nullptr;
        return &(*slots_[0]);
    }

    void pop_front() {
        if (slots_.empty()) return;

        // Advance exactly one sequence number.
        // Do NOT skip empty slots behind the front: workers complete chunks out of order.
        // If seq 2 is present and seq 1 is still running, skipping the empty slot for seq 1
        // would move base_ to 2 and make the later seq 1 look stale.
        slots_[0].reset();
        slots_.erase(slots_.begin());
        ++base_;
        if (slots_.empty()) slots_.resize(1);
    }
};

static bool WriteSbixPayloadToRawHandle(HANDLE sbixFile, const SbixHeader& header, const std::vector<SbixIndexEntry>& index, HANDLE rawTarget, bool rawTargetOverlapped, bool writeZeroChunks, const wchar_t* writeLabel) {
    const unsigned hw = std::max(2u, std::thread::hardware_concurrency());
    const unsigned workerCount = std::max(2u, std::min(16u, hw > 2u ? hw - 1u : 2u));
    const size_t queueDepth = static_cast<size_t>(workerCount) * 2u;
    std::wcout << L"Restore pipeline: 1 reader, " << workerCount << L" workers, 1 ordered writer\n";

    SbixBackupSharedState pipelineState;
    SbixBoundedQueue<SbixRestoreReadJob> readQueue(queueDepth);
    SbixBoundedQueue<SbixRestoreWriteJob> writeQueue(queueDepth);

    std::thread reader([&]() {
        for (uint64_t i = 0; i < static_cast<uint64_t>(index.size()) && !SbixPipelineFailed(pipelineState); ++i) {
            SbixRestoreReadJob job;
            job.Seq = i;
            job.Entry = index[static_cast<size_t>(i)];
            if (!SbixReadRestorePayloadOnly(sbixFile, job.Entry, job.Payload)) {
                SbixSetPipelineError(pipelineState, L"SBIX restore reader failed");
                break;
            }
            if (!readQueue.push(std::move(job), pipelineState)) break;
        }
        readQueue.close();
    });

    std::vector<std::thread> workers;
    workers.reserve(workerCount);
    for (unsigned i = 0; i < workerCount; ++i) {
        workers.emplace_back([&]() {
            SbixRestoreReadJob readJob;
            while (readQueue.pop(readJob, pipelineState)) {
                SbixRestoreWriteJob writeJob;
                if (!SbixBuildRestoreWriteJob(std::move(readJob), writeJob)) {
                    SbixSetPipelineError(pipelineState, L"SBIX restore worker failed while verifying/decompressing a chunk");
                    break;
                }
                if (!writeQueue.push(std::move(writeJob), pipelineState)) break;
            }
        });
    }

    std::thread closer([&]() {
        for (auto& t : workers) {
            if (t.joinable()) t.join();
        }
        writeQueue.close();
    });

    std::vector<uint8_t> zero(SBIX_DEFAULT_CHUNK_SIZE, 0);
    SbixOrderedWindow<SbixRestoreWriteJob> pending(queueDepth + workerCount + 8u);
    uint64_t expectedSeq = 0;
    uint64_t done = 0;
    auto start = std::chrono::steady_clock::now();
    auto lastProgress = start;
    SbixPrintProgressThrottled(0, header.DiskSizeBytes, start, lastProgress, true);

    auto writeOneJob = [&](SbixRestoreWriteJob& job) -> bool {
        if (job.Zero) {
            if (writeZeroChunks) {
                uint64_t left = job.LogicalSize;
                uint64_t at = job.LogicalOffset;
                while (left > 0) {
                    DWORD n = static_cast<DWORD>(std::min<uint64_t>(zero.size(), left));
                    if (rawTargetOverlapped) {
                        if (!SbixWriteAllAtOverlapped(rawTarget, at, zero.data(), n, writeLabel)) return false;
                    } else {
                        if (!SetFilePointer64(rawTarget, at)) { PrintLastError(L"Seek raw SBIX target failed"); return false; }
                        if (!SbixWriteAll(rawTarget, zero.data(), n, writeLabel)) return false;
                    }
                    at += n;
                    left -= n;
                }
            }
        } else {
            if (job.Plain.size() != job.LogicalSize) {
                std::wcerr << L"\n[FEHLER] Restore plain chunk size mismatch.\n";
                return false;
            }
            if (rawTargetOverlapped) {
                if (!SbixWriteAllAtOverlapped(rawTarget, job.LogicalOffset, job.Plain.data(), job.LogicalSize, writeLabel)) return false;
            } else {
                if (!SetFilePointer64(rawTarget, job.LogicalOffset)) { PrintLastError(L"Seek raw SBIX target failed"); return false; }
                if (!SbixWriteAll(rawTarget, job.Plain.data(), job.LogicalSize, writeLabel)) return false;
            }
        }
        done += job.LogicalSize;
        SbixPrintProgressThrottled(done, header.DiskSizeBytes, start, lastProgress);
        return true;
    };

    SbixRestoreWriteJob completed;
    while (writeQueue.pop(completed, pipelineState)) {
        if (!pending.put(completed.Seq, std::move(completed))) {
            SbixSetPipelineError(pipelineState, L"SBIX restore ordered window received a duplicate or stale chunk");
            break;
        }
        for (;;) {
            SbixRestoreWriteJob* job = pending.front(expectedSeq);
            if (!job) break;
            if (!writeOneJob(*job)) {
                SbixSetPipelineError(pipelineState, L"SBIX restore ordered writer failed");
                readQueue.close();
                writeQueue.close();
                break;
            }
            pending.pop_front();
            ++expectedSeq;
        }
        if (SbixPipelineFailed(pipelineState)) break;
    }

    readQueue.close();
    writeQueue.close();
    if (reader.joinable()) reader.join();
    if (closer.joinable()) closer.join();

    if (SbixPipelineFailed(pipelineState) || done != header.DiskSizeBytes || expectedSeq != index.size()) {
        std::wstring err = SbixPipelineError(pipelineState);
        std::wcerr << L"\n[FEHLER] SBIX restore pipeline failed" << (err.empty() ? L"." : L": ") << err << L"\n";
        return false;
    }

    SbixPrintProgressThrottled(done, header.DiskSizeBytes, start, lastProgress, true);
    std::wcout << L"\n";
    return true;
}

static bool BackupDiskToSbix(int diskIndex, const std::wstring& imagePath) {
    Step(L"Opening source physical disk");
    Handle src = OpenPhysicalDrive(diskIndex, false);
    if (!src.valid()) { PrintLastError(L"Source disk could not be opened"); return false; }

    uint64_t diskSize = 0;
    if (!GetDiskLength(src.h, diskSize)) { PrintLastError(L"Could not read source disk size"); return false; }

    uint32_t logicalSector = 0;
    if (!GetLogicalSectorSizeChecked(src.h, logicalSector, L"SBIX source disk")) return false;
    uint32_t physicalSector = logicalSector;

    PrintDiskInfo(diskIndex, L"Source");
    std::wcout << L"Size   : " << FormatSize(diskSize) << L"\n";
    std::wcout << L"Sector : " << logicalSector << L" bytes logical\n";
    std::wcout << L"Target : " << imagePath << L"\n";
    std::wcout << L"Format : SBIX0001, 16 MiB chunks, " << SbixCompressionModeText() << L", Zero-Chunks, BLAKE3 chunk checksums, Manifest-BLAKE3" << (g_sbixAuthKeySet ? L", keyed auth" : L"") << L"\n";

    if (!EnsureImagePathNotOnDisk(imagePath, diskIndex, L"sbix backup")) return false;
    const std::wstring partialPath = SbixPartialPathFor(imagePath);
    const std::wstring resumePath = SbixResumePathFor(imagePath);
    if (FileExists(imagePath) || FileExists(partialPath) || FileExists(resumePath)) {
        std::wcout << L"\nWARNUNG: Ziel-/Partial-/Resume-Dateien existieren bereits und wuerden ersetzt:\n";
        if (FileExists(imagePath)) std::wcout << L"  " << imagePath << L"\n";
        if (FileExists(partialPath)) std::wcout << L"  " << partialPath << L"\n";
        if (FileExists(resumePath)) std::wcout << L"  " << resumePath << L"\n";
        if (!AskYesNo(L"Vorhandene Ziel-/Partial-/Resume-Dateien loeschen und fortfahren?")) return false;
        SbixDeleteIfExistsQuiet(imagePath);
        SbixDeleteIfExistsQuiet(partialPath);
        SbixDeleteIfExistsQuiet(resumePath);
    }
    if (!AskYesNo(L"SBIX-Backup jetzt starten?")) return false;

    // Reopen the source disk for explicit-offset OVERLAPPED reads. The first handle above is kept
    // synchronous for probing because older WinPE storage stacks are less forgiving there.
    src.reset();
    src = OpenPhysicalDriveAccess(diskIndex, GENERIC_READ, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OVERLAPPED);
    if (!src.valid()) { PrintLastError(L"Source disk could not be reopened for overlapped reads"); return false; }

    Handle out(CreateFileW(partialPath.c_str(), GENERIC_WRITE | GENERIC_READ, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OVERLAPPED, nullptr));
    if (!out.valid()) { PrintLastError(L"SBIX partial target could not be created"); return false; }

    SbixHeader header = SbixMakeHeader(diskSize, logicalSector, physicalSector);
    SbixBufferedWriter writer(out.h, 4);
    if (!writer.write(&header, sizeof(header), L"Write SBIX header failed")) return false;

    SbixMetadataBlock metadata{};
    memcpy(metadata.Magic, "SBIXMETA", 8);
    metadata.MetadataSize = sizeof(SbixMetadataBlock);
    metadata.FormatVersion = 1;
    metadata.ToolVersionMajor = 0;
    metadata.ToolVersionMinor = 1;
    metadata.ToolVersionPatch = 0;
    metadata.Reserved = 0;
    header.MetadataOffset = writer.tell();
    header.MetadataLength = sizeof(SbixMetadataBlock);
    if (!writer.write(&metadata, sizeof(metadata), L"Write SBIX metadata block failed")) return false;

    const uint64_t totalChunks = (diskSize + SBIX_DEFAULT_CHUNK_SIZE - 1) / SBIX_DEFAULT_CHUNK_SIZE;
    const unsigned hw = std::max(2u, std::thread::hardware_concurrency());
    const unsigned workerCount = std::max(2u, std::min(8u, hw > 2u ? hw - 1u : 2u));
    const size_t asyncReadDepth = std::max<size_t>(4u, std::min<size_t>(8u, static_cast<size_t>(workerCount)));
    const size_t readQueueDepth = asyncReadDepth * 2u;
    const size_t writeQueueDepth = static_cast<size_t>(workerCount) * 2u;
    bool useOverlappedReads = SbixProbeOverlappedRead(src.h, diskSize);
    if (!useOverlappedReads) {
        std::wcerr << L"[WARNUNG] WinPE/Treiber akzeptiert keine stabilen OVERLAPPED PhysicalDrive-Reads. Fallback auf synchronen Reader, Worker/Writer bleiben gepipelined.\n";
        src.reset();
        src = OpenPhysicalDriveAccess(diskIndex, GENERIC_READ, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN);
        if (!src.valid()) { PrintLastError(L"Source disk could not be reopened for synchronous fallback reads"); return false; }
    }
    std::wcout << L"Pipeline: " << (useOverlappedReads ? L"OVERLAPPED reader" : L"sync fallback reader")
               << L" QD " << (useOverlappedReads ? asyncReadDepth : 1u)
               << L", " << workerCount << L" workers, OVERLAPPED ordered image writer QD 4; Resume flush every 1 GiB or 10 s\n";

    SbixBackupSharedState pipelineState;
    SbixBoundedQueue<SbixBackupReadJob> readQueue(readQueueDepth);
    SbixBoundedQueue<SbixBackupWriteJob> writeQueue(writeQueueDepth);

    std::thread reader([&]() {
        auto runSyncReader = [&]() -> bool {
            uint64_t nextOffset = 0;
            uint64_t nextSeq = 0;
            while (nextOffset < diskSize && !SbixPipelineFailed(pipelineState)) {
                DWORD bytes = static_cast<DWORD>(std::min<uint64_t>(SBIX_DEFAULT_CHUNK_SIZE, diskSize - nextOffset));
                SbixBackupReadJob job;
                job.Seq = nextSeq++;
                job.LogicalOffset = nextOffset;
                job.LogicalSize = bytes;
                job.Data.resize(bytes);
                if (!ReliableReadExactAt(src.h, nextOffset, job.Data.data(), bytes, L"SBIX source disk read failed")) return false;
                if (!readQueue.push(std::move(job), pipelineState)) return false;
                nextOffset += bytes;
            }
            return true;
        };

        auto runAsyncReader = [&]() -> bool {
            const DWORD qd = static_cast<DWORD>(asyncReadDepth);
            std::vector<SbixAsyncReadSlot> slots(qd);
            uint64_t nextOffset = 0;
            uint64_t nextSeq = 0;
            DWORD active = 0;

            auto submitMore = [&]() -> bool {
                for (;;) {
                    if (active >= qd || nextOffset >= diskSize || SbixPipelineFailed(pipelineState)) break;
                    SbixAsyncReadSlot* freeSlot = nullptr;
                    for (auto& slot : slots) {
                        if (!slot.Active) { freeSlot = &slot; break; }
                    }
                    if (!freeSlot) break;
                    DWORD bytes = static_cast<DWORD>(std::min<uint64_t>(SBIX_DEFAULT_CHUNK_SIZE, diskSize - nextOffset));
                    if (!SbixSubmitAsyncRead(src.h, *freeSlot, nextOffset, bytes, nextSeq)) return false;
                    ++active;
                    ++nextSeq;
                    nextOffset += bytes;
                }
                return true;
            };

            if (!submitMore()) { SbixCloseAsyncReadSlots(slots); return false; }
            while (active > 0 && !SbixPipelineFailed(pipelineState)) {
                HANDLE events[8]{};
                SbixAsyncReadSlot* activeSlots[8]{};
                DWORD count = 0;
                for (auto& slot : slots) {
                    if (slot.Active) {
                        events[count] = slot.Event;
                        activeSlots[count] = &slot;
                        ++count;
                    }
                }
                if (count == 0) break;
                DWORD wait = WaitForMultipleObjects(count, events, FALSE, INFINITE);
                if (wait < WAIT_OBJECT_0 || wait >= WAIT_OBJECT_0 + count) {
                    SbixCloseAsyncReadSlots(slots);
                    return false;
                }
                SbixAsyncReadSlot& slot = *activeSlots[wait - WAIT_OBJECT_0];
                if (!SbixCompleteAsyncRead(src.h, slot)) {
                    SbixCloseAsyncReadSlots(slots);
                    return false;
                }
                --active;
                if (!readQueue.push(std::move(slot.Job), pipelineState)) break;
                if (!submitMore()) { SbixCloseAsyncReadSlots(slots); return false; }
            }
            SbixCloseAsyncReadSlots(slots);
            return true;
        };

        bool ok = useOverlappedReads ? runAsyncReader() : runSyncReader();
        if (!ok) SbixSetPipelineError(pipelineState, useOverlappedReads ? L"SBIX overlapped source reader failed" : L"SBIX synchronous source reader failed");
        readQueue.close();
    });

    std::vector<std::thread> workers;
    workers.reserve(workerCount);
    for (unsigned i = 0; i < workerCount; ++i) {
        workers.emplace_back([&]() {
            SbixZstdCompressor zstd;
            SbixBackupReadJob readJob;
            while (readQueue.pop(readJob, pipelineState)) {
                SbixBackupWriteJob writeJob;
                if (!SbixBuildBackupWriteJob(std::move(readJob), writeJob, zstd)) {
                    SbixSetPipelineError(pipelineState, L"SBIX worker failed while hashing/compressing a chunk");
                    break;
                }
                if (!writeQueue.push(std::move(writeJob), pipelineState)) break;
            }
        });
    }

    std::thread closer([&]() {
        for (auto& t : workers) {
            if (t.joinable()) t.join();
        }
        writeQueue.close();
    });

    std::vector<SbixIndexEntry> index;
    index.reserve(static_cast<size_t>(std::min<uint64_t>(totalChunks, static_cast<uint64_t>(std::numeric_limits<size_t>::max() / sizeof(SbixIndexEntry)))));
    SbixOrderedWindow<SbixBackupWriteJob> pending(writeQueueDepth + workerCount + 8u);
    uint64_t expectedSeq = 0;
    uint64_t done = 0;
    uint64_t nextResumeAt = SBIX_RESUME_INTERVAL_BYTES;
    auto start = std::chrono::steady_clock::now();
    auto lastResume = start;
    auto lastProgress = start;
    SbixPrintProgressThrottled(0, diskSize, start, lastProgress, true);

    auto writeOneJob = [&](SbixBackupWriteJob& job) -> bool {
        SbixIndexEntry entry = job.Entry;
        if (!(entry.Flags & SBIX_FLAG_ZERO)) {
            if (job.Payload.size() > std::numeric_limits<DWORD>::max()) {
                std::wcerr << L"\n[FEHLER] SBIX Payload too large.\n";
                return false;
            }
            entry.FileOffset = writer.tell();
            SbixChunkHeader ch{};
            memcpy(ch.Magic, "CHK1", 4);
            ch.LogicalOffset = entry.LogicalOffset;
            ch.UncompressedSize = entry.LogicalSize;
            ch.CompressedSize = entry.CompressedSize;
            ch.Flags = entry.Flags;
            memcpy(ch.Blake3, entry.Blake3, 32);
            if (!writer.write(&ch, sizeof(ch), L"Write SBIX chunk header failed")) return false;
            if (!writer.write(job.Payload.data(), static_cast<DWORD>(job.Payload.size()), L"Write SBIX chunk data failed")) return false;
        }
        index.push_back(entry);
        done += entry.LogicalSize;
        const auto now = std::chrono::steady_clock::now();
        const bool byteInterval = done >= nextResumeAt;
        const bool timeInterval = std::chrono::duration_cast<std::chrono::seconds>(now - lastResume).count() >= SBIX_RESUME_INTERVAL_SECONDS;
        if (byteInterval || timeInterval || done == diskSize) {
            if (!writer.flush(L"Flush SBIX partial before resume-state update")) return false;
            if (!SbixWriteResumeStateFile(resumePath, header, done, static_cast<uint64_t>(index.size()), writer.tell())) return false;
            while (nextResumeAt <= done) nextResumeAt += SBIX_RESUME_INTERVAL_BYTES;
            lastResume = now;
        }
        SbixPrintProgressThrottled(done, diskSize, start, lastProgress);
        return true;
    };

    SbixBackupWriteJob completed;
    while (writeQueue.pop(completed, pipelineState)) {
        if (!pending.put(completed.Seq, std::move(completed))) {
            SbixSetPipelineError(pipelineState, L"SBIX ordered window received a duplicate or stale chunk");
            break;
        }
        for (;;) {
            SbixBackupWriteJob* job = pending.front(expectedSeq);
            if (!job) break;
            if (!writeOneJob(*job)) {
                SbixSetPipelineError(pipelineState, L"SBIX ordered writer failed");
                readQueue.close();
                writeQueue.close();
                break;
            }
            pending.pop_front();
            ++expectedSeq;
        }
        if (SbixPipelineFailed(pipelineState)) break;
    }

    readQueue.close();
    writeQueue.close();
    if (reader.joinable()) reader.join();
    if (closer.joinable()) closer.join();

    if (SbixPipelineFailed(pipelineState) || done != diskSize || expectedSeq != totalChunks) {
        std::wstring err = SbixPipelineError(pipelineState);
        std::wcerr << L"\n[FEHLER] SBIX backup pipeline failed" << (err.empty() ? L"." : L": ") << err << L"\n";
        return false;
    }

    SbixPrintProgressThrottled(done, diskSize, start, lastProgress, true);
    std::wcout << L"\n";

    header.IndexOffset = writer.tell();
    header.IndexLength = static_cast<uint64_t>(index.size()) * sizeof(SbixIndexEntry);
    if (!index.empty() && !writer.write(index.data(), static_cast<DWORD>(header.IndexLength), L"Write SBIX index failed")) return false;

    header.FooterOffset = writer.tell();
    SbixFooter footer{};
    memcpy(footer.Magic, "SBIXF001", 8);
    footer.FooterSize = sizeof(SbixFooter);
    footer.VersionMajor = 1;
    footer.VersionMinor = header.VersionMinor;
    footer.Flags = SBIX_FOOTER_FLAG_COMPLETE | SBIX_FOOTER_FLAG_MANIFEST_BLAKE3;
    footer.DiskSizeBytes = diskSize;
    footer.IndexOffset = header.IndexOffset;
    footer.IndexLength = header.IndexLength;
    footer.ChunkCount = static_cast<uint64_t>(index.size());
    footer.FileSize = header.FooterOffset + sizeof(SbixFooter) + sizeof(SbixRecoveryTrailer);
    footer.IntegrityMode = SBIX_INTEGRITY_MANIFEST_BLAKE3;
    footer.SignatureMode = g_sbixAuthKeySet ? SBIX_SIGNATURE_BLAKE3_KEYED : SBIX_SIGNATURE_NONE;
    memset(footer.Signature, 0, sizeof(footer.Signature));
    memset(footer.ManifestBlake3, 0, sizeof(footer.ManifestBlake3));
    if (!SbixComputeManifestBlake3(header, metadata, index, footer, footer.ManifestBlake3)) return false;
    if (g_sbixAuthKeySet) {
        if (!SbixComputeKeyedAuthentication(g_sbixAuthKey.data(), footer.ManifestBlake3, footer.Signature)) return false;
    }
    if (!writer.write(&footer, sizeof(footer), L"Write SBIX footer failed")) return false;

    SbixRecoveryTrailer trailer{};
    memcpy(trailer.Magic, "SBIXRCV1", 8);
    trailer.TrailerSize = sizeof(SbixRecoveryTrailer);
    trailer.RecoveryVersion = SBIX_RECOVERY_VERSION;
    trailer.BackupHeader = header;
    trailer.BackupFooter = footer;
    trailer.CompletedLogicalBytes = diskSize;
    trailer.CompletedChunks = static_cast<uint64_t>(index.size());
    memset(trailer.TrailerBlake3, 0, sizeof(trailer.TrailerBlake3));
    if (!SbixComputeRecoveryTrailerHash(trailer, trailer.TrailerBlake3)) return false;
    if (!writer.write(&trailer, sizeof(trailer), L"Write SBIX recovery trailer failed")) return false;
    if (!writer.flush(L"Flush buffered SBIX writes before header rewrite")) return false;

    if (!SbixWriteAllAtOverlapped(out.h, 0, &header, sizeof(header), L"Rewrite SBIX header failed")) return false;
    if (!FlushFileBuffersChecked(out.h, L"Flush SBIX partial image")) return false;
    out.reset();

    if (!MoveFileExW(partialPath.c_str(), imagePath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        PrintLastError(L"Finalize SBIX image failed");
        return false;
    }
    SbixDeleteIfExistsQuiet(resumePath);

    std::wcout << L"SBIX backup completed. Chunks: " << index.size() << L"\n";
    return true;
}

static bool VerifySbixImage(const std::wstring& imagePath) {
    Step(L"Opening SBIX image");
    Handle file;
    SbixHeader header{};
    std::vector<SbixIndexEntry> index;
    if (!SbixReadHeaderAndIndex(imagePath, file, header, index)) return false;

    const unsigned hw = std::max(2u, std::thread::hardware_concurrency());
    const unsigned workerCount = std::max(2u, std::min(8u, hw > 2u ? hw - 1u : 2u));
    const size_t queueDepth = static_cast<size_t>(workerCount) * 2u;
    std::wcout << L"Verify pipeline: 1 reader, " << workerCount << L" workers\n";

    SbixBackupSharedState pipelineState;
    SbixBoundedQueue<SbixRestoreReadJob> readQueue(queueDepth);
    SbixBoundedQueue<SbixRestoreWriteJob> doneQueue(queueDepth);

    std::thread reader([&]() {
        for (uint64_t i = 0; i < static_cast<uint64_t>(index.size()) && !SbixPipelineFailed(pipelineState); ++i) {
            SbixRestoreReadJob job;
            job.Seq = i;
            job.Entry = index[static_cast<size_t>(i)];
            if (!SbixReadRestorePayloadOnly(file.h, job.Entry, job.Payload)) {
                SbixSetPipelineError(pipelineState, L"SBIX verify reader failed");
                break;
            }
            if (!readQueue.push(std::move(job), pipelineState)) break;
        }
        readQueue.close();
    });

    std::vector<std::thread> workers;
    workers.reserve(workerCount);
    for (unsigned i = 0; i < workerCount; ++i) {
        workers.emplace_back([&]() {
            SbixRestoreReadJob readJob;
            while (readQueue.pop(readJob, pipelineState)) {
                SbixRestoreWriteJob verifiedJob;
                if (!SbixBuildRestoreWriteJob(std::move(readJob), verifiedJob)) {
                    SbixSetPipelineError(pipelineState, L"SBIX verify worker failed while hashing/decompressing a chunk");
                    break;
                }
                verifiedJob.Plain.clear();
                if (!doneQueue.push(std::move(verifiedJob), pipelineState)) break;
            }
        });
    }

    std::thread closer([&]() {
        for (auto& t : workers) {
            if (t.joinable()) t.join();
        }
        doneQueue.close();
    });

    uint64_t verified = 0;
    uint64_t completed = 0;
    auto start = std::chrono::steady_clock::now();
    auto lastProgress = start;
    SbixPrintProgressThrottled(0, header.DiskSizeBytes, start, lastProgress, true);

    SbixRestoreWriteJob job;
    while (doneQueue.pop(job, pipelineState)) {
        verified += job.LogicalSize;
        ++completed;
        SbixPrintProgressThrottled(verified, header.DiskSizeBytes, start, lastProgress);
        if (SbixPipelineFailed(pipelineState)) break;
    }

    readQueue.close();
    doneQueue.close();
    if (reader.joinable()) reader.join();
    if (closer.joinable()) closer.join();

    if (SbixPipelineFailed(pipelineState) || verified != header.DiskSizeBytes || completed != index.size()) {
        std::wstring err = SbixPipelineError(pipelineState);
        std::wcerr << L"\n[FEHLER] SBIX verify pipeline failed" << (err.empty() ? L"." : L": ") << err << L"\n";
        return false;
    }
    SbixPrintProgressThrottled(header.DiskSizeBytes, header.DiskSizeBytes, start, lastProgress, true);
    std::wcout << L"\nSBIX verify completed. Manifest-BLAKE3 OK, optionale Authentifizierung OK, Zero-Chunk-Digests OK, Chunk-BLAKE3 OK, ZSTD decompression OK.\n";
    return true;
}

static bool RestoreSbixToDisk(const std::wstring& imagePath, int targetDiskIndex) {
    if (!EnsureImagePathNotOnDisk(imagePath, targetDiskIndex, L"sbix restore")) return false;
    if (!IsRunningInWinPE()) {
        std::vector<DWORD> windowsDisks = DetectWindowsDiskNumbers();
        if (std::find(windowsDisks.begin(), windowsDisks.end(), static_cast<DWORD>(targetDiskIndex)) != windowsDisks.end()) {
            std::wcerr << L"[ABORT] Restore auf die aktuell laufende Windows-Systemdisk ist ausserhalb WinPE gesperrt.\n";
            return false;
        }
    }

    Step(L"Opening SBIX image");
    Handle file;
    SbixHeader header{};
    std::vector<SbixIndexEntry> index;
    if (!SbixReadHeaderAndIndex(imagePath, file, header, index)) return false;

    PrintDiskInfo(targetDiskIndex, L"Target");
    DiskInfo targetInfo;
    if (!QueryDiskInfo(targetDiskIndex, targetInfo) || targetInfo.size == 0) {
        std::wcerr << L"[ABORT] Target disk size could not be determined.\n";
        return false;
    }
    if (targetInfo.size < header.DiskSizeBytes) {
        std::wcerr << L"[ABORT] Target disk is smaller than SBIX image.\n";
        return false;
    }

    Handle sectorProbe = OpenPhysicalDrive(targetDiskIndex, false);
    if (!sectorProbe.valid()) { PrintLastError(L"Could not open target disk for sector check"); return false; }
    uint32_t targetSector = 0;
    if (!GetLogicalSectorSizeChecked(sectorProbe.h, targetSector, L"SBIX target disk")) return false;
    sectorProbe.reset();
    if (targetSector != header.LogicalSectorSize) {
        std::wcerr << L"[ABORT] Logical sector size mismatch. Image=" << header.LogicalSectorSize << L" Target=" << targetSector << L"\n";
        return false;
    }

    std::wcout << L"Image size  : " << FormatSize(header.DiskSizeBytes) << L"\n";
    std::wcout << L"Target disk : " << PhysicalDrivePath(targetDiskIndex) << L"\n";
    std::wcout << L"Target size : " << FormatSize(targetInfo.size) << L"\n";
    std::wcout << L"Chunks      : " << index.size() << L"\n";

    if (g_dryRun) {
        std::wcout << L"Dry-run completed. No data was written.\n";
        return true;
    }
    if (!AskDeleteConfirmation(L"PHYSICALDRIVE" + std::to_wstring(targetDiskIndex))) return false;

    Step(L"Preparing target disk for SBIX restore");
    PreparedRestoreTarget preparedTarget;
    if (!PrepareDiskForRestore(targetDiskIndex, preparedTarget)) return false;
    Handle& dst = preparedTarget.disk;
    TargetVolumeLockResult& lockedTargetVolumes = preparedTarget.volumeLocks;

    bool restoreTargetOverlapped = false;
    Handle overlappedDst = OpenPhysicalDriveAccess(targetDiskIndex, GENERIC_READ | GENERIC_WRITE, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OVERLAPPED);
    if (overlappedDst.valid()) {
        dst = std::move(overlappedDst);
        restoreTargetOverlapped = true;
        std::wcout << L"Restore target IO: OVERLAPPED positioned writes enabled.\n";
    } else {
        std::wcerr << L"[WARNUNG] Restore target could not be reopened for overlapped IO; using synchronous fallback.\n";
    }

    if (g_restoreSkipZeroChunks) {
        std::wcout << L"Restore option: Zero-Chunks werden uebersprungen. Nur nach sicher geloeschter Zielplatte verwenden.\n";
    }
    if (!WriteSbixPayloadToRawHandle(file.h, header, index, dst.h, restoreTargetOverlapped, !g_restoreSkipZeroChunks, L"Write SBIX chunk to target failed")) return false;

    bool ok = true;
    if (ok && targetInfo.size > header.DiskSizeBytes) {
        Step(L"Zeroing unused target tail after SBIX restore");
        ok = ZeroTargetTailAfterRestore(dst.h, header.DiskSizeBytes, targetInfo.size) && ok;
    }
    if (ok && targetInfo.size > header.DiskSizeBytes) {
        Step(L"Repairing GPT metadata for larger target disk");
        ok = RepairGptAfterRestoreToLargerTarget(dst.h, header.DiskSizeBytes, targetInfo.size) && ok;
    }
    if (ok) {
        ok = FlushFileBuffersChecked(dst.h, L"Flush target disk after SBIX restore") && ok;
        ok = UpdateDiskPropertiesChecked(dst.h, L"After SBIX restore") && ok;
    }
    dst.reset();
    lockedTargetVolumes.handles.clear();

    std::wcout << (ok ? L"SBIX restore completed.\n" : L"SBIX restore failed.\n");
    return ok;
}



static bool MountSbixImageViaVhdx(const std::wstring& imagePath, const std::wstring& vhdxPath, bool readOnly = true);

struct SbixMountSession {
    std::wstring vhdxPath;
    std::wstring physicalPath;
    bool autoDelete = true;
};

static std::vector<SbixMountSession> g_activeMountSessions;

static void PrintActionFailed(const std::wstring& cause, const std::wstring& recommendation = L"") {
    std::wcerr << L"[FEHLER] Aktion fehlgeschlagen.\n";
    if (!cause.empty()) std::wcerr << L"Ursache: " << cause << L"\n";
    if (!recommendation.empty()) std::wcerr << L"Empfehlung: " << recommendation << L"\n";
}

static bool EnsureMountTempDirectory(const std::wstring& dir) {
    if (dir.empty()) return false;
    DWORD attr = GetFileAttributesW(dir.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES) return (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;

    size_t pos = dir.find_last_of(L"\\/");
    if (pos != std::wstring::npos && pos > 2) {
        std::wstring parent = dir.substr(0, pos);
        if (!parent.empty()) EnsureMountTempDirectory(parent);
    }
    if (CreateDirectoryW(dir.c_str(), nullptr)) return true;
    DWORD err = GetLastError();
    return err == ERROR_ALREADY_EXISTS;
}

static std::wstring GetSectronyxMountTempRoot() {
    wchar_t tempDir[MAX_PATH]{};
    DWORD n = GetTempPathW(ARRAYSIZE(tempDir), tempDir);
    std::wstring root = (n > 0 && n < ARRAYSIZE(tempDir)) ? std::wstring(tempDir) : L"C:\\Windows\\Temp\\";
    if (!root.empty() && root.back() != L'\\' && root.back() != L'/') root += L"\\";
    root += L"Sectronyx\\Mount";
    EnsureMountTempDirectory(root);
    return root;
}

static bool DetachMountedVhdxByPath(const std::wstring& vhdxPath, bool verbose) {
    Handle h = OpenVirtualDiskImage(vhdxPath, false);
    if (!h.valid()) {
        if (verbose) WriteColorLine(L"[WARNUNG] Mount-VHDX konnte zum Aushaengen nicht geoeffnet werden: " + vhdxPath, ConsoleColor::Warning);
        return false;
    }
    DWORD rc = DetachVirtualDisk(h.h, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
    if (rc == ERROR_SUCCESS) return true;

    if (rc == ERROR_NOT_FOUND || rc == ERROR_INVALID_PARAMETER) {
        // Nicht mehr eingebunden oder vom System bereits geloest. Fuer Cleanup ist das kein harter Fehler.
        return true;
    }
    if (verbose) PrintLastError(L"Detach mounted VHDX failed", rc);
    return false;
}

static bool IsSectronyxAutoMountVhdxPath(const std::wstring& path) {
    std::wstring root = GetSectronyxMountTempRoot();
    if (!root.empty() && root.back() != L'\\' && root.back() != L'/') root += L"\\";
    size_t slash = path.find_last_of(L"\\/");
    std::wstring name = (slash == std::wstring::npos) ? path : path.substr(slash + 1);
    return StartsWithInsensitive(path, root) &&
           StartsWithInsensitive(name, L"sectronyx_mount_") &&
           EndsWithInsensitive(name, L".vhdx");
}

static bool DeleteMountVhdxFile(const std::wstring& vhdxPath, bool verbose) {
    if (!FileExists(vhdxPath)) return true;
    if (!IsSectronyxAutoMountVhdxPath(vhdxPath)) {
        if (verbose) {
            PrintActionFailed(L"Temp-VHDX liegt nicht im geschuetzten Sectronyx-Mount-Tempordner.",
                              L"Datei nicht automatisch geloescht; bei Bedarf manuell pruefen und entfernen.");
        }
        return false;
    }
    if (DeleteFileW(vhdxPath.c_str())) return true;
    DWORD err = GetLastError();
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) return true;
    if (verbose) PrintLastError(L"Delete temporary mount VHDX failed", err);
    return false;
}

static void RegisterSbixMountSession(const std::wstring& vhdxPath, const std::wstring& physicalPath, bool autoDelete) {
    SbixMountSession session{};
    session.vhdxPath = vhdxPath;
    session.physicalPath = physicalPath;
    session.autoDelete = autoDelete;
    g_activeMountSessions.push_back(session);
    LogLine(L"Registered active SBIX mount session: " + vhdxPath);
}

static bool CleanupActiveSbixMountSessions(bool verbose) {
    if (g_activeMountSessions.empty()) return true;

    bool ok = true;
    if (verbose) WriteColorLine(L"[INFO] Raeume aktive SBIX-Mounts auf...", ConsoleColor::Info);

    for (auto it = g_activeMountSessions.rbegin(); it != g_activeMountSessions.rend(); ++it) {
        if (it->vhdxPath.empty()) continue;
        if (verbose) std::wcout << L"  Aushaengen: " << it->vhdxPath << L"\n";
        bool detached = DetachMountedVhdxByPath(it->vhdxPath, verbose);
        bool deleted = true;
        if (it->autoDelete) {
            deleted = DeleteMountVhdxFile(it->vhdxPath, verbose);
            if (verbose && deleted) std::wcout << L"  Geloescht:  " << it->vhdxPath << L"\n";
        }
        if (!detached || !deleted) ok = false;
    }

    g_activeMountSessions.clear();
    if (verbose) {
        if (ok) WriteColorLine(L"[OK] SBIX-Mount-Cleanup abgeschlossen.", ConsoleColor::Success);
        else WriteColorLine(L"[WARNUNG] SBIX-Mount-Cleanup nicht vollstaendig. Pruefe Datentraegerverwaltung/diskpart und die Temp-VHDX-Dateien.", ConsoleColor::Warning);
    }
    return ok;
}

static bool CleanupOrphanedSbixMountVhdxFiles(bool verbose) {
    std::wstring root = GetSectronyxMountTempRoot();
    std::wstring pattern = root + L"\\sectronyx_mount_*.vhdx";
    WIN32_FIND_DATAW fd{};
    HANDLE find = FindFirstFileW(pattern.c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return true;

    bool ok = true;
    int cleaned = 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring filePath = root + L"\\" + fd.cFileName;
        if (verbose) std::wcout << L"[INFO] Entferne verwaiste Mount-VHDX: " << filePath << L"\n";
        bool detached = DetachMountedVhdxByPath(filePath, verbose);
        bool deleted = DeleteMountVhdxFile(filePath, verbose);
        if (detached && deleted) ++cleaned;
        else ok = false;
    } while (FindNextFileW(find, &fd));
    FindClose(find);

    if (verbose && cleaned > 0) {
        std::wcout << L"[INFO] Verwaiste Mount-VHDX bereinigt: " << cleaned << L"\n";
    }
    return ok;
}

static bool CleanupSbixMountsForMenuExit(bool verbose) {
    bool activeOk = CleanupActiveSbixMountSessions(verbose);
    bool orphanOk = CleanupOrphanedSbixMountVhdxFiles(verbose);
    return activeOk && orphanOk;
}

static std::wstring SanitizeFileNameForTemp(std::wstring s) {
    if (s.empty()) s = L"image";
    for (wchar_t& ch : s) {
        if (ch == L'\\' || ch == L'/' || ch == L':' || ch == L'*' || ch == L'?' ||
            ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|') {
            ch = L'_';
        }
    }
    if (s.size() > 80) s.resize(80);
    return s;
}

static std::wstring BaseNameWithoutExtension(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    std::wstring name = (slash == std::wstring::npos) ? path : path.substr(slash + 1);
    size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos) name.resize(dot);
    return SanitizeFileNameForTemp(name);
}

static std::wstring MakeAutoMountVhdxPath(const std::wstring& imagePath) {
    std::wstring dir = GetSectronyxMountTempRoot();
    if (!dir.empty() && dir.back() != L'\\' && dir.back() != L'/') dir += L"\\";

    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t stamp[64]{};
    swprintf_s(stamp, L"%04u%02u%02u_%02u%02u%02u_%lu",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
               static_cast<unsigned long>(GetCurrentProcessId()));

    return dir + L"sectronyx_mount_" + BaseNameWithoutExtension(imagePath) + L"_" + stamp + L".vhdx";
}

static bool MountSbixImageAutoTemp(const std::wstring& imagePath, bool readOnly = true) {
    std::wstring temp = MakeAutoMountVhdxPath(imagePath);
    std::wcout << L"Temp-VHDX : " << temp << L"\n";
    return MountSbixImageViaVhdx(imagePath, temp, readOnly);
}

static bool MountSbixImageViaVhdx(const std::wstring& imagePath, const std::wstring& vhdxPath, bool readOnly) {
    if (IsRunningInWinPE()) {
        PrintActionFailed(L"SBIX-Mount ist in Windows PE gesperrt.",
                          L"Mounting im installierten Windows ausfuehren.");
        return false;
    }
    if (!IsVhdxPath(vhdxPath)) {
        PrintActionFailed(L"Mount-Ziel endet nicht auf .vhdx.",
                          L"Eine temporaere VHDX-Datei verwenden; SBIX bleibt das Backupformat.");
        return false;
    }

    const bool sectronyxAutoPath = IsSectronyxAutoMountVhdxPath(vhdxPath);
    bool createdVhdxThisRun = false;
    bool mountedFinal = false;
    auto cleanupFailedMount = [&]() {
        if (mountedFinal) DetachMountedVhdxByPath(vhdxPath, false);
        if (createdVhdxThisRun && sectronyxAutoPath) DeleteMountVhdxFile(vhdxPath, false);
    };

    if (FileExists(vhdxPath)) {
        if (!sectronyxAutoPath) {
            PrintActionFailed(L"Mount-Ziel existiert bereits und ist keine eindeutig von Sectronyx erzeugte Temp-VHDX.",
                              L"Anderen Pfad waehlen oder die Datei manuell pruefen und entfernen.");
            return false;
        }
        if (!DeleteMountVhdxFile(vhdxPath, true)) return false;
    }

    Step(L"Opening SBIX image for mount export");
    Handle file;
    SbixHeader header{};
    std::vector<SbixIndexEntry> index;
    if (!SbixReadHeaderAndIndex(imagePath, file, header, index)) return false;

    std::wcout << L"SBIX source : " << imagePath << L"\n";
    std::wcout << L"Temp VHDX   : " << vhdxPath << L"\n";
    std::wcout << L"Disk size   : " << FormatSize(header.DiskSizeBytes) << L"\n";
    std::wcout << L"Chunks      : " << index.size() << L"\n";
    std::wcout << L"Mount-Modus : " << (readOnly ? L"schreibgeschuetzt" : L"beschreibbar") << L"\n";
    std::wcout << L"Workflow    : SBIX oeffnen -> Index laden -> temporaere VHDX erzeugen -> Daten exportieren -> " << (readOnly ? L"read-only" : L"beschreibbar") << L" einbinden\n";
    if (!readOnly) {
        WriteColorLine(L"[WARNUNG] Die temporaere VHDX wird beschreibbar eingebunden. Aenderungen betreffen nur die VHDX, nicht das SBIX-Abbild.", ConsoleColor::Warning);
        if (!sectronyxAutoPath) WriteColorLine(L"[WARNUNG] Bei manuell angegebenem VHDX-Pfad bleibt die Datei inklusive Aenderungen erhalten.", ConsoleColor::Warning);
    }
    if (!AskYesNo(readOnly ? L"SBIX-Abbild jetzt read-only ueber eine temporaere VHDX einbinden?" : L"SBIX-Abbild jetzt beschreibbar ueber eine temporaere VHDX einbinden?")) return false;

    Step(L"Creating temporary dynamic VHDX for SBIX mount");
    HANDLE rawVdisk = INVALID_HANDLE_VALUE;
    if (!CreateVirtualDiskFile(vhdxPath, header.DiskSizeBytes, true, header.LogicalSectorSize, rawVdisk)) return false;
    createdVhdxThisRun = true;
    Handle vdisk(rawVdisk);

    Step(L"Attaching temporary VHDX writable without drive letter");
    if (!AttachVirtualDiskFile(vdisk.h, false)) { cleanupFailedMount(); return false; }
    VirtualDiskAttachGuard attachGuard(vdisk.h);

    std::wstring physicalPath;
    if (!GetAttachedVirtualDiskPhysicalPath(vdisk.h, physicalPath)) { attachGuard.detachNow(); cleanupFailedMount(); return false; }
    std::wcout << L"Attached temp target as: " << physicalPath << L"\n";

    Handle rawTarget(CreateFileW(physicalPath.c_str(), GENERIC_READ | GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr));
    if (!rawTarget.valid()) { PrintLastError(L"Temporary VHDX could not be opened as raw target"); attachGuard.detachNow(); cleanupFailedMount(); return false; }

    Step(L"Exporting SBIX chunks into temporary VHDX");
    if (!WriteSbixPayloadToRawHandle(file.h, header, index, rawTarget.h, false, true, L"Write SBIX chunk to temporary VHDX failed")) { rawTarget.reset(); attachGuard.detachNow(); cleanupFailedMount(); return false; }
    if (!FlushFileBuffersChecked(rawTarget.h, L"Flush temporary VHDX raw target")) { rawTarget.reset(); attachGuard.detachNow(); cleanupFailedMount(); return false; }
    rawTarget.reset();

    DWORD detachRc = attachGuard.detachNow();
    if (detachRc != ERROR_SUCCESS) { PrintLastError(L"Detach temporary VHDX after export failed", detachRc); cleanupFailedMount(); return false; }
    vdisk.reset();

    Step(readOnly ? L"Mounting exported VHDX read-only with Windows drive-letter handling" : L"Mounting exported VHDX writable with Windows drive-letter handling");
    Handle ro = OpenVirtualDiskImage(vhdxPath, !readOnly);
    if (!ro.valid()) { cleanupFailedMount(); return false; }
    if (!AttachVirtualDiskFile(ro.h, readOnly, false, true)) { cleanupFailedMount(); return false; }
    mountedFinal = true;
    std::wstring roPhysicalPath;
    if (GetAttachedVirtualDiskPhysicalPath(ro.h, roPhysicalPath)) {
        std::wcout << (readOnly ? L"Mounted read-only as: " : L"Mounted writable as: ") << roPhysicalPath << L"\n";

        Handle mountedDisk(CreateFileW(roPhysicalPath.c_str(), readOnly ? GENERIC_READ : (GENERIC_READ | GENERIC_WRITE),
                                      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                      FILE_ATTRIBUTE_NORMAL, nullptr));
        if (mountedDisk.valid()) {
            if (!UpdateDiskPropertiesChecked(mountedDisk.h, L"After SBIX mount")) {
                WriteColorLine(L"[WARNUNG] Datentraegereigenschaften konnten nicht aktualisiert werden. Diskpart/Datentraegerverwaltung ggf. manuell aktualisieren.", ConsoleColor::Warning);
            }
        } else {
            PrintLastError(L"Mounted VHDX physical disk could not be opened for property update", GetLastError());
        }
    } else {
        WriteColorLine(L"[WARNUNG] VHDX wurde eingebunden, aber der PhysicalDrive-Pfad konnte nicht ermittelt werden.", ConsoleColor::Warning);
    }

    RegisterSbixMountSession(vhdxPath, roPhysicalPath, sectronyxAutoPath);
    std::wcout << L"SBIX mount workflow completed.\n";
    std::wcout << (readOnly ? L"Modus: schreibgeschuetzt.\n" : L"Modus: beschreibbar. Aenderungen liegen nur in der temporaeren VHDX.\n");
    if (sectronyxAutoPath) std::wcout << L"Hinweis: Diese temporaere VHDX wird beim Beenden des Windows-Menues automatisch ausgehaengt und geloescht.\n";
    else std::wcout << L"Hinweis: Manuell angegebene VHDX-Dateien werden beim Beenden ausgehaengt, aber nicht automatisch geloescht.\n";
    return true;
}

static bool InfoSbixImage(const std::wstring& imagePath) {
    Handle file;
    SbixHeader header{};
    std::vector<SbixIndexEntry> index;
    if (!SbixReadHeaderAndIndex(imagePath, file, header, index)) return false;
    uint64_t stored = 0;
    uint64_t zeroChunks = 0;
    uint64_t compressedChunks = 0;
    uint64_t rawChunks = 0;
    for (const auto& e : index) {
        if (e.Flags & SBIX_FLAG_ZERO) ++zeroChunks;
        if (e.Flags & SBIX_FLAG_COMPRESSED) ++compressedChunks;
        if (e.Flags & SBIX_FLAG_RAW) ++rawChunks;
        stored += e.CompressedSize;
    }
    double ratio = header.DiskSizeBytes ? (100.0 * static_cast<double>(stored) / static_cast<double>(header.DiskSizeBytes)) : 0.0;
    std::wcout << L"SBIX image : " << imagePath << L"\n";
    std::wcout << L"Version    : " << header.VersionMajor << L"." << header.VersionMinor << L"\n";
    std::wcout << L"Disk size  : " << FormatSize(header.DiskSizeBytes) << L"\n";
    std::wcout << L"Sector     : " << header.LogicalSectorSize << L" logical / " << header.PhysicalSectorSize << L" physical\n";
    std::wcout << L"Chunk size : " << FormatSize(header.ChunkSizeBytes) << L"\n";
    std::wcout << L"Chunks     : " << index.size() << L" (zero: " << zeroChunks << L", compressed: " << compressedChunks << L", raw: " << rawChunks << L")\n";
    std::wcout << L"Payload    : " << FormatSize(stored) << L" (" << std::fixed << std::setprecision(2) << ratio << L"% of logical image)\n";
    std::wcout << L"Checksum   : BLAKE3, 32 bytes per chunk\n";
    std::wcout << L"Metadata   : offset " << header.MetadataOffset << L", length " << header.MetadataLength << L" bytes\n";
    std::wcout << L"Compression: " << SbixCompressionModeText() << L"\n"
               << L" (0=RAW/no ZSTD, 1=schnell/default, 3=Standard, 5=kompakt, 7=maximal; raw fallback also used when compression would enlarge a chunk)\n";
    std::wcout << L"Mount      : Windows mount via temporary VHDX, read-only or writable\n";
    return true;
}
