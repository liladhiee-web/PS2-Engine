#include "rig.h"
#include "mesh.h"
#include <windows.h>
#include <GL/gl.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER 0x8892
#endif
#ifndef GL_DYNAMIC_DRAW
#define GL_DYNAMIC_DRAW 0x88E8
#endif

typedef void (APIENTRY *PFN_R_GLGENBUFFERS)(GLsizei n, GLuint *buffers);
typedef void (APIENTRY *PFN_R_GLDELETEBUFFERS)(GLsizei n, const GLuint *buffers);
typedef void (APIENTRY *PFN_R_GLBINDBUFFER)(GLenum target, GLuint buffer);
typedef void (APIENTRY *PFN_R_GLBUFFERDATA)(GLenum target, ptrdiff_t size, const void *data, GLenum usage);
typedef void (APIENTRY *PFN_R_GLBUFFERSUBDATA)(GLenum target, ptrdiff_t offset, ptrdiff_t size, const void *data);

static PFN_R_GLGENBUFFERS r_glGenBuffers = NULL;
static PFN_R_GLDELETEBUFFERS r_glDeleteBuffers = NULL;
static PFN_R_GLBINDBUFFER r_glBindBuffer = NULL;
static PFN_R_GLBUFFERDATA r_glBufferData = NULL;
static PFN_R_GLBUFFERSUBDATA r_glBufferSubData = NULL;
static bool r_vbo_loaded = false;
static bool r_vbo_supported = false;

static void ensure_rig_vbo(void) {
    if (r_vbo_loaded) return;
    r_vbo_loaded = true;
    if (!wglGetCurrentContext()) return;
    r_glGenBuffers = (PFN_R_GLGENBUFFERS)(void *)wglGetProcAddress("glGenBuffers");
    r_glDeleteBuffers = (PFN_R_GLDELETEBUFFERS)(void *)wglGetProcAddress("glDeleteBuffers");
    r_glBindBuffer = (PFN_R_GLBINDBUFFER)(void *)wglGetProcAddress("glBindBuffer");
    r_glBufferData = (PFN_R_GLBUFFERDATA)(void *)wglGetProcAddress("glBufferData");
    r_glBufferSubData = (PFN_R_GLBUFFERSUBDATA)(void *)wglGetProcAddress("glBufferSubData");
    if (!r_glGenBuffers) {
        r_glGenBuffers = (PFN_R_GLGENBUFFERS)(void *)wglGetProcAddress("glGenBuffersARB");
        r_glDeleteBuffers = (PFN_R_GLDELETEBUFFERS)(void *)wglGetProcAddress("glDeleteBuffersARB");
        r_glBindBuffer = (PFN_R_GLBINDBUFFER)(void *)wglGetProcAddress("glBindBufferARB");
        r_glBufferData = (PFN_R_GLBUFFERDATA)(void *)wglGetProcAddress("glBufferDataARB");
        r_glBufferSubData = (PFN_R_GLBUFFERSUBDATA)(void *)wglGetProcAddress("glBufferSubDataARB");
    }
    r_vbo_supported = (r_glGenBuffers && r_glDeleteBuffers && r_glBindBuffer && r_glBufferData && r_glBufferSubData);
}

Quat q_ident(void) {
    Quat q = {0.0f, 0.0f, 0.0f, 1.0f};
    return q;
}

