// hevcdec.c - tiny C wrapper around FFmpeg's HEVC decoder (built with MinGW, loaded by xdrcamsrc.dll)
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define EXPORT __declspec(dllexport)

typedef struct {
    AVCodecContext* ctx;
    AVCodecParserContext* parser;
    AVPacket* pkt;
    AVFrame* frame;
    struct SwsContext* sws;
    int sw, sh, sfmt;
} Dec;

EXPORT void* hevc_create(void)
{
    const AVCodec* c = avcodec_find_decoder(AV_CODEC_ID_HEVC);
    if (!c) return NULL;
    Dec* d = (Dec*)calloc(1, sizeof(Dec));
    d->ctx = avcodec_alloc_context3(c);
    d->ctx->thread_count = 2;
    d->ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
    d->ctx->flags2 |= AV_CODEC_FLAG2_FAST;
    if (avcodec_open2(d->ctx, c, NULL) < 0) { free(d); return NULL; }
    d->pkt = av_packet_alloc();
    d->frame = av_frame_alloc();
    return d;
}

// Feed one access unit (Annex B). Returns 1 and fills NV12 (w*h luma then w*h/2 interleaved chroma, 8-bit)
// if a picture came out, 0 if none yet, <0 on error. out must hold w*h*3/2 bytes for the stream size.
EXPORT int hevc_decode_nv12(void* h, const uint8_t* data, int size, uint8_t* out, int out_cap, int* ow, int* oh)
{
    Dec* d = (Dec*)h;
    d->pkt->data = (uint8_t*)data;
    d->pkt->size = size;
    int r = avcodec_send_packet(d->ctx, d->pkt);
    if (r < 0) return r;
    r = avcodec_receive_frame(d->ctx, d->frame);
    if (r == AVERROR(EAGAIN)) return 0;
    if (r < 0) return r;
    int w = d->frame->width, hh = d->frame->height;
    if (w * hh * 3 / 2 > out_cap) { av_frame_unref(d->frame); return -1000; }
    if (!d->sws || d->sw != w || d->sh != hh || d->sfmt != d->frame->format) {
        if (d->sws) sws_freeContext(d->sws);
        d->sws = sws_getContext(w, hh, d->frame->format, w, hh, AV_PIX_FMT_NV12, SWS_POINT, NULL, NULL, NULL);
        d->sw = w; d->sh = hh; d->sfmt = d->frame->format;
        if (!d->sws) { av_frame_unref(d->frame); return -1001; }
    }
    uint8_t* dst[4] = { out, out + w * hh, NULL, NULL };
    int dls[4] = { w, w, 0, 0 };
    sws_scale(d->sws, (const uint8_t* const*)d->frame->data, d->frame->linesize, 0, hh, dst, dls);
    *ow = w; *oh = hh;
    av_frame_unref(d->frame);
    return 1;
}

// Feed arbitrary stream bytes (small chunks, <= one access unit each). Uses the parser to find AU borders.
EXPORT int hevc_decode_stream(void* h, const uint8_t* data, int size, uint8_t* out, int out_cap, int* ow, int* oh)
{
    Dec* d = (Dec*)h;
    if (!d->parser) d->parser = av_parser_init(AV_CODEC_ID_HEVC);
    int got = 0;
    while (size > 0) {
        uint8_t* pd = NULL; int ps = 0;
        int used = av_parser_parse2(d->parser, d->ctx, &pd, &ps, data, size, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
        data += used; size -= used;
        if (ps > 0) {
            int r = hevc_decode_nv12(h, pd, ps, out, out_cap, ow, oh);
            if (r == 1) got = 1;
        }
    }
    return got;
}

EXPORT void hevc_destroy(void* h)
{
    Dec* d = (Dec*)h;
    if (!d) return;
    if (d->sws) sws_freeContext(d->sws);
    av_frame_free(&d->frame);
    av_packet_free(&d->pkt);
    avcodec_free_context(&d->ctx);
    free(d);
}
