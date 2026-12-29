#pragma once
#include <windows.h>

// Centralized professional typography system for StarPlayer (shared across
// StarCommon/UIOverlay and all App dialogs). Probes installed system fonts
// once at runtime via EnumFontFamiliesExW and selects the cleanest available
// modern sans-serif and tabular monospace faces with TrueType ClearType output.
namespace StarFont {

// Best installed UI text font:
//   Windows 11: "Segoe UI Variable Text" -> "Inter" -> "Segoe UI"
//   Windows 10/7: "Inter" -> "Segoe UI"
//   Wine/Linux: "Liberation Sans" -> "DejaVu Sans"
const wchar_t* UiTextName();

// Best installed UI display/heading font:
//   Windows 11: "Segoe UI Variable Display" -> "Inter" -> "Segoe UI"
//   Fallback: UiTextName()
const wchar_t* UiDisplayName();

// Best installed tabular monospace font (timecodes, durations, stream specs, HUD):
//   Windows 11: "Cascadia Mono" -> "JetBrains Mono" -> "Consolas"
//   Windows 10/7: "Consolas"
//   Wine/Linux: "Liberation Mono" -> "DejaVu Sans Mono"
const wchar_t* MonoName();

// Create a crisp ClearType TrueType UI font (caller deletes via DeleteObject).
HFONT MakeUi(int pixelHeight, int weight = FW_NORMAL, bool italic = false);

// Create a crisp display/heading UI font (default SemiBold).
HFONT MakeDisplay(int pixelHeight, int weight = FW_SEMIBOLD);

// Create a crisp tabular monospace font for timecodes, metrics & code.
HFONT MakeMono(int pixelHeight, int weight = FW_MEDIUM);

} // namespace StarFont
