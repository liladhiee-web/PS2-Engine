#ifndef RIG_H
#define RIG_H

#include "math3d.h"
#include <stdint.h>
#include <stdbool.h>

#define MAX_BONES 128

typedef struct {
    float x, y, z, w;
} Quat;

typedef struct {
    char name[48];
    int parent; /* -1 if root */
    Vec3 rest_pos;
    Quat rest_rot;
    Vec3 rest_scale;
    Mat4 inv_bind;
} Bone;

typedef struct {
    Bone bones[MAX_BONES];
    int count;
} Skeleton;

typedef struct {
    uint16_t j[4];
    float w[4];
} SkinVert;

typedef struct {
    Vec3 local_pos_delta[MAX_BONES]; /* offset from rest_pos (for root move) */
    Quat local_rot_delta[MAX_BONES]; /* multiplied after rest_rot */
    Vec3 local_scale[MAX_BONES];     /* multiplier on rest_scale (default 1,1,1) */
    int  ik_target_obj[MAX_BONES];   /* -1 if none, else SceneObject index */
    int  ik_chain_len[MAX_BONES];    /* per-pin IK chain length */
    Mat4 bone_model[MAX_BONES];      /* object-space pose transform of each bone */
    Mat4 skin_mats[MAX_BONES];       /* bone_model * inv_bind */
    bool dirty;
    unsigned int skin_vbo;
    float *skin_buf;
    int skin_vert_count;

    /* AAA Ground Foot IK temporal state */
    float ik_smooth_pelvis;
    float ik_smooth_foot_y[2];
    Vec3  ik_lock_pos[2];
    Vec3  ik_prev_anim_foot[2];
    float ik_lock_weight[2];
    bool  ik_state_valid;
} BonePose;

typedef struct {
    float y;
    Vec3  normal;
} RigGroundSample;

typedef RigGroundSample (*RigGroundSampleFn)(const void *ctx, float world_x, float world_z);

Quat q_ident(void);
Quat q_norm(Quat q);
Quat q_conj(Quat q);
Quat q_mul(Quat a, Quat b);
Vec3 q_rotate_vec(Quat q, Vec3 v);
Mat4 q_to_mat4(Quat q);
Quat q_from_mat4(Mat4 m);
Quat q_from_to(Vec3 from, Vec3 to);
Quat q_from_axis_angle(Vec3 axis, float rad);
Quat q_from_euler_deg(Vec3 deg);

BonePose *pose_create(const Skeleton *skel);
BonePose *pose_clone(const BonePose *src);
void      pose_free(BonePose *pose);
void      pose_reset(BonePose *pose);
void      pose_compute_matrices(const Skeleton *skel, BonePose *pose);

/* 3D CCD Inverse Kinematics solver */
void pose_solve_ik(const Skeleton *skel, BonePose *pose, Mat4 obj_world,
                   int eff_bone, Vec3 target_world, int chain_len);

/* AAA Runtime Ground Foot IK: pelvis drop, foot lock, 2-bone analytical leg IK, slope alignment */
void pose_solve_aaa_ground_ik(const Skeleton *skel, BonePose *pose, Mat4 obj_world,
                              float mesh_floor_y, float dt,
                              RigGroundSampleFn sample_fn, const void *ground_ctx);

/* Linear blend skinning into per-instance VBO/buffer */
struct Mesh;
void rig_deform_mesh(const struct Mesh *m, BonePose *pose);
void rig_draw_skinned_mesh(const struct Mesh *m, BonePose *pose,
                           bool wireframe, const float tint[3]);

/* Bone visualization & picking */
void rig_draw_bones(const Skeleton *skel, const BonePose *pose, Mat4 obj_world,
                    int selected_bone, int hover_bone, int ik_chain_len);
void rig_draw_bones_masked(const Skeleton *skel, const BonePose *pose, Mat4 obj_world,
                           int selected_bone, int hover_bone, int ik_chain_len,
                           const float *opt_mask_weights);
void rig_draw_ik_tether(Vec3 bone_wpos, Vec3 target_wpos);
int  rig_pick_bone(const Skeleton *skel, const BonePose *pose, Mat4 obj_world,
                   float mx, float my, float vp_x, float vp_y, float vp_w, float vp_h,
                   Mat4 view, Mat4 proj);

#endif
