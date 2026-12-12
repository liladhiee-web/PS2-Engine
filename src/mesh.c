#include "mesh.h"
#include "model_loader.h"
#include "tex_loader.h"
#include "grass_tex_data.h"
#include "tree_tex_data.h"
#include <windows.h>
#include <GL/gl.h>
#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER 0x8892
#endif
#ifndef GL_STATIC_DRAW
#define GL_STATIC_DRAW 0x88E4
#endif

typedef void (APIENTRY *PFN_GLGENBUFFERS)(GLsizei n, GLuint *buffers);
typedef void (APIENTRY *PFN_GLDELETEBUFFERS)(GLsizei n, const GLuint *buffers);
typedef void (APIENTRY *PFN_GLBINDBUFFER)(GLenum target, GLuint buffer);
typedef void (APIENTRY *PFN_GLBUFFERDATA)(GLenum target, ptrdiff_t size, const void *data, GLenum usage);

static PFN_GLGENBUFFERS p_glGenBuffers = NULL;
static PFN_GLDELETEBUFFERS p_glDeleteBuffers = NULL;
static PFN_GLBINDBUFFER p_glBindBuffer = NULL;
static PFN_GLBUFFERDATA p_glBufferData = NULL;
static bool g_vbo_loaded = false;
static bool g_vbo_supported = false;

static void ensure_vbo_funcs(void) {
    if (g_vbo_loaded) return;
    g_vbo_loaded = true;
    if (!wglGetCurrentContext()) return;

    p_glGenBuffers = (PFN_GLGENBUFFERS)(void *)wglGetProcAddress("glGenBuffers");
    p_glDeleteBuffers = (PFN_GLDELETEBUFFERS)(void *)wglGetProcAddress("glDeleteBuffers");
    p_glBindBuffer = (PFN_GLBINDBUFFER)(void *)wglGetProcAddress("glBindBuffer");
    p_glBufferData = (PFN_GLBUFFERDATA)(void *)wglGetProcAddress("glBufferData");

    if (!p_glGenBuffers) {
        p_glGenBuffers = (PFN_GLGENBUFFERS)(void *)wglGetProcAddress("glGenBuffersARB");
        p_glDeleteBuffers = (PFN_GLDELETEBUFFERS)(void *)wglGetProcAddress("glDeleteBuffersARB");
        p_glBindBuffer = (PFN_GLBINDBUFFER)(void *)wglGetProcAddress("glBindBufferARB");
        p_glBufferData = (PFN_GLBUFFERDATA)(void *)wglGetProcAddress("glBufferDataARB");
    }

    g_vbo_supported = (p_glGenBuffers && p_glDeleteBuffers && p_glBindBuffer && p_glBufferData);
}

static Mesh g_meshes[SHAPE_COUNT];
static Mesh g_custom_meshes[MAX_CUSTOM_MESHES];
static char g_custom_names[MAX_CUSTOM_MESHES][48];
static char g_custom_paths[MAX_CUSTOM_MESHES][MAX_PATH];
static char g_custom_tex_paths[MAX_CUSTOM_MESHES][MAX_PATH];
static int  g_custom_count = 0;

static void mesh_add_tri_uv(Mesh *m, int *cap, Vec3 a, Vec3 b, Vec3 c,
                            Vec3 na, Vec3 nb, Vec3 nc,
                            Vec2 ua, Vec2 ub, Vec2 uc) {
    if (m->tri_count >= *cap) {
        *cap = (*cap == 0) ? 64 : (*cap * 2);
        m->tris = (MeshTri *)realloc(m->tris, (size_t)(*cap) * sizeof(MeshTri));
    }
    MeshTri *t = &m->tris[m->tri_count++];
    t->v[0] = a;  t->v[1] = b;  t->v[2] = c;
    t->n[0] = na; t->n[1] = nb; t->n[2] = nc;
    t->uv[0] = ua; t->uv[1] = ub; t->uv[2] = uc;
}

static void mesh_add_tri(Mesh *m, int *cap, Vec3 a, Vec3 b, Vec3 c,
                         Vec3 na, Vec3 nb, Vec3 nc) {
    Vec2 z = {0.0f, 0.0f};
    mesh_add_tri_uv(m, cap, a, b, c, na, nb, nc, z, z, z);
}

static void mesh_add_flat_tri(Mesh *m, int *cap, Vec3 a, Vec3 b, Vec3 c) {
    Vec3 n = v3_norm(v3_cross(v3_sub(b, a), v3_sub(c, a)));
    mesh_add_tri(m, cap, a, b, c, n, n, n);
}

static void mesh_add_flat_quad(Mesh *m, int *cap, Vec3 a, Vec3 b, Vec3 c, Vec3 d) {
    mesh_add_flat_tri(m, cap, a, b, c);
    mesh_add_flat_tri(m, cap, a, c, d);
}

static void mesh_compute_bounds(Mesh *m) {
    if (m->tri_count == 0) {
        m->bounds_min = v3(-0.25f, -0.25f, -0.25f);
        m->bounds_max = v3( 0.25f,  0.25f,  0.25f);
        m->bounds_center = v3(0, 0, 0);
        m->bound_radius = 0.45f;
        return;
    }
    Vec3 mn = m->tris[0].v[0];
    Vec3 mx = m->tris[0].v[0];
    for (int i = 0; i < m->tri_count; i++) {
        for (int k = 0; k < 3; k++) {
            Vec3 p = m->tris[i].v[k];
            if (p.x < mn.x) mn.x = p.x;
            if (p.y < mn.y) mn.y = p.y;
            if (p.z < mn.z) mn.z = p.z;
            if (p.x > mx.x) mx.x = p.x;
            if (p.y > mx.y) mx.y = p.y;
            if (p.z > mx.z) mx.z = p.z;
        }
    }
    m->bounds_min = mn;
    m->bounds_max = mx;
    m->bounds_center = v3_scale(v3_add(mn, mx), 0.5f);
    m->bound_radius = v3_len(v3_sub(mx, m->bounds_center));
}

/* --- BVH Builder for Fast Raycasting on Complex Meshes --- */
static void bvh_update_bounds(const Mesh *m, BVHNode *node, const int *indices) {
    Vec3 mn = v3(1e30f, 1e30f, 1e30f);
    Vec3 mx = v3(-1e30f, -1e30f, -1e30f);
    for (int i = 0; i < node->tri_count; i++) {
        const MeshTri *t = &m->tris[indices[node->left_first + i]];
        for (int k = 0; k < 3; k++) {
            Vec3 p = t->v[k];
            if (p.x < mn.x) mn.x = p.x;
            if (p.y < mn.y) mn.y = p.y;
            if (p.z < mn.z) mn.z = p.z;
            if (p.x > mx.x) mx.x = p.x;
            if (p.y > mx.y) mx.y = p.y;
            if (p.z > mx.z) mx.z = p.z;
        }
    }
    node->bmin = mn;
    node->bmax = mx;
}

static void bvh_subdivide(Mesh *m, int node_idx, int *nodes_used, int depth) {
    BVHNode *node = &m->bvh_nodes[node_idx];
    if (node->tri_count <= 8 || depth >= 28) return;

    Vec3 ext = v3_sub(node->bmax, node->bmin);
    int axis = 0;
    if (ext.y > ext.x) axis = 1;
    if (ext.z > ((axis == 0) ? ext.x : ext.y)) axis = 2;

    float split_pos = (((axis == 0) ? node->bmin.x : (axis == 1 ? node->bmin.y : node->bmin.z)) +
                       ((axis == 0) ? node->bmax.x : (axis == 1 ? node->bmax.y : node->bmax.z))) * 0.5f;

    int i = node->left_first;
    int j = i + node->tri_count - 1;
    while (i <= j) {
        const MeshTri *t = &m->tris[m->bvh_indices[i]];
        float c = (axis == 0) ? (t->v[0].x + t->v[1].x + t->v[2].x) / 3.0f :
                  (axis == 1) ? (t->v[0].y + t->v[1].y + t->v[2].y) / 3.0f :
                                (t->v[0].z + t->v[1].z + t->v[2].z) / 3.0f;
        if (c < split_pos) {
            i++;
        } else {
            int tmp = m->bvh_indices[i];
            m->bvh_indices[i] = m->bvh_indices[j];
            m->bvh_indices[j] = tmp;
            j--;
        }
    }

    int left_cnt = i - node->left_first;
    if (left_cnt == 0 || left_cnt == node->tri_count) return;

    int left_idx = (*nodes_used)++;
    int right_idx = (*nodes_used)++;

    m->bvh_nodes[left_idx].left_first = node->left_first;
    m->bvh_nodes[left_idx].tri_count = left_cnt;
    bvh_update_bounds(m, &m->bvh_nodes[left_idx], m->bvh_indices);

    m->bvh_nodes[right_idx].left_first = i;
    m->bvh_nodes[right_idx].tri_count = node->tri_count - left_cnt;
    bvh_update_bounds(m, &m->bvh_nodes[right_idx], m->bvh_indices);

    node->left_first = left_idx;
    node->tri_count = 0;

    bvh_subdivide(m, left_idx, nodes_used, depth + 1);
    bvh_subdivide(m, right_idx, nodes_used, depth + 1);
}

