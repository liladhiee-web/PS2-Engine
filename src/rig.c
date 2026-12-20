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
    memcpy(p->local_scale, src->local_scale, sizeof(p->local_scale));
    memcpy(p->ik_target_obj, src->ik_target_obj, sizeof(p->ik_target_obj));
    memcpy(p->ik_chain_len, src->ik_chain_len, sizeof(p->ik_chain_len));
    memcpy(p->bone_model, src->bone_model, sizeof(p->bone_model));
    memcpy(p->skin_mats, src->skin_mats, sizeof(p->skin_mats));
    p->ik_smooth_pelvis = src->ik_smooth_pelvis;
    p->ik_smooth_foot_y[0] = src->ik_smooth_foot_y[0];
    p->ik_smooth_foot_y[1] = src->ik_smooth_foot_y[1];
    p->ik_lock_pos[0] = src->ik_lock_pos[0];
    p->ik_lock_pos[1] = src->ik_lock_pos[1];
    p->ik_prev_anim_foot[0] = src->ik_prev_anim_foot[0];
    p->ik_prev_anim_foot[1] = src->ik_prev_anim_foot[1];
    p->ik_lock_weight[0] = src->ik_lock_weight[0];
    p->ik_lock_weight[1] = src->ik_lock_weight[1];
    p->ik_state_valid = src->ik_state_valid;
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
        pose->local_scale[i] = v3(1, 1, 1);
        pose->ik_target_obj[i] = -1;
        pose->ik_chain_len[i] = 3;
    }
    pose->ik_smooth_pelvis = 0.0f;
    pose->ik_smooth_foot_y[0] = 0.0f;
    pose->ik_smooth_foot_y[1] = 0.0f;
    pose->ik_lock_pos[0] = v3(0, 0, 0);
    pose->ik_lock_pos[1] = v3(0, 0, 0);
    pose->ik_prev_anim_foot[0] = v3(0, 0, 0);
    pose->ik_prev_anim_foot[1] = v3(0, 0, 0);
    pose->ik_lock_weight[0] = 0.0f;
    pose->ik_lock_weight[1] = 0.0f;
    pose->ik_state_valid = false;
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
            Vec3 scl = v3(b->rest_scale.x * pose->local_scale[i].x,
                          b->rest_scale.y * pose->local_scale[i].y,
                          b->rest_scale.z * pose->local_scale[i].z);
            Mat4 local = m4_mul(m4_translate(pos), m4_mul(q_to_mat4(rot), m4_scale(scl)));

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

/* --------------------------------------------------------------------------
 * AAA Runtime Ground Foot IK
 * -------------------------------------------------------------------------- */

static bool bone_name_eq_norm(const char *a, const char *b) {
    if (!a || !b) return false;
    if (_strnicmp(a, "mixamorig:", 10) == 0) a += 10;
    else if (_strnicmp(a, "mixamorig_", 10) == 0) a += 10;
    if (_strnicmp(b, "mixamorig:", 10) == 0) b += 10;
    else if (_strnicmp(b, "mixamorig_", 10) == 0) b += 10;

    while (*a || *b) {
        while (*a == '_' || *a == ' ' || *a == '-') a++;
        while (*b == '_' || *b == ' ' || *b == '-') b++;
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca += 'a' - 'A';
        if (cb >= 'A' && cb <= 'Z') cb += 'a' - 'A';
        if (ca != cb) return false;
        if (ca) { a++; b++; }
    }
    return true;
}

static int find_bone_aliases(const Skeleton *skel, const char *const *names, int count) {
    if (!skel || !names) return -1;
    for (int n = 0; n < count; n++) {
        for (int i = 0; i < skel->count; i++) {
            if (bone_name_eq_norm(skel->bones[i].name, names[n])) return i;
        }
    }
    return -1;
}

static void compute_rest_bone_positions(const Skeleton *skel, Vec3 out_pos[MAX_BONES]) {
    Mat4 rest_m[MAX_BONES];
    bool done[MAX_BONES] = {false};
    for (int pass = 0; pass < skel->count; pass++) {
        bool prog = false;
        for (int i = 0; i < skel->count; i++) {
            if (done[i]) continue;
            int par = skel->bones[i].parent;
            if (par >= 0 && par < skel->count && !done[par]) continue;
            const Bone *b = &skel->bones[i];
            Mat4 local = m4_mul(m4_translate(b->rest_pos),
                                m4_mul(q_to_mat4(b->rest_rot), m4_scale(b->rest_scale)));
            rest_m[i] = (par >= 0 && par < skel->count) ? m4_mul(rest_m[par], local) : local;
            out_pos[i] = v3(rest_m[i].m[12], rest_m[i].m[13], rest_m[i].m[14]);
            done[i] = true;
            prog = true;
        }
        if (!prog) break;
    }
}

