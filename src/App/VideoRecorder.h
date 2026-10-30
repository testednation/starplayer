#pragma once
// VideoRecorder.h  –  PotPlayer-style "record what you watch" + desktop capture
// Media sources (local file from the current position, or a live stream from
// now) are captured with stream copy; the desktop is captured via ffmpeg's
// gdigrab filter. Single session at a time.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>

class CVideoRecorder {
public:
    // One opaque recording session (defined in the .cpp)
    struct RecordState;

    // Start recording. startOffsetSec is used only for local files (-ss).
    // Returns false if ffmpeg could not be launched or the source is empty.
    static bool Start(HWND hNotifyWnd,
                      const std::wstring& sourcePathOrUrl,
                      double startOffsetSec,
                      std::wstring& outRecordPath,
                      std::wstring& outError);

    // Capture the whole desktop via gdigrab at 30 fps. Refused if a media
    // recording is already running (single session at a time).
    static bool StartScreen(HWND hNotifyWnd,
                            std::wstring& outRecordPath,
                            std::wstring& outError);

    // Stop the current recording ('q' on ffmpeg stdin, finalize container).
    static void Stop();

    static bool IsRecording();
    static bool IsScreenCapture();
    static const std::wstring& GetRecordingPath();

private:
    // Best built-in encoder for screen capture: libx264 if present, else mpeg4
    static std::wstring PickScreenEncoder(const std::wstring& ffmpeg);

    static RecordState* s_state;
};
