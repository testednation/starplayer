#pragma once
#include <windows.h>
#include <cstdint>
#include <functional>
#include <atomic>
#include <string>
#include <vector>

struct MergeClipInfo {
    std::wstring path;
    std::wstring fileName;
    std::wstring stem;
    double durationSec = 0.0;
    uint64_t fileSizeBytes = 0;

    // Optional per-clip lossless trim bounds (seconds; < 0 means unset/full clip)
    double trimInSec  = -1.0;
    double trimOutSec = -1.0;

    // Video stream summary
    bool hasVideo = false;
    int videoCodecId = 0;
    std::wstring videoCodecName;
    int width = 0;
    int height = 0;
    double fps = 0.0;
    int pixFmt = -1;

    // Audio stream summary
    bool hasAudio = false;
    int audioCodecId = 0;
    std::wstring audioCodecName;
    int sampleRate = 0;
    int channels = 0;

    int subtitleStreams = 0;
    int totalStreams = 0;
    std::wstring containerName;

    bool valid = false;
    std::wstring probeError;

    // Compatibility vs clip #0
    bool compatible = true;
    std::wstring compatNote;

    double EffectiveStartSec() const {
        return (trimInSec > 0.0) ? trimInSec : 0.0;
    }
    double EffectiveEndSec() const {
        if (trimOutSec > 0.0 && (durationSec <= 0.0 || trimOutSec < durationSec)) {
            return trimOutSec;
        }
        return durationSec;
    }
    double EffectiveDurationSec() const {
        double d = EffectiveEndSec() - EffectiveStartSec();
        return (d > 0.0) ? d : durationSec;
    }
    bool IsTrimmed() const {
        return (trimInSec > 0.001) || (trimOutSec > 0.001 && durationSec > 0.0 && trimOutSec < durationSec - 0.001);
    }
};

struct MergeOptions {
    std::wstring outputPath;
    bool includeAllStreams = true;
    bool createChapters    = true;
    bool preserveMetadata  = true;
    bool faststartMp4      = true;
    bool openWhenDone      = true;
};

struct MergeResult {
    bool success = false;
    std::wstring outputPath;
    std::wstring error;
    int clipsMerged = 0;
    int64_t packetsWritten = 0;
    double totalDurationSec = 0.0;
    int chaptersWritten = 0;
    uint64_t outputBytes = 0;
};

struct CutSegment {
    double startSec = 0.0;
    double endSec   = -1.0; // < 0 means end of file
    std::wstring label;
};

struct SplitResult {
    bool success = false;
    std::vector<std::wstring> outputPaths;
    int segmentsExported = 0;
    int64_t totalPackets = 0;
    double totalDurationSec = 0.0;
    uint64_t totalBytes = 0;
    std::wstring error;
};

class CVideoMergerDialog {
public:
    using ProgressCallback = std::function<void(int percent, const std::wstring& status)>;

    // Probe a media file's streams, codecs, resolution, fps, audio, and duration.
    static MergeClipInfo ProbeClip(const std::wstring& path);

    // Audit all clips against clip #0 and populate each clip's compatible/compatNote.
    // Returns true if all valid clips are fully compatible for lossless concat.
    static bool AuditCompatibility(std::vector<MergeClipInfo>& clips, std::wstring& summaryBanner);

    // Natural numeric sort (e.g. clip2.mp4 before clip10.mp4).
    static void SortClipsNaturally(std::vector<MergeClipInfo>& clips);

    // Native zero-reencode lossless concatenation via libavformat with monotonic
    // DTS/PTS normalization, A/V timeline sync, per-clip trim, chapters & faststart.
    static MergeResult MergeClipsLossless(
        const std::vector<MergeClipInfo>& clips,
        const MergeOptions& opts,
        std::atomic<bool>* cancelFlag = nullptr,
        ProgressCallback onProgress = nullptr);

    // Convenience wrapper for plain file path lists (used by BatchTranscoder & CLI).
    static MergeResult MergeFilesLossless(
        const std::vector<std::wstring>& paths,
        const MergeOptions& opts,
        std::atomic<bool>* cancelFlag = nullptr,
        ProgressCallback onProgress = nullptr);

    // LosslessCut-style multi-segment keep OR invert-cut (remove unwanted ranges like ads)
    // into a single zero-reencode output file with chapter markers & MP4 +faststart.
    static MergeResult ExportCutSegmentsLossless(
        const std::wstring& inputPath,
        const std::vector<CutSegment>& segments,
        bool invertRemove,
        const MergeOptions& opts,
        std::atomic<bool>* cancelFlag = nullptr,
        ProgressCallback onProgress = nullptr);

    // LosslessCut-style multi-segment split: export each [start, end] range as its own
    // standalone zero-reencode media file in outputDir.
    static SplitResult ExportSplitSegmentsLossless(
        const std::wstring& inputPath,
        const std::vector<CutSegment>& segments,
        const std::wstring& outputDir,
        const MergeOptions& opts,
        std::atomic<bool>* cancelFlag = nullptr,
        ProgressCallback onProgress = nullptr);

    // Export each clip/trimmed segment in a list as its own separate lossless file.
    static SplitResult ExportClipsSeparateLossless(
        const std::vector<MergeClipInfo>& clips,
        const std::wstring& outputDir,
        const MergeOptions& opts,
        std::atomic<bool>* cancelFlag = nullptr,
        ProgressCallback onProgress = nullptr);

    // Format seconds as MM:SS.cc or HH:MM:SS.cc
    static std::wstring FormatDuration(double sec);

    // Show the modal LosslessCut-style Video Merger & Splitter window.
    // If outMergedToOpen is non-null and user checked "Open merged video", receives output path.
    static void Show(HWND hwndParent,
                     const std::vector<std::wstring>& initialFiles = {},
                     const std::vector<std::wstring>& playlistFiles = {},
                     std::wstring* outMergedToOpen = nullptr);
};