static void mesh_build_bvh(Mesh *m) {
    free(m->bvh_nodes); m->bvh_nodes = NULL;
    free(m->bvh_indices); m->bvh_indices = NULL;
    m->bvh_node_count = 0;
    if (m->tri_count <= 128) return;

    m->bvh_indices = (int *)malloc((size_t)m->tri_count * sizeof(int));
    m->bvh_nodes = (BVHNode *)malloc((size_t)(m->tri_count * 2) * sizeof(BVHNode));
    if (!m->bvh_indices || !m->bvh_nodes) {
        free(m->bvh_indices); m->bvh_indices = NULL;
        free(m->bvh_nodes); m->bvh_nodes = NULL;
        return;
    }
    for (int i = 0; i < m->tri_count; i++) m->bvh_indices[i] = i;

    int nodes_used = 1;
    m->bvh_nodes[0].left_first = 0;
    m->bvh_nodes[0].tri_count = m->tri_count;
    bvh_update_bounds(m, &m->bvh_nodes[0], m->bvh_indices);
    bvh_subdivide(m, 0, &nodes_used, 0);
    m->bvh_node_count = nodes_used;
}

static void mesh_upload_gpu(Mesh *m) {
    if (m->tri_count <= 0) return;

    size_t vfloat_cnt = (size_t)m->tri_count * 3u * 8u;
    float *buf = (float *)malloc(vfloat_cnt * sizeof(float));
    if (!buf) return;

    float *dst = buf;
    for (int i = 0; i < m->tri_count; i++) {
        const MeshTri *t = &m->tris[i];
        for (int k = 0; k < 3; k++) {
            *dst++ = t->v[k].x; *dst++ = t->v[k].y; *dst++ = t->v[k].z;
            *dst++ = t->n[k].x; *dst++ = t->n[k].y; *dst++ = t->n[k].z;
            *dst++ = t->uv[k].x; *dst++ = t->uv[k].y;
        }
    }

    ensure_vbo_funcs();
    if (g_vbo_supported) {
        if (m->vbo_id == 0) p_glGenBuffers(1, &m->vbo_id);
        p_glBindBuffer(GL_ARRAY_BUFFER, m->vbo_id);
        p_glBufferData(GL_ARRAY_BUFFER, (ptrdiff_t)(vfloat_cnt * sizeof(float)), buf, GL_STATIC_DRAW);
        p_glBindBuffer(GL_ARRAY_BUFFER, 0);
        free(buf);
        free(m->packed_verts);
        m->packed_verts = NULL;
    } else {
        free(m->packed_verts);
        m->packed_verts = buf;
    }
}

void mesh_add_submesh(Mesh *m, int tri_start, int tri_count, unsigned int tex_id,
                      const float *color3) {
    if (tri_count <= 0) return;
    if (m->submesh_count >= m->submesh_cap) {
        m->submesh_cap = (m->submesh_cap == 0) ? 8 : (m->submesh_cap * 2);
        m->submeshes = (MeshSubmesh *)realloc(m->submeshes, (size_t)m->submesh_cap * sizeof(MeshSubmesh));
    }
    MeshSubmesh *sm = &m->submeshes[m->submesh_count++];
    sm->tri_start = tri_start;
    sm->tri_count = tri_count;
    sm->tex_id = tex_id;
    if (color3) {
        sm->color[0] = color3[0];
        sm->color[1] = color3[1];
        sm->color[2] = color3[2];
        sm->has_color = true;
    } else {
        sm->color[0] = sm->color[1] = sm->color[2] = 1.0f;
        sm->has_color = false;
    }
    if (m->tex_id == 0 && tex_id != 0) {
        m->tex_id = tex_id;
    }
}

bool mesh_set_custom_texture(int custom_id, const char *img_path) {
    if (custom_id < 0 || custom_id >= g_custom_count) return false;
    unsigned int tid = tex_load_from_file(img_path);
    if (!tid) return false;

    Mesh *m = &g_custom_meshes[custom_id];
    if (wglGetCurrentContext()) {
        for (int i = 0; i < m->submesh_count; i++) {
            if (m->submeshes[i].tex_id && m->submeshes[i].tex_id != m->tex_id) {
                glDeleteTextures(1, &m->submeshes[i].tex_id);
            }
            m->submeshes[i].tex_id = tid;
        }
        if (m->tex_id) glDeleteTextures(1, &m->tex_id);
    }
    m->tex_id = tid;
    if (img_path && img_path[0]) {
        DWORD n = GetFullPathNameA(img_path, MAX_PATH, g_custom_tex_paths[custom_id], NULL);
        if (n == 0 || n >= MAX_PATH) {
            snprintf(g_custom_tex_paths[custom_id], MAX_PATH, "%s", img_path);
        }
    }
    return true;
}

static void mesh_free_one(Mesh *m) {
    if (wglGetCurrentContext()) {
        if (m->vbo_id && g_vbo_supported) p_glDeleteBuffers(1, &m->vbo_id);
        for (int i = 0; i < m->submesh_count; i++) {
            unsigned int stex = m->submeshes[i].tex_id;
            if (stex && stex != m->tex_id) {
                /* Avoid double-deleting duplicate texture IDs */
                bool dup = false;
                for (int j = 0; j < i; j++) {
                    if (m->submeshes[j].tex_id == stex) { dup = true; break; }
                }
                if (!dup) glDeleteTextures(1, &stex);
            }
        }
        if (m->tex_id) glDeleteTextures(1, &m->tex_id);
    }
    m->vbo_id = 0;
    m->tex_id = 0;
    free(m->submeshes);    m->submeshes = NULL;
    m->submesh_count = 0;
    m->submesh_cap = 0;
    free(m->packed_verts); m->packed_verts = NULL;
    free(m->bvh_nodes);    m->bvh_nodes = NULL;
    free(m->bvh_indices);  m->bvh_indices = NULL;
    m->bvh_node_count = 0;
    free(m->skel);         m->skel = NULL;
    free(m->skin_verts);   m->skin_verts = NULL;
    m->skin_vert_cap = 0;
    anim_lib_free(&m->anims);
    free(m->tris);         m->tris = NULL;
    m->tri_count = 0;
}

static void build_cube(Mesh *m) {
    int cap = 0;
    float s = 0.5f;
    Vec3 p000 = v3(-s,-s,-s), p001 = v3(-s,-s, s);
    Vec3 p010 = v3(-s, s,-s), p011 = v3(-s, s, s);
    Vec3 p100 = v3( s,-s,-s), p101 = v3( s,-s, s);
    Vec3 p110 = v3( s, s,-s), p111 = v3( s, s, s);

    mesh_add_flat_quad(m, &cap, p001, p101, p111, p011); /* +Z */
    mesh_add_flat_quad(m, &cap, p100, p000, p010, p110); /* -Z */
    mesh_add_flat_quad(m, &cap, p011, p111, p110, p010); /* +Y */
    mesh_add_flat_quad(m, &cap, p000, p100, p101, p001); /* -Y */
    mesh_add_flat_quad(m, &cap, p101, p100, p110, p111); /* +X */
    mesh_add_flat_quad(m, &cap, p000, p001, p011, p010); /* -X */
}

static void build_sphere(Mesh *m) {
    int cap = 0;
    int stacks = 8;
    int slices = 12;
    float r = 0.5f;

    for (int i = 0; i < stacks; i++) {
        float phi0 = (float)M_PI * (float)i / (float)stacks;
        float phi1 = (float)M_PI * (float)(i + 1) / (float)stacks;
        for (int j = 0; j < slices; j++) {
            float th0 = 2.0f * (float)M_PI * (float)j / (float)slices;
            float th1 = 2.0f * (float)M_PI * (float)(j + 1) / (float)slices;

            Vec3 n00 = v3(sinf(phi0)*cosf(th0), cosf(phi0), sinf(phi0)*sinf(th0));
            Vec3 n10 = v3(sinf(phi1)*cosf(th0), cosf(phi1), sinf(phi1)*sinf(th0));
            Vec3 n11 = v3(sinf(phi1)*cosf(th1), cosf(phi1), sinf(phi1)*sinf(th1));
            Vec3 n01 = v3(sinf(phi0)*cosf(th1), cosf(phi0), sinf(phi0)*sinf(th1));

            Vec3 p00 = v3_scale(n00, r);
            Vec3 p10 = v3_scale(n10, r);
            Vec3 p11 = v3_scale(n11, r);
            Vec3 p01 = v3_scale(n01, r);

            if (i != 0) {
                mesh_add_tri(m, &cap, p00, p01, p11, n00, n01, n11);
            }
            if (i != stacks - 1) {
                mesh_add_tri(m, &cap, p00, p11, p10, n00, n11, n10);
            }
        }
    }
}

