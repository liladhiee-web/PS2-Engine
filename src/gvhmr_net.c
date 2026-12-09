#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gvhmr_net.h"
#include "json_min.h"

#define DEFAULT_FIREBASE_RTDB_URL "https://buymepuri-default-rtdb.asia-southeast1.firebasedatabase.app/ps2_gvhmr.json"

struct GvhmrClient {
    CRITICAL_SECTION cs;
    HANDLE sync_thread;
    HANDLE job_thread;

    char firebase_url[512];
    char firebase_auth[256];
    char api_url_override[256];

    GvhmrUiSnapshot ui;

    bool job_finished;
    bool job_ok;
    char job_err[256];
    GvhmrResult *pending_res;
};

static void trim_ws(char *s) {
    if (!s) return;
    size_t len = strlen(s);
    while (len > 0 && (unsigned char)s[len - 1] <= ' ') s[--len] = '\0';
    char *p = s;
    while (*p && (unsigned char)*p <= ' ') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
}

static void load_optional_config(GvhmrClient *c) {
    snprintf(c->firebase_url, sizeof(c->firebase_url), "%s", DEFAULT_FIREBASE_RTDB_URL);
    c->firebase_auth[0] = '\0';
    c->api_url_override[0] = '\0';

    const char *env_auth = getenv("PS2_FIREBASE_AUTH");
    if (env_auth && env_auth[0]) {
        snprintf(c->firebase_auth, sizeof(c->firebase_auth), "%.255s", env_auth);
    }

    char cfg_paths[2][MAX_PATH + 32];
    snprintf(cfg_paths[0], sizeof(cfg_paths[0]), "gvhmr_config.ini");
    cfg_paths[1][0] = '\0';
    char exe_dir[MAX_PATH];
    if (GetModuleFileNameA(NULL, exe_dir, MAX_PATH) > 0) {
        char *sl = strrchr(exe_dir, '\\');
        if (sl) {
            *(sl + 1) = '\0';
            snprintf(cfg_paths[1], sizeof(cfg_paths[1]), "%sgvhmr_config.ini", exe_dir);
        }
    }

    for (int p = 0; p < 2; p++) {
        if (!cfg_paths[p][0]) continue;
        FILE *f = fopen(cfg_paths[p], "rb");
        if (!f) continue;
        char line[512];
        while (fgets(line, sizeof(line), f)) {
            trim_ws(line);
            if (!line[0] || line[0] == '#' || line[0] == ';') continue;
            char *eq = strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            char *k = line;
            char *v = eq + 1;
            trim_ws(k);
            trim_ws(v);
            if (_stricmp(k, "firebase_url") == 0 && v[0]) {
                snprintf(c->firebase_url, sizeof(c->firebase_url), "%.511s", v);
            } else if (_stricmp(k, "firebase_auth") == 0) {
                snprintf(c->firebase_auth, sizeof(c->firebase_auth), "%.255s", v);
            } else if (_stricmp(k, "api_url_override") == 0) {
                snprintf(c->api_url_override, sizeof(c->api_url_override), "%.255s", v);
            }
        }
        fclose(f);
        break;
    }
}

static void build_firebase_endpoint(const GvhmrClient *c, char *out, size_t cap) {
    if (c->firebase_auth[0]) {
        const char *sep = strchr(c->firebase_url, '?') ? "&" : "?";
        snprintf(out, cap, "%s%sauth=%s", c->firebase_url, sep, c->firebase_auth);
    } else {
        snprintf(out, cap, "%s", c->firebase_url);
    }
}

