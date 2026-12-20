#include "anim.h"
#include "model_loader.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void anim_lib_init(AnimLibrary *lib) {
    if (!lib) return;
    memset(lib, 0, sizeof(*lib));
}

void anim_clip_free(AnimClip *clip) {
    if (!clip) return;
    for (int i = 0; i < clip->track_count; i++) {
        free(clip->tracks[i].pos_times);
        free(clip->tracks[i].pos_vals);
        free(clip->tracks[i].rot_times);
        free(clip->tracks[i].rot_vals);
        free(clip->tracks[i].scale_times);
        free(clip->tracks[i].scale_vals);
    }
    free(clip->tracks);
    memset(clip, 0, sizeof(*clip));
}

void anim_lib_free(AnimLibrary *lib) {
    if (!lib) return;
    for (int i = 0; i < lib->count; i++) {
        anim_clip_free(&lib->clips[i]);
    }
    free(lib->clips);
    memset(lib, 0, sizeof(*lib));
}

AnimClip *anim_lib_add_empty(AnimLibrary *lib, const char *name, const char *source_path) {
    if (!lib) return NULL;
    if (lib->count >= lib->cap) {
        int ncap = (lib->cap == 0) ? 4 : lib->cap * 2;
        AnimClip *nc = (AnimClip *)realloc(lib->clips, (size_t)ncap * sizeof(AnimClip));
        if (!nc) return NULL;
        lib->clips = nc;
        lib->cap = ncap;
    }
    AnimClip *c = &lib->clips[lib->count++];
    memset(c, 0, sizeof(*c));
    snprintf(c->name, sizeof(c->name), "%.47s", (name && name[0]) ? name : "Clip");
    if (source_path && source_path[0]) {
        snprintf(c->source_path, sizeof(c->source_path), "%.259s", source_path);
    }
    return c;
}

AnimTrack *anim_clip_get_or_add_track(AnimClip *clip, const char *bone_name) {
    if (!clip || !bone_name || !bone_name[0]) return NULL;
    for (int i = 0; i < clip->track_count; i++) {
        if (_stricmp(clip->tracks[i].bone_name, bone_name) == 0) {
            return &clip->tracks[i];
        }
    }
    if (clip->track_count >= clip->track_cap) {
        int ncap = (clip->track_cap == 0) ? 16 : clip->track_cap * 2;
        AnimTrack *nt = (AnimTrack *)realloc(clip->tracks, (size_t)ncap * sizeof(AnimTrack));
        if (!nt) return NULL;
        clip->tracks = nt;
        clip->track_cap = ncap;
    }
    AnimTrack *tr = &clip->tracks[clip->track_count++];
    memset(tr, 0, sizeof(*tr));
    snprintf(tr->bone_name, sizeof(tr->bone_name), "%.47s", bone_name);
    tr->src_rest_rot = q_ident();
    tr->src_rest_scale = v3(1, 1, 1);
    return tr;
}

void anim_clip_finalize(AnimClip *clip) {
    if (!clip) return;
    float max_t = 0.0f;
    for (int i = 0; i < clip->track_count; i++) {
        const AnimTrack *tr = &clip->tracks[i];
        if (tr->pos_count > 0 && tr->pos_times[tr->pos_count - 1] > max_t)
            max_t = tr->pos_times[tr->pos_count - 1];
        if (tr->rot_count > 0 && tr->rot_times[tr->rot_count - 1] > max_t)
            max_t = tr->rot_times[tr->rot_count - 1];
        if (tr->scale_count > 0 && tr->scale_times[tr->scale_count - 1] > max_t)
            max_t = tr->scale_times[tr->scale_count - 1];
    }
    if (max_t < 0.01f) max_t = 0.01f;
    clip->duration = max_t;
}

Quat anim_q_slerp(Quat a, Quat b, float t) {
    a = q_norm(a);
    b = q_norm(b);
    float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (dot < 0.0f) {
        b.x = -b.x; b.y = -b.y; b.z = -b.z; b.w = -b.w;
        dot = -dot;
    }
    if (dot > 0.9995f) {
        Quat r = {
            a.x + (b.x - a.x) * t,
            a.y + (b.y - a.y) * t,
            a.z + (b.z - a.z) * t,
            a.w + (b.w - a.w) * t
        };
        return q_norm(r);
    }
    float th0 = acosf(dot);
    float th = th0 * t;
    float sin_th = sinf(th);
    float sin_th0 = sinf(th0);
    float s0 = cosf(th) - dot * sin_th / sin_th0;
    float s1 = sin_th / sin_th0;
    Quat r = {
        a.x * s0 + b.x * s1,
        a.y * s0 + b.y * s1,
        a.z * s0 + b.z * s1,
        a.w * s0 + b.w * s1
    };
    return q_norm(r);
}

static const char *strip_bone_prefix(const char *s) {
    if (!s) return "";
    const char *c = strchr(s, ':');
    if (c && c[1]) s = c + 1;
    const char *p = strchr(s, '|');
    if (p && p[1]) s = p + 1;
    if (_strnicmp(s, "Bip01_", 6) == 0 || _strnicmp(s, "Bip01 ", 6) == 0) s += 6;
    return s;
}

static void normalize_bone_key(const char *in, char *out, int cap) {
    const char *s = strip_bone_prefix(in);
    int j = 0;
    for (int i = 0; s[i] && j < cap - 1; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (isalnum(ch)) {
            out[j++] = (char)tolower(ch);
        }
    }
    out[j] = '\0';
}

int anim_match_bone(const Skeleton *skel, const char *anim_bone_name) {
    if (!skel || !anim_bone_name || !anim_bone_name[0]) return -1;

    /* 1. Exact case-insensitive match */
    for (int i = 0; i < skel->count; i++) {
        if (_stricmp(skel->bones[i].name, anim_bone_name) == 0) return i;
    }

    /* 2. Normalized stripped-prefix alphanumeric match */
    char target_k[48];
    normalize_bone_key(anim_bone_name, target_k, sizeof(target_k));
    if (!target_k[0]) return -1;

    for (int i = 0; i < skel->count; i++) {
        char bk[48];
        normalize_bone_key(skel->bones[i].name, bk, sizeof(bk));
        if (strcmp(bk, target_k) == 0) return i;
    }

    /* 3. Common Mixamo / UE / Humanoid aliases -> SHAPE_FIGHTER or standard bone names */
    typedef struct { const char *anim_k; const char *skel_k; } BoneAlias;
    static const BoneAlias aliases[] = {
        {"hips", "pelvis"}, {"root", "pelvis"},
        {"spine1", "spine"}, {"spine01", "spine"},
        {"spine2", "chest"}, {"spine02", "chest"}, {"upperchest", "chest"},
        {"leftarm", "lupperarm"}, {"upperarml", "lupperarm"},
        {"leftforearm", "lforearm"}, {"forearml", "lforearm"},
        {"lefthand", "lhand"}, {"handl", "lhand"},
        {"rightarm", "rupperarm"}, {"upperarmr", "rupperarm"},
        {"rightforearm", "rforearm"}, {"forearmr", "rforearm"},
        {"righthand", "rhand"}, {"handr", "rhand"},
        {"leftupleg", "lthigh"}, {"thighl", "lthigh"},
        {"leftleg", "lshin"}, {"shinl", "lshin"}, {"calfl", "lshin"},
        {"leftfoot", "lfoot"}, {"footl", "lfoot"},
        {"rightupleg", "rthigh"}, {"thighr", "rthigh"},
        {"rightleg", "rshin"}, {"shinr", "rshin"}, {"calfr", "rshin"},
        {"rightfoot", "rfoot"}, {"footr", "rfoot"},
        {"pelvis", "hips"}, {"lupperarm", "leftarm"}, {"lforearm", "leftforearm"},
        {"lhand", "lefthand"}, {"rupperarm", "rightarm"}, {"rforearm", "rightforearm"},
        {"rhand", "righthand"}, {"lthigh", "leftupleg"}, {"lshin", "leftleg"},
        {"lfoot", "leftfoot"}, {"rthigh", "rightupleg"}, {"rshin", "rightleg"},
        {"rfoot", "rightfoot"}
    };
    const int n_al = (int)(sizeof(aliases) / sizeof(aliases[0]));
    for (int a = 0; a < n_al; a++) {
        if (strcmp(target_k, aliases[a].anim_k) == 0) {
            for (int i = 0; i < skel->count; i++) {
                char bk[48];
                normalize_bone_key(skel->bones[i].name, bk, sizeof(bk));
                if (strcmp(bk, aliases[a].skel_k) == 0) return i;
            }
        }
    }
    return -1;
}

