#pragma once
// StarPlayer app-local MF shim -- capture devices (mf.dll only).
// See mf_session.h / README-MF-SHIM.md.
//
// MFEnumDeviceSources enumerates:
//   * video cameras via DirectShow device enumeration
//     (CLSID_VideoInputDeviceCategory); frames are captured through
//     FFmpeg's dshow input when libavdevice is present beside the shim
//     (loaded dynamically, so the shim has no hard avdevice dependency);
//   * one "StarPlayer Screen Capture" video device (documented shim
//     extension; symbolic link "starplayer-screen:") backed by DXGI
//     desktop duplication with a GDI BitBlt fallback;
//   * audio capture endpoints and render-endpoint loopback devices via
//     WASAPI (MMDeviceEnumerator).
// Enumeration is honestly empty for a category when the OS reports no
// devices (typical under Wine); only the screen device is always listed.
// MFCreateDeviceSource creates an IMFMediaSource producing raw NV12 video
// / PCM audio samples on a capture thread.
#include "mf_session.h"

namespace shim {

HRESULT EnumDeviceSources(IMFAttributes* attributes,
                          IMFActivate*** pppSourceActivate,
                          UINT32* pcSourceActivate);
HRESULT CreateDeviceSource(IMFAttributes* attributes, IMFMediaSource** ppSource);

} // namespace shim