static void build_cylinder(Mesh *m) {
    int cap = 0;
    int segs = 14;
    float r = 0.5f;
    float h = 0.5f;
    Vec3 top_c = v3(0,  h, 0);
    Vec3 bot_c = v3(0, -h, 0);

    for (int i = 0; i < segs; i++) {
        float a0 = 2.0f * (float)M_PI * (float)i / (float)segs;
        float a1 = 2.0f * (float)M_PI * (float)(i + 1) / (float)segs;
        Vec3 n0 = v3(cosf(a0), 0, sinf(a0));
        Vec3 n1 = v3(cosf(a1), 0, sinf(a1));

        Vec3 t0 = v3(r * n0.x,  h, r * n0.z);
        Vec3 t1 = v3(r * n1.x,  h, r * n1.z);
        Vec3 b0 = v3(r * n0.x, -h, r * n0.z);
        Vec3 b1 = v3(r * n1.x, -h, r * n1.z);

        /* Side */
        mesh_add_tri(m, &cap, b0, t0, t1, n0, n0, n1);
        mesh_add_tri(m, &cap, b0, t1, b1, n0, n1, n1);
        /* Caps */
        mesh_add_flat_tri(m, &cap, top_c, t1, t0);
        mesh_add_flat_tri(m, &cap, bot_c, b0, b1);
    }
}

static void build_cone(Mesh *m) {
    int cap = 0;
    int segs = 14;
    float r = 0.5f;
    float h = 0.5f;
    Vec3 apex = v3(0, h, 0);
    Vec3 bot_c = v3(0, -h, 0);

    for (int i = 0; i < segs; i++) {
        float a0 = 2.0f * (float)M_PI * (float)i / (float)segs;
        float a1 = 2.0f * (float)M_PI * (float)(i + 1) / (float)segs;
        Vec3 b0 = v3(r * cosf(a0), -h, r * sinf(a0));
        Vec3 b1 = v3(r * cosf(a1), -h, r * sinf(a1));

        mesh_add_flat_tri(m, &cap, b0, apex, b1);
        mesh_add_flat_tri(m, &cap, bot_c, b0, b1);
    }
}

static void build_plane(Mesh *m) {
    int cap = 0;
    float s = 0.5f;
    Vec3 a = v3(-s, 0,  s);
    Vec3 b = v3( s, 0,  s);
    Vec3 c = v3( s, 0, -s);
    Vec3 d = v3(-s, 0, -s);
    mesh_add_flat_quad(m, &cap, a, b, c, d);
    mesh_add_flat_quad(m, &cap, d, c, b, a);
}

static void build_pyramid(Mesh *m) {
    int cap = 0;
    float s = 0.5f;
    Vec3 apex = v3(0, s, 0);
    Vec3 p0 = v3(-s, -s,  s);
    Vec3 p1 = v3( s, -s,  s);
    Vec3 p2 = v3( s, -s, -s);
    Vec3 p3 = v3(-s, -s, -s);

    mesh_add_flat_tri(m, &cap, p0, p1, apex);
    mesh_add_flat_tri(m, &cap, p1, p2, apex);
    mesh_add_flat_tri(m, &cap, p2, p3, apex);
    mesh_add_flat_tri(m, &cap, p3, p0, apex);
    mesh_add_flat_quad(m, &cap, p3, p2, p1, p0);
}

static void build_torus(Mesh *m) {
    int cap = 0;
    int major_segs = 14;
    int minor_segs = 10;
    float R = 0.36f;
    float r = 0.14f;

    for (int i = 0; i < major_segs; i++) {
        float u0 = 2.0f * (float)M_PI * (float)i / (float)major_segs;
        float u1 = 2.0f * (float)M_PI * (float)(i + 1) / (float)major_segs;
        for (int j = 0; j < minor_segs; j++) {
            float v0 = 2.0f * (float)M_PI * (float)j / (float)minor_segs;
            float v1 = 2.0f * (float)M_PI * (float)(j + 1) / (float)minor_segs;

            float cu0 = cosf(u0), su0 = sinf(u0);
            float cu1 = cosf(u1), su1 = sinf(u1);
            float cv0 = cosf(v0), sv0 = sinf(v0);
            float cv1 = cosf(v1), sv1 = sinf(v1);

            Vec3 p00 = v3((R + r*cv0)*cu0, r*sv0, (R + r*cv0)*su0);
            Vec3 p10 = v3((R + r*cv0)*cu1, r*sv0, (R + r*cv0)*su1);
            Vec3 p11 = v3((R + r*cv1)*cu1, r*sv1, (R + r*cv1)*su1);
            Vec3 p01 = v3((R + r*cv1)*cu0, r*sv1, (R + r*cv1)*su0);

            Vec3 n00 = v3(cv0*cu0, sv0, cv0*su0);
            Vec3 n10 = v3(cv0*cu1, sv0, cv0*su1);
            Vec3 n11 = v3(cv1*cu1, sv1, cv1*su1);
            Vec3 n01 = v3(cv1*cu0, sv1, cv1*su0);

            mesh_add_tri(m, &cap, p00, p10, p11, n00, n10, n11);
            mesh_add_tri(m, &cap, p00, p11, p01, n00, n11, n01);
        }
    }
}

static void add_bone_box(Mesh *m, int *tri_cap, Vec3 center, Vec3 half, int bone_idx) {
    float x0 = center.x - half.x, x1 = center.x + half.x;
    float y0 = center.y - half.y, y1 = center.y + half.y;
    float z0 = center.z - half.z, z1 = center.z + half.z;
    Vec3 p000 = v3(x0,y0,z0), p001 = v3(x0,y0,z1);
    Vec3 p010 = v3(x0,y1,z0), p011 = v3(x0,y1,z1);
    Vec3 p100 = v3(x1,y0,z0), p101 = v3(x1,y0,z1);
    Vec3 p110 = v3(x1,y1,z0), p111 = v3(x1,y1,z1);

    int prev_t = m->tri_count;
    mesh_add_flat_quad(m, tri_cap, p001, p101, p111, p011);
    mesh_add_flat_quad(m, tri_cap, p100, p000, p010, p110);
    mesh_add_flat_quad(m, tri_cap, p011, p111, p110, p010);
    mesh_add_flat_quad(m, tri_cap, p000, p100, p101, p001);
    mesh_add_flat_quad(m, tri_cap, p101, p100, p110, p111);
    mesh_add_flat_quad(m, tri_cap, p000, p001, p011, p010);

    int v_need = m->tri_count * 3;
    if (v_need > m->skin_vert_cap) {
        m->skin_vert_cap = v_need * 2;
        m->skin_verts = (SkinVert *)realloc(m->skin_verts, (size_t)m->skin_vert_cap * sizeof(SkinVert));
    }
    for (int ti = prev_t; ti < m->tri_count; ti++) {
        for (int k = 0; k < 3; k++) {
            SkinVert *sv = &m->skin_verts[ti * 3 + k];
            memset(sv, 0, sizeof(*sv));
            sv->j[0] = (uint16_t)bone_idx;
            sv->w[0] = 1.0f;
        }
    }
}

static void add_skel_bone(Skeleton *sk, const char *name, int parent, Vec3 rest_pos) {
    int idx = sk->count++;
    Bone *b = &sk->bones[idx];
    snprintf(b->name, sizeof(b->name), "%s", name);
    b->parent = parent;
    b->rest_pos = rest_pos;
    b->rest_rot = q_ident();
    b->rest_scale = v3(1, 1, 1);
    b->inv_bind = m4_identity();
}

