#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include "VideoMergerDialog.h"
#include "DarkThemeUI.h"
#include "../Common.h"
#include "../Version.h"
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <sstream>
#include <thread>
#include <iomanip>

namespace {

static const wchar_t* SZ_MERGER_CLASS = L"StarPlayerVideoMergerClass";
static const wchar_t* SZ_TRIM_CLASS   = L"StarPlayerClipTrimClass";

static const UINT WM_MERGER_PROGRESS = WM_USER + 760;
static const UINT WM_MERGER_DONE     = WM_USER + 761;
static const UINT WM_SPLIT_DONE      = WM_USER + 762;

enum {
    IDC_VM_LIST         = 5601,
    IDC_VM_ADD          = 5602,
    IDC_VM_PLAYLIST     = 5603,
    IDC_VM_UP           = 5604,
    IDC_VM_DOWN         = 5605,
    IDC_VM_SORT         = 5606,
    IDC_VM_REVERSE      = 5607,
    IDC_VM_TRIM         = 5608,
    IDC_VM_DUP          = 5620,
    IDC_VM_REMOVE       = 5609,
    IDC_VM_CLEAR        = 5610,
    IDC_VM_FORMAT       = 5611,
    IDC_VM_OUTPATH      = 5612,
    IDC_VM_BROWSE       = 5613,
    IDC_VM_CHK_CHAPTERS = 5614,
    IDC_VM_CHK_ALLSTR   = 5615,
    IDC_VM_CHK_META     = 5616,
    IDC_VM_CHK_OPEN     = 5617,
    IDC_VM_START        = 5618,
    IDC_VM_CLOSE        = 5619,
    IDC_VM_SPLIT_EXP    = 5621
};

static const COLORREF kSegmentPalette[] = {
    RGB(14, 165, 233),  // Electric Cyan
    RGB(99, 102, 241),  // Indigo
    RGB(16, 185, 129),  // Emerald
    RGB(245, 158, 11),  // Amber
    RGB(168, 85, 247),  // Violet
    RGB(244, 63, 94),   // Rose
    RGB(20, 184, 166),  // Teal
    RGB(59, 130, 246)   // Royal Blue
};

static std::string WtoU8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 1 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
    return s;
}

