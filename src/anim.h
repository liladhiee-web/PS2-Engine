#ifndef ANIM_H
#define ANIM_H

#include "math3d.h"
#include "rig.h"
#include <stdbool.h>

typedef struct {
    char  bone_name[48];
    Vec3  src_rest_pos;
    Quat  src_rest_rot;
    Vec3  src_rest_scale;
    bool  has_src_rest;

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

void anim_sample_clip(const AnimClip *clip, const Skeleton *skel, float norm_scale,
                      float time, BonePose *pose);

/* Built-in fighting game starter clips for SHAPE_FIGHTER */
void anim_build_fighter_clips(AnimLibrary *lib, const Skeleton *skel);

/* File loader (.glb, .fbx, .ps2anim) */
bool anim_load_file(const char *filepath, AnimLibrary *out_lib);

#endif
