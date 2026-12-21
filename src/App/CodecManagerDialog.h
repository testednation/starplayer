#pragma once
#include "../Common.h"

// Codec Manager: plain-language front end for the same settings the CLI
// exposes (--replace-mode, --mft-enable/--mft-disable, --hw-mft,
// --test-mf, --test-wic, --restore-stock-codecs). Per-family and hardware
// choices persist to the exact HKCU values the CLI uses
// (Software\StarPlayer "DisabledMftCodecs" / "HardwareMftEnabled") via
// StarSaveDisabledMftKeys / StarSaveHardwareMftEnabled.
class CCodecManagerDialog {
public:
    // Modal; hParent may be nullptr (launched via --codecs-ui).
    static void Show(HWND hParent);
};