static void build_fighter_rigged(Mesh *m) {
    Skeleton *sk = (Skeleton *)calloc(1, sizeof(Skeleton));
    if (!sk) return;

    add_skel_bone(sk, "Pelvis",     -1, v3( 0.00f,  0.92f, 0.0f)); /* 0 */
    add_skel_bone(sk, "Spine",       0, v3( 0.00f,  0.22f, 0.0f)); /* 1 */
    add_skel_bone(sk, "Chest",       1, v3( 0.00f,  0.26f, 0.0f)); /* 2 */
    add_skel_bone(sk, "Head",        2, v3( 0.00f,  0.24f, 0.0f)); /* 3 */
    add_skel_bone(sk, "L_UpperArm",  2, v3(-0.24f,  0.14f, 0.0f)); /* 4 */
    add_skel_bone(sk, "L_Forearm",   4, v3(-0.28f,  0.00f, 0.0f)); /* 5 */
    add_skel_bone(sk, "L_Hand",      5, v3(-0.26f,  0.00f, 0.0f)); /* 6 */
    add_skel_bone(sk, "R_UpperArm",  2, v3( 0.24f,  0.14f, 0.0f)); /* 7 */
    add_skel_bone(sk, "R_Forearm",   7, v3( 0.28f,  0.00f, 0.0f)); /* 8 */
    add_skel_bone(sk, "R_Hand",      8, v3( 0.26f,  0.00f, 0.0f)); /* 9 */
    add_skel_bone(sk, "L_Thigh",     0, v3(-0.11f, -0.04f, 0.0f)); /* 10 */
    add_skel_bone(sk, "L_Shin",     10, v3( 0.00f, -0.44f, 0.0f)); /* 11 */
    add_skel_bone(sk, "L_Foot",     11, v3( 0.00f, -0.44f, 0.0f)); /* 12 */
    add_skel_bone(sk, "R_Thigh",     0, v3( 0.11f, -0.04f, 0.0f)); /* 13 */
    add_skel_bone(sk, "R_Shin",     13, v3( 0.00f, -0.44f, 0.0f)); /* 14 */
    add_skel_bone(sk, "R_Foot",     14, v3( 0.00f, -0.44f, 0.0f)); /* 15 */

    Mat4 bw[MAX_BONES];
    for (int i = 0; i < sk->count; i++) {
        Mat4 loc = m4_translate(sk->bones[i].rest_pos);
        bw[i] = (sk->bones[i].parent >= 0) ? m4_mul(bw[sk->bones[i].parent], loc) : loc;
        m4_inverse(bw[i], &sk->bones[i].inv_bind);
    }
    m->skel = sk;

    int cap = 0;
    /* Build low-poly PS2 fighter body parts around each bone's rest position */
    add_bone_box(m, &cap, v3( 0.00f, 0.96f, 0.00f), v3(0.18f, 0.11f, 0.12f), 0);  /* Pelvis */
    add_bone_box(m, &cap, v3( 0.00f, 1.18f, 0.00f), v3(0.16f, 0.13f, 0.11f), 1);  /* Spine */
    add_bone_box(m, &cap, v3( 0.00f, 1.44f, 0.00f), v3(0.21f, 0.15f, 0.13f), 2);  /* Chest */
    add_bone_box(m, &cap, v3( 0.00f, 1.72f, 0.00f), v3(0.12f, 0.14f, 0.13f), 3);  /* Head */
    add_bone_box(m, &cap, v3(-0.37f, 1.54f, 0.00f), v3(0.13f, 0.06f, 0.06f), 4);  /* L UpperArm */
    add_bone_box(m, &cap, v3(-0.64f, 1.54f, 0.00f), v3(0.12f, 0.05f, 0.05f), 5);  /* L Forearm */
    add_bone_box(m, &cap, v3(-0.84f, 1.54f, 0.00f), v3(0.07f, 0.05f, 0.06f), 6);  /* L Hand */
    add_bone_box(m, &cap, v3( 0.37f, 1.54f, 0.00f), v3(0.13f, 0.06f, 0.06f), 7);  /* R UpperArm */
    add_bone_box(m, &cap, v3( 0.64f, 1.54f, 0.00f), v3(0.12f, 0.05f, 0.05f), 8);  /* R Forearm */
    add_bone_box(m, &cap, v3( 0.84f, 1.54f, 0.00f), v3(0.07f, 0.05f, 0.06f), 9);  /* R Hand */
    add_bone_box(m, &cap, v3(-0.11f, 0.68f, 0.00f), v3(0.08f, 0.21f, 0.08f), 10); /* L Thigh */
    add_bone_box(m, &cap, v3(-0.11f, 0.26f, 0.00f), v3(0.065f,0.20f, 0.07f), 11); /* L Shin */
    add_bone_box(m, &cap, v3(-0.11f, 0.04f, 0.05f), v3(0.07f, 0.04f, 0.12f), 12); /* L Foot */
    add_bone_box(m, &cap, v3( 0.11f, 0.68f, 0.00f), v3(0.08f, 0.21f, 0.08f), 13); /* R Thigh */
    add_bone_box(m, &cap, v3( 0.11f, 0.26f, 0.00f), v3(0.065f,0.20f, 0.07f), 14); /* R Shin */
    add_bone_box(m, &cap, v3( 0.11f, 0.04f, 0.05f), v3(0.07f, 0.04f, 0.12f), 15); /* R Foot */

    m->norm_scale = 1.0f;
    anim_build_fighter_clips(&m->anims, m->skel);
}

static void add_grass_tuft_3d(Mesh *m, int *cap, float cx, float cz, float yaw,
                              float width, float height) {
    float hw = width * 0.5f;
    for (int plane = 0; plane < 3; plane++) {
        float ang = yaw + (float)plane * 1.04719755f;
        float ca = cosf(ang), sa = sinf(ang);
        float bx = -sa, bz = ca;
        float bow = height * 0.10f * ((plane & 1) ? -1.0f : 1.0f);

        Vec3 ax = v3(ca, 0.0f, sa);
        Vec3 base = v3(cx, 0.0f, cz);

        Vec3 L0 = v3_sub(base, v3_scale(ax, hw * 0.88f));
        Vec3 R0 = v3_add(base, v3_scale(ax, hw * 0.88f));
        Vec3 L1 = v3_add(v3_sub(base, v3_scale(ax, hw)), v3(bx * bow * 0.8f, height * 0.52f, bz * bow * 0.8f));
        Vec3 R1 = v3_add(v3_add(base, v3_scale(ax, hw)), v3(bx * bow * 0.8f, height * 0.52f, bz * bow * 0.8f));
        Vec3 L2 = v3_add(v3_sub(base, v3_scale(ax, hw * 1.12f)), v3(bx * bow * 1.9f, height, bz * bow * 1.9f));
        Vec3 R2 = v3_add(v3_add(base, v3_scale(ax, hw * 1.12f)), v3(bx * bow * 1.9f, height, bz * bow * 1.9f));

        Vec3 n0 = v3_norm(v3(bx * 0.20f, 0.96f, bz * 0.20f));
        Vec3 n1 = v3_norm(v3(bx * 0.35f, 0.92f, bz * 0.35f));
        Vec3 n2 = v3_norm(v3(bx * 0.45f, 0.88f, bz * 0.45f));

        Vec2 u00 = {0.02f, 0.99f}, u10 = {0.98f, 0.99f};
        Vec2 u01 = {0.02f, 0.49f}, u11 = {0.98f, 0.49f};
        Vec2 u02 = {0.02f, 0.02f}, u12 = {0.98f, 0.02f};

        mesh_add_tri_uv(m, cap, L0, R0, R1, n0, n0, n1, u00, u10, u11);
        mesh_add_tri_uv(m, cap, L0, R1, L1, n0, n1, n1, u00, u11, u01);
        mesh_add_tri_uv(m, cap, L1, R1, R2, n1, n1, n2, u01, u11, u12);
        mesh_add_tri_uv(m, cap, L1, R2, L2, n1, n2, n2, u01, u12, u02);
    }
}

static void build_grass_patch(Mesh *m) {
    int cap = 0;
    /* 5 clustered crossed-curved tufts forming a thick, volumetric 3D grass patch */
    add_grass_tuft_3d(m, &cap,  0.00f,  0.00f, 0.25f, 0.92f, 0.88f);
    add_grass_tuft_3d(m, &cap,  0.24f,  0.16f, 1.10f, 0.76f, 0.72f);
    add_grass_tuft_3d(m, &cap, -0.22f,  0.18f, 2.25f, 0.78f, 0.74f);
    add_grass_tuft_3d(m, &cap,  0.18f, -0.24f, 0.85f, 0.74f, 0.68f);
    add_grass_tuft_3d(m, &cap, -0.20f, -0.20f, 1.75f, 0.76f, 0.70f);
    m->alpha_cutout = true;
    m->tex_id = tex_load_foliage_from_memory(g_builtin_grass_png, sizeof(g_builtin_grass_png));
}

static void build_tree_3d(Mesh *m) {
    int cap = 0;
    const float width = 4.0f;
    const float height = 5.0f;
    const float hw = width * 0.5f;

    /* 4 crossed vertical planes at 0, 45, 90, 135 deg with aligned center trunk + spherical canopy normals */
    for (int plane = 0; plane < 4; plane++) {
        float ang = 0.20f + (float)plane * 0.78539816f; /* pi/4 */
        float ca = cosf(ang), sa = sinf(ang);
        float bx = -sa, bz = ca;
        float ph = height * (0.94f + 0.06f * cosf((float)plane * 1.7f));

        Vec3 ax = v3(ca, 0.0f, sa);
        Vec3 L0 = v3_scale(ax, -hw);
        Vec3 R0 = v3_scale(ax,  hw);
        Vec3 L1 = v3_add(v3_scale(ax, -hw), v3(0.0f, ph * 0.48f, 0.0f));
        Vec3 R1 = v3_add(v3_scale(ax,  hw), v3(0.0f, ph * 0.48f, 0.0f));
        Vec3 L2 = v3_add(v3_scale(ax, -hw), v3(0.0f, ph, 0.0f));
        Vec3 R2 = v3_add(v3_scale(ax,  hw), v3(0.0f, ph, 0.0f));

        Vec3 nL0 = v3_norm(v3(-ax.x * 0.35f + bx * 0.25f, 0.65f, -ax.z * 0.35f + bz * 0.25f));
        Vec3 nR0 = v3_norm(v3( ax.x * 0.35f + bx * 0.25f, 0.65f,  ax.z * 0.35f + bz * 0.25f));
        Vec3 nL1 = v3_norm(v3(-ax.x * 0.45f + bx * 0.30f, 0.78f, -ax.z * 0.45f + bz * 0.30f));
        Vec3 nR1 = v3_norm(v3( ax.x * 0.45f + bx * 0.30f, 0.78f,  ax.z * 0.45f + bz * 0.30f));
        Vec3 nL2 = v3_norm(v3(-ax.x * 0.25f + bx * 0.20f, 0.94f, -ax.z * 0.25f + bz * 0.20f));
        Vec3 nR2 = v3_norm(v3( ax.x * 0.25f + bx * 0.20f, 0.94f,  ax.z * 0.25f + bz * 0.20f));

        Vec2 u00 = {0.01f, 0.995f}, u10 = {0.99f, 0.995f};
        Vec2 u01 = {0.01f, 0.520f}, u11 = {0.99f, 0.520f};
        Vec2 u02 = {0.01f, 0.015f}, u12 = {0.99f, 0.015f};

        mesh_add_tri_uv(m, &cap, L0, R0, R1, nL0, nR0, nR1, u00, u10, u11);
        mesh_add_tri_uv(m, &cap, L0, R1, L1, nL0, nR1, nL1, u00, u11, u01);
        mesh_add_tri_uv(m, &cap, L1, R1, R2, nL1, nR1, nR2, u01, u11, u12);
        mesh_add_tri_uv(m, &cap, L1, R2, L2, nL1, nR2, nL2, u01, u12, u02);
    }
    m->alpha_cutout = true;
    m->tex_id = tex_load_foliage_from_memory(g_builtin_tree_png, sizeof(g_builtin_tree_png));
}

