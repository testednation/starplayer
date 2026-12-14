#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>
#include <functional>
#include <thread>
#include <atomic>
#include <mutex>

// Embedded WinSock2 HTTP/1.1 Mobile Wi-Fi Remote Control, Watch-Party LAN Sync & SVPcast HFR Stream
// - Serves a touch-friendly dark mobile web remote at http://<LAN-IP>:<port>/
// - Serves SVPcast Live HFR LAN Viewer at http://<LAN-IP>:<port>/svpcast (+ /stream/hfr.jpg)
// - Exposes JSON /api/status, /api/svp, and /api/cmd?action=... endpoints
// - Supports Watch-Party LAN Sync Client mode (syncing Play/Pause & position to a Host StarPlayer)

struct RemotePlayerSnapshot {
    bool isPlaying = false;
    bool isMuted = false;
    float volume = 1.0f;
    double positionSec = 0.0;
    double durationSec = 0.0;
    std::wstring title;
    std::wstring jplayStatus;
    std::wstring svpStatus;
};

class CRemoteControlServer {
public:
    static const UINT WM_REMOTE_CMD = WM_USER + 720;
    enum RemoteAction {
        ACT_TOGGLE_PLAY = 1,
        ACT_PLAY = 2,
        ACT_PAUSE = 3,
        ACT_STOP = 4,
        ACT_PREV = 5,
        ACT_NEXT = 6,
        ACT_MUTE = 7,
        ACT_VOL_UP = 8,
        ACT_VOL_DOWN = 9,
        ACT_SEEK_REL_BACK = 10,
        ACT_SEEK_REL_FWD = 11,
        ACT_FULLSCREEN = 12,
        ACT_SEEK_ABS_MS = 13,  // lParam = milliseconds
        ACT_SET_VOL_PCT = 14,  // lParam = 0..100
        ACT_JPLAY_PURIST = 15,
        ACT_JPLAY_HIBERNATE = 16,
        ACT_SVP_TOGGLE = 17,
        ACT_SVP_DEMO = 18,
        ACT_SVP_LIGHT = 19
    };

private:
    HWND m_hwndTarget = nullptr;
    int m_port = 8765;
    std::atomic<bool> m_running{ false };
    std::thread m_serverThread;
    uintptr_t m_listenSock = ~static_cast<uintptr_t>(0);

    mutable std::mutex m_snapMutex;
    RemotePlayerSnapshot m_snapshot;
    std::function<bool(std::vector<uint8_t>&)> m_frameProvider;

    // Watch-Party Sync Client
    std::atomic<bool> m_syncClientRunning{ false };
    std::thread m_syncThread;
    std::string m_syncHost;
    int m_syncPort = 8765;

    void ServerLoop();
    void SyncClientLoop();

public:
    CRemoteControlServer();
    ~CRemoteControlServer();

    bool Start(HWND hwndTarget, int port = 8765);
    void Stop();
    bool IsRunning() const { return m_running.load(); }
    int GetPort() const { return m_port; }
    std::wstring GetLocalLanUrl() const;
    std::wstring GetSvpCastUrl() const;

    void UpdateSnapshot(const RemotePlayerSnapshot& snap);
    void SetFrameProvider(std::function<bool(std::vector<uint8_t>&)> cb);

    // Watch-Party Client (join a host StarPlayer on LAN)
    bool StartWatchPartyClient(HWND hwndTarget, const std::wstring& hostAddr, int port = 8765);
    void StopWatchPartyClient();
    bool IsWatchPartyClientRunning() const { return m_syncClientRunning.load(); }
    std::wstring GetWatchPartyHost() const;
};
