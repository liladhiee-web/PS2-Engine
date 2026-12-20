#include "anim_layers.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static float clamp01(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

static bool bone_is_descendant_of(const Skeleton *skel, int bone_idx, int ancestor_idx) {
    if (!skel || bone_idx < 0 || ancestor_idx < 0) return false;
    int cur = bone_idx;
    for (int hop = 0; hop < skel->count && cur >= 0 && cur < skel->count; hop++) {
        if (cur == ancestor_idx) return true;
        cur = skel->bones[cur].parent;
    }
    return false;
}

static int find_first_bone(const Skeleton *skel, const char *const *names, int count) {
    for (int i = 0; i < count; i++) {
        int bi = anim_match_bone(skel, names[i]);
        if (bi >= 0) return bi;
    }
    return -1;
}

const char *bone_mask_preset_name(BoneMaskPreset preset) {
    switch (preset) {
        case BONE_MASK_FULL_BODY:  return "Full Body";
        case BONE_MASK_UPPER_BODY: return "Upper Body";
        case BONE_MASK_LOWER_BODY: return "Lower Body";
        case BONE_MASK_LEFT_ARM:   return "Left Arm";
        case BONE_MASK_RIGHT_ARM:  return "Right Arm";
        case BONE_MASK_SPINE:      return "Spine";
        case BONE_MASK_HEAD:       return "Head";
        case BONE_MASK_CUSTOM:     return "Custom";
        default:                   return "Mask";
    }
}

void bone_mask_clear(BoneMask *mask) {
    if (!mask) return;
    mask->preset = BONE_MASK_CUSTOM;
    for (int i = 0; i < MAX_BONES; i++) mask->weights[i] = 0.0f;
}

void bone_mask_fill(BoneMask *mask, const Skeleton *skel, float weight) {
    if (!mask) return;
    float w = clamp01(weight);
    int cnt = (skel && skel->count > 0 && skel->count <= MAX_BONES) ? skel->count : MAX_BONES;
    for (int i = 0; i < MAX_BONES; i++) {
        mask->weights[i] = (i < cnt) ? w : 0.0f;
    }
    mask->preset = (w >= 0.999f) ? BONE_MASK_FULL_BODY : BONE_MASK_CUSTOM;
}

void bone_mask_set_bone(BoneMask *mask, const Skeleton *skel, int bone_idx,
                        float weight, bool include_children) {
    if (!mask || !skel || bone_idx < 0 || bone_idx >= skel->count) return;
    float w = clamp01(weight);
    mask->weights[bone_idx] = w;
    if (include_children) {
        for (int i = 0; i < skel->count && i < MAX_BONES; i++) {
            if (bone_is_descendant_of(skel, i, bone_idx)) {
                mask->weights[i] = w;
            }
        }
    }
    mask->preset = BONE_MASK_CUSTOM;
}

void bone_mask_set_by_name(BoneMask *mask, const Skeleton *skel, const char *bone_name,
                           float weight, bool include_children) {
    if (!mask || !skel || !bone_name) return;
    int bi = anim_match_bone(skel, bone_name);
    if (bi >= 0) {
        bone_mask_set_bone(mask, skel, bi, weight, include_children);
    }
}