static bool winhttp_request(const char *full_url, const char *method,
                            const char *headers_utf8,
                            const void *body, DWORD body_len,
                            DWORD recv_timeout_ms,
                            int *out_status, char **out_body, size_t *out_len,
                            char *err_buf, int err_cap) {
    *out_status = 0;
    *out_body = NULL;
    if (out_len) *out_len = 0;

    int wlen = MultiByteToWideChar(CP_UTF8, 0, full_url, -1, NULL, 0);
    if (wlen <= 0) return false;
    wchar_t *wurl = (wchar_t *)malloc((size_t)wlen * sizeof(wchar_t));
    if (!wurl) return false;
    MultiByteToWideChar(CP_UTF8, 0, full_url, -1, wurl, wlen);

    URL_COMPONENTS uc;
    memset(&uc, 0, sizeof(uc));
    wchar_t host[256] = {0};
    wchar_t path[1024] = {0};
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 1024;

    if (!WinHttpCrackUrl(wurl, 0, 0, &uc)) {
        free(wurl);
        if (err_buf) snprintf(err_buf, (size_t)err_cap, "Invalid URL");
        return false;
    }
    free(wurl);
    if (!path[0]) wcscpy(path, L"/");

    HINTERNET hSess = WinHttpOpen(L"PS2-Engine-GVHMR/1.0",
                                  WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSess) {
        if (err_buf) snprintf(err_buf, (size_t)err_cap, "WinHttpOpen failed (%lu)", GetLastError());
        return false;
    }

    WinHttpSetTimeouts(hSess, 10000, 15000, 60000, (int)recv_timeout_ms);

    HINTERNET hConn = WinHttpConnect(hSess, host, uc.nPort, 0);
    if (!hConn) {
        if (err_buf) snprintf(err_buf, (size_t)err_cap, "Connect failed (%lu)", GetLastError());
        WinHttpCloseHandle(hSess);
        return false;
    }

    wchar_t wmethod[16] = L"GET";
    MultiByteToWideChar(CP_UTF8, 0, method ? method : "GET", -1, wmethod, 16);
    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hReq = WinHttpOpenRequest(hConn, wmethod, path, NULL,
                                        WINHTTP_NO_REFERER,
                                        WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hReq) {
        if (err_buf) snprintf(err_buf, (size_t)err_cap, "OpenRequest failed (%lu)", GetLastError());
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSess);
        return false;
    }

    wchar_t *whdr = NULL;
    DWORD whdr_len = 0;
    if (headers_utf8 && headers_utf8[0]) {
        int hl = MultiByteToWideChar(CP_UTF8, 0, headers_utf8, -1, NULL, 0);
        whdr = (wchar_t *)malloc((size_t)hl * sizeof(wchar_t));
        if (whdr) {
            MultiByteToWideChar(CP_UTF8, 0, headers_utf8, -1, whdr, hl);
            whdr_len = (DWORD)(hl - 1);
        }
    }

    BOOL ok = WinHttpSendRequest(hReq,
                                 whdr ? whdr : WINHTTP_NO_ADDITIONAL_HEADERS,
                                 whdr_len,
                                 (LPVOID)body, body_len, body_len, 0);
    free(whdr);

    if (ok) ok = WinHttpReceiveResponse(hReq, NULL);
    if (!ok) {
        if (err_buf) snprintf(err_buf, (size_t)err_cap, "HTTP error (%lu)", GetLastError());
        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSess);
        return false;
    }

    DWORD sc = 0, sc_sz = sizeof(sc);
    WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &sc, &sc_sz, WINHTTP_NO_HEADER_INDEX);
    *out_status = (int)sc;

    size_t cap = 4096, total = 0;
    char *buf = (char *)malloc(cap);
    if (buf) {
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
            if (total + (size_t)avail + 1 > cap) {
                while (total + (size_t)avail + 1 > cap) cap *= 2;
                char *nb = (char *)realloc(buf, cap);
                if (!nb) { free(buf); buf = NULL; break; }
                buf = nb;
            }
            DWORD read_b = 0;
            if (!WinHttpReadData(hReq, buf + total, avail, &read_b) || read_b == 0) break;
            total += (size_t)read_b;
        }
        if (buf) buf[total] = '\0';
    }

    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConn);
    WinHttpCloseHandle(hSess);

    *out_body = buf;
    if (out_len) *out_len = total;
    return buf != NULL;
}

static bool extract_float_array(const JsonVal *arr, int expected_count, float **out_ptr) {
    if (!arr || arr->type != J_ARR || arr->count < expected_count) return false;
    float *p = (float *)malloc((size_t)expected_count * sizeof(float));
    if (!p) return false;
    for (int i = 0; i < expected_count; i++) {
        p[i] = j_flt(j_at(arr, i), 0.0f);
    }
    *out_ptr = p;
    return true;
}

