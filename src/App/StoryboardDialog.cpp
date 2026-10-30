#include "StoryboardDialog.h"
#include "../resource.h"
#include <commctrl.h>
#include <commdlg.h>
#include <gdiplus.h>
#include <filesystem>
#include <sstream>
#include <iomanip>

static const wchar_t* SZ_STORYBOARD_CLASS = L"StarPlayerStoryboardViewerClass";

static int GetGdiplusEncoderClsid(const WCHAR* format, CLSID* pClsid) {
    UINT num = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    if (size == 0) return -1;
    Gdiplus::ImageCodecInfo* pImageCodecInfo = (Gdiplus::ImageCodecInfo*)(malloc(size));
    if (!pImageCodecInfo) return -1;
    Gdiplus::GetImageEncoders(num, size, pImageCodecInfo);
    for (UINT j = 0; j < num; ++j) {
        if (wcscmp(pImageCodecInfo[j].MimeType, format) == 0) {
            *pClsid = pImageCodecInfo[j].Clsid;
            free(pImageCodecInfo);
            return j;
        }
    }
    free(pImageCodecInfo);
    return -1;
}

struct StoryboardItem {
    int index;
    double ratio;
    double timestampSec;
    RECT rcCell;
    HBITMAP hBitmap;
};

struct StoryboardDlgData {
    HWND hwnd;
    HWND hParent;
    CPlayerEngine* pEngine;
    std::wstring filePath;
    int rows;
    int cols;
    int cellW;
    int cellH;
    int margin;
    int pad;
    int bannerH;
    int footerH;
    int totalW;
    int totalH;
    int hoveredIdx;
    std::vector<StoryboardItem> items;
    HFONT hTitleFont;
    HFONT hInfoFont;
    HFONT hTagFont;
    HFONT hBtnFont;
    HWND hSaveBtn;
    HWND hCopyBtn;
    HWND hCloseBtn;
    HBITMAP hFullCanvasBmp;
};

