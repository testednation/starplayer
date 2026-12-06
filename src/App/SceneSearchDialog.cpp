#include "SceneSearchDialog.h"
#include "../PlayerEngine.h"
#include <commctrl.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

static const wchar_t* SZ_SCENE_CLASS = L"StarPlayerSceneSearchClass";

enum {
    IDC_SC_QUERY  = 5301,
    IDC_SC_LIST   = 5302,
    IDC_SC_INDEX  = 5303,
    IDC_SC_TAG_ED = 5304,
    IDC_SC_TAG_BT = 5305,
    IDC_SC_JUMP   = 5306,
    IDC_SC_CLOSE  = 5307,
    IDC_SC_STATUS = 5308
};

struct SearchRow {
    double timeSec = 0.0;
    std::wstring kind; // SCENE, SUB, NOTE, CHAPTER
    std::wstring display;
    std::wstring searchableLower;
    int sceneIdx = -1;
};

struct SceneCtx {
    HWND hwnd = nullptr;
    HWND hQuery = nullptr;
    HWND hList = nullptr;
    HWND hTagEdit = nullptr;
    HWND hStatus = nullptr;
    HFONT hFont = nullptr;
    HFONT hBold = nullptr;
    HBRUSH hBg = nullptr;

    CPlayerEngine* engine = nullptr;
    std::wstring mediaPath;
    std::vector<SceneMoment> scenes;
    std::vector<SearchRow> allRows;
    std::vector<SearchRow> filteredRows;

    bool jumped = false;
    double jumpSec = 0.0;
};

static std::wstring ToLowerW(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), ::towlower);
    return s;
}

static std::string WtoU8Sc(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 1 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
    return s;
}

static std::wstring U8toWSc(const std::string& u8) {
    if (u8.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, u8.c_str(), -1, nullptr, 0);
    std::wstring w(n > 1 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, u8.c_str(), -1, &w[0], n);
    return w;
}

static std::wstring SeenJsonPath(const std::wstring& mediaPath) {
    if (mediaPath.empty()) return L"";
    std::filesystem::path p(mediaPath);
    return (p.parent_path() / (p.stem().wstring() + L".seen.json")).wstring();
}

static std::string JsonEscSc(const std::string& in) {
    std::string out;
    for (char c : in) {
        if (c == '\"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') {}
        else if ((unsigned char)c >= 0x20) out.push_back(c);
    }
    return out;
}

static std::string ExtractJsonStrField(const std::string& line, const char* key) {
    std::string pat = std::string("\"") + key + "\": \"";
    size_t pos = line.find(pat);
    if (pos == std::string::npos) return {};
    pos += pat.size();
    std::string out;
    for (size_t i = pos; i < line.size(); ++i) {
        if (line[i] == '\\' && i + 1 < line.size()) {
            char nx = line[++i];
            if (nx == 'n') out.push_back(' ');
            else out.push_back(nx);
        } else if (line[i] == '\"') {
            break;
        } else {
            out.push_back(line[i]);
        }
    }
    return out;
}

// KitSlate-inspired query synonym expansion (night/dark, outdoor/bright, warm/sunset, etc.)
static std::vector<std::wstring> ExpandQueryTokens(const std::wstring& qLower) {
    std::vector<std::wstring> tokens;
    std::wstringstream ss(qLower);
    std::wstring tok;
    while (ss >> tok) {
        tokens.push_back(tok);
        if (tok == L"night" || tok == L"evening") tokens.push_back(L"dark");
        else if (tok == L"day" || tok == L"outdoor" || tok == L"exterior") tokens.push_back(L"bright");
        else if (tok == L"indoor" || tok == L"interior") tokens.push_back(L"midtone");
        else if (tok == L"sunset" || tok == L"fire" || tok == L"gold") tokens.push_back(L"warm");
        else if (tok == L"sky" || tok == L"sea" || tok == L"ocean" || tok == L"blue") tokens.push_back(L"cool");
        else if (tok == L"edit" || tok == L"transition") tokens.push_back(L"cut");
    }
    return tokens;
}

