#include "screenshot.h"

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <libavcodec/avcodec.h>
#include <libavutil/error.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
#include <SDL3/SDL.h>

#include "interop/interop.h"
#include "util/log.h"

enum sc_screenshot_format
sc_screenshot_get_best_format(void) {
    if (avcodec_find_encoder(AV_CODEC_ID_PNG)) {
        return SC_SCREENSHOT_FORMAT_PNG;
    }
    return SC_SCREENSHOT_FORMAT_BMP;
}

const char *
sc_screenshot_format_extension(enum sc_screenshot_format format) {
    switch (format) {
        case SC_SCREENSHOT_FORMAT_PNG:
            return "png";
        case SC_SCREENSHOT_FORMAT_BMP:
            return "bmp";
    }

    assert(!"unexpected screenshot format");
    return "img";
}

static void
copy_plane(uint8_t *dst, int dst_pitch, const uint8_t *src, int src_pitch,
           int row_size, int rows) {
    for (int i = 0; i < rows; ++i) {
        memcpy(dst + (size_t) i * dst_pitch, src + (size_t) i * src_pitch,
               row_size);
    }
}

// Pack the frame planes into a contiguous buffer, in the layout expected by
// SDL_ConvertPixels() for a pitch equal to the frame width
static uint8_t *
pack_yuv(const AVFrame *frame, SDL_PixelFormat *out_format) {
    int w = frame->width;
    int h = frame->height;
    int cw = (w + 1) / 2;
    int ch = (h + 1) / 2;

    size_t y_size = (size_t) w * h;

    switch (frame->format) {
        case AV_PIX_FMT_YUV420P:
        case AV_PIX_FMT_YUVJ420P: {
            size_t c_size = (size_t) cw * ch;
            uint8_t *buf = malloc(y_size + 2 * c_size);
            if (!buf) {
                LOG_OOM();
                return NULL;
            }
            uint8_t *u = buf + y_size;
            uint8_t *v = u + c_size;
            copy_plane(buf, w, frame->data[0], frame->linesize[0], w, h);
            copy_plane(u, cw, frame->data[1], frame->linesize[1], cw, ch);
            copy_plane(v, cw, frame->data[2], frame->linesize[2], cw, ch);
            *out_format = SDL_PIXELFORMAT_IYUV;
            return buf;
        }
        case AV_PIX_FMT_NV12: {
            int uv_pitch = 2 * cw;
            size_t uv_size = (size_t) uv_pitch * ch;
            uint8_t *buf = malloc(y_size + uv_size);
            if (!buf) {
                LOG_OOM();
                return NULL;
            }
            copy_plane(buf, w, frame->data[0], frame->linesize[0], w, h);
            copy_plane(buf + y_size, uv_pitch, frame->data[1],
                       frame->linesize[1], uv_pitch, ch);
            *out_format = SDL_PIXELFORMAT_NV12;
            return buf;
        }
        default: {
            const char *name = av_get_pix_fmt_name(frame->format);
            LOGE("Screenshot: unsupported pixel format %s",
                 name ? name : "(unknown)");
            return NULL;
        }
    }
}

static SDL_Surface *
frame_to_rgb_surface(const AVFrame *frame) {
    SDL_PixelFormat src_format;
    uint8_t *yuv = pack_yuv(frame, &src_format);
    if (!yuv) {
        return NULL;
    }

    SDL_Surface *surface =
        SDL_CreateSurface(frame->width, frame->height, SDL_PIXELFORMAT_RGB24);
    if (!surface) {
        LOGE("Could not create surface: %s", SDL_GetError());
        free(yuv);
        return NULL;
    }

    SDL_Colorspace src_colorspace =
        sc_interop_to_sdl_color_space(frame->colorspace, frame->color_range);

    bool ok = SDL_ConvertPixelsAndColorspace(frame->width, frame->height,
                                             src_format, src_colorspace, 0,
                                             yuv, frame->width,
                                             SDL_PIXELFORMAT_RGB24,
                                             SDL_COLORSPACE_SRGB, 0,
                                             surface->pixels, surface->pitch);
    free(yuv);
    if (!ok) {
        LOGE("Could not convert frame to RGB: %s", SDL_GetError());
        SDL_DestroySurface(surface);
        return NULL;
    }

    return surface;
}

