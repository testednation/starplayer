// StarPlayer Codec Manager (v3.0.0 Slice B).
//
// Beginner-first GUI over the existing codec registration engine. Every
// control maps to an existing SystemCodecs / MftPerCodec / MftHardware call
// or to the exact HKCU config the CLI uses, so GUI and CLI stay in parity:
//   replace-mode radio  -> SystemCodecs::ApplyReplaceMode
//                          (CLI --replace-mode=stock|star-preferred|star-only)
//   per-family tick     -> HKCU Software\StarPlayer "DisabledMftCodecs"
//                          (CLI --mft-enable=<family> / --mft-disable=<family>,
//                           list = --mft-list / StarPerCodecReport)
//   hardware tick       -> HKCU Software\StarPlayer "HardwareMftEnabled"
//                          (CLI --hw-mft=on|off)
//   test buttons        -> SystemCodecs::TestMfLive / TestWicCodecLive
//                          (CLI --test-mf / --test-wic, run in-process)
//   restore button      -> SystemCodecs::RestoreStockCodecs
//                          (CLI --restore-stock-codecs)
//
// Honest limits kept visible in the UI:
//   * Byte-stream and scheme handlers are registered together by
//     RegisterMfHandlers; the two ticks therefore apply as one.
//   * Media sinks are status-only here (no per-sink toggle); they are
//     registered with the Media Foundation bundle / Star Preferred mode.
//   * The app-local MF shim is reported, never installed into System32.
//   * Granular ticks need administrator rights to register machine-wide.
//     When not elevated, "Apply ticked options" saves the HKCU config and
//     offers to reopen this dialog elevated (state passed on its own
//     command line, parsed below) instead of silently applying a bundle
//     that would undo split choices. Replace-mode/restore/uninstall keep
//     the older one-shot elevated CLI route, which is exact for them.
// Unicode throughout: without this, commctrl macros (ListView_*) map to
// the ANSI variants in this TU and wide text would mojibake.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include "CodecManagerDialog.h"
#include "../SystemCodecs.h"
#include "../MftPerCodec.h"
#include "../MftHardware.h"
#include "../MfSink.h"
#include "../Version.h"
#include <commctrl.h>
#include <shellapi.h>
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <sstream>

static const wchar_t* SZ_CODEC_MGR_CLASS = L"StarPlayerCodecManagerClass";

enum {
    IDC_CM_CHK_WIC_DEC   = 3001, // was IDC_CM_CHK_WIC
    IDC_CM_CHK_MFT       = 3002,
    IDC_CM_CHK_SHELL     = 3003,
    IDC_CM_CHK_PATH      = 3004,
    IDC_CM_CHK_DSHOW_LAV = 3005,
    IDC_CM_CHK_NAMESPACE = 3006,
    IDC_CM_CHK_ALIAS     = 3007,
    IDC_CM_CHK_OPENWITH  = 3008,
    IDC_CM_CHK_WMP_ALIAS = 3009,
    IDC_CM_BTN_APPLY     = 3010,
    IDC_CM_BTN_UNINSTALL = 3011,
    IDC_CM_BTN_TEST_WIC  = 3012,
    IDC_CM_BTN_CLOSE     = 3013,
    IDC_CM_BTN_RESTORE   = 3015, // was IDC_CM_BTN_RESTORE_STOCK
    IDC_CM_BTN_TEST_MF   = 3016,
    IDC_CM_EDIT_RESULTS  = 3020, // was IDC_CM_EDIT_STATUS
    IDC_CM_RADIO_STOCK   = 3030,
    IDC_CM_RADIO_PREF    = 3031,
    IDC_CM_RADIO_ONLY    = 3032,
    IDC_CM_BTN_APPLY_MODE = 3033,
    IDC_CM_BTN_BACKUP    = 3034,
    IDC_CM_CHK_WIC_ENC   = 3035,
    IDC_CM_CHK_MFT_ENC   = 3036,
    IDC_CM_CHK_BYTESTREAM = 3037,
    IDC_CM_CHK_SCHEME    = 3038,
    IDC_CM_CHK_HW        = 3039,
    IDC_CM_EDIT_SEARCH   = 3040,
    IDC_CM_LIST_FAMILIES = 3041,
    IDC_CM_BTN_ALL_ON    = 3042,
    IDC_CM_BTN_ALL_OFF   = 3043,
    IDC_CM_EDIT_SINKS    = 3044,
    IDC_CM_BTN_LIST      = 3045,
    IDC_CM_STATIC_MODE_NOTE = 3046,
    IDC_CM_STATIC_SHIM   = 3047
};

// Order used only for the elevated-relaunch state string.
static const int kStateCheckIds[] = {
    IDC_CM_CHK_WIC_DEC, IDC_CM_CHK_WIC_ENC, IDC_CM_CHK_MFT, IDC_CM_CHK_MFT_ENC,
    IDC_CM_CHK_BYTESTREAM, IDC_CM_CHK_SCHEME, IDC_CM_CHK_HW, IDC_CM_CHK_SHELL,
    IDC_CM_CHK_NAMESPACE, IDC_CM_CHK_ALIAS, IDC_CM_CHK_WMP_ALIAS,
    IDC_CM_CHK_OPENWITH, IDC_CM_CHK_PATH, IDC_CM_CHK_DSHOW_LAV
};

struct CodecMgrData {
    HWND hParent = nullptr;
    HWND hRadioStock = nullptr, hRadioPref = nullptr, hRadioOnly = nullptr;
    HWND hModeNote = nullptr, hShimNote = nullptr;
    HWND hChkWicDec = nullptr, hChkWicEnc = nullptr;
    HWND hChkMft = nullptr, hChkMftEnc = nullptr;
    HWND hChkByteStream = nullptr, hChkScheme = nullptr, hChkHw = nullptr;
    HWND hChkShell = nullptr, hChkNamespace = nullptr, hChkAlias = nullptr;
    HWND hChkWmpAlias = nullptr, hChkOpenWith = nullptr, hChkPath = nullptr;
    HWND hChkDShow = nullptr;
    HWND hEditSearch = nullptr, hListFamilies = nullptr;
    HWND hEditSinks = nullptr, hEditResults = nullptr;
    HFONT hFontTitle = nullptr, hFontBody = nullptr, hFontSmall = nullptr;
    HFONT hFontSection = nullptr;
    HBRUSH hBrBg = nullptr, hBrEdit = nullptr;
    // Per-family tick state, parallel to StarMftFamilies().
    std::vector<bool> familyOn;
    std::vector<int> filtered;      // family indices currently shown
    bool rebuildingList = false;
    // Optional state handed over by an unelevated instance of this dialog.
    bool hasIncomingState = false;
    DWORD incomingFlags = 0;
    int incomingMode = 1;           // 0 stock, 1 preferred, 2 star only
    std::vector<std::wstring> incomingDisabled;
};