void bone_mask_set_preset(BoneMask *mask, const Skeleton *skel, BoneMaskPreset preset) {
    if (!mask) return;
    bone_mask_clear(mask);
    mask->preset = preset;
    if (!skel || skel->count <= 0) return;

    if (preset == BONE_MASK_FULL_BODY) {
        bone_mask_fill(mask, skel, 1.0f);
        mask->preset = BONE_MASK_FULL_BODY;
        return;
    }

    if (preset == BONE_MASK_UPPER_BODY) {
        static const char *const SPINE_ROOTS[] = {
            "Spine", "Spine01", "Spine1", "Chest", "Spine2", "UpperChest"
        };
        int sr = find_first_bone(skel, SPINE_ROOTS, 6);
        if (sr >= 0) {
            bone_mask_set_bone(mask, skel, sr, 1.0f, true);
        }
        /* Ensure shoulders/arms/neck/head included even on non-standard hierarchies */
        bone_mask_set_by_name(mask, skel, "LeftShoulder",  1.0f, true);
        bone_mask_set_by_name(mask, skel, "RightShoulder", 1.0f, true);
        bone_mask_set_by_name(mask, skel, "LeftArm",       1.0f, true);
        bone_mask_set_by_name(mask, skel, "RightArm",      1.0f, true);
        bone_mask_set_by_name(mask, skel, "Neck",          1.0f, true);
        bone_mask_set_by_name(mask, skel, "Head",          1.0f, true);
        mask->preset = BONE_MASK_UPPER_BODY;
        return;
    }

    if (preset == BONE_MASK_LOWER_BODY) {
        bone_mask_set_by_name(mask, skel, "Hips",       1.0f, false);
        bone_mask_set_by_name(mask, skel, "Pelvis",     1.0f, false);
        bone_mask_set_by_name(mask, skel, "LeftUpLeg",  1.0f, true);
        bone_mask_set_by_name(mask, skel, "RightUpLeg", 1.0f, true);
        mask->preset = BONE_MASK_LOWER_BODY;
        return;
    }

    if (preset == BONE_MASK_LEFT_ARM) {
        static const char *const L_ROOTS[] = { "LeftShoulder", "LeftArm", "L_UpperArm" };
        int b = find_first_bone(skel, L_ROOTS, 3);
        if (b >= 0) bone_mask_set_bone(mask, skel, b, 1.0f, true);
        mask->preset = BONE_MASK_LEFT_ARM;
        return;
    }

    if (preset == BONE_MASK_RIGHT_ARM) {
        static const char *const R_ROOTS[] = { "RightShoulder", "RightArm", "R_UpperArm" };
        int b = find_first_bone(skel, R_ROOTS, 3);
        if (b >= 0) bone_mask_set_bone(mask, skel, b, 1.0f, true);
        mask->preset = BONE_MASK_RIGHT_ARM;
        return;
    }

    if (preset == BONE_MASK_SPINE) {
        static const char *const SPINES[] = {
            "Spine", "Spine1", "Spine2", "Spine01", "Spine02", "Chest", "UpperChest"
        };
        for (int i = 0; i < 7; i++) {
            bone_mask_set_by_name(mask, skel, SPINES[i], 1.0f, false);
        }
        mask->preset = BONE_MASK_SPINE;
        return;
    }

    if (preset == BONE_MASK_HEAD) {
        static const char *const H_ROOTS[] = { "Neck", "Head" };
        int nb = find_first_bone(skel, H_ROOTS, 2);
        if (nb >= 0) bone_mask_set_bone(mask, skel, nb, 1.0f, true);
        mask->preset = BONE_MASK_HEAD;
        return;
    }
}

AnimLayerStack *anim_layer_stack_create(void) {
    AnimLayerStack *st = (AnimLayerStack *)calloc(1, sizeof(AnimLayerStack));
    return st;
}

AnimLayerStack *anim_layer_stack_clone(const AnimLayerStack *src) {
    if (!src) return NULL;
    AnimLayerStack *dst = (AnimLayerStack *)calloc(1, sizeof(AnimLayerStack));
    if (dst) *dst = *src;
    return dst;
}

void anim_layer_stack_free(AnimLayerStack *stack) {
    free(stack);
}

void anim_layer_stack_clear(AnimLayerStack *stack) {
    if (!stack) return;
    memset(stack, 0, sizeof(*stack));
}

int anim_layer_add(AnimLayerStack *stack, const Skeleton *skel, const char *name) {
    if (!stack || stack->count >= MAX_ANIM_LAYERS) return -1;
    int idx = stack->count++;
    AnimLayer *l = &stack->layers[idx];
    memset(l, 0, sizeof(*l));
    snprintf(l->name, sizeof(l->name), "%.47s",
             (name && name[0]) ? name : "Layer");
    l->clip_idx = -1;
    l->time = 0.0f;
    l->speed = 1.0f;
    l->playing = true;
    l->loop = true;
    l->enabled = true;
    l->enable_hands = true;
    l->weight = 1.0f;
    bone_mask_set_preset(&l->mask, skel, BONE_MASK_FULL_BODY);
    return idx;
}

