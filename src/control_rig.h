#ifndef CONTROL_RIG_H
#define CONTROL_RIG_H

#include "math3d.h"
#include "rig.h"
#include <stdbool.h>

#define MAX_CRIG_IK 8

typedef enum {
    CRIG_SPACE_LOCAL = 0,
    CRIG_SPACE_COMPONENT = 1,
    CRIG_SPACE_WORLD = 2
} CRigSpace;

typedef enum {
    CRIG_ORDER_AFTER_GROUND_IK = 0,
    CRIG_ORDER_BEFORE_GROUND_IK = 1
} CRigEvalOrder;

typedef struct {
    bool      active;
    bool      has_rot;
    bool      rot_additive;
    CRigSpace rot_space;
    Quat      rot_value;

    bool      has_pos;
    bool      pos_additive;
    CRigSpace pos_space;
    Vec3      pos_value;

    bool      has_scale;
    Vec3      scale_value;

    float     weight; /* [0..1] blend over evaluated animation pose */
} CRigBoneControl;

typedef struct {
    bool      enabled;
    char      name[32];
    int       root_bone;
    int       mid_bone;
    int       eff_bone;
    Vec3      target_pos;
    Quat      target_rot;
    bool      use_target_rot;
    Vec3      pole_vector;
    bool      has_pole;
    CRigSpace space;
    float     weight;          /* [0..1] */
    float     soft_limit;      /* default 0.996f */
    int       scene_target_obj;/* optional SceneObject index (-1 if none) */
} CRigTwoBoneIK;

typedef struct {
    bool            enabled;
    CRigEvalOrder   eval_order;
    CRigBoneControl bones[MAX_BONES];
    CRigTwoBoneIK   ik[MAX_CRIG_IK];
    int             ik_count;
} ControlRig;

/* Lifecycle */
ControlRig *control_rig_create(void);
ControlRig *control_rig_clone(const ControlRig *src);
void        control_rig_free(ControlRig *cr);
void        control_rig_reset_all(ControlRig *cr);
void        control_rig_reset_bone(ControlRig *cr, int bone_idx);

/* Cross-rig Bone Lookup & Transform Inspection */
int  control_rig_find_bone(const Skeleton *skel, const char *name);
bool control_rig_get_bone_transform(const Skeleton *skel, const BonePose *pose,
                                    Mat4 obj_world, int bone_idx, CRigSpace space,
                                    Vec3 *out_pos, Quat *out_rot, Vec3 *out_scale);

/* Bone Transform Controls */
void control_rig_set_bone_rotation(ControlRig *cr, const Skeleton *skel, int bone_idx,
                                   CRigSpace space, bool additive, Quat q, float weight);
void control_rig_set_bone_position(ControlRig *cr, const Skeleton *skel, int bone_idx,
                                   CRigSpace space, bool additive, Vec3 pos, float weight);
void control_rig_set_bone_scale(ControlRig *cr, const Skeleton *skel, int bone_idx,
                                Vec3 scale, float weight);
void control_rig_set_bone_transform(ControlRig *cr, const Skeleton *skel, int bone_idx,
                                    CRigSpace space, Vec3 pos, Quat rot, Vec3 scale, float weight);

/* Two-Bone IK Controls */
int  control_rig_add_ik_chain(ControlRig *cr, const Skeleton *skel, const char *name,
                              int root_bone, int mid_bone, int eff_bone);
int  control_rig_add_ik(ControlRig *cr, const Skeleton *skel, const char *name,
                        const char *eff_bone_name);
bool control_rig_remove_ik(ControlRig *cr, int ik_idx);
void control_rig_set_ik_target(ControlRig *cr, int ik_idx, CRigSpace space,
                               Vec3 target_pos, const Quat *opt_target_rot,
                               Vec3 pole_vector, bool has_pole, float weight);
void control_rig_set_ik_enabled(ControlRig *cr, int ik_idx, bool enabled);

/* Procedural Evaluation + Analytical Two-Bone IK Solver */
void pose_solve_two_bone_ik_ex(const Skeleton *skel, BonePose *pose, Mat4 obj_world,
                               int root_bone, int mid_bone, int eff_bone,
                               CRigSpace space, Vec3 target_pos,
                               const Quat *opt_target_rot,
                               Vec3 pole_vector, bool has_pole,
                               float weight, float soft_limit);
void control_rig_evaluate(const ControlRig *cr, const Skeleton *skel,
                          BonePose *pose, Mat4 obj_world);

#endif
