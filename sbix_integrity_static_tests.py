#!/usr/bin/env python3
"""Static integrity feature checks for SBIX v0.1 source."""
from pathlib import Path

root = Path(__file__).resolve().parent
sbix = (root / 'sectronyx_modules' / 'sectronyx_sbix.h').read_text()
cli = (root / 'sectronyx_modules' / 'sectronyx_cli.h').read_text()
core = (root / 'sectronyx_modules' / 'sectronyx_core.h').read_text()

checks = {
    'version 0.1': 'TOOL_VERSION = L"0.1"' in core,
    'format minor 2 writer': 'h.VersionMinor = 2;' in sbix,
    'format minor 2 reader': 'h.VersionMajor != 1 || h.VersionMinor != 2' in sbix,
    'manifest footer field': 'uint8_t ManifestBlake3[32];' in sbix,
    'signature footer field': 'uint8_t Signature[64];' in sbix,
    'manifest computation': 'SbixComputeManifestBlake3' in sbix and 'normalizedFooter.ManifestBlake3' in sbix,
    'footer signature excluded from manifest': 'memset(normalizedFooter.Signature, 0' in sbix,
    'zero chunk digest writer': 'SbixBlake3ZeroBytes(chunk, entry.Blake3)' in sbix,
    'zero chunk digest reader': 'Zero-Chunk-BLAKE3 mismatch' in sbix,
    'keyed auth compute': 'blake3_hasher_init_keyed' in sbix,
    'auth cli option': '--auth-key-hex' in cli,
    'verify command present': 'mode == L"sbixverify" || mode == L"verify"' in cli,
    'footer/trailer final bytes': 'SBIX-Footer/Recovery-Trailer liegen nicht exakt am Dateiende' in sbix,
    'footer complete flag required': 'SBIX_FOOTER_FLAG_COMPLETE | SBIX_FOOTER_FLAG_MANIFEST_BLAKE3' in sbix,
    'keyed auth reserved bytes checked': 'reservierte Authentifizierungsbytes' in sbix,
}

failed = [name for name, ok in checks.items() if not ok]
for name, ok in checks.items():
    print(f'{name:40} {"OK" if ok else "FAIL"}')
if failed:
    raise SystemExit('FAILED: ' + ', '.join(failed))
print('All SBIX v0.1 static integrity checks passed.')