static int find_key_index(const float *times, int count, float t, float *out_alpha) {
    if (count <= 1 || t <= times[0]) {
        *out_alpha = 0.0f;
        return 0;
    }
    if (t >= times[count - 1]) {
        *out_alpha = 1.0f;
        return count - 2;
    }
    int lo = 0, hi = count - 1;
    while (lo + 1 < hi) {
        int mid = (lo + hi) / 2;
        if (times[mid] <= t) lo = mid;
        else hi = mid;
    }
    float span = times[lo + 1] - times[lo];
    *out_alpha = (span > 1e-6f) ? ((t - times[lo]) / span) : 0.0f;
    return lo;
}

static bool str_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        if (_strnicmp(p, needle, nlen) == 0) return true;
    }
    return false;
}

bool anim_is_finger_bone(const char *bone_name) {
    if (!bone_name || !bone_name[0]) return false;
    return str_contains_ci(bone_name, "Thumb") ||
           str_contains_ci(bone_name, "Index") ||
           str_contains_ci(bone_name, "Middle") ||
           str_contains_ci(bone_name, "Ring") ||
           str_contains_ci(bone_name, "Pinky") ||
           str_contains_ci(bone_name, "Finger");
}

void anim_clear_hand_pose(const Skeleton *skel, BonePose *pose) {
    if (!skel || !pose) return;
    for (int i = 0; i < skel->count; i++) {
        if (anim_is_finger_bone(skel->bones[i].name)) {
            pose->local_pos_delta[i] = v3(0, 0, 0);
            pose->local_rot_delta[i] = q_ident();
        }
    }
    pose->dirty = true;
    pose_compute_matrices(skel, pose);
}

void anim_sample_clip_to_arrays(const AnimClip *clip, const Skeleton *skel, float norm_scale,
                                float time, bool enable_hands,
                                Vec3 out_pos[MAX_BONES], Quat out_rot[MAX_BONES],
                                Vec3 out_scale[MAX_BONES], bool out_touched[MAX_BONES]) {
    if (!skel || !out_pos || !out_rot || !out_scale || !out_touched) return;
    for (int i = 0; i < skel->count && i < MAX_BONES; i++) {
        out_pos[i] = v3(0, 0, 0);
        out_rot[i] = q_ident();
        out_scale[i] = v3(1, 1, 1);
        out_touched[i] = false;
    }
    if (!clip) return;

    float t = time;
    if (clip->duration > 0.0f) {
        if (t < 0.0f) t = 0.0f;
        if (t > clip->duration) t = clip->duration;
    }

    float nscale = (norm_scale > 1e-5f) ? norm_scale : 1.0f;

    for (int ti = 0; ti < clip->track_count; ti++) {
        const AnimTrack *tr = &clip->tracks[ti];
        int bi = anim_match_bone(skel, tr->bone_name);
        if (bi < 0 || bi >= skel->count) continue;
        const Bone *b = &skel->bones[bi];
        if (!enable_hands && anim_is_finger_bone(b->name)) {
            out_pos[bi] = v3(0, 0, 0);
            out_rot[bi] = q_ident();
            out_scale[bi] = v3(1, 1, 1);
            out_touched[bi] = true;
            continue;
        }

        if (tr->pos_count > 0 && tr->pos_times && tr->pos_vals) {
            float alpha = 0.0f;
            int idx = find_key_index(tr->pos_times, tr->pos_count, t, &alpha);
            Vec3 v_anim = (tr->pos_count == 1)
                ? tr->pos_vals[0]
                : v3_lerp(tr->pos_vals[idx], tr->pos_vals[idx + 1], alpha);
            if (tr->raw_local_delta) {
                out_pos[bi] = v_anim;
            } else {
                Vec3 ref = tr->has_src_rest ? tr->src_rest_pos : b->rest_pos;
                Vec3 d = v3_sub(v_anim, ref);
                float tscale = nscale;
                if (tr->has_src_rest && fabsf(tr->src_rest_pos.y) > 5.0f && fabsf(b->rest_pos.y) > 0.05f && nscale == 1.0f) {
                    tscale = fabsf(b->rest_pos.y / tr->src_rest_pos.y);
                }
                out_pos[bi] = v3_scale(d, tscale);
            }
            out_touched[bi] = true;
        }

        if (tr->rot_count > 0 && tr->rot_times && tr->rot_vals) {
            float alpha = 0.0f;
            int idx = find_key_index(tr->rot_times, tr->rot_count, t, &alpha);
            Quat q_anim = (tr->rot_count == 1)
                ? q_norm(tr->rot_vals[0])
                : anim_q_slerp(tr->rot_vals[idx], tr->rot_vals[idx + 1], alpha);

            if (tr->has_src_rest) {
                Quat delta_parent = q_mul(q_anim, q_conj(tr->src_rest_rot));
                out_rot[bi] = q_norm(q_mul(q_conj(b->rest_rot),
                                           q_mul(delta_parent, b->rest_rot)));
            } else {
                out_rot[bi] = q_norm(q_mul(q_conj(b->rest_rot), q_anim));
            }
            out_touched[bi] = true;
        }

        if (tr->scale_count > 0 && tr->scale_times && tr->scale_vals) {
            float alpha = 0.0f;
            int idx = find_key_index(tr->scale_times, tr->scale_count, t, &alpha);
            Vec3 s_anim = (tr->scale_count == 1)
                ? tr->scale_vals[0]
                : v3_lerp(tr->scale_vals[idx], tr->scale_vals[idx + 1], alpha);
            Vec3 ref_s = tr->has_src_rest ? tr->src_rest_scale : b->rest_scale;
            out_scale[bi] = v3(
                (fabsf(ref_s.x) > 1e-5f) ? (s_anim.x / ref_s.x) : s_anim.x,
                (fabsf(ref_s.y) > 1e-5f) ? (s_anim.y / ref_s.y) : s_anim.y,
                (fabsf(ref_s.z) > 1e-5f) ? (s_anim.z / ref_s.z) : s_anim.z
            );
            out_touched[bi] = true;
        }
    }
}

void anim_sample_clip_ex(const AnimClip *clip, const Skeleton *skel, float norm_scale,
                         float time, bool enable_hands, BonePose *pose) {
    if (!clip || !skel || !pose) return;

    Vec3 spos[MAX_BONES];
    Quat srot[MAX_BONES];
    Vec3 sscl[MAX_BONES];
    bool stouch[MAX_BONES];
    anim_sample_clip_to_arrays(clip, skel, norm_scale, time, enable_hands,
                               spos, srot, sscl, stouch);

    for (int i = 0; i < skel->count && i < MAX_BONES; i++) {
        if (!stouch[i]) continue;
        pose->local_pos_delta[i] = spos[i];
        pose->local_rot_delta[i] = srot[i];
        pose->local_scale[i] = sscl[i];
    }

    if (!enable_hands) {
        anim_clear_hand_pose(skel, pose);
        return;
    }

    pose->dirty = true;
    pose_compute_matrices(skel, pose);
}

void anim_sample_clip(const AnimClip *clip, const Skeleton *skel, float norm_scale,
                      float time, BonePose *pose) {
    anim_sample_clip_ex(clip, skel, norm_scale, time, true, pose);
}

static void add_rot_track(AnimClip *clip, const char *bone, int n,
                          const float *times, const Vec3 *eulers_deg) {
    AnimTrack *tr = anim_clip_get_or_add_track(clip, bone);
    if (!tr || n <= 0) return;
    tr->has_src_rest = true;
    tr->src_rest_rot = q_ident();
    tr->rot_count = n;
    tr->rot_times = (float *)malloc((size_t)n * sizeof(float));
    tr->rot_vals = (Quat *)malloc((size_t)n * sizeof(Quat));
    for (int i = 0; i < n; i++) {
        tr->rot_times[i] = times[i];
        tr->rot_vals[i] = q_from_euler_deg(eulers_deg[i]);
    }
}

static void add_pos_track(AnimClip *clip, const char *bone, int n,
                          const float *times, const Vec3 *deltas) {
    AnimTrack *tr = anim_clip_get_or_add_track(clip, bone);
    if (!tr || n <= 0) return;
    tr->has_src_rest = true;
    tr->src_rest_pos = v3(0, 0, 0);
    tr->pos_count = n;
    tr->pos_times = (float *)malloc((size_t)n * sizeof(float));
    tr->pos_vals = (Vec3 *)malloc((size_t)n * sizeof(Vec3));
    for (int i = 0; i < n; i++) {
        tr->pos_times[i] = times[i];
        tr->pos_vals[i] = deltas[i];
    }
}