static void extract_hand_side(const JsonVal *hobj, int n, GvhmrHandData *out) {
    memset(out, 0, sizeof(*out));
    if (!hobj || hobj->type != J_OBJ || n <= 0) return;
    const JsonVal *v_arr = j_get(hobj, "valid");
    const JsonVal *k_arr = j_get(hobj, "kp");
    if (!v_arr || v_arr->type != J_ARR || v_arr->count < n) return;
    if (!k_arr || k_arr->type != J_ARR || k_arr->count < n * 63) return;

    out->valid = (uint8_t *)calloc((size_t)n, 1);
    out->kp = (float *)malloc((size_t)n * 63u * sizeof(float));
    if (!out->valid || !out->kp) {
        free(out->valid); free(out->kp);
        memset(out, 0, sizeof(*out));
        return;
    }
    for (int i = 0; i < n; i++) {
        const JsonVal *vi = j_at(v_arr, i);
        bool ok = (vi && ((vi->type == J_BOOL && vi->num != 0.0) || (vi->type == J_NUM && vi->num != 0.0)));
        out->valid[i] = ok ? 1 : 0;
    }
    for (int i = 0; i < n * 63; i++) {
        out->kp[i] = j_flt(j_at(k_arr, i), 0.0f);
    }
    out->has_data = true;
}

bool gvhmr_parse_response_json(const char *json_text, GvhmrResult *out,
                               char *err_buf, int err_cap) {
    if (!json_text || !out) return false;
    const char *cur = json_text;
    JsonVal root;
    if (!j_parse_val(&cur, &root, 0) || root.type != J_OBJ) {
        json_free(&root);
        if (err_buf) snprintf(err_buf, (size_t)err_cap, "Invalid JSON from GVHMR server");
        return false;
    }

    const char *det = j_str(j_get(&root, "detail"), NULL);
    if (det && det[0]) {
        if (err_buf) snprintf(err_buf, (size_t)err_cap, "Server: %.200s", det);
        json_free(&root);
        return false;
    }

    int n = j_int(j_get(&root, "n"), 0);
    float fps = j_flt(j_get(&root, "fps"), 30.0f);
    float leg_len = j_flt(j_get(&root, "leg_length"), 0.85f);
    if (n <= 0 || n > 10000) {
        if (err_buf) snprintf(err_buf, (size_t)err_cap, "Invalid frame count (%d)", n);
        json_free(&root);
        return false;
    }
    if (fps <= 1.0f) fps = 30.0f;
    if (leg_len <= 0.1f) leg_len = 0.85f;

    out->n_frames = n;
    out->fps = fps;
    out->leg_length = leg_len;
    out->elapsed_sec = j_flt(j_get(&root, "elapsed"), 0.0f);

    const char *dev = j_str(j_get(&root, "device"), "");
    if (dev[0]) snprintf(out->device_name, sizeof(out->device_name), "%.63s", dev);

    const char *mode_s = j_str(j_get(&root, "mode"), "gvhmr");
    out->is_mediapipe = (strcmp(mode_s, "mediapipe_3d") == 0) || (j_get(&root, "landmarks") != NULL);

    if (out->is_mediapipe) {
        bool ok = extract_float_array(j_get(&root, "landmarks"), n * 99, &out->mp_landmarks);
        if (ok && j_get(&root, "vis")) {
            extract_float_array(j_get(&root, "vis"), n * 33, &out->mp_vis);
        }
        if (ok && j_get(&root, "root_d")) {
            extract_float_array(j_get(&root, "root_d"), n * 3, &out->mp_root_d);
        }
        if (!ok) {
            if (err_buf) snprintf(err_buf, (size_t)err_cap, "Missing MediaPipe landmarks array");
            json_free(&root);
            return false;
        }
    } else {
        const JsonVal *incam = j_get(&root, "incam_global_orient0");
        if (incam && incam->type == J_ARR && incam->count >= 3) {
            out->has_incam_go0 = true;
            for (int k = 0; k < 3; k++) out->incam_go0[k] = j_flt(j_at(incam, k), 0.0f);
        }

        bool ok = extract_float_array(j_get(&root, "global_orient"), n * 3, &out->global_orient) &&
                  extract_float_array(j_get(&root, "body_pose"), n * 63, &out->body_pose) &&
                  extract_float_array(j_get(&root, "transl"), n * 3, &out->transl);
        if (!ok) {
            if (err_buf) snprintf(err_buf, (size_t)err_cap, "Missing global_orient / body_pose / transl arrays");
            json_free(&root);
            return false;
        }
    }

    const JsonVal *hands = j_get(&root, "hands");
    if (hands && hands->type == J_OBJ) {
        extract_hand_side(j_get(hands, "L"), n, &out->hand_l);
        extract_hand_side(j_get(hands, "R"), n, &out->hand_r);
    }

    json_free(&root);
    return true;
}

