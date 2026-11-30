#include "sky_shadow.h"
#include <windows.h>
#include <GL/gl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* OpenGL 1.4 / FBO constants */
#ifndef GL_TEXTURE0
#define GL_TEXTURE0 0x84C0
#endif
#ifndef GL_TEXTURE1
#define GL_TEXTURE1 0x84C1
#endif
#ifndef GL_DEPTH_COMPONENT
#define GL_DEPTH_COMPONENT 0x1902
#endif
#ifndef GL_DEPTH_COMPONENT24
#define GL_DEPTH_COMPONENT24 0x81A6
#endif
#ifndef GL_CLAMP_TO_BORDER
#define GL_CLAMP_TO_BORDER 0x812D
#endif
#ifndef GL_TEXTURE_COMPARE_MODE
#define GL_TEXTURE_COMPARE_MODE 0x884C
#endif
#ifndef GL_COMPARE_R_TO_TEXTURE
#define GL_COMPARE_R_TO_TEXTURE 0x884E
#endif
#ifndef GL_TEXTURE_COMPARE_FUNC
#define GL_TEXTURE_COMPARE_FUNC 0x884D
#endif
#ifndef GL_DEPTH_TEXTURE_MODE
#define GL_DEPTH_TEXTURE_MODE 0x884B
#endif
#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER 0x8D40
#endif
#ifndef GL_DEPTH_ATTACHMENT
#define GL_DEPTH_ATTACHMENT 0x8D00
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#endif

typedef void (APIENTRY *PFN_GLACTIVETEXTURE)(GLenum texture);
typedef void (APIENTRY *PFN_GLGENFRAMEBUFFERS)(GLsizei n, GLuint *ids);
typedef void (APIENTRY *PFN_GLDELETEFRAMEBUFFERS)(GLsizei n, const GLuint *ids);
typedef void (APIENTRY *PFN_GLBINDFRAMEBUFFER)(GLenum target, GLuint fb);
typedef void (APIENTRY *PFN_GLFRAMEBUFFERTEXTURE2D)(GLenum target, GLenum att, GLenum textarget, GLuint tex, GLint level);
typedef GLenum (APIENTRY *PFN_GLCHECKFRAMEBUFFERSTATUS)(GLenum target);

static PFN_GLACTIVETEXTURE p_glActiveTexture = NULL;
static PFN_GLGENFRAMEBUFFERS p_glGenFramebuffers = NULL;
static PFN_GLDELETEFRAMEBUFFERS p_glDeleteFramebuffers = NULL;
static PFN_GLBINDFRAMEBUFFER p_glBindFramebuffer = NULL;
static PFN_GLFRAMEBUFFERTEXTURE2D p_glFramebufferTexture2D = NULL;
static PFN_GLCHECKFRAMEBUFFERSTATUS p_glCheckFramebufferStatus = NULL;

static float hash2_sky(int x, int y, int period) {
    int wx = ((x % period) + period) % period;
    int wy = ((y % period) + period) % period;
    unsigned int n = (unsigned int)wx * 374761393u + (unsigned int)wy * 668265263u;
    n = (n ^ (n >> 13)) * 1274126177u;
    return (float)((n ^ (n >> 16)) & 0xFFFFu) / 65535.0f;
}

static float tile_noise(float x, float y, int period) {
    int ix = (int)floorf(x);
    int iy = (int)floorf(y);
    float fx = x - (float)ix;
    float fy = y - (float)iy;
    float ux = fx * fx * (3.0f - 2.0f * fx);
    float uy = fy * fy * (3.0f - 2.0f * fy);

    float a = hash2_sky(ix, iy, period);
    float b = hash2_sky(ix + 1, iy, period);
    float c = hash2_sky(ix, iy + 1, period);
    float d = hash2_sky(ix + 1, iy + 1, period);
    return (a + (b - a) * ux) + ((c + (d - c) * ux) - (a + (b - a) * ux)) * uy;
}