void meshes_init(void) {
    memset(g_meshes, 0, sizeof(g_meshes));
    for (int i = 0; i < SHAPE_COUNT; i++) g_meshes[i].norm_scale = 1.0f;
    build_cube(&g_meshes[SHAPE_CUBE]);
    build_sphere(&g_meshes[SHAPE_SPHERE]);
    build_cylinder(&g_meshes[SHAPE_CYLINDER]);
    build_cone(&g_meshes[SHAPE_CONE]);
    build_plane(&g_meshes[SHAPE_PLANE]);
    build_pyramid(&g_meshes[SHAPE_PYRAMID]);
    build_torus(&g_meshes[SHAPE_TORUS]);
    build_fighter_rigged(&g_meshes[SHAPE_FIGHTER]);
    build_grass_patch(&g_meshes[SHAPE_GRASS]);
    build_tree_3d(&g_meshes[SHAPE_TREE]);

    for (int i = 0; i < SHAPE_COUNT; i++) {
        mesh_compute_bounds(&g_meshes[i]);
        mesh_upload_gpu(&g_meshes[i]);
    }
}

void meshes_free(void) {
    for (int i = 0; i < SHAPE_COUNT; i++) {
        mesh_free_one(&g_meshes[i]);
    }
    for (int i = 0; i < g_custom_count; i++) {
        mesh_free_one(&g_custom_meshes[i]);
        g_custom_names[i][0] = '\0';
        g_custom_paths[i][0] = '\0';
        g_custom_tex_paths[i][0] = '\0';
    }
    g_custom_count = 0;
    tex_loader_shutdown();
}

const Mesh *mesh_get(ShapeType type) {
    if (type < 0 || type >= SHAPE_COUNT) return &g_meshes[SHAPE_EMPTY];
    return &g_meshes[type];
}

const Mesh *mesh_get_custom(int custom_id) {
    if (custom_id < 0 || custom_id >= g_custom_count) return &g_meshes[SHAPE_EMPTY];
    return &g_custom_meshes[custom_id];
}

const Mesh *mesh_resolve(ShapeType type, int custom_id) {
    if (type == SHAPE_CUSTOM && custom_id >= 0) {
        return mesh_get_custom(custom_id);
    }
    return mesh_get(type);
}

Mesh *mesh_resolve_mut(ShapeType type, int custom_id) {
    if (type == SHAPE_CUSTOM && custom_id >= 0 && custom_id < g_custom_count) {
        return &g_custom_meshes[custom_id];
    }
    if (type >= 0 && type < SHAPE_COUNT) return &g_meshes[type];
    return NULL;
}

int mesh_add_anim_file(ShapeType type, int custom_id, const char *filepath) {
    Mesh *m = mesh_resolve_mut(type, custom_id);
    if (!m || !m->skel || !filepath || !filepath[0]) return -1;
    char full[MAX_PATH];
    DWORD n = GetFullPathNameA(filepath, MAX_PATH, full, NULL);
    const char *use_path = (n > 0 && n < MAX_PATH) ? full : filepath;
    int prev = m->anims.count;
    if (!anim_load_file(use_path, &m->anims)) return -1;
    return prev;
}

const char *mesh_custom_name(int custom_id) {
    if (custom_id < 0 || custom_id >= g_custom_count) return "None";
    return g_custom_names[custom_id];
}

int mesh_custom_count(void) {
    return g_custom_count;
}

const char *mesh_custom_path(int custom_id) {
    if (custom_id < 0 || custom_id >= g_custom_count) return "";
    return g_custom_paths[custom_id];
}

const char *mesh_custom_tex_path(int custom_id) {
    if (custom_id < 0 || custom_id >= g_custom_count) return "";
    return g_custom_tex_paths[custom_id];
}

int mesh_find_custom_by_path(const char *filepath) {
    if (!filepath || !filepath[0]) return -1;
    char full[MAX_PATH];
    DWORD n = GetFullPathNameA(filepath, MAX_PATH, full, NULL);
    const char *cmp = (n > 0 && n < MAX_PATH) ? full : filepath;
    for (int i = 0; i < g_custom_count; i++) {
        if (g_custom_paths[i][0] && _stricmp(g_custom_paths[i], cmp) == 0) {
            return i;
        }
    }
    return -1;
}

const char *shape_type_name(ShapeType type) {
    switch (type) {
        case SHAPE_EMPTY:    return "Empty";
        case SHAPE_CUBE:     return "Cube";
        case SHAPE_SPHERE:   return "Sphere";
        case SHAPE_CYLINDER: return "Cylinder";
        case SHAPE_CONE:     return "Cone";
        case SHAPE_PLANE:    return "Plane";
        case SHAPE_PYRAMID:  return "Pyramid";
        case SHAPE_TORUS:    return "Torus";
        case SHAPE_FIGHTER:  return "Fighter";
        case SHAPE_GRASS:    return "Grass";
        case SHAPE_TREE:     return "Tree";
        case SHAPE_CUSTOM:   return "Imported";
        default:             return "Unknown";
    }
}

static bool has_ext_ci(const char *path, const char *ext) {
    size_t plen = strlen(path), elen = strlen(ext);
    if (plen < elen) return false;
    const char *p = path + (plen - elen);
    for (size_t i = 0; i < elen; i++) {
        if (tolower((unsigned char)p[i]) != tolower((unsigned char)ext[i])) return false;
    }
    return true;
}

static void extract_stem_name(const char *path, char *out, int cap) {
    const char *slash1 = strrchr(path, '\\');
    const char *slash2 = strrchr(path, '/');
    const char *base = path;
    if (slash1 && slash1 + 1 > base) base = slash1 + 1;
    if (slash2 && slash2 + 1 > base) base = slash2 + 1;
    snprintf(out, (size_t)cap, "%s", base);
    char *dot = strrchr(out, '.');
    if (dot) *dot = '\0';
    if (!out[0]) snprintf(out, (size_t)cap, "Model");
}

static void compute_skel_bind_world(const Skeleton *sk, Mat4 bw[MAX_BONES]) {
    bool done[MAX_BONES] = {false};
    for (int i = 0; i < sk->count; i++) bw[i] = m4_identity();
    for (int pass = 0; pass < sk->count; pass++) {
        bool progress = false;
        for (int i = 0; i < sk->count; i++) {
            if (done[i]) continue;
            int p = sk->bones[i].parent;
            if (p >= 0 && p < sk->count && !done[p]) continue;
            Mat4 loc = m4_mul(m4_translate(sk->bones[i].rest_pos),
                              m4_mul(q_to_mat4(sk->bones[i].rest_rot),
                                     m4_scale(sk->bones[i].rest_scale)));
            bw[i] = (p >= 0 && p < sk->count) ? m4_mul(bw[p], loc) : loc;
            done[i] = true;
            progress = true;
        }
        if (!progress) break;
    }
}

