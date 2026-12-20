#pragma once
// ============================================================================
// StarPlayer per-codec-family Media Foundation Transform (MFT) decoders
// ============================================================================
// The generic decoders (CLSID ...C807 video / ...C808 audio, MftDecoder.h)
// accept every subtype FFmpeg can decode. Some hosts (and some users) want
// one MFT per codec family instead: it shows up by name in MFTEnumEx, can be
// enabled/disabled per family, and does not claim subtypes it should not
// touch. This module is the family table + registration + config for that.
//
// CLSIDs: StarPlayer GUID family {9B4E2A11-7C3F-4D88-A612-3E91F0B4C8xx}.
// xx 0x05-0x0F and 0x20-0x2C are taken (WIC, generic MFTs, handlers,
// encoders, processor). Per-codec families use xx = 0x30, 0x31, ... in
// table order (see MftPerCodec.cpp). Do not reorder the table without
// renumbering deliberately: the CLSID of a family is its identity in the
// registry and in other applications' settings.
//
// Subtype GUIDs mirror MftDecoder.cpp BuildSupportedInputTypes /
// MapSubtypeToCodecId exactly (same FourCC / WAVE-tag construction, same
// mfapi.h symbols where the generic decoder uses them), so a subtype a
// family registers for is a subtype the decoder classes accept, and every
// subtype the generic decoders accept belongs to exactly one family.
//
// This header is deliberately standalone (no Common.h): the app-local MF
// shim (src/MfShim/mfplat_shim.cpp) links MftPerCodec.cpp into its
// mfplat.dll replacement so MFTEnumEx there enumerates the same families.
// For that build define STAR_MFT_PERCODEC_NO_MFTREGISTER, which turns
// StarRegisterPerCodecMfts/StarUnregisterPerCodecMfts into E_NOTIMPL stubs
// (the shim must not import MFTRegister from the real mfplat.dll -- it IS
// mfplat.dll). Everything else (table, availability probe, config) works
// unchanged in both builds.
//
// ----------------------------------------------------------------------------
// PARENT INTEGRATION (ClassFactory / decoder restriction)
// ----------------------------------------------------------------------------
// The existing decoder classes have no family constructor, so the family is
// handed over through a thread-local "pending family" slot:
//
//   // ClassFactory::CreateInstance, for a per-codec CLSID:
//   const StarMftFamily* fam = StarMftFamilyByClsid(clsid);
//   if (fam) {
//       StarMftSetPendingFamily(fam->key);
//       obj = fam->video ? (IMFTransform*)new CStarMftVideoDecoder()
//                        : (IMFTransform*)new CStarMftAudioDecoder();
//       StarMftSetPendingFamily(nullptr);   // clear immediately after ctor
//   }
//
// Parent must add to each decoder class:
//   * a member `std::wstring m_familyKey;` set in the constructor from
//     StarMftPendingFamily() (empty = generic decoder, accept everything);
//   * filtering wherever BuildSupportedInputTypes() results are exposed or
//     checked (GetInputAvailableType, SetInputType): when m_familyKey is
//     non-empty, keep only subtypes for which
//     StarMftFamilyAcceptsSubtype(StarMftFamilyByKey(m_familyKey), subtype)
//     is true, and reject SetInputType for subtypes outside the family
//     with MF_E_INVALIDMEDIATYPE.
// GetRegistrationTypes() (generic) is unchanged; per-family registration
// types are built here from the family table.
// ============================================================================

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <string>
#include <vector>

struct StarMftFamily {
    const wchar_t* key;            // stable config/CLI key, e.g. L"hevc"
    const wchar_t* name;           // friendly MFT name shown by MFTEnumEx
    CLSID          clsid;          // {9B4E2A11-...-3E91F0B4C8xx}, xx >= 0x30
    bool           video;          // true: video decoder, false: audio
    const GUID*    subtypes;       // input subtypes (mirror MftDecoder.cpp)
    int            subtypeCount;
    const char*    ffmpegCodecNames; // comma list for avcodec_find_decoder_by_name
};

// The family table (static storage, never freed). count = number of entries.
const StarMftFamily* StarMftFamilies(int& count);

// Lookups; nullptr when not a per-codec family.
const StarMftFamily* StarMftFamilyByClsid(REFCLSID clsid);
const StarMftFamily* StarMftFamilyByKey(const wchar_t* key);

// True when this FFmpeg build has a decoder for at least one of the family's
// ffmpegCodecNames (avcodec_find_decoder_by_name, any match wins).
bool StarMftFamilyAvailable(const StarMftFamily& family);

// True when subtype is one of the family's input subtypes. A null family
// accepts everything (generic decoder semantics).
bool StarMftFamilyAcceptsSubtype(const StarMftFamily* family, REFGUID subtype);

// Thread-local pending-family slot used to construct a family-restricted
// decoder instance (see integration notes above). Set with nullptr to clear.
void StarMftSetPendingFamily(const wchar_t* key);
const wchar_t* StarMftPendingFamily(); // nullptr when none pending

// Register every enabled, FFmpeg-available family: HKLM COM CLSID keys
// (native + WOW6432Node, InProcServer32 = dllPath, ThreadingModel Both,
// mirroring SystemCodecs.cpp RegisterMftCodecs) plus MFTRegister into
// MFT_CATEGORY_VIDEO_DECODER / MFT_CATEGORY_AUDIO_DECODER with
// MFT_ENUM_FLAG_SYNCMFT, input types = family subtypes, output types =
// NV12+RGB32 (video) or Float+PCM (audio), attributes = nullptr.
// Families whose key is in disabledKeys, or whose decoder is missing from
// this FFmpeg build, are actively unregistered (stale registrations from a
// previous install do not linger) and noted in report.
// report receives one line per family. Returns S_OK when every enabled and
// available family registered; otherwise the first failure HRESULT (all
// families are still attempted). Needs elevation for HKLM/MFTRegister,
// exactly like the generic registration.
HRESULT StarRegisterPerCodecMfts(const wchar_t* dllPath,
                                 const std::vector<std::wstring>& disabledKeys,
                                 std::wstring& report);

// MFTUnregister every family and delete its HKLM CLSID keys. Missing
// registrations are not an error. Always returns S_OK unless built with
// STAR_MFT_PERCODEC_NO_MFTREGISTER (E_NOTIMPL).
HRESULT StarUnregisterPerCodecMfts();

// Human-readable table: key, name, CLSID, kind, subtype count, FFmpeg
// availability, disabled state from the persisted config below.
std::wstring StarPerCodecReport();

// Persisted disabled-family config: HKCU\Software\StarPlayer value
// "DisabledMftCodecs" (REG_MULTI_SZ of family keys; a REG_SZ comma/semicolon
// list is also accepted on load). Keys are normalized to lower case and
// de-duplicated. Saving an empty list removes the value.
std::vector<std::wstring> StarLoadDisabledMftKeys();
bool StarSaveDisabledMftKeys(const std::vector<std::wstring>& keys);