static void RebuildAllRows(SceneCtx* ctx) {
    ctx->allRows.clear();
    if (!ctx->engine) return;

    // 1. Visual Scene Moments (seen.json)
    for (size_t i = 0; i < ctx->scenes.size(); ++i) {
        const auto& m = ctx->scenes[i];
        std::wstring tc = m.timecode.empty() ? ctx->engine->FormatSmpteTimecode(m.timeSec) : m.timecode;
        std::wstring disp = L"[SCENE " + tc + L"] " + m.summary;
        if (!m.userTag.empty()) disp += L"  #" + m.userTag;
        SearchRow r;
        r.timeSec = m.timeSec;
        r.kind = L"SCENE";
        r.display = disp;
        r.searchableLower = ToLowerW(disp);
        r.sceneIdx = (int)i;
        ctx->allRows.push_back(std::move(r));
    }

    // 2. Review Notes / Bookmarks
    auto notes = ctx->engine->GetBookmarkList();
    for (const auto& n : notes) {
        std::wstring tc = ctx->engine->FormatSmpteTimecode(n.posSec);
        std::wstring disp = L"[NOTE  " + tc + L"] " + (n.name.empty() ? L"Bookmark" : n.name);
        if (!n.note.empty()) disp += L" — " + n.note;
        SearchRow r;
        r.timeSec = n.posSec;
        r.kind = L"NOTE";
        r.display = disp;
        r.searchableLower = ToLowerW(disp);
        ctx->allRows.push_back(std::move(r));
    }

    // 3. Chapters
    auto chaps = ctx->engine->GetChapters();
    for (size_t i = 0; i < chaps.size(); ++i) {
        std::wstring tc = ctx->engine->FormatSmpteTimecode(chaps[i].startSec);
        std::wstring disp = L"[CHAP  " + tc + L"] " + (chaps[i].title.empty() ? (L"Chapter " + std::to_wstring(i + 1)) : chaps[i].title);
        SearchRow r;
        r.timeSec = chaps[i].startSec;
        r.kind = L"CHAPTER";
        r.display = disp;
        r.searchableLower = ToLowerW(disp);
        ctx->allRows.push_back(std::move(r));
    }

    // 4. Transcript / Subtitle Lines
    std::vector<SubtitleItem> subs;
    ctx->engine->GetSubtitlesCopy(subs);
    for (const auto& s : subs) {
        double sec = s.startMs / 1000.0;
        std::wstring clean = s.text;
        std::replace(clean.begin(), clean.end(), L'\n', L' ');
        std::wstring tc = ctx->engine->FormatSmpteTimecode(sec);
        std::wstring disp = L"[TEXT  " + tc + L"] " + clean;
        SearchRow r;
        r.timeSec = sec;
        r.kind = L"SUB";
        r.display = disp;
        r.searchableLower = ToLowerW(disp);
        ctx->allRows.push_back(std::move(r));
    }

    std::sort(ctx->allRows.begin(), ctx->allRows.end(),
              [](const SearchRow& a, const SearchRow& b) { return a.timeSec < b.timeSec; });
}

static void ApplyFilter(SceneCtx* ctx) {
    wchar_t qbuf[256] = {};
    GetWindowTextW(ctx->hQuery, qbuf, 255);
    std::wstring q = ToLowerW(qbuf);
    auto expanded = ExpandQueryTokens(q);

    ctx->filteredRows.clear();
    SendMessageW(ctx->hList, LB_RESETCONTENT, 0, 0);

    for (const auto& r : ctx->allRows) {
        bool match = expanded.empty();
        if (!match) {
            for (const auto& tok : expanded) {
                if (r.searchableLower.find(tok) != std::wstring::npos) {
                    match = true;
                    break;
                }
            }
        }
        if (match) {
            ctx->filteredRows.push_back(r);
            SendMessageW(ctx->hList, LB_ADDSTRING, 0, (LPARAM)r.display.c_str());
        }
    }

    wchar_t st[160];
    swprintf_s(st, L"Showing %zu of %zu indexed moments (scenes, transcripts, chapters & notes). Double-click to jump.",
               ctx->filteredRows.size(), ctx->allRows.size());
    SetWindowTextW(ctx->hStatus, st);
}