Quat q_norm(Quat q) {
    float l = sqrtf(q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w);
    if (l < 1e-6f) return q_ident();
    float inv = 1.0f / l;
    Quat r = {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
    return r;
}

Quat q_conj(Quat q) {
    Quat r = {-q.x, -q.y, -q.z, q.w};
    return r;
}

Quat q_mul(Quat a, Quat b) {
    Quat r = {
        a.w*b.x + a.x*b.w + a.y*b.z - a.z*b.y,
        a.w*b.y - a.x*b.z + a.y*b.w + a.z*b.x,
        a.w*b.z + a.x*b.y - a.y*b.x + a.z*b.w,
        a.w*b.w - a.x*b.x - a.y*b.y - a.z*b.z
    };
    return r;
}

Vec3 q_rotate_vec(Quat q, Vec3 v) {
    Vec3 qv = v3(q.x, q.y, q.z);
    Vec3 t = v3_scale(v3_cross(qv, v), 2.0f);
    return v3_add(v, v3_add(v3_scale(t, q.w), v3_cross(qv, t)));
}

Mat4 q_to_mat4(Quat q) {
    q = q_norm(q);
    Mat4 m = m4_identity();
    float xx = q.x*q.x, yy = q.y*q.y, zz = q.z*q.z;
    float xy = q.x*q.y, xz = q.x*q.z, yz = q.y*q.z;
    float wx = q.w*q.x, wy = q.w*q.y, wz = q.w*q.z;
    m.m[0] = 1.0f - 2.0f*(yy + zz); m.m[4] = 2.0f*(xy - wz);        m.m[8]  = 2.0f*(xz + wy);
    m.m[1] = 2.0f*(xy + wz);        m.m[5] = 1.0f - 2.0f*(xx + zz); m.m[9]  = 2.0f*(yz - wx);
    m.m[2] = 2.0f*(xz - wy);        m.m[6] = 2.0f*(yz + wx);        m.m[10] = 1.0f - 2.0f*(xx + yy);
    return m;
}

Quat q_from_mat4(Mat4 m) {
    Vec3 c0 = v3_norm(v3(m.m[0], m.m[1], m.m[2]));
    Vec3 c1 = v3_norm(v3(m.m[4], m.m[5], m.m[6]));
    Vec3 c2 = v3_norm(v3(m.m[8], m.m[9], m.m[10]));
    float m00 = c0.x, m01 = c1.x, m02 = c2.x;
    float m10 = c0.y, m11 = c1.y, m12 = c2.y;
    float m20 = c0.z, m21 = c1.z, m22 = c2.z;
    float tr = m00 + m11 + m22;
    Quat q;
    if (tr > 0.0f) {
        float s = sqrtf(tr + 1.0f) * 2.0f;
        q.w = 0.25f * s;
        q.x = (m21 - m12) / s;
        q.y = (m02 - m20) / s;
        q.z = (m10 - m01) / s;
    } else if (m00 > m11 && m00 > m22) {
        float s = sqrtf(1.0f + m00 - m11 - m22) * 2.0f;
        q.w = (m21 - m12) / s;
        q.x = 0.25f * s;
        q.y = (m01 + m10) / s;
        q.z = (m02 + m20) / s;
    } else if (m11 > m22) {
        float s = sqrtf(1.0f + m11 - m00 - m22) * 2.0f;
        q.w = (m02 - m20) / s;
        q.x = (m01 + m10) / s;
        q.y = 0.25f * s;
        q.z = (m12 + m21) / s;
    } else {
        float s = sqrtf(1.0f + m22 - m00 - m11) * 2.0f;
        q.w = (m10 - m01) / s;
        q.x = (m02 + m20) / s;
        q.y = (m12 + m21) / s;
        q.z = 0.25f * s;
    }
    return q_norm(q);
}

Quat q_from_to(Vec3 from, Vec3 to) {
    Vec3 f = v3_norm(from);
    Vec3 t = v3_norm(to);
    float d = v3_dot(f, t);
    if (d > 0.99999f) return q_ident();
    if (d < -0.99999f) {
        Vec3 ax = v3_cross(v3(1, 0, 0), f);
        if (v3_len(ax) < 1e-4f) ax = v3_cross(v3(0, 1, 0), f);
        ax = v3_norm(ax);
        Quat q = {ax.x, ax.y, ax.z, 0.0f};
        return q;
    }
    Vec3 c = v3_cross(f, t);
    Quat q = {c.x, c.y, c.z, 1.0f + d};
    return q_norm(q);
}

Quat q_from_axis_angle(Vec3 axis, float rad) {
    Vec3 a = v3_norm(axis);
    float s = sinf(rad * 0.5f);
    Quat q = {a.x * s, a.y * s, a.z * s, cosf(rad * 0.5f)};
    return q_norm(q);
}

Quat q_from_euler_deg(Vec3 deg) {
    Quat qx = q_from_axis_angle(v3(1, 0, 0), DEG2RAD(deg.x));
    Quat qy = q_from_axis_angle(v3(0, 1, 0), DEG2RAD(deg.y));
    Quat qz = q_from_axis_angle(v3(0, 0, 1), DEG2RAD(deg.z));
    return q_norm(q_mul(qz, q_mul(qy, qx)));
}

BonePose *pose_create(const Skeleton *skel) {
    if (!skel || skel->count <= 0) return NULL;
    BonePose *p = (BonePose *)calloc(1, sizeof(BonePose));
    if (!p) return NULL;
    pose_reset(p);
    pose_compute_matrices(skel, p);
    return p;
}

BonePose *pose_clone(const BonePose *src) {
    if (!src) return NULL;
    BonePose *p = (BonePose *)calloc(1, sizeof(BonePose));
    if (!p) return NULL;
    memcpy(p->local_pos_delta, src->local_pos_delta, sizeof(p->local_pos_delta));
    memcpy(p->local_rot_delta, src->local_rot_delta, sizeof(p->local_rot_delta));
    memcpy(p->ik_target_obj, src->ik_target_obj, sizeof(p->ik_target_obj));
    memcpy(p->ik_chain_len, src->ik_chain_len, sizeof(p->ik_chain_len));
    memcpy(p->bone_model, src->bone_model, sizeof(p->bone_model));
    memcpy(p->skin_mats, src->skin_mats, sizeof(p->skin_mats));
    p->dirty = true;
    p->skin_vbo = 0;
    p->skin_buf = NULL;
    p->skin_vert_count = 0;
    return p;
}

void pose_free(BonePose *pose) {
    if (!pose) return;
    if (pose->skin_vbo && r_vbo_supported && wglGetCurrentContext()) {
        r_glDeleteBuffers(1, &pose->skin_vbo);
    }
    pose->skin_vbo = 0;
    free(pose->skin_buf);
    pose->skin_buf = NULL;
    free(pose);
}

void pose_reset(BonePose *pose) {
    if (!pose) return;
    for (int i = 0; i < MAX_BONES; i++) {
        pose->local_pos_delta[i] = v3(0, 0, 0);
        pose->local_rot_delta[i] = q_ident();
        pose->ik_target_obj[i] = -1;
        pose->ik_chain_len[i] = 3;
    }
    pose->dirty = true;
}

void pose_compute_matrices(const Skeleton *skel, BonePose *pose) {
    if (!skel || !pose) return;
    bool done[MAX_BONES] = {false};
    /* Compute iteratively so parent order doesn't even have to be strictly topological */
    for (int pass = 0; pass < skel->count; pass++) {
        bool progress = false;
        for (int i = 0; i < skel->count; i++) {
            if (done[i]) continue;
            int par = skel->bones[i].parent;
            if (par >= 0 && par < skel->count && !done[par]) continue;

            const Bone *b = &skel->bones[i];
            Vec3 pos = v3_add(b->rest_pos, pose->local_pos_delta[i]);
            Quat rot = q_norm(q_mul(b->rest_rot, pose->local_rot_delta[i]));
            Mat4 local = m4_mul(m4_translate(pos), m4_mul(q_to_mat4(rot), m4_scale(b->rest_scale)));

            if (par >= 0 && par < skel->count) {
                pose->bone_model[i] = m4_mul(pose->bone_model[par], local);
            } else {
                pose->bone_model[i] = local;
            }
            pose->skin_mats[i] = m4_mul(pose->bone_model[i], b->inv_bind);
            done[i] = true;
            progress = true;
        }
        if (!progress) break;
    }
}

void pose_solve_ik(const Skeleton *skel, BonePose *pose, Mat4 obj_world,
                   int eff_bone, Vec3 target_world, int chain_len) {
    if (!skel || !pose || eff_bone < 0 || eff_bone >= skel->count) return;
    Mat4 inv_w;
    if (!m4_inverse(obj_world, &inv_w)) return;
    Vec3 target_local = m4_mul_point(inv_w, target_world);

    pose_compute_matrices(skel, pose);

    /* If effector is root or chain_len == 0, translate the bone directly */
    if (skel->bones[eff_bone].parent < 0 || chain_len <= 0) {
        Vec3 cur_pos = v3(pose->bone_model[eff_bone].m[12],
                          pose->bone_model[eff_bone].m[13],
                          pose->bone_model[eff_bone].m[14]);
        Vec3 delta = v3_sub(target_local, cur_pos);
        pose->local_pos_delta[eff_bone] = v3_add(pose->local_pos_delta[eff_bone], delta);
        pose_compute_matrices(skel, pose);
        pose->dirty = true;
        return;
    }

    int chain[MAX_BONES];
    int c_len = 0;
    int cur = skel->bones[eff_bone].parent;
    while (cur >= 0 && cur < skel->count && c_len < chain_len && c_len < MAX_BONES) {
        chain[c_len++] = cur;
        cur = skel->bones[cur].parent;
    }
    if (c_len == 0) return;

    const int max_iters = 16;
    for (int it = 0; it < max_iters; it++) {
        Vec3 eff_pos = v3(pose->bone_model[eff_bone].m[12],
                          pose->bone_model[eff_bone].m[13],
                          pose->bone_model[eff_bone].m[14]);
        if (v3_len(v3_sub(target_local, eff_pos)) < 0.002f) break;

        for (int s = 0; s < c_len; s++) {
            int bi = chain[s];
            eff_pos = v3(pose->bone_model[eff_bone].m[12],
                         pose->bone_model[eff_bone].m[13],
                         pose->bone_model[eff_bone].m[14]);
            Vec3 b_pos = v3(pose->bone_model[bi].m[12],
                            pose->bone_model[bi].m[13],
                            pose->bone_model[bi].m[14]);

            Vec3 to_eff = v3_sub(eff_pos, b_pos);
            Vec3 to_tgt = v3_sub(target_local, b_pos);
            if (v3_len(to_eff) < 1e-5f || v3_len(to_tgt) < 1e-5f) continue;

            Quat q_delta_obj = q_from_to(to_eff, to_tgt);
            Quat cur_obj_q = q_from_mat4(pose->bone_model[bi]);
            Quat new_obj_q = q_norm(q_mul(q_delta_obj, cur_obj_q));

            int par = skel->bones[bi].parent;
            Quat par_obj_q = (par >= 0 && par < skel->count) ? q_from_mat4(pose->bone_model[par]) : q_ident();
            Quat new_local_q = q_norm(q_mul(q_conj(par_obj_q), new_obj_q));
            pose->local_rot_delta[bi] = q_norm(q_mul(q_conj(skel->bones[bi].rest_rot), new_local_q));

            pose_compute_matrices(skel, pose);
        }
    }
    pose->dirty = true;
}

void rig_deform_mesh(const struct Mesh *m, BonePose *pose) {
    if (!m || !m->skel || !m->skin_verts || !pose || m->tri_count <= 0) return;
    int vcnt = m->tri_count * 3;
    if (pose->skin_vert_count != vcnt || !pose->skin_buf) {
        free(pose->skin_buf);
        pose->skin_buf = (float *)malloc((size_t)vcnt * 8u * sizeof(float));
        pose->skin_vert_count = vcnt;
    }
    if (!pose->skin_buf) return;

    pose_compute_matrices(m->skel, pose);

    float *dst = pose->skin_buf;
    for (int i = 0; i < m->tri_count; i++) {
        const MeshTri *t = &m->tris[i];
        for (int k = 0; k < 3; k++) {
            int vi = i * 3 + k;
            const SkinVert *sv = &m->skin_verts[vi];
            Vec3 vp = t->v[k];
            Vec3 vn = t->n[k];

            Vec3 out_p = v3(0, 0, 0);
            Vec3 out_n = v3(0, 0, 0);
            float wsum = 0.0f;
            for (int b = 0; b < 4; b++) {
                float w = sv->w[b];
                if (w <= 1e-5f) continue;
                int ji = (int)sv->j[b];
                if (ji < 0 || ji >= m->skel->count) continue;
                Mat4 sm = pose->skin_mats[ji];
                out_p = v3_add(out_p, v3_scale(m4_mul_point(sm, vp), w));
                out_n = v3_add(out_n, v3_scale(m4_mul_dir(sm, vn), w));
                wsum += w;
            }
            if (wsum < 1e-4f) {
                out_p = vp;
                out_n = vn;
            } else {
                out_n = v3_norm(out_n);
            }

            *dst++ = out_p.x; *dst++ = out_p.y; *dst++ = out_p.z;
            *dst++ = out_n.x; *dst++ = out_n.y; *dst++ = out_n.z;
            *dst++ = t->uv[k].x; *dst++ = t->uv[k].y;
        }
    }

    ensure_rig_vbo();
    if (r_vbo_supported) {
        size_t bytes = (size_t)vcnt * 8u * sizeof(float);
        if (pose->skin_vbo == 0) {
            r_glGenBuffers(1, &pose->skin_vbo);
            r_glBindBuffer(GL_ARRAY_BUFFER, pose->skin_vbo);
            r_glBufferData(GL_ARRAY_BUFFER, (ptrdiff_t)bytes, pose->skin_buf, GL_DYNAMIC_DRAW);
        } else {
            r_glBindBuffer(GL_ARRAY_BUFFER, pose->skin_vbo);
            r_glBufferSubData(GL_ARRAY_BUFFER, 0, (ptrdiff_t)bytes, pose->skin_buf);
        }
        r_glBindBuffer(GL_ARRAY_BUFFER, 0);
    }
    pose->dirty = false;
}

void rig_draw_skinned_mesh(const struct Mesh *m, BonePose *pose,
                           bool wireframe, const float tint[3]) {
    if (!m || !pose || m->tri_count <= 0) return;
    if (pose->dirty || !pose->skin_buf) {
        rig_deform_mesh(m, pose);
    }

    if (wireframe) {
        glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    }

    float base_t[3] = {
        tint ? tint[0] : 1.0f,
        tint ? tint[1] : 1.0f,
        tint ? tint[2] : 1.0f
    };

    bool use_vbo = (pose->skin_vbo != 0 && r_vbo_supported);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    if (!wireframe) glEnableClientState(GL_TEXTURE_COORD_ARRAY);

    if (use_vbo) {
        r_glBindBuffer(GL_ARRAY_BUFFER, pose->skin_vbo);
        glVertexPointer(3, GL_FLOAT, 32, (const void *)0);
        glNormalPointer(GL_FLOAT, 32, (const void *)12);
        if (!wireframe) glTexCoordPointer(2, GL_FLOAT, 32, (const void *)24);
    } else {
        glVertexPointer(3, GL_FLOAT, 32, pose->skin_buf);
        glNormalPointer(GL_FLOAT, 32, pose->skin_buf + 3);
        if (!wireframe) glTexCoordPointer(2, GL_FLOAT, 32, pose->skin_buf + 6);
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
        }
        glDrawArrays(GL_TRIANGLES, 0, m->tri_count * 3);
        if (use_tex) glDisable(GL_TEXTURE_2D);
    }

    if (use_vbo) r_glBindBuffer(GL_ARRAY_BUFFER, 0);
    if (!wireframe) glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisableClientState(GL_NORMAL_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);

    if (wireframe) {
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    }
}