static void bake_bind_pose_to_mesh(Mesh *m) {
    if (!m || !m->skel || m->skel->count <= 0 || !m->skin_verts || m->tri_count <= 0) return;
    Skeleton *sk = m->skel;

    Mat4 bw[MAX_BONES];
    compute_skel_bind_world(sk, bw);

    Mat4 skin_bind[MAX_BONES];
    Mat4 norm_bind[MAX_BONES];
    bool needs_bake = false;
    Mat4 ident = m4_identity();

    for (int i = 0; i < sk->count; i++) {
        skin_bind[i] = m4_mul(bw[i], sk->bones[i].inv_bind);
        for (int k = 0; k < 16; k++) {
            if (fabsf(skin_bind[i].m[k] - ident.m[k]) > 1e-4f) {
                needs_bake = true;
                break;
            }
        }
        Mat4 inv_sb;
        if (m4_inverse(skin_bind[i], &inv_sb)) {
            norm_bind[i] = m4_identity();
            for (int r = 0; r < 3; r++) {
                for (int c = 0; c < 3; c++) {
                    norm_bind[i].m[c * 4 + r] = inv_sb.m[r * 4 + c];
                }
            }
        } else {
            norm_bind[i] = skin_bind[i];
        }
    }

    if (!needs_bake) return;

    for (int t = 0; t < m->tri_count; t++) {
        for (int k = 0; k < 3; k++) {
            const SkinVert *sv = &m->skin_verts[t * 3 + k];
            Vec3 p_in = m->tris[t].v[k];
            Vec3 n_in = m->tris[t].n[k];
            Vec3 p_out = v3(0, 0, 0);
            Vec3 n_out = v3(0, 0, 0);
            float wsum = 0.0f;
            for (int q = 0; q < 4; q++) {
                float w = sv->w[q];
                int ji = (int)sv->j[q];
                if (w <= 1e-5f || ji < 0 || ji >= sk->count) continue;
                p_out = v3_add(p_out, v3_scale(m4_mul_point(skin_bind[ji], p_in), w));
                n_out = v3_add(n_out, v3_scale(m4_mul_dir(norm_bind[ji], n_in), w));
                wsum += w;
            }
            if (wsum > 1e-4f) {
                m->tris[t].v[k] = v3_scale(p_out, 1.0f / wsum);
                if (v3_len(n_out) > 1e-5f) m->tris[t].n[k] = v3_norm(n_out);
            }
        }
    }
}

static void normalize_imported_mesh(Mesh *m) {
    bake_bind_pose_to_mesh(m);
    mesh_compute_bounds(m);
    if (m->tri_count == 0) return;

    Vec3 center = v3_scale(v3_add(m->bounds_min, m->bounds_max), 0.5f);
    Vec3 size = v3_sub(m->bounds_max, m->bounds_min);
    float max_dim = size.x;
    if (size.y > max_dim) max_dim = size.y;
    if (size.z > max_dim) max_dim = size.z;

    float scale = 1.0f;
    if (max_dim > 1e-5f && (max_dim > 5.0f || max_dim < 0.25f)) {
        scale = 2.0f / max_dim;
    }
    m->norm_scale = scale;

    for (int i = 0; i < m->tri_count; i++) {
        for (int k = 0; k < 3; k++) {
            m->tris[i].v[k] = v3_scale(v3_sub(m->tris[i].v[k], center), scale);
        }
    }

    if (m->skel && m->skel->count > 0) {
        Skeleton *sk = m->skel;
        for (int i = 0; i < sk->count; i++) {
            if (sk->bones[i].parent < 0) {
                sk->bones[i].rest_pos = v3_scale(v3_sub(sk->bones[i].rest_pos, center), scale);
            } else {
                sk->bones[i].rest_pos = v3_scale(sk->bones[i].rest_pos, scale);
            }
        }
        /* Recompute normalized inverse bind matrices from rest hierarchy */
        Mat4 bw[MAX_BONES];
        compute_skel_bind_world(sk, bw);
        for (int i = 0; i < sk->count; i++) {
            m4_inverse(bw[i], &sk->bones[i].inv_bind);
        }
    }
    mesh_compute_bounds(m);
}

static const char *skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    return p;
}

static bool parse_obj_face_vert_fast(const char **cursor, int v_cnt, int vt_cnt, int vn_cnt,
                                     int *out_vi, int *out_ti, int *out_ni) {
    const char *p = skip_ws(*cursor);
    if (*p == '\0' || *p == '\r' || *p == '\n') {
        *cursor = p;
        return false;
    }

    char *end = NULL;
    long vi = strtol(p, &end, 10);
    if (end == p) {
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
        *cursor = p;
        return false;
    }
    p = end;

    long ti = 0, ni = 0;
    if (*p == '/') {
        p++;
        if (*p != '/') {
            ti = strtol(p, &end, 10);
            p = end;
        }
        if (*p == '/') {
            p++;
            ni = strtol(p, &end, 10);
            p = end;
        }
    }
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
    *cursor = p;

    if (vi > 0) vi -= 1;
    else if (vi < 0) vi = v_cnt + vi;
    else return false;
    if (vi < 0 || vi >= v_cnt) return false;
    *out_vi = (int)vi;

    if (ti > 0) ti -= 1;
    else if (ti < 0) ti = vt_cnt + ti;
    else ti = -1;
    *out_ti = (ti >= 0 && ti < vt_cnt) ? (int)ti : -1;

    if (ni > 0) ni -= 1;
    else if (ni < 0) ni = vn_cnt + ni;
    else ni = -1;
    *out_ni = (ni >= 0 && ni < vn_cnt) ? (int)ni : -1;
    return true;
}

static bool parse_2_floats(const char *p, float *x, float *y) {
    char *e1, *e2;
    *x = strtof(p, &e1); if (e1 == p) return false;
    *y = strtof(e1, &e2); if (e2 == e1) return false;
    return true;
}

static bool parse_3_floats(const char *p, float *x, float *y, float *z) {
    char *e1, *e2, *e3;
    *x = strtof(p, &e1); if (e1 == p) return false;
    *y = strtof(e1, &e2); if (e2 == e1) return false;
    *z = strtof(e2, &e3); if (e3 == e2) return false;
    return true;
}

typedef struct {
    char name[64];
    float kd[3];
    bool has_kd;
    unsigned int tex_id;
} ObjMtlEntry;

static void trim_quoted_token(const char *src, char *out, int cap) {
    const char *p = skip_ws(src);
    if (*p == '"') {
        p++;
        int i = 0;
        while (*p && *p != '"' && i < cap - 1) out[i++] = *p++;
        out[i] = '\0';
        return;
    }
    int i = 0;
    while (*p && *p != '\r' && *p != '\n' && i < cap - 1) out[i++] = *p++;
    while (i > 0 && (out[i - 1] == ' ' || out[i - 1] == '\t')) i--;
    out[i] = '\0';
}

static void extract_mtl_map_path(const char *src, char *out, int cap) {
    /* Handle options like: map_Kd -s 1 1 1 -bm 1.0 my_tex.png or quoted path */
    const char *p = skip_ws(src);
    if (*p == '"') {
        trim_quoted_token(p, out, cap);
        return;
    }
    /* Find last whitespace-separated token if -options are present */
    if (*p == '-') {
        const char *last = p;
        const char *cur = p;
        while (*cur && *cur != '\r' && *cur != '\n') {
            cur = skip_ws(cur);
            if (*cur == '\0' || *cur == '\r' || *cur == '\n') break;
            last = cur;
            while (*cur && *cur != ' ' && *cur != '\t' && *cur != '\r' && *cur != '\n') cur++;
        }
        p = last;
    }
    trim_quoted_token(p, out, cap);
}

static int load_mtl_file(const char *obj_path, const char *mtl_ref,
                         ObjMtlEntry *mtls, int max_mtls) {
    char mtl_path[MAX_PATH * 2];
    char dir[MAX_PATH];
    snprintf(dir, sizeof(dir), "%s", obj_path);
    char *s1 = strrchr(dir, '\\');
    char *s2 = strrchr(dir, '/');
    char *sep = (s1 > s2) ? s1 : s2;
    if (sep) *(sep + 1) = '\0';
    else dir[0] = '\0';

    snprintf(mtl_path, sizeof(mtl_path), "%s%s", dir, mtl_ref);
    FILE *fp = fopen(mtl_path, "rb");
    if (!fp) fp = fopen(mtl_ref, "rb");
    if (!fp) return 0;

    int count = 0;
    int cur = -1;
    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        const char *p = skip_ws(line);
        if (strncmp(p, "newmtl", 6) == 0 && (p[6] == ' ' || p[6] == '\t')) {
            if (count < max_mtls) {
                cur = count++;
                memset(&mtls[cur], 0, sizeof(ObjMtlEntry));
                mtls[cur].kd[0] = mtls[cur].kd[1] = mtls[cur].kd[2] = 1.0f;
                trim_quoted_token(p + 6, mtls[cur].name, sizeof(mtls[cur].name));
            } else {
                cur = -1;
            }
        } else if (cur >= 0 && strncmp(p, "Kd", 2) == 0 && (p[2] == ' ' || p[2] == '\t')) {
            float r, g, b;
            if (parse_3_floats(p + 2, &r, &g, &b)) {
                mtls[cur].kd[0] = r; mtls[cur].kd[1] = g; mtls[cur].kd[2] = b;
                mtls[cur].has_kd = true;
            }
        } else if (cur >= 0 &&
                   ((strncmp(p, "map_Kd", 6) == 0 && (p[6] == ' ' || p[6] == '\t')) ||
                    (mtls[cur].tex_id == 0 && strncmp(p, "map_Ka", 6) == 0 && (p[6] == ' ' || p[6] == '\t')))) {
            char tex_ref[MAX_PATH];
            extract_mtl_map_path(p + 6, tex_ref, sizeof(tex_ref));
            unsigned int tid = tex_load_relative(obj_path, tex_ref);
            if (tid) mtls[cur].tex_id = tid;
        }
    }
    fclose(fp);
    return count;
}

