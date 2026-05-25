#pragma once
// Implementation header for the Sectronyx single-pass application translation unit.

static void PrintVersion() {
    std::wcout << TOOL_NAME << L" v" << TOOL_VERSION << L"\n";
    std::wcout << L"SBIX Disk Imaging & Recovery Toolkit\n";
    std::wcout << TOOL_VENDOR << L" | " << TOOL_WEBSITE << L"\n";
}

static void PrintExitCodes() {
    std::wcout <<
        L"\nExit-Codes:\n"
        L"   0  Erfolg\n"
        L"   1  Hilfe/ungueltige Verwendung\n"
        L"   2  Ungueltige Argumente\n"
        L"   3  Backup fehlgeschlagen\n"
        L"   4  Restore fehlgeschlagen\n"
        L"   5  Verify fehlgeschlagen\n"
        L"   6  Datentraeger-Liste fehlgeschlagen\n"
        L"   8  Resize fehlgeschlagen\n"
        L"   9  Menue fehlgeschlagen\n"
        L"  10  Keine Administrator-/SYSTEM-Rechte\n"
        L"  11  Deploy/ISO-Erstellung fehlgeschlagen\n";
}

static void PrintUsage() {
    std::wcout <<
        L"\n" << TOOL_NAME << L" v" << TOOL_VERSION << L"\n\n"
        L"Verwendung:\n"
        L"  sectronyx.exe version\n"
        L"  sectronyx.exe exitcodes\n"
        L"  sectronyx.exe list\n"
        L"  sectronyx.exe menu\n"
        L"  sectronyx.exe deploy [--out <iso>] [--work <ordner>] [--keep-work] [--startup menu|cmd] [--no-cmd]\n"
        L"  sectronyx.exe backup      <PhysicalDriveNr> <ziel.sbix> [--yes] [--compression-level N]\n"
        L"  sectronyx.exe restore     <quelle.sbix> <PhysicalDriveNr> [--dry-run] [--confirm-wipe \"WIPE PHYSICALDRIVEN\"]\n"
        L"  sectronyx.exe verify      <quelle.sbix>\n"
        L"  sectronyx.exe info        <quelle.sbix>\n"
        L"  sectronyx.exe mount       <quelle.sbix> <temporaer.vhdx> [--writable]\n"
        L"  sectronyx.exe mount-auto  <quelle.sbix> [--writable]\n"
        L"  sectronyx.exe resize       <PhysicalDriveNr> [--yes]\n\n"
        L"Profile:\n"
        L"  SBIX backup nutzt 16 MiB Chunks, ZSTD, BLAKE3 und Zero-Chunk-Index.\n\n"
        L"Optionen:\n"
        L"  --yes         = bestaetigt einfache Rueckfragen automatisch. Reicht NICHT fuer Restore-Wipe.\n"
        L"  --confirm-wipe \"WIPE PHYSICALDRIVEN\" = zielgenaue Restore-Bestaetigung fuer Skripte.\n"
        L"  --no-fallback = Restore-Vorbereitung nur per API; kein diskpart-clean-Fallback.\n"
        L"  --dry-run     = Restore pruefen, aber nichts auf die Zieldisk schreiben.\n"
        L"  --compression-level N = Backup-Kompressionslevel 0 bis 7. 0=RAW/no ZSTD, Standard: 1.\n"
        L"  --auth-key-hex <64 Hex-Zeichen> = optionaler BLAKE3-Keyed-Auth-Key fuer Backup/Verify/Restore.\n"
        L"  --writable    = Mount-VHDX beschreibbar einbinden. Standard: read-only.\n"
        L"deploy laeuft nur im installierten Windows, nicht in WinPE, und baut eine ISO aus lokalen Windows/WinRE-Dateien.\n";
}


static BOOL WINAPI SectronyxConsoleCtrlHandler(DWORD ctrlType) {
    switch (ctrlType) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
    case CTRL_LOGOFF_EVENT:
    case CTRL_SHUTDOWN_EVENT:
        CleanupSbixMountsForMenuExit(false);
        CloseLog();
        return FALSE;
    default:
        return FALSE;
    }
}

