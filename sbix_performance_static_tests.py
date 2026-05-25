#!/usr/bin/env python3
"""Static performance-path checks for SBIX v0.1 source."""
from pathlib import Path
root = Path(__file__).resolve().parent
sbix = (root / 'sectronyx_modules' / 'sectronyx_sbix.h').read_text()
cli = (root / 'sectronyx_modules' / 'sectronyx_cli.h').read_text()
build = (root / 'build_msvc.bat').read_text()
checks = {
    '16 MiB chunk size': 'SBIX_DEFAULT_CHUNK_SIZE = 16u * 1024u * 1024u' in sbix,
    'zstd default level 1': 'SBIX_ZSTD_DEFAULT_LEVEL = 1' in sbix and 'Standard: 1' in cli,
    'compression level 0 allowed': 'SBIX_ZSTD_MIN_LEVEL = 0' in sbix and '0 bis 7' in cli,
    'level 0 raw mode display': 'RAW / no ZSTD compression' in sbix and 'SbixCompressionModeText()' in sbix,
    'level 0 bypasses zstd': 'const bool compressionDisabled = SbixCompressionDisabled();' in sbix and ('compressionDisabled || analysis.LikelyIncompressible' in sbix or 'compressionDisabled || SbixLikelyIncompressibleHighEntropy' in sbix),
    'partial output overlapped': 'FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OVERLAPPED' in sbix,
    'async writer class': 'struct SbixAsyncWriteSlot' in sbix and 'SbixWriteAllAtOverlapped' in sbix,
    'overlapped read probe': 'SbixProbeOverlappedRead' in sbix and 'sync fallback reader' in sbix,
    'bounded async read depth': 'std::min<size_t>(8u' in sbix and 'HANDLE events[8]' in sbix,
    'resume interval 1 GiB': 'SBIX_RESUME_INTERVAL_BYTES = 1024ull * 1024ull * 1024ull' in sbix,
    'blake3 simd build': 'blake3_sse2.c' in build and 'blake3_sse41.c' in build and 'blake3_avx2.c' in build,
    'no disabled sse/avx2': 'BLAKE3_NO_SSE2' not in build and 'BLAKE3_NO_SSE41' not in build and 'BLAKE3_NO_AVX2' not in build,
    'ordered window keeps gaps': 'Advance exactly one sequence number' in sbix and 'while (remove < slots_.size()' not in sbix,
}
failed = [name for name, ok in checks.items() if not ok]
for name, ok in checks.items():
    print(f'{name:32} {"OK" if ok else "FAIL"}')
if failed:
    raise SystemExit('FAILED: ' + ', '.join(failed))
print('All SBIX v0.1 performance static checks passed.')
