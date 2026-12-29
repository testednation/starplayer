#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include "FontSystem.h"
#include <mutex>
#include <string>

namespace StarFont {

namespace {

struct FontProbeCtx {
    bool found = false;
};

static int CALLBACK EnumFontCheckProc(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM lParam) {
    auto* ctx = reinterpret_cast<FontProbeCtx*>(lParam);
    if (ctx) ctx->found = true;
    return 0; // stop after first match
}

static bool IsFontInstalled(HDC hdc, const wchar_t* faceName) {
    if (!hdc || !faceName || !*faceName) return false;
    LOGFONTW lf = {};
    lf.lfCharSet = DEFAULT_CHARSET;
    wcsncpy_s(lf.lfFaceName, LF_FACESIZE, faceName, _TRUNCATE);
    FontProbeCtx ctx;
    EnumFontFamiliesExW(hdc, &lf, EnumFontCheckProc, reinterpret_cast<LPARAM>(&ctx), 0);
    return ctx.found;
}

static std::wstring g_uiText;
static std::wstring g_uiDisplay;
static std::wstring g_mono;
static std::once_flag g_initOnce;

static void InitFontsOnce() {
    HDC hdc = GetDC(nullptr);
    auto pickFirst = [&](const wchar_t* const* list, size_t count, const wchar_t* fallback) -> std::wstring {
        if (hdc) {
            for (size_t i = 0; i < count; ++i) {
                if (IsFontInstalled(hdc, list[i])) return list[i];
            }
        }
        return fallback;
    };

    static const wchar_t* kUiTextCandidates[] = {
        L"Segoe UI Variable Text",
        L"Inter",
        L"Segoe UI",
        L"SF Pro Text",
        L"IBM Plex Sans",
        L"Liberation Sans",
        L"DejaVu Sans",
        L"Arial"
    };
    static const wchar_t* kUiDisplayCandidates[] = {
        L"Segoe UI Variable Display",
        L"Inter",
        L"Segoe UI",
        L"SF Pro Display",
        L"IBM Plex Sans",
        L"Liberation Sans",
        L"DejaVu Sans",
        L"Arial"
    };
    static const wchar_t* kMonoCandidates[] = {
        L"Cascadia Mono",
        L"JetBrains Mono",
        L"Consolas",
        L"IBM Plex Mono",
        L"Liberation Mono",
        L"DejaVu Sans Mono",
        L"Courier New"
    };

    g_uiText    = pickFirst(kUiTextCandidates,    sizeof(kUiTextCandidates) / sizeof(kUiTextCandidates[0]),       L"Segoe UI");
    g_uiDisplay = pickFirst(kUiDisplayCandidates, sizeof(kUiDisplayCandidates) / sizeof(kUiDisplayCandidates[0]), g_uiText.c_str());
    g_mono      = pickFirst(kMonoCandidates,      sizeof(kMonoCandidates) / sizeof(kMonoCandidates[0]),           L"Consolas");

    if (hdc) ReleaseDC(nullptr, hdc);
}

} // namespace

const wchar_t* UiTextName() {
    std::call_once(g_initOnce, InitFontsOnce);
    return g_uiText.c_str();
}

const wchar_t* UiDisplayName() {
    std::call_once(g_initOnce, InitFontsOnce);
    return g_uiDisplay.c_str();
}

const wchar_t* MonoName() {
    std::call_once(g_initOnce, InitFontsOnce);
    return g_mono.c_str();
}

HFONT MakeUi(int pixelHeight, int weight, bool italic) {
    int h = (pixelHeight < 0) ? pixelHeight : -pixelHeight;
    return CreateFontW(
        h, 0, 0, 0, weight, italic ? TRUE : FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, UiTextName());
}

HFONT MakeDisplay(int pixelHeight, int weight) {
    int h = (pixelHeight < 0) ? pixelHeight : -pixelHeight;
    return CreateFontW(
        h, 0, 0, 0, weight, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, UiDisplayName());
}

HFONT MakeMono(int pixelHeight, int weight) {
    int h = (pixelHeight < 0) ? pixelHeight : -pixelHeight;
    return CreateFontW(
        h, 0, 0, 0, weight, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, MonoName());
}

} // namespace StarFont
