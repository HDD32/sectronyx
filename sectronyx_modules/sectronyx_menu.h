#pragma once
// Implementation header for the Sectronyx single-pass application translation unit.

static bool RunMenu();
static void PrintUsage();
static void PrintVersion();
static bool RunMountWizard();
static bool RunVerifyWizard();
static bool RunInfoWizard();

static int ReadIntFromConsole(const wchar_t* prompt, int defaultValue = -1) {
    std::wcout << prompt << std::flush;
    std::wstring line;
    std::getline(std::wcin, line);
    if (line.empty()) return defaultValue;

    size_t first = line.find_first_not_of(L" \t\r\n");
    size_t last = line.find_last_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return defaultValue;
    std::wstring trimmed = line.substr(first, last - first + 1);

    if (trimmed.empty() || trimmed.size() > 9) {
        WriteColorLine(L"[FEHLER] Bitte eine gueltige Zahl eingeben.", ConsoleColor::Error);
        return defaultValue;
    }
    for (wchar_t ch : trimmed) {
        if (ch < L'0' || ch > L'9') {
            WriteColorLine(L"[FEHLER] Bitte eine gueltige Zahl eingeben.", ConsoleColor::Error);
            return defaultValue;
        }
    }
    return _wtoi(trimmed.c_str());
}

static int ReadIntInRangeFromConsole(const wchar_t* prompt, int defaultValue, int minValue, int maxValue) {
    int value = ReadIntFromConsole(prompt, defaultValue);
    if (value < minValue || value > maxValue) {
        WriteColorLine(L"[FEHLER] Wert ausserhalb des erlaubten Bereichs.", ConsoleColor::Error);
        return defaultValue;
    }
    return value;
}

static std::wstring ReadStringFromConsole(const wchar_t* prompt) {
    std::wcout << prompt << std::flush;
    std::wstring line;
    std::getline(std::wcin, line);
    return TrimCopy(line);
}

static bool AskYesNoDefault(const std::wstring& question, bool defaultYes) {
    std::wcout << question
               << L" (J/N) [Standard: "
               << (defaultYes ? L"J" : L"N")
               << L"]: "
               << std::flush;

    std::wstring answer;
    std::getline(std::wcin, answer);
    answer = TrimCopy(answer);
    std::transform(answer.begin(), answer.end(), answer.begin(), towlower);

    if (answer.empty()) return defaultYes;
    if (answer == L"j" || answer == L"ja" || answer == L"y" || answer == L"yes") return true;
    if (answer == L"n" || answer == L"nein" || answer == L"no") return false;

    WriteColorLine(L"[WARNUNG] Ungueltige Eingabe. Standardwert wird verwendet.", ConsoleColor::Warning);
    return defaultYes;
}

static int ReadMenuChoice(const std::wstring& prompt, int defaultValue) {
    std::wstring fullPrompt = prompt;
    if (defaultValue >= 0) fullPrompt += L" [" + std::to_wstring(defaultValue) + L"]";
    fullPrompt += L": ";
    std::wstring answer = ReadStringFromConsole(fullPrompt.c_str());
    if (answer.empty()) return defaultValue;
    for (wchar_t ch : answer) {
        if (ch < L'0' || ch > L'9') {
            WriteColorLine(L"[FEHLER] Bitte eine gueltige Zahl eingeben.", ConsoleColor::Error);
            return defaultValue;
        }
    }
    return _wtoi(answer.c_str());
}

static void PrintBrandHeader(const std::wstring& context) {
    PrintDivider(ConsoleColor::Accent);
    WriteColor(L"  ", ConsoleColor::Muted);
    WriteColor(std::wstring(TOOL_NAME) + L" v" + TOOL_VERSION, ConsoleColor::Header);
    WriteColorLine(L"  |  " + context, ConsoleColor::Muted);
    WriteColor(L"  ", ConsoleColor::Muted);
    WriteColor(TOOL_VENDOR, ConsoleColor::Muted);
    WriteColor(L"  |  ", ConsoleColor::Muted);
    WriteColorLine(TOOL_WEBSITE, ConsoleColor::Muted);
    PrintDivider(ConsoleColor::Accent);
}