static bool sync_firebase_and_health(GvhmrClient *c, char *out_api_url, size_t api_cap) {
    char fb_ep[800];
    build_firebase_endpoint(c, fb_ep, sizeof(fb_ep));

    EnterCriticalSection(&c->cs);
    char override_url[256];
    snprintf(override_url, sizeof(override_url), "%s", c->api_url_override);
    LeaveCriticalSection(&c->cs);

    char api_url[256] = {0};
    char fb_status[48] = "unknown";
    char fb_gpu[64] = {0};
    char fb_hands[32] = "auto";
    char fb_err[160] = {0};
    bool fb_smplx = false;
    bool fb_busy = false;
    int fb_jobs = 0;
    bool online = false;

    if (override_url[0]) {
        snprintf(api_url, sizeof(api_url), "%s", override_url);
        snprintf(fb_status, sizeof(fb_status), "override");
    } else {
        int sc = 0;
        char *body = NULL;
        char err[160] = {0};
        if (!winhttp_request(fb_ep, "GET", NULL, NULL, 0, 12000, &sc, &body, NULL, err, sizeof(err))) {
            EnterCriticalSection(&c->cs);
            c->ui.api_online = false;
            snprintf(c->ui.api_status, sizeof(c->ui.api_status), "fb-net-err");
            snprintf(c->ui.status_line, sizeof(c->ui.status_line), "Firebase offline");
            snprintf(c->ui.detail_line, sizeof(c->ui.detail_line), "%.150s", err[0] ? err : "Network error");
            LeaveCriticalSection(&c->cs);
            free(body);
            return false;
        }
        if (sc == 401 || sc == 403) {
            EnterCriticalSection(&c->cs);
            c->ui.api_online = false;
            snprintf(c->ui.api_status, sizeof(c->ui.api_status), "fb-401");
            snprintf(c->ui.status_line, sizeof(c->ui.status_line), "Firebase Auth Required (401)");
            snprintf(c->ui.detail_line, sizeof(c->ui.detail_line), "Set RTDB rule or gvhmr_config.ini");
            LeaveCriticalSection(&c->cs);
            free(body);
            return false;
        }
        if (sc < 200 || sc >= 300 || !body) {
            EnterCriticalSection(&c->cs);
            c->ui.api_online = false;
            snprintf(c->ui.api_status, sizeof(c->ui.api_status), "fb-err");
            snprintf(c->ui.status_line, sizeof(c->ui.status_line), "Firebase HTTP %d", sc);
            LeaveCriticalSection(&c->cs);
            free(body);
            return false;
        }

        const char *cur = body;
        JsonVal root;
        if (j_parse_val(&cur, &root, 0) && root.type == J_OBJ) {
            snprintf(api_url, sizeof(api_url), "%.255s", j_str(j_get(&root, "api_url"), ""));
            snprintf(fb_status, sizeof(fb_status), "%.47s", j_str(j_get(&root, "status"), "offline"));
            snprintf(fb_gpu, sizeof(fb_gpu), "%.63s", j_str(j_get(&root, "gpu"), ""));
            snprintf(fb_hands, sizeof(fb_hands), "%.31s", j_str(j_get(&root, "hands_mode"), "auto"));
            snprintf(fb_err, sizeof(fb_err), "%.159s", j_str(j_get(&root, "last_error"), ""));
            fb_smplx = j_bool(j_get(&root, "smplx_ready"), false);
            fb_busy = j_bool(j_get(&root, "busy"), false);
            fb_jobs = j_int(j_get(&root, "jobs_done"), 0);
        } else {
            snprintf(fb_err, sizeof(fb_err), "Run Colab notebook to register URL");
        }
        json_free(&root);
        free(body);
    }

    /* Strip trailing slash from api_url */
    size_t ulen = strlen(api_url);
    while (ulen > 0 && api_url[ulen - 1] == '/') api_url[--ulen] = '\0';

    /* Ping Cloudflare Tunnel /health to confirm Colab tunnel is actually live */
    if (api_url[0] && _stricmp(fb_status, "offline") != 0) {
        char hurl[300];
        snprintf(hurl, sizeof(hurl), "%s/health", api_url);
        int hsc = 0;
        char *hbody = NULL;
        char herr[160] = {0};
        bool hreq_ok = winhttp_request(hurl, "GET", NULL, NULL, 0, 10000, &hsc, &hbody, NULL, herr, sizeof(herr));
        if (!hreq_ok || hsc == 530 || hsc == 502) {
            free(hbody);
            hbody = NULL;
            Sleep(1500);
            hreq_ok = winhttp_request(hurl, "GET", NULL, NULL, 0, 10000, &hsc, &hbody, NULL, herr, sizeof(herr));
        }
        if (hreq_ok && hsc >= 200 && hsc < 300 && hbody) {
            const char *cur = hbody;
            JsonVal hroot;
            if (j_parse_val(&cur, &hroot, 0) && hroot.type == J_OBJ) {
                bool h_ok = j_bool(j_get(&hroot, "ok"), false);
                const char *dev = j_str(j_get(&hroot, "device"), "");
                const char *hmd = j_str(j_get(&hroot, "hands_mode"), "");
                const char *h_err = j_str(j_get(&hroot, "error"), "");
                if (dev[0]) snprintf(fb_gpu, sizeof(fb_gpu), "%.63s", dev);
                if (hmd[0]) snprintf(fb_hands, sizeof(fb_hands), "%.31s", hmd);
                if (j_get(&hroot, "smplx_ready")) fb_smplx = j_bool(j_get(&hroot, "smplx_ready"), fb_smplx);
                if (h_err[0]) snprintf(fb_err, sizeof(fb_err), "%.159s", h_err);
                online = h_ok;
                if (!h_ok && strcmp(fb_status, "online") == 0) {
                    snprintf(fb_status, sizeof(fb_status), "loading");
                }
            }
            json_free(&hroot);
        } else {
            snprintf(fb_status, sizeof(fb_status), "tunnel-down");
            if (hsc == 530) {
                snprintf(fb_err, sizeof(fb_err), "Cloudflare 530: Start/Restart Colab Cell 4");
            } else if (herr[0]) {
                snprintf(fb_err, sizeof(fb_err), "%.159s", herr);
            }
        }
        free(hbody);
    }

    EnterCriticalSection(&c->cs);
    c->ui.api_online = online;
    c->ui.api_busy = fb_busy;
    c->ui.smplx_ready = fb_smplx;
    c->ui.jobs_done = fb_jobs;
    snprintf(c->ui.api_url, sizeof(c->ui.api_url), "%s", api_url);
    snprintf(c->ui.api_status, sizeof(c->ui.api_status), "%s", fb_status);
    snprintf(c->ui.gpu_name, sizeof(c->ui.gpu_name), "%s", fb_gpu);
    snprintf(c->ui.hands_mode, sizeof(c->ui.hands_mode), "%s", fb_hands);

    if (online) {
        snprintf(c->ui.status_line, sizeof(c->ui.status_line), "Colab: ONLINE (%s)",
                 fb_gpu[0] ? fb_gpu : "GPU");
        snprintf(c->ui.detail_line, sizeof(c->ui.detail_line), "Hands:%s | Jobs:%d | Tunnel OK",
                 fb_hands, fb_jobs);
    } else if (api_url[0]) {
        snprintf(c->ui.status_line, sizeof(c->ui.status_line), "Colab: %s", fb_status);
        snprintf(c->ui.detail_line, sizeof(c->ui.detail_line), "%.150s",
                 fb_err[0] ? fb_err : api_url);
    } else {
        snprintf(c->ui.status_line, sizeof(c->ui.status_line), "Colab: Not Connected");
        snprintf(c->ui.detail_line, sizeof(c->ui.detail_line), "Start Colab notebook -> Sync");
    }
    LeaveCriticalSection(&c->cs);

    if (out_api_url) snprintf(out_api_url, api_cap, "%s", api_url);
    return online;
}