void anim_build_fighter_clips(AnimLibrary *lib, const Skeleton *skel) {
    if (!lib || !skel) return;

    /* 1. Guard Idle (2.0s subtle fighting stance breathing) */
    AnimClip *idle = anim_lib_add_empty(lib, "Idle_Stance", "");
    if (idle) {
        const float ts[5] = {0.0f, 0.5f, 1.0f, 1.5f, 2.0f};
        Vec3 pel_p[5] = {{0,-0.04f,0}, {0,-0.07f,0}, {0,-0.04f,0}, {0,-0.07f,0}, {0,-0.04f,0}};
        Vec3 spine_r[5] = {{5,18,0}, {7,18,0}, {5,18,0}, {7,18,0}, {5,18,0}};
        Vec3 lua_r[5]   = {{0,-35,62}, {0,-38,58}, {0,-35,62}, {0,-38,58}, {0,-35,62}};
        Vec3 lfa_r[5]   = {{0,-92,0}, {0,-98,0}, {0,-92,0}, {0,-98,0}, {0,-92,0}};
        Vec3 rua_r[5]   = {{0,42,-58}, {0,46,-54}, {0,42,-58}, {0,46,-54}, {0,42,-58}};
        Vec3 rfa_r[5]   = {{0,104,0}, {0,110,0}, {0,104,0}, {0,110,0}, {0,104,0}};
        Vec3 lth_r[5]   = {{-18,12,0}, {-22,12,0}, {-18,12,0}, {-22,12,0}, {-18,12,0}};
        Vec3 lsh_r[5]   = {{22,0,0}, {28,0,0}, {22,0,0}, {28,0,0}, {22,0,0}};
        Vec3 rth_r[5]   = {{14,-10,0}, {18,-10,0}, {14,-10,0}, {18,-10,0}, {14,-10,0}};
        Vec3 rsh_r[5]   = {{18,0,0}, {24,0,0}, {18,0,0}, {24,0,0}, {18,0,0}};
        add_pos_track(idle, "Pelvis", 5, ts, pel_p);
        add_rot_track(idle, "Spine", 5, ts, spine_r);
        add_rot_track(idle, "L_UpperArm", 5, ts, lua_r);
        add_rot_track(idle, "L_Forearm",  5, ts, lfa_r);
        add_rot_track(idle, "R_UpperArm", 5, ts, rua_r);
        add_rot_track(idle, "R_Forearm",  5, ts, rfa_r);
        add_rot_track(idle, "L_Thigh",    5, ts, lth_r);
        add_rot_track(idle, "L_Shin",     5, ts, lsh_r);
        add_rot_track(idle, "R_Thigh",    5, ts, rth_r);
        add_rot_track(idle, "R_Shin",     5, ts, rsh_r);
        anim_clip_finalize(idle);
    }

    /* 2. Jab-Cross Combo (1.2s) */
    AnimClip *combo = anim_lib_add_empty(lib, "Jab_Cross", "");
    if (combo) {
        const float ts[6] = {0.0f, 0.22f, 0.45f, 0.72f, 0.96f, 1.20f};
        Vec3 chest_r[6] = {{0,18,0}, {6,-32,0}, {4,12,0}, {8,42,0}, {4,24,0}, {0,18,0}};
        Vec3 lua_r[6]   = {{0,-35,62}, {0,-88,10}, {0,-42,56}, {0,-32,64}, {0,-35,62}, {0,-35,62}};
        Vec3 lfa_r[6]   = {{0,-92,0}, {0,-8,0}, {0,-90,0}, {0,-98,0}, {0,-92,0}, {0,-92,0}};
        Vec3 rua_r[6]   = {{0,42,-58}, {0,50,-62}, {0,45,-58}, {0,86,-8}, {0,52,-50}, {0,42,-58}};
        Vec3 rfa_r[6]   = {{0,104,0}, {0,112,0}, {0,108,0}, {0,6,0}, {0,96,0}, {0,104,0}};
        Vec3 pel_p[6]   = {{0,-0.05f,0}, {0,-0.07f,0.08f}, {0,-0.05f,0.02f}, {0,-0.08f,0.12f}, {0,-0.06f,0.04f}, {0,-0.05f,0}};
        add_pos_track(combo, "Pelvis", 6, ts, pel_p);
        add_rot_track(combo, "Chest", 6, ts, chest_r);
        add_rot_track(combo, "L_UpperArm", 6, ts, lua_r);
        add_rot_track(combo, "L_Forearm",  6, ts, lfa_r);
        add_rot_track(combo, "R_UpperArm", 6, ts, rua_r);
        add_rot_track(combo, "R_Forearm",  6, ts, rfa_r);
        anim_clip_finalize(combo);
    }

    /* 3. High Kick (1.3s) */
    AnimClip *kick = anim_lib_add_empty(lib, "High_Kick", "");
    if (kick) {
        const float ts[5] = {0.0f, 0.30f, 0.60f, 0.95f, 1.30f};
        Vec3 pel_r[5]  = {{0,0,0}, {0,-20,-10}, {0,-30,-18}, {0,-15,-8}, {0,0,0}};
        Vec3 rth_r[5]  = {{0,0,0}, {-75,0,-15}, {-98,0,-22}, {-62,0,-10}, {0,0,0}};
        Vec3 rsh_r[5]  = {{0,0,0}, {95,0,0}, {6,0,0}, {75,0,0}, {0,0,0}};
        Vec3 lua_r[5]  = {{0,-35,62}, {0,-25,48}, {0,-15,38}, {0,-28,52}, {0,-35,62}};
        Vec3 lfa_r[5]  = {{0,-92,0}, {0,-96,0}, {0,-102,0}, {0,-94,0}, {0,-92,0}};
        Vec3 rua_r[5]  = {{0,42,-58}, {0,36,-50}, {0,28,-42}, {0,38,-52}, {0,42,-58}};
        Vec3 rfa_r[5]  = {{0,104,0}, {0,108,0}, {0,112,0}, {0,106,0}, {0,104,0}};
        add_rot_track(kick, "Pelvis", 5, ts, pel_r);
        add_rot_track(kick, "R_Thigh", 5, ts, rth_r);
        add_rot_track(kick, "R_Shin", 5, ts, rsh_r);
        add_rot_track(kick, "L_UpperArm", 5, ts, lua_r);
        add_rot_track(kick, "L_Forearm",  5, ts, lfa_r);
        add_rot_track(kick, "R_UpperArm", 5, ts, rua_r);
        add_rot_track(kick, "R_Forearm",  5, ts, rfa_r);
        anim_clip_finalize(kick);
    }
}

static bool has_ext_ci_anim(const char *path, const char *ext) {
    size_t pl = strlen(path), el = strlen(ext);
    if (pl < el) return false;
    return _stricmp(path + pl - el, ext) == 0;
}

