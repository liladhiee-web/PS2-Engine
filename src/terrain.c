#include "terrain.h"
#include <windows.h>
#include <GL/gl.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER 0x8892
#endif
#ifndef GL_ELEMENT_ARRAY_BUFFER
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#endif
#ifndef GL_STATIC_DRAW
#define GL_STATIC_DRAW 0x88E4
#endif
#ifndef GL_DYNAMIC_DRAW
#define GL_DYNAMIC_DRAW 0x88E8
#endif

typedef void (APIENTRY *PFN_T_GLGENBUFFERS)(GLsizei n, GLuint *buffers);
typedef void (APIENTRY *PFN_T_GLDELETEBUFFERS)(GLsizei n, const GLuint *buffers);
typedef void (APIENTRY *PFN_T_GLBINDBUFFER)(GLenum target, GLuint buffer);
typedef void (APIENTRY *PFN_T_GLBUFFERDATA)(GLenum target, ptrdiff_t size, const void *data, GLenum usage);
typedef void (APIENTRY *PFN_T_GLBUFFERSUBDATA)(GLenum target, ptrdiff_t offset, ptrdiff_t size, const void *data);

static PFN_T_GLGENBUFFERS p_tGenBuffers = NULL;
static PFN_T_GLDELETEBUFFERS p_tDeleteBuffers = NULL;
static PFN_T_GLBINDBUFFER p_tBindBuffer = NULL;
static PFN_T_GLBUFFERDATA p_tBufferData = NULL;
static PFN_T_GLBUFFERSUBDATA p_tBufferSubData = NULL;
static bool g_tvbo_supported = false;

static float hash2d(int x, int z) {
    unsigned int n = (unsigned int)x * 374761393u + (unsigned int)z * 668265263u;
    n = (n ^ (n >> 13)) * 1274126177u;
    return (float)((n ^ (n >> 16)) & 0xFFFFu) / 65535.0f;
}

static float value_noise(float x, float z) {
    int ix = (int)floorf(x);
    int iz = (int)floorf(z);
    float fx = x - (float)ix;
    float fz = z - (float)iz;
    float ux = fx * fx * (3.0f - 2.0f * fx);
    float uz = fz * fz * (3.0f - 2.0f * fz);

    float a = hash2d(ix, iz);
    float b = hash2d(ix + 1, iz);
    float c = hash2d(ix, iz + 1);
    float d = hash2d(ix + 1, iz + 1);

    float ab = a + (b - a) * ux;
    float cd = c + (d - c) * ux;
    return ab + (cd - ab) * uz;
}

static void terrain_recompute_normals_rect(Terrain *t, int x0, int z0, int x1, int z1) {
    if (x0 < 0) x0 = 0;
    if (z0 < 0) z0 = 0;
    if (x1 >= TERRAIN_GRID_N) x1 = TERRAIN_GRID_N - 1;
    if (z1 >= TERRAIN_GRID_N) z1 = TERRAIN_GRID_N - 1;
    for (int z = z0; z <= z1; z++) {
        for (int x = x0; x <= x1; x++) {
            int xm = (x > 0) ? x - 1 : x;
            int xp = (x < TERRAIN_GRID_N - 1) ? x + 1 : x;
            int zm = (z > 0) ? z - 1 : z;
            int zp = (z < TERRAIN_GRID_N - 1) ? z + 1 : z;

            float hL = t->heights[z * TERRAIN_GRID_N + xm];
            float hR = t->heights[z * TERRAIN_GRID_N + xp];
            float hD = t->heights[zm * TERRAIN_GRID_N + x];
            float hU = t->heights[zp * TERRAIN_GRID_N + x];

            Vec3 n = v3(hL - hR, 2.0f * TERRAIN_CELL, hD - hU);
            t->normals[z * TERRAIN_GRID_N + x] = v3_norm(n);
        }
    }
}

void terrain_recompute_normals(Terrain *t) {
    terrain_recompute_normals_rect(t, 0, 0, TERRAIN_GRID_N - 1, TERRAIN_GRID_N - 1);
}

