#ifndef SKY_SHADOW_H
#define SKY_SHADOW_H

#include "math3d.h"
#include <stdbool.h>

#define SHADOW_MAP_SIZE 1024

typedef struct {
    float sun_elevation; /* degrees [5..85] */
    float sun_azimuth;   /* degrees [0..360] */
    float cloud_time;
    bool clouds_enabled;
    bool shadows_enabled;

    /* Computed lighting & atmosphere colors */
    Vec3 sun_dir;
    Vec3 zenith_color;
    Vec3 mid_sky_color;
    Vec3 horizon_color;
    Vec3 sun_color;
    Vec3 sky_ambient;
    Vec3 ground_bounce;

    /* OpenGL resources */
    unsigned int cloud_tex;
    unsigned int shadow_tex;
    unsigned int shadow_fbo;
    bool shadow_supported;
    Mat4 light_vp;
} SkySystem;

void sky_init(SkySystem *sky);
void sky_init_gl(SkySystem *sky);
void sky_free(SkySystem *sky);
void sky_update(SkySystem *sky, float dt);

void sky_draw_dome_and_clouds(const SkySystem *sky, Vec3 cam_pos);

/* Lighting & Shadow Map helpers */
void sky_setup_ambient_pass(const SkySystem *sky);
void sky_setup_sun_pass(const SkySystem *sky);

bool sky_shadow_begin(SkySystem *sky, Vec3 focus_target);
void sky_shadow_end(const SkySystem *sky);
void sky_shadow_bind_unit1(const SkySystem *sky, Mat4 cam_view);
void sky_shadow_unbind_unit1(const SkySystem *sky);

#endif