static float fbm_clouds(float u, float v) {
    float val = 0.0f;
    val += tile_noise(u * 4.0f,  v * 4.0f,  4)  * 0.50f;
    val += tile_noise(u * 8.0f,  v * 8.0f,  8)  * 0.28f;
    val += tile_noise(u * 16.0f, v * 16.0f, 16) * 0.14f;
    val += tile_noise(u * 32.0f, v * 32.0f, 32) * 0.08f;
    return val;
}

static void recompute_atmosphere(SkySystem *sky) {
    float el = DEG2RAD(sky->sun_elevation);
    float az = DEG2RAD(sky->sun_azimuth);
    sky->sun_dir = v3_norm(v3(
        cosf(el) * sinf(az),
        sinf(el),
        cosf(el) * cosf(az)
    ));

    /* Smooth factor: 0 = golden hour/sunset (5 deg), 1 = bright daylight (55+ deg) */
    float day_t = (sky->sun_elevation - 5.0f) / 50.0f;
    if (day_t < 0.0f) day_t = 0.0f;
    if (day_t > 1.0f) day_t = 1.0f;

    Vec3 zen_low  = v3(0.10f, 0.16f, 0.36f);
    Vec3 zen_high = v3(0.11f, 0.34f, 0.72f);
    sky->zenith_color = v3_lerp(zen_low, zen_high, day_t);

    Vec3 mid_low  = v3(0.38f, 0.36f, 0.54f);
    Vec3 mid_high = v3(0.36f, 0.60f, 0.88f);
    sky->mid_sky_color = v3_lerp(mid_low, mid_high, day_t);

    Vec3 hor_low  = v3(0.92f, 0.52f, 0.34f);
    Vec3 hor_high = v3(0.72f, 0.82f, 0.92f);
    sky->horizon_color = v3_lerp(hor_low, hor_high, day_t);

    Vec3 sun_low  = v3(1.00f, 0.58f, 0.30f);
    Vec3 sun_high = v3(1.00f, 0.96f, 0.86f);
    sky->sun_color = v3_lerp(sun_low, sun_high, day_t);

    /* Sky hemisphere ambient + subtle red-earth ground bounce */
    sky->sky_ambient   = v3_lerp(v3(0.22f, 0.22f, 0.30f), v3(0.26f, 0.34f, 0.46f), day_t);
    sky->ground_bounce = v3_lerp(v3(0.18f, 0.10f, 0.08f), v3(0.22f, 0.13f, 0.11f), day_t);
}

void sky_init(SkySystem *sky) {
    memset(sky, 0, sizeof(*sky));
    sky->sun_elevation = 38.0f;
    sky->sun_azimuth = 42.0f;
    sky->clouds_enabled = true;
    sky->shadows_enabled = true;
    sky->light_vp = m4_identity();
    recompute_atmosphere(sky);
}