static bool LooksLikeInteger(const wchar_t* s) {
    if (!s || !*s) return false;
    while (*s) {
        if (*s < L'0' || *s > L'9') return false;
        ++s;
    }
    return true;
}


static bool ParsePositiveIntStrict(const wchar_t* text, int& value) {
    if (!text || !*text) return false;
    int v = 0;
    while (*text) {
        if (*text < L'0' || *text > L'9') return false;
        int digit = *text - L'0';
        if (v > 1000000) return false;
        v = v * 10 + digit;
        ++text;
    }
    value = v;
    return true;
}


static bool RelaunchElevatedForInteractiveMenu(int argc, wchar_t** argv) {
    if (IsRunningInWinPE()) return false;
    if (argc != 1 && !(argc == 2 && argv[1] && (_wcsicmp(argv[1], L"menu") == 0 || _wcsicmp(argv[1], L"menue") == 0))) return false;

    wchar_t exePath[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, exePath, ARRAYSIZE(exePath));
    if (n == 0 || n >= ARRAYSIZE(exePath)) return false;

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.lpVerb = L"runas";
    sei.lpFile = exePath;
    sei.lpParameters = L"menu";
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) {
        DWORD err = GetLastError();
        if (err != ERROR_CANCELLED) PrintLastError(L"Administrator-Neustart fehlgeschlagen", err);
        return false;
    }
    return true;
}

