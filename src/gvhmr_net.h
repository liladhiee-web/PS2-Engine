#ifndef GVHMR_NET_H
#define GVHMR_NET_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool has_data;
    uint8_t *valid; /* [n] */
    float *kp;      /* [n * 63] 21 wrist-relative (x,y,z) keypoints per frame */
} GvhmrHandData;

typedef struct {
    int   target_obj_idx;
    char  clip_name[48];
    char  video_path[260];

    int   n_frames;
    float fps;
    float leg_length;
    bool  has_incam_go0;
    float incam_go0[3];

    /* GVHMR SMPL params (when is_mediapipe == false) */
    bool  is_mediapipe;
    float *global_orient; /* [n_frames * 3] */
    float *body_pose;     /* [n_frames * 63] */
    float *transl;        /* [n_frames * 3] */

    /* MediaPipe 3D World Landmarks (when is_mediapipe == true) */
    float *mp_landmarks;  /* [n_frames * 99] in three.js/engine axes (x, -y, -z) */
    float *mp_vis;        /* [n_frames * 33] */
    float *mp_root_d;     /* [n_frames * 3] scaled root offset */

    GvhmrHandData hand_l;
    GvhmrHandData hand_r;

    float elapsed_sec;
    char  device_name[64];
} GvhmrResult;

typedef struct {
    bool api_online;
    bool api_busy;
    bool smplx_ready;
    bool syncing;
    bool job_active;
    int  jobs_done;
    char api_url[256];
    char api_status[48];
    char gpu_name[64];
    char hands_mode[32];
    char status_line[128];
    char detail_line[160];
} GvhmrUiSnapshot;

typedef struct GvhmrClient GvhmrClient;

GvhmrClient *gvhmr_create(void);
void         gvhmr_destroy(GvhmrClient *c);

void gvhmr_refresh_status_async(GvhmrClient *c);
bool gvhmr_submit_video_async(GvhmrClient *c, int obj_idx, const char *video_path,
                              const char *clip_name, bool hands_enabled);

/* Non-blocking per-frame poll. If a job just finished, returns result (caller owns via gvhmr_result_free). */
bool gvhmr_poll(GvhmrClient *c, GvhmrUiSnapshot *out_ui, GvhmrResult **out_result,
                char *out_err, int out_err_cap);

void gvhmr_result_free(GvhmrResult *r);

/* Helper exposed for testing JSON parsing of GVHMR /process responses */
bool gvhmr_parse_response_json(const char *json_text, GvhmrResult *out,
                               char *err_buf, int err_cap);

#endif