static bool load_ps2anim_file(const char *filepath, AnimLibrary *out_lib) {
    FILE *fp = fopen(filepath, "rb");
    if (!fp) return false;

    char line[512];
    if (!fgets(line, sizeof(line), fp) || strncmp(line, "PS2ANIM1", 8) != 0) {
        fclose(fp);
        return false;
    }

    AnimClip *cur_clip = NULL;
    AnimTrack *cur_tr = NULL;
    int added = 0;

    while (fgets(line, sizeof(line), fp)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0' || *p == '\r' || *p == '\n' || *p == '#') continue;

        if (strncmp(p, "CLIP ", 5) == 0) {
            if (cur_clip) anim_clip_finalize(cur_clip);
            char cname[48] = {0};
            sscanf(p + 5, "%47s", cname);
            cur_clip = anim_lib_add_empty(out_lib, cname, filepath);
            cur_tr = NULL;
            if (cur_clip) added++;
        } else if (cur_clip && strncmp(p, "BONE ", 5) == 0) {
            char bname[48] = {0};
            sscanf(p + 5, "%47s", bname);
            cur_tr = anim_clip_get_or_add_track(cur_clip, bname);
            if (cur_tr) cur_tr->has_src_rest = true;
        } else if (cur_tr && strncmp(p, "SPACE LOCAL", 11) == 0) {
            cur_tr->has_src_rest = false;
            cur_tr->raw_local_delta = true;
        } else if (cur_tr && strncmp(p, "KEY_ROT ", 8) == 0) {
            float t = 0, ex = 0, ey = 0, ez = 0;
            if (sscanf(p + 8, "%f %f %f %f", &t, &ex, &ey, &ez) == 4) {
                int n = cur_tr->rot_count;
                cur_tr->rot_times = (float *)realloc(cur_tr->rot_times, (size_t)(n + 1) * sizeof(float));
                cur_tr->rot_vals = (Quat *)realloc(cur_tr->rot_vals, (size_t)(n + 1) * sizeof(Quat));
                cur_tr->rot_times[n] = t;
                cur_tr->rot_vals[n] = q_from_euler_deg(v3(ex, ey, ez));
                cur_tr->rot_count = n + 1;
            }
        } else if (cur_tr && strncmp(p, "KEY_QUAT ", 9) == 0) {
            float t = 0, qx = 0, qy = 0, qz = 0, qw = 1;
            if (sscanf(p + 9, "%f %f %f %f %f", &t, &qx, &qy, &qz, &qw) == 5) {
                int n = cur_tr->rot_count;
                cur_tr->rot_times = (float *)realloc(cur_tr->rot_times, (size_t)(n + 1) * sizeof(float));
                cur_tr->rot_vals = (Quat *)realloc(cur_tr->rot_vals, (size_t)(n + 1) * sizeof(Quat));
                cur_tr->rot_times[n] = t;
                Quat q = {qx, qy, qz, qw};
                cur_tr->rot_vals[n] = q_norm(q);
                cur_tr->rot_count = n + 1;
            }
        } else if (cur_tr && strncmp(p, "KEY_POS ", 8) == 0) {
            float t = 0, x = 0, y = 0, z = 0;
            if (sscanf(p + 8, "%f %f %f %f", &t, &x, &y, &z) == 4) {
                int n = cur_tr->pos_count;
                cur_tr->pos_times = (float *)realloc(cur_tr->pos_times, (size_t)(n + 1) * sizeof(float));
                cur_tr->pos_vals = (Vec3 *)realloc(cur_tr->pos_vals, (size_t)(n + 1) * sizeof(Vec3));
                cur_tr->pos_times[n] = t;
                cur_tr->pos_vals[n] = v3(x, y, z);
                cur_tr->pos_count = n + 1;
            }
        } else if (cur_tr && strncmp(p, "KEY_DPOS ", 9) == 0) {
            float t = 0, x = 0, y = 0, z = 0;
            if (sscanf(p + 9, "%f %f %f %f", &t, &x, &y, &z) == 4) {
                int n = cur_tr->pos_count;
                cur_tr->raw_local_delta = true;
                cur_tr->pos_times = (float *)realloc(cur_tr->pos_times, (size_t)(n + 1) * sizeof(float));
                cur_tr->pos_vals = (Vec3 *)realloc(cur_tr->pos_vals, (size_t)(n + 1) * sizeof(Vec3));
                cur_tr->pos_times[n] = t;
                cur_tr->pos_vals[n] = v3(x, y, z);
                cur_tr->pos_count = n + 1;
            }
        }
    }
    if (cur_clip) anim_clip_finalize(cur_clip);
    fclose(fp);
    return added > 0;
}

bool anim_save_ps2anim_file(const AnimClip *clip, const char *filepath) {
    if (!clip || !filepath || !filepath[0]) return false;
    FILE *fp = fopen(filepath, "wb");
    if (!fp) return false;

    char cname[48];
    snprintf(cname, sizeof(cname), "%s", clip->name[0] ? clip->name : "VideoAnim");
    for (int i = 0; cname[i]; i++) {
        if ((unsigned char)cname[i] <= ' ') cname[i] = '_';
    }
    fprintf(fp, "PS2ANIM1\nCLIP %s\n", cname);

    for (int ti = 0; ti < clip->track_count; ti++) {
        const AnimTrack *tr = &clip->tracks[ti];
        if (tr->rot_count == 0 && tr->pos_count == 0) continue;
        char bname[48];
        snprintf(bname, sizeof(bname), "%s", tr->bone_name);
        for (int i = 0; bname[i]; i++) {
            if ((unsigned char)bname[i] <= ' ') bname[i] = '_';
        }
        fprintf(fp, "BONE %s\n", bname);
        if (!tr->has_src_rest) fprintf(fp, "SPACE LOCAL\n");
        for (int k = 0; k < tr->rot_count; k++) {
            Quat q = tr->rot_vals[k];
            fprintf(fp, "KEY_QUAT %.5f %.6f %.6f %.6f %.6f\n",
                    tr->rot_times[k], q.x, q.y, q.z, q.w);
        }
        for (int k = 0; k < tr->pos_count; k++) {
            Vec3 v = tr->pos_vals[k];
            fprintf(fp, "%s %.5f %.6f %.6f %.6f\n",
                    tr->raw_local_delta ? "KEY_DPOS" : "KEY_POS",
                    tr->pos_times[k], v.x, v.y, v.z);
        }
    }
    fclose(fp);
    return true;
}

static Quat smpl_aa_to_quat(float x, float y, float z) {
    float a = sqrtf(x * x + y * y + z * z);
    if (a < 1e-8f) return q_ident();
    return q_from_axis_angle(v3(x / a, y / a, z / a), a);
}

static Quat basis_quat_xy(Vec3 x_dir, Vec3 y_hint) {
    Vec3 X = v3_norm(x_dir);
    Vec3 Z = v3_cross(X, y_hint);
    if (v3_len(Z) < 1e-6f) {
        Vec3 alt = (fabsf(X.y) < 0.9f) ? v3(0, 1, 0) : v3(1, 0, 0);
        Z = v3_cross(X, alt);
    }
    Z = v3_norm(Z);
    Vec3 Y = v3_norm(v3_cross(Z, X));
    Mat4 m = m4_identity();
    m.m[0] = X.x; m.m[4] = Y.x; m.m[8]  = Z.x;
    m.m[1] = X.y; m.m[5] = Y.y; m.m[9]  = Z.y;
    m.m[2] = X.z; m.m[6] = Y.z; m.m[10] = Z.z;
    return q_from_mat4(m);
}

static void fk_update_sub(const Skeleton *skel, const int *topo, int topo_cnt,
                          const Vec3 *local_pos, const Quat *local_rot,
                          Quat *world_rot, Mat4 *world_mat) {
    for (int ti = 0; ti < topo_cnt; ti++) {
        int i = topo[ti];
        int p = skel->bones[i].parent;
        Mat4 loc = m4_mul(m4_translate(local_pos[i]),
                          m4_mul(q_to_mat4(local_rot[i]),
                                 m4_scale(skel->bones[i].rest_scale)));
        if (p >= 0 && p < skel->count) {
            world_rot[i] = q_norm(q_mul(world_rot[p], local_rot[i]));
            world_mat[i] = m4_mul(world_mat[p], loc);
        } else {
            world_rot[i] = q_norm(local_rot[i]);
            world_mat[i] = loc;
        }
    }
}

static void retarget_set_world_quat(const Skeleton *skel, const int *topo, int topo_cnt,
                                    int bi, Quat target_wq,
                                    const Vec3 *local_pos, Quat *local_rot,
                                    Quat *world_rot, Mat4 *world_mat) {
    if (bi < 0 || bi >= skel->count) return;
    int p = skel->bones[bi].parent;
    Quat par_wq = (p >= 0 && p < skel->count) ? world_rot[p] : q_ident();
    local_rot[bi] = q_norm(q_mul(q_conj(par_wq), target_wq));
    fk_update_sub(skel, topo, topo_cnt, local_pos, local_rot, world_rot, world_mat);
}

static Vec3 retarget_hinge_dir(Vec3 dir, Vec3 parent_dir, Vec3 palm, bool is_knuckle) {
    float along = v3_dot(dir, parent_dir);
    Vec3 perp = v3_sub(dir, v3_scale(parent_dir, along));
    float plen = v3_len(perp);
    if (plen < 1e-5f) return dir;
    float bend = atan2f(plen, along);
    float back_lim = is_knuckle ? 0.35f : 0.05f;
    float fwd_lim  = is_knuckle ? 1.60f : 1.75f;
    if (v3_dot(perp, palm) < 0.0f && bend > back_lim) bend = back_lim;
    if (bend > fwd_lim) bend = fwd_lim;
    return v3_norm(v3_add(v3_scale(parent_dir, cosf(bend)),
                          v3_scale(v3_norm(perp), sinf(bend))));
}