void terrain_init(Terrain *t) {
    memset(t, 0, sizeof(*t));
    t->brush_mode = BRUSH_RAISE;
    t->brush_radius = 4.5f;
    t->brush_strength = 4.0f;

    /* Create flat central arena with low-poly UE5 red hills further out */
    for (int z = 0; z < TERRAIN_GRID_N; z++) {
        for (int x = 0; x < TERRAIN_GRID_N; x++) {
            float wx = (float)x * TERRAIN_CELL - TERRAIN_HALF;
            float wz = (float)z * TERRAIN_CELL - TERRAIN_HALF;
            float r = sqrtf(wx * wx + wz * wz);

            float h = 0.0f;
            if (r > 12.0f && r < TERRAIN_HALF - 4.0f) {
                float edge_fade = (TERRAIN_HALF - 4.0f - r) / 10.0f;
                if (edge_fade > 1.0f) edge_fade = 1.0f;
                float inner_fade = (r - 12.0f) / 8.0f;
                if (inner_fade > 1.0f) inner_fade = 1.0f;

                float n1 = value_noise(wx * 0.08f + 11.3f, wz * 0.08f - 4.7f);
                float n2 = value_noise(wx * 0.18f - 3.1f, wz * 0.18f + 7.9f);
                h = ((n1 * 0.7f + n2 * 0.3f) - 0.35f) * 5.2f * inner_fade * edge_fade;
                if (h < -0.6f) h = -0.6f;
            }
            t->heights[z * TERRAIN_GRID_N + x] = h;
        }
    }
    terrain_recompute_normals(t);
}

static void terrain_sync_vbo(Terrain *t) {
    if (!t->grid_verts) return;
    const float uv_scale = 0.25f;
    float *dst = t->grid_verts;
    for (int z = 0; z < TERRAIN_GRID_N; z++) {
        float wz = (float)z * TERRAIN_CELL - TERRAIN_HALF;
        for (int x = 0; x < TERRAIN_GRID_N; x++) {
            float wx = (float)x * TERRAIN_CELL - TERRAIN_HALF;
            int i = z * TERRAIN_GRID_N + x;
            Vec3 n = t->normals[i];
            *dst++ = wx;
            *dst++ = t->heights[i];
            *dst++ = wz;
            *dst++ = n.x;
            *dst++ = n.y;
            *dst++ = n.z;
            *dst++ = wx * uv_scale;
            *dst++ = wz * uv_scale;
        }
    }
    if (g_tvbo_supported && t->vbo_verts) {
        size_t bytes = (size_t)(TERRAIN_GRID_N * TERRAIN_GRID_N * 8) * sizeof(float);
        p_tBindBuffer(GL_ARRAY_BUFFER, t->vbo_verts);
        p_tBufferSubData(GL_ARRAY_BUFFER, 0, (ptrdiff_t)bytes, t->grid_verts);
        p_tBindBuffer(GL_ARRAY_BUFFER, 0);
    }
    t->vbo_dirty = false;
}