static void draw_octa_bone(Vec3 a, Vec3 b, float r, float cr, float cg, float cb) {
    Vec3 d = v3_sub(b, a);
    float len = v3_len(d);
    if (len < 1e-4f) return;
    Vec3 dir = v3_scale(d, 1.0f / len);
    Vec3 up = (fabsf(dir.y) < 0.9f) ? v3(0, 1, 0) : v3(1, 0, 0);
    Vec3 u = v3_norm(v3_cross(dir, up));
    Vec3 v = v3_cross(dir, u);
    float rad = len * 0.14f;
    if (rad > r) rad = r;
    if (rad < 0.015f) rad = 0.015f;

    Vec3 mid = v3_add(a, v3_scale(d, 0.22f));
    Vec3 p0 = v3_add(mid, v3_scale(u,  rad));
    Vec3 p1 = v3_add(mid, v3_scale(v,  rad));
    Vec3 p2 = v3_add(mid, v3_scale(u, -rad));
    Vec3 p3 = v3_add(mid, v3_scale(v, -rad));

    glColor4f(cr, cg, cb, 0.45f);
    glBegin(GL_TRIANGLES);
    Vec3 ring[4] = {p0, p1, p2, p3};
    for (int i = 0; i < 4; i++) {
        Vec3 q0 = ring[i], q1 = ring[(i + 1) & 3];
        glVertex3f(a.x, a.y, a.z); glVertex3f(q0.x, q0.y, q0.z); glVertex3f(q1.x, q1.y, q1.z);
        glVertex3f(b.x, b.y, b.z); glVertex3f(q1.x, q1.y, q1.z); glVertex3f(q0.x, q0.y, q0.z);
    }
    glEnd();

    glColor4f(cr, cg, cb, 0.95f);
    glLineWidth(1.6f);
    glBegin(GL_LINES);
    for (int i = 0; i < 4; i++) {
        Vec3 q0 = ring[i], q1 = ring[(i + 1) & 3];
        glVertex3f(a.x, a.y, a.z); glVertex3f(q0.x, q0.y, q0.z);
        glVertex3f(b.x, b.y, b.z); glVertex3f(q0.x, q0.y, q0.z);
        glVertex3f(q0.x, q0.y, q0.z); glVertex3f(q1.x, q1.y, q1.z);
    }
    glEnd();
    glLineWidth(1.0f);
}