typedef struct {
    int tri_start;
    int tri_count;
    char mtl_name[64];
} ObjBatch;

static bool load_obj_mesh(const char *filepath, Mesh *m) {
    FILE *fp = fopen(filepath, "rb");
    if (!fp) return false;

    Vec3 *verts = NULL; int v_cnt = 0, v_cap = 0;
    Vec2 *uvs   = NULL; int vt_cnt = 0, vt_cap = 0;
    Vec3 *norms = NULL; int vn_cnt = 0, vn_cap = 0;
    int tri_cap = 0;
    char mtllib[MAX_PATH] = {0};

    ObjBatch batches[128];
    int batch_cnt = 1;
    memset(batches, 0, sizeof(batches));

    char line[4096];
    while (fgets(line, sizeof(line), fp)) {
        const char *p = skip_ws(line);
        if (*p == '#' || *p == '\0' || *p == '\r' || *p == '\n') continue;

        if (p[0] == 'v' && (p[1] == ' ' || p[1] == '\t')) {
            float x, y, z;
            if (parse_3_floats(p + 1, &x, &y, &z)) {
                if (v_cnt >= v_cap) {
                    v_cap = (v_cap == 0) ? 1024 : v_cap * 2;
                    verts = (Vec3 *)realloc(verts, (size_t)v_cap * sizeof(Vec3));
                }
                verts[v_cnt++] = v3(x, y, z);
            }
        } else if (p[0] == 'v' && p[1] == 't' && (p[2] == ' ' || p[2] == '\t')) {
            float u, v;
            if (parse_2_floats(p + 2, &u, &v)) {
                if (vt_cnt >= vt_cap) {
                    vt_cap = (vt_cap == 0) ? 1024 : vt_cap * 2;
                    uvs = (Vec2 *)realloc(uvs, (size_t)vt_cap * sizeof(Vec2));
                }
                Vec2 uv = {u, 1.0f - v}; /* flip V for top-down image loader */
                uvs[vt_cnt++] = uv;
            }
        } else if (p[0] == 'v' && p[1] == 'n' && (p[2] == ' ' || p[2] == '\t')) {
            float x, y, z;
            if (parse_3_floats(p + 2, &x, &y, &z)) {
                if (vn_cnt >= vn_cap) {
                    vn_cap = (vn_cap == 0) ? 1024 : vn_cap * 2;
                    norms = (Vec3 *)realloc(norms, (size_t)vn_cap * sizeof(Vec3));
                }
                norms[vn_cnt++] = v3_norm(v3(x, y, z));
            }
        } else if (p[0] == 'f' && (p[1] == ' ' || p[1] == '\t')) {
            int f_vi[64], f_ti[64], f_ni[64], f_cnt = 0;
            const char *cur = p + 1;
            while (f_cnt < 64) {
                int vi, ti, ni;
                const char *before = cur;
                if (!parse_obj_face_vert_fast(&cur, v_cnt, vt_cnt, vn_cnt, &vi, &ti, &ni)) {
                    if (cur == before) break;
                    continue;
                }
                f_vi[f_cnt] = vi;
                f_ti[f_cnt] = ti;
                f_ni[f_cnt] = ni;
                f_cnt++;
            }
            Vec2 z = {0.0f, 0.0f};
            for (int k = 1; k + 1 < f_cnt; k++) {
                Vec3 a = verts[f_vi[0]];
                Vec3 b = verts[f_vi[k]];
                Vec3 c = verts[f_vi[k + 1]];
                Vec3 fn = v3_norm(v3_cross(v3_sub(b, a), v3_sub(c, a)));
                Vec3 na = (f_ni[0] >= 0) ? norms[f_ni[0]] : fn;
                Vec3 nb = (f_ni[k] >= 0) ? norms[f_ni[k]] : fn;
                Vec3 nc = (f_ni[k + 1] >= 0) ? norms[f_ni[k + 1]] : fn;
                Vec2 ua = (f_ti[0] >= 0) ? uvs[f_ti[0]] : z;
                Vec2 ub = (f_ti[k] >= 0) ? uvs[f_ti[k]] : z;
                Vec2 uc = (f_ti[k + 1] >= 0) ? uvs[f_ti[k + 1]] : z;
                mesh_add_tri_uv(m, &tri_cap, a, b, c, na, nb, nc, ua, ub, uc);
                batches[batch_cnt - 1].tri_count++;
            }
        } else if (!mtllib[0] && strncmp(p, "mtllib", 6) == 0 && (p[6] == ' ' || p[6] == '\t')) {
            trim_quoted_token(p + 6, mtllib, sizeof(mtllib));
        } else if (strncmp(p, "usemtl", 6) == 0 && (p[6] == ' ' || p[6] == '\t')) {
            if (batches[batch_cnt - 1].tri_count == 0) {
                trim_quoted_token(p + 6, batches[batch_cnt - 1].mtl_name, 64);
            } else if (batch_cnt < 128) {
                batches[batch_cnt].tri_start = m->tri_count;
                batches[batch_cnt].tri_count = 0;
                trim_quoted_token(p + 6, batches[batch_cnt].mtl_name, 64);
                batch_cnt++;
            }
        }
    }

    free(verts);
    free(uvs);
    free(norms);
    fclose(fp);

    if (m->tri_count > 0 && mtllib[0]) {
        ObjMtlEntry mtls[64];
        int mtl_cnt = load_mtl_file(filepath, mtllib, mtls, 64);
        if (mtl_cnt > 0) {
            for (int b = 0; b < batch_cnt; b++) {
                if (batches[b].tri_count <= 0) continue;
                int found = -1;
                for (int j = 0; j < mtl_cnt; j++) {
                    if (strcmp(batches[b].mtl_name, mtls[j].name) == 0) {
                        found = j;
                        break;
                    }
                }
                if (found < 0 && batch_cnt == 1) found = 0;
                if (found >= 0) {
                    mesh_add_submesh(m, batches[b].tri_start, batches[b].tri_count,
                                     mtls[found].tex_id,
                                     mtls[found].has_kd ? mtls[found].kd : NULL);
                } else {
                    mesh_add_submesh(m, batches[b].tri_start, batches[b].tri_count, 0, NULL);
                }
            }
        }
    }
    return m->tri_count > 0;
}

static bool load_stl_mesh(const char *filepath, Mesh *m) {
    FILE *fp = fopen(filepath, "rb");
    if (!fp) return false;

    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (fsize < 84) {
        fclose(fp);
        return false;
    }

    uint8_t header[80];
    uint32_t bin_tris = 0;
    if (fread(header, 1, 80, fp) != 80 || fread(&bin_tris, 4, 1, fp) != 1) {
        fclose(fp);
        return false;
    }

    long expected_bin_size = 84L + (long)bin_tris * 50L;
    int tri_cap = 0;

    if (bin_tris > 0 && expected_bin_size == fsize) {
        /* Binary STL (note: STL often uses Z-up, keep coords or convert? Keep Y-up friendly or preserve) */
        for (uint32_t i = 0; i < bin_tris; i++) {
            float data[12];
            uint16_t attr = 0;
            if (fread(data, sizeof(float), 12, fp) != 12) break;
            if (fread(&attr, sizeof(uint16_t), 1, fp) != 1) break;

            Vec3 a = v3(data[3], data[4], data[5]);
            Vec3 b = v3(data[6], data[7], data[8]);
            Vec3 c = v3(data[9], data[10], data[11]);
            Vec3 n = v3(data[0], data[1], data[2]);
            if (v3_len(n) < 1e-4f) {
                n = v3_norm(v3_cross(v3_sub(b, a), v3_sub(c, a)));
            } else {
                n = v3_norm(n);
            }
            mesh_add_tri(m, &tri_cap, a, b, c, n, n, n);
        }
    } else {
        /* ASCII STL */
        fseek(fp, 0, SEEK_SET);
        char line[1024];
        Vec3 fv[3];
        int v_idx = 0;
        while (fgets(line, sizeof(line), fp)) {
            char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (strncmp(p, "vertex", 6) == 0) {
                float x, y, z;
                if (sscanf(p + 6, "%f %f %f", &x, &y, &z) == 3 && v_idx < 3) {
                    fv[v_idx++] = v3(x, y, z);
                    if (v_idx == 3) {
                        mesh_add_flat_tri(m, &tri_cap, fv[0], fv[1], fv[2]);
                        v_idx = 0;
                    }
                }
            } else if (strncmp(p, "endfacet", 8) == 0) {
                v_idx = 0;
            }
        }
    }

    fclose(fp);
    return m->tri_count > 0;
}

