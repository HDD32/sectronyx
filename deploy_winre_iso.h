#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

// Returns 0 on success, non-zero on failure.
// argc/argv are the already filtered command line arguments from the main tool.
// Expected form:
//   sectronyx.exe deploy [--out <iso>] [--work <dir>] [--keep-work] [--startup menu|cmd] [--no-cmd]
int RunDeployCommand(int argc, wchar_t** argv, const wchar_t* toolVersion);