static DWORD WINAPI sync_thread_proc(LPVOID param) {
    GvhmrClient *c = (GvhmrClient *)param;
    sync_firebase_and_health(c, NULL, 0);
    EnterCriticalSection(&c->cs);
    c->ui.syncing = false;
    LeaveCriticalSection(&c->cs);
    return 0;
}

typedef struct {
    GvhmrClient *c;
    int obj_idx;
    bool hands_enabled;
    char video_path[260];
    char clip_name[48];
} JobArgs;

static const char *basename_ptr(const char *p) {
    const char *a = strrchr(p, '\\');
    const char *b = strrchr(p, '/');
    const char *s = (a && b) ? ((a > b) ? a : b) : (a ? a : b);
    return s ? (s + 1) : p;
}

static DWORD WINAPI job_thread_proc(LPVOID param) {
    JobArgs *args = (JobArgs *)param;
    GvhmrClient *c = args->c;

    EnterCriticalSection(&c->cs);
    snprintf(c->ui.status_line, sizeof(c->ui.status_line), "Syncing Firebase Colab URL...");
    LeaveCriticalSection(&c->cs);

    char api_url[256] = {0};
    if (!sync_firebase_and_health(c, api_url, sizeof(api_url)) || !api_url[0]) {
        EnterCriticalSection(&c->cs);
        c->job_ok = false;
        snprintf(c->job_err, sizeof(c->job_err), "Colab GVHMR server unavailable (%.90s: %.110s)",
                 c->ui.status_line, c->ui.detail_line);
        c->job_finished = true;
        c->ui.job_active = false;
        LeaveCriticalSection(&c->cs);
        free(args);
        return 0;
    }

    FILE *vf = fopen(args->video_path, "rb");
    if (!vf) {
        EnterCriticalSection(&c->cs);
        c->job_ok = false;
        snprintf(c->job_err, sizeof(c->job_err), "Cannot open video file: %.180s", args->video_path);
        c->job_finished = true;
        c->ui.job_active = false;
        LeaveCriticalSection(&c->cs);
        free(args);
        return 0;
    }
    fseek(vf, 0, SEEK_END);
    long fsz = ftell(vf);
    fseek(vf, 0, SEEK_SET);
    if (fsz <= 0 || fsz > 64 * 1024 * 1024) {
        fclose(vf);
        EnterCriticalSection(&c->cs);
        c->job_ok = false;
        snprintf(c->job_err, sizeof(c->job_err), "Video size invalid or > 64 MB (%ld bytes)", fsz);
        c->job_finished = true;
        c->ui.job_active = false;
        LeaveCriticalSection(&c->cs);
        free(args);
        return 0;
    }
    uint8_t *vbytes = (uint8_t *)malloc((size_t)fsz);
    if (!vbytes || fread(vbytes, 1, (size_t)fsz, vf) != (size_t)fsz) {
        free(vbytes);
        fclose(vf);
        EnterCriticalSection(&c->cs);
        c->job_ok = false;
        snprintf(c->job_err, sizeof(c->job_err), "Failed to read video file");
        c->job_finished = true;
        c->ui.job_active = false;
        LeaveCriticalSection(&c->cs);
        free(args);
        return 0;
    }
    fclose(vf);

    const char *boundary = "----PS2EngineGVHMRBoundary7f4a9d";
    const char *vname = basename_ptr(args->video_path);
    char head_buf[512];
    int head_len = snprintf(head_buf, sizeof(head_buf),
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"video\"; filename=\"%s\"\r\n"
        "Content-Type: application/octet-stream\r\n\r\n",
        boundary, vname);
    char tail_buf[128];
    int tail_len = snprintf(tail_buf, sizeof(tail_buf), "\r\n--%s--\r\n", boundary);

    DWORD total_len = (DWORD)(head_len + fsz + tail_len);
    uint8_t *post_buf = (uint8_t *)malloc((size_t)total_len);
    if (!post_buf) {
        free(vbytes);
        EnterCriticalSection(&c->cs);
        c->job_ok = false;
        snprintf(c->job_err, sizeof(c->job_err), "Out of memory preparing upload");
        c->job_finished = true;
        c->ui.job_active = false;
        LeaveCriticalSection(&c->cs);
        free(args);
        return 0;
    }
    memcpy(post_buf, head_buf, (size_t)head_len);
    memcpy(post_buf + head_len, vbytes, (size_t)fsz);
    memcpy(post_buf + head_len + fsz, tail_buf, (size_t)tail_len);
    free(vbytes);

    EnterCriticalSection(&c->cs);
    snprintf(c->ui.status_line, sizeof(c->ui.status_line), "Uploading & running GVHMR...");
    snprintf(c->ui.detail_line, sizeof(c->ui.detail_line), "%.120s (%.1f MB)", vname, (double)fsz / (1024.0 * 1024.0));
    LeaveCriticalSection(&c->cs);

    char ep[340];
    snprintf(ep, sizeof(ep), "%s/process_upload?hands=%s",
             api_url, args->hands_enabled ? "auto" : "off");
    char hdr[160];
    snprintf(hdr, sizeof(hdr), "Content-Type: multipart/form-data; boundary=%s", boundary);

    int sc = 0;
    char *resp = NULL;
    char err[256] = {0};
    bool req_ok = winhttp_request(ep, "POST", hdr, post_buf, total_len, 300000, &sc, &resp, NULL, err, sizeof(err));
    free(post_buf);

    if (!req_ok || sc < 200 || sc >= 300 || !resp) {
        char srv_err[256] = {0};
        if (resp) {
            const char *cur = resp;
            JsonVal er;
            if (j_parse_val(&cur, &er, 0) && er.type == J_OBJ) {
                snprintf(srv_err, sizeof(srv_err), "%.200s", j_str(j_get(&er, "detail"), ""));
            }
            json_free(&er);
        }
        EnterCriticalSection(&c->cs);
        c->job_ok = false;
        snprintf(c->job_err, sizeof(c->job_err), "GVHMR failed (HTTP %d): %.180s",
                 sc, srv_err[0] ? srv_err : (err[0] ? err : "No response"));
        snprintf(c->ui.status_line, sizeof(c->ui.status_line), "GVHMR Error (HTTP %d)", sc);
        snprintf(c->ui.detail_line, sizeof(c->ui.detail_line), "%.150s", c->job_err);
        c->job_finished = true;
        c->ui.job_active = false;
        LeaveCriticalSection(&c->cs);
        free(resp);
        free(args);
        return 0;
    }

    GvhmrResult *res = (GvhmrResult *)calloc(1, sizeof(GvhmrResult));
    bool parsed = res && gvhmr_parse_response_json(resp, res, err, sizeof(err));
    free(resp);

    if (!parsed) {
        gvhmr_result_free(res);
        EnterCriticalSection(&c->cs);
        c->job_ok = false;
        snprintf(c->job_err, sizeof(c->job_err), "%.240s", err[0] ? err : "Failed to parse GVHMR output");
        snprintf(c->ui.status_line, sizeof(c->ui.status_line), "GVHMR Parse Error");
        snprintf(c->ui.detail_line, sizeof(c->ui.detail_line), "%.150s", c->job_err);
        c->job_finished = true;
        c->ui.job_active = false;
        LeaveCriticalSection(&c->cs);
        free(args);
        return 0;
    }

    res->target_obj_idx = args->obj_idx;
    snprintf(res->video_path, sizeof(res->video_path), "%.259s", args->video_path);
    snprintf(res->clip_name, sizeof(res->clip_name), "%.47s", args->clip_name);

    EnterCriticalSection(&c->cs);
    gvhmr_result_free(c->pending_res);
    c->pending_res = res;
    c->job_ok = true;
    c->job_err[0] = '\0';
    c->job_finished = true;
    c->ui.job_active = false;
    snprintf(c->ui.status_line, sizeof(c->ui.status_line), "Colab: ONLINE (%s)",
             c->ui.gpu_name[0] ? c->ui.gpu_name : "GPU");
    snprintf(c->ui.detail_line, sizeof(c->ui.detail_line), "Baked %d frames @ %.0ffps (%.1fs)",
             res->n_frames, res->fps, res->elapsed_sec);
    LeaveCriticalSection(&c->cs);

    free(args);
    return 0;
}