static void RunVisualSceneIndex(SceneCtx* ctx) {
    if (!ctx->engine || ctx->engine->GetDuration() <= 0.2) {
        SetWindowTextW(ctx->hStatus, L"Open a video file first to build a visual scene index.");
        return;
    }

    SetWindowTextW(ctx->hStatus, L"Indexing keyframes & detecting scene cuts / lighting / color palette...");
    UpdateWindow(ctx->hwnd);

    double dur = ctx->engine->GetDuration();
    int sampleCount = (std::max)(8, (std::min)(36, (int)(dur / 4.0)));
    std::vector<SceneMoment> indexed;
    double prevLuma = -1.0;

    for (int i = 0; i < sampleCount; ++i) {
        double ratio = (double)i / (double)sampleCount;
        double sec = ratio * dur;
        std::vector<uint8_t> bgra;
        if (!ctx->engine->ExtractThumbnailAtRatio(ratio, 96, 54, bgra) || bgra.size() < 96 * 54 * 4) {
            continue;
        }
        double sumR = 0, sumG = 0, sumB = 0, sumL = 0, sumL2 = 0;
        int n = 96 * 54;
        for (int p = 0; p < n; ++p) {
            double b = bgra[p * 4 + 0];
            double g = bgra[p * 4 + 1];
            double r = bgra[p * 4 + 2];
            double l = 0.299 * r + 0.587 * g + 0.114 * b;
            sumR += r; sumG += g; sumB += b; sumL += l; sumL2 += l * l;
        }
        double avgR = sumR / n, avgG = sumG / n, avgB = sumB / n;
        double avgL = sumL / n;
        double contrast = sqrt((std::max)(0.0, (sumL2 / n) - avgL * avgL));

        std::wstring desc;
        if (avgL < 55.0) desc += L"Dark / Night";
        else if (avgL > 165.0) desc += L"Bright / Daylight";
        else desc += L"Midtone / Indoor";

        if (avgR - avgB > 22.0) desc += L", Warm";
        else if (avgB - avgR > 22.0) desc += L", Cool";
        else if (avgG > avgR + 16.0 && avgG > avgB + 16.0) desc += L", Nature/Green";
        else desc += L", Neutral";

        if (contrast > 62.0) desc += L", High-Contrast";
        if (prevLuma >= 0.0 && fabs(avgL - prevLuma) > 32.0) desc += L", Scene Cut";
        prevLuma = avgL;

        SceneMoment m;
        m.timeSec = sec;
        m.timecode = ctx->engine->FormatSmpteTimecode(sec);
        m.summary = desc;
        // Preserve any existing user tag near this timestamp
        for (const auto& old : ctx->scenes) {
            if (!old.userTag.empty() && fabs(old.timeSec - sec) < 2.5) {
                m.userTag = old.userTag;
                break;
            }
        }
        indexed.push_back(std::move(m));
    }

    ctx->scenes = std::move(indexed);
    CSceneSearchDialog::SaveSeenJson(ctx->mediaPath, ctx->scenes);
    RebuildAllRows(ctx);
    ApplyFilter(ctx);
}