static void PrintSummaryValue(const wchar_t* label, const std::wstring& value) {
    WriteColor(L"  ", ConsoleColor::Muted);
    WriteColor(label, ConsoleColor::Muted);
    WriteColor(L": ", ConsoleColor::Muted);
    WriteColorLine(value, ConsoleColor::Default);
}


static bool ConfirmDangerousAction(const std::wstring& actionText) {
    WriteColorLine(L"[WARNUNG] Diese Aktion kann vorhandene Daten dauerhaft ueberschreiben.", ConsoleColor::Warning);
    return AskYesNoDefault(actionText, false);
}

static bool ShowStartupSafetyNoticeOnce() {
    static bool shown = false;
    if (shown) return true;
    shown = true;

    std::wcout << L"\n";
    PrintBrandHeader(L"Datentraeger-Imaging und Wiederherstellung");
    PrintStatusLine(L"WARNUNG", L"Dieses Tool arbeitet direkt auf physischen Datentraegern.", ConsoleColor::Warning);
    PrintStatusLine(L"WARNUNG", L"Falsche Bedienung kann zu vollstaendigem und irreversiblem Datenverlust fuehren.", ConsoleColor::Warning);
    PrintStatusLine(L"HINWEIS", L"Verwendung auf eigene Verantwortung. HDD32 uebernimmt keine Haftung fuer Datenverlust oder Schaeden.", ConsoleColor::Info);
    PrintDivider(ConsoleColor::Accent);

    std::wstring answer = ReadStringFromConsole(L"Tippe OK und druecke ENTER, um fortzufahren: ");
    std::transform(answer.begin(), answer.end(), answer.begin(), towupper);
    if (answer != L"OK") {
        WriteColorLine(L"[ABBRUCH] Sicherheits- und Haftungshinweis nicht bestaetigt.", ConsoleColor::Warning);
        return false;
    }
    return true;
}


static void PrintMenuEntry(int number, const wchar_t* text, ConsoleColor color = ConsoleColor::Default) {
    WriteColor(L"  ", ConsoleColor::Muted);
    WriteColor(std::to_wstring(number), ConsoleColor::MenuNumber);
    WriteColor(L") ", ConsoleColor::Muted);
    WriteColorLine(text, color);
}

static void PrintMainMenu() {
    std::wcout << L"\n";
    PrintBrandHeader(L"WinPE-Betrieb");
    PrintStatusLine(L"WARNUNG", L"Wiederherstellung ueberschreibt den Ziel-Datentraeger vollstaendig.", ConsoleColor::Warning);
    PrintThinDivider();
    PrintMenuEntry(1, L"Datentraeger anzeigen");
    PrintMenuEntry(2, L"Datentraeger als SBIX-Abbild sichern", ConsoleColor::Success);
    PrintMenuEntry(3, L"Datentraeger im Rescue-Modus sichern", ConsoleColor::Warning);
    PrintMenuEntry(4, L"SBIX-Abbild wiederherstellen", ConsoleColor::Error);
    PrintMenuEntry(5, L"SBIX-Abbild pruefen");
    PrintMenuEntry(6, L"SBIX-Informationen anzeigen");
    PrintMenuEntry(7, L"Letzte Partition erweitern", ConsoleColor::Warning);
    PrintMenuEntry(8, L"Version anzeigen");
    WriteColor(L"  0) ", ConsoleColor::Muted);
    WriteColorLine(L"Beenden", ConsoleColor::Muted);
    PrintDivider(ConsoleColor::Accent);
}