int mesh_import_file(const char *filepath, char *out_name, int out_name_cap) {
    if (!filepath || !filepath[0] || g_custom_count >= MAX_CUSTOM_MESHES) return -1;

    Mesh loaded;
    memset(&loaded, 0, sizeof(loaded));

    bool ok = false;
    if (has_ext_ci(filepath, ".obj")) {
        ok = load_obj_mesh(filepath, &loaded);
    } else if (has_ext_ci(filepath, ".stl")) {
        ok = load_stl_mesh(filepath, &loaded);
    } else if (has_ext_ci(filepath, ".glb")) {
        ok = model_load_glb(filepath, &loaded);
    } else if (has_ext_ci(filepath, ".fbx")) {
        ok = model_load_fbx(filepath, &loaded);
    } else {
        ok = model_load_glb(filepath, &loaded);
        if (!ok) { free(loaded.tris); memset(&loaded, 0, sizeof(loaded)); ok = model_load_fbx(filepath, &loaded); }
        if (!ok) { free(loaded.tris); memset(&loaded, 0, sizeof(loaded)); ok = load_obj_mesh(filepath, &loaded); }
        if (!ok) { free(loaded.tris); memset(&loaded, 0, sizeof(loaded)); ok = load_stl_mesh(filepath, &loaded); }
    }

    if (!ok || loaded.tri_count == 0) {
        mesh_free_one(&loaded);
        return -1;
    }

    normalize_imported_mesh(&loaded);
    mesh_build_bvh(&loaded);
    mesh_upload_gpu(&loaded);

    int id = g_custom_count++;
    g_custom_meshes[id] = loaded;
    extract_stem_name(filepath, g_custom_names[id], sizeof(g_custom_names[id]));
    {
        DWORD n = GetFullPathNameA(filepath, MAX_PATH, g_custom_paths[id], NULL);
        if (n == 0 || n >= MAX_PATH) {
            snprintf(g_custom_paths[id], MAX_PATH, "%s", filepath);
        }
        g_custom_tex_paths[id][0] = '\0';
    }
    if (out_name && out_name_cap > 0) {
        snprintf(out_name, (size_t)out_name_cap, "%s", g_custom_names[id]);
    }
    return id;
}

void mesh_draw_tinted(const Mesh *m, bool wireframe, const float tint[3]) {
    if (!m || m->tri_count == 0) return;
    if (wireframe) {
        glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    }
    GLboolean was_cull = glIsEnabled(GL_CULL_FACE);
    if (m->alpha_cutout) {
        glDisable(GL_CULL_FACE);
    }

    float base_t[3] = {
        tint ? tint[0] : 1.0f,
        tint ? tint[1] : 1.0f,
        tint ? tint[2] : 1.0f
    };

    bool use_vbo = (m->vbo_id != 0 && g_vbo_supported);
    if (!use_vbo && !m->packed_verts) {
        if (wireframe) glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        return;
    }

    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    if (!wireframe) glEnableClientState(GL_TEXTURE_COORD_ARRAY);

    if (use_vbo) {
        p_glBindBuffer(GL_ARRAY_BUFFER, m->vbo_id);
        glVertexPointer(3, GL_FLOAT, 32, (const void *)0);
        glNormalPointer(GL_FLOAT, 32, (const void *)12);
        if (!wireframe) glTexCoordPointer(2, GL_FLOAT, 32, (const void *)24);
    } else {
        glVertexPointer(3, GL_FLOAT, 32, m->packed_verts);
        glNormalPointer(GL_FLOAT, 32, m->packed_verts + 3);
        if (!wireframe) glTexCoordPointer(2, GL_FLOAT, 32, m->packed_verts + 6);
    }

    if (!wireframe && m->submesh_count > 0) {
        for (int i = 0; i < m->submesh_count; i++) {
            const MeshSubmesh *sm = &m->submeshes[i];
            if (sm->tex_id != 0) {
                glEnable(GL_TEXTURE_2D);
                glBindTexture(GL_TEXTURE_2D, sm->tex_id);
            } else {
                glDisable(GL_TEXTURE_2D);
            }
            if (sm->has_color) {
                glColor3f(base_t[0] * sm->color[0], base_t[1] * sm->color[1], base_t[2] * sm->color[2]);
            } else {
                glColor3f(base_t[0], base_t[1], base_t[2]);
            }
            glDrawArrays(GL_TRIANGLES, sm->tri_start * 3, sm->tri_count * 3);
        }
        glDisable(GL_TEXTURE_2D);
    } else {
        bool use_tex = (m->tex_id != 0 && !wireframe);
        if (use_tex) {
            glEnable(GL_TEXTURE_2D);
            glBindTexture(GL_TEXTURE_2D, m->tex_id);
            if (m->alpha_cutout) {
                glEnable(GL_ALPHA_TEST);
                glAlphaFunc(GL_GREATER, 0.34f);
            }
        }
        glDrawArrays(GL_TRIANGLES, 0, m->tri_count * 3);
        if (use_tex) {
            if (m->alpha_cutout) glDisable(GL_ALPHA_TEST);
            glDisable(GL_TEXTURE_2D);
        }
    }

    if (use_vbo) p_glBindBuffer(GL_ARRAY_BUFFER, 0);
    if (!wireframe) glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisableClientState(GL_NORMAL_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);

    if (m->alpha_cutout && was_cull) {
        glEnable(GL_CULL_FACE);
    }
    if (wireframe) {
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    }
}

void mesh_draw(const Mesh *m, bool wireframe) {
    mesh_draw_tinted(m, wireframe, NULL);
}

static bool ray_aabb_t(Ray r, Vec3 bmin, Vec3 bmax, float max_t, float *out_tmin) {
    float tmin = 0.0f, tmax = max_t;
    float orig[3] = {r.origin.x, r.origin.y, r.origin.z};
    float dir[3]  = {r.dir.x, r.dir.y, r.dir.z};
    float mn[3]   = {bmin.x, bmin.y, bmin.z};
    float mx[3]   = {bmax.x, bmax.y, bmax.z};

    for (int i = 0; i < 3; i++) {
        if (fabsf(dir[i]) < 1e-7f) {
            if (orig[i] < mn[i] || orig[i] > mx[i]) return false;
        } else {
            float inv_d = 1.0f / dir[i];
            float t1 = (mn[i] - orig[i]) * inv_d;
            float t2 = (mx[i] - orig[i]) * inv_d;
            if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; }
            if (t1 > tmin) tmin = t1;
            if (t2 < tmax) tmax = t2;
            if (tmin > tmax) return false;
        }
    }
    if (out_tmin) *out_tmin = tmin;
    return true;
}

bool mesh_raycast(const Mesh *m, Mat4 model_mat, Ray world_ray, float *out_dist) {
    if (!m || m->tri_count == 0) return false;
    Mat4 inv;
    if (!m4_inverse(model_mat, &inv)) return false;

    Ray local_ray;
    local_ray.origin = m4_mul_point(inv, world_ray.origin);
    local_ray.dir = m4_mul_dir(inv, world_ray.dir);
    float dir_len = v3_len(local_ray.dir);
    if (dir_len < 1e-6f) return false;
    local_ray.dir = v3_scale(local_ray.dir, 1.0f / dir_len);

    float root_t;
    if (!ray_aabb_t(local_ray, m->bounds_min, m->bounds_max, 1e30f, &root_t)) return false;

    bool hit = false;
    float best_t = 1e30f;

    if (m->bvh_nodes && m->bvh_node_count > 0) {
        int stack[64];
        int sp = 0;
        stack[sp++] = 0;
        while (sp > 0) {
            const BVHNode *node = &m->bvh_nodes[stack[--sp]];
            if (node->tri_count > 0) {
                for (int i = 0; i < node->tri_count; i++) {
                    int ti = m->bvh_indices[node->left_first + i];
                    float t;
                    if (ray_triangle(local_ray, m->tris[ti].v[0], m->tris[ti].v[1], m->tris[ti].v[2], &t)) {
                        if (t < best_t) {
                            best_t = t;
                            hit = true;
                        }
                    }
                }
            } else {
                int l = node->left_first;
                int r = l + 1;
                float tl = 0.0f, tr = 0.0f;
                bool hl = ray_aabb_t(local_ray, m->bvh_nodes[l].bmin, m->bvh_nodes[l].bmax, best_t, &tl);
                bool hr = ray_aabb_t(local_ray, m->bvh_nodes[r].bmin, m->bvh_nodes[r].bmax, best_t, &tr);
                if (hl && hr) {
                    if (tl < tr) {
                        if (sp < 64) stack[sp++] = r;
                        if (sp < 64) stack[sp++] = l;
                    } else {
                        if (sp < 64) stack[sp++] = l;
                        if (sp < 64) stack[sp++] = r;
                    }
                } else if (hl) {
                    if (sp < 64) stack[sp++] = l;
                } else if (hr) {
                    if (sp < 64) stack[sp++] = r;
                }
            }
        }
    } else {
        for (int i = 0; i < m->tri_count; i++) {
            float t;
            if (ray_triangle(local_ray, m->tris[i].v[0], m->tris[i].v[1], m->tris[i].v[2], &t)) {
                if (t < best_t) {
                    best_t = t;
                    hit = true;
                }
            }
        }
    }

    if (hit && out_dist) {
        Vec3 local_hit = v3_add(local_ray.origin, v3_scale(local_ray.dir, best_t));
        Vec3 world_hit = m4_mul_point(model_mat, local_hit);
        *out_dist = v3_len(v3_sub(world_hit, world_ray.origin));
    }
    return hit;
}
