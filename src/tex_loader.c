#include "tex_loader.h"
#include <windows.h>
#include <objbase.h>
#include <GL/gl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t GdiplusVersion;
    void *DebugEventCallback;
    BOOL SuppressBackgroundThread;
    BOOL SuppressExternalCodecs;
} GdiplusStartupInputC;

typedef struct {
    uint32_t Width;
    uint32_t Height;
    int32_t Stride;
    int32_t PixelFormat;
    void *Scan0;
    uintptr_t Reserved;
} BitmapDataC;

typedef struct {
    int32_t X, Y, Width, Height;
} GpRectC;

extern int __stdcall GdiplusStartup(ULONG_PTR *token, const GdiplusStartupInputC *in, void *out);
extern void __stdcall GdiplusShutdown(ULONG_PTR token);
extern int __stdcall GdipCreateBitmapFromFile(const WCHAR *filename, void **bitmap);
extern int __stdcall GdipCreateBitmapFromStream(IStream *stream, void **bitmap);
extern int __stdcall GdipBitmapLockBits(void *bitmap, const GpRectC *rect, uint32_t flags, int32_t format, BitmapDataC *locked);
extern int __stdcall GdipBitmapUnlockBits(void *bitmap, BitmapDataC *locked);
extern int __stdcall GdipGetImageWidth(void *image, uint32_t *w);
extern int __stdcall GdipGetImageHeight(void *image, uint32_t *h);
extern int __stdcall GdipDisposeImage(void *image);

#define GP_IMAGE_LOCK_READ 1
#define GP_PIXFMT_32BPP_ARGB 0x26200A

static ULONG_PTR g_gdip_token = 0;
static bool g_gdip_active = false;

void tex_loader_init(void) {
    if (g_gdip_active) return;
    GdiplusStartupInputC inp = {1, NULL, FALSE, FALSE};
    if (GdiplusStartup(&g_gdip_token, &inp, NULL) == 0) {
        g_gdip_active = true;
    }
}

void tex_loader_shutdown(void) {
    if (g_gdip_active) {
        GdiplusShutdown(g_gdip_token);
        g_gdip_token = 0;
        g_gdip_active = false;
    }
}

static unsigned int upload_rgba_gl_ex(const uint8_t *rgba, int w, int h, bool clamp_edge) {
    if (!rgba || w <= 0 || h <= 0) return 0;
    if (!wglGetCurrentContext()) return 0;

    GLuint tid = 0;
    glGenTextures(1, &tid);
    glBindTexture(GL_TEXTURE_2D, tid);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    GLint wrap = clamp_edge ? 0x812F : GL_REPEAT; /* GL_CLAMP_TO_EDGE when supported */
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    return (unsigned int)tid;
}

static unsigned int upload_rgba_gl(const uint8_t *rgba, int w, int h) {
    return upload_rgba_gl_ex(rgba, w, h, false);
}

static void dilate_foliage_alpha_edges(uint8_t *rgba, int w, int h) {
    /* Bleed opaque foliage green RGB into alpha=0 pixels so GL_LINEAR edges have zero white fringe */
    size_t px_bytes = (size_t)w * (size_t)h * 4u;
    uint8_t *tmp = (uint8_t *)malloc(px_bytes);
    if (!tmp) return;

    for (int pass = 0; pass < 3; pass++) {
        memcpy(tmp, rgba, px_bytes);
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                size_t idx = ((size_t)y * (size_t)w + (size_t)x) * 4u;
                if (tmp[idx + 3] >= 24) continue;
                int sr = 0, sg = 0, sb = 0, cnt = 0;
                for (int dy = -1; dy <= 1; dy++) {
                    int ny = y + dy;
                    if (ny < 0 || ny >= h) continue;
                    for (int dx = -1; dx <= 1; dx++) {
                        int nx = x + dx;
                        if (nx < 0 || nx >= w || (dx == 0 && dy == 0)) continue;
                        size_t nidx = ((size_t)ny * (size_t)w + (size_t)nx) * 4u;
                        if (tmp[nidx + 3] >= 24) {
                            sr += tmp[nidx + 0];
                            sg += tmp[nidx + 1];
                            sb += tmp[nidx + 2];
                            cnt++;
                        }
                    }
                }
                if (cnt > 0) {
                    rgba[idx + 0] = (uint8_t)(sr / cnt);
                    rgba[idx + 1] = (uint8_t)(sg / cnt);
                    rgba[idx + 2] = (uint8_t)(sb / cnt);
                } else if (pass == 0) {
                    /* Replace bright white/grey transparent interior with deep grass green */
                    rgba[idx + 0] = 52;
                    rgba[idx + 1] = 105;
                    rgba[idx + 2] = 22;
                }
            }
        }
    }
    free(tmp);
}