void sky_init_gl(SkySystem *sky) {
    /* 1. Generate seamless RGBA cloud texture (256x256) */
    const int S = 256;
    unsigned char *pix = (unsigned char *)malloc((size_t)(S * S * 4));
    if (pix) {
        for (int y = 0; y < S; y++) {
            for (int x = 0; x < S; x++) {
                float u = (float)x / (float)S;
                float v = (float)y / (float)S;
                float n = fbm_clouds(u, v);
                /* Sculpt fluffy cloud puffs */
                float cov = (n - 0.48f) / 0.32f;
                if (cov < 0.0f) cov = 0.0f;
                if (cov > 1.0f) cov = 1.0f;
                cov = cov * cov * (3.0f - 2.0f * cov);

                float shade = 0.78f + n * 0.22f;
                if (shade > 1.0f) shade = 1.0f;

                int idx = (y * S + x) * 4;
                pix[idx + 0] = (unsigned char)(shade * 255.0f);
                pix[idx + 1] = (unsigned char)(shade * 253.0f);
                pix[idx + 2] = (unsigned char)(shade * 250.0f);
                pix[idx + 3] = (unsigned char)(cov * 215.0f);
            }
        }
        glGenTextures(1, &sky->cloud_tex);
        glBindTexture(GL_TEXTURE_2D, sky->cloud_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, S, S, 0, GL_RGBA, GL_UNSIGNED_BYTE, pix);
        free(pix);
    }

    /* 2. Load OpenGL multitexture + FBO extensions for hardware shadow map */
    p_glActiveTexture = (PFN_GLACTIVETEXTURE)(void *)wglGetProcAddress("glActiveTexture");
    if (!p_glActiveTexture) p_glActiveTexture = (PFN_GLACTIVETEXTURE)(void *)wglGetProcAddress("glActiveTextureARB");

    p_glGenFramebuffers = (PFN_GLGENFRAMEBUFFERS)(void *)wglGetProcAddress("glGenFramebuffers");
    p_glDeleteFramebuffers = (PFN_GLDELETEFRAMEBUFFERS)(void *)wglGetProcAddress("glDeleteFramebuffers");
    p_glBindFramebuffer = (PFN_GLBINDFRAMEBUFFER)(void *)wglGetProcAddress("glBindFramebuffer");
    p_glFramebufferTexture2D = (PFN_GLFRAMEBUFFERTEXTURE2D)(void *)wglGetProcAddress("glFramebufferTexture2D");
    p_glCheckFramebufferStatus = (PFN_GLCHECKFRAMEBUFFERSTATUS)(void *)wglGetProcAddress("glCheckFramebufferStatus");

    if (!p_glGenFramebuffers) {
        p_glGenFramebuffers = (PFN_GLGENFRAMEBUFFERS)(void *)wglGetProcAddress("glGenFramebuffersEXT");
        p_glDeleteFramebuffers = (PFN_GLDELETEFRAMEBUFFERS)(void *)wglGetProcAddress("glDeleteFramebuffersEXT");
        p_glBindFramebuffer = (PFN_GLBINDFRAMEBUFFER)(void *)wglGetProcAddress("glBindFramebufferEXT");
        p_glFramebufferTexture2D = (PFN_GLFRAMEBUFFERTEXTURE2D)(void *)wglGetProcAddress("glFramebufferTexture2DEXT");
        p_glCheckFramebufferStatus = (PFN_GLCHECKFRAMEBUFFERSTATUS)(void *)wglGetProcAddress("glCheckFramebufferStatusEXT");
    }

    sky->shadow_supported = false;
    if (p_glActiveTexture && p_glGenFramebuffers && p_glBindFramebuffer &&
        p_glFramebufferTexture2D && p_glCheckFramebufferStatus) {
        glGenTextures(1, &sky->shadow_tex);
        glBindTexture(GL_TEXTURE_2D, sky->shadow_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, SHADOW_MAP_SIZE, SHADOW_MAP_SIZE,
                     0, GL_DEPTH_COMPONENT, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
        float border[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, border);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_R_TO_TEXTURE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
        glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE, GL_LUMINANCE);

        p_glGenFramebuffers(1, &sky->shadow_fbo);
        p_glBindFramebuffer(GL_FRAMEBUFFER, sky->shadow_fbo);
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
        p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, sky->shadow_tex, 0);

        GLenum status = p_glCheckFramebufferStatus(GL_FRAMEBUFFER);
        p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDrawBuffer(GL_BACK);
        glReadBuffer(GL_BACK);

        if (status == GL_FRAMEBUFFER_COMPLETE) {
            sky->shadow_supported = true;
        }
    }
}

void sky_free(SkySystem *sky) {
    if (sky->cloud_tex) {
        glDeleteTextures(1, &sky->cloud_tex);
        sky->cloud_tex = 0;
    }
    if (sky->shadow_tex) {
        glDeleteTextures(1, &sky->shadow_tex);
        sky->shadow_tex = 0;
    }
    if (sky->shadow_fbo && p_glDeleteFramebuffers) {
        p_glDeleteFramebuffers(1, &sky->shadow_fbo);
        sky->shadow_fbo = 0;
    }
}

void sky_update(SkySystem *sky, float dt) {
    sky->cloud_time += dt;
    recompute_atmosphere(sky);
}