static void PrintWizardStep(int current, int total, const wchar_t* text) {
    std::wcout << L"\n";
    WriteColor(L"[", ConsoleColor::Muted);
    WriteColor(L"SCHRITT ", ConsoleColor::Accent);
    WriteColor(std::to_wstring(current), ConsoleColor::Accent);
    WriteColor(L"/", ConsoleColor::Muted);
    WriteColor(std::to_wstring(total), ConsoleColor::Accent);
    WriteColor(L"] ", ConsoleColor::Muted);
    WriteColorLine(text, ConsoleColor::Header);
}



static void PrintWindowsMenu() {
    std::wcout << L"\n";
    PrintBrandHeader(L"Windows-Betrieb");
    PrintStatusLine(L"INFO", L"Mount ist nur hier verfuegbar, nicht in Windows PE.", ConsoleColor::Info);
    PrintThinDivider();
    PrintMenuEntry(1, L"WinPE-/WinRE-ISO erstellen", ConsoleColor::Success);
    PrintMenuEntry(2, L"SBIX-Abbild temporaer einbinden", ConsoleColor::Success);
    PrintMenuEntry(3, L"SBIX-Abbild pruefen");
    PrintMenuEntry(4, L"SBIX-Informationen anzeigen");
    PrintMenuEntry(5, L"Hilfe anzeigen");
    PrintMenuEntry(6, L"Version anzeigen");
    WriteColor(L"  0) ", ConsoleColor::Muted);
    WriteColorLine(L"Beenden", ConsoleColor::Muted);
    PrintDivider(ConsoleColor::Accent);
}

static bool RunDeployFromMenu() {
    std::vector<std::wstring> args;
    args.push_back(L"sectronyx.exe");
    args.push_back(L"deploy");

    std::wcout << L"\n";
    PrintWizardStep(1, 4, L"Ziel und Arbeitsordner festlegen");
    std::wstring out = ReadStringFromConsole(L"Zielpfad fuer ISO (leer = neben dieser EXE): ");
    if (!out.empty()) {
        args.push_back(L"--out");
        args.push_back(out);
    }

    std::wstring work = ReadStringFromConsole(L"Arbeitsordner (leer = temporaerer Ordner): ");
    if (!work.empty()) {
        args.push_back(L"--work");
        args.push_back(work);
    }

    bool keepWork = AskYesNoDefault(L"Arbeitsordner nach erfolgreichem Build behalten?", false);
    if (keepWork) args.push_back(L"--keep-work");

    PrintWizardStep(2, 4, L"Startverhalten in WinPE festlegen");
    std::wcout << L"  1) SBIX-Menue starten (Standard)\n";
    std::wcout << L"  2) Eingabeaufforderung starten\n";
    int startupChoice = ReadMenuChoice(L"Auswahl", 1);
    std::wstring startupDisplay = L"SBIX-Menue";
    if (startupChoice == 2) {
        args.push_back(L"--startup");
        args.push_back(L"cmd");
        startupDisplay = L"Eingabeaufforderung";
    } else {
        args.push_back(L"--startup");
        args.push_back(L"menu");
    }

    bool cmdAfterTool = AskYesNoDefault(L"Nach dem Tool eine Eingabeaufforderung offen halten?", true);
    if (!cmdAfterTool) args.push_back(L"--no-cmd");

    PrintWizardStep(3, 4, L"Zusammenfassung pruefen");
    PrintSummaryValue(L"ISO-Ziel", out.empty() ? L"neben dieser EXE" : out);
    PrintSummaryValue(L"Arbeitsordner", work.empty() ? L"temporaerer Ordner" : work);
    PrintSummaryValue(L"Arbeitsdaten", keepWork ? L"behalten" : L"nach Erfolg loeschen");
    PrintSummaryValue(L"Start in WinPE", startupDisplay);
    PrintSummaryValue(L"CMD nach Tool", cmdAfterTool ? L"Ja" : L"Nein");

    PrintWizardStep(4, 4, L"ISO-Erstellung starten");
    if (!AskYesNoDefault(L"ISO-Erstellung jetzt starten?", false)) return false;

    std::vector<wchar_t*> argv;
    argv.reserve(args.size());
    for (auto& a : args) argv.push_back(const_cast<wchar_t*>(a.c_str()));
    return RunDeployCommand(static_cast<int>(argv.size()), argv.data(), TOOL_VERSION) == 0;
}


