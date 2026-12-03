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

void anim_sample_clip(const AnimClip *clip, const Skeleton *skel, float norm_scale,
                      float time, BonePose *pose) {
    if (!clip || !skel || !pose) return;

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

        if (tr->pos_count > 0 && tr->pos_times && tr->pos_vals) {
            float alpha = 0.0f;
            int idx = find_key_index(tr->pos_times, tr->pos_count, t, &alpha);
            Vec3 v_anim = (tr->pos_count == 1)
                ? tr->pos_vals[0]
                : v3_lerp(tr->pos_vals[idx], tr->pos_vals[idx + 1], alpha);
            Vec3 ref = tr->has_src_rest ? tr->src_rest_pos : b->rest_pos;
            Vec3 d = v3_sub(v_anim, ref);
            float tscale = nscale;
            if (tr->has_src_rest && fabsf(tr->src_rest_pos.y) > 5.0f && fabsf(b->rest_pos.y) > 0.05f && nscale == 1.0f) {
                tscale = fabsf(b->rest_pos.y / tr->src_rest_pos.y);
            }
            pose->local_pos_delta[bi] = v3_scale(d, tscale);
        }

        if (tr->rot_count > 0 && tr->rot_times && tr->rot_vals) {
            float alpha = 0.0f;
            int idx = find_key_index(tr->rot_times, tr->rot_count, t, &alpha);
            Quat q_anim = (tr->rot_count == 1)
                ? q_norm(tr->rot_vals[0])
                : anim_q_slerp(tr->rot_vals[idx], tr->rot_vals[idx + 1], alpha);

            if (tr->has_src_rest) {
                /* Delta in parent space applied around target bone rest_rot */
                Quat delta_parent = q_mul(q_anim, q_conj(tr->src_rest_rot));
                pose->local_rot_delta[bi] = q_norm(q_mul(q_conj(b->rest_rot),
                                                         q_mul(delta_parent, b->rest_rot)));
            } else {
                pose->local_rot_delta[bi] = q_norm(q_mul(q_conj(b->rest_rot), q_anim));
            }
        }
    }

    pose->dirty = true;
    pose_compute_matrices(skel, pose);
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
        }
    }
    if (cur_clip) anim_clip_finalize(cur_clip);
    fclose(fp);
    return added > 0;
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