static unsigned int extract_gp_bitmap_to_gl_ex(void *gp_bmp, bool foliage) {
    if (!gp_bmp) return 0;
    uint32_t w = 0, h = 0;
    if (GdipGetImageWidth(gp_bmp, &w) != 0 || GdipGetImageHeight(gp_bmp, &h) != 0 || w == 0 || h == 0) {
        GdipDisposeImage(gp_bmp);
        return 0;
    }

    GpRectC rc = {0, 0, (int32_t)w, (int32_t)h};
    BitmapDataC bd;
    memset(&bd, 0, sizeof(bd));
    if (GdipBitmapLockBits(gp_bmp, &rc, GP_IMAGE_LOCK_READ, GP_PIXFMT_32BPP_ARGB, &bd) != 0) {
        GdipDisposeImage(gp_bmp);
        return 0;
    }

    uint8_t *rgba = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
    unsigned int tid = 0;
    if (rgba) {
        const uint8_t *src_base = (const uint8_t *)bd.Scan0;
        for (uint32_t y = 0; y < h; y++) {
            const uint8_t *row = src_base + (ptrdiff_t)y * (ptrdiff_t)bd.Stride;
            uint8_t *dst = rgba + (size_t)y * (size_t)w * 4u;
            for (uint32_t x = 0; x < w; x++) {
                /* GDI+ 32bppARGB in little-endian memory is B, G, R, A */
                dst[x * 4 + 0] = row[x * 4 + 2];
                dst[x * 4 + 1] = row[x * 4 + 1];
                dst[x * 4 + 2] = row[x * 4 + 0];
                dst[x * 4 + 3] = row[x * 4 + 3];
            }
        }
        if (foliage) {
            dilate_foliage_alpha_edges(rgba, (int)w, (int)h);
        }
        tid = upload_rgba_gl_ex(rgba, (int)w, (int)h, foliage);
        free(rgba);
    }

    GdipBitmapUnlockBits(gp_bmp, &bd);
    GdipDisposeImage(gp_bmp);
    return tid;
}

static unsigned int extract_gp_bitmap_to_gl(void *gp_bmp) {
    return extract_gp_bitmap_to_gl_ex(gp_bmp, false);
}