bool anim_layer_remove(AnimLayerStack *stack, int layer_idx) {
    if (!stack || layer_idx < 0 || layer_idx >= stack->count) return false;
    for (int i = layer_idx; i < stack->count - 1; i++) {
        stack->layers[i] = stack->layers[i + 1];
    }
    stack->count--;
    memset(&stack->layers[stack->count], 0, sizeof(AnimLayer));
    return true;
}

void anim_layer_set_clip(AnimLayerStack *stack, int layer_idx, int clip_idx) {
    if (!stack || layer_idx < 0 || layer_idx >= stack->count) return;
    stack->layers[layer_idx].clip_idx = clip_idx;
    stack->layers[layer_idx].time = 0.0f;
}

void anim_layer_set_mask(AnimLayerStack *stack, int layer_idx, const BoneMask *mask) {
    if (!stack || !mask || layer_idx < 0 || layer_idx >= stack->count) return;
    stack->layers[layer_idx].mask = *mask;
}

void anim_layer_set_mask_preset(AnimLayerStack *stack, int layer_idx,
                                const Skeleton *skel, BoneMaskPreset preset) {
    if (!stack || layer_idx < 0 || layer_idx >= stack->count) return;
    bone_mask_set_preset(&stack->layers[layer_idx].mask, skel, preset);
}

void anim_layer_set_bone_weight(AnimLayerStack *stack, int layer_idx,
                                const Skeleton *skel, int bone_idx,
                                float weight, bool include_children) {
    if (!stack || layer_idx < 0 || layer_idx >= stack->count) return;
    bone_mask_set_bone(&stack->layers[layer_idx].mask, skel, bone_idx, weight, include_children);
}

void anim_layer_set_weight(AnimLayerStack *stack, int layer_idx, float weight) {
    if (!stack || layer_idx < 0 || layer_idx >= stack->count) return;
    stack->layers[layer_idx].weight = clamp01(weight);
}

void anim_layer_set_enabled(AnimLayerStack *stack, int layer_idx, bool enabled) {
    if (!stack || layer_idx < 0 || layer_idx >= stack->count) return;
    stack->layers[layer_idx].enabled = enabled;
}

void anim_layer_set_playing(AnimLayerStack *stack, int layer_idx, bool playing, bool loop) {
    if (!stack || layer_idx < 0 || layer_idx >= stack->count) return;
    stack->layers[layer_idx].playing = playing;
    stack->layers[layer_idx].loop = loop;
}

void anim_layer_set_time(AnimLayerStack *stack, int layer_idx, float time) {
    if (!stack || layer_idx < 0 || layer_idx >= stack->count) return;
    stack->layers[layer_idx].time = (time >= 0.0f) ? time : 0.0f;
}

void anim_layer_set_speed(AnimLayerStack *stack, int layer_idx, float speed) {
    if (!stack || layer_idx < 0 || layer_idx >= stack->count) return;
    stack->layers[layer_idx].speed = (speed != 0.0f) ? speed : 1.0f;
}

static void advance_time_on_clip(float *time_io, bool *playing_io, bool loop, float dur, float dt_scaled) {
    *time_io += dt_scaled;
    if (dur > 1e-4f) {
        if (*time_io > dur) {
            if (loop) *time_io = fmodf(*time_io, dur);
            else { *time_io = dur; *playing_io = false; }
        } else if (*time_io < 0.0f) {
            if (loop) *time_io = dur + fmodf(*time_io, dur);
            else { *time_io = 0.0f; *playing_io = false; }
        }
    } else {
        *time_io = 0.0f;
    }
}

bool anim_layers_any_playing(const AnimLayerStack *stack) {
    if (!stack) return false;
    for (int i = 0; i < stack->count; i++) {
        const AnimLayer *l = &stack->layers[i];
        if (l->enabled && l->playing && l->clip_idx >= 0) return true;
    }
    return false;
}