static bool RunBackupWizard(bool rescueMode) {
    int previousZstdLevel = g_sbixZstdLevel;

    PrintWizardStep(1, 4, L"Quell-Datentraeger waehlen");
    ListPhysicalDisks();
    int disk = ReadIntFromConsole(L"Nummer des Quell-Datentraegers: ", -1);
    if (disk < 0) {
        WriteColorLine(L"[FEHLER] Ungueltiger Quell-Datentraeger.", ConsoleColor::Error);
        return false;
    }

    PrintWizardStep(2, 4, L"Ziel fuer SBIX-Abbild festlegen");
    std::wstring path = ReadStringFromConsole(L"Zielpfad fuer SBIX-Abbild (.sbix): ");
    if (!IsSbixPath(path)) {
        WriteColorLine(L"[FEHLER] Zielpfad muss auf .sbix enden.", ConsoleColor::Error);
        return false;
    }

    PrintWizardStep(3, 4, L"SBIX-Parameter festlegen");
    PrintStatusLine(L"INFO", L"SBIX nutzt 16 MiB Chunks, Zero-Chunk-Erkennung, BLAKE3 und optional ZSTD.", ConsoleColor::Info);
    std::wcout << L"Kompressionslevel (ZSTD): " << SBIX_ZSTD_MIN_LEVEL << L" bis " << SBIX_ZSTD_MAX_LEVEL
               << L" [Standard: " << SBIX_ZSTD_DEFAULT_LEVEL << L"]\n";
    std::wcout << L"  0 = RAW/no ZSTD, 1 = schnell, 3 = Standard, 5 = kompakt, 7 = maximal\n";
    int level = ReadIntInRangeFromConsole(L"Kompressionslevel: ", SBIX_ZSTD_DEFAULT_LEVEL, SBIX_ZSTD_MIN_LEVEL, SBIX_ZSTD_MAX_LEVEL);
    g_sbixZstdLevel = ClampSbixZstdLevel(level);

    PrintWizardStep(4, 4, L"Zusammenfassung und Start");
    PrintDiskInfo(disk, L"Quelle");
    PrintSummaryValue(L"Ziel", path);
    PrintSummaryValue(L"Format", L"SBIX v1");
    PrintSummaryValue(L"Modus", rescueMode ? L"Rescue-Backup" : L"Standard-Backup");
    PrintSummaryValue(L"Kompression", SbixCompressionModeText());
    PrintSummaryValue(L"Pruefsumme", L"BLAKE3 je Chunk");
    PrintStatusLine(L"INFO", L"Das SBIX-Backup wird gestartet. Die verbindliche Sicherheitsbestaetigung erfolgt im Backup-Modul.", ConsoleColor::Info);

    bool ok = BackupDiskToSbix(disk, path);
    g_sbixZstdLevel = previousZstdLevel;
    return ok;
}