static std::wstring U8toW(const char* s) {
    if (!s || !*s) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w(n > 1 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    return w;
}

static std::wstring UpperCodecName(const char* name) {
    if (!name || !*name) return L"?";
    std::wstring w = U8toW(name);
    if (w == L"h264") return L"H.264";
    if (w == L"hevc") return L"HEVC";
    if (w == L"av1")  return L"AV1";
    if (w == L"vp9")  return L"VP9";
    if (w == L"vp8")  return L"VP8";
    if (w == L"mpeg4") return L"MPEG-4";
    if (w == L"mpeg2video") return L"MPEG-2";
    if (w == L"prores") return L"ProRes";
    if (w == L"aac")  return L"AAC";
    if (w == L"opus") return L"Opus";
    if (w == L"mp3")  return L"MP3";
    if (w == L"flac") return L"FLAC";
    if (w == L"ac3")  return L"AC-3";
    if (w == L"eac3") return L"E-AC-3";
    if (w == L"vorbis") return L"Vorbis";
    if (w.rfind(L"pcm_", 0) == 0) return L"PCM";
    for (auto& c : w) c = (wchar_t)towupper(c);
    return w;
}

static std::wstring FormatBytes(uint64_t bytes) {
    wchar_t buf[64];
    if (bytes >= (1024ULL * 1024ULL * 1024ULL)) {
        swprintf_s(buf, L"%.2f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= (1024ULL * 1024ULL)) {
        swprintf_s(buf, L"%.1f MB", (double)bytes / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        swprintf_s(buf, L"%.0f KB", (double)bytes / 1024.0);
    } else {
        swprintf_s(buf, L"%llu B", (unsigned long long)bytes);
    }
    return buf;
}

static bool NaturalLess(const std::wstring& a, const std::wstring& b) {
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (iswdigit(a[i]) && iswdigit(b[j])) {
            uint64_t na = 0, nb = 0;
            while (i < a.size() && iswdigit(a[i])) { na = na * 10 + (a[i] - L'0'); ++i; }
            while (j < b.size() && iswdigit(b[j])) { nb = nb * 10 + (b[j] - L'0'); ++j; }
            if (na != nb) return na < nb;
        } else {
            wchar_t ca = (wchar_t)towlower(a[i]);
            wchar_t cb = (wchar_t)towlower(b[j]);
            if (ca != cb) return ca < cb;
            ++i; ++j;
        }
    }
    return a.size() < b.size();
}

static double ParseTimestamp(const std::wstring& text) {
    std::wstring s = text;
    while (!s.empty() && iswspace(s.front())) s.erase(s.begin());
    while (!s.empty() && iswspace(s.back())) s.pop_back();
    if (s.empty()) return -1.0;

    // Support HH:MM:SS.ms, MM:SS.ms, or raw seconds
    std::vector<double> parts;
    std::wstringstream ss(s);
    std::wstring tok;
    while (std::getline(ss, tok, L':')) {
        try {
            parts.push_back(std::stod(tok));
        } catch (...) {
            return -1.0;
        }
    }
    if (parts.size() == 1) return parts[0];
    if (parts.size() == 2) return parts[0] * 60.0 + parts[1];
    if (parts.size() == 3) return parts[0] * 3600.0 + parts[1] * 60.0 + parts[2];
    return -1.0;
}

static int GetStreamChannels(const AVCodecParameters* par) {
    if (!par) return 0;
    return par->ch_layout.nb_channels;
}

static std::wstring ExtensionForFormatIndex(int idx, const std::wstring& firstPath) {
    switch (idx) {
    case 1: return L".mp4";
    case 2: return L".mkv";
    case 3: return L".mov";
    case 4: return L".ts";
    case 5: return L".webm";
    case 0:
    default: {
        if (!firstPath.empty()) {
            std::wstring ext = std::filesystem::path(firstPath).extension().wstring();
            std::wstring low = ext;
            for (auto& c : low) c = (wchar_t)towlower(c);
            if (low == L".mp4" || low == L".mkv" || low == L".mov" ||
                low == L".ts"  || low == L".m2ts" || low == L".webm" ||
                low == L".avi" || low == L".flv" || low == L".m4v" ||
                low == L".mp3" || low == L".m4a" || low == L".ogg") {
                return low;
            }
        }
        return L".mp4";
    }
    }
}

static bool IsMp4OrMovExt(const std::wstring& path) {
    std::wstring ext = std::filesystem::path(path).extension().wstring();
    for (auto& c : ext) c = (wchar_t)towlower(c);
    return (ext == L".mp4" || ext == L".mov" || ext == L".m4v" || ext == L".m4a" || ext == L".3gp");
}

struct TrimDlgCtx {
    std::wstring clipName;
    double durationSec = 0.0;
    double inSec = -1.0;
    double outSec = -1.0;
    bool accepted = false;
    HWND hEditIn = nullptr;
    HWND hEditOut = nullptr;
    HFONT hFont = nullptr;
    HFONT hBold = nullptr;
    HBRUSH hBg = nullptr;
    HBRUSH hEditBg = nullptr;
};

static LRESULT CALLBACK ClipTrimWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    TrimDlgCtx* tc = reinterpret_cast<TrimDlgCtx*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        tc = reinterpret_cast<TrimDlgCtx*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(tc));
        DarkUI::ApplyDarkTitleBar(hwnd);

        tc->hBg = CreateSolidBrush(DarkUI::kBgWindow);
        tc->hEditBg = CreateSolidBrush(DarkUI::kBgInput);
        tc->hFont = DarkUI::MakeFont(14, FW_NORMAL);
        tc->hBold = DarkUI::MakeFont(15, FW_SEMIBOLD);

        std::wstring hdr = L"Clip: " + tc->clipName + L"  (Length: " + CVideoMergerDialog::FormatDuration(tc->durationSec) + L")";
        HWND hLbl = CreateWindowW(L"STATIC", hdr.c_str(), WS_CHILD | WS_VISIBLE | SS_PATHELLIPSIS,
            18, 16, 404, 22, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(hLbl, WM_SETFONT, (WPARAM)tc->hBold, TRUE);

        HWND hNote = CreateWindowW(L"STATIC", L"Leave blank for full clip. Accepts seconds (e.g. 12.5) or MM:SS.cc.",
            WS_CHILD | WS_VISIBLE, 18, 42, 404, 18, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(hNote, WM_SETFONT, (WPARAM)tc->hFont, TRUE);

        HWND hL1 = CreateWindowW(L"STATIC", L"Trim In (Start):", WS_CHILD | WS_VISIBLE,
            18, 76, 115, 22, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(hL1, WM_SETFONT, (WPARAM)tc->hFont, TRUE);

        std::wstring inStr = (tc->inSec > 0.001) ? CVideoMergerDialog::FormatDuration(tc->inSec) : L"";
        tc->hEditIn = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", inStr.c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            138, 72, 284, 26, hwnd, (HMENU)701, nullptr, nullptr);
        SendMessageW(tc->hEditIn, WM_SETFONT, (WPARAM)tc->hFont, TRUE);

        HWND hL2 = CreateWindowW(L"STATIC", L"Trim Out (End):", WS_CHILD | WS_VISIBLE,
            18, 114, 115, 22, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(hL2, WM_SETFONT, (WPARAM)tc->hFont, TRUE);

        std::wstring outStr = (tc->outSec > 0.001) ? CVideoMergerDialog::FormatDuration(tc->outSec) : L"";
        tc->hEditOut = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", outStr.c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            138, 110, 284, 26, hwnd, (HMENU)702, nullptr, nullptr);
        SendMessageW(tc->hEditOut, WM_SETFONT, (WPARAM)tc->hFont, TRUE);

        DarkUI::CreateButton(hwnd, 703, L"Reset Full", 18, 156, 110, 32, DarkUI::ButtonVariant::Subtle, tc->hFont);
        DarkUI::CreateButton(hwnd, IDOK, L"Apply Trim", 214, 156, 108, 32, DarkUI::ButtonVariant::Primary, tc->hBold);
        DarkUI::CreateButton(hwnd, IDCANCEL, L"Cancel", 330, 156, 92, 32, DarkUI::ButtonVariant::Secondary, tc->hFont);
        SetFocus(tc->hEditIn);
        return 0;
    }
    case WM_ERASEBKGND: {
        RECT rc; GetClientRect(hwnd, &rc);
        FillRect((HDC)wParam, &rc, tc->hBg);
        return 1;
    }
    case WM_CTLCOLORSTATIC: {
        HDC hdc = (HDC)wParam;
        SetTextColor(hdc, DarkUI::kTextPrimary);
        SetBkColor(hdc, DarkUI::kBgWindow);
        return (LRESULT)tc->hBg;
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = (HDC)wParam;
        SetTextColor(hdc, DarkUI::kTextPrimary);
        SetBkColor(hdc, DarkUI::kBgInput);
        return (LRESULT)tc->hEditBg;
    }
    case WM_DRAWITEM: {
        if (DarkUI::HandleDrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam))) return TRUE;
        break;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == 703) {
            SetWindowTextW(tc->hEditIn, L"");
            SetWindowTextW(tc->hEditOut, L"");
            return 0;
        }
        if (id == IDOK) {
            wchar_t bIn[64] = {}, bOut[64] = {};
            GetWindowTextW(tc->hEditIn, bIn, 63);
            GetWindowTextW(tc->hEditOut, bOut, 63);
            double vIn = ParseTimestamp(bIn);
            double vOut = ParseTimestamp(bOut);
            if (vIn > 0.0 && tc->durationSec > 0.0 && vIn >= tc->durationSec) vIn = tc->durationSec - 0.1;
            if (vOut > 0.0 && tc->durationSec > 0.0 && vOut > tc->durationSec) vOut = tc->durationSec;
            if (vIn >= 0.0 && vOut > 0.0 && vOut <= vIn) {
                MessageBoxW(hwnd, L"Trim Out must be greater than Trim In.", L"Invalid Trim Range", MB_OK | MB_ICONWARNING);
                return 0;
            }
            tc->inSec = vIn;
            tc->outSec = vOut;
            tc->accepted = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (tc) {
            if (tc->hFont) DeleteObject(tc->hFont);
            if (tc->hBold) DeleteObject(tc->hBold);
            if (tc->hBg) DeleteObject(tc->hBg);
            if (tc->hEditBg) DeleteObject(tc->hEditBg);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static bool ShowClipTrimModal(HWND parent, MergeClipInfo& clip) {
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = ClipTrimWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = SZ_TRIM_CLASS;
    RegisterClassExW(&wc);

    TrimDlgCtx tc;
    tc.clipName = clip.fileName;
    tc.durationSec = clip.durationSec;
    tc.inSec = clip.trimInSec;
    tc.outSec = clip.trimOutSec;

    RECT rcP = {};
    GetWindowRect(parent, &rcP);
    int W = 454, H = 238;
    int x = rcP.left + (rcP.right - rcP.left - W) / 2;
    int y = rcP.top + (rcP.bottom - rcP.top - H) / 2;

    HWND hDlg = CreateWindowExW(WS_EX_DLGMODALFRAME, SZ_TRIM_CLASS,
        L"Per-Clip Lossless Trim Range",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, W, H, parent, nullptr, GetModuleHandleW(nullptr), &tc);
    if (!hDlg) return false;

    EnableWindow(parent, FALSE);
    MSG msg;
    while (IsWindow(hDlg) && GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(hDlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(parent, TRUE);
    SetForegroundWindow(parent);

    if (tc.accepted) {
        clip.trimInSec = tc.inSec;
        clip.trimOutSec = tc.outSec;
    }
    return tc.accepted;
}

struct MergerCtx {
    HWND hwnd = nullptr;
    HWND hList = nullptr;
    HWND hFormat = nullptr;
    HWND hOutPath = nullptr;
    HWND hChkChapters = nullptr;
    HWND hChkAllStreams = nullptr;
    HWND hChkMeta = nullptr;
    HWND hChkOpen = nullptr;
    HWND hBtnSplitExp = nullptr;
    HWND hBtnStart = nullptr;
    HWND hBtnClose = nullptr;

    HFONT hFontTitle = nullptr;
    HFONT hFontSub   = nullptr;
    HFONT hFontBody  = nullptr;
    HFONT hFontBold  = nullptr;
    HFONT hFontSmall = nullptr;
    HBRUSH hBrBg     = nullptr;
    HBRUSH hBrCard   = nullptr;
    HBRUSH hBrInput  = nullptr;

    std::vector<MergeClipInfo> clips;
    std::vector<std::wstring> playlistFiles;
    std::wstring* outMergedToOpen = nullptr;

    bool allCompatible = true;
    std::wstring compatBanner;
    bool userEditedOutPath = false;

    // Interactive timeline segment rectangles
    RECT rcTimelineTrack = {};
    std::vector<RECT> segmentRects;
    int selectedClip = -1;
    int hoveredSeg = -1;

    // Progress bar state (custom-drawn)
    RECT rcProgressArea = {};
    int progressPct = 0;
    std::wstring statusText = L"Ready — Drop video files anywhere in this window or click '+ Add Files...'";

    std::atomic<bool> running{ false };
    std::atomic<bool> cancel{ false };
    std::thread worker;
};

static void UpdateDefaultOutputPath(MergerCtx* ctx, bool force = false) {
    if (!ctx || !ctx->hOutPath) return;
    if (ctx->userEditedOutPath && !force) return;
    if (ctx->clips.empty()) {
        SetWindowTextW(ctx->hOutPath, L"");
        return;
    }
    int fmtIdx = (int)SendMessageW(ctx->hFormat, CB_GETCURSEL, 0, 0);
    if (fmtIdx < 0) fmtIdx = 0;
    std::filesystem::path p0(ctx->clips[0].path);
    std::wstring ext = ExtensionForFormatIndex(fmtIdx, ctx->clips[0].path);
    std::wstring out = (p0.parent_path() / (p0.stem().wstring() + L"_merged" + ext)).wstring();
    SetWindowTextW(ctx->hOutPath, out.c_str());
}

static void RefreshMergerUI(MergerCtx* ctx, bool updateOutPath = true) {
    if (!ctx || !ctx->hList) return;

    ctx->allCompatible = CVideoMergerDialog::AuditCompatibility(ctx->clips, ctx->compatBanner);
    if (ctx->selectedClip >= (int)ctx->clips.size()) {
        ctx->selectedClip = (int)ctx->clips.size() - 1;
    }
    if (ctx->selectedClip < 0 && !ctx->clips.empty()) {
        ctx->selectedClip = 0;
    }

    SendMessageW(ctx->hList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(ctx->hList);

    for (size_t i = 0; i < ctx->clips.size(); ++i) {
        const auto& c = ctx->clips[i];
        std::wstring numStr = std::to_wstring(i + 1);
        LVITEMW item = {};
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = (int)i;
        item.pszText = const_cast<wchar_t*>(numStr.c_str());
        item.lParam = (LPARAM)i;
        ListView_InsertItem(ctx->hList, &item);

        ListView_SetItemText(ctx->hList, (int)i, 1, const_cast<wchar_t*>(c.fileName.c_str()));

        std::wstring durStr = CVideoMergerDialog::FormatDuration(c.EffectiveDurationSec());
        if (c.IsTrimmed()) {
            durStr += L" [Trim]";
        }
        ListView_SetItemText(ctx->hList, (int)i, 2, const_cast<wchar_t*>(durStr.c_str()));

        std::wstring vidStr = L"—";
        if (c.hasVideo) {
            wchar_t vb[96];
            if (c.fps > 0.1) {
                swprintf_s(vb, L"%s  %dx%d  %.2ffps", c.videoCodecName.c_str(), c.width, c.height, c.fps);
            } else {
                swprintf_s(vb, L"%s  %dx%d", c.videoCodecName.c_str(), c.width, c.height);
            }
            vidStr = vb;
        }
        ListView_SetItemText(ctx->hList, (int)i, 3, const_cast<wchar_t*>(vidStr.c_str()));

        std::wstring audStr = L"—";
        if (c.hasAudio) {
            wchar_t ab[96];
            if (c.sampleRate > 0) {
                swprintf_s(ab, L"%s  %.1fkHz  %dch", c.audioCodecName.c_str(), c.sampleRate / 1000.0, c.channels);
            } else {
                swprintf_s(ab, L"%s  %dch", c.audioCodecName.c_str(), c.channels);
            }
            audStr = ab;
        }
        ListView_SetItemText(ctx->hList, (int)i, 4, const_cast<wchar_t*>(audStr.c_str()));

        std::wstring szStr = FormatBytes(c.fileSizeBytes);
        ListView_SetItemText(ctx->hList, (int)i, 5, const_cast<wchar_t*>(szStr.c_str()));

        std::wstring stStr = c.valid ? c.compatNote : (L"Error: " + c.probeError);
        ListView_SetItemText(ctx->hList, (int)i, 6, const_cast<wchar_t*>(stStr.c_str()));
    }

    if (ctx->selectedClip >= 0 && ctx->selectedClip < (int)ctx->clips.size()) {
        ListView_SetItemState(ctx->hList, ctx->selectedClip, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }

    SendMessageW(ctx->hList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(ctx->hList, nullptr, TRUE);

    if (updateOutPath) {
        UpdateDefaultOutputPath(ctx, false);
    }

    // Repaint timeline, compatibility banner, and status area
    InvalidateRect(ctx->hwnd, nullptr, FALSE);
}

static void AddFilesToMerger(MergerCtx* ctx, const std::vector<std::wstring>& paths) {
    if (!ctx || paths.empty()) return;
    for (const auto& p : paths) {
        if (p.empty()) continue;
        if (!std::filesystem::exists(p) || std::filesystem::is_directory(p)) continue;
        ctx->clips.push_back(CVideoMergerDialog::ProbeClip(p));
    }
    if (ctx->clips.size() >= 2) {
        ctx->statusText = L"Ready to merge " + std::to_wstring(ctx->clips.size()) +
                          L" clips losslessly (zero re-encode).";
    }
    RefreshMergerUI(ctx, true);
}

static void PaintMergerCanvas(MergerCtx* ctx, HDC hdc, int W, int H) {
    // Double-buffer background + custom cards/timeline/banner/progress
    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, W, H);
    HGDIOBJ oldBmp = SelectObject(memDC, bmp);

    RECT rcAll = { 0, 0, W, H };
    FillRect(memDC, &rcAll, ctx->hBrBg);

    // 1. Gradient Header Banner
    DarkUI::DrawDialogHeader(
        memDC, W, 58,
        L"Lossless Video Merger & Concatenator",
        L"LosslessCut-style instant stream-copy join  •  Compatibility audit  •  Per-clip trim  •  Auto-chapters",
        L"Zero Re-Encode",
        ctx->hFontTitle, ctx->hFontSmall);

    // 2. Proportional Segment Timeline Card (y = 68..146)
    RECT rcTlCard = { 16, 68, W - 16, 146 };
    DarkUI::DrawCard(memDC, rcTlCard, DarkUI::kBgCard, DarkUI::kBorderSubtle, 10);

    SetBkMode(memDC, TRANSPARENT);
    HGDIOBJ oldF = SelectObject(memDC, ctx->hFontSmall);
    SetTextColor(memDC, DarkUI::kTextAccent);
    RECT rcTlHdrL = { 28, 74, 340, 94 };
    DrawTextW(memDC, L"MERGED TIMELINE PREVIEW", -1, &rcTlHdrL, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    double totalDur = 0.0;
    uint64_t totalBytes = 0;
    for (const auto& c : ctx->clips) {
        totalDur += (std::max)(0.0, c.EffectiveDurationSec());
        totalBytes += c.fileSizeBytes;
    }

    std::wstring tlSummary;
    if (ctx->clips.empty()) {
        tlSummary = L"No clips queued";
    } else {
        tlSummary = std::to_wstring(ctx->clips.size()) + (ctx->clips.size() == 1 ? L" clip" : L" clips") +
                    L"   •   Total: " + CVideoMergerDialog::FormatDuration(totalDur) +
                    L"   •   Est. Size: " + FormatBytes(totalBytes);
    }
    SetTextColor(memDC, DarkUI::kTextSecondary);
    RECT rcTlHdrR = { 340, 74, W - 28, 94 };
    DrawTextW(memDC, tlSummary.c_str(), -1, &rcTlHdrR, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    // Timeline bar track
    RECT rcTrack = { 28, 98, W - 28, 134 };
    ctx->rcTimelineTrack = rcTrack;
    ctx->segmentRects.clear();
    DarkUI::DrawCard(memDC, rcTrack, DarkUI::kBgInput, RGB(38, 48, 66), 8);

    int trackW = (rcTrack.right - rcTrack.left) - 4;
    if (ctx->clips.empty() || trackW <= 0) {
        SetTextColor(memDC, DarkUI::kTextMuted);
        DrawTextW(memDC, L"Drag & drop 2+ video files here — each segment displays proportionally like LosslessCut",
                  -1, &rcTrack, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        double denom = (totalDur > 0.001) ? totalDur : (double)ctx->clips.size();
        int curX = rcTrack.left + 2;
        int endX = rcTrack.right - 2;
        int n = (int)ctx->clips.size();
        for (int i = 0; i < n; ++i) {
            double frac = (totalDur > 0.001)
                ? ((std::max)(0.01, ctx->clips[i].EffectiveDurationSec()) / denom)
                : (1.0 / n);
            int segW = (i == n - 1) ? (endX - curX) : (std::max)(18, (int)std::round(trackW * frac));
            if (curX + segW > endX) segW = endX - curX;
            if (segW < 4) segW = 4;

            RECT rSeg = { curX + 1, rcTrack.top + 3, curX + segW - 1, rcTrack.bottom - 3 };
            ctx->segmentRects.push_back(rSeg);

            COLORREF baseClr = kSegmentPalette[i % _countof(kSegmentPalette)];
            if (!ctx->clips[i].valid) baseClr = DarkUI::kAccentDanger;
            else if (!ctx->clips[i].compatible) baseClr = DarkUI::kAccentAmber;

            bool isSel = (i == ctx->selectedClip);
            bool isHov = (i == ctx->hoveredSeg);
            COLORREF borderClr = isSel ? RGB(255, 255, 255) : (isHov ? RGB(200, 235, 255) : RGB(15, 20, 30));

            HBRUSH hSegB = CreateSolidBrush(baseClr);
            HPEN hSegP = CreatePen(PS_SOLID, isSel ? 2 : 1, borderClr);
            HGDIOBJ oB = SelectObject(memDC, hSegB);
            HGDIOBJ oP = SelectObject(memDC, hSegP);
            RoundRect(memDC, rSeg.left, rSeg.top, rSeg.right, rSeg.bottom, 6, 6);
            SelectObject(memDC, oB);
            SelectObject(memDC, oP);
            DeleteObject(hSegB);
            DeleteObject(hSegP);

            if (rSeg.right - rSeg.left >= 28) {
                std::wstring segLbl = L"#" + std::to_wstring(i + 1);
                if (rSeg.right - rSeg.left >= 88) {
                    segLbl += L" " + ctx->clips[i].stem;
                }
                RECT rTxt = { rSeg.left + 5, rSeg.top, rSeg.right - 5, rSeg.bottom };
                SelectObject(memDC, ctx->hFontBold);
                SetTextColor(memDC, RGB(8, 12, 20));
                DrawTextW(memDC, segLbl.c_str(), -1, &rTxt, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
            curX += segW;
        }
    }

    // 3. Compatibility Audit Banner (y = 154..192)
    RECT rcCompat = { 16, 154, W - 16, 192 };
    COLORREF cFill = DarkUI::kBgCard;
    COLORREF cBord = DarkUI::kBorderSubtle;
    COLORREF cText = DarkUI::kTextSecondary;
    if (ctx->clips.size() >= 2) {
        if (ctx->allCompatible) {
            cFill = RGB(14, 38, 28);
            cBord = RGB(34, 197, 94);
            cText = RGB(167, 243, 208);
        } else {
            cFill = RGB(45, 32, 14);
            cBord = RGB(245, 158, 11);
            cText = RGB(253, 230, 138);
        }
    }
    DarkUI::DrawCard(memDC, rcCompat, cFill, cBord, 8);
    SelectObject(memDC, ctx->hFontBody);
    SetTextColor(memDC, cText);
    RECT rcCompatTxt = { rcCompat.left + 14, rcCompat.top, rcCompat.right - 14, rcCompat.bottom };
    std::wstring bannerTxt = ctx->compatBanner.empty()
        ? L"Add 2 or more video or audio clips (or drag & drop files here) to inspect streams and merge losslessly."
        : ctx->compatBanner;
    DrawTextW(memDC, bannerTxt.c_str(), -1, &rcCompatTxt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    // 4. Options & Output Card background (y = 456..576)
    RECT rcOptCard = { 16, 456, W - 16, 576 };
    DarkUI::DrawCard(memDC, rcOptCard, DarkUI::kBgCard, DarkUI::kBorderSubtle, 10);

    // Subtle vertical divider inside options card
    HPEN hDiv = CreatePen(PS_SOLID, 1, DarkUI::kBorderSubtle);
    HGDIOBJ oDiv = SelectObject(memDC, hDiv);
    MoveToEx(memDC, 540, 470, nullptr);
    LineTo(memDC, 540, 562);
    SelectObject(memDC, oDiv);
    DeleteObject(hDiv);

    SelectObject(memDC, ctx->hFontSmall);
    SetTextColor(memDC, DarkUI::kTextAccent);
    RECT rcOutHdr = { 28, 464, 520, 482 };
    DrawTextW(memDC, L"OUTPUT CONTAINER & FILE", -1, &rcOutHdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    RECT rcOptHdr = { 556, 464, W - 28, 482 };
    DrawTextW(memDC, L"LOSSLESS MERGE OPTIONS", -1, &rcOptHdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // 5. Custom Modern Progress Bar & Status Line (y = 586..636)
    RECT rcProgTrack = { 16, 588, W - 458, 608 };
    ctx->rcProgressArea = rcProgTrack;
    DarkUI::DrawCard(memDC, rcProgTrack, DarkUI::kBgInput, DarkUI::kBorderSubtle, 8);

    int pct = (std::max)(0, (std::min)(100, ctx->progressPct));
    if (pct > 0) {
        int pw = (int)(((rcProgTrack.right - rcProgTrack.left - 4) * pct) / 100);
        if (pw > 2) {
            RECT rcFill = { rcProgTrack.left + 2, rcProgTrack.top + 2,
                            rcProgTrack.left + 2 + pw, rcProgTrack.bottom - 2 };
            COLORREF fillClr = (pct == 100 && !ctx->running.load()) ? DarkUI::kAccentGreen : DarkUI::kAccentCyan;
            HBRUSH hPF = CreateSolidBrush(fillClr);
            HPEN hNull = (HPEN)GetStockObject(NULL_PEN);
            HGDIOBJ oB = SelectObject(memDC, hPF);
            HGDIOBJ oP = SelectObject(memDC, hNull);
            RoundRect(memDC, rcFill.left, rcFill.top, rcFill.right, rcFill.bottom, 6, 6);
            SelectObject(memDC, oB);
            SelectObject(memDC, oP);
            DeleteObject(hPF);
        }
    }
    if (pct > 0) {
        wchar_t pBuf[16];
        swprintf_s(pBuf, L"%d%%", pct);
        SelectObject(memDC, ctx->hFontSmall);
        SetTextColor(memDC, pct > 52 ? RGB(8, 12, 20) : DarkUI::kTextPrimary);
        DrawTextW(memDC, pBuf, -1, &rcProgTrack, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    SelectObject(memDC, ctx->hFontSmall);
    SetTextColor(memDC, DarkUI::kTextSecondary);
    RECT rcStatus = { 16, 612, W - 458, 634 };
    DrawTextW(memDC, ctx->statusText.c_str(), -1, &rcStatus, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    SelectObject(memDC, oldF);

    BitBlt(hdc, 0, 0, W, H, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDC);
}

static LRESULT CALLBACK MergerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    MergerCtx* ctx = reinterpret_cast<MergerCtx*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        ctx = reinterpret_cast<MergerCtx*>(cs->lpCreateParams);
        ctx->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ctx));

        DarkUI::ApplyDarkTitleBar(hwnd);
        DragAcceptFiles(hwnd, TRUE);

        ctx->hBrBg    = CreateSolidBrush(DarkUI::kBgWindow);
        ctx->hBrCard  = CreateSolidBrush(DarkUI::kBgCard);
        ctx->hBrInput = CreateSolidBrush(DarkUI::kBgInput);

        ctx->hFontTitle = DarkUI::MakeDisplayFont(19, FW_SEMIBOLD);
        ctx->hFontSub   = DarkUI::MakeFont(13, FW_NORMAL);
        ctx->hFontBody  = DarkUI::MakeFont(14, FW_NORMAL);
        ctx->hFontBold  = DarkUI::MakeFont(14, FW_SEMIBOLD);
        ctx->hFontSmall = DarkUI::MakeFont(12, FW_MEDIUM);

        RECT rcC; GetClientRect(hwnd, &rcC);
        int W = rcC.right - rcC.left;

        // Toolbar row (y = 202..234)
        int tx = 16;
        auto addBtn = [&](int id, const wchar_t* label, int w, DarkUI::ButtonVariant v = DarkUI::ButtonVariant::Secondary) {
            HWND h = DarkUI::CreateButton(hwnd, id, label, tx, 202, w, 30, v,
                v == DarkUI::ButtonVariant::Primary ? ctx->hFontBold : ctx->hFontSmall);
            tx += w + 8;
            return h;
        };
        addBtn(IDC_VM_ADD,      L"+ Add Files...", 110, DarkUI::ButtonVariant::Primary);
        addBtn(IDC_VM_PLAYLIST, L"From Playlist",   98, DarkUI::ButtonVariant::Secondary);
        addBtn(IDC_VM_UP,       L"Move Up",         70, DarkUI::ButtonVariant::Secondary);
        addBtn(IDC_VM_DOWN,     L"Move Down",       80, DarkUI::ButtonVariant::Secondary);
        addBtn(IDC_VM_SORT,     L"Sort A-Z",        68, DarkUI::ButtonVariant::Secondary);
        addBtn(IDC_VM_REVERSE,  L"Reverse",         66, DarkUI::ButtonVariant::Secondary);
        addBtn(IDC_VM_TRIM,     L"Trim Clip...",    84, DarkUI::ButtonVariant::Secondary);
        addBtn(IDC_VM_DUP,      L"Split / Dup",     84, DarkUI::ButtonVariant::Secondary);
        addBtn(IDC_VM_REMOVE,   L"Remove",          70, DarkUI::ButtonVariant::Danger);
        addBtn(IDC_VM_CLEAR,    L"Clear",           58, DarkUI::ButtonVariant::Subtle);

        // Clip ListView (y = 242..446)
        ctx->hList = CreateWindowExW(
            WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
            16, 242, W - 32, 204, hwnd, (HMENU)IDC_VM_LIST, GetModuleHandleW(nullptr), nullptr);
        ListView_SetExtendedListViewStyle(ctx->hList,
            LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        SendMessageW(ctx->hList, WM_SETFONT, (WPARAM)ctx->hFontBody, TRUE);
        ListView_SetBkColor(ctx->hList, DarkUI::kBgInput);
        ListView_SetTextBkColor(ctx->hList, DarkUI::kBgInput);
        ListView_SetTextColor(ctx->hList, DarkUI::kTextPrimary);

        struct ColDef { const wchar_t* title; int width; };
        const ColDef cols[] = {
            { L"#",             34 },
            { L"File Name",    218 },
            { L"Duration",     110 },
            { L"Video Stream", 190 },
            { L"Audio Stream", 142 },
            { L"Size",          72 },
            { L"Compatibility",156 }
        };
        for (int i = 0; i < (int)_countof(cols); ++i) {
            LVCOLUMNW col = {};
            col.mask = LVCF_TEXT | LVCF_WIDTH;
            col.pszText = const_cast<wchar_t*>(cols[i].title);
            col.cx = cols[i].width;
            ListView_InsertColumn(ctx->hList, i, &col);
        }

        // Options & Output Card controls (inside card y = 456..576)
        HWND hLblFmt = CreateWindowW(L"STATIC", L"Format:", WS_CHILD | WS_VISIBLE,
            28, 492, 58, 22, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(hLblFmt, WM_SETFONT, (WPARAM)ctx->hFontBody, TRUE);

        ctx->hFormat = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
            90, 488, 434, 220, hwnd, (HMENU)IDC_VM_FORMAT, nullptr, nullptr);
        SendMessageW(ctx->hFormat, WM_SETFONT, (WPARAM)ctx->hFontBody, TRUE);
        SendMessageW(ctx->hFormat, CB_ADDSTRING, 0, (LPARAM)L"Auto (Match First File Container)");
        SendMessageW(ctx->hFormat, CB_ADDSTRING, 0, (LPARAM)L"MP4 (.mp4 — Faststart Web/Universal)");
        SendMessageW(ctx->hFormat, CB_ADDSTRING, 0, (LPARAM)L"MKV (.mkv — Matroska, Most Forgiving)");
        SendMessageW(ctx->hFormat, CB_ADDSTRING, 0, (LPARAM)L"MOV (.mov — QuickTime / ProRes)");
        SendMessageW(ctx->hFormat, CB_ADDSTRING, 0, (LPARAM)L"MPEG-TS (.ts — Transport Stream)");
        SendMessageW(ctx->hFormat, CB_ADDSTRING, 0, (LPARAM)L"WebM (.webm — VP8/VP9/AV1 + Opus)");
        SendMessageW(ctx->hFormat, CB_SETCURSEL, 0, 0);

        HWND hLblOut = CreateWindowW(L"STATIC", L"Output:", WS_CHILD | WS_VISIBLE,
            28, 532, 58, 22, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(hLblOut, WM_SETFONT, (WPARAM)ctx->hFontBody, TRUE);

        ctx->hOutPath = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            90, 528, 344, 26, hwnd, (HMENU)IDC_VM_OUTPATH, nullptr, nullptr);
        SendMessageW(ctx->hOutPath, WM_SETFONT, (WPARAM)ctx->hFontBody, TRUE);

        DarkUI::CreateButton(hwnd, IDC_VM_BROWSE, L"Browse...", 442, 527, 82, 28,
                             DarkUI::ButtonVariant::Secondary, ctx->hFontSmall);

        // Right column checkboxes inside card
        auto mkChk = [&](int id, const wchar_t* text, int y, bool checked) {
            HWND h = CreateWindowW(L"BUTTON", text,
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                556, y, W - 584, 20, hwnd, (HMENU)(INT_PTR)id, nullptr, nullptr);
            SendMessageW(h, WM_SETFONT, (WPARAM)ctx->hFontBody, TRUE);
            SendMessageW(h, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
            return h;
        };
        ctx->hChkChapters   = mkChk(IDC_VM_CHK_CHAPTERS, L"Create chapter markers from each merged file", 488, true);
        ctx->hChkAllStreams = mkChk(IDC_VM_CHK_ALLSTR,   L"Include all streams (video, audio && subtitles)", 510, true);
        ctx->hChkMeta       = mkChk(IDC_VM_CHK_META,     L"Preserve metadata && enable MP4 +faststart", 532, true);
        ctx->hChkOpen       = mkChk(IDC_VM_CHK_OPEN,     L"Open merged video in StarPlayer when done", 554, true);

        // Bottom-right CTA buttons (y = 590..626)
        ctx->hBtnSplitExp = DarkUI::CreateButton(hwnd, IDC_VM_SPLIT_EXP, L"Export Separate",
            W - 444, 590, 132, 36, DarkUI::ButtonVariant::Secondary, ctx->hFontBody);
        ctx->hBtnStart = DarkUI::CreateButton(hwnd, IDC_VM_START, L"Merge Videos Losslessly",
            W - 304, 590, 196, 36, DarkUI::ButtonVariant::Primary, ctx->hFontBold);
        ctx->hBtnClose = DarkUI::CreateButton(hwnd, IDC_VM_CLOSE, L"Close",
            W - 100, 590, 84, 36, DarkUI::ButtonVariant::Secondary, ctx->hFontBody);

        RefreshMergerUI(ctx, true);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1; // Handled in WM_PAINT double buffer

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        PaintMergerCanvas(ctx, hdc, rc.right - rc.left, rc.bottom - rc.top);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdc = (HDC)wParam;
        HWND hCtl = (HWND)lParam;
        RECT rcCtl = {};
        GetWindowRect(hCtl, &rcCtl);
        MapWindowPoints(HWND_DESKTOP, hwnd, reinterpret_cast<POINT*>(&rcCtl), 2);
        bool inCard = (rcCtl.top >= 456 && rcCtl.bottom <= 580);
        SetTextColor(hdc, DarkUI::kTextPrimary);
        SetBkColor(hdc, inCard ? DarkUI::kBgCard : DarkUI::kBgWindow);
        return (LRESULT)(inCard ? ctx->hBrCard : ctx->hBrBg);
    }

    case WM_CTLCOLOREDIT: {
        HDC hdc = (HDC)wParam;
        SetTextColor(hdc, DarkUI::kTextPrimary);
        SetBkColor(hdc, DarkUI::kBgInput);
        return (LRESULT)ctx->hBrInput;
    }

    case WM_DRAWITEM: {
        if (DarkUI::HandleDrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam))) {
            return TRUE;
        }
        break;
    }

    case WM_NOTIFY: {
        auto* hdr = reinterpret_cast<NMHDR*>(lParam);
        if (ctx && hdr->idFrom == IDC_VM_LIST) {
            if (hdr->code == NM_CUSTOMDRAW) {
                auto* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(lParam);
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                    int row = (int)cd->nmcd.dwItemSpec;
                    bool sel = (row == ctx->selectedClip);
                    cd->nmcd.uItemState &= ~(CDIS_SELECTED | CDIS_FOCUS);
                    cd->clrTextBk = sel ? RGB(22, 54, 77) : ((row % 2 == 0) ? DarkUI::kBgInput : RGB(18, 23, 33));
                    cd->clrText = DarkUI::kTextPrimary;
                    return CDRF_NOTIFYSUBITEMDRAW | CDRF_NEWFONT;
                }
                if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                    int row = (int)cd->nmcd.dwItemSpec;
                    bool sel = (row == ctx->selectedClip);
                    cd->nmcd.uItemState &= ~(CDIS_SELECTED | CDIS_FOCUS);
                    cd->clrTextBk = sel ? RGB(22, 54, 77) : ((row % 2 == 0) ? DarkUI::kBgInput : RGB(18, 23, 33));
                    cd->clrText = DarkUI::kTextPrimary;
                    if (row >= 0 && row < (int)ctx->clips.size()) {
                        if (cd->iSubItem == 0) {
                            cd->clrText = DarkUI::kTextAccent;
                        } else if (cd->iSubItem == 6) {
                            if (!ctx->clips[row].valid) cd->clrText = DarkUI::kAccentDangerHv;
                            else if (!ctx->clips[row].compatible) cd->clrText = DarkUI::kAccentAmber;
                            else cd->clrText = DarkUI::kAccentGreen;
                        } else if (cd->iSubItem == 2 && ctx->clips[row].IsTrimmed()) {
                            cd->clrText = DarkUI::kAccentAmber;
                        } else if (cd->iSubItem == 5) {
                            cd->clrText = DarkUI::kTextSecondary;
                        }
                    }
                    return CDRF_NEWFONT;
                }
            } else if (hdr->code == LVN_ITEMCHANGED) {
                auto* lv = reinterpret_cast<NMLISTVIEW*>(lParam);
                if ((lv->uChanged & LVIF_STATE) && (lv->uNewState & LVIS_SELECTED)) {
                    ctx->selectedClip = lv->iItem;
                    InvalidateRect(hwnd, &ctx->rcTimelineTrack, FALSE);
                }
            } else if (hdr->code == NM_DBLCLK && !ctx->running) {
                int sel = ListView_GetNextItem(ctx->hList, -1, LVNI_SELECTED);
                if (sel >= 0 && sel < (int)ctx->clips.size()) {
                    if (ShowClipTrimModal(hwnd, ctx->clips[sel])) {
                        RefreshMergerUI(ctx, false);
                    }
                }
            }
        }
        return 0;
    }

    case WM_MOUSEMOVE: {
        POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
        int newHov = -1;
        for (int i = 0; i < (int)ctx->segmentRects.size(); ++i) {
            if (PtInRect(&ctx->segmentRects[i], pt)) { newHov = i; break; }
        }
        if (newHov != ctx->hoveredSeg) {
            ctx->hoveredSeg = newHov;
            InvalidateRect(hwnd, &ctx->rcTimelineTrack, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONDOWN: {
        POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
        for (int i = 0; i < (int)ctx->segmentRects.size(); ++i) {
            if (PtInRect(&ctx->segmentRects[i], pt)) {
                ctx->selectedClip = i;
                ListView_SetItemState(ctx->hList, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                ListView_EnsureVisible(ctx->hList, i, FALSE);
                InvalidateRect(hwnd, &ctx->rcTimelineTrack, FALSE);
                return 0;
            }
        }
        break;
    }

    case WM_DROPFILES: {
        if (!ctx->running) {
            HDROP hDrop = (HDROP)wParam;
            UINT cnt = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
            std::vector<std::wstring> dropped;
            dropped.reserve(cnt);
            for (UINT i = 0; i < cnt; ++i) {
                wchar_t path[MAX_PATH] = {};
                if (DragQueryFileW(hDrop, i, path, MAX_PATH)) {
                    dropped.push_back(path);
                }
            }
            DragFinish(hDrop);
            // Natural-sort newly dropped multi-file batches so clip1..clip10 land in order
            if (dropped.size() > 1) {
                std::sort(dropped.begin(), dropped.end(), NaturalLess);
            }
            AddFilesToMerger(ctx, dropped);
        } else {
            DragFinish((HDROP)wParam);
        }
        return 0;
    }

    case WM_MERGER_PROGRESS: {
        ctx->progressPct = (int)wParam;
        if (lParam) {
            auto* s = reinterpret_cast<std::wstring*>(lParam);
            ctx->statusText = *s;
            delete s;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_MERGER_DONE: {
        ctx->running = false;
        EnableWindow(ctx->hBtnStart, TRUE);
        if (ctx->hBtnSplitExp) EnableWindow(ctx->hBtnSplitExp, TRUE);
        SetWindowTextW(ctx->hBtnClose, L"Close");
        auto* res = reinterpret_cast<MergeResult*>(lParam);
        if (res) {
            if (res->success) {
                ctx->progressPct = 100;
                ctx->statusText = L"Merged " + std::to_wstring(res->clipsMerged) + L" clips (" +
                    CVideoMergerDialog::FormatDuration(res->totalDurationSec) + L", " +
                    FormatBytes(res->outputBytes) + L", " + std::to_wstring(res->chaptersWritten) +
                    L" chapters) -> " + std::filesystem::path(res->outputPath).filename().wstring();
                InvalidateRect(hwnd, nullptr, FALSE);

                bool openNow = (SendMessageW(ctx->hChkOpen, BM_GETCHECK, 0, 0) == BST_CHECKED);
                if (openNow && ctx->outMergedToOpen) {
                    *ctx->outMergedToOpen = res->outputPath;
                    delete res;
                    DestroyWindow(hwnd);
                    return 0;
                }
                std::wstring msgTxt = L"Lossless merge complete!\n\nOutput: " + res->outputPath +
                    L"\nClips merged: " + std::to_wstring(res->clipsMerged) +
                    L"\nDuration: " + CVideoMergerDialog::FormatDuration(res->totalDurationSec) +
                    L"\nSize: " + FormatBytes(res->outputBytes) +
                    L"\nChapters created: " + std::to_wstring(res->chaptersWritten);
                MessageBoxW(hwnd, msgTxt.c_str(), L"StarPlayer Video Merger", MB_OK | MB_ICONINFORMATION);
            } else {
                ctx->progressPct = 0;
                ctx->statusText = L"Merge failed: " + res->error;
                InvalidateRect(hwnd, nullptr, FALSE);
                MessageBoxW(hwnd, (L"Lossless merge failed:\n\n" + res->error).c_str(),
                            L"StarPlayer Video Merger", MB_OK | MB_ICONWARNING);
            }
            delete res;
        }
        return 0;
    }

    case WM_SPLIT_DONE: {
        ctx->running = false;
        EnableWindow(ctx->hBtnStart, TRUE);
        if (ctx->hBtnSplitExp) EnableWindow(ctx->hBtnSplitExp, TRUE);
        SetWindowTextW(ctx->hBtnClose, L"Close");
        auto* res = reinterpret_cast<SplitResult*>(lParam);
        if (res) {
            if (res->success) {
                ctx->progressPct = 100;
                ctx->statusText = L"Exported " + std::to_wstring(res->segmentsExported) + L" separate lossless segments (" +
                    CVideoMergerDialog::FormatDuration(res->totalDurationSec) + L", " +
                    FormatBytes(res->totalBytes) + L")";
                InvalidateRect(hwnd, nullptr, FALSE);

                std::wstring msgTxt = L"Lossless separate segment export complete!\n\nSegments exported: " +
                    std::to_wstring(res->segmentsExported) +
                    L"\nTotal duration: " + CVideoMergerDialog::FormatDuration(res->totalDurationSec) +
                    L"\nTotal size: " + FormatBytes(res->totalBytes);
                if (!res->outputPaths.empty()) {
                    msgTxt += L"\nFolder: " + std::filesystem::path(res->outputPaths[0]).parent_path().wstring();
                }
                MessageBoxW(hwnd, msgTxt.c_str(), L"StarPlayer Video Merger & Splitter", MB_OK | MB_ICONINFORMATION);
            } else {
                ctx->progressPct = 0;
                ctx->statusText = L"Split export failed: " + res->error;
                InvalidateRect(hwnd, nullptr, FALSE);
                MessageBoxW(hwnd, (L"Lossless split export failed:\n\n" + res->error).c_str(),
                            L"StarPlayer Video Merger & Splitter", MB_OK | MB_ICONWARNING);
            }
            delete res;
        }
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int code = HIWORD(wParam);
        if (id == IDC_VM_OUTPATH && code == EN_CHANGE && GetFocus() == ctx->hOutPath) {
            ctx->userEditedOutPath = true;
            return 0;
        }
        if (id == IDC_VM_FORMAT && code == CBN_SELCHANGE) {
            // Update extension even if user picked a custom path
            wchar_t curBuf[MAX_PATH * 2] = {};
            GetWindowTextW(ctx->hOutPath, curBuf, MAX_PATH * 2 - 1);
            int fmtIdx = (int)SendMessageW(ctx->hFormat, CB_GETCURSEL, 0, 0);
            if (curBuf[0]) {
                std::filesystem::path cp(curBuf);
                std::wstring newExt = ExtensionForFormatIndex(fmtIdx, ctx->clips.empty() ? L"" : ctx->clips[0].path);
                cp.replace_extension(newExt);
                SetWindowTextW(ctx->hOutPath, cp.wstring().c_str());
            } else {
                UpdateDefaultOutputPath(ctx, true);
            }
            return 0;
        }

        if (id == IDC_VM_ADD && !ctx->running) {
            std::vector<wchar_t> buf(65536, 0);
            OPENFILENAMEW ofn = { sizeof(ofn) };
            ofn.hwndOwner = hwnd;
            ofn.lpstrFile = buf.data();
            ofn.nMaxFile = (DWORD)buf.size();
            ofn.lpstrTitle = L"Select Video / Audio Files to Merge";
            ofn.lpstrFilter =
                L"Video & Audio Files\0*.mp4;*.mkv;*.mov;*.ts;*.m2ts;*.mts;*.webm;*.avi;*.flv;*.m4v;*.mpg;*.mpeg;*.mp3;*.m4a;*.aac;*.flac;*.ogg;*.opus;*.wav\0"
                L"All Files (*.*)\0*.*\0";
            ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST;
            if (GetOpenFileNameW(&ofn)) {
                std::vector<std::wstring> picked;
                const wchar_t* p = buf.data();
                std::wstring dir = p;
                p += dir.size() + 1;
                if (*p == L'\0') {
                    picked.push_back(dir);
                } else {
                    while (*p) {
                        std::wstring name = p;
                        picked.push_back(dir + L"\\" + name);
                        p += name.size() + 1;
                    }
                    std::sort(picked.begin(), picked.end(), NaturalLess);
                }
                AddFilesToMerger(ctx, picked);
            }
            return 0;
        }

        if (id == IDC_VM_PLAYLIST && !ctx->running) {
            if (ctx->playlistFiles.empty()) {
                ctx->statusText = L"No files currently in StarPlayer's playlist.";
                InvalidateRect(hwnd, nullptr, FALSE);
            } else {
                AddFilesToMerger(ctx, ctx->playlistFiles);
            }
            return 0;
        }

        if (id == IDC_VM_UP && !ctx->running) {
            int sel = ListView_GetNextItem(ctx->hList, -1, LVNI_SELECTED);
            if (sel > 0 && sel < (int)ctx->clips.size()) {
                std::swap(ctx->clips[sel], ctx->clips[sel - 1]);
                ctx->selectedClip = sel - 1;
                RefreshMergerUI(ctx, false);
            }
            return 0;
        }

        if (id == IDC_VM_DOWN && !ctx->running) {
            int sel = ListView_GetNextItem(ctx->hList, -1, LVNI_SELECTED);
            if (sel >= 0 && sel + 1 < (int)ctx->clips.size()) {
                std::swap(ctx->clips[sel], ctx->clips[sel + 1]);
                ctx->selectedClip = sel + 1;
                RefreshMergerUI(ctx, false);
            }
            return 0;
        }

        if (id == IDC_VM_SORT && !ctx->running) {
            CVideoMergerDialog::SortClipsNaturally(ctx->clips);
            RefreshMergerUI(ctx, false);
            return 0;
        }

        if (id == IDC_VM_REVERSE && !ctx->running) {
            std::reverse(ctx->clips.begin(), ctx->clips.end());
            RefreshMergerUI(ctx, false);
            return 0;
        }

        if (id == IDC_VM_TRIM && !ctx->running) {
            int sel = ListView_GetNextItem(ctx->hList, -1, LVNI_SELECTED);
            if (sel >= 0 && sel < (int)ctx->clips.size()) {
                if (ShowClipTrimModal(hwnd, ctx->clips[sel])) {
                    RefreshMergerUI(ctx, false);
                }
            }
            return 0;
        }

        if (id == IDC_VM_DUP && !ctx->running) {
            int sel = ListView_GetNextItem(ctx->hList, -1, LVNI_SELECTED);
            if (sel < 0 && !ctx->clips.empty()) sel = (int)ctx->clips.size() - 1;
            if (sel >= 0 && sel < (int)ctx->clips.size()) {
                MergeClipInfo copy = ctx->clips[sel];
                // Split nicely: if source had a trimOut, start the new segment right after it
                if (copy.trimOutSec > 0.0 && copy.trimOutSec < copy.durationSec - 0.2) {
                    copy.trimInSec = copy.trimOutSec;
                    copy.trimOutSec = -1.0;
                } else if (!copy.IsTrimmed() && copy.durationSec > 2.0) {
                    double mid = copy.durationSec * 0.5;
                    ctx->clips[sel].trimInSec = 0.0;
                    ctx->clips[sel].trimOutSec = mid;
                    copy.trimInSec = mid;
                    copy.trimOutSec = copy.durationSec;
                }
                ctx->clips.insert(ctx->clips.begin() + sel + 1, copy);
                ctx->selectedClip = sel + 1;
                RefreshMergerUI(ctx, false);
                if (ShowClipTrimModal(hwnd, ctx->clips[sel + 1])) {
                    RefreshMergerUI(ctx, false);
                }
            }
            return 0;
        }

        if (id == IDC_VM_REMOVE && !ctx->running) {
            int sel = ListView_GetNextItem(ctx->hList, -1, LVNI_SELECTED);
            if (sel >= 0 && sel < (int)ctx->clips.size()) {
                ctx->clips.erase(ctx->clips.begin() + sel);
                if (ctx->selectedClip >= (int)ctx->clips.size()) ctx->selectedClip = (int)ctx->clips.size() - 1;
                RefreshMergerUI(ctx, true);
            }
            return 0;
        }

        if (id == IDC_VM_CLEAR && !ctx->running) {
            ctx->clips.clear();
            ctx->selectedClip = -1;
            ctx->userEditedOutPath = false;
            ctx->progressPct = 0;
            ctx->statusText = L"Queue cleared. Add or drop files to begin.";
            RefreshMergerUI(ctx, true);
            return 0;
        }

        if (id == IDC_VM_BROWSE && !ctx->running) {
            wchar_t outBuf[MAX_PATH * 2] = {};
            GetWindowTextW(ctx->hOutPath, outBuf, MAX_PATH * 2 - 1);
            OPENFILENAMEW ofn = { sizeof(ofn) };
            ofn.hwndOwner = hwnd;
            ofn.lpstrFile = outBuf;
            ofn.nMaxFile = MAX_PATH * 2;
            ofn.lpstrTitle = L"Save Merged Video As";
            ofn.lpstrFilter = L"MP4 Video (*.mp4)\0*.mp4\0Matroska Video (*.mkv)\0*.mkv\0QuickTime (*.mov)\0*.mov\0MPEG-TS (*.ts)\0*.ts\0WebM (*.webm)\0*.webm\0All Files\0*.*\0";
            ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
            if (GetSaveFileNameW(&ofn)) {
                ctx->userEditedOutPath = true;
                SetWindowTextW(ctx->hOutPath, outBuf);
            }
            return 0;
        }

        if (id == IDC_VM_SPLIT_EXP && !ctx->running) {
            if (ctx->clips.empty()) {
                MessageBoxW(hwnd, L"Please add at least 1 clip (and optionally Trim / Split) to export separate lossless segments.",
                            L"StarPlayer Video Merger & Splitter", MB_OK | MB_ICONINFORMATION);
                return 0;
            }
            wchar_t outBuf[MAX_PATH * 2] = {};
            GetWindowTextW(ctx->hOutPath, outBuf, MAX_PATH * 2 - 1);
            std::wstring outDir;
            if (outBuf[0]) {
                outDir = std::filesystem::path(outBuf).parent_path().wstring();
            }
            if (outDir.empty()) {
                outDir = std::filesystem::path(ctx->clips[0].path).parent_path().wstring();
            }
            int fmtIdx = (int)SendMessageW(ctx->hFormat, CB_GETCURSEL, 0, 0);
            MergeOptions opts;
            opts.outputPath        = ExtensionForFormatIndex(fmtIdx, ctx->clips[0].path);
            opts.createChapters    = false;
            opts.includeAllStreams = (SendMessageW(ctx->hChkAllStreams, BM_GETCHECK, 0, 0) == BST_CHECKED);
            opts.preserveMetadata  = (SendMessageW(ctx->hChkMeta, BM_GETCHECK, 0, 0) == BST_CHECKED);
            opts.faststartMp4      = opts.preserveMetadata;
            opts.openWhenDone      = false;

            auto clipsCopy = ctx->clips;
            ctx->running = true;
            ctx->cancel = false;
            ctx->progressPct = 2;
            ctx->statusText = L"Exporting separate lossless segments...";
            EnableWindow(ctx->hBtnStart, FALSE);
            if (ctx->hBtnSplitExp) EnableWindow(ctx->hBtnSplitExp, FALSE);
            SetWindowTextW(ctx->hBtnClose, L"Cancel");
            InvalidateRect(hwnd, nullptr, FALSE);

            if (ctx->worker.joinable()) ctx->worker.join();
            ctx->worker = std::thread([ctx, clipsCopy, outDir, opts]() {
                SplitResult res = CVideoMergerDialog::ExportClipsSeparateLossless(
                    clipsCopy, outDir, opts, &ctx->cancel,
                    [ctx](int pct, const std::wstring& st) {
                        PostMessageW(ctx->hwnd, WM_MERGER_PROGRESS, (WPARAM)pct,
                                     (LPARAM)new std::wstring(st));
                    });
                PostMessageW(ctx->hwnd, WM_SPLIT_DONE, res.success ? 1 : 0,
                             (LPARAM)new SplitResult(std::move(res)));
            });
            return 0;
        }

        if (id == IDC_VM_START && !ctx->running) {
            bool singleTrim = (ctx->clips.size() == 1 && ctx->clips[0].IsTrimmed());
            if (ctx->clips.size() < 2 && !singleTrim) {
                MessageBoxW(hwnd, L"Please add at least 2 clips to merge, or trim 1 clip for lossless cut export.",
                            L"StarPlayer Video Merger", MB_OK | MB_ICONINFORMATION);
                return 0;
            }
            wchar_t outBuf[MAX_PATH * 2] = {};
            GetWindowTextW(ctx->hOutPath, outBuf, MAX_PATH * 2 - 1);
            if (!outBuf[0]) {
                UpdateDefaultOutputPath(ctx, true);
                GetWindowTextW(ctx->hOutPath, outBuf, MAX_PATH * 2 - 1);
            }
            if (!outBuf[0]) {
                MessageBoxW(hwnd, L"Please choose an output file path.", L"StarPlayer Video Merger", MB_OK | MB_ICONWARNING);
                return 0;
            }

            MergeOptions opts;
            opts.outputPath        = outBuf;
            opts.createChapters    = (SendMessageW(ctx->hChkChapters, BM_GETCHECK, 0, 0) == BST_CHECKED);
            opts.includeAllStreams = (SendMessageW(ctx->hChkAllStreams, BM_GETCHECK, 0, 0) == BST_CHECKED);
            opts.preserveMetadata  = (SendMessageW(ctx->hChkMeta, BM_GETCHECK, 0, 0) == BST_CHECKED);
            opts.faststartMp4      = opts.preserveMetadata;
            opts.openWhenDone      = (SendMessageW(ctx->hChkOpen, BM_GETCHECK, 0, 0) == BST_CHECKED);

            auto clipsCopy = ctx->clips;
            ctx->running = true;
            ctx->cancel = false;
            ctx->progressPct = 2;
            ctx->statusText = L"Starting lossless stream-copy merge...";
            EnableWindow(ctx->hBtnStart, FALSE);
            if (ctx->hBtnSplitExp) EnableWindow(ctx->hBtnSplitExp, FALSE);
            SetWindowTextW(ctx->hBtnClose, L"Cancel");
            InvalidateRect(hwnd, nullptr, FALSE);

            if (ctx->worker.joinable()) ctx->worker.join();
            ctx->worker = std::thread([ctx, clipsCopy, opts]() {
                MergeResult res = CVideoMergerDialog::MergeClipsLossless(
                    clipsCopy, opts, &ctx->cancel,
                    [ctx](int pct, const std::wstring& st) {
                        PostMessageW(ctx->hwnd, WM_MERGER_PROGRESS, (WPARAM)pct,
                                     (LPARAM)new std::wstring(st));
                    });
                PostMessageW(ctx->hwnd, WM_MERGER_DONE, res.success ? 1 : 0,
                             (LPARAM)new MergeResult(std::move(res)));
            });
            return 0;
        }

        if (id == IDC_VM_CLOSE) {
            if (ctx->running) {
                ctx->cancel = true;
                ctx->statusText = L"Cancelling merge...";
                InvalidateRect(hwnd, nullptr, FALSE);
            } else {
                DestroyWindow(hwnd);
            }
            return 0;
        }
        break;
    }

    case WM_CLOSE:
        if (ctx && ctx->running) {
            ctx->cancel = true;
        }
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (ctx) {
            ctx->cancel = true;
            if (ctx->worker.joinable()) ctx->worker.join();
            if (ctx->hFontTitle) DeleteObject(ctx->hFontTitle);
            if (ctx->hFontSub)   DeleteObject(ctx->hFontSub);
            if (ctx->hFontBody)  DeleteObject(ctx->hFontBody);
            if (ctx->hFontBold)  DeleteObject(ctx->hFontBold);
            if (ctx->hFontSmall) DeleteObject(ctx->hFontSmall);
            if (ctx->hBrBg)      DeleteObject(ctx->hBrBg);
            if (ctx->hBrCard)    DeleteObject(ctx->hBrCard);
            if (ctx->hBrInput)   DeleteObject(ctx->hBrInput);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

// ============================================================================
// Public Static Engine API
// ============================================================================

std::wstring CVideoMergerDialog::FormatDuration(double sec) {
    if (sec < 0.0 || !std::isfinite(sec)) sec = 0.0;
    int totalCentis = (int)std::llround(sec * 100.0);
    int cs = totalCentis % 100;
    int totalSec = totalCentis / 100;
    int s = totalSec % 60;
    int m = (totalSec / 60) % 60;
    int h = totalSec / 3600;
    wchar_t buf[48];
    if (h > 0) {
        swprintf_s(buf, L"%d:%02d:%02d.%02d", h, m, s, cs);
    } else {
        swprintf_s(buf, L"%02d:%02d.%02d", m, s, cs);
    }
    return buf;
}

MergeClipInfo CVideoMergerDialog::ProbeClip(const std::wstring& path) {
    MergeClipInfo info;
    info.path = path;
    std::filesystem::path fp(path);
    info.fileName = fp.filename().wstring();
    info.stem = fp.stem().wstring();

    std::error_code ec;
    if (std::filesystem::exists(fp, ec)) {
        info.fileSizeBytes = std::filesystem::file_size(fp, ec);
    }

    AVFormatContext* fmt = nullptr;
    std::string u8 = WtoU8(path);
    int rc = avformat_open_input(&fmt, u8.c_str(), nullptr, nullptr);
    if (rc < 0 || !fmt) {
        info.valid = false;
        info.probeError = L"Cannot open file";
        return info;
    }
    if (avformat_find_stream_info(fmt, nullptr) < 0) {
        avformat_close_input(&fmt);
        info.valid = false;
        info.probeError = L"Cannot inspect streams";
        return info;
    }

    info.valid = true;
    info.totalStreams = (int)fmt->nb_streams;
    if (fmt->iformat && fmt->iformat->name) {
        info.containerName = U8toW(fmt->iformat->name);
    }
    if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0) {
        info.durationSec = (double)fmt->duration / (double)AV_TIME_BASE;
    }

    for (unsigned int i = 0; i < fmt->nb_streams; ++i) {
        AVStream* st = fmt->streams[i];
        AVCodecParameters* par = st->codecpar;
        if (!par) continue;

        // Ignore attached pictures (album art) when checking video tracks
        if (par->codec_type == AVMEDIA_TYPE_VIDEO && (st->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
            continue;
        }

        if (par->codec_type == AVMEDIA_TYPE_VIDEO && !info.hasVideo) {
            info.hasVideo = true;
            info.videoCodecId = (int)par->codec_id;
            info.videoCodecName = UpperCodecName(avcodec_get_name(par->codec_id));
            info.width = par->width;
            info.height = par->height;
            info.pixFmt = par->format;
            AVRational fr = av_guess_frame_rate(fmt, st, nullptr);
            if (fr.num > 0 && fr.den > 0) {
                info.fps = av_q2d(fr);
            }
            if (info.durationSec <= 0.0 && st->duration != AV_NOPTS_VALUE && st->duration > 0) {
                info.durationSec = st->duration * av_q2d(st->time_base);
            }
        } else if (par->codec_type == AVMEDIA_TYPE_AUDIO && !info.hasAudio) {
            info.hasAudio = true;
            info.audioCodecId = (int)par->codec_id;
            info.audioCodecName = UpperCodecName(avcodec_get_name(par->codec_id));
            info.sampleRate = par->sample_rate;
            info.channels = GetStreamChannels(par);
            if (info.durationSec <= 0.0 && st->duration != AV_NOPTS_VALUE && st->duration > 0) {
                info.durationSec = st->duration * av_q2d(st->time_base);
            }
        } else if (par->codec_type == AVMEDIA_TYPE_SUBTITLE) {
            info.subtitleStreams++;
        }
    }

    avformat_close_input(&fmt);
    return info;
}

bool CVideoMergerDialog::AuditCompatibility(std::vector<MergeClipInfo>& clips, std::wstring& summaryBanner) {
    if (clips.empty()) {
        summaryBanner = L"Add 2 or more video or audio clips (or drag & drop files here) to inspect streams and merge losslessly.";
        return true;
    }

    const MergeClipInfo* ref = nullptr;
    for (auto& c : clips) {
        if (c.valid) { ref = &c; break; }
    }
    if (!ref) {
        summaryBanner = L"None of the queued files could be opened as valid media.";
        return false;
    }

    int mismatchCount = 0;
    std::wstring firstIssue;
    for (size_t i = 0; i < clips.size(); ++i) {
        auto& c = clips[i];
        if (!c.valid) {
            c.compatible = false;
            c.compatNote = L"Unreadable";
            mismatchCount++;
            if (firstIssue.empty()) firstIssue = L"Clip #" + std::to_wstring(i + 1) + L" unreadable";
            continue;
        }
        if (&c == ref) {
            c.compatible = true;
            c.compatNote = L"OK — Reference";
            continue;
        }

        std::vector<std::wstring> diffs;
        if (c.hasVideo != ref->hasVideo) {
            diffs.push_back(L"Video missing");
        } else if (c.hasVideo) {
            if (c.videoCodecId != ref->videoCodecId) {
                diffs.push_back(L"Codec " + c.videoCodecName + L" vs " + ref->videoCodecName);
            }
            if (c.width != ref->width || c.height != ref->height) {
                diffs.push_back(std::to_wstring(c.width) + L"x" + std::to_wstring(c.height));
            }
            if (c.fps > 0.1 && ref->fps > 0.1 && std::fabs(c.fps - ref->fps) > 0.5) {
                wchar_t fb[32]; swprintf_s(fb, L"%.1ffps", c.fps);
                diffs.push_back(fb);
            }
        }
        if (c.hasAudio != ref->hasAudio) {
            diffs.push_back(L"Audio missing");
        } else if (c.hasAudio) {
            if (c.audioCodecId != ref->audioCodecId) {
                diffs.push_back(L"Audio " + c.audioCodecName);
            } else if (c.sampleRate != ref->sampleRate || c.channels != ref->channels) {
                diffs.push_back(std::to_wstring(c.sampleRate) + L"Hz/" + std::to_wstring(c.channels) + L"ch");
            }
        }

        if (diffs.empty()) {
            c.compatible = true;
            c.compatNote = L"OK — Lossless";
        } else {
            c.compatible = false;
            c.compatNote = L"Diff: " + diffs[0];
            mismatchCount++;
            if (firstIssue.empty()) {
                firstIssue = L"Clip #" + std::to_wstring(i + 1) + L" (" + diffs[0] + L")";
            }
        }
    }

    if (clips.size() == 1) {
        summaryBanner = L"1 clip loaded (" +
            (ref->hasVideo ? (ref->videoCodecName + L" " + std::to_wstring(ref->width) + L"x" + std::to_wstring(ref->height)) : ref->audioCodecName) +
            L") — Add at least 1 more clip to merge.";
        return true;
    }

    if (mismatchCount == 0) {
        std::wstring spec;
        if (ref->hasVideo) {
            spec += ref->videoCodecName + L" " + std::to_wstring(ref->width) + L"x" + std::to_wstring(ref->height);
            if (ref->fps > 0.1) {
                wchar_t fb[24]; swprintf_s(fb, L" %.2ffps", ref->fps);
                spec += fb;
            }
        }
        if (ref->hasAudio) {
            if (!spec.empty()) spec += L"  •  ";
            wchar_t ab[48];
            swprintf_s(ab, L"%s %.1fkHz %dch", ref->audioCodecName.c_str(), ref->sampleRate / 1000.0, ref->channels);
            spec += ab;
        }
        summaryBanner = L"All " + std::to_wstring(clips.size()) + L" clips match (" + spec +
                        L") — Ready for instant zero-reencode lossless merge!";
        return true;
    }

    summaryBanner = L"Stream mismatch in " + std::to_wstring(mismatchCount) + L" clip(s): " + firstIssue +
                    L" — Lossless merge will still run, MKV container recommended for mixed streams.";
    return false;
}

void CVideoMergerDialog::SortClipsNaturally(std::vector<MergeClipInfo>& clips) {
    std::stable_sort(clips.begin(), clips.end(), [](const MergeClipInfo& a, const MergeClipInfo& b) {
        return NaturalLess(a.fileName, b.fileName);
    });
}

MergeResult CVideoMergerDialog::MergeClipsLossless(
    const std::vector<MergeClipInfo>& clips,
    const MergeOptions& opts,
    std::atomic<bool>* cancelFlag,
    ProgressCallback onProgress) {

    MergeResult res;
    res.outputPath = opts.outputPath;

    if (clips.empty()) {
        res.error = L"No input clips specified";
        return res;
    }
    if (opts.outputPath.empty()) {
        res.error = L"Output file path is empty";
        return res;
    }

    // Open first valid clip to establish output streams & container metadata
    AVFormatContext* firstFmt = nullptr;
    std::string firstU8 = WtoU8(clips[0].path);
    if (avformat_open_input(&firstFmt, firstU8.c_str(), nullptr, nullptr) < 0 || !firstFmt) {
        res.error = L"Cannot open first input clip: " + clips[0].fileName;
        return res;
    }
    if (avformat_find_stream_info(firstFmt, nullptr) < 0) {
        avformat_close_input(&firstFmt);
        res.error = L"Cannot inspect stream info of first clip";
        return res;
    }

    AVFormatContext* outFmt = nullptr;
    std::string outU8 = WtoU8(opts.outputPath);
    if (avformat_alloc_output_context2(&outFmt, nullptr, nullptr, outU8.c_str()) < 0 || !outFmt) {
        avformat_close_input(&firstFmt);
        res.error = L"Unsupported output container format: " + opts.outputPath;
        return res;
    }

    struct OutStreamMeta {
        AVMediaType type;
        int ordinalOfType;
        int64_t lastDts;
        int64_t estFrameDurUs;
    };
    std::vector<OutStreamMeta> outMeta;

    int seenVideo = 0, seenAudio = 0, seenSub = 0;
    for (unsigned int i = 0; i < firstFmt->nb_streams; ++i) {
        AVStream* inSt = firstFmt->streams[i];
        AVCodecParameters* par = inSt->codecpar;
        if (!par) continue;
        if (par->codec_type == AVMEDIA_TYPE_VIDEO && (inSt->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
            continue;
        }
        bool keep = false;
        int ord = 0;
        if (par->codec_type == AVMEDIA_TYPE_VIDEO) {
            keep = opts.includeAllStreams || (seenVideo == 0);
            ord = seenVideo++;
        } else if (par->codec_type == AVMEDIA_TYPE_AUDIO) {
            keep = opts.includeAllStreams || (seenAudio == 0);
            ord = seenAudio++;
        } else if (par->codec_type == AVMEDIA_TYPE_SUBTITLE) {
            keep = opts.includeAllStreams;
            ord = seenSub++;
        }
        if (!keep) continue;

        AVStream* outSt = avformat_new_stream(outFmt, nullptr);
        if (!outSt) continue;
        if (avcodec_parameters_copy(outSt->codecpar, par) < 0) continue;
        outSt->codecpar->codec_tag = 0;
        outSt->time_base = inSt->time_base;
        outSt->avg_frame_rate = inSt->avg_frame_rate;
        outSt->r_frame_rate = inSt->r_frame_rate;
        outSt->disposition = inSt->disposition;

        if (opts.preserveMetadata && inSt->metadata) {
            av_dict_copy(&outSt->metadata, inSt->metadata, 0);
        }

        int64_t estDurUs = 33333;
        if (par->codec_type == AVMEDIA_TYPE_VIDEO) {
            AVRational fr = av_guess_frame_rate(firstFmt, inSt, nullptr);
            if (fr.num > 0 && fr.den > 0) {
                estDurUs = (int64_t)std::llround(1000000.0 / av_q2d(fr));
            }
        } else if (par->codec_type == AVMEDIA_TYPE_AUDIO && par->sample_rate > 0) {
            int frameSz = (par->frame_size > 0) ? par->frame_size : 1024;
            estDurUs = (int64_t)std::llround((double)frameSz * 1000000.0 / (double)par->sample_rate);
        }

        outMeta.push_back({ par->codec_type, ord, AV_NOPTS_VALUE, (std::max)((int64_t)1000, estDurUs) });
    }

    if (opts.preserveMetadata && firstFmt->metadata) {
        av_dict_copy(&outFmt->metadata, firstFmt->metadata, 0);
    }
    av_dict_set(&outFmt->metadata, "comment", "Merged losslessly with StarPlayer", 0);

    avformat_close_input(&firstFmt);

    if (outMeta.empty()) {
        avformat_free_context(outFmt);
        res.error = L"First clip contains no video, audio, or subtitle streams";
        return res;
    }

    // Pre-populate AVChapter markers from each clip's effective duration before write_header
    // so both MKV and MP4/MOV muxers embed them cleanly.
    if (opts.createChapters && clips.size() >= 1) {
        unsigned int nCh = (unsigned int)clips.size();
        outFmt->chapters = (AVChapter**)av_calloc(nCh, sizeof(AVChapter*));
        if (outFmt->chapters) {
            int64_t chCursorUs = 0;
            unsigned int writtenCh = 0;
            for (unsigned int ci = 0; ci < nCh; ++ci) {
                double durS = clips[ci].EffectiveDurationSec();
                if (durS <= 0.0) durS = 1.0;
                int64_t durUs = (int64_t)std::llround(durS * (double)AV_TIME_BASE);
                AVChapter* ch = (AVChapter*)av_mallocz(sizeof(AVChapter));
                if (!ch) break;
                ch->id = (int64_t)(ci + 1);
                ch->time_base = AV_TIME_BASE_Q;
                ch->start = chCursorUs;
                ch->end = chCursorUs + durUs;
                std::string titleU8 = WtoU8(clips[ci].stem.empty() ? clips[ci].fileName : clips[ci].stem);
                av_dict_set(&ch->metadata, "title", titleU8.c_str(), 0);
                outFmt->chapters[writtenCh++] = ch;
                chCursorUs += durUs;
            }
            outFmt->nb_chapters = writtenCh;
            res.chaptersWritten = (int)writtenCh;
        }
    }

    if (!(outFmt->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&outFmt->pb, outU8.c_str(), AVIO_FLAG_WRITE) < 0) {
            avformat_free_context(outFmt);
            res.error = L"Cannot create output file (check path or permissions): " + opts.outputPath;
            return res;
        }
    }

    AVDictionary* muxOpts = nullptr;
    if (opts.faststartMp4 && IsMp4OrMovExt(opts.outputPath)) {
        av_dict_set(&muxOpts, "movflags", "+faststart", 0);
    }

    int hdrRc = avformat_write_header(outFmt, &muxOpts);
    av_dict_free(&muxOpts);
    if (hdrRc < 0) {
        if (!(outFmt->oformat->flags & AVFMT_NOFILE)) avio_closep(&outFmt->pb);
        avformat_free_context(outFmt);
        res.error = L"Output container rejected stream codecs — try MKV (.mkv) container";
        return res;
    }

    double totalExpectedSec = 0.0;
    for (const auto& c : clips) totalExpectedSec += (std::max)(0.1, c.EffectiveDurationSec());
    double completedSec = 0.0;

    int64_t timelineUs = 0;
    AVPacket* pkt = av_packet_alloc();
    bool cancelled = false;

    for (size_t ci = 0; ci < clips.size(); ++ci) {
        if (cancelFlag && cancelFlag->load()) { cancelled = true; break; }

        const auto& clip = clips[ci];
        if (onProgress) {
            int basePct = (int)((completedSec / totalExpectedSec) * 95.0);
            onProgress((std::max)(2, (std::min)(95, basePct)),
                       L"Merging clip " + std::to_wstring(ci + 1) + L"/" +
                       std::to_wstring(clips.size()) + L": " + clip.fileName);
        }

        AVFormatContext* cur = nullptr;
        std::string curU8 = WtoU8(clip.path);
        if (avformat_open_input(&cur, curU8.c_str(), nullptr, nullptr) < 0 || !cur) {
            res.error = L"Failed to open clip #" + std::to_wstring(ci + 1) + L": " + clip.fileName;
            break;
        }
        if (avformat_find_stream_info(cur, nullptr) < 0) {
            avformat_close_input(&cur);
            res.error = L"Failed to read streams of clip #" + std::to_wstring(ci + 1);
            break;
        }

        // Map clip's streams by (type, ordinal) to output streams
        std::vector<int> streamMap(cur->nb_streams, -1);
        int curVid = 0, curAud = 0, curSub = 0;
        for (unsigned int si = 0; si < cur->nb_streams; ++si) {
            AVStream* st = cur->streams[si];
            if (!st->codecpar) continue;
            if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && (st->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
                continue;
            }
            int ord = -1;
            if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) ord = curVid++;
            else if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) ord = curAud++;
            else if (st->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE) ord = curSub++;
            else continue;

            for (size_t oi = 0; oi < outMeta.size(); ++oi) {
                if (outMeta[oi].type == st->codecpar->codec_type && outMeta[oi].ordinalOfType == ord) {
                    streamMap[si] = (int)oi;
                    break;
                }
            }
        }

        bool hasTrimIn = (clip.trimInSec > 0.001);
        bool hasTrimOut = (clip.trimOutSec > 0.001 && (clip.durationSec <= 0.0 || clip.trimOutSec < clip.durationSec - 0.001));
        int64_t trimInUs  = hasTrimIn  ? (int64_t)std::llround(clip.trimInSec  * (double)AV_TIME_BASE) : 0;
        int64_t trimOutUs = hasTrimOut ? (int64_t)std::llround(clip.trimOutSec * (double)AV_TIME_BASE) : INT64_MAX;

        if (hasTrimIn) {
            int64_t seekTarget = trimInUs;
            if (cur->start_time != AV_NOPTS_VALUE) seekTarget += cur->start_time;
            av_seek_frame(cur, -1, seekTarget, AVSEEK_FLAG_BACKWARD);
        }

        bool hasClipOrigin = false;
        int64_t clipOriginUs = 0;
        bool waitingVideoKeyframe = hasTrimIn && clip.hasVideo;
        int64_t maxRelEndUs = 0;
        int64_t clipPkts = 0;

        while (av_read_frame(cur, pkt) >= 0) {
            if (cancelFlag && cancelFlag->load()) {
                av_packet_unref(pkt);
                cancelled = true;
                break;
            }

            int oi = (pkt->stream_index >= 0 && pkt->stream_index < (int)streamMap.size())
                ? streamMap[pkt->stream_index] : -1;
            if (oi < 0) {
                av_packet_unref(pkt);
                continue;
            }

            AVStream* inSt = cur->streams[pkt->stream_index];
            AVStream* outSt = outFmt->streams[oi];
            const bool isVideo = (outMeta[oi].type == AVMEDIA_TYPE_VIDEO);

            int64_t rawDts = (pkt->dts != AV_NOPTS_VALUE) ? pkt->dts : pkt->pts;
            int64_t rawPts = (pkt->pts != AV_NOPTS_VALUE) ? pkt->pts : rawDts;
            int64_t pktDtsUs = (rawDts != AV_NOPTS_VALUE)
                ? av_rescale_q(rawDts, inSt->time_base, AV_TIME_BASE_Q) : 0;
            int64_t pktPtsUs = (rawPts != AV_NOPTS_VALUE)
                ? av_rescale_q(rawPts, inSt->time_base, AV_TIME_BASE_Q) : pktDtsUs;
            int64_t pktDurUs = (pkt->duration > 0)
                ? av_rescale_q(pkt->duration, inSt->time_base, AV_TIME_BASE_Q)
                : outMeta[oi].estFrameDurUs;

            int64_t fileStartUs = (cur->start_time != AV_NOPTS_VALUE) ? cur->start_time : 0;
            int64_t mediaPosUs = pktPtsUs - fileStartUs;

            if (waitingVideoKeyframe) {
                if (isVideo && (pkt->flags & AV_PKT_FLAG_KEY)) {
                    waitingVideoKeyframe = false;
                    clipOriginUs = pktDtsUs;
                    hasClipOrigin = true;
                } else {
                    av_packet_unref(pkt);
                    continue;
                }
            }

            if (hasTrimOut && mediaPosUs > trimOutUs) {
                av_packet_unref(pkt);
                continue;
            }

            if (!hasClipOrigin) {
                clipOriginUs = (std::min)(pktDtsUs, pktPtsUs);
                hasClipOrigin = true;
            }

            int64_t relDtsUs = pktDtsUs - clipOriginUs;
            int64_t relPtsUs = pktPtsUs - clipOriginUs;
            if (relDtsUs < 0) {
                int64_t shift = -relDtsUs;
                relDtsUs = 0;
                relPtsUs += shift;
            }

            if (relPtsUs + pktDurUs > maxRelEndUs) {
                maxRelEndUs = relPtsUs + pktDurUs;
            }

            int64_t outDtsUs = timelineUs + relDtsUs;
            int64_t outPtsUs = timelineUs + relPtsUs;

            int64_t outDts = av_rescale_q(outDtsUs, AV_TIME_BASE_Q, outSt->time_base);
            int64_t outPts = av_rescale_q(outPtsUs, AV_TIME_BASE_Q, outSt->time_base);
            int64_t outDur = av_rescale_q(pktDurUs, AV_TIME_BASE_Q, outSt->time_base);
            if (outDur < 1) outDur = 1;

            // Enforce strictly monotonic DTS per output stream
            if (outMeta[oi].lastDts != AV_NOPTS_VALUE && outDts <= outMeta[oi].lastDts) {
                int64_t bump = (outMeta[oi].lastDts + 1) - outDts;
                outDts += bump;
                outPts += bump;
            }
            if (outPts < outDts) {
                outPts = outDts;
            }
            outMeta[oi].lastDts = outDts;

            pkt->stream_index = oi;
            pkt->dts = outDts;
            pkt->pts = outPts;
            pkt->duration = outDur;
            pkt->pos = -1;

            int wrc = av_interleaved_write_frame(outFmt, pkt);
            av_packet_unref(pkt);
            if (wrc < 0) {
                // Continue gracefully on minor packet errors if other packets succeed
                continue;
            }
            clipPkts++;
            res.packetsWritten++;

            if (onProgress && (clipPkts % 180 == 0)) {
                double curClipDoneSec = (double)relPtsUs / (double)AV_TIME_BASE;
                double pctF = ((completedSec + curClipDoneSec) / totalExpectedSec) * 95.0;
                onProgress((std::max)(2, (std::min)(95, (int)pctF)),
                           L"Merging clip " + std::to_wstring(ci + 1) + L"/" +
                           std::to_wstring(clips.size()) + L": " + clip.fileName +
                           L" (" + std::to_wstring(res.packetsWritten) + L" pkts)");
            }
        }

        avformat_close_input(&cur);
        if (cancelled) break;

        int64_t clipDurUs = maxRelEndUs;
        if (clipDurUs <= 0) {
            clipDurUs = (int64_t)std::llround((std::max)(0.05, clip.EffectiveDurationSec()) * (double)AV_TIME_BASE);
        }

        // Update chapter actual start/end boundaries before trailer is written
        if (opts.createChapters && ci < outFmt->nb_chapters && outFmt->chapters[ci]) {
            outFmt->chapters[ci]->start = timelineUs;
            outFmt->chapters[ci]->end = timelineUs + clipDurUs;
        }

        timelineUs += clipDurUs;
        completedSec += (std::max)(0.1, clip.EffectiveDurationSec());
        res.clipsMerged++;
    }

    av_packet_free(&pkt);

    if (onProgress && !cancelled && res.error.empty()) {
        onProgress(97, L"Finalizing container index & faststart atom...");
    }

    int trRc = av_write_trailer(outFmt);
    if (!(outFmt->oformat->flags & AVFMT_NOFILE)) {
        avio_closep(&outFmt->pb);
    }
    avformat_free_context(outFmt);

    if (cancelled) {
        std::error_code ec;
        std::filesystem::remove(opts.outputPath, ec);
        res.success = false;
        res.error = L"Cancelled by user";
        return res;
    }

    if (!res.error.empty() || trRc < 0 || res.packetsWritten == 0) {
        if (res.error.empty()) {
            res.error = (res.packetsWritten == 0) ? L"No packets were written to output"
                                                  : L"Failed to finalize output container trailer";
        }
        res.success = false;
        return res;
    }

    std::error_code ec;
    res.outputBytes = std::filesystem::exists(opts.outputPath, ec)
        ? std::filesystem::file_size(opts.outputPath, ec) : 0;
    res.totalDurationSec = (double)timelineUs / (double)AV_TIME_BASE;
    res.success = (res.outputBytes > 0);
    if (!res.success && res.error.empty()) {
        res.error = L"Output file is empty";
    }
    return res;
}

MergeResult CVideoMergerDialog::MergeFilesLossless(
    const std::vector<std::wstring>& paths,
    const MergeOptions& opts,
    std::atomic<bool>* cancelFlag,
    ProgressCallback onProgress) {

    std::vector<MergeClipInfo> clips;
    clips.reserve(paths.size());
    for (const auto& p : paths) {
        clips.push_back(ProbeClip(p));
    }
    return MergeClipsLossless(clips, opts, cancelFlag, onProgress);
}

static std::wstring FormatFilenameStamp(double sec) {
    if (sec < 0.0) sec = 0.0;
    int total = (int)(sec + 0.5);
    int h = total / 3600;
    int m = (total % 3600) / 60;
    int s = total % 60;
    wchar_t buf[32];
    if (h > 0) swprintf_s(buf, L"%02dh%02dm%02ds", h, m, s);
    else swprintf_s(buf, L"%02dm%02ds", m, s);
    return buf;
}

MergeResult CVideoMergerDialog::ExportCutSegmentsLossless(
    const std::wstring& inputPath,
    const std::vector<CutSegment>& segments,
    bool invertRemove,
    const MergeOptions& opts,
    std::atomic<bool>* cancelFlag,
    ProgressCallback onProgress) {

    MergeResult errRes;
    errRes.outputPath = opts.outputPath;
    if (inputPath.empty()) {
        errRes.error = L"No input file specified";
        return errRes;
    }

    MergeClipInfo base = ProbeClip(inputPath);
    if (!base.valid || base.durationSec <= 0.0) {
        errRes.error = base.probeError.empty() ? L"Cannot probe input media file" : base.probeError;
        return errRes;
    }

    // Normalize and clamp requested segments
    std::vector<CutSegment> norm;
    for (const auto& seg : segments) {
        double s = (std::max)(0.0, seg.startSec);
        double e = (seg.endSec < 0.0 || seg.endSec > base.durationSec) ? base.durationSec : seg.endSec;
        if (e > s + 0.05) {
            CutSegment c = seg;
            c.startSec = s;
            c.endSec = e;
            norm.push_back(c);
        }
    }
    if (norm.empty()) {
        errRes.error = L"No valid cut/trim segments specified";
        return errRes;
    }

    std::vector<CutSegment> kept;
    if (invertRemove) {
        // Sort & merge overlapping removed intervals, then compute complement in [0, duration]
        std::sort(norm.begin(), norm.end(), [](const CutSegment& a, const CutSegment& b) {
            return a.startSec < b.startSec;
        });
        std::vector<CutSegment> mergedRem;
        for (const auto& r : norm) {
            if (mergedRem.empty() || r.startSec > mergedRem.back().endSec + 0.05) {
                mergedRem.push_back(r);
            } else if (r.endSec > mergedRem.back().endSec) {
                mergedRem.back().endSec = r.endSec;
            }
        }
        double cursor = 0.0;
        int partIdx = 1;
        for (const auto& r : mergedRem) {
            if (r.startSec > cursor + 0.1) {
                CutSegment k;
                k.startSec = cursor;
                k.endSec = r.startSec;
                k.label = L"Part " + std::to_wstring(partIdx++);
                kept.push_back(k);
            }
            if (r.endSec > cursor) cursor = r.endSec;
        }
        if (base.durationSec > cursor + 0.1) {
            CutSegment k;
            k.startSec = cursor;
            k.endSec = base.durationSec;
            k.label = L"Part " + std::to_wstring(partIdx++);
            kept.push_back(k);
        }
        if (kept.empty()) {
            errRes.error = L"Removed range covers the entire media duration";
            return errRes;
        }
    } else {
        kept = std::move(norm);
    }

    std::vector<MergeClipInfo> clips;
    clips.reserve(kept.size());
    for (size_t i = 0; i < kept.size(); ++i) {
        MergeClipInfo ci = base;
        ci.trimInSec = kept[i].startSec;
        ci.trimOutSec = kept[i].endSec;
        if (!kept[i].label.empty()) {
            ci.stem = kept[i].label;
        } else {
            ci.stem = base.stem + L" [" + FormatFilenameStamp(kept[i].startSec) + L"-" + FormatFilenameStamp(kept[i].endSec) + L"]";
        }
        clips.push_back(std::move(ci));
    }

    return MergeClipsLossless(clips, opts, cancelFlag, onProgress);
}

SplitResult CVideoMergerDialog::ExportClipsSeparateLossless(
    const std::vector<MergeClipInfo>& clips,
    const std::wstring& outputDir,
    const MergeOptions& opts,
    std::atomic<bool>* cancelFlag,
    ProgressCallback onProgress) {

    SplitResult sr;
    if (clips.empty()) {
        sr.error = L"No segments or clips to export";
        return sr;
    }

    std::filesystem::path dirPath = outputDir.empty()
        ? std::filesystem::path(clips[0].path).parent_path()
        : std::filesystem::path(outputDir);
    try {
        if (!dirPath.empty()) std::filesystem::create_directories(dirPath);
    } catch (...) {}

    // opts.outputPath may carry a preferred extension (e.g. ".mp4" or ".mkv")
    std::wstring prefExt;
    if (!opts.outputPath.empty() && opts.outputPath[0] == L'.') {
        prefExt = opts.outputPath;
    }

    int total = (int)clips.size();
    for (int i = 0; i < total; ++i) {
        if (cancelFlag && cancelFlag->load()) {
            sr.error = L"Cancelled by user";
            sr.success = false;
            return sr;
        }
        const MergeClipInfo& c = clips[(size_t)i];
        std::wstring ext = !prefExt.empty() ? prefExt : std::filesystem::path(c.path).extension().wstring();
        if (ext.empty()) ext = L".mp4";

        double s = c.EffectiveStartSec();
        double e = c.EffectiveEndSec();
        wchar_t idxBuf[16];
        swprintf_s(idxBuf, L"seg%02d", i + 1);
        std::wstring fname = c.stem + L"_" + idxBuf + L"_" +
                             FormatFilenameStamp(s) + L"-" + FormatFilenameStamp(e) + ext;
        std::filesystem::path outP = dirPath / fname;

        MergeOptions segOpts = opts;
        segOpts.outputPath = outP.wstring();
        segOpts.createChapters = false;

        std::vector<MergeClipInfo> single = { c };
        MergeResult mr = MergeClipsLossless(single, segOpts, cancelFlag,
            [&](int subPct, const std::wstring& st) {
                if (onProgress) {
                    int overall = (i * 100 + subPct) / (std::max)(1, total);
                    onProgress(overall, L"Segment " + std::to_wstring(i + 1) + L"/" + std::to_wstring(total) + L": " + st);
                }
            });
        if (!mr.success) {
            sr.error = L"Segment #" + std::to_wstring(i + 1) + L" failed: " + mr.error;
            sr.success = false;
            return sr;
        }
        sr.outputPaths.push_back(mr.outputPath);
        sr.segmentsExported++;
        sr.totalPackets += mr.packetsWritten;
        sr.totalDurationSec += mr.totalDurationSec;
        sr.totalBytes += mr.outputBytes;
    }

    sr.success = (sr.segmentsExported > 0);
    return sr;
}

SplitResult CVideoMergerDialog::ExportSplitSegmentsLossless(
    const std::wstring& inputPath,
    const std::vector<CutSegment>& segments,
    const std::wstring& outputDir,
    const MergeOptions& opts,
    std::atomic<bool>* cancelFlag,
    ProgressCallback onProgress) {

    SplitResult sr;
    if (inputPath.empty()) {
        sr.error = L"No input file specified";
        return sr;
    }
    MergeClipInfo base = ProbeClip(inputPath);
    if (!base.valid || base.durationSec <= 0.0) {
        sr.error = base.probeError.empty() ? L"Cannot probe input media file" : base.probeError;
        return sr;
    }

    std::vector<MergeClipInfo> clips;
    for (const auto& seg : segments) {
        double s = (std::max)(0.0, seg.startSec);
        double e = (seg.endSec < 0.0 || seg.endSec > base.durationSec) ? base.durationSec : seg.endSec;
        if (e > s + 0.05) {
            MergeClipInfo ci = base;
            ci.trimInSec = s;
            ci.trimOutSec = e;
            if (!seg.label.empty()) ci.stem = seg.label;
            clips.push_back(std::move(ci));
        }
    }
    if (clips.empty()) {
        sr.error = L"No valid split segments specified";
        return sr;
    }
    return ExportClipsSeparateLossless(clips, outputDir, opts, cancelFlag, onProgress);
}

void CVideoMergerDialog::Show(HWND hwndParent,
                              const std::vector<std::wstring>& initialFiles,
                              const std::vector<std::wstring>& playlistFiles,
                              std::wstring* outMergedToOpen) {
    INITCOMMONCONTROLSEX icex = { sizeof(icex), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icex);

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = MergerWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = SZ_MERGER_CLASS;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    RegisterClassExW(&wc);

    MergerCtx ctx;
    ctx.playlistFiles = playlistFiles;
    ctx.outMergedToOpen = outMergedToOpen;
    for (const auto& f : initialFiles) {
        if (!f.empty() && std::filesystem::exists(f) && !std::filesystem::is_directory(f)) {
            ctx.clips.push_back(ProbeClip(f));
        }
    }

    int W = 980, H = 684;
    RECT rcP = {};
    if (hwndParent && IsWindow(hwndParent)) {
        GetWindowRect(hwndParent, &rcP);
    } else {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &rcP, 0);
    }
    int x = rcP.left + (rcP.right - rcP.left - W) / 2;
    int y = rcP.top + (rcP.bottom - rcP.top - H) / 2;
    if (x < 10) x = 10;
    if (y < 10) y = 10;

    HWND hDlg = CreateWindowExW(
        WS_EX_ACCEPTFILES,
        SZ_MERGER_CLASS,
        L"Lossless Video Merger & Concatenator — StarPlayer",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE | WS_CLIPCHILDREN,
        x, y, W, H, hwndParent, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (!hDlg) return;

    if (hwndParent && IsWindow(hwndParent)) EnableWindow(hwndParent, FALSE);
    MSG msg;
    while (IsWindow(hDlg) && GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(hDlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (hwndParent && IsWindow(hwndParent)) {
        EnableWindow(hwndParent, TRUE);
        SetForegroundWindow(hwndParent);
    }
}