void anim_layers_advance(AnimLayerStack *stack, const AnimLibrary *lib, float dt) {
    if (!stack || !lib) return;
    for (int i = 0; i < stack->count; i++) {
        AnimLayer *l = &stack->layers[i];
        if (!l->enabled || !l->playing) continue;
        if (l->clip_idx < 0 || l->clip_idx >= lib->count) continue;
        float spd = (l->speed != 0.0f) ? l->speed : 1.0f;
        advance_time_on_clip(&l->time, &l->playing, l->loop,
                             lib->clips[l->clip_idx].duration, dt * spd);
    }
}

void anim_layers_evaluate(const AnimLibrary *lib, const Skeleton *skel, float norm_scale,
                          const AnimPlayer *base, AnimLayerStack *stack, BonePose *out_pose) {
    if (!skel || !out_pose || skel->count <= 0) return;

    int bcnt = (skel->count < MAX_BONES) ? skel->count : MAX_BONES;
    Vec3 acc_pos[MAX_BONES];
    Quat acc_rot[MAX_BONES];
    Vec3 acc_scl[MAX_BONES];
    for (int i = 0; i < bcnt; i++) {
        acc_pos[i] = v3(0, 0, 0);
        acc_rot[i] = q_ident();
        acc_scl[i] = v3(1, 1, 1);
    }

    /* 1. Base animation track (AnimPlayer) */
    if (lib && base && base->clip_idx >= 0 && base->clip_idx < lib->count) {
        Vec3 bpos[MAX_BONES];
        Quat brot[MAX_BONES];
        Vec3 bscl[MAX_BONES];
        bool btch[MAX_BONES];
        anim_sample_clip_to_arrays(&lib->clips[base->clip_idx], skel, norm_scale,
                                   base->time, !base->disable_hands,
                                   bpos, brot, bscl, btch);
        for (int i = 0; i < bcnt; i++) {
            if (!btch[i]) continue;
            acc_pos[i] = bpos[i];
            acc_rot[i] = brot[i];
            acc_scl[i] = bscl[i];
        }
    }

    /* 2. Layered Blend Per Bone in deterministic layer stack order [0 .. count-1] */
    if (lib && stack && stack->count > 0) {
        Vec3 lpos[MAX_BONES];
        Quat lrot[MAX_BONES];
        Vec3 lscl[MAX_BONES];
        bool ltch[MAX_BONES];

        for (int li = 0; li < stack->count; li++) {
            const AnimLayer *l = &stack->layers[li];
            if (!l->enabled || l->weight <= 1e-4f) continue;
            if (l->clip_idx < 0 || l->clip_idx >= lib->count) continue;

            anim_sample_clip_to_arrays(&lib->clips[l->clip_idx], skel, norm_scale,
                                       l->time, l->enable_hands,
                                       lpos, lrot, lscl, ltch);

            for (int bi = 0; bi < bcnt; bi++) {
                if (!ltch[bi]) continue;
                float ew = clamp01(l->weight * l->mask.weights[bi]);
                if (ew <= 1e-4f) continue;

                if (ew >= 0.9999f) {
                    acc_pos[bi] = lpos[bi];
                    acc_rot[bi] = lrot[bi];
                    acc_scl[bi] = lscl[bi];
                } else {
                    acc_pos[bi] = v3_lerp(acc_pos[bi], lpos[bi], ew);
                    acc_rot[bi] = anim_q_slerp(acc_rot[bi], lrot[bi], ew);
                    acc_scl[bi] = v3_lerp(acc_scl[bi], lscl[bi], ew);
                }
            }
        }
    }

    for (int i = 0; i < bcnt; i++) {
        out_pose->local_pos_delta[i] = acc_pos[i];
        out_pose->local_rot_delta[i] = acc_rot[i];
        out_pose->local_scale[i] = acc_scl[i];
    }

    if (base && base->disable_hands) {
        anim_clear_hand_pose(skel, out_pose);
        return;
    }

    out_pose->dirty = true;
    pose_compute_matrices(skel, out_pose);
}