static bool Checked(HWND h) {
    return h && SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED;
}
static void SetChecked(HWND h, bool on) {
    if (h) SendMessageW(h, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
}
static bool RegKeyExists(HKEY root, const std::wstring& key) {
    HKEY h = nullptr;
    LONG r = RegOpenKeyExW(root, key.c_str(), 0, KEY_READ, &h);
    if (r == ERROR_SUCCESS) RegCloseKey(h);
    return r == ERROR_SUCCESS;
}
static bool ClsidRegistered(const wchar_t* clsid) {
    std::wstring key = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + clsid;
    return RegKeyExists(HKEY_LOCAL_MACHINE, key) ||
           RegKeyExists(HKEY_CURRENT_USER, key);
}
static bool FileExists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}
static std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}
static void SetResults(CodecMgrData* d, const std::wstring& text) {
    if (!d || !d->hEditResults) return;
    SetWindowTextW(d->hEditResults, text.c_str());
    SendMessageW(d->hEditResults, EM_SETSEL, 0, 0);
    SendMessageW(d->hEditResults, EM_SCROLLCARET, 0, 0);
}

static std::wstring ShimStatusText() {
    std::wstring dir = SystemCodecs::GetAppDirectory();
    const wchar_t* names[] = { L"mfplat.dll", L"mf.dll", L"mfreadwrite.dll" };
    int inPack = 0, besideExe = 0;
    for (const wchar_t* n : names) {
        if (FileExists(dir + L"\\mf-shim\\" + n)) inPack++;
        if (FileExists(dir + L"\\" + n)) besideExe++;
    }
    std::wstring s = L"App-local MF shim (for Windows N / LTSC / WinPE): ";
    if (inPack == 3)
        s += L"found in the mf-shim folder. Copy those 3 DLLs beside the app "
             L"that needs them - never into System32.";
    else if (inPack > 0)
        s += L"only " + std::to_wstring(inPack) +
             L" of 3 DLLs in the mf-shim folder - reinstall to repair.";
    else
        s += L"not installed (optional installer task).";
    if (besideExe > 0)
        s += L" Note: shim DLLs also sit beside StarPlayer.exe itself, so "
             L"StarPlayer uses the shim instead of Windows Media Foundation.";
    return s;
}

static std::wstring SinkStatusText() {
    // Read-only: the report names every container, its CLSID and whether
    // this FFmpeg build has the muxer. Registration is a single bundle.
    bool registered = ClsidRegistered(L"{9B4E2A11-7C3F-4D88-A612-3E91F0B4C855}");
    std::wstring s = registered
        ? L"Registered for other apps. Saving video from Media Foundation "
          L"apps can write:\r\n"
        : L"Not registered yet (Apply ticked options with Media Foundation "
          L"on, or Star Preferred mode). Containers:\r\n";
    s += StarMediaSinkReport();
    return s;
}

static std::wstring StatusSummary(CodecMgrData* d) {
    SystemCodecStatus st = SystemCodecs::QueryStatus();
    auto onOff = [](bool b) { return b ? L"[on]" : L"[off]"; };
    std::wstringstream ss;
    ss << (st.isAdmin
        ? L"Running as administrator: Apply registers for all users.\r\n"
        : L"Running as a standard user: Apply will ask for administrator "
          L"approval (UAC). Your tick choices are saved either way.\r\n");
    ss << L"Pictures (WIC) " << onOff(st.wicInstalled)
       << L"  |  Video/audio (MF) " << onOff(st.mftInstalled)
       << L"  |  Explorer previews " << onOff(st.shellThumbsInstalled)
       << L"  |  'starplayer' command " << onOff(st.cliAliasInstalled)
       << L"  |  Open With " << onOff(st.openWithMediaInstalled) << L"\r\n";
    int off = 0;
    for (bool b : d->familyOn) if (!b) off++;
    ss << L"Individual codecs: " << (int)d->familyOn.size() - off << L" of "
       << (int)d->familyOn.size() << L" ticked. Graphics-card decoding: "
       << (StarLoadHardwareMftEnabled() ? L"on" : L"off")
       << L" (saved setting).\r\n";
    std::wstring backup = SystemCodecs::StockBackupPath();
    ss << L"Stock-handler backup: "
       << (FileExists(backup) ? L"exists at " : L"none yet (created before "
           L"Star Only disables anything); will be at ")
       << backup << L"\r\n";
    ss << L"Changes are saved when you press Apply. Same settings as the "
          L"command line: --replace-mode, --mft-list, --hw-mft, "
          L"--test-mf, --test-wic.";
    return ss.str();
}

// "StarPlayer HEVC/H.265 Decoder MFT" -> "HEVC/H.265"
static std::wstring PlainFamilyName(const StarMftFamily& fam) {
    std::wstring n = fam.name;
    const std::wstring pre = L"StarPlayer ", suf = L" Decoder MFT";
    if (n.rfind(pre, 0) == 0) n.erase(0, pre.size());
    if (n.size() > suf.size() &&
        n.compare(n.size() - suf.size(), suf.size(), suf) == 0)
        n.erase(n.size() - suf.size());
    return n;
}

static void RebuildFamilyList(CodecMgrData* d) {
    if (!d->hListFamilies) return;
    wchar_t buf[128] = {};
    GetWindowTextW(d->hEditSearch, buf, 128);
    std::wstring needle = Lower(buf);
    int count = 0;
    const StarMftFamily* fams = StarMftFamilies(count);

    d->rebuildingList = true;
    ListView_DeleteAllItems(d->hListFamilies);
    d->filtered.clear();
    int row = 0;
    for (int i = 0; i < count; i++) {
        std::wstring hay = Lower(std::wstring(fams[i].key) + L" " +
                                 fams[i].name +
                                 (fams[i].video ? L" video" : L" audio"));
        if (!needle.empty() && hay.find(needle) == std::wstring::npos)
            continue;
        d->filtered.push_back(i);
        std::wstring name = PlainFamilyName(fams[i]) + L"  (" + fams[i].key + L")";
        LVITEMW item = {};
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = row;
        item.pszText = name.data();
        item.lParam = i;
        ListView_InsertItem(d->hListFamilies, &item);
        ListView_SetItemText(d->hListFamilies, row, 1,
                             const_cast<wchar_t*>(fams[i].video ? L"Video" : L"Audio"));
        const wchar_t* status = !StarMftFamilyAvailable(fams[i])
            ? L"Not in this build"
            : (d->familyOn[i] ? L"Ready" : L"Off - Windows handles it");
        ListView_SetItemText(d->hListFamilies, row, 2,
                             const_cast<wchar_t*>(status));
        ListView_SetCheckState(d->hListFamilies, row, d->familyOn[i]);
        row++;
    }
    d->rebuildingList = false;
}