static LRESULT CALLBACK SceneSearchWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SceneCtx* ctx = reinterpret_cast<SceneCtx*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        ctx = reinterpret_cast<SceneCtx*>(cs->lpCreateParams);
        ctx->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ctx));

        ctx->hBg = CreateSolidBrush(RGB(20, 24, 32));
        ctx->hFont = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        ctx->hBold = CreateFontW(-16, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

        HWND hTitle = CreateWindowW(L"STATIC", L"Ask StarPlayer — Scene Indexer, Tags (seen.json) & Transcript Search",
            WS_CHILD | WS_VISIBLE, 18, 12, 680, 26, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(hTitle, WM_SETFONT, (WPARAM)ctx->hBold, TRUE);

        ctx->hQuery = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            18, 44, 490, 30, hwnd, (HMENU)IDC_SC_QUERY, nullptr, nullptr);
        SendMessageW(ctx->hQuery, WM_SETFONT, (WPARAM)ctx->hFont, TRUE);
        SendMessageW(ctx->hQuery, EM_SETCUEBANNER, TRUE, (LPARAM)L"Search scenes (night, bright, warm, cut), #tags, transcript words, notes...");

        HWND bIdx = CreateWindowW(L"BUTTON", L"Index Video Scenes", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            518, 43, 180, 32, hwnd, (HMENU)IDC_SC_INDEX, nullptr, nullptr);
        SendMessageW(bIdx, WM_SETFONT, (WPARAM)ctx->hBold, TRUE);

        ctx->hList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            18, 84, 680, 270, hwnd, (HMENU)IDC_SC_LIST, nullptr, nullptr);
        SendMessageW(ctx->hList, WM_SETFONT, (WPARAM)ctx->hFont, TRUE);

        ctx->hTagEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            18, 364, 320, 30, hwnd, (HMENU)IDC_SC_TAG_ED, nullptr, nullptr);
        SendMessageW(ctx->hTagEdit, WM_SETFONT, (WPARAM)ctx->hFont, TRUE);
        SendMessageW(ctx->hTagEdit, EM_SETLIMITTEXT, 40, 0);
        SendMessageW(ctx->hTagEdit, EM_SETCUEBANNER, TRUE, (LPARAM)L"Tag selected scene (1-40 chars, e.g. hero-shot)...");

        HWND bTag = CreateWindowW(L"BUTTON", L"Save Tag", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            348, 363, 105, 32, hwnd, (HMENU)IDC_SC_TAG_BT, nullptr, nullptr);
        HWND bJump = CreateWindowW(L"BUTTON", L"Jump to Frame", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            463, 363, 125, 32, hwnd, (HMENU)IDC_SC_JUMP, nullptr, nullptr);
        HWND bClose = CreateWindowW(L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            598, 363, 100, 32, hwnd, (HMENU)IDC_SC_CLOSE, nullptr, nullptr);
        SendMessageW(bTag, WM_SETFONT, (WPARAM)ctx->hFont, TRUE);
        SendMessageW(bJump, WM_SETFONT, (WPARAM)ctx->hBold, TRUE);
        SendMessageW(bClose, WM_SETFONT, (WPARAM)ctx->hFont, TRUE);

        ctx->hStatus = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE,
            18, 404, 680, 24, hwnd, (HMENU)IDC_SC_STATUS, nullptr, nullptr);
        SendMessageW(ctx->hStatus, WM_SETFONT, (WPARAM)ctx->hFont, TRUE);

        CSceneSearchDialog::LoadSeenJson(ctx->mediaPath, ctx->scenes);
        RebuildAllRows(ctx);
        ApplyFilter(ctx);
        SetFocus(ctx->hQuery);
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC hdc = (HDC)wParam;
        SetTextColor(hdc, RGB(236, 244, 255));
        SetBkColor(hdc, RGB(20, 24, 32));
        return (LRESULT)ctx->hBg;
    }
    case WM_ERASEBKGND: {
        HDC hdc = (HDC)wParam;
        RECT rc; GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, ctx->hBg);
        return 1;
    }
    case WM_COMMAND: {
        UINT id = LOWORD(wParam);
        UINT code = HIWORD(wParam);
        if (id == IDC_SC_QUERY && code == EN_CHANGE) {
            ApplyFilter(ctx);
        } else if (id == IDC_SC_INDEX) {
            RunVisualSceneIndex(ctx);
        } else if (id == IDC_SC_TAG_BT) {
            int sel = (int)SendMessageW(ctx->hList, LB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < (int)ctx->filteredRows.size() && ctx->filteredRows[sel].sceneIdx >= 0) {
                wchar_t tbuf[64] = {};
                GetWindowTextW(ctx->hTagEdit, tbuf, 41);
                int si = ctx->filteredRows[sel].sceneIdx;
                if (si < (int)ctx->scenes.size()) {
                    ctx->scenes[si].userTag = tbuf;
                    CSceneSearchDialog::SaveSeenJson(ctx->mediaPath, ctx->scenes);
                    RebuildAllRows(ctx);
                    ApplyFilter(ctx);
                }
            } else {
                SetWindowTextW(ctx->hStatus, L"Select a [SCENE ...] row first to attach a tag (saved to .seen.json).");
            }
        } else if (id == IDC_SC_JUMP || (id == IDC_SC_LIST && code == LBN_DBLCLK)) {
            int sel = (int)SendMessageW(ctx->hList, LB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < (int)ctx->filteredRows.size()) {
                ctx->jumped = true;
                ctx->jumpSec = ctx->filteredRows[sel].timeSec;
                DestroyWindow(hwnd);
            }
        } else if (id == IDC_SC_CLOSE) {
            DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (ctx) {
            if (ctx->hFont) DeleteObject(ctx->hFont);
            if (ctx->hBold) DeleteObject(ctx->hBold);
            if (ctx->hBg) DeleteObject(ctx->hBg);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

bool CSceneSearchDialog::LoadSeenJson(const std::wstring& mediaPath, std::vector<SceneMoment>& outMoments) {
    outMoments.clear();
    std::wstring jp = SeenJsonPath(mediaPath);
    if (jp.empty() || !std::filesystem::exists(jp)) return false;
    std::ifstream f(std::filesystem::path(jp), std::ios::binary);
    if (!f.is_open()) return false;

    std::string line;
    while (std::getline(f, line)) {
        size_t tp = line.find("\"timeSec\":");
        if (tp == std::string::npos) continue;
        SceneMoment m;
        m.timeSec = atof(line.c_str() + tp + 10);
        m.timecode = U8toWSc(ExtractJsonStrField(line, "timecode"));
        m.summary  = U8toWSc(ExtractJsonStrField(line, "summary"));
        m.userTag  = U8toWSc(ExtractJsonStrField(line, "tag"));
        outMoments.push_back(std::move(m));
    }
    return !outMoments.empty();
}

bool CSceneSearchDialog::SaveSeenJson(const std::wstring& mediaPath, const std::vector<SceneMoment>& moments) {
    std::wstring jp = SeenJsonPath(mediaPath);
    if (jp.empty()) return false;
    std::ofstream f(std::filesystem::path(jp), std::ios::binary | std::ios::trunc);
    if (!f.is_open()) return false;

    f << "{\r\n  \"version\": 1,\r\n  \"scenes\": [\r\n";
    for (size_t i = 0; i < moments.size(); ++i) {
        f << "    {\"timeSec\": " << moments[i].timeSec
          << ", \"timecode\": \"" << JsonEscSc(WtoU8Sc(moments[i].timecode))
          << "\", \"summary\": \"" << JsonEscSc(WtoU8Sc(moments[i].summary))
          << "\", \"tag\": \"" << JsonEscSc(WtoU8Sc(moments[i].userTag)) << "\"}"
          << (i + 1 < moments.size() ? "," : "") << "\r\n";
    }
    f << "  ]\r\n}\r\n";
    f.close();
    return true;
}

bool CSceneSearchDialog::Show(HWND hwndParent, CPlayerEngine* engine, const std::wstring& mediaPath, double& outJumpSec) {
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = SceneSearchWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = SZ_SCENE_CLASS;
    RegisterClassExW(&wc);

    SceneCtx ctx;
    ctx.engine = engine;
    ctx.mediaPath = mediaPath;

    int W = 732, H = 480;
    RECT rcP = {};
    if (hwndParent) GetWindowRect(hwndParent, &rcP);
    int x = hwndParent ? (rcP.left + (rcP.right - rcP.left - W) / 2) : CW_USEDEFAULT;
    int y = hwndParent ? (rcP.top + (rcP.bottom - rcP.top - H) / 2) : CW_USEDEFAULT;

    HWND hDlg = CreateWindowExW(WS_EX_DLGMODALFRAME, SZ_SCENE_CLASS,
        L"Ask StarPlayer — Scene Search & Seen Index",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, W, H, hwndParent, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (!hDlg) return false;

    if (hwndParent) EnableWindow(hwndParent, FALSE);
    MSG msg;
    while (IsWindow(hDlg) && GetMessageW(&msg, nullptr, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            DestroyWindow(hDlg);
            break;
        }
        if (!IsDialogMessageW(hDlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (hwndParent) {
        EnableWindow(hwndParent, TRUE);
        SetForegroundWindow(hwndParent);
    }
    if (ctx.jumped) {
        outJumpSec = ctx.jumpSec;
        return true;
    }
    return false;
}