GvhmrClient *gvhmr_create(void) {
    GvhmrClient *c = (GvhmrClient *)calloc(1, sizeof(GvhmrClient));
    if (!c) return NULL;
    InitializeCriticalSection(&c->cs);
    load_optional_config(c);
    snprintf(c->ui.api_status, sizeof(c->ui.api_status), "checking");
    snprintf(c->ui.status_line, sizeof(c->ui.status_line), "Checking Firebase...");
    gvhmr_refresh_status_async(c);
    return c;
}

void gvhmr_destroy(GvhmrClient *c) {
    if (!c) return;
    if (c->sync_thread) {
        WaitForSingleObject(c->sync_thread, 2000);
        CloseHandle(c->sync_thread);
    }
    if (c->job_thread) {
        WaitForSingleObject(c->job_thread, 2000);
        CloseHandle(c->job_thread);
    }
    gvhmr_result_free(c->pending_res);
    DeleteCriticalSection(&c->cs);
    free(c);
}

void gvhmr_refresh_status_async(GvhmrClient *c) {
    if (!c) return;
    EnterCriticalSection(&c->cs);
    if (c->ui.syncing) {
        LeaveCriticalSection(&c->cs);
        return;
    }
    c->ui.syncing = true;
    snprintf(c->ui.status_line, sizeof(c->ui.status_line), "Syncing Firebase...");
    if (c->sync_thread) {
        CloseHandle(c->sync_thread);
        c->sync_thread = NULL;
    }
    c->sync_thread = CreateThread(NULL, 0, sync_thread_proc, c, 0, NULL);
    if (!c->sync_thread) c->ui.syncing = false;
    LeaveCriticalSection(&c->cs);
}

