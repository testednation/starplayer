#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include "RemoteControlServer.h"
#include <sstream>
#include <vector>
#include <cmath>
#include <cstdio>

#pragma comment(lib, "ws2_32.lib")

namespace {

static std::string WtoUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 1 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
    return s;
}

static std::string JsonEscape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (char c : in) {
        if (c == '\"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if ((unsigned char)c >= 0x20) out.push_back(c);
    }
    return out;
}

static const char* MOBILE_REMOTE_HTML = R"HTML(<!doctype html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>StarPlayer Wi-Fi Remote</title>
<style>
body{margin:0;background:#10141c;color:#f0f6ff;font-family:-apple-system,Segoe UI,sans-serif;padding:20px;max-width:480px;margin:auto}
h1{font-size:22px;margin:0 0 6px;color:#38bdf8}
#title{font-size:17px;font-weight:600;margin-bottom:14px;color:#fff;word-break:break-word}
.row{display:flex;gap:10px;margin:12px 0}
button{flex:1;padding:16px 10px;font-size:16px;font-weight:700;border:1px solid #334155;border-radius:12px;background:#1e293b;color:#f8fafc;cursor:pointer}
button.pri{background:#0284c7;border-color:#38bdf8}
button:active{transform:scale(0.97)}
input[type=range]{width:100%;height:28px;accent-color:#38bdf8}
.meta{display:flex;justify-content:space-between;font-size:14px;color:#cbd5e1}
</style></head><body>
<h1>StarPlayer Remote & Watch-Party</h1>
<div id="title">Connecting...</div>
<input id="seek" type="range" min="0" max="1000" value="0" onchange="seekAbs(this.value)">
<div class="meta"><span id="cur">00:00</span><span id="dur">00:00</span></div>
<div class="row">
  <button onclick="cmd('prev')">Prev</button>
  <button class="pri" id="playbtn" onclick="cmd('toggle')">Play / Pause</button>
  <button onclick="cmd('next')">Next</button>
</div>
<div class="row">
  <button onclick="cmd('back')">-10s</button>
  <button onclick="cmd('stop')">Stop</button>
  <button onclick="cmd('fwd')">+10s</button>
</div>
<div class="meta"><span>Volume</span><span id="volLbl">100%</span></div>
<input id="vol" type="range" min="0" max="100" value="100" oninput="setVol(this.value)">
<div class="row">
  <button onclick="cmd('mute')">Mute</button>
  <button onclick="cmd('fullscreen')">Fullscreen</button>
</div>
<div class="row">
  <button onclick="cmd('jplay_purist')">JPLAY Purist</button>
  <button onclick="cmd('jplay_hibernate')">Hibernate</button>
</div>
<div class="row">
  <button class="pri" onclick="cmd('svp_toggle')">SVP 60/120fps</button>
  <button onclick="cmd('svp_demo')">SVP Demo</button>
  <button onclick="cmd('svp_light')">SVPlight</button>
</div>
<div class="row">
  <button onclick="location.href='/svpcast'">Open SVPcast Live HFR Stream &rarr;</button>
</div>
<div class="meta" id="jplay" style="color:#6ee7b7;margin-top:6px"></div>
<div class="meta" id="svp" style="color:#38bdf8;margin-top:4px"></div>
<script>
let durSec=0;
function fmt(s){s=Math.max(0,Math.floor(s));let m=Math.floor(s/60),r=s%60;return (m<10?'0':'')+m+':'+(r<10?'0':'')+r;}
async function cmd(a){await fetch('/api/cmd?action='+a);poll();}
async function seekAbs(v){if(durSec>0){let ms=Math.floor((v/1000)*durSec*1000);await fetch('/api/cmd?action=seek&val='+ms);}}
async function setVol(v){document.getElementById('volLbl').textContent=v+'%';await fetch('/api/cmd?action=vol&val='+v);}
async function poll(){try{let r=await fetch('/api/status');let j=await r.json();durSec=j.duration;
  document.getElementById('title').textContent=j.title||'No media loaded';
  document.getElementById('playbtn').textContent=j.playing?'Pause':'Play';
  document.getElementById('cur').textContent=fmt(j.position);
  document.getElementById('dur').textContent=fmt(j.duration);
  if(j.duration>0) document.getElementById('seek').value=Math.floor((j.position/j.duration)*1000);
  document.getElementById('vol').value=Math.round(j.volume*100);
  document.getElementById('volLbl').textContent=Math.round(j.volume*100)+(j.muted?'% (Muted)':'%');
  document.getElementById('jplay').textContent=j.jplay||'';
  document.getElementById('svp').textContent=j.svp||'';
}catch(e){}}
setInterval(poll,1000);poll();
</script></body></html>)HTML";

static const char* SVPCAST_HTML = R"HTML(<!doctype html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>StarPlayer SVPcast Live HFR</title>
<style>
body{margin:0;background:#080c12;color:#f0f6ff;font-family:-apple-system,Segoe UI,sans-serif;display:flex;flex-direction:column;min-height:100vh}
header{display:flex;justify-content:space-between;align-items:center;padding:10px 14px;background:#101722;border-bottom:1px solid #1e293b}
h1{font-size:16px;margin:0;color:#38bdf8}
#status{font-size:13px;color:#94a3b8}
main{flex:1;display:flex;align-items:center;justify-content:center;padding:8px}
img{max-width:100%;max-height:76vh;border-radius:8px;box-shadow:0 0 28px rgba(56,189,248,0.2);background:#000}
footer{display:flex;gap:8px;padding:10px 14px;background:#101722;border-top:1px solid #1e293b;flex-wrap:wrap;justify-content:center}
button{padding:10px 14px;font-size:14px;font-weight:600;border:1px solid #334155;border-radius:8px;background:#1e293b;color:#f8fafc;cursor:pointer}
button.pri{background:#0284c7;border-color:#38bdf8}
</style></head><body>
<header><h1>StarPlayer SVPcast HFR</h1><div id="status">Connecting...</div></header>
<main><img id="v" alt="SVPcast live video frame"></main>
<footer>
  <button class="pri" onclick="cmd('toggle')">Play / Pause</button>
  <button class="pri" onclick="cmd('svp_toggle')">Toggle SVP</button>
  <button onclick="cmd('svp_demo')">Demo Split</button>
  <button onclick="cmd('svp_light')">SVPlight</button>
  <button onclick="location.href='/'">Remote</button>
</footer>
<script>
const img=document.getElementById('v');
let busy=false,frames=0,lastT=performance.now();
function pump(){
  if(!busy){
    busy=true;
    const nxt=new Image();
    nxt.onload=()=>{img.src=nxt.src;frames++;busy=false;};
    nxt.onerror=()=>{busy=false;};
    nxt.src='/stream/hfr.jpg?t='+Date.now();
  }
  requestAnimationFrame(pump);
}
async function cmd(a){await fetch('/api/cmd?action='+a);}
async function poll(){try{let r=await fetch('/api/svp');let j=await r.json();
  let dt=(performance.now()-lastT)/1000;let fps=dt>0?(frames/dt).toFixed(1):'0';frames=0;lastT=performance.now();
  document.getElementById('status').textContent=(j.svp||'SVP')+' | LAN '+fps+' fps';
}catch(e){}}
setInterval(poll,1000);poll();requestAnimationFrame(pump);
</script></body></html>)HTML";

} // namespace

CRemoteControlServer::CRemoteControlServer() {
    WSADATA wsa = {};
    WSAStartup(MAKEWORD(2, 2), &wsa);
}

CRemoteControlServer::~CRemoteControlServer() {
    Stop();
    StopWatchPartyClient();
    WSACleanup();
}

void CRemoteControlServer::UpdateSnapshot(const RemotePlayerSnapshot& snap) {
    std::lock_guard<std::mutex> lk(m_snapMutex);
    m_snapshot = snap;
}

void CRemoteControlServer::SetFrameProvider(std::function<bool(std::vector<uint8_t>&)> cb) {
    std::lock_guard<std::mutex> lk(m_snapMutex);
    m_frameProvider = std::move(cb);
}

std::wstring CRemoteControlServer::GetSvpCastUrl() const {
    return GetLocalLanUrl() + L"svpcast";
}

std::wstring CRemoteControlServer::GetLocalLanUrl() const {
    char host[256] = {};
    std::string ip = "127.0.0.1";
    if (gethostname(host, sizeof(host)) == 0) {
        addrinfo hints = {};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* res = nullptr;
        if (getaddrinfo(host, nullptr, &hints, &res) == 0 && res) {
            for (addrinfo* p = res; p; p = p->ai_next) {
                sockaddr_in* sin = reinterpret_cast<sockaddr_in*>(p->ai_addr);
                const char* ipStr = inet_ntoa(sin->sin_addr);
                if (ipStr && strncmp(ipStr, "127.", 4) != 0 && strncmp(ipStr, "169.254.", 8) != 0) {
                    ip = ipStr;
                    break;
                }
            }
            freeaddrinfo(res);
        }
    }
    std::wstring wip(ip.begin(), ip.end());
    return L"http://" + wip + L":" + std::to_wstring(m_port) + L"/";
}

bool CRemoteControlServer::Start(HWND hwndTarget, int port) {
    Stop();
    m_hwndTarget = hwndTarget;
    m_port = port;

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));

    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons((u_short)port);
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR || listen(s, 8) == SOCKET_ERROR) {
        closesocket(s);
        return false;
    }

    m_listenSock = static_cast<uintptr_t>(s);
    m_running = true;
    m_serverThread = std::thread(&CRemoteControlServer::ServerLoop, this);
    return true;
}

void CRemoteControlServer::Stop() {
    m_running = false;
    if (m_listenSock != ~static_cast<uintptr_t>(0)) {
        closesocket(static_cast<SOCKET>(m_listenSock));
        m_listenSock = ~static_cast<uintptr_t>(0);
    }
    if (m_serverThread.joinable()) {
        m_serverThread.join();
    }
}

void CRemoteControlServer::ServerLoop() {
    SOCKET srv = static_cast<SOCKET>(m_listenSock);
    while (m_running.load()) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(srv, &fds);
        timeval tv = { 0, 250000 };
        int sel = select(0, &fds, nullptr, nullptr, &tv);
        if (sel <= 0) continue;

        SOCKET cli = accept(srv, nullptr, nullptr);
        if (cli == INVALID_SOCKET) continue;

        DWORD rcvTimeout = 1000;
        setsockopt(cli, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&rcvTimeout), sizeof(rcvTimeout));

        char reqBuf[2048] = {};
        int n = recv(cli, reqBuf, sizeof(reqBuf) - 1, 0);
        if (n > 0) {
            std::string req(reqBuf, n);
            std::string body;
            std::string contentType = "text/html; charset=utf-8";

            if (req.find("GET /stream/hfr.jpg") == 0) {
                std::function<bool(std::vector<uint8_t>&)> provider;
                {
                    std::lock_guard<std::mutex> lk(m_snapMutex);
                    provider = m_frameProvider;
                }
                std::vector<uint8_t> jpg;
                if (provider && provider(jpg) && !jpg.empty()) {
                    std::ostringstream hdr;
                    hdr << "HTTP/1.1 200 OK\r\n"
                        << "Content-Type: image/jpeg\r\n"
                        << "Cache-Control: no-store, no-cache\r\n"
                        << "Access-Control-Allow-Origin: *\r\n"
                        << "Content-Length: " << jpg.size() << "\r\n"
                        << "Connection: close\r\n\r\n";
                    std::string h = hdr.str();
                    send(cli, h.c_str(), (int)h.size(), 0);
                    send(cli, reinterpret_cast<const char*>(jpg.data()), (int)jpg.size(), 0);
                } else {
                    const char* nf = "HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n";
                    send(cli, nf, (int)strlen(nf), 0);
                }
                closesocket(cli);
                continue;
            } else if (req.find("GET /svpcast") == 0) {
                body = SVPCAST_HTML;
            } else if (req.find("GET /api/status") == 0 || req.find("GET /api/sync") == 0 ||
                       req.find("GET /api/jplay") == 0 || req.find("GET /api/svp") == 0) {
                RemotePlayerSnapshot snap;
                {
                    std::lock_guard<std::mutex> lk(m_snapMutex);
                    snap = m_snapshot;
                }
                char jbuf[2048] = {};
                std::string titleU8 = JsonEscape(WtoUtf8(snap.title));
                std::string jplayU8 = JsonEscape(WtoUtf8(snap.jplayStatus));
                std::string svpU8 = JsonEscape(WtoUtf8(snap.svpStatus));
                snprintf(jbuf, sizeof(jbuf),
                    "{\"playing\":%s,\"muted\":%s,\"volume\":%.3f,\"position\":%.3f,\"duration\":%.3f,\"title\":\"%s\",\"jplay\":\"%s\",\"svp\":\"%s\"}",
                    snap.isPlaying ? "true" : "false",
                    snap.isMuted ? "true" : "false",
                    snap.volume, snap.positionSec, snap.durationSec, titleU8.c_str(), jplayU8.c_str(), svpU8.c_str());
                body = jbuf;
                contentType = "application/json; charset=utf-8";
            } else if (req.find("GET /api/cmd") == 0) {
                auto sendAct = [&](RemoteAction act, LPARAM lp = 0) {
                    if (m_hwndTarget && IsWindow(m_hwndTarget)) {
                        PostMessageW(m_hwndTarget, WM_REMOTE_CMD, (WPARAM)act, lp);
                    }
                };
                if (req.find("action=toggle") != std::string::npos) sendAct(ACT_TOGGLE_PLAY);
                else if (req.find("action=play") != std::string::npos) sendAct(ACT_PLAY);
                else if (req.find("action=pause") != std::string::npos) sendAct(ACT_PAUSE);
                else if (req.find("action=stop") != std::string::npos) sendAct(ACT_STOP);
                else if (req.find("action=prev") != std::string::npos) sendAct(ACT_PREV);
                else if (req.find("action=next") != std::string::npos) sendAct(ACT_NEXT);
                else if (req.find("action=mute") != std::string::npos) sendAct(ACT_MUTE);
                else if (req.find("action=back") != std::string::npos) sendAct(ACT_SEEK_REL_BACK);
                else if (req.find("action=fwd") != std::string::npos) sendAct(ACT_SEEK_REL_FWD);
                else if (req.find("action=fullscreen") != std::string::npos) sendAct(ACT_FULLSCREEN);
                else if (req.find("action=jplay_purist") != std::string::npos) sendAct(ACT_JPLAY_PURIST);
                else if (req.find("action=jplay_hibernate") != std::string::npos) sendAct(ACT_JPLAY_HIBERNATE);
                else if (req.find("action=svp_toggle") != std::string::npos) sendAct(ACT_SVP_TOGGLE);
                else if (req.find("action=svp_demo") != std::string::npos) sendAct(ACT_SVP_DEMO);
                else if (req.find("action=svp_light") != std::string::npos) sendAct(ACT_SVP_LIGHT);
                else if (req.find("action=seek") != std::string::npos) {
                    size_t vp = req.find("val=");
                    if (vp != std::string::npos) sendAct(ACT_SEEK_ABS_MS, (LPARAM)_atoi64(req.c_str() + vp + 4));
                } else if (req.find("action=vol") != std::string::npos) {
                    size_t vp = req.find("val=");
                    if (vp != std::string::npos) sendAct(ACT_SET_VOL_PCT, (LPARAM)atoi(req.c_str() + vp + 4));
                }
                body = "{\"ok\":true}";
                contentType = "application/json; charset=utf-8";
            } else {
                body = MOBILE_REMOTE_HTML;
            }

            std::ostringstream resp;
            resp << "HTTP/1.1 200 OK\r\n"
                 << "Content-Type: " << contentType << "\r\n"
                 << "Access-Control-Allow-Origin: *\r\n"
                 << "Content-Length: " << body.size() << "\r\n"
                 << "Connection: close\r\n\r\n"
                 << body;
            std::string raw = resp.str();
            send(cli, raw.c_str(), (int)raw.size(), 0);
        }
        closesocket(cli);
    }
}

bool CRemoteControlServer::StartWatchPartyClient(HWND hwndTarget, const std::wstring& hostAddr, int port) {
    StopWatchPartyClient();
    if (hostAddr.empty()) return false;
    m_hwndTarget = hwndTarget;
    m_syncHost = WtoUtf8(hostAddr);
    m_syncPort = port;
    // Allow "host:port" shorthand
    size_t colon = m_syncHost.find(':');
    if (colon != std::string::npos) {
        m_syncPort = atoi(m_syncHost.c_str() + colon + 1);
        m_syncHost = m_syncHost.substr(0, colon);
        if (m_syncPort <= 0) m_syncPort = 8765;
    }
    m_syncClientRunning = true;
    m_syncThread = std::thread(&CRemoteControlServer::SyncClientLoop, this);
    return true;
}

void CRemoteControlServer::StopWatchPartyClient() {
    m_syncClientRunning = false;
    if (m_syncThread.joinable()) {
        m_syncThread.join();
    }
}

std::wstring CRemoteControlServer::GetWatchPartyHost() const {
    return std::wstring(m_syncHost.begin(), m_syncHost.end()) + L":" + std::to_wstring(m_syncPort);
}

void CRemoteControlServer::SyncClientLoop() {
    while (m_syncClientRunning.load()) {
        addrinfo hints = {};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* res = nullptr;
        std::string portStr = std::to_string(m_syncPort);
        if (getaddrinfo(m_syncHost.c_str(), portStr.c_str(), &hints, &res) == 0 && res) {
            SOCKET s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
            if (s != INVALID_SOCKET) {
                DWORD tmo = 1000;
                setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tmo), sizeof(tmo));
                setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tmo), sizeof(tmo));
                if (connect(s, res->ai_addr, (int)res->ai_addrlen) == 0) {
                    std::string req = "GET /api/sync HTTP/1.1\r\nHost: " + m_syncHost + "\r\nConnection: close\r\n\r\n";
                    send(s, req.c_str(), (int)req.size(), 0);
                    char buf[2048] = {};
                    int n = recv(s, buf, sizeof(buf) - 1, 0);
                    if (n > 0) {
                        std::string data(buf, n);
                        bool hostPlaying = (data.find("\"playing\":true") != std::string::npos);
                        double hostPos = -1.0;
                        size_t pp = data.find("\"position\":");
                        if (pp != std::string::npos) hostPos = atof(data.c_str() + pp + 11);

                        RemotePlayerSnapshot local;
                        {
                            std::lock_guard<std::mutex> lk(m_snapMutex);
                            local = m_snapshot;
                        }
                        if (m_hwndTarget && IsWindow(m_hwndTarget)) {
                            if (hostPlaying != local.isPlaying) {
                                PostMessageW(m_hwndTarget, WM_REMOTE_CMD, hostPlaying ? ACT_PLAY : ACT_PAUSE, 0);
                            }
                            if (hostPos >= 0.0 && local.durationSec > 0.5 && fabs(hostPos - local.positionSec) > 0.45) {
                                PostMessageW(m_hwndTarget, WM_REMOTE_CMD, ACT_SEEK_ABS_MS, (LPARAM)(int64_t)(hostPos * 1000.0));
                            }
                        }
                    }
                }
                closesocket(s);
            }
            freeaddrinfo(res);
        }
        for (int i = 0; i < 8 && m_syncClientRunning.load(); ++i) Sleep(100);
    }
}
