#pragma once
#include <windows.h>
#include <shobjidl.h>
#include <wrl/client.h>

// Native Windows Taskbar Integration (ITaskbarList3):
// - Taskbar thumbnail preview toolbar buttons: Previous, Play/Pause, Next
// - Taskbar icon progress bar (Normal green / Paused amber / Indeterminate loading)
// - Dynamic Play/Pause icon update + hardware media key WM_APPCOMMAND support

class CTaskbarIntegration {
public:
    static const UINT THUMB_BTN_PREV = 9401;
    static const UINT THUMB_BTN_PLAY = 9402;
    static const UINT THUMB_BTN_NEXT = 9403;

private:
    HWND m_hwnd = nullptr;
    UINT m_wmTaskbarCreated = 0;
    Microsoft::WRL::ComPtr<ITaskbarList3> m_taskbar;
    HIMAGELIST m_hImgList = nullptr;
    bool m_buttonsAdded = false;
    bool m_lastPlaying = false;

    void BuildImageList();
    HICON CreateGlyphIcon(int kind); // 0=prev, 1=play, 2=pause, 3=next

public:
    CTaskbarIntegration();
    ~CTaskbarIntegration();

    void Init(HWND hwnd);
    UINT GetTaskbarCreatedMsg() const { return m_wmTaskbarCreated; }
    void OnTaskbarCreated();
    void UpdatePlaybackState(bool isPlaying, bool isLoading, double currentSec, double durationSec);
    void Cleanup();
};