static void draw_joint_diamond(Vec3 c, float r, float cr, float cg, float cb) {
    Vec3 xp = v3(c.x+r, c.y, c.z), xm = v3(c.x-r, c.y, c.z);
    Vec3 yp = v3(c.x, c.y+r, c.z), ym = v3(c.x, c.y-r, c.z);
    Vec3 zp = v3(c.x, c.y, c.z+r), zm = v3(c.x, c.y, c.z-r);
    glColor4f(cr, cg, cb, 0.95f);
    glBegin(GL_TRIANGLES);
    glVertex3f(yp.x,yp.y,yp.z); glVertex3f(xp.x,xp.y,xp.z); glVertex3f(zp.x,zp.y,zp.z);
    glVertex3f(yp.x,yp.y,yp.z); glVertex3f(zp.x,zp.y,zp.z); glVertex3f(xm.x,xm.y,xm.z);
    glVertex3f(yp.x,yp.y,yp.z); glVertex3f(xm.x,xm.y,xm.z); glVertex3f(zm.x,zm.y,zm.z);
    glVertex3f(yp.x,yp.y,yp.z); glVertex3f(zm.x,zm.y,zm.z); glVertex3f(xp.x,xp.y,xp.z);
    glVertex3f(ym.x,ym.y,ym.z); glVertex3f(zp.x,zp.y,zp.z); glVertex3f(xp.x,xp.y,xp.z);
    glVertex3f(ym.x,ym.y,ym.z); glVertex3f(xm.x,xm.y,xm.z); glVertex3f(zp.x,zp.y,zp.z);
    glVertex3f(ym.x,ym.y,ym.z); glVertex3f(zm.x,zm.y,zm.z); glVertex3f(xm.x,xm.y,xm.z);
    glVertex3f(ym.x,ym.y,ym.z); glVertex3f(xp.x,xp.y,xp.z); glVertex3f(zm.x,zm.y,zm.z);
    glEnd();
}

