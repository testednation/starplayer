#include <windows.h>
#include <shlwapi.h>
#include <stdio.h>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
}

#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "avformat.lib")
#pragma comment(lib, "avcodec.lib")
#pragma comment(lib, "avutil.lib")

static int ReadStreamCallback(void* opaque, uint8_t* buf, int buf_size) {
    IStream* pStream = (IStream*)opaque;
    if (!pStream) return AVERROR_EOF;
    ULONG bytesRead = 0;
    HRESULT hr = pStream->Read(buf, (ULONG)buf_size, &bytesRead);
    if (FAILED(hr) || bytesRead == 0) return AVERROR_EOF;
    return (int)bytesRead;
}

static int64_t SeekStreamCallback(void* opaque, int64_t offset, int whence) {
    IStream* pStream = (IStream*)opaque;
    if (!pStream) return -1;
    if (whence == AVSEEK_SIZE) {
        STATSTG stat = {};
        if (SUCCEEDED(pStream->Stat(&stat, STATFLAG_NONAME))) {
            return (int64_t)stat.cbSize.QuadPart;
        }
        return -1;
    }
    LARGE_INTEGER liOffset;
    liOffset.QuadPart = offset;
    ULARGE_INTEGER uliNewPos = {};
    DWORD origin = STREAM_SEEK_SET;
    if (whence == SEEK_CUR) origin = STREAM_SEEK_CUR;
    else if (whence == SEEK_END) origin = STREAM_SEEK_END;
    if (FAILED(pStream->Seek(liOffset, origin, &uliNewPos))) return -1;
    return (int64_t)uliNewPos.QuadPart;
}

int main() {
    CoInitialize(nullptr);
    IStream* pStream = nullptr;
    HRESULT hr = SHCreateStreamOnFileEx(L"C:\\StarPlayer\\test_sample.mp4", STGM_READ | STGM_SHARE_DENY_NONE, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &pStream);
    if (FAILED(hr) || !pStream) {
        printf("Failed to open file as IStream: 0x%X\n", (unsigned int)hr);
        return 1;
    }
    printf("IStream opened OK\n");

    AVFormatContext* fmtCtx = avformat_alloc_context();
    const size_t bufSize = 32768;
    uint8_t* buf = (uint8_t*)av_malloc(bufSize);
    AVIOContext* avio = avio_alloc_context(buf, (int)bufSize, 0, pStream, ReadStreamCallback, nullptr, SeekStreamCallback);
    fmtCtx->pb = avio;

    int ret = avformat_open_input(&fmtCtx, nullptr, nullptr, nullptr);
    printf("avformat_open_input ret = %d\n", ret);

    if (ret == 0) {
        ret = avformat_find_stream_info(fmtCtx, nullptr);
        printf("avformat_find_stream_info ret = %d, nb_streams = %u\n", ret, fmtCtx->nb_streams);
        for (unsigned int i = 0; i < fmtCtx->nb_streams; i++) {
            printf("Stream #%d: type = %d\n", i, fmtCtx->streams[i]->codecpar->codec_type);
        }

        AVPacket* pkt = av_packet_alloc();
        int pktCount = 0;
        int retRead = 0;
        while ((retRead = av_read_frame(fmtCtx, pkt)) >= 0) {
            pktCount++;
            if (pktCount <= 10 || pktCount % 50 == 0) {
                printf("Packet #%d: stream=%d, pts=%lld, dts=%lld, size=%d\n",
                    pktCount, pkt->stream_index, (long long)pkt->pts, (long long)pkt->dts, pkt->size);
            }
            av_packet_unref(pkt);
        }
        printf("av_read_frame stopped with ret = %d, total packets = %d\n", retRead, pktCount);
        av_packet_free(&pkt);

        avformat_close_input(&fmtCtx);
    }

    avio_context_free(&avio);
    pStream->Release();
    CoUninitialize();
    return 0;
}