static bool RunRestoreWizard() {
    PrintWizardStep(1, 5, L"Quell-Abbild waehlen");
    std::wstring path = ReadStringFromConsole(L"Pfad zum SBIX-Abbild (.sbix): ");
    if (!IsSbixPath(path)) {
        WriteColorLine(L"[FEHLER] Quelle muss auf .sbix enden.", ConsoleColor::Error);
        return false;
    }

    PrintWizardStep(2, 5, L"Ziel-Datentraeger waehlen");
    ListPhysicalDisks();
    int disk = ReadIntFromConsole(L"Nummer des Ziel-Datentraegers: ", -1);
    if (disk < 0) {
        WriteColorLine(L"[FEHLER] Ungueltiger Ziel-Datentraeger.", ConsoleColor::Error);
        return false;
    }

    PrintWizardStep(3, 5, L"Restore-Optionen festlegen");
    PrintStatusLine(L"INFO", L"Jeder Chunk wird vor dem Schreiben per BLAKE3 geprueft und bei Bedarf dekomprimiert.", ConsoleColor::Info);
    bool previousRestoreVerifyAfter = g_restoreVerifyAfter;
    g_restoreVerifyAfter = AskYesNoDefault(L"Restore nach dem Schreiben bytegenau pruefen?", true);

    PrintWizardStep(4, 5, L"Zusammenfassung pruefen");
    WriteColorLine(L"[ACHTUNG] Der Ziel-Datentraeger wird vollstaendig ueberschrieben.", ConsoleColor::Error);
    PrintSummaryValue(L"Quelle", path);
    PrintDiskInfo(disk, L"Ziel");
    PrintSummaryValue(L"Modus", L"SBIX-Restore");
    PrintSummaryValue(L"Nachpruefung", g_restoreVerifyAfter ? L"Ja" : L"Nein");

    PrintWizardStep(5, 5, L"Wiederherstellung starten");
    if (!ConfirmDangerousAction(L"SBIX-Restore jetzt starten?")) {
        g_restoreVerifyAfter = previousRestoreVerifyAfter;
        return false;
    }

    bool restored = RestoreSbixToDisk(path, disk);
    g_restoreVerifyAfter = previousRestoreVerifyAfter;
    return restored;
}

static bool RunVerifyWizard() {
    PrintWizardStep(1, 2, L"SBIX-Abbild waehlen");
    std::wstring path = ReadStringFromConsole(L"Pfad zum SBIX-Abbild (.sbix): ");
    if (!IsSbixPath(path)) {
        WriteColorLine(L"[FEHLER] Abbild muss auf .sbix enden.", ConsoleColor::Error);
        return false;
    }

    PrintWizardStep(2, 2, L"Pruefung starten");
    PrintSummaryValue(L"Quelle", path);
    if (!AskYesNoDefault(L"SBIX-Abbild jetzt pruefen?", true)) return false;
    VerifySbixImage(path);
    return true;
}

static bool RunInfoWizard() {
    PrintWizardStep(1, 1, L"SBIX-Informationen anzeigen");
    std::wstring path = ReadStringFromConsole(L"Pfad zum SBIX-Abbild (.sbix): ");
    if (!IsSbixPath(path)) {
        WriteColorLine(L"[FEHLER] Abbild muss auf .sbix enden.", ConsoleColor::Error);
        return false;
    }
    InfoSbixImage(path);
    return true;
}

static bool RunMountWizard() {
    bool previousMountReadOnly = g_mountReadOnly;

    PrintWizardStep(1, 6, L"SBIX-Abbild waehlen");
    std::wstring path = ReadStringFromConsole(L"Pfad zum SBIX-Abbild (.sbix): ");
    if (!IsSbixPath(path)) {
        WriteColorLine(L"[FEHLER] Quelle muss auf .sbix enden.", ConsoleColor::Error);
        return false;
    }

    PrintWizardStep(2, 6, L"Temporaere VHDX festlegen");
    std::wstring temp = ReadStringFromConsole(L"Pfad fuer temporaere Mount-VHDX (.vhdx, leer = automatisch): ");
    if (temp.empty()) {
        temp = MakeAutoMountVhdxPath(path);
        PrintSummaryValue(L"Automatisches Ziel", temp);
    }
    if (!IsVhdxPath(temp)) {
        WriteColorLine(L"[FEHLER] Mount-Ziel muss auf .vhdx enden.", ConsoleColor::Error);
        return false;
    }

    PrintWizardStep(3, 6, L"Mount-Modus festlegen");
    g_mountReadOnly = !AskYesNoDefault(L"VHDX beschreibbar einbinden?", false);
    if (!g_mountReadOnly) {
        WriteColorLine(L"[WARNUNG] Schreibbare Einbindung betrifft nur die temporaere VHDX, nicht das SBIX-Abbild.", ConsoleColor::Warning);
        WriteColorLine(L"[WARNUNG] Automatische Temp-VHDX wird beim Menueende geloescht; manuelle VHDX bleibt erhalten.", ConsoleColor::Warning);
    }

    PrintWizardStep(4, 6, L"Mount-Workflow pruefen");
    WriteColorLine(L"  1) SBIX-Abbild oeffnen", ConsoleColor::Muted);
    WriteColorLine(L"  2) Index laden", ConsoleColor::Muted);
    WriteColorLine(L"  3) Temporaere dynamische VHDX erzeugen", ConsoleColor::Muted);
    WriteColorLine(L"  4) Belegte Chunks exportieren", ConsoleColor::Muted);
    WriteColorLine(g_mountReadOnly ? L"  5) VHDX schreibgeschuetzt einbinden" : L"  5) VHDX beschreibbar einbinden", ConsoleColor::Muted);

    PrintWizardStep(5, 6, L"Zusammenfassung pruefen");
    PrintSummaryValue(L"Quelle", path);
    PrintSummaryValue(L"Temp-VHDX", temp);
    PrintSummaryValue(L"Einbindung", g_mountReadOnly ? L"schreibgeschuetzt" : L"beschreibbar");

    PrintWizardStep(6, 6, L"Einbindung starten");
    bool ok = MountSbixImageViaVhdx(path, temp, g_mountReadOnly);
    g_mountReadOnly = previousMountReadOnly;
    return ok;
}