static unsigned int try_load_tga_memory(const uint8_t *data, size_t len) {
    if (!data || len < 18) return 0;
    uint8_t id_len = data[0];
    uint8_t cmap_type = data[1];
    uint8_t img_type = data[2];
    int w = data[12] | (data[13] << 8);
    int h = data[14] | (data[15] << 8);
    int bpp = data[16];
    uint8_t desc = data[17];

    if (cmap_type != 0 || (img_type != 2 && img_type != 10) || w <= 0 || h <= 0) return 0;
    if (bpp != 24 && bpp != 32) return 0;

    size_t pos = 18u + (size_t)id_len;
    if (pos >= len) return 0;
    int bytes_pp = bpp / 8;
    size_t total_px = (size_t)w * (size_t)h;
    uint8_t *rgba = (uint8_t *)malloc(total_px * 4u);
    if (!rgba) return 0;

    bool top_origin = (desc & 0x20) != 0;
    size_t px_i = 0;

    if (img_type == 2) {
        if (pos + total_px * (size_t)bytes_pp > len) { free(rgba); return 0; }
        for (size_t i = 0; i < total_px; i++) {
            int x = (int)(i % (size_t)w);
            int y = (int)(i / (size_t)w);
            int dy = top_origin ? y : (h - 1 - y);
            size_t di = ((size_t)dy * (size_t)w + (size_t)x) * 4u;
            const uint8_t *sp = data + pos + i * (size_t)bytes_pp;
            rgba[di + 0] = sp[2];
            rgba[di + 1] = sp[1];
            rgba[di + 2] = sp[0];
            rgba[di + 3] = (bytes_pp == 4) ? sp[3] : 255;
        }
    } else {
        while (px_i < total_px && pos < len) {
            uint8_t pkt = data[pos++];
            int cnt = (pkt & 0x7F) + 1;
            if (pkt & 0x80) {
                if (pos + (size_t)bytes_pp > len) { free(rgba); return 0; }
                const uint8_t *sp = data + pos;
                pos += (size_t)bytes_pp;
                for (int k = 0; k < cnt && px_i < total_px; k++, px_i++) {
                    int x = (int)(px_i % (size_t)w);
                    int y = (int)(px_i / (size_t)w);
                    int dy = top_origin ? y : (h - 1 - y);
                    size_t di = ((size_t)dy * (size_t)w + (size_t)x) * 4u;
                    rgba[di + 0] = sp[2];
                    rgba[di + 1] = sp[1];
                    rgba[di + 2] = sp[0];
                    rgba[di + 3] = (bytes_pp == 4) ? sp[3] : 255;
                }
            } else {
                if (pos + (size_t)cnt * (size_t)bytes_pp > len) { free(rgba); return 0; }
                for (int k = 0; k < cnt && px_i < total_px; k++, px_i++) {
                    const uint8_t *sp = data + pos;
                    pos += (size_t)bytes_pp;
                    int x = (int)(px_i % (size_t)w);
                    int y = (int)(px_i / (size_t)w);
                    int dy = top_origin ? y : (h - 1 - y);
                    size_t di = ((size_t)dy * (size_t)w + (size_t)x) * 4u;
                    rgba[di + 0] = sp[2];
                    rgba[di + 1] = sp[1];
                    rgba[di + 2] = sp[0];
                    rgba[di + 3] = (bytes_pp == 4) ? sp[3] : 255;
                }
            }
        }
    }

    unsigned int tid = upload_rgba_gl(rgba, w, h);
    free(rgba);
    return tid;
}

unsigned int tex_load_from_memory(const uint8_t *data, size_t len) {
    if (!data || len == 0 || !wglGetCurrentContext()) return 0;
    tex_loader_init();

    if (g_gdip_active) {
        HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, len);
        if (hmem) {
            void *dst = GlobalLock(hmem);
            if (dst) {
                memcpy(dst, data, len);
                GlobalUnlock(hmem);
                IStream *stream = NULL;
                if (SUCCEEDED(CreateStreamOnHGlobal(hmem, TRUE, &stream)) && stream) {
                    void *gp_bmp = NULL;
                    int st = GdipCreateBitmapFromStream(stream, &gp_bmp);
                    stream->lpVtbl->Release(stream);
                    if (st == 0 && gp_bmp) {
                        return extract_gp_bitmap_to_gl(gp_bmp);
                    }
                } else {
                    GlobalFree(hmem);
                }
            } else {
                GlobalFree(hmem);
            }
        }
    }

    return try_load_tga_memory(data, len);
}

