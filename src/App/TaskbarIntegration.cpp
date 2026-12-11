#include "TaskbarIntegration.h"
#include <commctrl.h>
#include <algorithm>
#include <cstdint>

CTaskbarIntegration::CTaskbarIntegration() {}

CTaskbarIntegration::~CTaskbarIntegration() {
    Cleanup();
}

void CTaskbarIntegration::Init(HWND hwnd) {
    m_hwnd = hwnd;
    m_wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarButtonCreated");
    // Allow TaskbarButtonCreated even if elevated (loaded dynamically for Windows XP SP3 compatibility)
    typedef BOOL (WINAPI *PFN_ChangeWindowMessageFilterEx)(HWND, UINT, DWORD, PCHANGEFILTERSTRUCT);
    HMODULE hUser = GetModuleHandleW(L"user32.dll");
    if (hUser) {
        auto pfn = reinterpret_cast<PFN_ChangeWindowMessageFilterEx>(
            GetProcAddress(hUser, "ChangeWindowMessageFilterEx"));
        if (pfn) pfn(hwnd, m_wmTaskbarCreated, 1 /* MSGFLT_ALLOW */, nullptr);
    }
    OnTaskbarCreated();
}

HICON CTaskbarIntegration::CreateGlyphIcon(int kind) {
    const int sz = 24;
    BITMAPV5HEADER bi = {};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = sz;
    bi.bV5Height = -sz;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* pBits = nullptr;
    HDC hdcScreen = GetDC(nullptr);
    HBITMAP hColor = CreateDIBSection(hdcScreen, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &pBits, nullptr, 0);
    HDC memDC = CreateCompatibleDC(hdcScreen);
    ReleaseDC(nullptr, hdcScreen);
    if (!hColor || !memDC) {
        if (hColor) DeleteObject(hColor);
        if (memDC) DeleteDC(memDC);
        return nullptr;
    }

    HGDIOBJ oldBmp = SelectObject(memDC, hColor);
    ZeroMemory(pBits, sz * sz * 4);

    // Draw crisp white media glyph
    HBRUSH hWhite = CreateSolidBrush(RGB(255, 255, 255));
    HPEN hNull = (HPEN)GetStockObject(NULL_PEN);
    HGDIOBJ oldB = SelectObject(memDC, hWhite);
    HGDIOBJ oldP = SelectObject(memDC, hNull);

    if (kind == 0) { // Previous: |<
        RECT bar = { 4, 5, 7, 19 };
        FillRect(memDC, &bar, hWhite);
        POINT tri[3] = { { 19, 5 }, { 19, 19 }, { 8, 12 } };
        Polygon(memDC, tri, 3);
    } else if (kind == 1) { // Play: >
        POINT tri[3] = { { 7, 4 }, { 7, 20 }, { 20, 12 } };
        Polygon(memDC, tri, 3);
    } else if (kind == 2) { // Pause: ||
        RECT b1 = { 6, 5, 10, 19 };
        RECT b2 = { 14, 5, 18, 19 };
        FillRect(memDC, &b1, hWhite);
        FillRect(memDC, &b2, hWhite);
    } else { // Next: >|
        POINT tri[3] = { { 5, 5 }, { 5, 19 }, { 16, 12 } };
        Polygon(memDC, tri, 3);
        RECT bar = { 17, 5, 20, 19 };
        FillRect(memDC, &bar, hWhite);
    }

    SelectObject(memDC, oldB);
    SelectObject(memDC, oldP);
    DeleteObject(hWhite);
    SelectObject(memDC, oldBmp);
    DeleteDC(memDC);

    // Fix GDI zero-alpha on drawn pixels
    uint32_t* px = reinterpret_cast<uint32_t*>(pBits);
    for (int i = 0; i < sz * sz; ++i) {
        if ((px[i] & 0x00FFFFFF) != 0) {
            px[i] |= 0xFF000000;
        }
    }

    HBITMAP hMask = CreateBitmap(sz, sz, 1, 1, nullptr);
    ICONINFO ii = {};
    ii.fIcon = TRUE;
    ii.hbmMask = hMask;
    ii.hbmColor = hColor;
    HICON hIcon = CreateIconIndirect(&ii);
    DeleteObject(hMask);
    DeleteObject(hColor);
    return hIcon;
}