static void set_bone_obj_rot(const Skeleton *skel, BonePose *pose, int bi, Quat target_obj_q) {
    if (bi < 0 || bi >= skel->count) return;
    int par = skel->bones[bi].parent;
    Quat par_obj_q = (par >= 0 && par < skel->count) ? q_from_mat4(pose->bone_model[par]) : q_ident();
    Quat new_local_q = q_norm(q_mul(q_conj(par_obj_q), q_norm(target_obj_q)));
    pose->local_rot_delta[bi] = q_norm(q_mul(q_conj(skel->bones[bi].rest_rot), new_local_q));
}

static Vec3 bone_pos_m(const BonePose *pose, int bi) {
    return v3(pose->bone_model[bi].m[12], pose->bone_model[bi].m[13], pose->bone_model[bi].m[14]);
}

static Vec3 clamp_slope_normal(Vec3 n, float max_deg) {
    Vec3 up = v3(0.0f, 1.0f, 0.0f);
    n = v3_norm(n);
    if (v3_len(n) < 0.1f || n.y <= 0.0f) return up;
    float d = v3_dot(up, n);
    if (d > 1.0f) d = 1.0f;
    if (d < -1.0f) d = -1.0f;
    float ang = acosf(d);
    float max_rad = DEG2RAD(max_deg);
    if (ang <= max_rad || ang < 1e-4f) return n;
    Vec3 side = v3_sub(n, v3_scale(up, d));
    float sl = v3_len(side);
    if (sl < 1e-5f) return up;
    side = v3_scale(side, 1.0f / sl);
    return v3_norm(v3_add(v3_scale(up, cosf(max_rad)), v3_scale(side, sinf(max_rad))));
}

static void solve_two_bone_leg_ik(const Skeleton *skel, BonePose *pose,
                                  int thigh_bi, int knee_bi, int foot_bi,
                                  Vec3 target_obj, Vec3 fallback_fwd) {
    pose_compute_matrices(skel, pose);
    Vec3 A = bone_pos_m(pose, thigh_bi);
    Vec3 B = bone_pos_m(pose, knee_bi);
    Vec3 C = bone_pos_m(pose, foot_bi);

    Vec3 vAB = v3_sub(B, A);
    Vec3 vBC = v3_sub(C, B);
    float L1 = v3_len(vAB);
    float L2 = v3_len(vBC);
    if (L1 < 1e-4f || L2 < 1e-4f) return;

    Vec3 vAT = v3_sub(target_obj, A);
    float dist = v3_len(vAT);
    if (dist < 1e-5f) return;

    /* Soft-IK extension clamp avoids straight-knee hyper-extension pop */
    float min_reach = fabsf(L1 - L2) + 0.02f * (L1 + L2);
    float max_reach = (L1 + L2) * 0.996f;
    float d = dist;
    if (d < min_reach) d = min_reach;
    if (d > max_reach) d = max_reach;
    Vec3 uAT = v3_scale(vAT, 1.0f / dist);

    /* Preserve the animation's knee sagittal bend plane when significantly bent */
    Vec3 vAC = v3_sub(C, A);
    float lenAC = v3_len(vAC);
    Vec3 perp_anim = v3(0, 0, 0);
    if (lenAC > 1e-4f) {
        Vec3 uAC = v3_scale(vAC, 1.0f / lenAC);
        perp_anim = v3_sub(vAB, v3_scale(uAC, v3_dot(vAB, uAC)));
    }
    Vec3 pole_raw = (v3_len(perp_anim) > 0.015f * L1) ? perp_anim : fallback_fwd;
    Vec3 pole = v3_sub(pole_raw, v3_scale(uAT, v3_dot(pole_raw, uAT)));
    if (v3_len(pole) < 1e-4f) {
        pole = v3_sub(fallback_fwd, v3_scale(uAT, v3_dot(fallback_fwd, uAT)));
    }
    if (v3_len(pole) < 1e-4f) {
        Vec3 ortho = (fabsf(uAT.z) < 0.9f) ? v3(0, 0, 1) : v3(1, 0, 0);
        pole = v3_cross(uAT, ortho);
    }
    pole = v3_norm(pole);

    float cos_a = (L1 * L1 + d * d - L2 * L2) / (2.0f * L1 * d);
    if (cos_a > 1.0f) cos_a = 1.0f;
    if (cos_a < -1.0f) cos_a = -1.0f;
    float sin_a = sqrtf(fmaxf(0.0f, 1.0f - cos_a * cos_a));

    Vec3 B_new = v3_add(A, v3_add(v3_scale(uAT, L1 * cos_a), v3_scale(pole, L1 * sin_a)));
    Vec3 T_clamped = v3_add(A, v3_scale(uAT, d));

    Vec3 d_old = v3_norm(v3_sub(B, A));
    Vec3 d_new = v3_norm(v3_sub(B_new, A));
    Quat q_thigh_delta = q_from_to(d_old, d_new);
    Quat new_thigh_q = q_norm(q_mul(q_thigh_delta, q_from_mat4(pose->bone_model[thigh_bi])));
    set_bone_obj_rot(skel, pose, thigh_bi, new_thigh_q);
    pose_compute_matrices(skel, pose);

    Vec3 B_cur = bone_pos_m(pose, knee_bi);
    Vec3 C_cur = bone_pos_m(pose, foot_bi);
    Vec3 s_old = v3_norm(v3_sub(C_cur, B_cur));
    Vec3 s_new = v3_norm(v3_sub(T_clamped, B_cur));
    Quat q_knee_delta = q_from_to(s_old, s_new);
    Quat new_knee_q = q_norm(q_mul(q_knee_delta, q_from_mat4(pose->bone_model[knee_bi])));
    set_bone_obj_rot(skel, pose, knee_bi, new_knee_q);
    pose_compute_matrices(skel, pose);
}