unsigned int tex_load_foliage_from_memory(const uint8_t *data, size_t len) {
    if (!data || len == 0 || !wglGetCurrentContext()) return 0;
    tex_loader_init();

    if (g_gdip_active) {
        HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, len);
        if (hmem) {
            void *dst = GlobalLock(hmem);
            if (dst) {
                memcpy(dst, data, len);
                GlobalUnlock(hmem);
                IStream *stream = NULL;
                if (SUCCEEDED(CreateStreamOnHGlobal(hmem, TRUE, &stream)) && stream) {
                    void *gp_bmp = NULL;
                    int st = GdipCreateBitmapFromStream(stream, &gp_bmp);
                    stream->lpVtbl->Release(stream);
                    if (st == 0 && gp_bmp) {
                        return extract_gp_bitmap_to_gl_ex(gp_bmp, true);
                    }
                } else {
                    GlobalFree(hmem);
                }
            } else {
                GlobalFree(hmem);
            }
        }
    }
    return 0;
}

unsigned int tex_load_from_file(const char *filepath) {
    if (!filepath || !filepath[0] || !wglGetCurrentContext()) return 0;
    tex_loader_init();

    char norm_path[MAX_PATH * 2];
    snprintf(norm_path, sizeof(norm_path), "%s", filepath);
    for (int i = 0; norm_path[i]; i++) {
        if (norm_path[i] == '/') norm_path[i] = '\\';
    }

    if (g_gdip_active) {
        WCHAR wpath[MAX_PATH * 2];
        if (MultiByteToWideChar(CP_UTF8, 0, norm_path, -1, wpath, MAX_PATH * 2) > 0 ||
            MultiByteToWideChar(CP_ACP, 0, norm_path, -1, wpath, MAX_PATH * 2) > 0) {
            void *gp_bmp = NULL;
            if (GdipCreateBitmapFromFile(wpath, &gp_bmp) == 0 && gp_bmp) {
                return extract_gp_bitmap_to_gl(gp_bmp);
            }
        }
    }

    FILE *fp = fopen(norm_path, "rb");
    if (!fp) return 0;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 64 * 1024 * 1024) { fclose(fp); return 0; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) { fclose(fp); return 0; }
    if (fread(buf, 1, (size_t)sz, fp) != (size_t)sz) { free(buf); fclose(fp); return 0; }
    fclose(fp);
    unsigned int tid = try_load_tga_memory(buf, (size_t)sz);
    free(buf);
    return tid;
}

unsigned int tex_load_relative(const char *model_path, const char *tex_ref) {
    if (!tex_ref || !tex_ref[0]) return 0;

    /* 1. Try direct path first */
    unsigned int tid = tex_load_from_file(tex_ref);
    if (tid) return tid;

    if (!model_path || !model_path[0]) return 0;

    /* Extract model directory */
    char dir[MAX_PATH];
    snprintf(dir, sizeof(dir), "%s", model_path);
    char *s1 = strrchr(dir, '\\');
    char *s2 = strrchr(dir, '/');
    char *sep = (s1 > s2) ? s1 : s2;
    if (sep) *(sep + 1) = '\0';
    else dir[0] = '\0';

    /* 2. Try model_dir + tex_ref */
    char cand[MAX_PATH * 2];
    snprintf(cand, sizeof(cand), "%s%s", dir, tex_ref);
    tid = tex_load_from_file(cand);
    if (tid) return tid;

    /* 3. Extract basename of tex_ref (handles absolute paths from another PC inside FBX/MTL) */
    const char *b1 = strrchr(tex_ref, '\\');
    const char *b2 = strrchr(tex_ref, '/');
    const char *base = tex_ref;
    if (b1 && b1 + 1 > base) base = b1 + 1;
    if (b2 && b2 + 1 > base) base = b2 + 1;

    snprintf(cand, sizeof(cand), "%s%s", dir, base);
    tid = tex_load_from_file(cand);
    if (tid) return tid;

    /* 4. Try common texture subfolders */
    const char *subdirs[] = {"textures\\", "Textures\\", "..\\textures\\", "maps\\", "sourceimages\\"};
    for (int i = 0; i < 5; i++) {
        snprintf(cand, sizeof(cand), "%s%s%s", dir, subdirs[i], base);
        tid = tex_load_from_file(cand);
        if (tid) return tid;
    }

    return 0;
}