static void RefreshFromSystem(CodecMgrData* d, bool keepFamilyTicks) {
    SystemCodecStatus st = SystemCodecs::QueryStatus();
    SetChecked(d->hChkWicDec, st.wicInstalled);
    SetChecked(d->hChkWicEnc, ClsidRegistered(SZ_CLSID_WIC_ENCODER));
    SetChecked(d->hChkMft, st.mftInstalled);
    SetChecked(d->hChkMftEnc, ClsidRegistered(SZ_CLSID_MFT_VIDEO_ENCODER));
    bool byteStream = RegKeyExists(HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\Microsoft\\Windows Media Foundation\\ByteStreamHandlers"
        L"\\.mkv\\" SZ_CLSID_BYTE_STREAM_HANDLER);
    bool scheme = RegKeyExists(HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\Microsoft\\Windows Media Foundation\\SchemeHandlers"
        L"\\https\\" SZ_CLSID_SCHEME_HANDLER);
    SetChecked(d->hChkByteStream, byteStream);
    SetChecked(d->hChkScheme, scheme);
    SetChecked(d->hChkHw, StarLoadHardwareMftEnabled());
    SetChecked(d->hChkShell, st.shellThumbsInstalled);
    SetChecked(d->hChkNamespace, st.shellNamespaceInstalled);
    SetChecked(d->hChkAlias, st.cliAliasInstalled);
    SetChecked(d->hChkWmpAlias, st.wmpAliasInstalled);
    SetChecked(d->hChkOpenWith, st.openWithMediaInstalled);
    SetChecked(d->hChkPath, st.systemPathInstalled);
    SetChecked(d->hChkDShow, st.directShowLavInstalled);

    if (!keepFamilyTicks) {
        auto disabled = StarLoadDisabledMftKeys();
        int count = 0;
        const StarMftFamily* fams = StarMftFamilies(count);
        d->familyOn.assign(count, true);
        for (int i = 0; i < count; i++)
            for (const auto& k : disabled)
                if (k == Lower(fams[i].key)) d->familyOn[i] = false;
    }
    // Best-guess current mode for the radio; Apply mode is what changes it.
    bool anyStar = st.wicInstalled || st.mftInstalled;
    bool backup = FileExists(SystemCodecs::StockBackupPath());
    int mode = !anyStar ? 0 : (backup && byteStream ? 2 : 1);
    SetChecked(d->hRadioStock, mode == 0);
    SetChecked(d->hRadioPref, mode == 1);
    SetChecked(d->hRadioOnly, mode == 2);

    RebuildFamilyList(d);
    SetWindowTextW(d->hEditSinks, SinkStatusText().c_str());
    SetWindowTextW(d->hShimNote, ShimStatusText().c_str());
}

static void UpdateModeNote(CodecMgrData* d) {
    const wchar_t* text =
        Checked(d->hRadioStock)
            ? L"Windows' own codecs only. StarPlayer codecs are removed; "
              L"backed-up stock handlers are put back."
        : Checked(d->hRadioOnly)
            ? L"StarPlayer first, everywhere. Stock handlers are backed "
              L"up, then disabled. Restore puts them back."
            : L"Recommended. StarPlayer codecs are added; Windows' own "
              L"stay as a fallback.";
    SetWindowTextW(d->hModeNote, text);
}

static int SelectedMode(CodecMgrData* d) {
    if (Checked(d->hRadioStock)) return 0;
    if (Checked(d->hRadioOnly)) return 2;
    return 1;
}

// Save the two HKCU settings exactly as the CLI does.
static bool SaveConfig(CodecMgrData* d, std::wstring& note) {
    int count = 0;
    const StarMftFamily* fams = StarMftFamilies(count);
    std::vector<std::wstring> disabled;
    for (int i = 0; i < count && i < (int)d->familyOn.size(); i++)
        if (!d->familyOn[i]) disabled.push_back(Lower(fams[i].key));
    bool okFamilies = StarSaveDisabledMftKeys(disabled);
    bool okHw = StarSaveHardwareMftEnabled(Checked(d->hChkHw));
    note = L"Saved your choices (HKCU Software\\StarPlayer: "
           L"DisabledMftCodecs, HardwareMftEnabled - same as "
           L"--mft-disable/--hw-mft).";
    if (!okFamilies || !okHw)
        note += L" WARNING: saving failed; choices may not stick.";
    return okFamilies && okHw;
}

static bool RunElevatedCodecCommand(HWND hwnd, const std::wstring& arg) {
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = hwnd;
    sei.lpVerb = L"runas";
    sei.lpFile = exePath;
    sei.lpParameters = arg.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) return false;
    WaitForSingleObject(sei.hProcess, 90000);
    DWORD exitCode = 1;
    GetExitCodeProcess(sei.hProcess, &exitCode);
    CloseHandle(sei.hProcess);
    return exitCode == 0;
}

