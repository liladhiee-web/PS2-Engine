#include "control_rig.h"
#include "anim.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static float cr_clamp01(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

static void cr_set_bone_comp_rot(const Skeleton *skel, BonePose *pose, int bi, Quat comp_q) {
    if (!skel || !pose || bi < 0 || bi >= skel->count) return;
    int par = skel->bones[bi].parent;
    Quat par_q = (par >= 0 && par < skel->count) ? q_from_mat4(pose->bone_model[par]) : q_ident();
    Quat loc_q = q_norm(q_mul(q_conj(par_q), q_norm(comp_q)));
    pose->local_rot_delta[bi] = q_norm(q_mul(q_conj(skel->bones[bi].rest_rot), loc_q));
}

ControlRig *control_rig_create(void) {
    ControlRig *cr = (ControlRig *)calloc(1, sizeof(ControlRig));
    if (!cr) return NULL;
    cr->enabled = true;
    cr->eval_order = CRIG_ORDER_AFTER_GROUND_IK;
    for (int i = 0; i < MAX_BONES; i++) {
        cr->bones[i].rot_value = q_ident();
        cr->bones[i].scale_value = v3(1, 1, 1);
        cr->bones[i].weight = 1.0f;
    }
    for (int k = 0; k < MAX_CRIG_IK; k++) {
        cr->ik[k].root_bone = -1;
        cr->ik[k].mid_bone = -1;
        cr->ik[k].eff_bone = -1;
        cr->ik[k].target_rot = q_ident();
        cr->ik[k].soft_limit = 0.996f;
        cr->ik[k].scene_target_obj = -1;
    }
    return cr;
}

ControlRig *control_rig_clone(const ControlRig *src) {
    if (!src) return NULL;
    ControlRig *dst = (ControlRig *)calloc(1, sizeof(ControlRig));
    if (dst) *dst = *src;
    return dst;
}

void control_rig_free(ControlRig *cr) {
    free(cr);
}

void control_rig_reset_bone(ControlRig *cr, int bone_idx) {
    if (!cr || bone_idx < 0 || bone_idx >= MAX_BONES) return;
    memset(&cr->bones[bone_idx], 0, sizeof(CRigBoneControl));
    cr->bones[bone_idx].rot_value = q_ident();
    cr->bones[bone_idx].scale_value = v3(1, 1, 1);
    cr->bones[bone_idx].weight = 1.0f;
}

void control_rig_reset_all(ControlRig *cr) {
    if (!cr) return;
    for (int i = 0; i < MAX_BONES; i++) {
        control_rig_reset_bone(cr, i);
    }
    for (int k = 0; k < MAX_CRIG_IK; k++) {
        memset(&cr->ik[k], 0, sizeof(CRigTwoBoneIK));
        cr->ik[k].root_bone = -1;
        cr->ik[k].mid_bone = -1;
        cr->ik[k].eff_bone = -1;
        cr->ik[k].target_rot = q_ident();
        cr->ik[k].soft_limit = 0.996f;
        cr->ik[k].scene_target_obj = -1;
    }
    cr->ik_count = 0;
}

int control_rig_find_bone(const Skeleton *skel, const char *name) {
    return anim_match_bone(skel, name);
}

bool control_rig_get_bone_transform(const Skeleton *skel, const BonePose *pose,
                                    Mat4 obj_world, int bone_idx, CRigSpace space,
                                    Vec3 *out_pos, Quat *out_rot, Vec3 *out_scale) {
    if (!skel || !pose || bone_idx < 0 || bone_idx >= skel->count) return false;
    const Bone *b = &skel->bones[bone_idx];
    if (space == CRIG_SPACE_LOCAL) {
        if (out_pos) *out_pos = v3_add(b->rest_pos, pose->local_pos_delta[bone_idx]);
        if (out_rot) *out_rot = q_norm(q_mul(b->rest_rot, pose->local_rot_delta[bone_idx]));
        if (out_scale) {
            *out_scale = v3(b->rest_scale.x * pose->local_scale[bone_idx].x,
                            b->rest_scale.y * pose->local_scale[bone_idx].y,
                            b->rest_scale.z * pose->local_scale[bone_idx].z);
        }
        return true;
    }

    Mat4 m = (space == CRIG_SPACE_WORLD)
        ? m4_mul(obj_world, pose->bone_model[bone_idx])
        : pose->bone_model[bone_idx];
    if (out_pos) *out_pos = v3(m.m[12], m.m[13], m.m[14]);
    if (out_rot) *out_rot = q_from_mat4(m);
    if (out_scale) {
        *out_scale = v3(v3_len(v3(m.m[0], m.m[1], m.m[2])),
                        v3_len(v3(m.m[4], m.m[5], m.m[6])),
                        v3_len(v3(m.m[8], m.m[9], m.m[10])));
    }
    return true;
}