static Vec3 eval_sky_color(const SkySystem *sky, Vec3 dir) {
    float y = dir.y;
    Vec3 base;
    if (y >= 0.0f) {
        if (y < 0.25f) {
            float t = y / 0.25f;
            base = v3_lerp(sky->horizon_color, sky->mid_sky_color, t);
        } else {
            float t = (y - 0.25f) / 0.75f;
            t = sqrtf(t);
            base = v3_lerp(sky->mid_sky_color, sky->zenith_color, t);
        }
    } else {
        float t = -y * 3.0f;
        if (t > 1.0f) t = 1.0f;
        base = v3_lerp(sky->horizon_color, v3(0.28f, 0.14f, 0.12f), t);
    }

    /* Mie solar scattering halo */
    float sdot = v3_dot(dir, sky->sun_dir);
    if (sdot > 0.0f) {
        float halo = powf(sdot, 6.0f) * 0.35f;
        float corona = powf(sdot, 64.0f) * 0.55f;
        float glow = halo + corona;
        base.x += sky->sun_color.x * glow;
        base.y += sky->sun_color.y * glow;
        base.z += sky->sun_color.z * glow;
        if (base.x > 1.0f) base.x = 1.0f;
        if (base.y > 1.0f) base.y = 1.0f;
        if (base.z > 1.0f) base.z = 1.0f;
    }
    return base;
}

static float g_sky_dome_buf[16 * 32 * 6 * 6];
static float g_sky_cached_el = -999.0f;
static float g_sky_cached_az = -999.0f;

static void rebuild_sky_dome_cache(const SkySystem *sky) {
    const int stacks = 16;
    const int slices = 32;
    const float R = 160.0f;
    float *dst = g_sky_dome_buf;

    for (int i = 0; i < stacks; i++) {
        float phi0 = -0.25f + ((float)M_PI * 0.5f + 0.25f) * (float)i / (float)stacks;
        float phi1 = -0.25f + ((float)M_PI * 0.5f + 0.25f) * (float)(i + 1) / (float)stacks;
        float cp0 = cosf(phi0), sp0 = sinf(phi0);
        float cp1 = cosf(phi1), sp1 = sinf(phi1);
        for (int j = 0; j < slices; j++) {
            float th0 = 2.0f * (float)M_PI * (float)j / (float)slices;
            float th1 = 2.0f * (float)M_PI * (float)(j + 1) / (float)slices;

            Vec3 d00 = v3(cp0 * cosf(th0), sp0, cp0 * sinf(th0));
            Vec3 d10 = v3(cp1 * cosf(th0), sp1, cp1 * sinf(th0));
            Vec3 d11 = v3(cp1 * cosf(th1), sp1, cp1 * sinf(th1));
            Vec3 d01 = v3(cp0 * cosf(th1), sp0, cp0 * sinf(th1));

            Vec3 c00 = eval_sky_color(sky, d00);
            Vec3 c10 = eval_sky_color(sky, d10);
            Vec3 c11 = eval_sky_color(sky, d11);
            Vec3 c01 = eval_sky_color(sky, d01);

            Vec3 tri_d[6] = {d00, d10, d11, d00, d11, d01};
            Vec3 tri_c[6] = {c00, c10, c11, c00, c11, c01};
            for (int k = 0; k < 6; k++) {
                *dst++ = tri_d[k].x * R; *dst++ = tri_d[k].y * R; *dst++ = tri_d[k].z * R;
                *dst++ = tri_c[k].x;     *dst++ = tri_c[k].y;     *dst++ = tri_c[k].z;
            }
        }
    }
    g_sky_cached_el = sky->sun_elevation;
    g_sky_cached_az = sky->sun_azimuth;
}