// Granular apply. Caller must be elevated (machine-wide registration).
static bool ApplyGranular(CodecMgrData* d, std::wstring& summary) {
    std::wstring note;
    SaveConfig(d, note);
    std::wstring dll = SystemCodecs::GetShellExtDllPath();
    std::wstring appDir = SystemCodecs::GetAppDirectory();
    std::wstring exe = appDir + L"\\StarPlayer.exe";
    std::wstringstream ss;
    ss << note << L"\r\n";
    bool ok = true;
    auto step = [&](const wchar_t* label, bool want, bool done,
                    const std::wstring& err) {
        ss << L"- " << label << L": "
           << (done ? (want ? L"on" : L"off") : L"FAILED");
        if (!done && !err.empty()) ss << L" (" << err << L")";
        ss << L"\r\n";
        if (!done) ok = false;
    };
    std::wstring err;

    bool wicDec = Checked(d->hChkWicDec);
    step(L"Open pictures in other apps (WIC decoder)", wicDec,
         wicDec ? SystemCodecs::RegisterWicCodecs(dll, err)
                : SystemCodecs::UnregisterWicCodecs(), err);
    err.clear();
    bool wicEnc = Checked(d->hChkWicEnc);
    step(L"Save pictures from other apps (WIC encoder)", wicEnc,
         wicEnc ? SystemCodecs::RegisterWicEncoder(dll, err)
                : SystemCodecs::UnregisterWicEncoder(), err);
    err.clear();

    bool mft = Checked(d->hChkMft);
    if (mft) {
        // Also registers the ticked per-family decoders (disabled list was
        // just saved above, so RegisterMftCodecs picks it up).
        step(L"Play video/audio in other apps (MF decoders + ticked "
             L"individual codecs)", true,
             SystemCodecs::RegisterMftCodecs(dll, err), err);
    } else {
        SystemCodecs::UnregisterMftCodecs(); // generic + per-family
        bool anyFamily = false;
        for (bool b : d->familyOn) anyFamily = anyFamily || b;
        if (anyFamily) {
            std::wstring report;
            HRESULT hr = StarRegisterPerCodecMfts(
                dll.c_str(), StarLoadDisabledMftKeys(), report);
            step(L"Generic MF decoders off; ticked individual codecs only",
                 true, SUCCEEDED(hr), report);
        } else {
            step(L"Play video/audio in other apps (MF decoders)", false,
                 true, L"");
        }
    }
    err.clear();
    bool mftEnc = Checked(d->hChkMftEnc);
    step(L"Save/convert video in other apps (MF encoders)", mftEnc,
         mftEnc ? SystemCodecs::RegisterMftEncoders(dll, err)
                : SystemCodecs::UnregisterMftEncoders(), err);
    err.clear();

    bool handlers = Checked(d->hChkByteStream) || Checked(d->hChkScheme);
    if (Checked(d->hChkByteStream) != Checked(d->hChkScheme))
        ss << L"Note: file and stream handlers register together, so both "
              L"are now " << (handlers ? L"on" : L"off") << L".\r\n";
    step(L"Open MKV/WebM/streams in other apps (MF handlers)", handlers,
         handlers ? SystemCodecs::RegisterMfHandlers(dll, err)
                  : SystemCodecs::UnregisterMfHandlers(), err);
    err.clear();

    {
        std::wstring report;
        HRESULT hr = StarRegisterHardwareMfts(dll.c_str(),
                                              Checked(d->hChkHw), report);
        step(L"Graphics-card decoding (hardware MFTs)", Checked(d->hChkHw),
             SUCCEEDED(hr), report);
    }
    if (mft) {
        std::wstring report;
        HRESULT hr = StarRegisterMediaSinks(dll.c_str(), report);
        step(L"Saving video containers (media sinks, status list at right)",
             true, SUCCEEDED(hr), report);
    } else {
        ss << L"- Media sinks left as they are (status-only list; turn MF "
              L"decoders on to register them).\r\n";
    }

    step(L"Explorer thumbnails & preview", Checked(d->hChkShell),
         Checked(d->hChkShell)
             ? SystemCodecs::RegisterShellExtensions(dll, err)
             : SystemCodecs::UnregisterShellExtensions(dll), err);
    err.clear();
    step(L"StarPlayer folder in Explorer", Checked(d->hChkNamespace),
         Checked(d->hChkNamespace)
             ? SystemCodecs::RegisterShellNamespace(dll, exe, err)
             : SystemCodecs::UnregisterShellNamespace(), err);
    err.clear();
    step(L"'starplayer' command", Checked(d->hChkAlias),
         Checked(d->hChkAlias)
             ? SystemCodecs::RegisterStarPlayerAlias(exe, err)
             : SystemCodecs::UnregisterStarPlayerAlias(), err);
    err.clear();
    step(L"Replace Windows Media Player ('wmplayer')",
         Checked(d->hChkWmpAlias),
         Checked(d->hChkWmpAlias)
             ? SystemCodecs::RegisterWmplayerAlias(exe, err)
             : SystemCodecs::UnregisterWmplayerAlias(), err);
    err.clear();
    step(L"Open With / Default Apps entry", Checked(d->hChkOpenWith),
         Checked(d->hChkOpenWith)
             ? SystemCodecs::RegisterOpenWithMediaPlayer(exe, err)
             : SystemCodecs::UnregisterOpenWithMediaPlayer(), err);
    err.clear();
    step(L"FFmpeg libraries on PATH", Checked(d->hChkPath),
         Checked(d->hChkPath)
             ? SystemCodecs::RegisterSystemFFmpegPath(appDir, err)
             : SystemCodecs::UnregisterSystemFFmpegPath(appDir), err);
    err.clear();
    if (Checked(d->hChkDShow))
        step(L"DirectShow filter pack (LAV)", true,
             SystemCodecs::InstallDirectShowLavFilters(appDir, err), err);
    else
        step(L"DirectShow filter pack (LAV)", false,
             SystemCodecs::UninstallDirectShowLavFilters(appDir), err);

    ss << (ok ? L"Done. Restart other apps (Movies & TV, Photos, Explorer) "
                 L"to pick up the change."
              : L"Some items failed - see above. Nothing was hidden; "
                L"unticked items were still applied.");
    summary = ss.str();
    return ok;
}

// Backup-only: record every current stock MF handler (not just the formats
// StarPlayer claims) in the same file/format RestoreStockCodecs reads
// (HKLM|<key>|@|<default value>), without disabling anything. Star Only
// mode does its own narrower backup right before disabling.
static bool BackupStockHandlersOnly(std::wstring& summary) {
    std::wstring path = SystemCodecs::StockBackupPath();
    std::error_code ec;
    std::filesystem::create_directories(
        std::filesystem::path(path).parent_path(), ec);
    std::wofstream out(path.c_str(), std::ios::app);
    if (!out) {
        summary = L"Could not write the backup file at " + path +
                  L". Run StarPlayer as administrator and try again.";
        return false;
    }
    int recorded = 0;
    const wchar_t* bases[] = {
        L"SOFTWARE\\Microsoft\\Windows Media Foundation\\",
        L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows Media Foundation\\"
    };
    for (const wchar_t* base : bases) {
        for (const wchar_t* kind : { L"ByteStreamHandlers", L"SchemeHandlers" }) {
            std::wstring parent = std::wstring(base) + kind;
            HKEY hParent = nullptr;
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, parent.c_str(), 0,
                              KEY_READ, &hParent) != ERROR_SUCCESS)
                continue;
            std::vector<std::wstring> groups;
            wchar_t sub[256];
            for (DWORD i = 0, len = 256;
                 RegEnumKeyExW(hParent, i, sub, &len, nullptr, nullptr,
                               nullptr, nullptr) == ERROR_SUCCESS;
                 i++, len = 256)
                groups.push_back(sub);
            RegCloseKey(hParent);
            for (const auto& group : groups) {
                std::wstring groupKey = parent + L"\\" + group;
                HKEY hGroup = nullptr;
                if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, groupKey.c_str(), 0,
                                  KEY_READ, &hGroup) != ERROR_SUCCESS)
                    continue;
                std::vector<std::wstring> handlers;
                for (DWORD i = 0, len = 256;
                     RegEnumKeyExW(hGroup, i, sub, &len, nullptr, nullptr,
                                   nullptr, nullptr) == ERROR_SUCCESS;
                     i++, len = 256)
                    handlers.push_back(sub);
                RegCloseKey(hGroup);
                for (const auto& handler : handlers) {
                    if (_wcsicmp(handler.c_str(),
                                 SZ_CLSID_BYTE_STREAM_HANDLER) == 0 ||
                        _wcsicmp(handler.c_str(),
                                 SZ_CLSID_SCHEME_HANDLER) == 0)
                        continue; // ours, not stock
                    std::wstring full = groupKey + L"\\" + handler;
                    wchar_t val[512] = {};
                    DWORD sz = sizeof(val), type = 0;
                    HKEY h = nullptr;
                    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, full.c_str(), 0,
                                      KEY_READ, &h) == ERROR_SUCCESS) {
                        RegQueryValueExW(h, nullptr, nullptr, &type,
                                         (LPBYTE)val, &sz);
                        RegCloseKey(h);
                    }
                    out << L"HKLM|" << full << L"|@|" << val << L"\n";
                    recorded++;
                }
            }
        }
    }
    summary = L"Backed up " + std::to_wstring(recorded) +
              L" stock Media Foundation handler registration(s) to " + path +
              L". Nothing was disabled. \"Restore stock\" puts these back. "
              L"(Only each handler's name value is recorded, matching the "
              L"Star Only backup.)";
    return true;
}