void control_rig_set_bone_rotation(ControlRig *cr, const Skeleton *skel, int bone_idx,
                                   CRigSpace space, bool additive, Quat q, float weight) {
    if (!cr || !skel || bone_idx < 0 || bone_idx >= skel->count) return;
    CRigBoneControl *bc = &cr->bones[bone_idx];
    bc->active = true;
    bc->has_rot = true;
    bc->rot_space = space;
    bc->rot_additive = additive;
    bc->rot_value = q_norm(q);
    bc->weight = cr_clamp01(weight);
}

void control_rig_set_bone_position(ControlRig *cr, const Skeleton *skel, int bone_idx,
                                   CRigSpace space, bool additive, Vec3 pos, float weight) {
    if (!cr || !skel || bone_idx < 0 || bone_idx >= skel->count) return;
    CRigBoneControl *bc = &cr->bones[bone_idx];
    bc->active = true;
    bc->has_pos = true;
    bc->pos_space = space;
    bc->pos_additive = additive;
    bc->pos_value = pos;
    bc->weight = cr_clamp01(weight);
}

void control_rig_set_bone_scale(ControlRig *cr, const Skeleton *skel, int bone_idx,
                                Vec3 scale, float weight) {
    if (!cr || !skel || bone_idx < 0 || bone_idx >= skel->count) return;
    CRigBoneControl *bc = &cr->bones[bone_idx];
    bc->active = true;
    bc->has_scale = true;
    bc->scale_value = scale;
    bc->weight = cr_clamp01(weight);
}

void control_rig_set_bone_transform(ControlRig *cr, const Skeleton *skel, int bone_idx,
                                    CRigSpace space, Vec3 pos, Quat rot, Vec3 scale, float weight) {
    control_rig_set_bone_position(cr, skel, bone_idx, space, false, pos, weight);
    control_rig_set_bone_rotation(cr, skel, bone_idx, space, false, rot, weight);
    control_rig_set_bone_scale(cr, skel, bone_idx, scale, weight);
}

int control_rig_add_ik_chain(ControlRig *cr, const Skeleton *skel, const char *name,
                             int root_bone, int mid_bone, int eff_bone) {
    if (!cr || !skel || cr->ik_count >= MAX_CRIG_IK) return -1;
    if (eff_bone < 0 || eff_bone >= skel->count) return -1;
    if (mid_bone < 0 || mid_bone >= skel->count) mid_bone = skel->bones[eff_bone].parent;
    if (mid_bone < 0 || mid_bone >= skel->count) return -1;
    if (root_bone < 0 || root_bone >= skel->count) root_bone = skel->bones[mid_bone].parent;
    if (root_bone < 0 || root_bone >= skel->count) return -1;

    int idx = cr->ik_count++;
    CRigTwoBoneIK *ik = &cr->ik[idx];
    memset(ik, 0, sizeof(*ik));
    snprintf(ik->name, sizeof(ik->name), "%.31s", (name && name[0]) ? name : "TwoBoneIK");
    ik->enabled = true;
    ik->root_bone = root_bone;
    ik->mid_bone = mid_bone;
    ik->eff_bone = eff_bone;
    ik->target_rot = q_ident();
    ik->space = CRIG_SPACE_COMPONENT;
    ik->weight = 1.0f;
    ik->soft_limit = 0.996f;
    ik->scene_target_obj = -1;
    return idx;
}

int control_rig_add_ik(ControlRig *cr, const Skeleton *skel, const char *name,
                       const char *eff_bone_name) {
    int eff = control_rig_find_bone(skel, eff_bone_name);
    if (eff < 0) return -1;
    return control_rig_add_ik_chain(cr, skel, name, -1, -1, eff);
}

bool control_rig_remove_ik(ControlRig *cr, int ik_idx) {
    if (!cr || ik_idx < 0 || ik_idx >= cr->ik_count) return false;
    for (int i = ik_idx; i < cr->ik_count - 1; i++) {
        cr->ik[i] = cr->ik[i + 1];
    }
    cr->ik_count--;
    memset(&cr->ik[cr->ik_count], 0, sizeof(CRigTwoBoneIK));
    cr->ik[cr->ik_count].root_bone = -1;
    cr->ik[cr->ik_count].mid_bone = -1;
    cr->ik[cr->ik_count].eff_bone = -1;
    cr->ik[cr->ik_count].scene_target_obj = -1;
    return true;
}