static void retarget_apply_hand_frame(const Skeleton *skel, const int *topo, int topo_cnt,
                                      bool is_left, const float *kp63, Quat yaw_fix,
                                      const Vec3 *rest_wp, const Quat *rest_wq,
                                      const Vec3 *local_pos, Quat *local_rot,
                                      Quat *world_rot, Mat4 *world_mat) {
    const char *side = is_left ? "Left" : "Right";
    char bname[48];
    snprintf(bname, sizeof(bname), "%sHand", side);
    int hbi = anim_match_bone(skel, bname);
    if (hbi < 0) return;

    Vec3 kp[21];
    for (int j = 0; j < 21; j++) {
        kp[j] = q_rotate_vec(yaw_fix, v3(kp63[j * 3 + 0], kp63[j * 3 + 1], kp63[j * 3 + 2]));
    }

    Vec3 along = v3_sub(kp[9], kp[0]);
    Vec3 across = v3_sub(kp[5], kp[17]);
    if (v3_len(along) < 1e-5f) return;
    along = v3_norm(along);

    char iname[48], pname[48], mname[48];
    snprintf(iname, sizeof(iname), "%sHandIndex1", side);
    snprintf(pname, sizeof(pname), "%sHandPinky1", side);
    snprintf(mname, sizeof(mname), "%sHandMiddle1", side);
    int ibi = anim_match_bone(skel, iname);
    int pbi = anim_match_bone(skel, pname);
    int mbi = anim_match_bone(skel, mname);

    if (ibi >= 0 && pbi >= 0 && mbi >= 0 && v3_len(across) > 1e-5f) {
        Vec3 rest_along = v3_sub(rest_wp[mbi], rest_wp[hbi]);
        Vec3 rest_across = v3_sub(rest_wp[ibi], rest_wp[pbi]);
        Vec3 r_hint = v3_cross(v3_cross(rest_along, rest_across), rest_along);
        Vec3 n_hint = v3_cross(v3_cross(along, across), along);
        if (v3_len(r_hint) > 1e-5f && v3_len(n_hint) > 1e-5f) {
            Quat q_rest = basis_quat_xy(rest_along, r_hint);
            Quat q_now  = basis_quat_xy(along, n_hint);
            Quat target = q_norm(q_mul(q_now, q_mul(q_conj(q_rest), rest_wq[hbi])));
            retarget_set_world_quat(skel, topo, topo_cnt, hbi, target, local_pos, local_rot, world_rot, world_mat);
        }
    } else if (mbi >= 0) {
        Vec3 cur_dir = v3_sub(v3(world_mat[mbi].m[12], world_mat[mbi].m[13], world_mat[mbi].m[14]),
                              v3(world_mat[hbi].m[12], world_mat[hbi].m[13], world_mat[hbi].m[14]));
        if (v3_len(cur_dir) > 1e-5f) {
            Quat d = q_from_to(cur_dir, along);
            retarget_set_world_quat(skel, topo, topo_cnt, hbi, q_mul(d, world_rot[hbi]),
                                    local_pos, local_rot, world_rot, world_mat);
        }
    }

    if (v3_len(across) < 1e-5f) return;
    Vec3 palm = v3_norm(v3_cross(along, across));
    if (!is_left) palm = v3_scale(palm, -1.0f);

    static const char *fingers[5] = {"Thumb", "Index", "Middle", "Ring", "Pinky"};
    static const int fids[5][4] = {
        {1, 2, 3, 4}, {5, 6, 7, 8}, {9, 10, 11, 12}, {13, 14, 15, 16}, {17, 18, 19, 20}
    };
    for (int f = 0; f < 5; f++) {
        Vec3 par_dir = along;
        for (int k = 1; k <= 3; k++) {
            char fn[48], cn[48];
            snprintf(fn, sizeof(fn), "%sHand%s%d", side, fingers[f], k);
            snprintf(cn, sizeof(cn), "%sHand%s%d", side, fingers[f], k + 1);
            int fb = anim_match_bone(skel, fn);
            int cb = anim_match_bone(skel, cn);
            if (fb < 0 || cb < 0) break;
            Vec3 seg = v3_sub(kp[fids[f][k]], kp[fids[f][k - 1]]);
            if (v3_len(seg) < 1e-5f) break;
            Vec3 dir = v3_norm(seg);
            if (f != 0) dir = retarget_hinge_dir(dir, par_dir, palm, k == 1);
            Vec3 cur_seg = v3_sub(v3(world_mat[cb].m[12], world_mat[cb].m[13], world_mat[cb].m[14]),
                                  v3(world_mat[fb].m[12], world_mat[fb].m[13], world_mat[fb].m[14]));
            if (v3_len(cur_seg) > 1e-5f) {
                Quat d = q_from_to(cur_seg, dir);
                retarget_set_world_quat(skel, topo, topo_cnt, fb, q_mul(d, world_rot[fb]),
                                        local_pos, local_rot, world_rot, world_mat);
            }
            par_dir = dir;
        }
    }
}

static void retarget_aim_dir(const Skeleton *skel, const int *topo, int topo_cnt,
                             int bi, int child_bi, Vec3 target_dir, float weight,
                             const Vec3 *local_pos, Quat *local_rot,
                             Quat *world_rot, Mat4 *world_mat) {
    if (bi < 0 || child_bi < 0 || v3_len(target_dir) < 1e-6f) return;
    Vec3 cur = v3_sub(v3(world_mat[child_bi].m[12], world_mat[child_bi].m[13], world_mat[child_bi].m[14]),
                      v3(world_mat[bi].m[12], world_mat[bi].m[13], world_mat[bi].m[14]));
    if (v3_len(cur) < 1e-6f) return;
    Quat delta = q_from_to(cur, v3_norm(target_dir));
    if (weight < 1.0f) delta = anim_q_slerp(q_ident(), delta, weight);
    retarget_set_world_quat(skel, topo, topo_cnt, bi, q_mul(delta, world_rot[bi]),
                            local_pos, local_rot, world_rot, world_mat);
}

static void retarget_aim_limb(const Skeleton *skel, const int *topo, int topo_cnt,
                              int bi, int child_bi, Vec3 upper, Vec3 lower,
                              Vec3 rest_bend_dir,
                              const Vec3 *rest_wp, const Quat *rest_wq,
                              const Vec3 *local_pos, Quat *local_rot,
                              Quat *world_rot, Mat4 *world_mat) {
    if (bi < 0 || child_bi < 0 || v3_len(upper) < 1e-6f) return;
    Vec3 u = v3_norm(upper);
    retarget_aim_dir(skel, topo, topo_cnt, bi, child_bi, u, 1.0f,
                     local_pos, local_rot, world_rot, world_mat);
    if (v3_len(lower) < 1e-6f) return;
    Vec3 l = v3_norm(lower);
    Vec3 bend = v3_sub(l, v3_scale(u, v3_dot(l, u)));
    float bend_amt = v3_len(bend);
    if (bend_amt < 0.15f) return;

    Quat swing_local = local_rot[bi];
    Vec3 rest_axis = v3_sub(rest_wp[child_bi], rest_wp[bi]);
    if (v3_len(rest_axis) < 1e-6f) return;
    rest_axis = v3_norm(rest_axis);
    Vec3 rest_bend = v3_sub(rest_bend_dir, v3_scale(rest_axis, v3_dot(rest_bend_dir, rest_axis)));
    if (v3_len(rest_bend) < 1e-5f) return;

    Quat q_rest = basis_quat_xy(rest_axis, rest_bend);
    Quat q_now  = basis_quat_xy(u, v3_norm(bend));
    Quat wq = q_norm(q_mul(q_now, q_mul(q_conj(q_rest), rest_wq[bi])));
    retarget_set_world_quat(skel, topo, topo_cnt, bi, wq, local_pos, local_rot, world_rot, world_mat);
    Quat plane_local = local_rot[bi];

    float t = (bend_amt - 0.15f) / (0.45f - 0.15f);
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    float w = t * t * (3.0f - 2.0f * t);
    local_rot[bi] = anim_q_slerp(swing_local, plane_local, w);
    fk_update_sub(skel, topo, topo_cnt, local_pos, local_rot, world_rot, world_mat);
}