// Reopen this dialog elevated, carrying the current ticks with it.
static bool RelaunchElevated(HWND hwnd, CodecMgrData* d) {
    HWND boxes[] = { d->hChkWicDec, d->hChkWicEnc, d->hChkMft, d->hChkMftEnc,
                     d->hChkByteStream, d->hChkScheme, d->hChkHw, d->hChkShell,
                     d->hChkNamespace, d->hChkAlias, d->hChkWmpAlias,
                     d->hChkOpenWith, d->hChkPath, d->hChkDShow };
    DWORD flags = 0;
    for (size_t i = 0; i < _countof(boxes); i++)
        if (Checked(boxes[i])) flags |= (1u << i);
    int count = 0;
    const StarMftFamily* fams = StarMftFamilies(count);
    std::wstring disabled;
    for (int i = 0; i < count && i < (int)d->familyOn.size(); i++) {
        if (d->familyOn[i]) continue;
        if (!disabled.empty()) disabled += L",";
        disabled += Lower(fams[i].key);
    }
    if (disabled.empty()) disabled = L"-";
    wchar_t arg[1024];
    swprintf_s(arg, L"--codecs-ui --codec-manager-state=v1:%lu:%d:%s",
               (unsigned long)flags, SelectedMode(d), disabled.c_str());
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = hwnd;
    sei.lpVerb = L"runas";
    sei.lpFile = exePath;
    sei.lpParameters = arg;
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) return false;
    CloseHandle(sei.hProcess);
    return true;
}