void rig_draw_bones(const Skeleton *skel, const BonePose *pose, Mat4 obj_world,
                    int selected_bone, int hover_bone, int ik_chain_len) {
    if (!skel || !pose || skel->count <= 0) return;

    Vec3 wpos[MAX_BONES];
    for (int i = 0; i < skel->count; i++) {
        Mat4 bw = m4_mul(obj_world, pose->bone_model[i]);
        wpos[i] = v3(bw.m[12], bw.m[13], bw.m[14]);
    }

    bool in_ik[MAX_BONES] = {false};
    if (selected_bone >= 0 && selected_bone < skel->count) {
        int cur = skel->bones[selected_bone].parent;
        for (int s = 0; s < ik_chain_len && cur >= 0 && cur < skel->count; s++) {
            in_ik[cur] = true;
            cur = skel->bones[cur].parent;
        }
    }

    glDisable(GL_LIGHTING);
    glDisable(GL_FOG);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    for (int i = 0; i < skel->count; i++) {
        int par = skel->bones[i].parent;
        if (par >= 0 && par < skel->count) {
            bool sel = (i == selected_bone || par == selected_bone);
            bool ikc = in_ik[par] && (in_ik[i] || i == selected_bone);
            if (sel)      draw_octa_bone(wpos[par], wpos[i], 0.055f, 1.0f, 0.58f, 0.15f);
            else if (ikc) draw_octa_bone(wpos[par], wpos[i], 0.05f,  0.85f, 0.38f, 0.98f);
            else          draw_octa_bone(wpos[par], wpos[i], 0.045f, 0.25f, 0.85f, 0.98f);
        }
    }

    for (int i = 0; i < skel->count; i++) {
        if (i == selected_bone) {
            draw_joint_diamond(wpos[i], 0.055f, 1.0f, 0.62f, 0.12f);
        } else if (i == hover_bone) {
            draw_joint_diamond(wpos[i], 0.050f, 1.0f, 0.95f, 0.25f);
        } else if (pose->ik_target_obj[i] >= 0) {
            draw_joint_diamond(wpos[i], 0.048f, 0.20f, 1.0f, 0.55f);
        } else if (in_ik[i]) {
            draw_joint_diamond(wpos[i], 0.042f, 0.90f, 0.42f, 0.98f);
        } else {
            draw_joint_diamond(wpos[i], 0.036f, 0.35f, 0.92f, 1.0f);
        }
    }

    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void rig_draw_ik_tether(Vec3 bone_wpos, Vec3 target_wpos) {
    glDisable(GL_LIGHTING);
    glDisable(GL_FOG);
    glDisable(GL_DEPTH_TEST);
    glColor3f(0.22f, 0.98f, 0.56f);
    glLineWidth(1.6f);
    glBegin(GL_LINES);
    const int segs = 10;
    for (int i = 0; i < segs; i += 2) {
        float t0 = (float)i / (float)segs;
        float t1 = (float)(i + 1) / (float)segs;
        Vec3 a = v3_lerp(bone_wpos, target_wpos, t0);
        Vec3 b = v3_lerp(bone_wpos, target_wpos, t1);
        glVertex3f(a.x, a.y, a.z);
        glVertex3f(b.x, b.y, b.z);
    }
    glEnd();
    draw_joint_diamond(target_wpos, 0.045f, 0.22f, 0.98f, 0.56f);
    glLineWidth(1.0f);
    glEnable(GL_DEPTH_TEST);
}

int rig_pick_bone(const Skeleton *skel, const BonePose *pose, Mat4 obj_world,
                  float mx, float my, float vp_x, float vp_y, float vp_w, float vp_h,
                  Mat4 view, Mat4 proj) {
    if (!skel || !pose || skel->count <= 0) return -1;
    Vec2 mouse = {mx, my};
    int best = -1;
    float best_d = 14.0f;

    Vec2 s_pos[MAX_BONES];
    bool s_ok[MAX_BONES];
    for (int i = 0; i < skel->count; i++) {
        Mat4 bw = m4_mul(obj_world, pose->bone_model[i]);
        Vec3 wp = v3(bw.m[12], bw.m[13], bw.m[14]);
        s_ok[i] = world_to_screen(wp, vp_x, vp_y, vp_w, vp_h, view, proj, &s_pos[i]);
        if (s_ok[i]) {
            float dx = mouse.x - s_pos[i].x, dy = mouse.y - s_pos[i].y;
            float d = sqrtf(dx*dx + dy*dy);
            if (d < best_d) {
                best_d = d;
                best = i;
            }
        }
    }

    if (best < 0) {
        /* Fallback: pick along bone segment */
        best_d = 10.0f;
        for (int i = 0; i < skel->count; i++) {
            int par = skel->bones[i].parent;
            if (par >= 0 && par < skel->count && s_ok[i] && s_ok[par]) {
                float d = dist_point_to_segment_2d(mouse, s_pos[par], s_pos[i]);
                if (d < best_d) {
                    best_d = d;
                    best = i;
                }
            }
        }
    }
    return best;
}
