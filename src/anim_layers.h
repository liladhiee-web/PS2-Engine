#ifndef ANIM_LAYERS_H
#define ANIM_LAYERS_H

#include "anim.h"
#include "rig.h"
#include <stdbool.h>

#define MAX_ANIM_LAYERS 8

typedef enum {
    BONE_MASK_FULL_BODY = 0,
    BONE_MASK_UPPER_BODY,
    BONE_MASK_LOWER_BODY,
    BONE_MASK_LEFT_ARM,
    BONE_MASK_RIGHT_ARM,
    BONE_MASK_SPINE,
    BONE_MASK_HEAD,
    BONE_MASK_CUSTOM,
    BONE_MASK_PRESET_COUNT
} BoneMaskPreset;

typedef struct {
    BoneMaskPreset preset;
    float          weights[MAX_BONES];
} BoneMask;

typedef struct {
    char     name[48];
    int      clip_idx;     /* index into Mesh.anims.clips, -1 if unassigned */
    float    time;
    float    speed;
    bool     playing;
    bool     loop;
    bool     enabled;
    bool     enable_hands;
    float    weight;       /* layer master blend weight [0..1] */
    BoneMask mask;
} AnimLayer;

typedef struct {
    AnimLayer layers[MAX_ANIM_LAYERS];
    int       count;
} AnimLayerStack;

/* Bone Mask API */
const char *bone_mask_preset_name(BoneMaskPreset preset);
void bone_mask_clear(BoneMask *mask);
void bone_mask_fill(BoneMask *mask, const Skeleton *skel, float weight);
void bone_mask_set_bone(BoneMask *mask, const Skeleton *skel, int bone_idx,
                        float weight, bool include_children);
void bone_mask_set_by_name(BoneMask *mask, const Skeleton *skel, const char *bone_name,
                           float weight, bool include_children);
void bone_mask_set_preset(BoneMask *mask, const Skeleton *skel, BoneMaskPreset preset);

/* Animation Layer Stack Lifecycle */
AnimLayerStack *anim_layer_stack_create(void);
AnimLayerStack *anim_layer_stack_clone(const AnimLayerStack *src);
void            anim_layer_stack_free(AnimLayerStack *stack);
void            anim_layer_stack_clear(AnimLayerStack *stack);

/* Runtime Layer Controls */
int  anim_layer_add(AnimLayerStack *stack, const Skeleton *skel, const char *name);
bool anim_layer_remove(AnimLayerStack *stack, int layer_idx);
void anim_layer_set_clip(AnimLayerStack *stack, int layer_idx, int clip_idx);
void anim_layer_set_mask(AnimLayerStack *stack, int layer_idx, const BoneMask *mask);
void anim_layer_set_mask_preset(AnimLayerStack *stack, int layer_idx,
                                const Skeleton *skel, BoneMaskPreset preset);
void anim_layer_set_bone_weight(AnimLayerStack *stack, int layer_idx,
                                const Skeleton *skel, int bone_idx,
                                float weight, bool include_children);
void anim_layer_set_weight(AnimLayerStack *stack, int layer_idx, float weight);
void anim_layer_set_enabled(AnimLayerStack *stack, int layer_idx, bool enabled);
void anim_layer_set_playing(AnimLayerStack *stack, int layer_idx, bool playing, bool loop);
void anim_layer_set_time(AnimLayerStack *stack, int layer_idx, float time);
void anim_layer_set_speed(AnimLayerStack *stack, int layer_idx, float speed);

/* Frame Advance + Evaluation (zero heap allocations during evaluation) */
bool anim_layers_any_playing(const AnimLayerStack *stack);
void anim_layers_advance(AnimLayerStack *stack, const AnimLibrary *lib, float dt);
void anim_layers_evaluate(const AnimLibrary *lib, const Skeleton *skel, float norm_scale,
                          const AnimPlayer *base, AnimLayerStack *stack, BonePose *out_pose);

#endif