void control_rig_set_ik_target(ControlRig *cr, int ik_idx, CRigSpace space,
                               Vec3 target_pos, const Quat *opt_target_rot,
                               Vec3 pole_vector, bool has_pole, float weight) {
    if (!cr || ik_idx < 0 || ik_idx >= cr->ik_count) return;
    CRigTwoBoneIK *ik = &cr->ik[ik_idx];
    ik->space = space;
    ik->target_pos = target_pos;
    if (opt_target_rot) {
        ik->use_target_rot = true;
        ik->target_rot = q_norm(*opt_target_rot);
    } else {
        ik->use_target_rot = false;
    }
    ik->pole_vector = pole_vector;
    ik->has_pole = has_pole;
    ik->weight = cr_clamp01(weight);
}

void control_rig_set_ik_enabled(ControlRig *cr, int ik_idx, bool enabled) {
    if (!cr || ik_idx < 0 || ik_idx >= cr->ik_count) return;
    cr->ik[ik_idx].enabled = enabled;
}

void pose_solve_two_bone_ik_ex(const Skeleton *skel, BonePose *pose, Mat4 obj_world,
                               int root_bone, int mid_bone, int eff_bone,
                               CRigSpace space, Vec3 target_pos,
                               const Quat *opt_target_rot,
                               Vec3 pole_vector, bool has_pole,
                               float weight, float soft_limit) {
    if (!skel || !pose) return;
    weight = cr_clamp01(weight);
    if (weight <= 1e-4f) return;
    if (root_bone < 0 || root_bone >= skel->count ||
        mid_bone < 0 || mid_bone >= skel->count ||
        eff_bone < 0 || eff_bone >= skel->count) return;
    if (root_bone == mid_bone || mid_bone == eff_bone || root_bone == eff_bone) return;

    pose_compute_matrices(skel, pose);

    Mat4 inv_w = m4_identity();
    if (space == CRIG_SPACE_WORLD) {
        if (!m4_inverse(obj_world, &inv_w)) return;
    }

    Vec3 tgt_comp = target_pos;
    Vec3 pole_comp = pole_vector;
    if (space == CRIG_SPACE_WORLD) {
        tgt_comp = m4_mul_point(inv_w, target_pos);
        pole_comp = m4_mul_dir(inv_w, pole_vector);
    } else if (space == CRIG_SPACE_LOCAL) {
        int rpar = skel->bones[root_bone].parent;
        if (rpar >= 0 && rpar < skel->count) {
            tgt_comp = m4_mul_point(pose->bone_model[rpar], target_pos);
            pole_comp = m4_mul_dir(pose->bone_model[rpar], pole_vector);
        }
    }

    Quat orig_root_d = pose->local_rot_delta[root_bone];
    Quat orig_mid_d  = pose->local_rot_delta[mid_bone];
    Quat orig_eff_d  = pose->local_rot_delta[eff_bone];

    Vec3 A = v3(pose->bone_model[root_bone].m[12], pose->bone_model[root_bone].m[13], pose->bone_model[root_bone].m[14]);
    Vec3 B = v3(pose->bone_model[mid_bone].m[12],  pose->bone_model[mid_bone].m[13],  pose->bone_model[mid_bone].m[14]);
    Vec3 C = v3(pose->bone_model[eff_bone].m[12],  pose->bone_model[eff_bone].m[13],  pose->bone_model[eff_bone].m[14]);

    Vec3 vAB = v3_sub(B, A);
    Vec3 vBC = v3_sub(C, B);
    float L1 = v3_len(vAB);
    float L2 = v3_len(vBC);
    if (L1 < 1e-4f || L2 < 1e-4f) return;

    Vec3 vAT = v3_sub(tgt_comp, A);
    float dist = v3_len(vAT);
    if (dist < 1e-5f) return;

    float sl = (soft_limit > 0.5f && soft_limit <= 1.0f) ? soft_limit : 0.996f;
    float min_reach = fabsf(L1 - L2) + 0.02f * (L1 + L2);
    float max_reach = (L1 + L2) * sl;
    float d = dist;
    if (d < min_reach) d = min_reach;
    if (d > max_reach) d = max_reach;
    Vec3 uAT = v3_scale(vAT, 1.0f / dist);

    Vec3 pole_raw = v3(0, 0, 1);
    if (has_pole && v3_len(pole_comp) > 1e-4f) {
        pole_raw = pole_comp;
    } else {
        Vec3 vAC = v3_sub(C, A);
        float lenAC = v3_len(vAC);
        if (lenAC > 1e-4f) {
            Vec3 uAC = v3_scale(vAC, 1.0f / lenAC);
            Vec3 perp = v3_sub(vAB, v3_scale(uAC, v3_dot(vAB, uAC)));
            if (v3_len(perp) > 1e-4f) pole_raw = perp;
        }
    }

    Vec3 pole = v3_sub(pole_raw, v3_scale(uAT, v3_dot(pole_raw, uAT)));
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
    Quat q_root_new = q_norm(q_mul(q_from_to(d_old, d_new), q_from_mat4(pose->bone_model[root_bone])));
    cr_set_bone_comp_rot(skel, pose, root_bone, q_root_new);
    pose_compute_matrices(skel, pose);

    Vec3 B_cur = v3(pose->bone_model[mid_bone].m[12], pose->bone_model[mid_bone].m[13], pose->bone_model[mid_bone].m[14]);
    Vec3 C_cur = v3(pose->bone_model[eff_bone].m[12], pose->bone_model[eff_bone].m[13], pose->bone_model[eff_bone].m[14]);
    Vec3 s_old = v3_norm(v3_sub(C_cur, B_cur));
    Vec3 s_new = v3_norm(v3_sub(T_clamped, B_cur));
    Quat q_mid_new = q_norm(q_mul(q_from_to(s_old, s_new), q_from_mat4(pose->bone_model[mid_bone])));
    cr_set_bone_comp_rot(skel, pose, mid_bone, q_mid_new);
    pose_compute_matrices(skel, pose);

    if (opt_target_rot) {
        Quat tgt_q_comp = q_norm(*opt_target_rot);
        if (space == CRIG_SPACE_WORLD) {
            tgt_q_comp = q_norm(q_mul(q_conj(q_from_mat4(obj_world)), tgt_q_comp));
            cr_set_bone_comp_rot(skel, pose, eff_bone, tgt_q_comp);
        } else if (space == CRIG_SPACE_COMPONENT) {
            cr_set_bone_comp_rot(skel, pose, eff_bone, tgt_q_comp);
        } else {
            pose->local_rot_delta[eff_bone] = q_norm(q_mul(q_conj(skel->bones[eff_bone].rest_rot), tgt_q_comp));
        }
    }

    if (weight < 0.9999f) {
        pose->local_rot_delta[root_bone] = anim_q_slerp(orig_root_d, pose->local_rot_delta[root_bone], weight);
        pose->local_rot_delta[mid_bone]  = anim_q_slerp(orig_mid_d,  pose->local_rot_delta[mid_bone],  weight);
        pose->local_rot_delta[eff_bone]  = anim_q_slerp(orig_eff_d,  pose->local_rot_delta[eff_bone],  weight);
    }

    pose->dirty = true;
    pose_compute_matrices(skel, pose);
}