void terrain_init_gl(Terrain *t) {
    /* Procedural UE5-inspired Red Ground Terrain Texture (128x128) */
    const int S = 128;
    unsigned char *pix = (unsigned char *)malloc((size_t)(S * S * 3));
    if (!pix) return;

    for (int y = 0; y < S; y++) {
        for (int x = 0; x < S; x++) {
            /* Tileable noise via periodic mix */
            float fx = (float)x / (float)S;
            float fy = (float)y / (float)S;
            float n1 = value_noise(fx * 8.0f, fy * 8.0f);
            float n2 = value_noise(fx * 24.0f + 5.0f, fy * 24.0f + 5.0f);
            float grain = hash2d(x, y) * 0.12f;

            /* Subtle UE5 landscape tile border & quadrant lines */
            bool major_line = (x == 0 || y == 0 || x == 1 || y == 1);
            bool minor_line = (x == S / 2 || y == S / 2);
            bool checker = (((x / (S / 2)) + (y / (S / 2))) & 1) != 0;

            /* UE5 terracotta/crimson red earth palette */
            float r = 0.62f + n1 * 0.16f + n2 * 0.08f + grain * 0.08f;
            float g = 0.20f + n1 * 0.06f + n2 * 0.04f + grain * 0.03f;
            float b = 0.16f + n1 * 0.04f + n2 * 0.03f + grain * 0.02f;

            if (checker) {
                r *= 0.94f; g *= 0.94f; b *= 0.94f;
            }
            if (minor_line) {
                r *= 0.85f; g *= 0.85f; b *= 0.85f;
            }
            if (major_line) {
                r = 0.84f; g = 0.34f; b = 0.26f;
            }

            if (r > 1.0f) r = 1.0f;
            if (g > 1.0f) g = 1.0f;
            if (b > 1.0f) b = 1.0f;

            int idx = (y * S + x) * 3;
            pix[idx + 0] = (unsigned char)(r * 255.0f);
            pix[idx + 1] = (unsigned char)(g * 255.0f);
            pix[idx + 2] = (unsigned char)(b * 255.0f);
        }
    }

    glGenTextures(1, &t->tex_id);
    glBindTexture(GL_TEXTURE_2D, t->tex_id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, S, S, 0, GL_RGB, GL_UNSIGNED_BYTE, pix);
    free(pix);

    /* Load VBO extension pointers & build persistent terrain VBO + index buffer */
    p_tGenBuffers = (PFN_T_GLGENBUFFERS)(void *)wglGetProcAddress("glGenBuffers");
    p_tDeleteBuffers = (PFN_T_GLDELETEBUFFERS)(void *)wglGetProcAddress("glDeleteBuffers");
    p_tBindBuffer = (PFN_T_GLBINDBUFFER)(void *)wglGetProcAddress("glBindBuffer");
    p_tBufferData = (PFN_T_GLBUFFERDATA)(void *)wglGetProcAddress("glBufferData");
    p_tBufferSubData = (PFN_T_GLBUFFERSUBDATA)(void *)wglGetProcAddress("glBufferSubData");
    if (!p_tGenBuffers) {
        p_tGenBuffers = (PFN_T_GLGENBUFFERS)(void *)wglGetProcAddress("glGenBuffersARB");
        p_tDeleteBuffers = (PFN_T_GLDELETEBUFFERS)(void *)wglGetProcAddress("glDeleteBuffersARB");
        p_tBindBuffer = (PFN_T_GLBINDBUFFER)(void *)wglGetProcAddress("glBindBufferARB");
        p_tBufferData = (PFN_T_GLBUFFERDATA)(void *)wglGetProcAddress("glBufferDataARB");
        p_tBufferSubData = (PFN_T_GLBUFFERSUBDATA)(void *)wglGetProcAddress("glBufferSubDataARB");
    }
    g_tvbo_supported = (p_tGenBuffers && p_tDeleteBuffers && p_tBindBuffer && p_tBufferData && p_tBufferSubData);

    int vcount = TERRAIN_GRID_N * TERRAIN_GRID_N;
    int quads = (TERRAIN_GRID_N - 1) * (TERRAIN_GRID_N - 1);
    t->grid_index_count = quads * 6;
    t->grid_verts = (float *)malloc((size_t)(vcount * 8) * sizeof(float));
    t->grid_indices = (unsigned int *)malloc((size_t)t->grid_index_count * sizeof(unsigned int));

    if (t->grid_indices) {
        unsigned int *idx = t->grid_indices;
        for (int z = 0; z < TERRAIN_GRID_N - 1; z++) {
            for (int x = 0; x < TERRAIN_GRID_N - 1; x++) {
                unsigned int i00 = (unsigned int)(z * TERRAIN_GRID_N + x);
                unsigned int i10 = i00 + 1;
                unsigned int i01 = i00 + TERRAIN_GRID_N;
                unsigned int i11 = i01 + 1;
                *idx++ = i00; *idx++ = i01; *idx++ = i10;
                *idx++ = i10; *idx++ = i01; *idx++ = i11;
            }
        }
    }

    if (g_tvbo_supported && t->grid_verts && t->grid_indices) {
        p_tGenBuffers(1, &t->vbo_verts);
        p_tBindBuffer(GL_ARRAY_BUFFER, t->vbo_verts);
        p_tBufferData(GL_ARRAY_BUFFER, (ptrdiff_t)((size_t)(vcount * 8) * sizeof(float)), NULL, GL_DYNAMIC_DRAW);
        p_tBindBuffer(GL_ARRAY_BUFFER, 0);

        p_tGenBuffers(1, &t->vbo_indices);
        p_tBindBuffer(GL_ELEMENT_ARRAY_BUFFER, t->vbo_indices);
        p_tBufferData(GL_ELEMENT_ARRAY_BUFFER, (ptrdiff_t)((size_t)t->grid_index_count * sizeof(unsigned int)),
                      t->grid_indices, GL_STATIC_DRAW);
        p_tBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }
    t->vbo_dirty = true;
    terrain_sync_vbo(t);
}

