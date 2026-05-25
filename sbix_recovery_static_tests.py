#!/usr/bin/env python3
"""Static recovery/resume checks for SBIX v0.1 source."""
from pathlib import Path
root = Path(__file__).resolve().parent
sbix = (root / 'sectronyx_modules' / 'sectronyx_sbix.h').read_text()
cli = (root / 'sectronyx_modules' / 'sectronyx_cli.h').read_text()
core = (root / 'sectronyx_modules' / 'sectronyx_core.h').read_text()
build = (root / 'build_msvc.bat').read_text()
checks = {
    'version 0.1': 'TOOL_VERSION = L"0.1"' in core,
    'build target 0_1': 'sectronyx_sbix_v0_1.cpp' in build and 'v0.1' in build,
    'format minor 2 writer': 'h.VersionMinor = 2;' in sbix,
    'format minor 2 reader': 'h.VersionMajor != 1 || h.VersionMinor != 2' in sbix,
    'recovery trailer struct': 'struct SbixRecoveryTrailer' in sbix and 'BackupHeader' in sbix and 'BackupFooter' in sbix,
    'recovery trailer magic': 'SBIXRCV1' in sbix,
    'secondary footer validation': 'Recovery-Footer' in sbix and 'Primaerer Footer' in sbix,
    'backup header fallback': 'Backup-Header aus Recovery-Trailer' in sbix,
    'trailer hash validation': 'SbixComputeRecoveryTrailerHash' in sbix and 'TrailerBlake3' in sbix,
    'partial write path': '.partial' in sbix and 'MoveFileExW' in sbix,
    'resume state sidecar': 'struct SbixResumeState' in sbix and '.resume' in sbix and 'SbixWriteResumeStateFile' in sbix,
    'no write-through on resume': 'CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)' in sbix,
    'flush resume state': 'Flush SBIX resume state' in sbix,
    'verify command retained': 'mode == L"sbixverify" || mode == L"verify"' in cli,
}
failed=[k for k,v in checks.items() if not v]
for k,v in checks.items(): print(f'{k:36} {"OK" if v else "FAIL"}')
if failed: raise SystemExit('FAILED: '+', '.join(failed))
print('All SBIX v0.1 recovery static checks passed.')