bool gvhmr_submit_video_async(GvhmrClient *c, int obj_idx, const char *video_path,
                              const char *clip_name, bool hands_enabled) {
    if (!c || !video_path || !video_path[0]) return false;
    EnterCriticalSection(&c->cs);
    if (c->ui.job_active) {
        LeaveCriticalSection(&c->cs);
        return false;
    }
    JobArgs *args = (JobArgs *)calloc(1, sizeof(JobArgs));
    if (!args) {
        LeaveCriticalSection(&c->cs);
        return false;
    }
    args->c = c;
    args->obj_idx = obj_idx;
    args->hands_enabled = hands_enabled;
    snprintf(args->video_path, sizeof(args->video_path), "%.259s", video_path);
    snprintf(args->clip_name, sizeof(args->clip_name), "%.47s",
             (clip_name && clip_name[0]) ? clip_name : "Video_MoCap");

    c->ui.job_active = true;
    c->job_finished = false;
    c->job_ok = false;
    c->job_err[0] = '\0';
    if (c->job_thread) {
        CloseHandle(c->job_thread);
        c->job_thread = NULL;
    }
    c->job_thread = CreateThread(NULL, 0, job_thread_proc, args, 0, NULL);
    if (!c->job_thread) {
        c->ui.job_active = false;
        free(args);
        LeaveCriticalSection(&c->cs);
        return false;
    }
    LeaveCriticalSection(&c->cs);
    return true;
}