void terrain_free(Terrain *t) {
    if (t->tex_id) {
        glDeleteTextures(1, &t->tex_id);
        t->tex_id = 0;
    }
    if (g_tvbo_supported && wglGetCurrentContext()) {
        if (t->vbo_verts)   p_tDeleteBuffers(1, &t->vbo_verts);
        if (t->vbo_indices) p_tDeleteBuffers(1, &t->vbo_indices);
    }
    t->vbo_verts = 0;
    t->vbo_indices = 0;
    free(t->grid_verts);   t->grid_verts = NULL;
    free(t->grid_indices); t->grid_indices = NULL;
    t->grid_index_count = 0;
}

const char *terrain_brush_name(TerrainBrushMode mode) {
    switch (mode) {
        case BRUSH_RAISE:   return "Raise";
        case BRUSH_LOWER:   return "Lower";
        case BRUSH_SMOOTH:  return "Smooth";
        case BRUSH_FLATTEN: return "Flatten";
        case BRUSH_NOISE:   return "Noise";
        default:            return "Unknown";
    }
}

float terrain_sample_height(const Terrain *t, float x, float z) {
    float gx = (x + TERRAIN_HALF) / TERRAIN_CELL;
    float gz = (z + TERRAIN_HALF) / TERRAIN_CELL;
    if (gx < 0.0f || gz < 0.0f || gx >= (float)(TERRAIN_GRID_N - 1) || gz >= (float)(TERRAIN_GRID_N - 1)) {
        return 0.0f;
    }
    int x0 = (int)gx;
    int z0 = (int)gz;
    float tx = gx - (float)x0;
    float tz = gz - (float)z0;

    float h00 = t->heights[z0 * TERRAIN_GRID_N + x0];
    float h10 = t->heights[z0 * TERRAIN_GRID_N + x0 + 1];
    float h01 = t->heights[(z0 + 1) * TERRAIN_GRID_N + x0];
    float h11 = t->heights[(z0 + 1) * TERRAIN_GRID_N + x0 + 1];

    float a = h00 + (h10 - h00) * tx;
    float b = h01 + (h11 - h01) * tx;
    return a + (b - a) * tz;
}

bool terrain_raycast(const Terrain *t, Ray r, float max_dist, Vec3 *out_hit) {
    float step = 0.5f;
    float prev_t = 0.0f;
    Vec3 p0 = r.origin;
    float prev_diff = p0.y - terrain_sample_height(t, p0.x, p0.z);
    if (prev_diff <= 0.0f) {
        if (out_hit) *out_hit = p0;
        return true;
    }

    for (float dist = step; dist <= max_dist; dist += step) {
        Vec3 p = v3_add(r.origin, v3_scale(r.dir, dist));
        float h = terrain_sample_height(t, p.x, p.z);
        float diff = p.y - h;
        if (diff <= 0.0f) {
            /* Binary search refine */
            float lo = prev_t, hi = dist;
            for (int k = 0; k < 8; k++) {
                float mid = (lo + hi) * 0.5f;
                Vec3 mp = v3_add(r.origin, v3_scale(r.dir, mid));
                if (mp.y - terrain_sample_height(t, mp.x, mp.z) <= 0.0f) {
                    hi = mid;
                } else {
                    lo = mid;
                }
            }
            Vec3 hit = v3_add(r.origin, v3_scale(r.dir, (lo + hi) * 0.5f));
            hit.y = terrain_sample_height(t, hit.x, hit.z);
            if (out_hit) *out_hit = hit;
            return true;
        }
        prev_t = dist;
        if (dist > 40.0f) step = 1.5f;
    }

    /* Fallback flat y=0 plane intersection for distant infinite terrain */
    float plane_t;
    if (ray_plane_intersect(r, v3(0, 0, 0), v3(0, 1, 0), &plane_t) && plane_t <= max_dist) {
        Vec3 hit = v3_add(r.origin, v3_scale(r.dir, plane_t));
        hit.y = terrain_sample_height(t, hit.x, hit.z);
        if (out_hit) *out_hit = hit;
        return true;
    }
    return false;
}

