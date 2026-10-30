#pragma once
#include "Common.h"
#include "PlayerEngine.h"
#include "UIOverlay.h"

class CStarPlayerPreviewHandler : public IPreviewHandler,
                                  public IOleWindow,
                                  public IInitializeWithFile,
                                  public IInitializeWithItem,
                                  public IInitializeWithStream,
                                  public IPreviewHandlerVisuals,
                                  public IObjectWithSite {
private:
    LONG m_cRef;
    HWND m_hwndParent;
    HWND m_hwndPreview;
    RECT m_rcParent;
    std::wstring m_filePath;
    ComPtr<IStream> m_pStream;
    ComPtr<IUnknown> m_site;
    bool m_fDoPreviewCalled;

    // Fullscreen state
    bool m_isFullscreen;
    HWND m_hwndFullscreenHost;

    CPlayerEngine m_playerEngine;
    CUIOverlay m_uiOverlay;
    COLORREF m_clrBackground;

public:
    CStarPlayerPreviewHandler();
    virtual ~CStarPlayerPreviewHandler();

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void **ppv);
    IFACEMETHODIMP_(ULONG) AddRef();
    IFACEMETHODIMP_(ULONG) Release();

    // IInitializeWithFile
    IFACEMETHODIMP Initialize(LPCWSTR pszFilePath, DWORD grfMode);

    // IInitializeWithItem
    IFACEMETHODIMP Initialize(IShellItem *psi, DWORD grfMode);

    // IInitializeWithStream
    IFACEMETHODIMP Initialize(IStream *pStream, DWORD grfMode);

    // IPreviewHandler
    IFACEMETHODIMP SetWindow(HWND hwnd, const RECT *prc);
    IFACEMETHODIMP SetRect(const RECT *prc);
    IFACEMETHODIMP DoPreview();
    IFACEMETHODIMP Unload();
    IFACEMETHODIMP SetFocus();
    IFACEMETHODIMP QueryFocus(HWND *phwnd);
    IFACEMETHODIMP TranslateAccelerator(MSG *pmsg);

    // IOleWindow
    IFACEMETHODIMP GetWindow(HWND *phwnd);
    IFACEMETHODIMP ContextSensitiveHelp(BOOL fEnterMode);

    // IPreviewHandlerVisuals
    IFACEMETHODIMP SetBackgroundColor(COLORREF color);
    IFACEMETHODIMP SetFont(const LOGFONTW *plf);
    IFACEMETHODIMP SetTextColor(COLORREF color);

    // IObjectWithSite
    IFACEMETHODIMP SetSite(IUnknown *pUnkSite);
    IFACEMETHODIMP GetSite(REFIID riid, void **ppv);

    HWND GetPreviewHwnd() const { return m_hwndPreview; }
    bool HandleShortcut(WPARAM key, LPARAM lParam);
    void ToggleFullscreen();

private:
    void RegisterWindowClass();
    void CreatePreviewWindow();
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK FullscreenHostWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
};
