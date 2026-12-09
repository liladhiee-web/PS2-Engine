#include "terrain.h"
#include "tex_loader.h"
#include "grass_tex_data.h"
#include "tree_tex_data.h"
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
    t->grass_enabled = true;
    t->grass_dirty = true;
    t->trees_enabled = true;
    t->tree_dirty = true;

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

    /* Built-in 3D foliage grass & pine tree textures (edge alpha bleed & clamp) */
    t->grass_tex_id = tex_load_foliage_from_memory(g_builtin_grass_png, sizeof(g_builtin_grass_png));
    t->grass_clumps = (GrassClump *)calloc(MAX_VISIBLE_GRASS_CLUMPS, sizeof(GrassClump));
    int max_gverts = MAX_VISIBLE_GRASS_CLUMPS * 36;
    t->grass_vert_cap = max_gverts;
    t->grass_verts = (float *)malloc((size_t)max_gverts * 12u * sizeof(float));
    if (g_tvbo_supported) {
        p_tGenBuffers(1, &t->grass_vbo);
        p_tBindBuffer(GL_ARRAY_BUFFER, t->grass_vbo);
        p_tBufferData(GL_ARRAY_BUFFER, (ptrdiff_t)((size_t)max_gverts * 12u * sizeof(float)), NULL, GL_DYNAMIC_DRAW);
        p_tBindBuffer(GL_ARRAY_BUFFER, 0);
    }
    t->grass_dirty = true;

    t->tree_tex_id = tex_load_foliage_from_memory(g_builtin_tree_png, sizeof(g_builtin_tree_png));
    t->tree_clumps = (GrassClump *)calloc(MAX_VISIBLE_TREES, sizeof(GrassClump));
    int max_tverts = MAX_VISIBLE_TREES * 48;
    t->tree_vert_cap = max_tverts;
    t->tree_verts = (float *)malloc((size_t)max_tverts * 12u * sizeof(float));
    if (g_tvbo_supported) {
        p_tGenBuffers(1, &t->tree_vbo);
        p_tBindBuffer(GL_ARRAY_BUFFER, t->tree_vbo);
        p_tBufferData(GL_ARRAY_BUFFER, (ptrdiff_t)((size_t)max_tverts * 12u * sizeof(float)), NULL, GL_DYNAMIC_DRAW);
        p_tBindBuffer(GL_ARRAY_BUFFER, 0);
    }
    t->tree_dirty = true;
}

void terrain_free(Terrain *t) {
    if (t->tex_id) {
        glDeleteTextures(1, &t->tex_id);
        t->tex_id = 0;
    }
    if (t->grass_tex_id) {
        glDeleteTextures(1, &t->grass_tex_id);
        t->grass_tex_id = 0;
    }
    if (t->tree_tex_id) {
        glDeleteTextures(1, &t->tree_tex_id);
        t->tree_tex_id = 0;
    }
    if (g_tvbo_supported && wglGetCurrentContext()) {
        if (t->vbo_verts)   p_tDeleteBuffers(1, &t->vbo_verts);
        if (t->vbo_indices) p_tDeleteBuffers(1, &t->vbo_indices);
        if (t->grass_vbo)   p_tDeleteBuffers(1, &t->grass_vbo);
        if (t->tree_vbo)    p_tDeleteBuffers(1, &t->tree_vbo);
    }
    t->vbo_verts = 0;
    t->vbo_indices = 0;
    t->grass_vbo = 0;
    t->tree_vbo = 0;
    free(t->grid_verts);   t->grid_verts = NULL;
    free(t->grid_indices); t->grid_indices = NULL;
    free(t->grass_verts);  t->grass_verts = NULL;
    free(t->grass_clumps); t->grass_clumps = NULL;
    free(t->tree_verts);   t->tree_verts = NULL;
    free(t->tree_clumps);  t->tree_clumps = NULL;
    t->grid_index_count = 0;
    t->grass_vert_count = 0;
    t->grass_clump_count = 0;
    t->tree_vert_count = 0;
    t->tree_clump_count = 0;
}

const char *terrain_brush_name(TerrainBrushMode mode) {
    switch (mode) {
        case BRUSH_RAISE:   return "Raise";
        case BRUSH_LOWER:   return "Lower";
        case BRUSH_SMOOTH:  return "Smooth";
        case BRUSH_FLATTEN: return "Flatten";
        case BRUSH_NOISE:   return "Noise";
        case BRUSH_GRASS:   return "Grass";
        case BRUSH_TREE:    return "Tree";
        default:            return "Unknown";
    }
}