void sky_draw_dome_and_clouds(const SkySystem *sky, Vec3 cam_pos) {
    glDisable(GL_LIGHTING);
    glDisable(GL_FOG);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);

    /* 1. Cached Atmospheric Sky Dome centered on camera */
    if (g_sky_cached_el != sky->sun_elevation || g_sky_cached_az != sky->sun_azimuth) {
        rebuild_sky_dome_cache(sky);
    }

    glPushMatrix();
    glTranslatef(cam_pos.x, cam_pos.y, cam_pos.z);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_FLOAT, 24, g_sky_dome_buf);
    glColorPointer(3, GL_FLOAT, 24, g_sky_dome_buf + 3);
    glDrawArrays(GL_TRIANGLES, 0, 16 * 32 * 6);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    glPopMatrix();

    /* 2. Glowing Sun Disc */
    Vec3 up_ref = (fabsf(sky->sun_dir.y) < 0.9f) ? v3(0, 1, 0) : v3(1, 0, 0);
    Vec3 su = v3_norm(v3_cross(sky->sun_dir, up_ref));
    Vec3 sv = v3_cross(su, sky->sun_dir);
    Vec3 sun_center = v3_add(cam_pos, v3_scale(sky->sun_dir, 140.0f));
    float sun_r = 5.2f;

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBegin(GL_TRIANGLE_FAN);
    glColor4f(1.0f, 0.99f, 0.94f, 1.0f);
    glVertex3f(sun_center.x, sun_center.y, sun_center.z);
    glColor4f(sky->sun_color.x, sky->sun_color.y, sky->sun_color.z, 0.0f);
    for (int k = 0; k <= 24; k++) {
        float a = 2.0f * (float)M_PI * (float)k / 24.0f;
        Vec3 p = v3_add(sun_center, v3_add(v3_scale(su, cosf(a) * sun_r * 2.2f),
                                           v3_scale(sv, sinf(a) * sun_r * 2.2f)));
        glVertex3f(p.x, p.y, p.z);
    }
    glEnd();

    glBegin(GL_TRIANGLE_FAN);
    glColor4f(1.0f, 0.99f, 0.95f, 1.0f);
    glVertex3f(sun_center.x, sun_center.y, sun_center.z);
    glColor4f(sky->sun_color.x, sky->sun_color.y, sky->sun_color.z, 0.95f);
    for (int k = 0; k <= 20; k++) {
        float a = 2.0f * (float)M_PI * (float)k / 20.0f;
        Vec3 p = v3_add(sun_center, v3_add(v3_scale(su, cosf(a) * sun_r),
                                           v3_scale(sv, sinf(a) * sun_r)));
        glVertex3f(p.x, p.y, p.z);
    }
    glEnd();

    /* 3. Drifting Volumetric-style Cloud Layer */
    if (sky->clouds_enabled && sky->cloud_tex) {
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, sky->cloud_tex);
        float cloud_y = cam_pos.y + 34.0f;
        float span = 220.0f;
        float drift_u = sky->cloud_time * 0.0045f;
        float drift_v = sky->cloud_time * 0.0020f;
        const int CN = 12;

        Vec3 cloud_tint = v3_lerp(v3(1.0f, 0.72f, 0.56f), v3(1.0f, 0.99f, 0.98f),
                                  fminf(1.0f, fmaxf(0.0f, (sky->sun_elevation - 5.0f) / 35.0f)));

        for (int iz = 0; iz < CN; iz++) {
            float fz0 = -1.0f + 2.0f * (float)iz / (float)CN;
            float fz1 = -1.0f + 2.0f * (float)(iz + 1) / (float)CN;
            glBegin(GL_TRIANGLE_STRIP);
            for (int ix = 0; ix <= CN; ix++) {
                float fx = -1.0f + 2.0f * (float)ix / (float)CN;
                for (int row = 0; row < 2; row++) {
                    float fz = (row == 0) ? fz0 : fz1;
                    float r2 = fx * fx + fz * fz;
                    float fade = 1.0f - sqrtf(r2);
                    if (fade < 0.0f) fade = 0.0f;
                    fade = fade * fade;

                    float wx = cam_pos.x + fx * span;
                    float wz = cam_pos.z + fz * span;
                    float wy = cloud_y - r2 * 14.0f; /* subtle sky curvature */
                    float u = wx * 0.0055f + drift_u;
                    float v = wz * 0.0055f + drift_v;

                    glColor4f(cloud_tint.x, cloud_tint.y, cloud_tint.z, fade * 0.85f);
                    glTexCoord2f(u, v);
                    glVertex3f(wx, wy, wz);
                }
            }
            glEnd();
        }
        glDisable(GL_TEXTURE_2D);
    }

    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
}