static bool RunResizeWizard() {
    PrintWizardStep(1, 3, L"Datentraeger waehlen");
    ListPhysicalDisks();
    int disk = ReadIntFromConsole(L"Nummer des Datentraegers: ", -1);
    if (disk < 0) {
        WriteColorLine(L"[FEHLER] Ungueltiger Datentraeger.", ConsoleColor::Error);
        return false;
    }

    PrintWizardStep(2, 3, L"Zusammenfassung pruefen");
    PrintDiskInfo(disk, L"Ziel");
    WriteColorLine(L"[WARNUNG] Die letzte Partition auf diesem Datentraeger wird erweitert, sofern moeglich.", ConsoleColor::Warning);

    PrintWizardStep(3, 3, L"Partitionserweiterung starten");
    if (!ConfirmDangerousAction(L"Letzte Partition jetzt erweitern?")) return false;
    ResizeLastPartitionOnDisk(disk);
    return true;
}

static bool RunMenu() {
    if (!ShowStartupSafetyNoticeOnce()) return false;

    if (!IsRunningInWinPE()) {
        CleanupOrphanedSbixMountVhdxFiles(false);
        while (true) {
            PrintWindowsMenu();
            int choice = ReadIntFromConsole(L"Auswahl: ", -1);
            if (choice == 0) { CleanupSbixMountsForMenuExit(true); return true; }
            if (choice == 1) { RunDeployFromMenu(); continue; }
            if (choice == 2) { RunMountWizard(); continue; }
            if (choice == 3) { RunVerifyWizard(); continue; }
            if (choice == 4) { RunInfoWizard(); continue; }
            if (choice == 5) { PrintUsage(); continue; }
            if (choice == 6) { PrintVersion(); continue; }
            WriteColorLine(L"[FEHLER] Diese Auswahl gibt es nicht.", ConsoleColor::Error);
        }
    }

    while (true) {
        PrintMainMenu();

        int choice = ReadIntFromConsole(L"Auswahl: ", -1);
        if (choice == 0) return true;

        if (choice == 1) { ListPhysicalDisks(); continue; }
        if (choice == 2) { RunBackupWizard(false); continue; }
        if (choice == 3) { RunBackupWizard(true); continue; }
        if (choice == 4) { RunRestoreWizard(); continue; }
        if (choice == 5) { RunVerifyWizard(); continue; }
        if (choice == 6) { RunInfoWizard(); continue; }
        if (choice == 7) { RunResizeWizard(); continue; }
        if (choice == 8) { PrintVersion(); continue; }

        WriteColorLine(L"[FEHLER] Diese Auswahl gibt es nicht.", ConsoleColor::Error);
    }
}
