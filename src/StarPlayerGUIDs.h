#pragma once

#include <windows.h>
#include <initguid.h>

// StarPlayer Preview Handler CLSID: {D85A7E20-3A2B-4F1E-9C3E-A5B2D1C8E901}
DEFINE_GUID(CLSID_StarPlayerPreviewHandler,
    0xd85a7e20, 0x3a2b, 0x4f1e, 0x9c, 0x3e, 0xa5, 0xb2, 0xd1, 0xc8, 0xe9, 0x01);

// StarPlayer Thumbnail Provider CLSID: {E72C3B14-98C1-4D6F-B9D0-2C5E7A8B9F02}
DEFINE_GUID(CLSID_StarPlayerThumbnailProvider,
    0xe72c3b14, 0x98c1, 0x4d6f, 0xb9, 0xd0, 0x2c, 0x5e, 0x7a, 0x8b, 0x9f, 0x02);

// StarPlayer Context Menu Handler CLSID: {7F5A2C10-6E3D-4B8A-9C21-5D4E8F0A1B33}
DEFINE_GUID(CLSID_StarPlayerContextMenu,
    0x7f5a2c10, 0x6e3d, 0x4b8a, 0x9c, 0x21, 0x5d, 0x4e, 0x8f, 0x0a, 0x1b, 0x33);

// StarPlayer WIC Image Bitmap Decoder CLSID: {9B4E2A11-7C3F-4D88-A612-3E91F0B4C805}
DEFINE_GUID(CLSID_StarPlayerWicDecoder,
    0x9b4e2a11, 0x7c3f, 0x4d88, 0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x05);

// StarPlayer WIC Container Format GUID: {9B4E2A11-7C3F-4D88-A612-3E91F0B4C806}
DEFINE_GUID(GUID_ContainerFormatStarFFmpeg,
    0x9b4e2a11, 0x7c3f, 0x4d88, 0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x06);

// StarPlayer Media Foundation Video Decoder MFT CLSID: {9B4E2A11-7C3F-4D88-A612-3E91F0B4C807}
DEFINE_GUID(CLSID_StarPlayerMftVideoDecoder,
    0x9b4e2a11, 0x7c3f, 0x4d88, 0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x07);

// StarPlayer Media Foundation Audio Decoder MFT CLSID: {9B4E2A11-7C3F-4D88-A612-3E91F0B4C808}
DEFINE_GUID(CLSID_StarPlayerMftAudioDecoder,
    0x9b4e2a11, 0x7c3f, 0x4d88, 0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x08);

// StarPlayer Explorer Shell Namespace Extension CLSID: {9B4E2A11-7C3F-4D88-A612-3E91F0B4C809}
DEFINE_GUID(CLSID_StarPlayerNamespace,
    0x9b4e2a11, 0x7c3f, 0x4d88, 0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x09);

// String forms for registry registration
#define SZ_CLSID_WIC_DECODER       L"{9B4E2A11-7C3F-4D88-A612-3E91F0B4C805}"
#define SZ_CONTAINER_STAR_FFMPEG   L"{9B4E2A11-7C3F-4D88-A612-3E91F0B4C806}"
#define SZ_CLSID_MFT_VIDEO_DECODER L"{9B4E2A11-7C3F-4D88-A612-3E91F0B4C807}"
#define SZ_CLSID_MFT_AUDIO_DECODER L"{9B4E2A11-7C3F-4D88-A612-3E91F0B4C808}"
#define SZ_CLSID_SHELL_NAMESPACE   L"{9B4E2A11-7C3F-4D88-A612-3E91F0B4C809}"
#define SZ_CATID_WIC_DECODERS      L"{7ED96837-96F0-4812-B211-F13C24117ED3}"

// Windows Media Player Rich Preview Handler CLSID: {031EE060-67BC-460D-8847-E4A7C5E45A27}
DEFINE_GUID(CLSID_WMPRichPreviewHandler,
    0x031ee060, 0x67bc, 0x460d, 0x88, 0x47, 0xe4, 0xa7, 0xc5, 0xe4, 0x5a, 0x27);

// Explorer Prevhost Surrogate AppID: {6d2b5079-2f0b-48dd-ab7f-97cec514d30b}
#define SZ_PREVHOST_APPID L"{6d2b5079-2f0b-48dd-ab7f-97cec514d30b}"

// Standard Shell Extension GUIDs
#define SZ_IID_IPREVIEW_HANDLER L"{8895b1c6-b41f-4c1c-a562-0d564250836f}"
#define SZ_IID_ITHUMBNAIL_PROVIDER L"{e357fccd-a995-4576-b01f-234630154e96}"
