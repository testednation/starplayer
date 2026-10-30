// AudioCdDialog.cpp  –  audio CD track list + digital extraction playback
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winioctl.h>
#include <ntddcdrm.h>
#include <mmsystem.h>
#include <shlobj.h>
#include <string>
#include <vector>
#include <thread>
#include "AudioCdDialog.h"
#include "StarPlayerApp.h"

#pragma comment(lib, "winmm.lib")

#define IDC_CD_LIST   2701
#define IDC_CD_PLAY   2702
#define IDC_CD_EJECT  2703
#define IDC_CD_CLOSE  2704
#define IDC_CD_STATUS 2705

// Worker -> UI messages
#define CD_MSG_TRACKS_READY (WM_APP + 350)  // wParam 1 = audio tracks found
#define CD_MSG_EXTRACT_DONE (WM_APP + 351)  // lParam heap wstring wav path (or empty = failed)
#define CD_MSG_STATUS       (WM_APP + 352)  // lParam heap wstring

namespace {

struct TrackInfo {
    int number;
    int startLba;
    int endLba;      // exclusive
    int minutes, seconds;
};

struct CdCtx {
    HWND hwnd;
    HWND hList;
    HWND hStatus;
    CStarPlayerApp* pApp;
    std::wstring drive;              // L"D:\\"
    std::vector<TrackInfo> tracks;
    volatile LONG workers = 0;
    volatile bool extracting = false;
};

std::string WideToUtf8Loc(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
std::wstring Utf8ToWideLoc(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

int LbaFromMsf(int m, int s, int f) { return (m * 60 + s) * 75 + f - 150; }

std::wstring GetTempStarPlayerDir() {
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    std::wstring dir = std::wstring(tmp) + L"StarPlayer";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

// ---------------- TOC reader ----------------
bool ReadToc(const std::wstring& drive, std::vector<TrackInfo>& out) {
    std::wstring dosDev = L"\\\\.\\" + drive.substr(0, drive.find_first_of(L':') + 1);
    HANDLE h = CreateFileW(dosDev.c_str(), GENERIC_READ, FILE_SHARE_READ,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;

    CDROM_TOC toc = {};
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_CDROM_READ_TOC, nullptr, 0,
                              &toc, sizeof(toc), &bytes, nullptr);
    if (!ok) { CloseHandle(h); return false; }

    int trackCount = toc.LastTrack - toc.FirstTrack + 1;
    for (int i = 0; i < trackCount; i++) {
        TRACK_DATA& td = toc.TrackData[i];
        TRACK_DATA& next = toc.TrackData[i + 1]; // last entry is the lead-out (AA)
        bool isData = (td.Control & 0x04) != 0;
        if (isData) continue;
        TrackInfo t;
        t.number = td.TrackNumber;
        t.startLba = LbaFromMsf(td.Address[1], td.Address[2], td.Address[3]);
        t.endLba = LbaFromMsf(next.Address[1], next.Address[2], next.Address[3]);
        int totalSec = (t.endLba - t.startLba) / 75;
        t.minutes = totalSec / 60;
        t.seconds = totalSec % 60;
        if (t.endLba > t.startLba) out.push_back(t);
    }
    CloseHandle(h);
    return !out.empty();
}

// ---------------- Track extractor (worker) ----------------
bool ExtractTrack(const std::wstring& drive, const TrackInfo& t,
                  const std::wstring& outWav, HWND hwnd) {
    std::wstring dosDev = L"\\\\.\\" + drive.substr(0, drive.find_first_of(L':') + 1);
    HANDLE h = CreateFileW(dosDev.c_str(), GENERIC_READ, FILE_SHARE_READ,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;

    FILE* f = _wfopen(outWav.c_str(), L"wb");
    if (!f) { CloseHandle(h); return false; }

    long long totalSectors = t.endLba - t.startLba;
    long long dataBytes = totalSectors * 2352LL;

    // WAV header (filled after extraction)
    BYTE hdr[44] = {};
    memcpy(hdr + 0, "RIFF", 4);
    DWORD riffSize = (DWORD)(36 + dataBytes);
    memcpy(hdr + 4, &riffSize, 4);
    memcpy(hdr + 8, "WAVE", 4);
    memcpy(hdr + 12, "fmt ", 4);
    DWORD fmtSize = 16; memcpy(hdr + 16, &fmtSize, 4);
    WORD fmtTag = 1, ch = 2; DWORD rate = 44100, byteRate = 44100 * 4;
    WORD blockAlign = 4, bits = 16;
    memcpy(hdr + 20, &fmtTag, 2); memcpy(hdr + 22, &ch, 2);
    memcpy(hdr + 24, &rate, 4); memcpy(hdr + 28, &byteRate, 4);
    memcpy(hdr + 32, &blockAlign, 2); memcpy(hdr + 34, &bits, 2);
    memcpy(hdr + 36, "data", 4);
    DWORD dataSize = (DWORD)dataBytes; memcpy(hdr + 40, &dataSize, 4);
    fwrite(hdr, 1, 44, f);

    const int BATCH = 20; // sectors per raw read
    RAW_READ_INFO rri = {};
    rri.TrackMode = CDDA;
    std::vector<BYTE> buf(BATCH * 2352);

    bool ok = true;
    for (long long sec = t.startLba; sec < t.endLba && ok; sec += BATCH) {
        long long count = (t.endLba - sec < BATCH) ? (t.endLba - sec) : BATCH;
        rri.DiskOffset.QuadPart = sec * 2048LL; // CD-ROM offset is in 2048-byte blocks
        rri.SectorCount = (DWORD)count;
        DWORD got = 0;
        if (!DeviceIoControl(h, IOCTL_CDROM_RAW_READ, &rri, sizeof(rri),
                             buf.data(), (DWORD)(count * 2352), &got, nullptr)) {
            ok = false;
            break;
        }
        // CDDA 2352 layout: pure little-endian stereo samples (588 frames)
        fwrite(buf.data(), 1, (size_t)(count * 2352), f);

        UINT pct = (UINT)((sec - t.startLba) * 100 / totalSectors);
        wchar_t status[128];
        swprintf_s(status, L"Extracting track %d... %u%%", t.number, pct);
        PostMessageW(hwnd, CD_MSG_STATUS, 0,
                     (LPARAM)(new std::wstring(status)));
    }

    fclose(f);
    CloseHandle(h);
    if (!ok) DeleteFileW(outWav.c_str());
    return ok;
}

struct ExtractParams {
    CdCtx* ctx;
    TrackInfo track;
};

DWORD WINAPI ExtractThread(LPVOID lp) {
    ExtractParams* ep = (ExtractParams*)lp;
    CdCtx* ctx = ep->ctx;

    wchar_t name[64];
    swprintf_s(name, L"CDTrack_%02d.wav", ep->track.number);
    std::wstring out = GetTempStarPlayerDir() + L"\\" + name;

    bool ok = ExtractTrack(ctx->drive, ep->track, out, ctx->hwnd);
    PostMessageW(ctx->hwnd, CD_MSG_EXTRACT_DONE, ok ? 1 : 0,
                 (LPARAM)(new std::wstring(ok ? out : L"")));
    InterlockedDecrement(&ctx->workers);
    delete ep;
    return 0;
}

DWORD WINAPI TocThread(LPVOID lp) {
    CdCtx* ctx = (CdCtx*)lp;
    std::vector<TrackInfo> tracks;
    bool ok = ReadToc(ctx->drive, tracks);
    if (ok) ctx->tracks = tracks;
    PostMessageW(ctx->hwnd, CD_MSG_TRACKS_READY, ok ? 1 : 0, 0);
    InterlockedDecrement(&ctx->workers);
    return 0;
}

// ---------------- UI ----------------
LRESULT CALLBACK CdWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static CdCtx* ctx = nullptr;
    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        ctx = (CdCtx*)cs->lpCreateParams;
        ctx->hwnd = hwnd;
        return TRUE;
    }
    case WM_CREATE: {
        HFONT hFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

        ctx->hList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY,
            10, 10, 330, 260, hwnd, (HMENU)(UINT_PTR)IDC_CD_LIST, nullptr, nullptr);
        SendMessageW(ctx->hList, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND hPlay = CreateWindowExW(0, L"BUTTON", L"\x25B6  Play Track",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            10, 280, 110, 28, hwnd, (HMENU)(UINT_PTR)IDC_CD_PLAY, nullptr, nullptr);
        HWND hEject = CreateWindowExW(0, L"BUTTON", L"Eject",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            130, 280, 70, 28, hwnd, (HMENU)(UINT_PTR)IDC_CD_EJECT, nullptr, nullptr);
        HWND hClose = CreateWindowExW(0, L"BUTTON", L"Close",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            270, 280, 70, 28, hwnd, (HMENU)(UINT_PTR)IDC_CD_CLOSE, nullptr, nullptr);
        ctx->hStatus = CreateWindowExW(0, L"STATIC", L"Reading table of contents...",
            WS_CHILD | WS_VISIBLE, 10, 316, 330, 20, hwnd, nullptr, nullptr, nullptr);

        HWND ctrls[] = { hPlay, hEject, hClose, ctx->hStatus };
        for (HWND h : ctrls) SendMessageW(h, WM_SETFONT, (WPARAM)hFont, TRUE);
        EnableWindow(hPlay, FALSE);

        // Read TOC in a worker thread
        InterlockedIncrement(&ctx->workers);
        CreateThread(nullptr, 0, TocThread, ctx, 0, nullptr);
        return 0;
    }
    case CD_MSG_TRACKS_READY: {
        SendMessageW(ctx->hList, LB_RESETCONTENT, 0, 0);
        if (wParam) {
            for (const auto& t : ctx->tracks) {
                wchar_t row[96];
                swprintf_s(row, L"Track %02d   [%02d:%02d]", t.number, t.minutes, t.seconds);
                SendMessageW(ctx->hList, LB_ADDSTRING, 0, (LPARAM)row);
            }
            SendMessageW(ctx->hList, LB_SETCURSEL, 0, 0);
            EnableWindow(GetDlgItem(hwnd, IDC_CD_PLAY), TRUE);
            SetWindowTextW(ctx->hStatus, L"Audio CD ready. Select a track and press Play.");
        } else {
            SetWindowTextW(ctx->hStatus, L"No audio CD found in this drive (or no audio tracks).");
        }
        return 0;
    }
    case CD_MSG_STATUS: {
        std::wstring* p = (std::wstring*)lParam;
        if (p) { SetWindowTextW(ctx->hStatus, p->c_str()); delete p; }
        return 0;
    }
    case CD_MSG_EXTRACT_DONE: {
        ctx->extracting = false;
        std::wstring* p = (std::wstring*)lParam;
        std::wstring path = p ? *p : L"";
        delete p;
        EnableWindow(GetDlgItem(hwnd, IDC_CD_PLAY), TRUE);
        if (wParam && ctx->pApp) {
            SetWindowTextW(ctx->hStatus, L"Playing extracted track...");
            // Close first so playback OSD is visible; player takes it from here
            DestroyWindow(hwnd);
            ctx->pApp->OpenFile(path);
        } else {
            SetWindowTextW(ctx->hStatus, L"Extraction failed (drive may not support digital audio extraction).");
        }
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int note = HIWORD(wParam);
        if (id == IDC_CD_LIST && note == LBN_DBLCLK) {
            SendMessageW(hwnd, WM_COMMAND, IDC_CD_PLAY, 0);
            return 0;
        }
        if (id == IDC_CD_PLAY && !ctx->extracting) {
            int sel = (int)SendMessageW(ctx->hList, LB_GETCURSEL, 0, 0);
            if (sel == LB_ERR || sel >= (int)ctx->tracks.size()) return 0;
            ctx->extracting = true;
            EnableWindow(GetDlgItem(hwnd, IDC_CD_PLAY), FALSE);
            SetWindowTextW(ctx->hStatus, L"Extracting track...");
            InterlockedIncrement(&ctx->workers);
            ExtractParams* ep = new ExtractParams{ ctx, ctx->tracks[sel] };
            CreateThread(nullptr, 0, ExtractThread, ep, 0, nullptr);
            return 0;
        }
        if (id == IDC_CD_EJECT) {
            mciSendStringW((L"open " + ctx->drive.substr(0, 2) + L" type cdaudio alias spcd").c_str(), nullptr, 0, nullptr);
            mciSendStringW(L"set spcd door open", nullptr, 0, nullptr);
            mciSendStringW(L"close spcd", nullptr, 0, nullptr);
            return 0;
        }
        if (id == IDC_CD_CLOSE || id == IDCANCEL) { DestroyWindow(hwnd); return 0; }
        break;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (ctx->workers == 0) delete ctx;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

/*static*/ std::wstring CAudioCdDialog::FindFirstCdDrive() {
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; i++) {
        if (mask & (1u << i)) {
            wchar_t root[4] = { wchar_t(L'A' + i), L':', L'\\', 0 };
            if (GetDriveTypeW(root) == DRIVE_CDROM) return root;
        }
    }
    return L"";
}

/*static*/ void CAudioCdDialog::Show(HWND hParent, CStarPlayerApp* pApp,
                                     const std::wstring& drivePath) {
    std::wstring drive = drivePath;
    if (drive.empty() || drive.find(L':') == std::wstring::npos)
        drive = FindFirstCdDrive();
    if (drive.empty()) {
        MessageBoxW(hParent, L"No CD-ROM drive found.", L"Audio CD", MB_ICONINFORMATION);
        return;
    }

    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), L"StarPlayerAudioCd", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = CdWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = L"StarPlayerAudioCd";
        RegisterClassExW(&wc);
    }

    CdCtx* ctx = new CdCtx();
    ctx->pApp = pApp;
    ctx->drive = drive;

    int x = (GetSystemMetrics(SM_CXSCREEN) - 370) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - 380) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"StarPlayerAudioCd",
        (L"Audio CD  \x2013  " + drive.substr(0, 2)).c_str(),
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        x, y, 370, 380, hParent, nullptr, GetModuleHandleW(nullptr), ctx);
    if (!hwnd) { delete ctx; return; }

    if (hParent) EnableWindow(hParent, FALSE);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg = {};
    while (IsWindow(hwnd)) {
        BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) break;
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (hParent) {
        EnableWindow(hParent, TRUE);
        SetForegroundWindow(hParent);
    }
}