int SectronyxMain(int argc, wchar_t** argv) {
    std::ios::sync_with_stdio(false);
    SetConsoleOutputCP(CP_UTF8);
    InitConsoleColors();
    SetConsoleCtrlHandler(SectronyxConsoleCtrlHandler, TRUE);

    std::vector<std::wstring> args;
    args.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        std::wstring a = argv[i] ? argv[i] : L"";
        std::wstring lower = a;
        std::transform(lower.begin(), lower.end(), lower.begin(), towlower);
        if (i > 0 && (lower == L"--yes" || lower == L"/yes" || lower == L"-y")) {
            g_assumeYes = true;
            continue;
        }
        if (i > 0 && (lower == L"--dry-run" || lower == L"/dry-run")) {
            g_dryRun = true;
            continue;
        }
        if (i > 0 && (lower == L"--no-fallback" || lower == L"/no-fallback")) {
            g_noDiskpartFallback = true;
            continue;
        }
        if (i > 0 && (lower == L"--restore-skip-zero" || lower == L"/restore-skip-zero")) {
            g_restoreSkipZeroChunks = true;
            continue;
        }
        if (i > 0 && (lower == L"--writable" || lower == L"/writable")) {
            g_mountReadOnly = false;
            continue;
        }
        if (i > 0 && (lower == L"--read-only" || lower == L"/read-only" || lower == L"--readonly" || lower == L"/readonly")) {
            g_mountReadOnly = true;
            continue;
        }
        if (i > 0 && (lower == L"--compression-level" || lower == L"/compression-level")) {
            if (i + 1 >= argc || !argv[i + 1] || argv[i + 1][0] == 0) {
                std::wcerr << L"[FEHLER] --compression-level erwartet einen Wert von 0 bis 7.\n";
                return EXIT_BAD_ARGUMENTS;
            }
            int level = 0;
            if (!ParsePositiveIntStrict(argv[++i], level) || level < SBIX_ZSTD_MIN_LEVEL || level > SBIX_ZSTD_MAX_LEVEL) {
                std::wcerr << L"[FEHLER] --compression-level muss zwischen 0 und 7 liegen.\n";
                return EXIT_BAD_ARGUMENTS;
            }
            g_sbixZstdLevel = level;
            continue;
        }
        if (i > 0 && (lower == L"--auth-key-hex" || lower == L"/auth-key-hex")) {
            if (i + 1 >= argc || !argv[i + 1] || argv[i + 1][0] == 0) {
                std::wcerr << L"[FEHLER] --auth-key-hex erwartet exakt 64 Hex-Zeichen.\n";
                return EXIT_BAD_ARGUMENTS;
            }
            if (!SbixParseAuthKeyHex(argv[++i], g_sbixAuthKey)) {
                std::wcerr << L"[FEHLER] --auth-key-hex muss exakt 64 Hex-Zeichen enthalten.\n";
                return EXIT_BAD_ARGUMENTS;
            }
            g_sbixAuthKeySet = true;
            continue;
        }
        if (i > 0 && (lower == L"--confirm-wipe" || lower == L"/confirm-wipe")) {
            if (i + 1 >= argc || !argv[i + 1] || argv[i + 1][0] == 0) {
                std::wcerr << L"[FEHLER] --confirm-wipe erwartet einen Wert, z.B. \"WIPE PHYSICALDRIVE2\".\n";
                return EXIT_BAD_ARGUMENTS;
            }
            g_confirmWipeTarget = argv[++i];
            continue;
        }
        args.push_back(a);
    }

    int argc2 = static_cast<int>(args.size());
    std::vector<wchar_t*> argv2;
    argv2.reserve(args.size());
    for (auto& a : args) argv2.push_back(const_cast<wchar_t*>(a.c_str()));

    std::wstring jobName = (argc2 >= 2) ? argv2[1] : L"hilfe";
    InitLog(jobName);
    atexit([](){ CloseLog(); });

    if (!IsElevated()) {
        if (RelaunchElevatedForInteractiveMenu(argc2, argv2.data())) return EXIT_OK;
        std::wcerr << L"[FEHLER] Dieses Tool muss als Administrator/SYSTEM laufen.\n";
        return EXIT_NOT_ELEVATED;
    }

    if (argc2 < 2) { return RunMenu() ? EXIT_OK : EXIT_MENU_FAILED; }

    std::wstring mode = argv2[1];
    std::transform(mode.begin(), mode.end(), mode.begin(), towlower);

    if (mode == L"version" || mode == L"--version" || mode == L"/version") { if (argc2 != 2) return EXIT_BAD_ARGUMENTS; PrintVersion(); return EXIT_OK; }
    if (mode == L"exitcodes" || mode == L"exitcode" || mode == L"codes") { if (argc2 != 2) return EXIT_BAD_ARGUMENTS; PrintExitCodes(); return EXIT_OK; }
    if (mode == L"help" || mode == L"hilfe" || mode == L"/?" || mode == L"--help") { PrintUsage(); return EXIT_OK; }

    if (mode == L"deploy") {
        return RunDeployCommand(argc2, argv2.data(), TOOL_VERSION) == 0 ? EXIT_OK : EXIT_DEPLOY_FAILED;
    }

    if (mode == L"menu" || mode == L"menue") {
        if (argc2 != 2) { std::wcerr << L"[FEHLER] menu nimmt keine Argumente.\n"; return EXIT_BAD_ARGUMENTS; }
        return RunMenu() ? EXIT_OK : EXIT_MENU_FAILED;
    }

    if (mode == L"list" || mode == L"disks" || mode == L"liste") {
        if (argc2 != 2) { std::wcerr << L"[FEHLER] list nimmt keine Argumente.\n"; return EXIT_BAD_ARGUMENTS; }
        return ListPhysicalDisks() ? EXIT_OK : EXIT_LIST_FAILED;
    }


    if (mode == L"resize") {
        if (argc2 != 3 || !LooksLikeInteger(argv2[2])) { std::wcerr << L"[FEHLER] resize erwartet genau eine PhysicalDriveNr.\n"; return EXIT_BAD_ARGUMENTS; }
        return ResizeLastPartitionOnDisk(_wtoi(argv2[2])) ? EXIT_OK : EXIT_RESIZE_FAILED;
    }

    if (mode == L"sbixinfo" || mode == L"info") {
        if (argc2 != 3) { std::wcerr << L"[FEHLER] sbixinfo erwartet genau einen .sbix Imagepfad.\n"; return EXIT_BAD_ARGUMENTS; }
        if (!IsSbixPath(argv2[2])) { std::wcerr << L"[FEHLER] Quelle muss auf .sbix enden.\n"; return EXIT_BAD_ARGUMENTS; }
        return InfoSbixImage(argv2[2]) ? EXIT_OK : EXIT_VERIFY_FAILED;
    }

    if (mode == L"sbixverify" || mode == L"verify") {
        if (argc2 != 3) { std::wcerr << L"[FEHLER] sbixverify erwartet genau einen .sbix Imagepfad.\n"; return EXIT_BAD_ARGUMENTS; }
        if (!IsSbixPath(argv2[2])) { std::wcerr << L"[FEHLER] Quelle muss auf .sbix enden.\n"; return EXIT_BAD_ARGUMENTS; }
        return VerifySbixImage(argv2[2]) ? EXIT_OK : EXIT_VERIFY_FAILED;
    }


    if (mode == L"sbixmount" || mode == L"mount") {
        if (argc2 != 4) { std::wcerr << L"[FEHLER] mount erwartet Quelle .sbix und temporaeres Ziel .vhdx.\n"; return EXIT_BAD_ARGUMENTS; }
        if (!IsSbixPath(argv2[2])) { std::wcerr << L"[FEHLER] Quelle muss auf .sbix enden.\n"; return EXIT_BAD_ARGUMENTS; }
        if (!IsVhdxPath(argv2[3])) { std::wcerr << L"[FEHLER] Mount-Ziel muss auf .vhdx enden.\n"; return EXIT_BAD_ARGUMENTS; }
        return MountSbixImageViaVhdx(argv2[2], argv2[3], g_mountReadOnly) ? EXIT_OK : EXIT_RESTORE_FAILED;
    }

    if (mode == L"sbixmountauto" || mode == L"mount-auto") {
        if (argc2 != 3) { std::wcerr << L"[FEHLER] mount-auto erwartet genau eine Quelle .sbix.\n"; return EXIT_BAD_ARGUMENTS; }
        if (!IsSbixPath(argv2[2])) { std::wcerr << L"[FEHLER] Quelle muss auf .sbix enden.\n"; return EXIT_BAD_ARGUMENTS; }
        return MountSbixImageAutoTemp(argv2[2], g_mountReadOnly) ? EXIT_OK : EXIT_RESTORE_FAILED;
    }

    if (mode == L"sbixbackup" || mode == L"backup-sbix" || mode == L"backup") {
        if (argc2 != 4) { std::wcerr << L"[FEHLER] sbixbackup erwartet PhysicalDriveNr und Ziel .sbix.\n"; return EXIT_BAD_ARGUMENTS; }
        if (!LooksLikeInteger(argv2[2])) { std::wcerr << L"[FEHLER] PhysicalDriveNr muss eine Zahl sein.\n"; return EXIT_BAD_ARGUMENTS; }
        if (!IsSbixPath(argv2[3])) { std::wcerr << L"[FEHLER] Ziel muss auf .sbix enden.\n"; return EXIT_BAD_ARGUMENTS; }
        return BackupDiskToSbix(_wtoi(argv2[2]), argv2[3]) ? EXIT_OK : EXIT_BACKUP_FAILED;
    }

    if (mode == L"sbixrestore" || mode == L"restore-sbix" || mode == L"restore") {
        if (argc2 != 4) { std::wcerr << L"[FEHLER] sbixrestore erwartet Quelle .sbix und PhysicalDriveNr.\n"; return EXIT_BAD_ARGUMENTS; }
        if (!IsSbixPath(argv2[2])) { std::wcerr << L"[FEHLER] Quelle muss auf .sbix enden.\n"; return EXIT_BAD_ARGUMENTS; }
        if (!LooksLikeInteger(argv2[3])) { std::wcerr << L"[FEHLER] PhysicalDriveNr muss eine Zahl sein.\n"; return EXIT_BAD_ARGUMENTS; }
        return RestoreSbixToDisk(argv2[2], _wtoi(argv2[3])) ? EXIT_OK : EXIT_RESTORE_FAILED;
    }

    PrintUsage();
    return EXIT_USAGE;
}