bool gvhmr_poll(GvhmrClient *c, GvhmrUiSnapshot *out_ui, GvhmrResult **out_result,
                char *out_err, int out_err_cap) {
    if (!c) return false;
    bool finished_now = false;
    if (out_result) *out_result = NULL;
    if (out_err && out_err_cap > 0) out_err[0] = '\0';

    EnterCriticalSection(&c->cs);
    if (out_ui) *out_ui = c->ui;
    if (c->job_finished) {
        finished_now = true;
        c->job_finished = false;
        if (c->job_ok && c->pending_res) {
            if (out_result) {
                *out_result = c->pending_res;
                c->pending_res = NULL;
            }
        } else if (out_err && out_err_cap > 0) {
            snprintf(out_err, (size_t)out_err_cap, "%s", c->job_err);
        }
    }
    LeaveCriticalSection(&c->cs);
    return finished_now;
}

void gvhmr_result_free(GvhmrResult *r) {
    if (!r) return;
    free(r->global_orient);
    free(r->body_pose);
    free(r->transl);
    free(r->mp_landmarks);
    free(r->mp_vis);
    free(r->mp_root_d);
    free(r->hand_l.valid);
    free(r->hand_l.kp);
    free(r->hand_r.valid);
    free(r->hand_r.kp);
    free(r);
}