void terrain_sculpt(Terrain *t, Vec3 world_pos, float dt, bool shift_invert) {
    float rad = t->brush_radius;
    if (rad < 0.5f) rad = 0.5f;

    int min_x = (int)floorf((world_pos.x - rad + TERRAIN_HALF) / TERRAIN_CELL);
    int max_x = (int)ceilf((world_pos.x + rad + TERRAIN_HALF) / TERRAIN_CELL);
    int min_z = (int)floorf((world_pos.z - rad + TERRAIN_HALF) / TERRAIN_CELL);
    int max_z = (int)ceilf((world_pos.z + rad + TERRAIN_HALF) / TERRAIN_CELL);

    /* Keep 1-cell border pinned to y=0 so infinite skirt connects seamlessly */
    if (min_x < 1) min_x = 1;
    if (min_z < 1) min_z = 1;
    if (max_x > TERRAIN_GRID_N - 2) max_x = TERRAIN_GRID_N - 2;
    if (max_z > TERRAIN_GRID_N - 2) max_z = TERRAIN_GRID_N - 2;
    if (min_x > max_x || min_z > max_z) return;

    TerrainBrushMode mode = t->brush_mode;
    if (shift_invert) {
        if (mode == BRUSH_RAISE) mode = BRUSH_LOWER;
        else if (mode == BRUSH_LOWER) mode = BRUSH_RAISE;
        else mode = BRUSH_SMOOTH;
    }

    float copy[TERRAIN_GRID_N * TERRAIN_GRID_N];
    if (mode == BRUSH_SMOOTH) {
        memcpy(copy, t->heights, sizeof(copy));
    }

    float str = t->brush_strength * dt;
    for (int z = min_z; z <= max_z; z++) {
        for (int x = min_x; x <= max_x; x++) {
            float wx = (float)x * TERRAIN_CELL - TERRAIN_HALF;
            float wz = (float)z * TERRAIN_CELL - TERRAIN_HALF;
            float dx = wx - world_pos.x;
            float dz = wz - world_pos.z;
            float dist = sqrtf(dx * dx + dz * dz);
            if (dist > rad) continue;

            float falloff = 1.0f - (dist / rad);
            falloff = falloff * falloff * (3.0f - 2.0f * falloff);
            int idx = z * TERRAIN_GRID_N + x;

            if (mode == BRUSH_RAISE) {
                t->heights[idx] += str * falloff;
            } else if (mode == BRUSH_LOWER) {
                t->heights[idx] -= str * falloff;
            } else if (mode == BRUSH_FLATTEN) {
                float alpha = str * 0.45f * falloff;
                if (alpha > 1.0f) alpha = 1.0f;
                t->heights[idx] += (t->flatten_target_y - t->heights[idx]) * alpha;
            } else if (mode == BRUSH_SMOOTH) {
                float avg = (copy[idx - 1] + copy[idx + 1] +
                             copy[idx - TERRAIN_GRID_N] + copy[idx + TERRAIN_GRID_N] +
                             copy[idx] * 2.0f) / 6.0f;
                float alpha = str * 0.6f * falloff;
                if (alpha > 1.0f) alpha = 1.0f;
                t->heights[idx] += (avg - t->heights[idx]) * alpha;
            } else if (mode == BRUSH_NOISE) {
                float nv = (value_noise(wx * 0.55f, wz * 0.55f) - 0.5f) * 2.0f;
                t->heights[idx] += nv * str * falloff;
            }

            if (t->heights[idx] > 30.0f) t->heights[idx] = 30.0f;
            if (t->heights[idx] < -20.0f) t->heights[idx] = -20.0f;
        }
    }

    terrain_recompute_normals_rect(t, min_x - 1, min_z - 1, max_x + 1, max_z + 1);
    t->vbo_dirty = true;
}