void pose_solve_aaa_ground_ik(const Skeleton *skel, BonePose *pose, Mat4 obj_world,
                              float mesh_floor_y, float dt,
                              RigGroundSampleFn sample_fn, const void *ground_ctx) {
    if (!skel || !pose || !sample_fn) return;
    Mat4 inv_w;
    if (!m4_inverse(obj_world, &inv_w)) return;

    static const char *const HIPS_NAMES[]    = {"Hips", "Pelvis", "Hip", "Root"};
    static const char *const L_THIGH_NAMES[] = {"LeftUpLeg", "L_Thigh", "LeftThigh", "L_UpLeg", "thigh_l"};
    static const char *const L_KNEE_NAMES[]  = {"LeftLeg", "L_Shin", "LeftShin", "L_Knee", "calf_l"};
    static const char *const L_FOOT_NAMES[]  = {"LeftFoot", "L_Foot", "LeftAnkle", "foot_l"};
    static const char *const L_TOE_NAMES[]   = {"LeftToeBase", "LeftToe_End", "L_Toe", "ball_l"};
    static const char *const R_THIGH_NAMES[] = {"RightUpLeg", "R_Thigh", "RightThigh", "R_UpLeg", "thigh_r"};
    static const char *const R_KNEE_NAMES[]  = {"RightLeg", "R_Shin", "RightShin", "R_Knee", "calf_r"};
    static const char *const R_FOOT_NAMES[]  = {"RightFoot", "R_Foot", "RightAnkle", "foot_r"};
    static const char *const R_TOE_NAMES[]   = {"RightToeBase", "RightToe_End", "R_Toe", "ball_r"};

    int hips_bi = find_bone_aliases(skel, HIPS_NAMES, 4);
    typedef struct { int thigh, knee, foot, toe; } LegIdx;
    LegIdx legs[2] = {
        { find_bone_aliases(skel, L_THIGH_NAMES, 5), find_bone_aliases(skel, L_KNEE_NAMES, 5),
          find_bone_aliases(skel, L_FOOT_NAMES, 4),  find_bone_aliases(skel, L_TOE_NAMES, 4) },
        { find_bone_aliases(skel, R_THIGH_NAMES, 5), find_bone_aliases(skel, R_KNEE_NAMES, 5),
          find_bone_aliases(skel, R_FOOT_NAMES, 4),  find_bone_aliases(skel, R_TOE_NAMES, 4) }
    };
    if (legs[0].thigh < 0 || legs[0].knee < 0 || legs[0].foot < 0 ||
        legs[1].thigh < 0 || legs[1].knee < 0 || legs[1].foot < 0) {
        return;
    }

    pose_compute_matrices(skel, pose);
    Vec3 rest_pos[MAX_BONES];
    compute_rest_bone_positions(skel, rest_pos);

    float scale_y = v3_len(v3(obj_world.m[4], obj_world.m[5], obj_world.m[6]));
    if (scale_y < 1e-4f) scale_y = 1.0f;
    Quat obj_rot_q = q_from_mat4(obj_world);
    Quat inv_obj_rot_q = q_conj(obj_rot_q);

    float leg_len_obj = v3_len(v3_sub(rest_pos[legs[0].knee], rest_pos[legs[0].thigh])) +
                        v3_len(v3_sub(rest_pos[legs[0].foot], rest_pos[legs[0].knee]));
    if (leg_len_obj < 0.05f) leg_len_obj = 0.85f;
    float leg_len_w = leg_len_obj * scale_y;

    bool leg_active[2];
    Vec3 anim_foot_obj[2], anim_foot_w[2];
    Quat orig_foot_obj_q[2];
    Vec3 desired_foot_w[2];
    float contact_w[2];
    float needed_dy[2];
    Vec3 slope_n[2];
    bool any_active = false;

    bool temporal_ok = pose->ik_state_valid && dt > 1e-5f && dt <= 0.25f;

    for (int s = 0; s < 2; s++) {
        leg_active[s] = (pose->ik_target_obj[legs[s].thigh] < 0 &&
                         pose->ik_target_obj[legs[s].knee] < 0 &&
                         pose->ik_target_obj[legs[s].foot] < 0 &&
                         (legs[s].toe < 0 || pose->ik_target_obj[legs[s].toe] < 0));
        if (!leg_active[s]) {
            contact_w[s] = 0.0f;
            needed_dy[s] = 0.0f;
            slope_n[s] = v3(0, 1, 0);
            continue;
        }
        any_active = true;

        anim_foot_obj[s] = bone_pos_m(pose, legs[s].foot);
        orig_foot_obj_q[s] = q_from_mat4(pose->bone_model[legs[s].foot]);
        anim_foot_w[s] = m4_mul_point(obj_world, anim_foot_obj[s]);

        float rest_sole_obj = rest_pos[legs[s].foot].y - mesh_floor_y;
        if (rest_sole_obj < 0.02f) rest_sole_obj = 0.05f;
        float world_sole_h = rest_sole_obj * scale_y;

        float anim_clear_w = (anim_foot_obj[s].y - mesh_floor_y - rest_sole_obj) * scale_y;
        float pos_clear_w = fmaxf(0.0f, anim_clear_w);

        /* Sample terrain under ankle and blend toe normal for smooth slope transitions */
        RigGroundSample gs = sample_fn(ground_ctx, anim_foot_w[s].x, anim_foot_w[s].z);
        Vec3 n_w = clamp_slope_normal(gs.normal, 38.0f);
        float ground_y = gs.y;
        if (legs[s].toe >= 0) {
            Vec3 toe_w = m4_mul_point(obj_world, bone_pos_m(pose, legs[s].toe));
            RigGroundSample gs_t = sample_fn(ground_ctx, toe_w.x, toe_w.z);
            Vec3 n_t = clamp_slope_normal(gs_t.normal, 38.0f);
            n_w = v3_norm(v3_add(v3_scale(n_w, 0.65f), v3_scale(n_t, 0.35f)));
            /* Prevent toe tip from clipping into uphill bumps */
            float toe_clear = world_sole_h * 0.35f;
            float toe_min_ankle_y = gs_t.y - toe_clear + world_sole_h;
            if (gs_t.y > gs.y && toe_min_ankle_y > ground_y + world_sole_h) {
                ground_y = 0.5f * (ground_y + gs_t.y);
            }
        }
        slope_n[s] = n_w;

        /* Contact weight: 1.0 when planted on ground, fading smoothly by 0.18m lift */
        float cw = 1.0f - (pos_clear_w - 0.02f) / fmaxf(0.14f, 0.18f * leg_len_w);
        if (cw > 1.0f) cw = 1.0f;
        if (cw < 0.0f) cw = 0.0f;
        contact_w[s] = cw;

        /* Foot-plant XZ locking eliminates mocap foot-sliding on stance frames */
        Vec3 target_xz = anim_foot_w[s];
        if (temporal_ok) {
            float dx = anim_foot_w[s].x - pose->ik_prev_anim_foot[s].x;
            float dz = anim_foot_w[s].z - pose->ik_prev_anim_foot[s].z;
            float vel_xz = sqrtf(dx * dx + dz * dz) / dt;
            float old_lw = pose->ik_lock_weight[s];
            if (cw > 0.50f && vel_xz < 0.38f * scale_y) {
                if (old_lw < 0.25f) {
                    pose->ik_lock_pos[s] = anim_foot_w[s];
                }
                float a_lock = 1.0f - expf(-dt * 18.0f);
                pose->ik_lock_weight[s] = old_lw + (cw - old_lw) * a_lock;
            } else {
                pose->ik_lock_weight[s] = old_lw * expf(-dt * 16.0f);
                pose->ik_lock_pos[s] = v3_lerp(pose->ik_lock_pos[s], anim_foot_w[s], 0.35f);
            }
            /* Release leash smoothly if root locomotion walks past threshold */
            float ldx = anim_foot_w[s].x - pose->ik_lock_pos[s].x;
            float ldz = anim_foot_w[s].z - pose->ik_lock_pos[s].z;
            if (sqrtf(ldx * ldx + ldz * ldz) > 0.20f * leg_len_w) {
                pose->ik_lock_pos[s] = anim_foot_w[s];
                pose->ik_lock_weight[s] *= 0.25f;
            }
            float lw = pose->ik_lock_weight[s] * 0.85f;
            target_xz.x = anim_foot_w[s].x + (pose->ik_lock_pos[s].x - anim_foot_w[s].x) * lw;
            target_xz.z = anim_foot_w[s].z + (pose->ik_lock_pos[s].z - anim_foot_w[s].z) * lw;
        } else {
            pose->ik_lock_pos[s] = anim_foot_w[s];
            pose->ik_lock_weight[s] = cw;
        }
        pose->ik_prev_anim_foot[s] = anim_foot_w[s];

        /* Re-sample ground directly at locked XZ with normal sole offset */
        RigGroundSample gs_locked = sample_fn(ground_ctx, target_xz.x, target_xz.z);
        float slope_y = (fabsf(gs_locked.y - gs.y) < 0.25f * leg_len_w) ? gs_locked.y : ground_y;
        float raw_y = slope_y + n_w.y * world_sole_h + pos_clear_w;
        float min_floor_y = slope_y + n_w.y * world_sole_h;
        if (raw_y < min_floor_y) raw_y = min_floor_y;

        if (temporal_ok) {
            float af = 1.0f - expf(-dt * 24.0f);
            pose->ik_smooth_foot_y[s] += (raw_y - pose->ik_smooth_foot_y[s]) * af;
        } else {
            pose->ik_smooth_foot_y[s] = raw_y;
        }
        if (pose->ik_smooth_foot_y[s] < min_floor_y) {
            pose->ik_smooth_foot_y[s] = min_floor_y;
        }

        desired_foot_w[s] = v3(target_xz.x + n_w.x * (world_sole_h * cw),
                               pose->ik_smooth_foot_y[s],
                               target_xz.z + n_w.z * (world_sole_h * cw));
        needed_dy[s] = desired_foot_w[s].y - anim_foot_w[s].y;
    }

    if (!any_active) return;

    /* Pelvis height compensation so lower-terrain leg reaches without stretching */
    float target_pelvis_dy = 0.0f;
    bool have_p = false;
    for (int s = 0; s < 2; s++) {
        if (!leg_active[s] || contact_w[s] <= 0.05f) continue;
        if (!have_p || needed_dy[s] < target_pelvis_dy) {
            target_pelvis_dy = needed_dy[s];
            have_p = true;
        }
    }
    if (!have_p) {
        for (int s = 0; s < 2; s++) {
            if (!leg_active[s]) continue;
            if (!have_p || needed_dy[s] < target_pelvis_dy) {
                target_pelvis_dy = needed_dy[s];
                have_p = true;
            }
        }
    }
    float max_p = 0.65f * leg_len_w;
    if (target_pelvis_dy < -max_p) target_pelvis_dy = -max_p;
    if (target_pelvis_dy >  max_p) target_pelvis_dy =  max_p;

    if (temporal_ok) {
        float ap = 1.0f - expf(-dt * 14.0f);
        pose->ik_smooth_pelvis += (target_pelvis_dy - pose->ik_smooth_pelvis) * ap;
    } else {
        pose->ik_smooth_pelvis = target_pelvis_dy;
    }
    pose->ik_state_valid = true;

    if (hips_bi >= 0 && pose->ik_target_obj[hips_bi] < 0 && fabsf(pose->ik_smooth_pelvis) > 1e-5f) {
        Vec3 h_w = m4_mul_point(obj_world, bone_pos_m(pose, hips_bi));
        h_w.y += pose->ik_smooth_pelvis;
        Vec3 h_obj_tgt = m4_mul_point(inv_w, h_w);
        Vec3 h_obj_cur = bone_pos_m(pose, hips_bi);
        Vec3 delta_obj = v3_sub(h_obj_tgt, h_obj_cur);

        int hp = skel->bones[hips_bi].parent;
        if (hp >= 0 && hp < skel->count) {
            Mat4 inv_hp;
            if (m4_inverse(pose->bone_model[hp], &inv_hp)) {
                delta_obj = m4_mul_dir(inv_hp, delta_obj);
            }
        }
        pose->local_pos_delta[hips_bi] = v3_add(pose->local_pos_delta[hips_bi], delta_obj);
        pose_compute_matrices(skel, pose);
    }

    /* Pelvis forward axis in object space for straight-leg pole fallback */
    Vec3 l_hip_p = bone_pos_m(pose, legs[0].thigh);
    Vec3 r_hip_p = bone_pos_m(pose, legs[1].thigh);
    Vec3 fwd_hips = v3_cross(v3_sub(l_hip_p, r_hip_p), v3(0.0f, 1.0f, 0.0f));
    if (v3_len(fwd_hips) < 1e-4f) fwd_hips = v3(0.0f, 0.0f, 1.0f);
    fwd_hips = v3_norm(fwd_hips);

    for (int s = 0; s < 2; s++) {
        if (!leg_active[s]) continue;

        Vec3 target_obj = m4_mul_point(inv_w, desired_foot_w[s]);
        Vec3 knee_fwd = fwd_hips;
        if (legs[s].toe >= 0) {
            Vec3 tf = v3_sub(bone_pos_m(pose, legs[s].toe), bone_pos_m(pose, legs[s].foot));
            tf.y = 0.0f;
            if (v3_len(tf) > 0.02f) knee_fwd = v3_norm(tf);
        }

        solve_two_bone_leg_ik(skel, pose, legs[s].thigh, legs[s].knee, legs[s].foot,
                              target_obj, knee_fwd);

        /* Align ankle pitch/roll to terrain normal weighted by ground contact */
        Vec3 target_n_w = v3_norm(v3_lerp(v3(0.0f, 1.0f, 0.0f), slope_n[s], contact_w[s]));
        Quat q_tilt_w = q_from_to(v3(0.0f, 1.0f, 0.0f), target_n_w);
        Quat q_tilt_obj = q_norm(q_mul(inv_obj_rot_q, q_mul(q_tilt_w, obj_rot_q)));
        Quat target_foot_obj_q = q_norm(q_mul(q_tilt_obj, orig_foot_obj_q[s]));
        set_bone_obj_rot(skel, pose, legs[s].foot, target_foot_obj_q);
        pose_compute_matrices(skel, pose);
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

void rig_draw_bones_masked(const Skeleton *skel, const BonePose *pose, Mat4 obj_world,
                           int selected_bone, int hover_bone, int ik_chain_len,
                           const float *opt_mask_weights) {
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
            else if (opt_mask_weights) {
                float mw = opt_mask_weights[i];
                if (mw > 0.01f) draw_octa_bone(wpos[par], wpos[i], 0.050f, 0.22f, 0.96f, 0.55f);
                else            draw_octa_bone(wpos[par], wpos[i], 0.038f, 0.22f, 0.32f, 0.42f);
            } else {
                draw_octa_bone(wpos[par], wpos[i], 0.045f, 0.25f, 0.85f, 0.98f);
            }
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
        } else if (opt_mask_weights && opt_mask_weights[i] > 0.01f) {
            draw_joint_diamond(wpos[i], 0.042f, 0.22f, 0.98f, 0.58f);
        } else {
            draw_joint_diamond(wpos[i], 0.036f, 0.35f, 0.92f, 1.0f);
        }
    }

    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void rig_draw_bones(const Skeleton *skel, const BonePose *pose, Mat4 obj_world,
                    int selected_bone, int hover_bone, int ik_chain_len) {
    rig_draw_bones_masked(skel, pose, obj_world, selected_bone, hover_bone, ik_chain_len, NULL);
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