void sky_setup_ambient_pass(const SkySystem *sky) {
    glEnable(GL_LIGHTING);
    glEnable(GL_COLOR_MATERIAL);
    glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
    glShadeModel(GL_SMOOTH);
    glEnable(GL_NORMALIZE);

    float zero[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float global_amb[4] = {
        sky->sky_ambient.x * 0.85f + sky->ground_bounce.x * 0.45f,
        sky->sky_ambient.y * 0.85f + sky->ground_bounce.y * 0.45f,
        sky->sky_ambient.z * 0.85f + sky->ground_bounce.z * 0.45f,
        1.0f
    };
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, global_amb);

    /* LIGHT0: Sun directional (OFF in ambient pass if shadows active, ON if no shadows) */
    if (sky->shadows_enabled && sky->shadow_supported) {
        glDisable(GL_LIGHT0);
    } else {
        glEnable(GL_LIGHT0);
        float sun_pos[4] = {sky->sun_dir.x, sky->sun_dir.y, sky->sun_dir.z, 0.0f};
        float sun_dif[4] = {sky->sun_color.x * 0.95f, sky->sun_color.y * 0.95f, sky->sun_color.z * 0.95f, 1.0f};
        glLightfv(GL_LIGHT0, GL_POSITION, sun_pos);
        glLightfv(GL_LIGHT0, GL_DIFFUSE, sun_dif);
        glLightfv(GL_LIGHT0, GL_AMBIENT, zero);
    }

    /* LIGHT1: Sky hemisphere fill from above/opposite sun */
    glEnable(GL_LIGHT1);
    float fill_pos[4] = {-sky->sun_dir.x * 0.4f, 0.9f, -sky->sun_dir.z * 0.4f, 0.0f};
    float fill_dif[4] = {sky->sky_ambient.x * 0.65f, sky->sky_ambient.y * 0.65f, sky->sky_ambient.z * 0.65f, 1.0f};
    glLightfv(GL_LIGHT1, GL_POSITION, fill_pos);
    glLightfv(GL_LIGHT1, GL_DIFFUSE, fill_dif);
    glLightfv(GL_LIGHT1, GL_AMBIENT, zero);

    /* Atmospheric horizon fog */
    float fog_col[4] = {sky->horizon_color.x, sky->horizon_color.y, sky->horizon_color.z, 1.0f};
    glEnable(GL_FOG);
    glFogi(GL_FOG_MODE, GL_EXP2);
    glFogfv(GL_FOG_COLOR, fog_col);
    glFogf(GL_FOG_DENSITY, 0.011f);
}