void terrain_reset(Terrain *t) {
    memset(t->heights, 0, sizeof(t->heights));
    terrain_recompute_normals(t);
    t->vbo_dirty = true;
}

static void draw_skirt_quad(float x0, float z0, float x1, float z1, float uv_scale) {
    glNormal3f(0.0f, 1.0f, 0.0f);
    glTexCoord2f(x0 * uv_scale, z0 * uv_scale); glVertex3f(x0, 0.0f, z0);
    glTexCoord2f(x0 * uv_scale, z1 * uv_scale); glVertex3f(x0, 0.0f, z1);
    glTexCoord2f(x1 * uv_scale, z1 * uv_scale); glVertex3f(x1, 0.0f, z1);
    glTexCoord2f(x1 * uv_scale, z0 * uv_scale); glVertex3f(x1, 0.0f, z0);
}

void terrain_draw(Terrain *t, Vec3 cam_target, bool wireframe) {
    const float uv_scale = 0.25f;

    if (t->vbo_dirty) {
        terrain_sync_vbo(t);
    }

    if (wireframe) {
        glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    }

    if (t->tex_id && !wireframe) {
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, t->tex_id);
        glColor3f(1.0f, 1.0f, 1.0f);
    } else {
        glColor3f(0.72f, 0.25f, 0.20f);
    }

    /* 1. Sculptable high-detail terrain grid via GPU VBO + index buffer (1 draw call) */
    if (g_tvbo_supported && t->vbo_verts && t->vbo_indices) {
        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_NORMAL_ARRAY);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);

        p_tBindBuffer(GL_ARRAY_BUFFER, t->vbo_verts);
        p_tBindBuffer(GL_ELEMENT_ARRAY_BUFFER, t->vbo_indices);
        glVertexPointer(3, GL_FLOAT, 32, (const void *)0);
        glNormalPointer(GL_FLOAT, 32, (const void *)12);
        glTexCoordPointer(2, GL_FLOAT, 32, (const void *)24);
        glDrawElements(GL_TRIANGLES, t->grid_index_count, GL_UNSIGNED_INT, (const void *)0);

        p_tBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        p_tBindBuffer(GL_ARRAY_BUFFER, 0);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glDisableClientState(GL_NORMAL_ARRAY);
        glDisableClientState(GL_VERTEX_ARRAY);
    } else if (t->grid_verts && t->grid_indices) {
        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_NORMAL_ARRAY);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        glVertexPointer(3, GL_FLOAT, 32, t->grid_verts);
        glNormalPointer(GL_FLOAT, 32, t->grid_verts + 3);
        glTexCoordPointer(2, GL_FLOAT, 32, t->grid_verts + 6);
        glDrawElements(GL_TRIANGLES, t->grid_index_count, GL_UNSIGNED_INT, t->grid_indices);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glDisableClientState(GL_NORMAL_ARRAY);
        glDisableClientState(GL_VERTEX_ARRAY);
    }

    /* 2. Infinite horizon outer skirt surrounding the sculpted region */
    float far_r = 260.0f;
    float x_min = cam_target.x - far_r;
    float x_max = cam_target.x + far_r;
    float z_min = cam_target.z - far_r;
    float z_max = cam_target.z + far_r;
    float H = TERRAIN_HALF;
    if (x_min > -H) x_min = -H - 1.0f;
    if (x_max <  H) x_max =  H + 1.0f;
    if (z_min > -H) z_min = -H - 1.0f;
    if (z_max <  H) z_max =  H + 1.0f;

    /* Subdivide infinite skirt slightly so fog & vertex lighting stay smooth */
    const int SUB = 8;
    glBegin(GL_QUADS);
    for (int iz = 0; iz < SUB; iz++) {
        for (int ix = 0; ix < SUB; ix++) {
            /* North strip: z in [z_min, -H] */
            float ax0 = x_min + (x_max - x_min) * (float)ix / (float)SUB;
            float ax1 = x_min + (x_max - x_min) * (float)(ix + 1) / (float)SUB;
            float az0 = z_min + (-H - z_min) * (float)iz / (float)SUB;
            float az1 = z_min + (-H - z_min) * (float)(iz + 1) / (float)SUB;
            draw_skirt_quad(ax0, az0, ax1, az1, uv_scale);

            /* South strip: z in [H, z_max] */
            float bz0 = H + (z_max - H) * (float)iz / (float)SUB;
            float bz1 = H + (z_max - H) * (float)(iz + 1) / (float)SUB;
            draw_skirt_quad(ax0, bz0, ax1, bz1, uv_scale);
        }
    }
    for (int iz = 0; iz < SUB; iz++) {
        float cz0 = -H + (2.0f * H) * (float)iz / (float)SUB;
        float cz1 = -H + (2.0f * H) * (float)(iz + 1) / (float)SUB;
        for (int ix = 0; ix < SUB; ix++) {
            /* West strip: x in [x_min, -H] */
            float wx0 = x_min + (-H - x_min) * (float)ix / (float)SUB;
            float wx1 = x_min + (-H - x_min) * (float)(ix + 1) / (float)SUB;
            draw_skirt_quad(wx0, cz0, wx1, cz1, uv_scale);

            /* East strip: x in [H, x_max] */
            float ex0 = H + (x_max - H) * (float)ix / (float)SUB;
            float ex1 = H + (x_max - H) * (float)(ix + 1) / (float)SUB;
            draw_skirt_quad(ex0, cz0, ex1, cz1, uv_scale);
        }
    }
    glEnd();

    if (t->tex_id && !wireframe) {
        glDisable(GL_TEXTURE_2D);
    }
    if (wireframe) {
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    }
}