static bool
write_file(const char *path, const uint8_t *data, size_t size) {
    SDL_IOStream *io = SDL_IOFromFile(path, "wb");
    if (!io) {
        LOGE("Could not open %s: %s", path, SDL_GetError());
        return false;
    }

    size_t w = SDL_WriteIO(io, data, size);
    bool ok = SDL_CloseIO(io) && w == size;
    if (!ok) {
        LOGE("Could not write %s: %s", path, SDL_GetError());
    }
    return ok;
}

static bool
save_png(SDL_Surface *surface, const char *path) {
    const AVCodec *codec = avcodec_find_encoder(AV_CODEC_ID_PNG);
    if (!codec) {
        LOGE("PNG encoder not available");
        return false;
    }

    bool ret = false;
    AVCodecContext *ctx = NULL;
    AVFrame *frame = NULL;
    AVPacket *packet = NULL;

    ctx = avcodec_alloc_context3(codec);
    frame = av_frame_alloc();
    packet = av_packet_alloc();
    if (!ctx || !frame || !packet) {
        LOG_OOM();
        goto end;
    }

    ctx->width = surface->w;
    ctx->height = surface->h;
    ctx->pix_fmt = AV_PIX_FMT_RGB24;
    ctx->time_base = (AVRational) {1, 1};

    int r = avcodec_open2(ctx, codec, NULL);
    if (r < 0) {
        LOGE("Could not open PNG encoder: %s", av_err2str(r));
        goto end;
    }

    // Wrap the surface pixels without copy. The frame is not ref-counted, so
    // avcodec_send_frame() copies the data it needs.
    frame->format = AV_PIX_FMT_RGB24;
    frame->width = surface->w;
    frame->height = surface->h;
    frame->data[0] = surface->pixels;
    frame->linesize[0] = surface->pitch;

    r = avcodec_send_frame(ctx, frame);
    if (r < 0) {
        LOGE("Could not encode PNG: %s", av_err2str(r));
        goto end;
    }

    r = avcodec_receive_packet(ctx, packet);
    if (r < 0) {
        LOGE("Could not receive PNG packet: %s", av_err2str(r));
        goto end;
    }

    ret = write_file(path, packet->data, packet->size);

end:
    av_packet_free(&packet);
    if (frame) {
        // Not owned
        frame->data[0] = NULL;
        av_frame_free(&frame);
    }
    avcodec_free_context(&ctx);
    return ret;
}

static bool
save_bmp(SDL_Surface *surface, const char *path) {
    bool ok = SDL_SaveBMP(surface, path);
    if (!ok) {
        LOGE("Could not save %s: %s", path, SDL_GetError());
    }
    return ok;
}

bool
sc_screenshot_save(const AVFrame *frame, enum sc_screenshot_format format,
                   const char *path) {
    AVFrame *sw_frame = NULL;

    if (frame->hw_frames_ctx) {
        // Download the hardware frame to system memory
        sw_frame = av_frame_alloc();
        if (!sw_frame) {
            LOG_OOM();
            return false;
        }

        int r = av_hwframe_transfer_data(sw_frame, frame, 0);
        if (r < 0) {
            LOGE("Could not download hardware frame: %s", av_err2str(r));
            av_frame_free(&sw_frame);
            return false;
        }

        sw_frame->colorspace = frame->colorspace;
        sw_frame->color_range = frame->color_range;
        frame = sw_frame;
    }

    SDL_Surface *surface = frame_to_rgb_surface(frame);
    av_frame_free(&sw_frame);
    if (!surface) {
        return false;
    }

    bool ok;
    switch (format) {
        case SC_SCREENSHOT_FORMAT_PNG:
            ok = save_png(surface, path);
            break;
        case SC_SCREENSHOT_FORMAT_BMP:
            ok = save_bmp(surface, path);
            break;
        default:
            assert(!"unexpected screenshot format");
            ok = false;
    }

    SDL_DestroySurface(surface);
    return ok;
}