void control_rig_evaluate(const ControlRig *cr, const Skeleton *skel,
                          BonePose *pose, Mat4 obj_world) {
    if (!cr || !cr->enabled || !skel || !pose || skel->count <= 0) return;

    pose_compute_matrices(skel, pose);

    Mat4 inv_w = m4_identity();
    bool have_inv_w = m4_inverse(obj_world, &inv_w);
    Quat obj_q = q_from_mat4(obj_world);

    /* Apply per-bone controls in topological parent-first order */
    bool done[MAX_BONES] = {false};
    int topo[MAX_BONES];
    int topo_cnt = 0;
    for (int pass = 0; pass < skel->count; pass++) {
        bool prog = false;
        for (int i = 0; i < skel->count; i++) {
            if (done[i]) continue;
            int par = skel->bones[i].parent;
            if (par >= 0 && par < skel->count && !done[par]) continue;
            topo[topo_cnt++] = i;
            done[i] = true;
            prog = true;
        }
        if (!prog) break;
    }

    bool modified = false;
    for (int ti = 0; ti < topo_cnt; ti++) {
        int bi = topo[ti];
        const CRigBoneControl *bc = &cr->bones[bi];
        if (!bc->active || bc->weight <= 1e-4f) continue;

        const Bone *b = &skel->bones[bi];
        int par = b->parent;
        float w = cr_clamp01(bc->weight);

        if (bc->has_pos) {
            Vec3 tgt_delta = pose->local_pos_delta[bi];
            if (bc->pos_space == CRIG_SPACE_LOCAL) {
                if (bc->pos_additive) {
                    tgt_delta = v3_add(pose->local_pos_delta[bi], bc->pos_value);
                } else {
                    tgt_delta = v3_sub(bc->pos_value, b->rest_pos);
                }
            } else {
                Vec3 cur_comp = v3(pose->bone_model[bi].m[12], pose->bone_model[bi].m[13], pose->bone_model[bi].m[14]);
                Vec3 tgt_comp = cur_comp;
                if (bc->pos_space == CRIG_SPACE_COMPONENT) {
                    tgt_comp = bc->pos_additive ? v3_add(cur_comp, bc->pos_value) : bc->pos_value;
                } else if (have_inv_w) {
                    if (bc->pos_additive) {
                        tgt_comp = v3_add(cur_comp, m4_mul_dir(inv_w, bc->pos_value));
                    } else {
                        tgt_comp = m4_mul_point(inv_w, bc->pos_value);
                    }
                }
                Vec3 tgt_local = tgt_comp;
                if (par >= 0 && par < skel->count) {
                    Mat4 inv_p;
                    if (m4_inverse(pose->bone_model[par], &inv_p)) {
                        tgt_local = m4_mul_point(inv_p, tgt_comp);
                    }
                }
                tgt_delta = v3_sub(tgt_local, b->rest_pos);
            }
            pose->local_pos_delta[bi] = v3_lerp(pose->local_pos_delta[bi], tgt_delta, w);
        }

        if (bc->has_rot) {
            Quat tgt_delta = pose->local_rot_delta[bi];
            if (bc->rot_space == CRIG_SPACE_LOCAL) {
                if (bc->rot_additive) {
                    tgt_delta = q_norm(q_mul(pose->local_rot_delta[bi], bc->rot_value));
                } else {
                    tgt_delta = q_norm(q_mul(q_conj(b->rest_rot), bc->rot_value));
                }
            } else {
                Quat cur_comp_q = q_from_mat4(pose->bone_model[bi]);
                Quat tgt_comp_q = cur_comp_q;
                if (bc->rot_space == CRIG_SPACE_COMPONENT) {
                    tgt_comp_q = bc->rot_additive
                        ? q_norm(q_mul(bc->rot_value, cur_comp_q))
                        : q_norm(bc->rot_value);
                } else {
                    if (bc->rot_additive) {
                        Quat cur_w = q_norm(q_mul(obj_q, cur_comp_q));
                        Quat tgt_w = q_norm(q_mul(bc->rot_value, cur_w));
                        tgt_comp_q = q_norm(q_mul(q_conj(obj_q), tgt_w));
                    } else {
                        tgt_comp_q = q_norm(q_mul(q_conj(obj_q), bc->rot_value));
                    }
                }
                Quat par_q = (par >= 0 && par < skel->count) ? q_from_mat4(pose->bone_model[par]) : q_ident();
                Quat loc_q = q_norm(q_mul(q_conj(par_q), tgt_comp_q));
                tgt_delta = q_norm(q_mul(q_conj(b->rest_rot), loc_q));
            }
            pose->local_rot_delta[bi] = anim_q_slerp(pose->local_rot_delta[bi], tgt_delta, w);
        }

        if (bc->has_scale) {
            pose->local_scale[bi] = v3_lerp(pose->local_scale[bi], bc->scale_value, w);
        }

        pose_compute_matrices(skel, pose);
        modified = true;
    }

    /* Evaluate Two-Bone IK chains */
    for (int k = 0; k < cr->ik_count && k < MAX_CRIG_IK; k++) {
        const CRigTwoBoneIK *ik = &cr->ik[k];
        if (!ik->enabled || ik->weight <= 1e-4f) continue;
        pose_solve_two_bone_ik_ex(skel, pose, obj_world,
                                  ik->root_bone, ik->mid_bone, ik->eff_bone,
                                  ik->space, ik->target_pos,
                                  ik->use_target_rot ? &ik->target_rot : NULL,
                                  ik->pole_vector, ik->has_pole,
                                  ik->weight, ik->soft_limit);
        modified = true;
    }

    if (modified) {
        pose->dirty = true;
    }
}