static void retarget_solve_mp_frame(const Skeleton *skel, const int *topo, int topo_cnt,
                                    const int *smpl_bone, const float *lm99, const float *vis33,
                                    Quat rest_hip_basis, Quat rest_chest_basis, Vec3 rest_fwd,
                                    const Vec3 *rest_wp, const Quat *rest_wq,
                                    const Vec3 *local_pos, Quat *local_rot,
                                    Quat *world_rot, Mat4 *world_mat) {
    Vec3 P[33];
    for (int i = 0; i < 33; i++) {
        P[i] = v3(lm99[i * 3 + 0], lm99[i * 3 + 1], lm99[i * 3 + 2]);
    }
    const int MP_NOSE = 0, MP_LEYE = 2, MP_REYE = 5, MP_LEAR = 7, MP_REAR = 8;
    const int MP_LSH = 11, MP_RSH = 12, MP_LEL = 13, MP_REL = 14, MP_LWR = 15, MP_RWR = 16;
    const int MP_LPK = 17, MP_RPK = 18, MP_LIX = 19, MP_RIX = 20;
    const int MP_LHP = 23, MP_RHP = 24, MP_LKN = 25, MP_RKN = 26, MP_LAN = 27, MP_RAN = 28;
    const int MP_LFT = 31, MP_RFT = 32;
    (void)MP_NOSE;

    #define MP_OK(a) (!vis33 || vis33[a] > 0.35f)
    Vec3 mid_hip = v3_scale(v3_add(P[MP_LHP], P[MP_RHP]), 0.5f);
    Vec3 mid_sh  = v3_scale(v3_add(P[MP_LSH], P[MP_RSH]), 0.5f);
    Vec3 up = v3_sub(mid_sh, mid_hip);
    if (v3_len(up) < 1e-4f) up = v3(0, 1, 0);

    Quat q_hip   = basis_quat_xy(v3_sub(P[MP_LHP], P[MP_RHP]), up);
    Quat q_chest = basis_quat_xy(v3_sub(P[MP_LSH], P[MP_RSH]), up);
    Quat d_hip   = q_norm(q_mul(q_hip, q_conj(rest_hip_basis)));
    Quat d_chest = q_norm(q_mul(q_chest, q_conj(rest_chest_basis)));

    Quat d_head = d_chest;
    if (MP_OK(MP_LEAR) && MP_OK(MP_REAR)) {
        Vec3 ear_x = v3_sub(P[MP_LEAR], P[MP_REAR]);
        Vec3 mid_eye = v3_scale(v3_add(P[MP_LEYE], P[MP_REYE]), 0.5f);
        Vec3 mid_ear = v3_scale(v3_add(P[MP_LEAR], P[MP_REAR]), 0.5f);
        Vec3 fwd = v3_sub(mid_eye, mid_ear);
        Vec3 head_y = v3_cross(fwd, ear_x);
        if (v3_len(ear_x) > 1e-4f && v3_len(head_y) > 1e-4f) {
            d_head = q_norm(q_mul(basis_quat_xy(ear_x, head_y), q_conj(rest_chest_basis)));
        }
    }

    /* smpl_bone indices: 0=Hips, 3=Spine, 6=Spine1, 9=Spine2, 12=Neck, 15=Head */
    int torso_ids[6] = {smpl_bone[0], smpl_bone[3], smpl_bone[6], smpl_bone[9], smpl_bone[12], smpl_bone[15]};
    Quat torso_deltas[6] = {
        d_hip,
        anim_q_slerp(d_hip, d_chest, 0.35f),
        anim_q_slerp(d_hip, d_chest, 0.70f),
        d_chest,
        anim_q_slerp(d_chest, d_head, 0.40f),
        d_head
    };
    for (int t = 0; t < 6; t++) {
        int bi = torso_ids[t];
        if (bi >= 0) {
            retarget_set_world_quat(skel, topo, topo_cnt, bi,
                                    q_norm(q_mul(torso_deltas[t], rest_wq[bi])),
                                    local_pos, local_rot, world_rot, world_mat);
        }
    }

    /* Limbs: Left (side=0) and Right (side=1) */
    for (int side = 0; side < 2; side++) {
        int sh = side ? MP_RSH : MP_LSH, el = side ? MP_REL : MP_LEL, wr = side ? MP_RWR : MP_LWR;
        int hp = side ? MP_RHP : MP_LHP, kn = side ? MP_RKN : MP_LKN, an = side ? MP_RAN : MP_LAN, ft = side ? MP_RFT : MP_LFT;
        int ix = side ? MP_RIX : MP_LIX, pk = side ? MP_RPK : MP_LPK;

        int b_arm = side ? smpl_bone[17] : smpl_bone[16];
        int b_fa  = side ? smpl_bone[19] : smpl_bone[18];
        int b_hd  = side ? smpl_bone[21] : smpl_bone[20];
        int b_ul  = side ? smpl_bone[2]  : smpl_bone[1];
        int b_lg  = side ? smpl_bone[5]  : smpl_bone[4];
        int b_ft  = side ? smpl_bone[8]  : smpl_bone[7];
        int b_tb  = side ? smpl_bone[11] : smpl_bone[10];

        if (MP_OK(sh) && MP_OK(el)) {
            retarget_aim_limb(skel, topo, topo_cnt, b_arm, b_fa,
                              v3_sub(P[el], P[sh]), v3_sub(P[wr], P[el]),
                              rest_fwd, rest_wp, rest_wq, local_pos, local_rot, world_rot, world_mat);
        }
        if (MP_OK(el) && MP_OK(wr)) {
            retarget_aim_dir(skel, topo, topo_cnt, b_fa, b_hd, v3_sub(P[wr], P[el]), 1.0f,
                             local_pos, local_rot, world_rot, world_mat);
        }
        if (MP_OK(wr) && MP_OK(ix) && MP_OK(pk) && b_hd >= 0) {
            Vec3 along = v3_sub(v3_scale(v3_add(P[ix], P[pk]), 0.5f), P[wr]);
            Vec3 across = v3_sub(P[ix], P[pk]);
            const char *sname = side ? "Right" : "Left";
            char n_idx[48], n_pky[48], n_mid[48];
            snprintf(n_idx, sizeof(n_idx), "%sHandIndex1", sname);
            snprintf(n_pky, sizeof(n_pky), "%sHandPinky1", sname);
            snprintf(n_mid, sizeof(n_mid), "%sHandMiddle1", sname);
            int ib = anim_match_bone(skel, n_idx);
            int pb = anim_match_bone(skel, n_pky);
            int mb = anim_match_bone(skel, n_mid);
            if (ib >= 0 && pb >= 0 && mb >= 0 && v3_len(along) > 1e-4f && v3_len(across) > 1e-4f) {
                Vec3 r_al = v3_sub(rest_wp[mb], rest_wp[b_hd]);
                Vec3 r_ac = v3_sub(rest_wp[ib], rest_wp[pb]);
                Vec3 r_h = v3_cross(v3_cross(r_al, r_ac), r_al);
                Vec3 n_h = v3_cross(v3_cross(along, across), along);
                if (v3_len(r_h) > 1e-5f && v3_len(n_h) > 1e-5f) {
                    Quat q_rest = basis_quat_xy(r_al, r_h);
                    Quat q_now  = basis_quat_xy(along, n_h);
                    Quat tgt = q_norm(q_mul(q_now, q_mul(q_conj(q_rest), rest_wq[b_hd])));
                    Quat blended = anim_q_slerp(world_rot[b_hd], tgt, 0.7f);
                    retarget_set_world_quat(skel, topo, topo_cnt, b_hd, blended,
                                            local_pos, local_rot, world_rot, world_mat);
                }
            } else if (mb >= 0) {
                retarget_aim_dir(skel, topo, topo_cnt, b_hd, mb, along, 0.7f,
                                 local_pos, local_rot, world_rot, world_mat);
            }
        }
        if (MP_OK(hp) && MP_OK(kn)) {
            retarget_aim_limb(skel, topo, topo_cnt, b_ul, b_lg,
                              v3_sub(P[kn], P[hp]), v3_sub(P[an], P[kn]),
                              v3_scale(rest_fwd, -1.0f), rest_wp, rest_wq, local_pos, local_rot, world_rot, world_mat);
        }
        if (MP_OK(kn) && MP_OK(an)) {
            retarget_aim_dir(skel, topo, topo_cnt, b_lg, b_ft, v3_sub(P[an], P[kn]), 1.0f,
                             local_pos, local_rot, world_rot, world_mat);
        }
        if (MP_OK(an) && MP_OK(ft)) {
            retarget_aim_dir(skel, topo, topo_cnt, b_ft, b_tb, v3_sub(P[ft], P[an]), 1.0f,
                             local_pos, local_rot, world_rot, world_mat);
        }
        (void)ix; (void)pk;
    }
    #undef MP_OK
}

static int cmp_float_asc(const void *a, const void *b) {
    float fa = *(const float *)a;
    float fb = *(const float *)b;
    return (fa > fb) - (fa < fb);
}

static RigGroundSample retarget_flat_floor_sample(const void *ctx, float wx, float wz) {
    (void)wx; (void)wz;
    const float *fy = (const float *)ctx;
    RigGroundSample s;
    s.y = fy ? *fy : 0.0f;
    s.normal = v3(0.0f, 1.0f, 0.0f);
    return s;
}

