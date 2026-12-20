#ifndef ANIM_H
#define ANIM_H

#include "math3d.h"
#include "rig.h"
#include "gvhmr_net.h"
#include <stdbool.h>

typedef struct {
    char  bone_name[48];
    Vec3  src_rest_pos;
    Quat  src_rest_rot;
    Vec3  src_rest_scale;
    bool  has_src_rest;
    bool  raw_local_delta;

    int    pos_count;
    float *pos_times;
    Vec3  *pos_vals;

    int    rot_count;
    float *rot_times;
    Quat  *rot_vals;

    int    scale_count;
    float *scale_times;
    Vec3  *scale_vals;
} AnimTrack;

typedef struct {
    char       name[48];
    char       source_path[260];
    float      duration;
    AnimTrack *tracks;
    int        track_count;
    int        track_cap;
} AnimClip;

typedef struct {
    AnimClip *clips;
    int       count;
    int       cap;
} AnimLibrary;

typedef struct {
    int   clip_idx; /* -1 if inactive */
    bool  playing;
    bool  loop;
    bool  disable_hands;
    bool  disable_ground_ik;
    float time;
    float speed;
} AnimPlayer;

void anim_lib_init(AnimLibrary *lib);
void anim_lib_free(AnimLibrary *lib);
AnimClip *anim_lib_add_empty(AnimLibrary *lib, const char *name, const char *source_path);
AnimTrack *anim_clip_get_or_add_track(AnimClip *clip, const char *bone_name);
void anim_clip_finalize(AnimClip *clip);
void anim_clip_free(AnimClip *clip);

Quat anim_q_slerp(Quat a, Quat b, float t);
int  anim_match_bone(const Skeleton *skel, const char *anim_bone_name);

bool anim_is_finger_bone(const char *bone_name);
void anim_sample_clip_to_arrays(const AnimClip *clip, const Skeleton *skel, float norm_scale,
                                float time, bool enable_hands,
                                Vec3 out_pos[MAX_BONES], Quat out_rot[MAX_BONES],
                                Vec3 out_scale[MAX_BONES], bool out_touched[MAX_BONES]);
void anim_sample_clip(const AnimClip *clip, const Skeleton *skel, float norm_scale,
                      float time, BonePose *pose);
void anim_sample_clip_ex(const AnimClip *clip, const Skeleton *skel, float norm_scale,
                         float time, bool enable_hands, BonePose *pose);
void anim_clear_hand_pose(const Skeleton *skel, BonePose *pose);

/* Built-in fighting game starter clips for SHAPE_FIGHTER */
void anim_build_fighter_clips(AnimLibrary *lib, const Skeleton *skel);

/* File loader / saver (.glb, .fbx, .ps2anim) */
bool anim_load_file(const char *filepath, AnimLibrary *out_lib);
bool anim_save_ps2anim_file(const AnimClip *clip, const char *filepath);

/* Retarget GVHMR SMPL motion (+ optional hands) accurately onto a Mixamo / humanoid skeleton */
int anim_retarget_gvhmr_to_lib(const GvhmrResult *res, const Skeleton *skel,
                               float mesh_floor_y, const char *clip_name,
                               const char *save_path, AnimLibrary *out_lib);

#endif