static void RenderFullCanvas(StoryboardDlgData* pData) {
    if (!pData || !pData->pEngine) return;

    if (pData->hFullCanvasBmp) {
        DeleteObject(pData->hFullCanvasBmp);
        pData->hFullCanvasBmp = NULL;
    }

    HDC hdcScreen = GetDC(NULL);
    HDC hdcMem = CreateCompatibleDC(hdcScreen);

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = pData->totalW;
    bmi.bmiHeader.biHeight = -(pData->totalH - pData->footerH); // full storyboard image without bottom button bar
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* pBits = nullptr;
    pData->hFullCanvasBmp = CreateDIBSection(hdcMem, &bmi, DIB_RGB_COLORS, &pBits, NULL, 0);
    HGDIOBJ oldBmp = SelectObject(hdcMem, pData->hFullCanvasBmp);

    int canvasH = pData->totalH - pData->footerH;
    RECT rcCanvas = { 0, 0, pData->totalW, canvasH };
    HBRUSH hBg = CreateSolidBrush(RGB(14, 16, 22));
    FillRect(hdcMem, &rcCanvas, hBg);
    DeleteObject(hBg);

    // Banner
    RECT rcBanner = { pData->pad, pData->pad, pData->totalW - pData->pad, pData->pad + pData->bannerH - 10 };
    HBRUSH hBannerBg = CreateSolidBrush(RGB(22, 28, 40));
    HPEN hBannerBorder = CreatePen(PS_SOLID, 1, RGB(35, 75, 120));
    SelectObject(hdcMem, hBannerBg);
    SelectObject(hdcMem, hBannerBorder);
    RoundRect(hdcMem, rcBanner.left, rcBanner.top, rcBanner.right, rcBanner.bottom, 8, 8);
    DeleteObject(hBannerBg);
    DeleteObject(hBannerBorder);

    SetBkMode(hdcMem, TRANSPARENT);
    std::wstring fn = L"Video File";
    uint64_t fileSize = 0;
    try {
        std::filesystem::path p(pData->filePath);
        fn = p.filename().wstring();
        if (std::filesystem::exists(p)) fileSize = std::filesystem::file_size(p);
    } catch (...) {}

    SelectObject(hdcMem, pData->hTitleFont);
    SetTextColor(hdcMem, RGB(0, 220, 255));
    RECT rcTitle = { rcBanner.left + 16, rcBanner.top + 10, rcBanner.right - 16, rcBanner.top + 36 };
    DrawTextW(hdcMem, fn.c_str(), -1, &rcTitle, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

    MediaStats st = pData->pEngine->GetStats();
    double sizeMb = (double)fileSize / (1024.0 * 1024.0);
    int totSec = (int)pData->pEngine->GetDuration();
    wchar_t metaBuf[256];
    swprintf_s(metaBuf,
        L"Duration: %02d:%02d:%02d | Resolution: %dx%d (%.2f fps) | Size: %.1f MB | Codec: %s / %s | Bitrate: %lld kbps",
        totSec / 3600, (totSec % 3600) / 60, totSec % 60,
        st.width, st.height, st.fps, sizeMb,
        st.videoCodec.c_str(), st.audioCodec.c_str(), st.bitrate / 1000);

    SelectObject(hdcMem, pData->hInfoFont);
    SetTextColor(hdcMem, RGB(180, 205, 230));
    RECT rcMeta = { rcBanner.left + 16, rcBanner.top + 42, rcBanner.right - 16, rcBanner.bottom - 8 };
    DrawTextW(hdcMem, metaBuf, -1, &rcMeta, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

    // Cells
    HDC hdcCell = CreateCompatibleDC(hdcScreen);
    for (const auto& item : pData->items) {
        if (item.hBitmap) {
            HGDIOBJ oldCellBmp = SelectObject(hdcCell, item.hBitmap);
            BitBlt(hdcMem, item.rcCell.left, item.rcCell.top, pData->cellW, pData->cellH, hdcCell, 0, 0, SRCCOPY);
            SelectObject(hdcCell, oldCellBmp);
        } else {
            HBRUSH hEmpty = CreateSolidBrush(RGB(20, 24, 32));
            FillRect(hdcMem, &item.rcCell, hEmpty);
            DeleteObject(hEmpty);
        }

        // Cell border
        HPEN hCellPen = CreatePen(PS_SOLID, 1, RGB(45, 55, 75));
        HGDIOBJ oldP = SelectObject(hdcMem, hCellPen);
        HGDIOBJ oldB = SelectObject(hdcMem, GetStockObject(NULL_BRUSH));
        Rectangle(hdcMem, item.rcCell.left, item.rcCell.top, item.rcCell.right, item.rcCell.bottom);
        SelectObject(hdcMem, oldP);
        SelectObject(hdcMem, oldB);
        DeleteObject(hCellPen);

        // Timecode badge
        int cTot = (int)item.timestampSec;
        wchar_t tb[32];
        swprintf_s(tb, L"%02d:%02d:%02d", cTot / 3600, (cTot % 3600) / 60, cTot % 60);

        SelectObject(hdcMem, pData->hTagFont);
        RECT rcTagCalc = { 0, 0, 0, 0 };
        DrawTextW(hdcMem, tb, -1, &rcTagCalc, DT_CALCRECT);
        int tagW = (rcTagCalc.right - rcTagCalc.left) + 8;
        int tagH = (rcTagCalc.bottom - rcTagCalc.top) + 4;
        RECT rcTag = { item.rcCell.right - tagW - 4, item.rcCell.bottom - tagH - 4, item.rcCell.right - 4, item.rcCell.bottom - 4 };

        HBRUSH hTagBg = CreateSolidBrush(RGB(0, 0, 0));
        FillRect(hdcMem, &rcTag, hTagBg);
        DeleteObject(hTagBg);

        SetTextColor(hdcMem, RGB(255, 255, 255));
        DrawTextW(hdcMem, tb, -1, &rcTag, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }
    DeleteDC(hdcCell);

    SelectObject(hdcMem, oldBmp);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);
}

static void SaveStoryboardImage(StoryboardDlgData* pData) {
    if (!pData || !pData->hFullCanvasBmp) return;

    std::wstring savePath;
    try {
        std::filesystem::path orig(pData->filePath);
        savePath = (orig.parent_path() / (orig.stem().wstring() + L"_storyboard.png")).wstring();
    } catch (...) {
        savePath = L"storyboard.png";
    }

    OPENFILENAMEW ofn = {};
    wchar_t szFile[MAX_PATH];
    wcsncpy_s(szFile, savePath.c_str(), MAX_PATH - 1);
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = pData->hwnd;
    ofn.lpstrFilter = L"PNG Image (*.png)\0*.png\0JPEG Image (*.jpg)\0*.jpg\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    ofn.lpstrDefExt = L"png";

    if (GetSaveFileNameW(&ofn)) {
        ULONG_PTR token = 0;
        Gdiplus::GdiplusStartupInput gsi;
        Gdiplus::GdiplusStartup(&token, &gsi, NULL);
        {
            Gdiplus::Bitmap gdiBmp(pData->hFullCanvasBmp, NULL);
            CLSID clsid;
            if (GetGdiplusEncoderClsid(L"image/png", &clsid) >= 0) {
                gdiBmp.Save(szFile, &clsid, NULL);
            }
        }
        Gdiplus::GdiplusShutdown(token);
        MessageBoxW(pData->hwnd, L"Storyboard contact sheet saved successfully!", L"StarPlayer Storyboard", MB_OK | MB_ICONINFORMATION);
    }
}

static void CopyStoryboardImage(StoryboardDlgData* pData) {
    if (!pData || !pData->hFullCanvasBmp) return;

    if (OpenClipboard(pData->hwnd)) {
        EmptyClipboard();
        HDC hdcScreen = GetDC(NULL);
        BITMAP bm;
        GetObject(pData->hFullCanvasBmp, sizeof(bm), &bm);
        BITMAPINFOHEADER biHeader = {};
        biHeader.biSize = sizeof(BITMAPINFOHEADER);
        biHeader.biWidth = bm.bmWidth;
        biHeader.biHeight = bm.bmHeight;
        biHeader.biPlanes = 1;
        biHeader.biBitCount = 32;
        biHeader.biCompression = BI_RGB;

        DWORD dwLen = biHeader.biSize + bm.bmWidth * bm.bmHeight * 4;
        HGLOBAL hDIB = GlobalAlloc(GHND, dwLen);
        if (hDIB) {
            char* lpDIB = (char*)GlobalLock(hDIB);
            memcpy(lpDIB, &biHeader, sizeof(biHeader));
            GetDIBits(hdcScreen, pData->hFullCanvasBmp, 0, bm.bmHeight, lpDIB + sizeof(biHeader), (BITMAPINFO*)&biHeader, DIB_RGB_COLORS);
            GlobalUnlock(hDIB);
            SetClipboardData(CF_DIB, hDIB);
        }
        ReleaseDC(NULL, hdcScreen);
        CloseClipboard();
        MessageBoxW(pData->hwnd, L"Storyboard copied to clipboard! You can now paste (Ctrl+V) anywhere.", L"StarPlayer Storyboard", MB_OK | MB_ICONINFORMATION);
    }
}

static LRESULT CALLBACK StoryboardWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    StoryboardDlgData* pData = (StoryboardDlgData*)GetWindowLongPtr(hwnd, GWLP_USERDATA);

    switch (uMsg) {
    case WM_CREATE: {
        CREATESTRUCT* cs = (CREATESTRUCT*)lParam;
        pData = (StoryboardDlgData*)cs->lpCreateParams;
        pData->hwnd = hwnd;
        SetWindowLongPtr(hwnd, GWLP_USERDATA, (LONG_PTR)pData);

        // Center on parent
        RECT rcParent;
        GetWindowRect(cs->hwndParent ? cs->hwndParent : GetDesktopWindow(), &rcParent);
        int pw = rcParent.right - rcParent.left;
        int ph = rcParent.bottom - rcParent.top;
        int dx = rcParent.left + (pw - pData->totalW) / 2;
        int dy = rcParent.top + (ph - pData->totalH) / 2;
        if (dx < 10) dx = 10;
        if (dy < 10) dy = 10;
        SetWindowPos(hwnd, NULL, dx, dy, pData->totalW, pData->totalH, SWP_NOZORDER);

        // Bottom toolbar buttons
        int btnY = pData->totalH - pData->footerH + 12;
        pData->hSaveBtn = CreateWindowExW(
            0, L"BUTTON", L"💾 Save Image...",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            pData->pad, btnY, 150, 32,
            hwnd, (HMENU)1001, cs->hInstance, nullptr);

        pData->hCopyBtn = CreateWindowExW(
            0, L"BUTTON", L"📋 Copy Image",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            pData->pad + 160, btnY, 140, 32,
            hwnd, (HMENU)1002, cs->hInstance, nullptr);

        pData->hCloseBtn = CreateWindowExW(
            0, L"BUTTON", L"Close",
            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            pData->totalW - pData->pad - 120, btnY, 120, 32,
            hwnd, (HMENU)1003, cs->hInstance, nullptr);

        SendMessage(pData->hSaveBtn, WM_SETFONT, (WPARAM)pData->hBtnFont, TRUE);
        SendMessage(pData->hCopyBtn, WM_SETFONT, (WPARAM)pData->hBtnFont, TRUE);
        SendMessage(pData->hCloseBtn, WM_SETFONT, (WPARAM)pData->hBtnFont, TRUE);

        RenderFullCanvas(pData);
        return 0;
    }

    case WM_MOUSEMOVE: {
        if (!pData) break;
        POINT pt = { LOWORD(lParam), HIWORD(lParam) };
        int newHovered = -1;
        for (const auto& item : pData->items) {
            if (PtInRect(&item.rcCell, pt)) {
                newHovered = item.index;
                break;
            }
        }
        if (newHovered != pData->hoveredIdx) {
            pData->hoveredIdx = newHovered;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        break;
    }

    case WM_LBUTTONDOWN: {
        if (!pData) break;
        POINT pt = { LOWORD(lParam), HIWORD(lParam) };
        for (const auto& item : pData->items) {
            if (PtInRect(&item.rcCell, pt)) {
                // Real-time interactive seeking!
                if (pData->pEngine) {
                    pData->pEngine->Seek(item.ratio);
                }
                if (pData->hParent) {
                    PostMessageW(pData->hParent, WM_USER + 101, 0, (LPARAM)(item.ratio * 10000.0));
                }
                InvalidateRect(hwnd, NULL, FALSE);
                break;
            }
        }
        break;
    }

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == 1001) {
            SaveStoryboardImage(pData);
            return 0;
        } else if (id == 1002) {
            CopyStoryboardImage(pData);
            return 0;
        } else if (id == 1003 || id == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rcClient;
        GetClientRect(hwnd, &rcClient);

        // Double buffer
        HDC hdcMem = CreateCompatibleDC(hdc);
        HBITMAP hMemBmp = CreateCompatibleBitmap(hdc, rcClient.right, rcClient.bottom);
        HGDIOBJ oldMemBmp = SelectObject(hdcMem, hMemBmp);

        // Background
        HBRUSH hBg = CreateSolidBrush(RGB(14, 16, 22));
        FillRect(hdcMem, &rcClient, hBg);
        DeleteObject(hBg);

        // Blit full rendered canvas if available
        if (pData && pData->hFullCanvasBmp) {
            HDC hdcCanvas = CreateCompatibleDC(hdc);
            HGDIOBJ oldC = SelectObject(hdcCanvas, pData->hFullCanvasBmp);
            BitBlt(hdcMem, 0, 0, pData->totalW, pData->totalH - pData->footerH, hdcCanvas, 0, 0, SRCCOPY);
            SelectObject(hdcCanvas, oldC);
            DeleteDC(hdcCanvas);
        }

        // Draw Interactive Hover Highlight on the cell
        if (pData && pData->hoveredIdx >= 0 && pData->hoveredIdx < (int)pData->items.size()) {
            const auto& item = pData->items[pData->hoveredIdx];
            HPEN hHoverPen = CreatePen(PS_SOLID, 3, RGB(0, 220, 255));
            HGDIOBJ oldPen = SelectObject(hdcMem, hHoverPen);
            HGDIOBJ oldBrush = SelectObject(hdcMem, GetStockObject(NULL_BRUSH));
            Rectangle(hdcMem, item.rcCell.left - 1, item.rcCell.top - 1, item.rcCell.right + 1, item.rcCell.bottom + 1);
            SelectObject(hdcMem, oldPen);
            SelectObject(hdcMem, oldBrush);
            DeleteObject(hHoverPen);

            // Subtitle hint on hover
            RECT rcHint = { pData->pad + 320, pData->totalH - pData->footerH + 18, pData->totalW - pData->pad - 130, pData->totalH - 8 };
            SetBkMode(hdcMem, TRANSPARENT);
            SetTextColor(hdcMem, RGB(0, 230, 255));
            SelectObject(hdcMem, pData->hInfoFont);
            wchar_t hintBuf[128];
            int cTot = (int)item.timestampSec;
            swprintf_s(hintBuf, L"👉 Click to jump player to scene %d (%02d:%02d:%02d)",
                item.index + 1, cTot / 3600, (cTot % 3600) / 60, cTot % 60);
            DrawTextW(hdcMem, hintBuf, -1, &rcHint, DT_SINGLELINE | DT_LEFT | DT_VCENTER);
        } else if (pData) {
            RECT rcHint = { pData->pad + 320, pData->totalH - pData->footerH + 18, pData->totalW - pData->pad - 130, pData->totalH - 8 };
            SetBkMode(hdcMem, TRANSPARENT);
            SetTextColor(hdcMem, RGB(140, 160, 185));
            SelectObject(hdcMem, pData->hInfoFont);
            DrawTextW(hdcMem, L"💡 Tip: Click any scene above to immediately seek player in real time!", -1, &rcHint, DT_SINGLELINE | DT_LEFT | DT_VCENTER);
        }

        BitBlt(hdc, 0, 0, rcClient.right, rcClient.bottom, hdcMem, 0, 0, SRCCOPY);
        SelectObject(hdcMem, oldMemBmp);
        DeleteObject(hMemBmp);
        DeleteDC(hdcMem);

        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_KEYDOWN: {
        if (wParam == VK_ESCAPE) {
            DestroyWindow(hwnd);
            return 0;
        } else if (wParam == 'C' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            CopyStoryboardImage(pData);
            return 0;
        } else if (wParam == 'S' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            SaveStoryboardImage(pData);
            return 0;
        }
        break;
    }

    case WM_CTLCOLORBTN:
    case WM_CTLCOLORSTATIC: {
        HDC hdcStatic = (HDC)wParam;
        SetTextColor(hdcStatic, RGB(220, 230, 245));
        SetBkColor(hdcStatic, RGB(14, 16, 22));
        static HBRUSH s_hbrDark = CreateSolidBrush(RGB(14, 16, 22));
        return (INT_PTR)s_hbrDark;
    }

    case WM_DESTROY: {
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

void CStoryboardDialog::Show(HWND hParent, CPlayerEngine* pEngine, const std::wstring& filePath) {
    if (!pEngine || filePath.empty() || pEngine->GetDuration() <= 0.0) {
        MessageBoxW(hParent, L"No active video loaded to generate a storyboard.", L"StarPlayer", MB_OK | MB_ICONWARNING);
        return;
    }

    static bool s_registered = false;
    HINSTANCE hInst = GetModuleHandle(NULL);
    if (!s_registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = StoryboardWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        wc.lpszClassName = SZ_STORYBOARD_CLASS;
        RegisterClassExW(&wc);
        s_registered = true;
    }

    StoryboardDlgData data = {};
    data.hParent = hParent;
    data.pEngine = pEngine;
    data.filePath = filePath;
    data.rows = 4;
    data.cols = 4;
    data.cellW = 280;
    data.cellH = 158;
    data.margin = 8;
    data.pad = 16;
    data.bannerH = 80;
    data.footerH = 55;
    data.hoveredIdx = -1;

    MediaStats stats = pEngine->GetStats();
    if (stats.width > 0 && stats.height > 0) {
        data.cellH = (int)(data.cellW * (double)stats.height / (double)stats.width);
        if (data.cellH < 110) data.cellH = 110;
        if (data.cellH > 200) data.cellH = 200;
    }

    data.totalW = data.pad * 2 + data.cols * data.cellW + (data.cols - 1) * data.margin;
    data.totalH = data.pad * 2 + data.bannerH + data.rows * data.cellH + (data.rows - 1) * data.margin + data.footerH;

    data.hTitleFont = CreateFontW(-17, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    data.hInfoFont = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    data.hTagFont = CreateFontW(-11, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    data.hBtnFont = CreateFontW(-12, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    // Extract thumbnails synchronously into items
    int totalCells = data.rows * data.cols;
    int startY = data.pad + data.bannerH;
    double duration = pEngine->GetDuration();

    HDC hdcScreen = GetDC(NULL);
    for (int r = 0; r < data.rows; ++r) {
        for (int c = 0; c < data.cols; ++c) {
            int idx = r * data.cols + c;
            double ratio = (double)(idx + 1) / (double)(totalCells + 1);
            int cx = data.pad + c * (data.cellW + data.margin);
            int cy = startY + r * (data.cellH + data.margin);

            StoryboardItem item = {};
            item.index = idx;
            item.ratio = ratio;
            item.timestampSec = ratio * duration;
            item.rcCell = { cx, cy, cx + data.cellW, cy + data.cellH };

            std::vector<uint8_t> bgra;
            if (pEngine->ExtractThumbnailAtRatio(ratio, data.cellW, data.cellH, bgra) && !bgra.empty()) {
                BITMAPINFO cellBmi = {};
                cellBmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                cellBmi.bmiHeader.biWidth = data.cellW;
                cellBmi.bmiHeader.biHeight = -data.cellH;
                cellBmi.bmiHeader.biPlanes = 1;
                cellBmi.bmiHeader.biBitCount = 32;
                cellBmi.bmiHeader.biCompression = BI_RGB;

                void* pBits = nullptr;
                HBITMAP hBmp = CreateDIBSection(hdcScreen, &cellBmi, DIB_RGB_COLORS, &pBits, NULL, 0);
                if (hBmp && pBits) {
                    memcpy(pBits, bgra.data(), data.cellW * data.cellH * 4);
                    item.hBitmap = hBmp;
                }
            }
            data.items.push_back(item);
        }
    }
    ReleaseDC(NULL, hdcScreen);

    HWND hDlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_TOPMOST,
        SZ_STORYBOARD_CLASS,
        L"StarPlayer — Real-Time Interactive Storyboard Viewer",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, data.totalW, data.totalH,
        hParent, NULL, hInst, &data);

    if (!hDlg) return;

    EnableWindow(hParent, FALSE);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0)) {
        if (!IsDialogMessageW(hDlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!IsWindow(hDlg)) break;
    }

    EnableWindow(hParent, TRUE);
    SetForegroundWindow(hParent);

    // Cleanup resources
    for (auto& item : data.items) {
        if (item.hBitmap) DeleteObject(item.hBitmap);
    }
    if (data.hFullCanvasBmp) DeleteObject(data.hFullCanvasBmp);
    if (data.hTitleFont) DeleteObject(data.hTitleFont);
    if (data.hInfoFont) DeleteObject(data.hInfoFont);
    if (data.hTagFont) DeleteObject(data.hTagFont);
    if (data.hBtnFont) DeleteObject(data.hBtnFont);
}
