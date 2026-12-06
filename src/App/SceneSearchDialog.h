#pragma once
#include <windows.h>
#include <string>
#include <vector>

class CPlayerEngine;

// KitSlate-inspired "Seen" Visual Scene Indexer, Tag Manager (seen.json) & Alt+Space Spotlight Search:
// - Indexes keyframes across the current clip (brightness/night/daylight/warm/cool/scene-cut analysis)
// - Persists scene moments & custom user tags (1-40 chars) to <stem>.seen.json beside the clip
// - Instant Spotlight search across visual scenes, tags, transcript/subtitle lines, chapters & review notes
// - Double-click any result to jump the player to that exact frame/timecode

struct SceneMoment {
    double timeSec = 0.0;
    std::wstring timecode;
    std::wstring summary;   // auto-analyzed visual attributes (e.g. "Daylight, Warm, Scene Cut")
    std::wstring userTag;   // optional user tag (1-40 chars, KitSlate ks_seen_tag parity)
};

class CSceneSearchDialog {
public:
    // Shows the Spotlight & Scene Indexer dialog. If user selects a moment to jump to,
    // writes target seconds to outJumpSec and returns true.
    static bool Show(HWND hwndParent, CPlayerEngine* engine, const std::wstring& mediaPath, double& outJumpSec);

    static bool LoadSeenJson(const std::wstring& mediaPath, std::vector<SceneMoment>& outMoments);
    static bool SaveSeenJson(const std::wstring& mediaPath, const std::vector<SceneMoment>& moments);
};