static LRESULT CALLBACK CodecMgrWndProc(HWND hwnd, UINT uMsg, WPARAM wParam,
                                        LPARAM lParam) {
    CodecMgrData* d = (CodecMgrData*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (uMsg) {
    case WM_CREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        d = (CodecMgrData*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)d);
        HINSTANCE hInst = cs->hInstance;
        const int LX = 16, LW = 430, RX = 462, RW = 502;

        auto section = [&](const wchar_t* text, int x, int y, int w) {
            HWND h = CreateWindowExW(0, L"STATIC", text,
                WS_CHILD | WS_VISIBLE, x, y, w, 16, hwnd, nullptr, hInst,
                nullptr);
            SendMessageW(h, WM_SETFONT, (WPARAM)d->hFontSection, TRUE);
            SetPropW(h, L"StarSection", (HANDLE)1);
            return h;
        };
        auto note = [&](const wchar_t* text, int x, int y, int w, int hgt,
                        int id = 0) {
            HWND h = CreateWindowExW(0, L"STATIC", text,
                WS_CHILD | WS_VISIBLE, x, y, w, hgt, hwnd,
                (HMENU)(INT_PTR)id, hInst, nullptr);
            SendMessageW(h, WM_SETFONT, (WPARAM)d->hFontSmall, TRUE);
            return h;
        };
        auto check = [&](int id, const wchar_t* text, int x, int y, int w) {
            HWND h = CreateWindowExW(0, L"BUTTON", text,
                WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, x, y, w, 19, hwnd,
                (HMENU)(INT_PTR)id, hInst, nullptr);
            SendMessageW(h, WM_SETFONT, (WPARAM)d->hFontBody, TRUE);
            return h;
        };
        auto button = [&](int id, const wchar_t* text, int x, int y, int w,
                          int hgt = 30, bool def = false) {
            HWND h = CreateWindowExW(0, L"BUTTON", text,
                WS_CHILD | WS_VISIBLE |
                    (def ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON),
                x, y, w, hgt, hwnd, (HMENU)(INT_PTR)id, hInst, nullptr);
            SendMessageW(h, WM_SETFONT, (WPARAM)d->hFontBody, TRUE);
            return h;
        };

        // ---- Left: mode, pictures, video/audio, Windows integration ----
        int y = 50;
        section(L"How should Windows use StarPlayer codecs?", LX, y, LW);
        y += 16;
        d->hRadioStock = CreateWindowExW(0, L"BUTTON",
            L"Stock only - Windows' own codecs",
            WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP,
            LX, y, LW, 19, hwnd, (HMENU)(INT_PTR)IDC_CM_RADIO_STOCK, hInst,
            nullptr);
        d->hRadioPref = CreateWindowExW(0, L"BUTTON",
            L"Star Preferred - StarPlayer added, Windows as fallback",
            WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
            LX, y + 19, LW, 19, hwnd, (HMENU)(INT_PTR)IDC_CM_RADIO_PREF,
            hInst, nullptr);
        d->hRadioOnly = CreateWindowExW(0, L"BUTTON",
            L"Star Only - StarPlayer first, stock handlers off",
            WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
            LX, y + 38, LW, 19, hwnd, (HMENU)(INT_PTR)IDC_CM_RADIO_ONLY,
            hInst, nullptr);
        for (HWND r : { d->hRadioStock, d->hRadioPref, d->hRadioOnly })
            SendMessageW(r, WM_SETFONT, (WPARAM)d->hFontBody, TRUE);
        y += 57;
        d->hModeNote = note(L"", LX + 18, y, LW - 18, 26,
                            IDC_CM_STATIC_MODE_NOTE);
        y += 30;
        button(IDC_CM_BTN_APPLY_MODE, L"Apply mode", LX, y, 130, 28);
        button(IDC_CM_BTN_BACKUP, L"Back up stock", LX + 135, y, 145, 28);
        button(IDC_CM_BTN_RESTORE, L"Restore stock", LX + 285, y, 145, 28);
        y += 36;

        section(L"Pictures in other apps (Windows Imaging Component)",
                LX, y, LW);
        y += 16;
        d->hChkWicDec = check(IDC_CM_CHK_WIC_DEC,
            L"Open pictures: WebP, AVIF, HEIC, JPEG XL, SVG, PDF, RAW...",
            LX, y, LW);
        d->hChkWicEnc = check(IDC_CM_CHK_WIC_ENC,
            L"Save pictures: PNG, JPEG, WebP, AVIF, JPEG XL, EXR...",
            LX, y + 19, LW);
        y += 42;

        section(L"Video && audio in other apps (Media Foundation)", LX, y, LW);
        y += 16;
        d->hChkMft = check(IDC_CM_CHK_MFT,
            L"Play video/audio (HEVC, AV1, VP9, Opus, FLAC, DTS...)",
            LX, y, LW);
        d->hChkMftEnc = check(IDC_CM_CHK_MFT_ENC,
            L"Save/convert video && audio (H.264/HEVC/AV1, AAC/Opus)",
            LX, y + 19, LW);
        d->hChkByteStream = check(IDC_CM_CHK_BYTESTREAM,
            L"Open files other apps cannot: MKV, WebM, AVI, FLV, TS...",
            LX, y + 38, LW);
        d->hChkScheme = check(IDC_CM_CHK_SCHEME,
            L"Open streams: HLS, DASH, RTSP, RTMP (registers with files)",
            LX, y + 57, LW);
        d->hChkHw = check(IDC_CM_CHK_HW,
            L"Use the graphics card when possible (hardware decoding)",
            LX, y + 76, LW);
        y += 99;

        section(L"Windows integration", LX, y, LW);
        y += 16;
        d->hChkShell = check(IDC_CM_CHK_SHELL,
            L"Explorer thumbnails, icons && preview pane", LX, y, LW);
        d->hChkNamespace = check(IDC_CM_CHK_NAMESPACE,
            L"'StarPlayer' folder in Explorer (This PC && sidebar)",
            LX, y + 19, LW);
        d->hChkAlias = check(IDC_CM_CHK_ALIAS,
            L"'starplayer' command (Run box, CMD, PowerShell)",
            LX, y + 38, LW);
        d->hChkWmpAlias = check(IDC_CM_CHK_WMP_ALIAS,
            L"Replace Windows Media Player ('wmplayer' opens StarPlayer)",
            LX, y + 57, LW);
        d->hChkOpenWith = check(IDC_CM_CHK_OPENWITH,
            L"Show in 'Open With' && Default Apps", LX, y + 76, LW);
        d->hChkPath = check(IDC_CM_CHK_PATH,
            L"Share FFmpeg libraries with other tools (PATH)", LX, y + 95, LW);
        d->hChkDShow = check(IDC_CM_CHK_DSHOW_LAV,
            L"Old DirectShow apps filter pack (LAV, downloads filters)",
            LX, y + 114, LW);

        // ---- Right: individual codecs, sinks, shim ----
        int ry = 50;
        section(L"Individual video && audio codecs", RX, ry, RW);
        ry += 16;
        note(L"Ticked codecs are offered to other apps. Untick one to let "
             L"Windows' own codec handle it instead. Scroll for all 27.",
             RX, ry, RW, 26);
        ry += 30;
        d->hEditSearch = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, RX, ry, 326, 24, hwnd,
            (HMENU)(INT_PTR)IDC_CM_EDIT_SEARCH, hInst, nullptr);
        SendMessageW(d->hEditSearch, WM_SETFONT, (WPARAM)d->hFontBody, TRUE);
        SendMessageW(d->hEditSearch, EM_SETCUEBANNER, TRUE,
                     (LPARAM)L"Search codecs (e.g. hevc, flac, video)");
        HWND bOn = button(IDC_CM_BTN_ALL_ON, L"Tick shown",
                          RX + 330, ry, 84, 24);
        HWND bOff = button(IDC_CM_BTN_ALL_OFF, L"Untick shown",
                           RX + 418, ry, 84, 24);
        SendMessageW(bOn, WM_SETFONT, (WPARAM)d->hFontSmall, TRUE);
        SendMessageW(bOff, WM_SETFONT, (WPARAM)d->hFontSmall, TRUE);
        ry += 28;
        d->hListFamilies = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT |
                LVS_SINGLESEL | LVS_SHOWSELALWAYS,
            RX, ry, RW, 264, hwnd, (HMENU)(INT_PTR)IDC_CM_LIST_FAMILIES,
            hInst, nullptr);
        ListView_SetExtendedListViewStyle(d->hListFamilies,
            LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
        SendMessageW(d->hListFamilies, WM_SETFONT, (WPARAM)d->hFontBody,
                     TRUE);
        ListView_SetBkColor(d->hListFamilies, RGB(22, 24, 30));
        ListView_SetTextBkColor(d->hListFamilies, RGB(22, 24, 30));
        ListView_SetTextColor(d->hListFamilies, RGB(220, 228, 240));
        struct Col { const wchar_t* text; int width; };
        const Col cols[] = { { L"Codec (tick = use StarPlayer)", 268 },
                             { L"Kind", 60 }, { L"Status", 140 } };
        for (int i = 0; i < 3; i++) {
            LVCOLUMNW col = {};
            col.mask = LVCF_TEXT | LVCF_WIDTH;
            col.pszText = const_cast<wchar_t*>(cols[i].text);
            col.cx = cols[i].width;
            ListView_InsertColumn(d->hListFamilies, i, &col);
        }
        ry += 272;
        section(L"Saving video from other apps (media sinks, status only)",
                RX, ry, RW);
        ry += 16;
        d->hEditSinks = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL,
            RX, ry, RW, 72, hwnd, (HMENU)(INT_PTR)IDC_CM_EDIT_SINKS, hInst,
            nullptr);
        SendMessageW(d->hEditSinks, WM_SETFONT, (WPARAM)d->hFontSmall, TRUE);
        ry += 76;
        d->hShimNote = note(L"", RX, ry, RW, 32, IDC_CM_STATIC_SHIM);

        // ---- Bottom: results + actions ----
        d->hEditResults = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL,
            LX, 528, 948, 84, hwnd, (HMENU)(INT_PTR)IDC_CM_EDIT_RESULTS,
            hInst, nullptr);
        SendMessageW(d->hEditResults, WM_SETFONT, (WPARAM)d->hFontSmall,
                     TRUE);
        button(IDC_CM_BTN_APPLY, L"Apply ticked options", LX, 620, 190, 32,
               true);
        button(IDC_CM_BTN_TEST_MF, L"Test video/audio", 214, 620, 150, 32);
        button(IDC_CM_BTN_TEST_WIC, L"Test pictures", 372, 620, 140, 32);
        button(IDC_CM_BTN_LIST, L"List codecs", 520, 620, 120, 32);
        button(IDC_CM_BTN_UNINSTALL, L"Uninstall all", 648, 620, 130, 32);
        button(IDC_CM_BTN_CLOSE, L"Close", 874, 620, 90, 32);

        RefreshFromSystem(d, false);
        if (d->hasIncomingState) {
            for (size_t i = 0; i < _countof(kStateCheckIds); i++)
                SetChecked(GetDlgItem(hwnd, kStateCheckIds[i]),
                           (d->incomingFlags & (1u << i)) != 0);
            SetChecked(d->hRadioStock, d->incomingMode == 0);
            SetChecked(d->hRadioPref, d->incomingMode == 1);
            SetChecked(d->hRadioOnly, d->incomingMode == 2);
            int count = 0;
            const StarMftFamily* fams = StarMftFamilies(count);
            d->familyOn.assign(count, true);
            for (int i = 0; i < count; i++)
                for (const auto& k : d->incomingDisabled)
                    if (k == Lower(fams[i].key)) d->familyOn[i] = false;
            RebuildFamilyList(d);
            SetResults(d, L"Reopened as administrator with your ticks kept. "
                          L"Press \"Apply ticked options\" to register them "
                          L"for other apps.\r\n\r\n" + StatusSummary(d));
        } else {
            SetResults(d, StatusSummary(d));
        }
        UpdateModeNote(d);
        return 0;
    }

    case WM_NOTIFY: {
        NMHDR* hdr = (NMHDR*)lParam;
        if (d && hdr->idFrom == IDC_CM_LIST_FAMILIES &&
            hdr->code == LVN_ITEMCHANGED && !d->rebuildingList) {
            NMLISTVIEW* lv = (NMLISTVIEW*)lParam;
            if ((lv->uChanged & LVIF_STATE) &&
                ((lv->uNewState ^ lv->uOldState) & LVIS_STATEIMAGEMASK)) {
                int fam = (int)lv->lParam;
                if (fam >= 0 && fam < (int)d->familyOn.size()) {
                    d->familyOn[fam] =
                        ListView_GetCheckState(d->hListFamilies,
                                               lv->iItem) != FALSE;
                    int count = 0;
                    const StarMftFamily* fams = StarMftFamilies(count);
                    const wchar_t* status =
                        !StarMftFamilyAvailable(fams[fam])
                            ? L"Not in this build"
                            : (d->familyOn[fam]
                                   ? L"Ready"
                                   : L"Off - Windows handles it");
                    ListView_SetItemText(d->hListFamilies, lv->iItem, 2,
                                         const_cast<wchar_t*>(status));
                }
            }
        }
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int code = HIWORD(wParam);
        if (!d) return 0;

        if (id == IDC_CM_EDIT_SEARCH && code == EN_CHANGE) {
            RebuildFamilyList(d);
            return 0;
        }
        if (id == IDC_CM_BTN_ALL_ON || id == IDC_CM_BTN_ALL_OFF) {
            for (int fam : d->filtered) d->familyOn[fam] =
                (id == IDC_CM_BTN_ALL_ON);
            RebuildFamilyList(d);
            return 0;
        }
        if (id == IDC_CM_RADIO_STOCK || id == IDC_CM_RADIO_PREF ||
            id == IDC_CM_RADIO_ONLY) {
            // Picking a mode presets the codec ticks; integration ticks
            // and individual codecs are left alone.
            bool on = id != IDC_CM_RADIO_STOCK;
            for (HWND h : { d->hChkWicDec, d->hChkWicEnc, d->hChkMft,
                            d->hChkMftEnc, d->hChkByteStream, d->hChkScheme })
                SetChecked(h, on);
            UpdateModeNote(d);
            return 0;
        }
        if (id == IDC_CM_BTN_APPLY) {
            if (SystemCodecs::IsProcessElevated()) {
                SetResults(d, L"Applying... please wait.");
                UpdateWindow(hwnd);
                std::wstring summary;
                ApplyGranular(d, summary);
                RefreshFromSystem(d, true);
                UpdateModeNote(d);
                SetResults(d, summary);
            } else {
                std::wstring note;
                SaveConfig(d, note);
                int answer = MessageBoxW(hwnd,
                    L"Registering codecs for other apps needs administrator "
                    L"approval. Your choices have been saved.\n\nReopen the "
                    L"Codec Manager as administrator now (your ticks are "
                    L"kept)? You then press \"Apply ticked options\" once "
                    L"more.",
                    L"Codec Manager - administrator approval needed",
                    MB_YESNO | MB_ICONQUESTION);
                if (answer == IDYES && RelaunchElevated(hwnd, d)) {
                    DestroyWindow(hwnd);
                } else {
                    SetResults(d, note + L"\r\nRegistration was not changed "
                        L"(no administrator approval). The saved choices "
                        L"apply next time codecs are installed, and match "
                        L"the command line (--mft-disable / --hw-mft).");
                }
            }
            return 0;
        }
        if (id == IDC_CM_BTN_APPLY_MODE) {
            int mode = SelectedMode(d);
            if (mode == 2 && MessageBoxW(hwnd,
                    L"Star Only backs up then disables Windows' own file "
                    L"and stream handlers for formats StarPlayer claims, "
                    L"so other apps must use StarPlayer. Windows' decoder "
                    L"codecs stay registered, System32 files are never "
                    L"touched, and protected (DRM) playback is not "
                    L"replaced. \"Restore stock\" undoes this.\n\nContinue?",
                    L"Star Only mode", MB_YESNO | MB_ICONWARNING) != IDYES)
                return 0;
            std::wstring note;
            SaveConfig(d, note);
            SetResults(d, L"Applying mode... please wait.");
            UpdateWindow(hwnd);
            std::wstring summary;
            if (SystemCodecs::IsProcessElevated()) {
                auto m = mode == 0 ? SystemCodecs::ReplaceMode::Stock
                       : mode == 2 ? SystemCodecs::ReplaceMode::StarOnly
                                   : SystemCodecs::ReplaceMode::StarPreferred;
                SystemCodecs::ApplyReplaceMode(m, summary);
            } else {
                const wchar_t* arg = mode == 0 ? L"--replace-mode=stock"
                                   : mode == 2 ? L"--replace-mode=star-only"
                                               : L"--replace-mode=star-preferred";
                bool ok = RunElevatedCodecCommand(hwnd, arg);
                summary = ok ? L"Mode applied."
                             : L"Administrator approval was cancelled, or "
                               L"registration failed. Nothing was changed "
                               L"by this attempt.";
            }
            RefreshFromSystem(d, true);
            UpdateModeNote(d);
            SetResults(d, note + L"\r\n" + summary + L"\r\n\r\n" +
                              StatusSummary(d));
            return 0;
        }
        if (id == IDC_CM_BTN_BACKUP) {
            if (SystemCodecs::IsProcessElevated()) {
                std::wstring summary;
                BackupStockHandlersOnly(summary);
                RefreshFromSystem(d, true);
                UpdateModeNote(d);
                SetResults(d, summary);
            } else {
                int answer = MessageBoxW(hwnd,
                    L"Writing the stock-handler backup needs administrator "
                    L"approval. (Star Only mode also backs up automatically "
                    L"before disabling anything.)\n\nReopen the Codec "
                    L"Manager as administrator now (your ticks are kept)?",
                    L"Back up stock handlers",
                    MB_YESNO | MB_ICONQUESTION);
                if (answer == IDYES && RelaunchElevated(hwnd, d))
                    DestroyWindow(hwnd);
            }
            return 0;
        }
        if (id == IDC_CM_BTN_RESTORE) {
            std::wstring summary;
            if (SystemCodecs::IsProcessElevated()) {
                SystemCodecs::RestoreStockCodecs(summary);
            } else {
                bool ok = RunElevatedCodecCommand(
                    hwnd, L"--restore-stock-codecs");
                summary = ok ? L"Stock handlers restored from backup."
                             : L"Administrator approval was cancelled, or "
                               L"no backup was found.";
            }
            RefreshFromSystem(d, true);
            UpdateModeNote(d);
            SetResults(d, summary + L"\r\n\r\n" + StatusSummary(d));
            return 0;
        }
        if (id == IDC_CM_BTN_TEST_MF) {
            SetResults(d, L"Testing video/audio codecs (same as "
                          L"--test-mf)... please wait.");
            UpdateWindow(hwnd);
            std::wstring report;
            bool ok = SystemCodecs::TestMfLive(report);
            SetResults(d, std::wstring(ok ? L"Video/audio test: StarPlayer "
                        L"codecs found.\r\n\r\n"
                        : L"Video/audio test: no StarPlayer codecs found - "
                          L"apply Star Preferred first.\r\n\r\n") + report);
            return 0;
        }
        if (id == IDC_CM_BTN_TEST_WIC) {
            SetResults(d, L"Testing picture codecs (same as --test-wic)..."
                          L" please wait.");
            UpdateWindow(hwnd);
            std::wstring report;
            bool ok = SystemCodecs::TestWicCodecLive(report);
            SetResults(d, std::wstring(ok ? L"Picture test passed.\r\n\r\n"
                        : L"Picture test did not pass - see below.\r\n\r\n") +
                        report);
            return 0;
        }
        if (id == IDC_CM_BTN_LIST) {
            SetResults(d, L"Codec list (same as --mft-list, plus hardware "
                          L"and sinks):\r\n\r\n" + StarPerCodecReport() +
                          L"\r\n" + StarHardwareMftReport());
            return 0;
        }
        if (id == IDC_CM_BTN_UNINSTALL) {
            if (MessageBoxW(hwnd,
                    L"Remove all StarPlayer system codecs and Windows "
                    L"integration? StarPlayer itself stays installed and "
                    L"keeps playing everything. Stock handlers can be "
                    L"restored afterwards if a backup exists.",
                    L"Uninstall all codecs",
                    MB_YESNO | MB_ICONWARNING) != IDYES)
                return 0;
            std::wstring summary;
            if (SystemCodecs::IsProcessElevated()) {
                SystemCodecs::UninstallAll(summary);
            } else {
                bool ok = RunElevatedCodecCommand(hwnd,
                                                  L"--uninstall-codecs");
                summary = ok ? L"All StarPlayer system codecs and "
                               L"integration removed."
                             : L"Administrator approval was cancelled.";
            }
            RefreshFromSystem(d, false);
            UpdateModeNote(d);
            SetResults(d, summary + L"\r\n\r\n" + StatusSummary(d));
            return 0;
        }
        if (id == IDC_CM_BTN_CLOSE || id == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, d->hBrBg);
        RECT rcHdr = { 0, 0, rc.right, 46 };
        HBRUSH hHdr = CreateSolidBrush(RGB(14, 24, 44));
        FillRect(hdc, &rcHdr, hHdr);
        DeleteObject(hHdr);
        HPEN hLine = CreatePen(PS_SOLID, 1, RGB(0, 180, 240));
        HGDIOBJ oldP = SelectObject(hdc, hLine);
        MoveToEx(hdc, 0, 46, nullptr);
        LineTo(hdc, rc.right, 46);
        SelectObject(hdc, oldP);
        DeleteObject(hLine);
        SetBkMode(hdc, TRANSPARENT);
        HGDIOBJ oldF = SelectObject(hdc, d->hFontTitle);
        SetTextColor(hdc, RGB(0, 225, 255));
        RECT rcTitle = { 16, 0, rc.right - 220, 46 };
        DrawTextW(hdc, L"Codec Manager - let other apps use StarPlayer",
                  -1, &rcTitle, DT_SINGLELINE | DT_VCENTER);
        SelectObject(hdc, d->hFontSmall);
        SetTextColor(hdc, RGB(150, 175, 205));
        RECT rcVer = { rc.right - 216, 0, rc.right - 16, 46 };
        DrawTextW(hdc, L"StarPlayer " STARPLAYER_VERSION_WSTR, -1, &rcVer,
                  DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
        SelectObject(hdc, oldF);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdcS = (HDC)wParam;
        bool section = GetPropW((HWND)lParam, L"StarSection") != nullptr;
        SetTextColor(hdcS, section ? RGB(0, 200, 245)
                                   : RGB(220, 228, 240));
        SetBkColor(hdcS, RGB(22, 24, 30));
        return (LRESULT)d->hBrBg;
    }

    case WM_CTLCOLOREDIT: {
        HDC hdcE = (HDC)wParam;
        SetTextColor(hdcE, RGB(140, 235, 255));
        SetBkColor(hdcE, RGB(14, 16, 22));
        return (LRESULT)d->hBrEdit;
    }

    case WM_DESTROY: {
        if (d) {
            for (HFONT f : { d->hFontTitle, d->hFontBody, d->hFontSmall,
                             d->hFontSection })
                if (f) DeleteObject(f);
            if (d->hBrBg) DeleteObject(d->hBrBg);
            if (d->hBrEdit) DeleteObject(d->hBrEdit);
            delete d;
        }
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

void CCodecManagerDialog::Show(HWND hParent) {
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES };
    InitCommonControlsEx(&icc);

    CodecMgrData* d = new CodecMgrData();
    d->hParent = hParent;

    // State handed over by an unelevated instance of this dialog when it
    // relaunched elevated (see RelaunchElevated). Not a public CLI flag.
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        const std::wstring prefix = L"--codec-manager-state=v1:";
        for (int i = 1; i < argc; i++) {
            std::wstring arg = argv[i];
            if (arg.rfind(prefix, 0) != 0) continue;
            std::wstring rest = arg.substr(prefix.size());
            size_t p1 = rest.find(L':'), p2 = rest.find(L':', p1 + 1);
            if (p1 == std::wstring::npos || p2 == std::wstring::npos)
                continue;
            d->incomingFlags =
                (DWORD)wcstoul(rest.substr(0, p1).c_str(), nullptr, 10);
            d->incomingMode =
                _wtoi(rest.substr(p1 + 1, p2 - p1 - 1).c_str());
            std::wstring csv = rest.substr(p2 + 1);
            if (csv != L"-") {
                size_t start = 0;
                while (start <= csv.size()) {
                    size_t comma = csv.find(L',', start);
                    std::wstring key = csv.substr(
                        start, comma == std::wstring::npos
                                   ? comma : comma - start);
                    if (!key.empty()) d->incomingDisabled.push_back(key);
                    if (comma == std::wstring::npos) break;
                    start = comma + 1;
                }
            }
            d->hasIncomingState = true;
        }
        LocalFree(argv);
    }

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(hInst, SZ_CODEC_MGR_CLASS, &wc)) {
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = CodecMgrWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = CreateSolidBrush(RGB(22, 24, 30));
        wc.lpszClassName = SZ_CODEC_MGR_CLASS;
        RegisterClassExW(&wc);
    }

    auto font = [](int px, int weight) {
        return CreateFontW(px, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    };
    d->hFontTitle = font(18, FW_SEMIBOLD);
    d->hFontSection = font(14, FW_SEMIBOLD);
    d->hFontBody = font(14, FW_NORMAL);
    d->hFontSmall = font(12, FW_NORMAL);
    d->hBrBg = CreateSolidBrush(RGB(22, 24, 30));
    d->hBrEdit = CreateSolidBrush(RGB(14, 16, 22));

    RECT work = {};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int w = 996, h = 704;
    int x = work.left + ((work.right - work.left) - w) / 2;
    int y = work.top + ((work.bottom - work.top) - h) / 2;
    if (x < work.left) x = work.left;
    if (y < work.top) y = work.top;

    HWND hDlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, SZ_CODEC_MGR_CLASS,
        L"Codec Manager - StarPlayer",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, w, h, hParent, nullptr, hInst, d);

    if (hDlg) {
        if (hParent) EnableWindow(hParent, FALSE);
        MSG msg;
        while (IsWindow(hDlg) && GetMessageW(&msg, nullptr, 0, 0)) {
            if (!IsDialogMessageW(hDlg, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        if (hParent) {
            EnableWindow(hParent, TRUE);
            SetForegroundWindow(hParent);
        }
    } else {
        delete d;
    }
}
