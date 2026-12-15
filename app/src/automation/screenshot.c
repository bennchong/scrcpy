#include "screenshot.h"

#include <assert.h>
#include <limits.h>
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
sw_frame_to_rgb(const AVFrame *frame) {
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

SDL_Surface *
sc_screenshot_frame_to_rgb(const AVFrame *frame) {
    if (!frame->hw_frames_ctx) {
        return sw_frame_to_rgb(frame);
    }

    // Download the hardware frame to system memory
    AVFrame *sw_frame = av_frame_alloc();
    if (!sw_frame) {
        LOG_OOM();
        return NULL;
    }

    int r = av_hwframe_transfer_data(sw_frame, frame, 0);
    if (r < 0) {
        LOGE("Could not download hardware frame: %s", av_err2str(r));
        av_frame_free(&sw_frame);
        return NULL;
    }

    sw_frame->colorspace = frame->colorspace;
    sw_frame->color_range = frame->color_range;

    SDL_Surface *surface = sw_frame_to_rgb(sw_frame);
    av_frame_free(&sw_frame);
    return surface;
}

bool
sc_screenshot_save_surface(SDL_Surface *surface,
                           enum sc_screenshot_format format, const char *path) {
    assert(surface->format == SDL_PIXELFORMAT_RGB24);

    switch (format) {
        case SC_SCREENSHOT_FORMAT_PNG:
            return save_png(surface, path);
        case SC_SCREENSHOT_FORMAT_BMP:
            return save_bmp(surface, path);
    }

    assert(!"unexpected screenshot format");
    return false;
}

bool
sc_screenshot_save(const AVFrame *frame, enum sc_screenshot_format format,
                   const char *path) {
    SDL_Surface *surface = sc_screenshot_frame_to_rgb(frame);
    if (!surface) {
        return false;
    }

    bool ok = sc_screenshot_save_surface(surface, format, path);
    SDL_DestroySurface(surface);
    return ok;
}

static SDL_Surface *
convert_to_rgb24(SDL_Surface *surface) {
    SDL_Surface *rgb = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_RGB24);
    if (!rgb) {
        LOGE("Could not convert image: %s", SDL_GetError());
    }
    return rgb;
}

static SDL_Surface *
gray8_to_rgb24(const AVFrame *frame) {
    SDL_Surface *surface =
        SDL_CreateSurface(frame->width, frame->height, SDL_PIXELFORMAT_RGB24);
    if (!surface) {
        LOGE("Could not create surface: %s", SDL_GetError());
        return NULL;
    }

    for (int y = 0; y < frame->height; ++y) {
        const uint8_t *src = frame->data[0] + (size_t) y * frame->linesize[0];
        uint8_t *dst = (uint8_t *) surface->pixels + (size_t) y * surface->pitch;
        for (int x = 0; x < frame->width; ++x) {
            dst[3 * x] = dst[3 * x + 1] = dst[3 * x + 2] = src[x];
        }
    }

    return surface;
}

static SDL_Surface *
decoded_png_to_rgb24(const AVFrame *frame) {
    SDL_PixelFormat format;
    switch (frame->format) {
        case AV_PIX_FMT_RGB24:
            format = SDL_PIXELFORMAT_RGB24;
            break;
        case AV_PIX_FMT_RGBA:
            format = SDL_PIXELFORMAT_RGBA32;
            break;
        case AV_PIX_FMT_GRAY8:
            return gray8_to_rgb24(frame);
        default: {
            const char *name = av_get_pix_fmt_name(frame->format);
            LOGE("Unsupported PNG pixel format: %s",
                 name ? name : "(unknown)");
            return NULL;
        }
    }

    SDL_Surface *wrapper =
        SDL_CreateSurfaceFrom(frame->width, frame->height, format,
                              frame->data[0], frame->linesize[0]);
    if (!wrapper) {
        LOGE("Could not create surface: %s", SDL_GetError());
        return NULL;
    }

    // Copy (and convert if necessary), so that the result does not depend on
    // the frame
    SDL_Surface *rgb = convert_to_rgb24(wrapper);
    SDL_DestroySurface(wrapper);
    return rgb;
}

static SDL_Surface *
load_png(const char *path) {
    size_t size;
    void *data = SDL_LoadFile(path, &size);
    if (!data) {
        LOGE("Could not read %s: %s", path, SDL_GetError());
        return NULL;
    }

    SDL_Surface *result = NULL;
    AVCodecContext *ctx = NULL;
    AVPacket *packet = NULL;
    AVFrame *frame = NULL;

    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_PNG);
    if (!codec) {
        LOGE("PNG decoder not available");
        goto end;
    }

    if (size > INT_MAX) {
        LOGE("Image too large: %s", path);
        goto end;
    }

    ctx = avcodec_alloc_context3(codec);
    packet = av_packet_alloc();
    frame = av_frame_alloc();
    if (!ctx || !packet || !frame) {
        LOG_OOM();
        goto end;
    }

    int r = avcodec_open2(ctx, codec, NULL);
    if (r < 0) {
        LOGE("Could not open PNG decoder: %s", av_err2str(r));
        goto end;
    }

    r = av_new_packet(packet, size);
    if (r < 0) {
        LOG_OOM();
        goto end;
    }
    memcpy(packet->data, data, size);

    r = avcodec_send_packet(ctx, packet);
    if (r < 0) {
        LOGE("Could not decode %s: %s", path, av_err2str(r));
        goto end;
    }

    r = avcodec_receive_frame(ctx, frame);
    if (r < 0) {
        LOGE("Could not decode %s: %s", path, av_err2str(r));
        goto end;
    }

    result = decoded_png_to_rgb24(frame);

end:
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&ctx);
    SDL_free(data);
    return result;
}

static bool
has_extension(const char *path, const char *ext) {
    size_t len = strlen(path);
    size_t ext_len = strlen(ext);
    return len > ext_len && path[len - ext_len - 1] == '.'
        && !SDL_strcasecmp(&path[len - ext_len], ext);
}

SDL_Surface *
sc_screenshot_load(const char *path) {
    if (has_extension(path, "bmp")) {
        SDL_Surface *bmp = SDL_LoadBMP(path);
        if (!bmp) {
            LOGE("Could not load %s: %s", path, SDL_GetError());
            return NULL;
        }

        SDL_Surface *rgb = convert_to_rgb24(bmp);
        SDL_DestroySurface(bmp);
        return rgb;
    }

    return load_png(path);
}