void terrain_draw_brush(const Terrain *t) {
    if (!t->tool_active || !t->has_hover) return;

    glDisable(GL_LIGHTING);
    glDisable(GL_FOG);
    glDisable(GL_DEPTH_TEST);

    const int segs = 40;
    float r = t->brush_radius;

    /* Outer UE5-style cyan/orange brush ring conforming to terrain height */
    glLineWidth(2.2f);
    glColor3f(0.22f, 0.88f, 1.0f);
    glBegin(GL_LINE_LOOP);
    for (int i = 0; i < segs; i++) {
        float a = 2.0f * (float)M_PI * (float)i / (float)segs;
        float px = t->hover_pos.x + cosf(a) * r;
        float pz = t->hover_pos.z + sinf(a) * r;
        float py = terrain_sample_height(t, px, pz) + 0.06f;
        glVertex3f(px, py, pz);
    }
    glEnd();

    /* Inner falloff ring */
    glLineWidth(1.2f);
    glColor3f(1.0f, 0.85f, 0.25f);
    glBegin(GL_LINE_LOOP);
    for (int i = 0; i < segs; i++) {
        float a = 2.0f * (float)M_PI * (float)i / (float)segs;
        float px = t->hover_pos.x + cosf(a) * (r * 0.45f);
        float pz = t->hover_pos.z + sinf(a) * (r * 0.45f);
        float py = terrain_sample_height(t, px, pz) + 0.06f;
        glVertex3f(px, py, pz);
    }
    glEnd();

    /* Center normal tick */
    glBegin(GL_LINES);
    glVertex3f(t->hover_pos.x, t->hover_pos.y, t->hover_pos.z);
    glVertex3f(t->hover_pos.x, t->hover_pos.y + 0.8f, t->hover_pos.z);
    glEnd();

    glLineWidth(1.0f);
    glEnable(GL_DEPTH_TEST);
}