void CTaskbarIntegration::BuildImageList() {
    if (m_hImgList) {
        ImageList_Destroy(m_hImgList);
        m_hImgList = nullptr;
    }
    m_hImgList = ImageList_Create(24, 24, ILC_COLOR32 | ILC_MASK, 4, 1);
    if (!m_hImgList) return;
    for (int i = 0; i < 4; ++i) {
        HICON hIc = CreateGlyphIcon(i);
        if (hIc) {
            ImageList_AddIcon(m_hImgList, hIc);
            DestroyIcon(hIc);
        }
    }
}

void CTaskbarIntegration::OnTaskbarCreated() {
    if (!m_hwnd) return;
    m_taskbar.Reset();
    m_buttonsAdded = false;

    HRESULT hr = CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_taskbar));
    if (FAILED(hr) || !m_taskbar) return;
    if (FAILED(m_taskbar->HrInit())) {
        m_taskbar.Reset();
        return;
    }

    BuildImageList();
    if (m_hImgList) {
        m_taskbar->ThumbBarSetImageList(m_hwnd, m_hImgList);
    }

    THUMBBUTTON btns[3] = {};
    btns[0].dwMask = THB_BITMAP | THB_TOOLTIP | THB_FLAGS;
    btns[0].iId = THUMB_BTN_PREV;
    btns[0].iBitmap = 0;
    wcscpy_s(btns[0].szTip, L"Previous Track");
    btns[0].dwFlags = THBF_ENABLED;

    btns[1].dwMask = THB_BITMAP | THB_TOOLTIP | THB_FLAGS;
    btns[1].iId = THUMB_BTN_PLAY;
    btns[1].iBitmap = m_lastPlaying ? 2 : 1;
    wcscpy_s(btns[1].szTip, m_lastPlaying ? L"Pause" : L"Play");
    btns[1].dwFlags = THBF_ENABLED;

    btns[2].dwMask = THB_BITMAP | THB_TOOLTIP | THB_FLAGS;
    btns[2].iId = THUMB_BTN_NEXT;
    btns[2].iBitmap = 3;
    wcscpy_s(btns[2].szTip, L"Next Track");
    btns[2].dwFlags = THBF_ENABLED;

    if (SUCCEEDED(m_taskbar->ThumbBarAddButtons(m_hwnd, 3, btns))) {
        m_buttonsAdded = true;
    }
}

void CTaskbarIntegration::UpdatePlaybackState(bool isPlaying, bool isLoading, double currentSec, double durationSec) {
    if (!m_taskbar || !m_hwnd) return;

    if (isLoading) {
        m_taskbar->SetProgressState(m_hwnd, TBPF_INDETERMINATE);
    } else if (durationSec > 0.1) {
        ULONGLONG total = (ULONGLONG)(durationSec * 1000.0);
        ULONGLONG done = (ULONGLONG)((std::max)(0.0, (std::min)(durationSec, currentSec)) * 1000.0);
        m_taskbar->SetProgressState(m_hwnd, isPlaying ? TBPF_NORMAL : TBPF_PAUSED);
        m_taskbar->SetProgressValue(m_hwnd, done, total);
    } else {
        m_taskbar->SetProgressState(m_hwnd, TBPF_NOPROGRESS);
    }

    if (m_buttonsAdded && isPlaying != m_lastPlaying) {
        m_lastPlaying = isPlaying;
        THUMBBUTTON btn = {};
        btn.dwMask = THB_BITMAP | THB_TOOLTIP;
        btn.iId = THUMB_BTN_PLAY;
        btn.iBitmap = isPlaying ? 2 : 1;
        wcscpy_s(btn.szTip, isPlaying ? L"Pause" : L"Play");
        m_taskbar->ThumbBarUpdateButtons(m_hwnd, 1, &btn);
    }
}

void CTaskbarIntegration::Cleanup() {
    if (m_taskbar && m_hwnd) {
        m_taskbar->SetProgressState(m_hwnd, TBPF_NOPROGRESS);
    }
    m_taskbar.Reset();
    if (m_hImgList) {
        ImageList_Destroy(m_hImgList);
        m_hImgList = nullptr;
    }
    m_buttonsAdded = false;
}