int anim_retarget_gvhmr_to_lib(const GvhmrResult *res, const Skeleton *skel,
                               float mesh_floor_y, const char *clip_name,
                               const char *save_path, AnimLibrary *out_lib) {
    if (!res || !skel || !out_lib || skel->count <= 0 || res->n_frames <= 0) return -1;
    if (res->is_mediapipe) {
        if (!res->mp_landmarks) return -1;
    } else {
        if (!res->global_orient || !res->body_pose || !res->transl) return -1;
    }

    static const int SMPL_PARENTS[22] = {
        -1, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9, 9, 12, 13, 14, 16, 17, 18, 19
    };
    static const char *SMPL_TO_MIXAMO[22] = {
        "Hips", "LeftUpLeg", "RightUpLeg", "Spine", "LeftLeg", "RightLeg",
        "Spine1", "LeftFoot", "RightFoot", "Spine2", "LeftToeBase", "RightToeBase",
        "Neck", "LeftShoulder", "RightShoulder", "Head",
        "LeftArm", "RightArm", "LeftForeArm", "RightForeArm", "LeftHand", "RightHand"
    };

    /* Topological parent-first bone order */
    int topo[MAX_BONES];
    int topo_cnt = 0;
    bool done[MAX_BONES] = {false};
    for (int pass = 0; pass < skel->count; pass++) {
        for (int i = 0; i < skel->count; i++) {
            if (done[i]) continue;
            int p = skel->bones[i].parent;
            if (p >= 0 && p < skel->count && !done[p]) continue;
            topo[topo_cnt++] = i;
            done[i] = true;
        }
    }

    Vec3 rest_lp[MAX_BONES];
    Quat rest_lr[MAX_BONES];
    Quat rest_wq[MAX_BONES];
    Mat4 rest_mat[MAX_BONES];
    Vec3 rest_wp[MAX_BONES];
    for (int i = 0; i < skel->count; i++) {
        rest_lp[i] = skel->bones[i].rest_pos;
        rest_lr[i] = skel->bones[i].rest_rot;
    }
    fk_update_sub(skel, topo, topo_cnt, rest_lp, rest_lr, rest_wq, rest_mat);
    for (int i = 0; i < skel->count; i++) {
        rest_wp[i] = v3(rest_mat[i].m[12], rest_mat[i].m[13], rest_mat[i].m[14]);
    }

    int smpl_bone[22];
    for (int j = 0; j < 22; j++) {
        smpl_bone[j] = anim_match_bone(skel, SMPL_TO_MIXAMO[j]);
    }
    int hips_bi = smpl_bone[0];

    /* Leg length for proportional root translation scaling */
    float char_leg = 0.0f;
    if (smpl_bone[1] >= 0 && smpl_bone[4] >= 0 && smpl_bone[7] >= 0) {
        char_leg = v3_len(v3_sub(rest_wp[smpl_bone[1]], rest_wp[smpl_bone[4]])) +
                   v3_len(v3_sub(rest_wp[smpl_bone[4]], rest_wp[smpl_bone[7]]));
    } else if (smpl_bone[2] >= 0 && smpl_bone[5] >= 0 && smpl_bone[8] >= 0) {
        char_leg = v3_len(v3_sub(rest_wp[smpl_bone[2]], rest_wp[smpl_bone[5]])) +
                   v3_len(v3_sub(rest_wp[smpl_bone[5]], rest_wp[smpl_bone[8]]));
    }
    if (char_leg < 0.05f) char_leg = 0.85f;
    float smpl_leg = (res->leg_length > 0.05f) ? res->leg_length : 0.85f;
    float t_scale = char_leg / smpl_leg;

    /* Foot ground clearance */
    static const char *foot_names[6] = {
        "LeftToe_End", "RightToe_End", "LeftToeBase", "RightToeBase", "LeftFoot", "RightFoot"
    };
    int foot_bi[6];
    float foot_clear[6];
    int foot_cnt = 0;
    for (int k = 0; k < 6; k++) {
        int fb = anim_match_bone(skel, foot_names[k]);
        if (fb >= 0) {
            bool dup = false;
            for (int e = 0; e < foot_cnt; e++) if (foot_bi[e] == fb) { dup = true; break; }
            if (!dup) {
                foot_bi[foot_cnt] = fb;
                foot_clear[foot_cnt] = rest_wp[fb].y - mesh_floor_y;
                foot_cnt++;
            }
        }
    }

    /* Frame-0 facing alignment (matches prompt2rig app.js lines 373-380) */
    Quat yaw_fix = q_ident();
    if (!res->is_mediapipe) {
        Vec3 f_world = q_rotate_vec(smpl_aa_to_quat(res->global_orient[0],
                                                    res->global_orient[1],
                                                    res->global_orient[2]),
                                    v3(0.0f, 0.0f, 1.0f));
        float target_yaw = 0.0f;
        if (res->has_incam_go0) {
            Vec3 fc = q_rotate_vec(smpl_aa_to_quat(res->incam_go0[0], res->incam_go0[1], res->incam_go0[2]),
                                   v3(0.0f, 0.0f, 1.0f));
            target_yaw = atan2f(fc.x, -fc.z);
        }
        yaw_fix = q_from_axis_angle(v3(0.0f, 1.0f, 0.0f),
                                    target_yaw - atan2f(f_world.x, f_world.z));
    }

    /* Precompute rest hip/chest basis for MediaPipe 3D Pose fallback */
    Quat rest_hip_basis = q_ident(), rest_chest_basis = q_ident();
    Vec3 rest_fwd = v3(0, 0, 1);
    if (smpl_bone[1] >= 0 && smpl_bone[2] >= 0 && smpl_bone[0] >= 0) {
        int ctop = (smpl_bone[12] >= 0) ? smpl_bone[12] : ((smpl_bone[9] >= 0) ? smpl_bone[9] : smpl_bone[3]);
        Vec3 up_r = (ctop >= 0) ? v3_sub(rest_wp[ctop], rest_wp[smpl_bone[0]]) : v3(0, 1, 0);
        rest_hip_basis = basis_quat_xy(v3_sub(rest_wp[smpl_bone[1]], rest_wp[smpl_bone[2]]), up_r);
        if (smpl_bone[16] >= 0 && smpl_bone[17] >= 0) {
            rest_chest_basis = basis_quat_xy(v3_sub(rest_wp[smpl_bone[16]], rest_wp[smpl_bone[17]]), up_r);
        } else {
            rest_chest_basis = rest_hip_basis;
        }
        rest_fwd = v3_norm(q_rotate_vec(rest_hip_basis, v3(0, 0, 1)));
    }

    int n = res->n_frames;
    float fps = (res->fps > 1.0f) ? res->fps : 30.0f;

    /* Collect unique animated bone indices */
    bool track_active[MAX_BONES] = {false};
    int track_bones[MAX_BONES];
    int track_cnt = 0;
    for (int i = 0; i < skel->count; i++) {
        for (int j = 0; j < 22; j++) {
            if (smpl_bone[j] == i) { track_active[i] = true; break; }
        }
        if (!track_active[i] && (res->hand_l.has_data || res->hand_r.has_data)) {
            if (strstr(skel->bones[i].name, "Hand") != NULL || anim_is_finger_bone(skel->bones[i].name)) {
                track_active[i] = true;
            }
        }
        if (track_active[i]) track_bones[track_cnt++] = i;
    }

    Quat *baked_q = (Quat *)malloc((size_t)n * (size_t)track_cnt * sizeof(Quat));
    Vec3 *hips_w_base = (Vec3 *)calloc((size_t)n, sizeof(Vec3));
    Mat4 *hips_par_inv = (Mat4 *)malloc((size_t)n * sizeof(Mat4));
    float *lows = (float *)malloc((size_t)n * sizeof(float));
    if (!baked_q || !hips_w_base || !hips_par_inv || !lows) {
        free(baked_q); free(hips_w_base); free(hips_par_inv); free(lows);
        return -1;
    }

    for (int f = 0; f < n; f++) {
        Vec3 cur_lp[MAX_BONES];
        Quat cur_lr[MAX_BONES];
        Quat cur_wq[MAX_BONES];
        Mat4 cur_mat[MAX_BONES];
        for (int i = 0; i < skel->count; i++) {
            cur_lp[i] = rest_lp[i];
            cur_lr[i] = rest_lr[i];
        }
        fk_update_sub(skel, topo, topo_cnt, cur_lp, cur_lr, cur_wq, cur_mat);

        Vec3 raw_d = v3(0, 0, 0);
        if (res->is_mediapipe) {
            const float *lm = res->mp_landmarks + f * 99;
            const float *vis = res->mp_vis ? (res->mp_vis + f * 33) : NULL;
            retarget_solve_mp_frame(skel, topo, topo_cnt, smpl_bone, lm, vis,
                                    rest_hip_basis, rest_chest_basis, rest_fwd,
                                    rest_wp, rest_wq, cur_lp, cur_lr, cur_wq, cur_mat);
            if (res->mp_root_d) {
                raw_d = v3(res->mp_root_d[f * 3 + 0], res->mp_root_d[f * 3 + 1], res->mp_root_d[f * 3 + 2]);
            }
        } else {
            const float *go = res->global_orient + f * 3;
            const float *bp = res->body_pose + f * 63;
            const float *tr = res->transl + f * 3;

            Quat G[22];
            G[0] = q_mul(yaw_fix, smpl_aa_to_quat(go[0], go[1], go[2]));
            for (int j = 1; j < 22; j++) {
                int k = (j - 1) * 3;
                G[j] = q_mul(G[SMPL_PARENTS[j]], smpl_aa_to_quat(bp[k], bp[k + 1], bp[k + 2]));
            }

            Quat target_wq[MAX_BONES];
            bool has_target[MAX_BONES] = {false};
            for (int j = 0; j < 22; j++) {
                int bi = smpl_bone[j];
                if (bi >= 0) {
                    target_wq[bi] = q_norm(q_mul(G[j], rest_wq[bi]));
                    has_target[bi] = true;
                }
            }

            /* Solve local rotations parent-first matching applySmplGlobal */
            for (int ti = 0; ti < topo_cnt; ti++) {
                int bi = topo[ti];
                int p = skel->bones[bi].parent;
                Quat par_wq = (p >= 0 && p < skel->count) ? cur_wq[p] : q_ident();
                if (has_target[bi]) {
                    cur_lr[bi] = q_norm(q_mul(q_conj(par_wq), target_wq[bi]));
                    cur_wq[bi] = target_wq[bi];
                } else {
                    cur_wq[bi] = q_norm(q_mul(par_wq, cur_lr[bi]));
                }
            }
            fk_update_sub(skel, topo, topo_cnt, cur_lp, cur_lr, cur_wq, cur_mat);
            raw_d = v3(tr[0] - res->transl[0], tr[1] - res->transl[1], tr[2] - res->transl[2]);
        }

        /* Optional finger tracking */
        if (res->hand_l.has_data && res->hand_l.valid[f]) {
            retarget_apply_hand_frame(skel, topo, topo_cnt, true, res->hand_l.kp + f * 63, yaw_fix,
                                      rest_wp, rest_wq, cur_lp, cur_lr, cur_wq, cur_mat);
        }
        if (res->hand_r.has_data && res->hand_r.valid[f]) {
            retarget_apply_hand_frame(skel, topo, topo_cnt, false, res->hand_r.kp + f * 63, yaw_fix,
                                      rest_wp, rest_wq, cur_lp, cur_lr, cur_wq, cur_mat);
        }

        /* Scaled world root displacement */
        Vec3 d = v3_scale(q_rotate_vec(yaw_fix, raw_d), t_scale);
        hips_par_inv[f] = m4_identity();
        if (hips_bi >= 0) {
            int hp = skel->bones[hips_bi].parent;
            Vec3 hips_w = v3_add(rest_wp[hips_bi], d);
            hips_w_base[f] = hips_w;
            if (hp >= 0 && hp < skel->count) {
                Mat4 inv_p;
                if (m4_inverse(cur_mat[hp], &inv_p)) {
                    hips_par_inv[f] = inv_p;
                    cur_lp[hips_bi] = m4_mul_point(inv_p, hips_w);
                }
            } else {
                cur_lp[hips_bi] = hips_w;
            }
            fk_update_sub(skel, topo, topo_cnt, cur_lp, cur_lr, cur_wq, cur_mat);
        }

        float lo = 1e9f;
        for (int k = 0; k < foot_cnt; k++) {
            float fy = cur_mat[foot_bi[k]].m[13] - foot_clear[k];
            if (fy < lo) lo = fy;
        }
        lows[f] = (foot_cnt > 0) ? lo : mesh_floor_y;

        for (int s = 0; s < track_cnt; s++) {
            baked_q[(size_t)f * (size_t)track_cnt + (size_t)s] = cur_lr[track_bones[s]];
        }
    }

    /* Grounding: 8th-percentile foot contact + floor clamp */
    float *sorted = (float *)malloc((size_t)n * sizeof(float));
    float ground_off = 0.0f;
    if (sorted && foot_cnt > 0) {
        memcpy(sorted, lows, (size_t)n * sizeof(float));
        qsort(sorted, (size_t)n, sizeof(float), cmp_float_asc);
        int p8 = (int)((float)n * 0.08f);
        if (p8 >= n) p8 = n - 1;
        ground_off = mesh_floor_y - sorted[p8];
    }
    free(sorted);

    int out_idx = out_lib->count;
    AnimClip *clip = anim_lib_add_empty(out_lib,
                                        (clip_name && clip_name[0]) ? clip_name : "Video_MoCap",
                                        save_path ? save_path : "");
    if (!clip) {
        free(baked_q); free(hips_w_base); free(hips_par_inv); free(lows);
        return -1;
    }

    for (int s = 0; s < track_cnt; s++) {
        int bi = track_bones[s];
        AnimTrack *tr = anim_clip_get_or_add_track(clip, skel->bones[bi].name);
        if (!tr) continue;
        tr->has_src_rest = false;
        tr->raw_local_delta = true;
        tr->rot_count = n;
        tr->rot_times = (float *)malloc((size_t)n * sizeof(float));
        tr->rot_vals = (Quat *)malloc((size_t)n * sizeof(Quat));
        for (int f = 0; f < n; f++) {
            tr->rot_times[f] = (float)f / fps;
            tr->rot_vals[f] = baked_q[(size_t)f * (size_t)track_cnt + (size_t)s];
        }

        if (bi == hips_bi) {
            tr->pos_count = n;
            tr->pos_times = (float *)malloc((size_t)n * sizeof(float));
            tr->pos_vals = (Vec3 *)malloc((size_t)n * sizeof(Vec3));
            int hp = skel->bones[hips_bi].parent;
            for (int f = 0; f < n; f++) {
                float lift = ground_off + fmaxf(0.0f, mesh_floor_y - (lows[f] + ground_off));
                Vec3 hips_w = v3(hips_w_base[f].x, hips_w_base[f].y + lift, hips_w_base[f].z);
                Vec3 hips_loc = (hp >= 0 && hp < skel->count) ? m4_mul_point(hips_par_inv[f], hips_w) : hips_w;
                tr->pos_times[f] = (float)f / fps;
                tr->pos_vals[f] = v3_sub(hips_loc, rest_lp[hips_bi]);
            }
        }
    }
    anim_clip_finalize(clip);

    /* Offline AAA Ground Foot IK polish pass against studio floor y = mesh_floor_y */
    BonePose *ik_pose = pose_create(skel);
    if (ik_pose && clip->track_count > 0) {
        int b2t[MAX_BONES];
        for (int bi = 0; bi < skel->count; bi++) b2t[bi] = -1;
        for (int ti = 0; ti < clip->track_count; ti++) {
            int bi = anim_match_bone(skel, clip->tracks[ti].bone_name);
            if (bi >= 0 && bi < skel->count) b2t[bi] = ti;
        }
        static const int LEG_SMPL_IDS[6] = { 1, 4, 7, 2, 5, 8 };
        for (int f = 0; f < n; f++) {
            float ft = (float)f / fps;
            anim_sample_clip_ex(clip, skel, 1.0f, ft, true, ik_pose);
            pose_solve_aaa_ground_ik(skel, ik_pose, m4_identity(), mesh_floor_y,
                                     (f == 0) ? 0.0f : (1.0f / fps),
                                     retarget_flat_floor_sample, &mesh_floor_y);
            if (hips_bi >= 0 && b2t[hips_bi] >= 0) {
                AnimTrack *htr = &clip->tracks[b2t[hips_bi]];
                if (htr->pos_count == n && htr->pos_vals) {
                    htr->pos_vals[f] = ik_pose->local_pos_delta[hips_bi];
                }
            }
            for (int k = 0; k < 6; k++) {
                int bi = smpl_bone[LEG_SMPL_IDS[k]];
                if (bi >= 0 && b2t[bi] >= 0) {
                    AnimTrack *ltr = &clip->tracks[b2t[bi]];
                    if (ltr->rot_count == n && ltr->rot_vals) {
                        ltr->rot_vals[f] = q_norm(q_mul(skel->bones[bi].rest_rot,
                                                        ik_pose->local_rot_delta[bi]));
                    }
                }
            }
        }
        pose_free(ik_pose);
        anim_clip_finalize(clip);
    }

    if (save_path && save_path[0]) {
        anim_save_ps2anim_file(clip, save_path);
    }

    free(baked_q);
    free(hips_w_base);
    free(hips_par_inv);
    free(lows);
    return out_idx;
}

bool anim_load_file(const char *filepath, AnimLibrary *out_lib) {
    if (!filepath || !filepath[0] || !out_lib) return false;
    int before = out_lib->count;

    if (has_ext_ci_anim(filepath, ".ps2anim")) {
        load_ps2anim_file(filepath, out_lib);
    } else if (has_ext_ci_anim(filepath, ".glb")) {
        model_load_glb_animations(filepath, out_lib);
    } else if (has_ext_ci_anim(filepath, ".fbx")) {
        model_load_fbx_animations(filepath, out_lib);
    } else {
        if (!model_load_glb_animations(filepath, out_lib)) {
            if (!model_load_fbx_animations(filepath, out_lib)) {
                load_ps2anim_file(filepath, out_lib);
            }
        }
    }
    return out_lib->count > before;
}