float terrain_sample_height(const Terrain *t, float x, float z) {
    if (!t) return 0.0f;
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

Vec3 terrain_sample_normal(const Terrain *t, float x, float z) {
    if (!t) return v3(0.0f, 1.0f, 0.0f);
    const float d = 0.25f;
    float hL = terrain_sample_height(t, x - d, z);
    float hR = terrain_sample_height(t, x + d, z);
    float hD = terrain_sample_height(t, x, z - d);
    float hU = terrain_sample_height(t, x, z + d);
    return v3_norm(v3(hL - hR, 2.0f * d, hD - hU));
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

static void paint_tree_cell_if_spaced(Terrain *t, int cx, int cz) {
    /* Enforce ~2.4m minimum trunk spacing so trees form natural clusters instead of solid walls */
    const float min_d2 = 2.4f * 2.4f;
    int x0 = (cx - 2 < 1) ? 1 : (cx - 2);
    int x1 = (cx + 2 > TERRAIN_GRID_N - 2) ? (TERRAIN_GRID_N - 2) : (cx + 2);
    int z0 = (cz - 2 < 1) ? 1 : (cz - 2);
    int z1 = (cz + 2 > TERRAIN_GRID_N - 2) ? (TERRAIN_GRID_N - 2) : (cz + 2);
    for (int nz = z0; nz <= z1; nz++) {
        for (int nx = x0; nx <= x1; nx++) {
            if (t->tree_density[nz * TERRAIN_GRID_N + nx] > 0) {
                float dx = (float)(nx - cx) * TERRAIN_CELL;
                float dz = (float)(nz - cz) * TERRAIN_CELL;
                if (dx * dx + dz * dz < min_d2) return;
            }
        }
    }
    t->tree_density[cz * TERRAIN_GRID_N + cx] = 1;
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
    if (mode == BRUSH_GRASS) {
        for (int z = min_z; z <= max_z; z++) {
            for (int x = min_x; x <= max_x; x++) {
                float wx = (float)x * TERRAIN_CELL - TERRAIN_HALF;
                float wz = (float)z * TERRAIN_CELL - TERRAIN_HALF;
                float dx = wx - world_pos.x;
                float dz = wz - world_pos.z;
                float dist = sqrtf(dx * dx + dz * dz);
                if (dist > rad) continue;

                int idx = z * TERRAIN_GRID_N + x;
                if (shift_invert) {
                    t->grass_density[idx] = 0;
                } else {
                    float falloff = 1.0f - (dist / rad);
                    uint8_t target = (falloff > 0.65f) ? 4 : ((falloff > 0.30f) ? 3 : 2);
                    if (t->grass_density[idx] < target) {
                        t->grass_density[idx] = target;
                    }
                }
            }
        }
        t->grass_dirty = true;
        return;
    }

    if (mode == BRUSH_TREE) {
        for (int z = min_z; z <= max_z; z++) {
            for (int x = min_x; x <= max_x; x++) {
                float wx = (float)x * TERRAIN_CELL - TERRAIN_HALF;
                float wz = (float)z * TERRAIN_CELL - TERRAIN_HALF;
                float dx = wx - world_pos.x;
                float dz = wz - world_pos.z;
                float dist = sqrtf(dx * dx + dz * dz);
                if (dist > rad) continue;

                if (shift_invert) {
                    t->tree_density[z * TERRAIN_GRID_N + x] = 0;
                } else {
                    paint_tree_cell_if_spaced(t, x, z);
                }
            }
        }
        t->tree_dirty = true;
        return;
    }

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
    t->grass_dirty = true;
    t->tree_dirty = true;
}

void terrain_reset(Terrain *t) {
    memset(t->heights, 0, sizeof(t->heights));
    terrain_recompute_normals(t);
    t->vbo_dirty = true;
    t->grass_dirty = true;
    t->tree_dirty = true;
}

void terrain_fill_grass_area(Terrain *t, Vec3 center, float radius, uint8_t density) {
    if (!t) return;
    if (density > 4) density = 4;
    for (int z = 1; z < TERRAIN_GRID_N - 1; z++) {
        for (int x = 1; x < TERRAIN_GRID_N - 1; x++) {
            float wx = (float)x * TERRAIN_CELL - TERRAIN_HALF;
            float wz = (float)z * TERRAIN_CELL - TERRAIN_HALF;
            float dx = wx - center.x, dz = wz - center.z;
            if (dx * dx + dz * dz <= radius * radius) {
                int idx = z * TERRAIN_GRID_N + x;
                if (t->grass_density[idx] < density) t->grass_density[idx] = density;
            }
        }
    }
    t->grass_dirty = true;
}

void terrain_clear_grass(Terrain *t) {
    if (!t) return;
    memset(t->grass_density, 0, sizeof(t->grass_density));
    t->grass_clump_count = 0;
    t->grass_vert_count = 0;
    t->grass_dirty = true;
}

void terrain_fill_trees_area(Terrain *t, Vec3 center, float radius, uint8_t density) {
    if (!t) return;
    if (density == 0) return;
    for (int z = 1; z < TERRAIN_GRID_N - 1; z++) {
        for (int x = 1; x < TERRAIN_GRID_N - 1; x++) {
            float wx = (float)x * TERRAIN_CELL - TERRAIN_HALF;
            float wz = (float)z * TERRAIN_CELL - TERRAIN_HALF;
            float dx = wx - center.x, dz = wz - center.z;
            if (dx * dx + dz * dz <= radius * radius) {
                paint_tree_cell_if_spaced(t, x, z);
            }
        }
    }
    t->tree_dirty = true;
}

void terrain_clear_trees(Terrain *t) {
    if (!t) return;
    memset(t->tree_density, 0, sizeof(t->tree_density));
    t->tree_clump_count = 0;
    t->tree_vert_count = 0;
    t->tree_dirty = true;
}

static void emit_grass_vert(float **dst, Vec3 p, Vec3 n, float u, float v,
                            float r, float g, float b, float a) {
    float *d = *dst;
    d[0] = p.x; d[1] = p.y; d[2] = p.z;
    d[3] = n.x; d[4] = n.y; d[5] = n.z;
    d[6] = u;   d[7] = v;
    d[8] = r;   d[9] = g;   d[10] = b;  d[11] = a;
    *dst = d + 12;
}

static void emit_grass_clump_verts(float **dst, const GrassClump *c, float wind_time) {
    float wind_x = sinf(wind_time * 2.3f + c->x * 0.65f + c->z * 0.45f) * 0.13f +
                   cosf(wind_time * 1.1f + c->x * 0.25f - c->z * 0.35f) * 0.05f;
    float wind_z = cosf(wind_time * 1.9f + c->z * 0.60f - c->x * 0.40f) * 0.09f;

    float hw = c->width * 0.5f;
    float h = c->height;

    /* Root-to-tip ambient occlusion & sunlight tip tint */
    float r0 = c->cr * 0.44f, g0 = c->cg * 0.50f, b0 = c->cb * 0.36f;
    float r1 = c->cr * 0.84f, g1 = c->cg * 0.90f, b1 = c->cb * 0.78f;
    float r2 = c->cr * 1.06f, g2 = c->cg * 1.12f, b2 = c->cb * 0.92f;

    /* 3 crossed, subtly arched 2-segment cards at 0, 60, 120 deg -> rich 3D volume */
    for (int plane = 0; plane < 3; plane++) {
        float ang = c->yaw + (float)plane * 1.04719755f; /* pi/3 */
        float ca = cosf(ang), sa = sinf(ang);
        /* Outward bow direction perpendicular to blade plane */
        float bx = -sa, bz = ca;
        float bow = h * 0.09f * ((plane & 1) ? -1.0f : 1.0f);

        Vec3 ax = v3(ca, 0.0f, sa);
        Vec3 base = v3(c->x, c->y - 0.03f, c->z);

        Vec3 L0 = v3_sub(base, v3_scale(ax, hw * 0.88f));
        Vec3 R0 = v3_add(base, v3_scale(ax, hw * 0.88f));

        Vec3 mid_off = v3(wind_x * 0.32f + bx * bow * 0.8f, h * 0.52f, wind_z * 0.32f + bz * bow * 0.8f);
        Vec3 L1 = v3_add(v3_sub(base, v3_scale(ax, hw * 1.00f)), mid_off);
        Vec3 R1 = v3_add(v3_add(base, v3_scale(ax, hw * 1.00f)), mid_off);

        Vec3 top_off = v3(wind_x * 1.00f + bx * bow * 1.9f, h * 1.00f, wind_z * 1.00f + bz * bow * 1.9f);
        Vec3 L2 = v3_add(v3_sub(base, v3_scale(ax, hw * 1.10f)), top_off);
        Vec3 R2 = v3_add(v3_add(base, v3_scale(ax, hw * 1.10f)), top_off);

        /* Up-biased spherical foliage normals so both sides shade smoothly */
        Vec3 n0 = v3_norm(v3(bx * 0.20f, 0.95f, bz * 0.20f));
        Vec3 n1 = v3_norm(v3(bx * 0.35f + wind_x * 0.4f, 0.90f, bz * 0.35f + wind_z * 0.4f));
        Vec3 n2 = v3_norm(v3(bx * 0.45f + wind_x * 0.8f, 0.86f, bz * 0.45f + wind_z * 0.8f));

        /* Bottom quad (L0, R0, R1) + (L0, R1, L1) */
        emit_grass_vert(dst, L0, n0, 0.02f, 0.99f, r0, g0, b0, 1.0f);
        emit_grass_vert(dst, R0, n0, 0.98f, 0.99f, r0, g0, b0, 1.0f);
        emit_grass_vert(dst, R1, n1, 0.98f, 0.49f, r1, g1, b1, 1.0f);

        emit_grass_vert(dst, L0, n0, 0.02f, 0.99f, r0, g0, b0, 1.0f);
        emit_grass_vert(dst, R1, n1, 0.98f, 0.49f, r1, g1, b1, 1.0f);
        emit_grass_vert(dst, L1, n1, 0.02f, 0.49f, r1, g1, b1, 1.0f);

        /* Top quad (L1, R1, R2) + (L1, R2, L2) */
        emit_grass_vert(dst, L1, n1, 0.02f, 0.49f, r1, g1, b1, 1.0f);
        emit_grass_vert(dst, R1, n1, 0.98f, 0.49f, r1, g1, b1, 1.0f);
        emit_grass_vert(dst, R2, n2, 0.98f, 0.02f, r2, g2, b2, 1.0f);

        emit_grass_vert(dst, L1, n1, 0.02f, 0.49f, r1, g1, b1, 1.0f);
        emit_grass_vert(dst, R2, n2, 0.98f, 0.02f, r2, g2, b2, 1.0f);
        emit_grass_vert(dst, L2, n2, 0.02f, 0.02f, r2, g2, b2, 1.0f);
    }
}

static void add_cell_grass_clumps(const Terrain *t, int x, int z, int n, float scale_w) {
    float cx = (float)x * TERRAIN_CELL - TERRAIN_HALF;
    float cz = (float)z * TERRAIN_CELL - TERRAIN_HALF;
    for (int k = 0; k < n && t->grass_clump_count < MAX_VISIBLE_GRASS_CLUMPS; k++) {
        float h0 = hash2d(x * 13 + k * 37, z * 17 + k * 53);
        float h1 = hash2d(x * 29 + k * 71, z * 11 + k * 43);
        float h2 = hash2d(x * 41 + k * 19, z * 31 + k * 67);
        float h3 = hash2d(x * 59 + k * 23, z * 47 + k * 83);

        GrassClump *gc = &((Terrain *)t)->grass_clumps[((Terrain *)t)->grass_clump_count++];
        gc->x = cx + (h0 - 0.5f) * 0.92f;
        gc->z = cz + (h1 - 0.5f) * 0.92f;
        gc->y = terrain_sample_height(t, gc->x, gc->z);
        gc->yaw = h2 * 6.2831853f;
        gc->width = (0.65f + h3 * 0.42f) * scale_w;
        gc->height = 0.52f + h2 * 0.42f;
        gc->phase = h0 * 6.2831853f;
        gc->cr = 0.88f + h1 * 0.18f;
        gc->cg = 0.92f + h2 * 0.14f;
        gc->cb = 0.80f + h3 * 0.18f;
    }
}

void terrain_update_grass(Terrain *t, Vec3 cam_target, float dt) {
    if (!t) return;
    t->grass_wind_time += dt;
    t->grass_anim_accum += dt;
    if (!t->grass_enabled || !t->grass_clumps || !t->grass_verts) {
        t->grass_vert_count = 0;
        return;
    }

    bool rebuilt = false;
    float cam_move = v3_len(v3_sub(cam_target, t->grass_last_cam));
    if (t->grass_dirty || cam_move > 6.0f) {
        t->grass_dirty = false;
        t->grass_last_cam = cam_target;
        t->grass_clump_count = 0;
        rebuilt = true;

        const int min_x = 1, max_x = TERRAIN_GRID_N - 2;
        const int min_z = 1, max_z = TERRAIN_GRID_N - 2;

        /* Pass 1: count total painted clumps & distance-LOD clumps across entire terrain */
        int raw_total = 0;
        int lod_total = 0;
        for (int z = min_z; z <= max_z; z++) {
            for (int x = min_x; x <= max_x; x++) {
                uint8_t dens = t->grass_density[z * TERRAIN_GRID_N + x];
                if (dens == 0) continue;
                int n = (dens > 4) ? 4 : (int)dens;
                float cx = (float)x * TERRAIN_CELL - TERRAIN_HALF;
                float cz = (float)z * TERRAIN_CELL - TERRAIN_HALF;
                float dx = cx - cam_target.x, dz = cz - cam_target.z;
                float d2 = dx * dx + dz * dz;
                raw_total += n;
                int lod_n = (d2 <= 30.0f * 30.0f) ? n : ((d2 <= 60.0f * 60.0f) ? ((n + 1) / 2) : 1);
                lod_total += lod_n;
            }
        }

        if (raw_total <= MAX_VISIBLE_GRASS_CLUMPS) {
            /* Fits completely in budget: keep 100% of painted grass everywhere on all sides */
            for (int z = min_z; z <= max_z; z++) {
                for (int x = min_x; x <= max_x; x++) {
                    uint8_t dens = t->grass_density[z * TERRAIN_GRID_N + x];
                    if (dens == 0) continue;
                    int n = (dens > 4) ? 4 : (int)dens;
                    add_cell_grass_clumps(t, x, z, n, 1.0f);
                }
            }
        } else if (lod_total <= MAX_VISIBLE_GRASS_CLUMPS) {
            /* Distance LOD keeps full near density and widens distant clumps without deleting sides */
            for (int z = min_z; z <= max_z; z++) {
                for (int x = min_x; x <= max_x; x++) {
                    uint8_t dens = t->grass_density[z * TERRAIN_GRID_N + x];
                    if (dens == 0) continue;
                    int n = (dens > 4) ? 4 : (int)dens;
                    float cx = (float)x * TERRAIN_CELL - TERRAIN_HALF;
                    float cz = (float)z * TERRAIN_CELL - TERRAIN_HALF;
                    float dx = cx - cam_target.x, dz = cz - cam_target.z;
                    float d2 = dx * dx + dz * dz;
                    int lod_n = (d2 <= 30.0f * 30.0f) ? n : ((d2 <= 60.0f * 60.0f) ? ((n + 1) / 2) : 1);
                    float sw = (d2 <= 30.0f * 30.0f) ? 1.0f : ((d2 <= 60.0f * 60.0f) ? 1.18f : 1.35f);
                    add_cell_grass_clumps(t, x, z, lod_n, sw);
                }
            }
        } else {
            /* Ultra-dense full-map meadow: emit concentric rings nearest-first symmetrically */
            const float ring_r2[3] = { 30.0f * 30.0f, 60.0f * 60.0f, 1e12f };
            const float ring_prev[3] = { -1.0f, 30.0f * 30.0f, 60.0f * 60.0f };
            for (int ring = 0; ring < 3 && t->grass_clump_count < MAX_VISIBLE_GRASS_CLUMPS; ring++) {
                float r2_lo = ring_prev[ring], r2_hi = ring_r2[ring];
                for (int z = min_z; z <= max_z && t->grass_clump_count < MAX_VISIBLE_GRASS_CLUMPS; z++) {
                    for (int x = min_x; x <= max_x && t->grass_clump_count < MAX_VISIBLE_GRASS_CLUMPS; x++) {
                        uint8_t dens = t->grass_density[z * TERRAIN_GRID_N + x];
                        if (dens == 0) continue;
                        float cx = (float)x * TERRAIN_CELL - TERRAIN_HALF;
                        float cz = (float)z * TERRAIN_CELL - TERRAIN_HALF;
                        float dx = cx - cam_target.x, dz = cz - cam_target.z;
                        float d2 = dx * dx + dz * dz;
                        if (d2 <= r2_lo || d2 > r2_hi) continue;
                        int n = (dens > 4) ? 4 : (int)dens;
                        int lod_n = (ring == 0) ? n : ((ring == 1) ? ((n + 1) / 2) : 1);
                        float sw = (ring == 0) ? 1.0f : ((ring == 1) ? 1.18f : 1.35f);
                        add_cell_grass_clumps(t, x, z, lod_n, sw);
                    }
                }
            }
        }
    }

    if (t->grass_clump_count <= 0) {
        t->grass_vert_count = 0;
        return;
    }

    float min_anim_dt = (t->grass_clump_count > 4096) ? 0.030f : 0.0f;
    if (!rebuilt && t->grass_vert_count == t->grass_clump_count * 36 && t->grass_anim_accum < min_anim_dt) {
        return;
    }
    t->grass_anim_accum = 0.0f;

    float *dst = t->grass_verts;
    for (int i = 0; i < t->grass_clump_count; i++) {
        emit_grass_clump_verts(&dst, &t->grass_clumps[i], t->grass_wind_time);
    }
    t->grass_vert_count = t->grass_clump_count * 36;

    if (g_tvbo_supported && t->grass_vbo && t->grass_vert_count > 0) {
        p_tBindBuffer(GL_ARRAY_BUFFER, t->grass_vbo);
        p_tBufferSubData(GL_ARRAY_BUFFER, 0,
                         (ptrdiff_t)((size_t)t->grass_vert_count * 12u * sizeof(float)),
                         t->grass_verts);
        p_tBindBuffer(GL_ARRAY_BUFFER, 0);
    }
}

static void emit_tree_clump_verts(float **dst, const GrassClump *c, float wind_time) {
    /* Gentle majestic breeze sway at upper canopy while keeping trunk anchored at root */
    float wind_x = sinf(wind_time * 1.15f + c->x * 0.22f + c->z * 0.17f) * 0.16f +
                   cosf(wind_time * 0.65f + c->x * 0.10f - c->z * 0.13f) * 0.06f;
    float wind_z = cosf(wind_time * 0.95f + c->z * 0.19f - c->x * 0.15f) * 0.12f;

    float hw = c->width * 0.5f;
    float h = c->height;

    float r0 = c->cr * 0.72f, g0 = c->cg * 0.74f, b0 = c->cb * 0.70f;
    float r1 = c->cr * 0.94f, g1 = c->cg * 0.96f, b1 = c->cb * 0.92f;
    float r2 = c->cr * 1.06f, g2 = c->cg * 1.08f, b2 = c->cb * 1.02f;

    /* 4 crossed 2-segment planes (0, 45, 90, 135 deg) -> aligned trunk + spherical canopy */
    for (int plane = 0; plane < 4; plane++) {
        float ang = c->yaw + (float)plane * 0.78539816f; /* pi/4 */
        float ca = cosf(ang), sa = sinf(ang);
        float bx = -sa, bz = ca;

        Vec3 ax = v3(ca, 0.0f, sa);
        Vec3 base = v3(c->x, c->y - 0.06f, c->z);

        Vec3 L0 = v3_sub(base, v3_scale(ax, hw));
        Vec3 R0 = v3_add(base, v3_scale(ax, hw));

        Vec3 mid_off = v3(wind_x * 0.22f, h * 0.48f, wind_z * 0.22f);
        Vec3 L1 = v3_add(v3_sub(base, v3_scale(ax, hw)), mid_off);
        Vec3 R1 = v3_add(v3_add(base, v3_scale(ax, hw)), mid_off);

        Vec3 top_off = v3(wind_x, h, wind_z);
        Vec3 L2 = v3_add(v3_sub(base, v3_scale(ax, hw)), top_off);
        Vec3 R2 = v3_add(v3_add(base, v3_scale(ax, hw)), top_off);

        Vec3 nL0 = v3_norm(v3(-ax.x * 0.35f + bx * 0.25f, 0.65f, -ax.z * 0.35f + bz * 0.25f));
        Vec3 nR0 = v3_norm(v3( ax.x * 0.35f + bx * 0.25f, 0.65f,  ax.z * 0.35f + bz * 0.25f));
        Vec3 nL1 = v3_norm(v3(-ax.x * 0.45f + bx * 0.30f + wind_x * 0.15f, 0.78f,
                              -ax.z * 0.45f + bz * 0.30f + wind_z * 0.15f));
        Vec3 nR1 = v3_norm(v3( ax.x * 0.45f + bx * 0.30f + wind_x * 0.15f, 0.78f,
                               ax.z * 0.45f + bz * 0.30f + wind_z * 0.15f));
        Vec3 nL2 = v3_norm(v3(-ax.x * 0.25f + bx * 0.20f + wind_x * 0.35f, 0.94f,
                              -ax.z * 0.25f + bz * 0.20f + wind_z * 0.35f));
        Vec3 nR2 = v3_norm(v3( ax.x * 0.25f + bx * 0.20f + wind_x * 0.35f, 0.94f,
                               ax.z * 0.25f + bz * 0.20f + wind_z * 0.35f));

        /* Bottom quad (L0, R0, R1) + (L0, R1, L1) */
        emit_grass_vert(dst, L0, nL0, 0.01f, 0.995f, r0, g0, b0, 1.0f);
        emit_grass_vert(dst, R0, nR0, 0.99f, 0.995f, r0, g0, b0, 1.0f);
        emit_grass_vert(dst, R1, nR1, 0.99f, 0.520f, r1, g1, b1, 1.0f);

        emit_grass_vert(dst, L0, nL0, 0.01f, 0.995f, r0, g0, b0, 1.0f);
        emit_grass_vert(dst, R1, nR1, 0.99f, 0.520f, r1, g1, b1, 1.0f);
        emit_grass_vert(dst, L1, nL1, 0.01f, 0.520f, r1, g1, b1, 1.0f);

        /* Top quad (L1, R1, R2) + (L1, R2, L2) */
        emit_grass_vert(dst, L1, nL1, 0.01f, 0.520f, r1, g1, b1, 1.0f);
        emit_grass_vert(dst, R1, nR1, 0.99f, 0.520f, r1, g1, b1, 1.0f);
        emit_grass_vert(dst, R2, nR2, 0.99f, 0.015f, r2, g2, b2, 1.0f);

        emit_grass_vert(dst, L1, nL1, 0.01f, 0.520f, r1, g1, b1, 1.0f);
        emit_grass_vert(dst, R2, nR2, 0.99f, 0.015f, r2, g2, b2, 1.0f);
        emit_grass_vert(dst, L2, nL2, 0.01f, 0.015f, r2, g2, b2, 1.0f);
    }
}

void terrain_update_trees(Terrain *t, Vec3 cam_target, float dt) {
    if (!t) return;
    t->tree_anim_accum += dt;
    if (!t->trees_enabled || !t->tree_clumps || !t->tree_verts) {
        t->tree_vert_count = 0;
        return;
    }

    bool rebuilt = false;
    float cam_move = v3_len(v3_sub(cam_target, t->tree_last_cam));
    if (t->tree_dirty || cam_move > 8.0f) {
        t->tree_dirty = false;
        t->tree_last_cam = cam_target;
        t->tree_clump_count = 0;
        rebuilt = true;

        for (int z = 1; z < TERRAIN_GRID_N - 1 && t->tree_clump_count < MAX_VISIBLE_TREES; z++) {
            for (int x = 1; x < TERRAIN_GRID_N - 1 && t->tree_clump_count < MAX_VISIBLE_TREES; x++) {
                if (t->tree_density[z * TERRAIN_GRID_N + x] == 0) continue;
                float cx = (float)x * TERRAIN_CELL - TERRAIN_HALF;
                float cz = (float)z * TERRAIN_CELL - TERRAIN_HALF;

                float h0 = hash2d(x * 19 + 7,  z * 23 + 11);
                float h1 = hash2d(x * 31 + 13, z * 37 + 29);
                float h2 = hash2d(x * 43 + 41, z * 53 + 17);
                float h3 = hash2d(x * 61 + 5,  z * 71 + 47);

                GrassClump *tc = &t->tree_clumps[t->tree_clump_count++];
                tc->x = cx + (h0 - 0.5f) * 0.85f;
                tc->z = cz + (h1 - 0.5f) * 0.85f;
                tc->y = terrain_sample_height(t, tc->x, tc->z);
                tc->yaw = h2 * 6.2831853f;
                float scale = 0.84f + h3 * 0.44f; /* varied heights ~4.2m..6.4m */
                tc->width = 4.0f * scale;
                tc->height = 5.0f * scale;
                tc->phase = h0 * 6.2831853f;
                tc->cr = 0.90f + h1 * 0.14f;
                tc->cg = 0.92f + h2 * 0.12f;
                tc->cb = 0.86f + h3 * 0.14f;
            }
        }
    }

    if (t->tree_clump_count <= 0) {
        t->tree_vert_count = 0;
        return;
    }

    float min_anim_dt = (t->tree_clump_count > 512) ? 0.030f : 0.0f;
    if (!rebuilt && t->tree_vert_count == t->tree_clump_count * 48 && t->tree_anim_accum < min_anim_dt) {
        return;
    }
    t->tree_anim_accum = 0.0f;

    float *dst = t->tree_verts;
    for (int i = 0; i < t->tree_clump_count; i++) {
        emit_tree_clump_verts(&dst, &t->tree_clumps[i], t->grass_wind_time);
    }
    t->tree_vert_count = t->tree_clump_count * 48;

    if (g_tvbo_supported && t->tree_vbo && t->tree_vert_count > 0) {
        p_tBindBuffer(GL_ARRAY_BUFFER, t->tree_vbo);
        p_tBufferSubData(GL_ARRAY_BUFFER, 0,
                         (ptrdiff_t)((size_t)t->tree_vert_count * 12u * sizeof(float)),
                         t->tree_verts);
        p_tBindBuffer(GL_ARRAY_BUFFER, 0);
    }
}

static void draw_foliage_arrays(unsigned int tex_id, unsigned int vbo_id,
                                const float *verts, int vert_count,
                                bool wireframe, bool depth_only) {
    if (vert_count <= 0 || !verts) return;

    GLboolean was_cull = glIsEnabled(GL_CULL_FACE);
    glDisable(GL_CULL_FACE);
    if (!wireframe && tex_id) {
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, tex_id);
        glEnable(GL_ALPHA_TEST);
        glAlphaFunc(GL_GREATER, 0.34f);
    }

    if (wireframe && !depth_only) {
        glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    }

    bool use_vbo = (g_tvbo_supported && vbo_id != 0);
    glEnableClientState(GL_VERTEX_ARRAY);
    if (!wireframe) glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    if (!depth_only) {
        glEnableClientState(GL_NORMAL_ARRAY);
        glEnableClientState(GL_COLOR_ARRAY);
    }

    if (use_vbo) {
        p_tBindBuffer(GL_ARRAY_BUFFER, vbo_id);
        glVertexPointer(3, GL_FLOAT, 48, (const void *)0);
        if (!depth_only) glNormalPointer(GL_FLOAT, 48, (const void *)12);
        if (!wireframe) glTexCoordPointer(2, GL_FLOAT, 48, (const void *)24);
        if (!depth_only) glColorPointer(4, GL_FLOAT, 48, (const void *)32);
    } else {
        glVertexPointer(3, GL_FLOAT, 48, verts);
        if (!depth_only) glNormalPointer(GL_FLOAT, 48, verts + 3);
        if (!wireframe) glTexCoordPointer(2, GL_FLOAT, 48, verts + 6);
        if (!depth_only) glColorPointer(4, GL_FLOAT, 48, verts + 8);
    }

    glDrawArrays(GL_TRIANGLES, 0, vert_count);

    if (use_vbo) p_tBindBuffer(GL_ARRAY_BUFFER, 0);
    if (!depth_only) {
        glDisableClientState(GL_COLOR_ARRAY);
        glDisableClientState(GL_NORMAL_ARRAY);
    }
    if (!wireframe) glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);

    if (wireframe && !depth_only) {
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    }
    if (!wireframe && tex_id) {
        glDisable(GL_ALPHA_TEST);
        glDisable(GL_TEXTURE_2D);
    }
    glColor3f(1.0f, 1.0f, 1.0f);
    if (was_cull) {
        glEnable(GL_CULL_FACE);
    }
}

void terrain_draw_grass(const Terrain *t, bool wireframe, bool depth_only) {
    if (!t || !t->grass_enabled) return;
    draw_foliage_arrays(t->grass_tex_id, t->grass_vbo, t->grass_verts,
                        t->grass_vert_count, wireframe, depth_only);
}

void terrain_draw_trees(const Terrain *t, bool wireframe, bool depth_only) {
    if (!t || !t->trees_enabled) return;
    draw_foliage_arrays(t->tree_tex_id, t->tree_vbo, t->tree_verts,
                        t->tree_vert_count, wireframe, depth_only);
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

    /* Outer UE5-style brush ring conforming to terrain height (emerald/green for foliage) */
    glLineWidth(2.2f);
    if (t->brush_mode == BRUSH_GRASS) glColor3f(0.32f, 0.96f, 0.42f);
    else if (t->brush_mode == BRUSH_TREE) glColor3f(0.18f, 0.82f, 0.36f);
    else glColor3f(0.22f, 0.88f, 1.0f);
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