void sky_setup_sun_pass(const SkySystem *sky) {
    float zero[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    glEnable(GL_LIGHTING);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, zero);
    glDisable(GL_LIGHT1);
    glEnable(GL_LIGHT0);

    float sun_pos[4] = {sky->sun_dir.x, sky->sun_dir.y, sky->sun_dir.z, 0.0f};
    float sun_dif[4] = {sky->sun_color.x * 0.98f, sky->sun_color.y * 0.98f, sky->sun_color.z * 0.98f, 1.0f};
    glLightfv(GL_LIGHT0, GL_POSITION, sun_pos);
    glLightfv(GL_LIGHT0, GL_DIFFUSE, sun_dif);
    glLightfv(GL_LIGHT0, GL_AMBIENT, zero);

    /* In additive pass, fog fades added light toward black so horizon isn't over-brightened */
    float black_fog[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    glEnable(GL_FOG);
    glFogi(GL_FOG_MODE, GL_EXP2);
    glFogfv(GL_FOG_COLOR, black_fog);
    glFogf(GL_FOG_DENSITY, 0.011f);
}

bool sky_shadow_begin(SkySystem *sky, Vec3 focus_target) {
    if (!sky->shadows_enabled || !sky->shadow_supported || !sky->shadow_fbo) {
        return false;
    }

    float ortho_r = 26.0f;
    /* Snap light focus to shadow texel grid to prevent shimmering */
    float texel = (2.0f * ortho_r) / (float)SHADOW_MAP_SIZE;
    Vec3 snapped = v3(
        floorf(focus_target.x / texel) * texel,
        0.0f,
        floorf(focus_target.z / texel) * texel
    );

    Vec3 light_eye = v3_add(snapped, v3_scale(sky->sun_dir, 60.0f));
    Vec3 up = (fabsf(sky->sun_dir.y) > 0.95f) ? v3(0, 0, 1) : v3(0, 1, 0);
    Mat4 lview = m4_look_at(light_eye, snapped, up);
    Mat4 lproj = m4_ortho(-ortho_r, ortho_r, -ortho_r, ortho_r, 1.0f, 140.0f);
    sky->light_vp = m4_mul(lproj, lview);

    p_glBindFramebuffer(GL_FRAMEBUFFER, sky->shadow_fbo);
    glViewport(0, 0, SHADOW_MAP_SIZE, SHADOW_MAP_SIZE);
    glDisable(GL_SCISSOR_TEST);
    glClear(GL_DEPTH_BUFFER_BIT);

    glDisable(GL_LIGHTING);
    glDisable(GL_FOG);
    glDisable(GL_TEXTURE_2D);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(2.5f, 4.0f);

    glMatrixMode(GL_PROJECTION);
    glLoadMatrixf(lproj.m);
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(lview.m);
    return true;
}

void sky_shadow_end(const SkySystem *sky) {
    (void)sky;
    glDisable(GL_POLYGON_OFFSET_FILL);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void sky_shadow_bind_unit1(const SkySystem *sky, Mat4 cam_view) {
    if (!p_glActiveTexture || !sky->shadow_tex) return;

    Mat4 bias = m4_identity();
    bias.m[0] = 0.5f; bias.m[5] = 0.5f; bias.m[10] = 0.5f;
    bias.m[12] = 0.5f; bias.m[13] = 0.5f; bias.m[14] = 0.5f;
    Mat4 tex_mat = m4_mul(bias, sky->light_vp);

    float row0[4] = {tex_mat.m[0], tex_mat.m[4], tex_mat.m[8],  tex_mat.m[12]};
    float row1[4] = {tex_mat.m[1], tex_mat.m[5], tex_mat.m[9],  tex_mat.m[13]};
    float row2[4] = {tex_mat.m[2], tex_mat.m[6], tex_mat.m[10], tex_mat.m[14]};
    float row3[4] = {tex_mat.m[3], tex_mat.m[7], tex_mat.m[11], tex_mat.m[15]};

    p_glActiveTexture(GL_TEXTURE1);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, sky->shadow_tex);

    glTexGeni(GL_S, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR);
    glTexGeni(GL_T, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR);
    glTexGeni(GL_R, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR);
    glTexGeni(GL_Q, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR);

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadMatrixf(cam_view.m);
    glTexGenfv(GL_S, GL_EYE_PLANE, row0);
    glTexGenfv(GL_T, GL_EYE_PLANE, row1);
    glTexGenfv(GL_R, GL_EYE_PLANE, row2);
    glTexGenfv(GL_Q, GL_EYE_PLANE, row3);
    glPopMatrix();

    glEnable(GL_TEXTURE_GEN_S);
    glEnable(GL_TEXTURE_GEN_T);
    glEnable(GL_TEXTURE_GEN_R);
    glEnable(GL_TEXTURE_GEN_Q);

    p_glActiveTexture(GL_TEXTURE0);
}

void sky_shadow_unbind_unit1(const SkySystem *sky) {
    (void)sky;
    if (!p_glActiveTexture) return;
    p_glActiveTexture(GL_TEXTURE1);
    glDisable(GL_TEXTURE_GEN_S);
    glDisable(GL_TEXTURE_GEN_T);
    glDisable(GL_TEXTURE_GEN_R);
    glDisable(GL_TEXTURE_GEN_Q);
    glDisable(GL_TEXTURE_2D);
    p_glActiveTexture(GL_TEXTURE0);
}
