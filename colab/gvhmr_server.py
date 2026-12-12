"""PS2-Engine GVHMR Motion Recovery API for Google Colab + Cloudflare Tunnel + Firebase RTDB.

Technology adapted from Prompt2Rig (Apache-2.0):
  - Batched YOLO FastSingleDetector + decoded frame cache
  - GVHMR human-motion-recovery + Motion2MixamoRig 2D L/R stabilizer
  - SMPL-X -> SMPL leg_length regression for exact Mixamo root translation scale
  - Optional MediaPipe Hand Landmarker / WiLoR wrist-relative 3D hand tracking
  - FastAPI endpoints: GET /health, POST /process_upload, POST /process
  - Free Cloudflare Quick Tunnel (trycloudflare.com) + Firebase RTDB live status sync
"""

from __future__ import annotations

import atexit
import hashlib
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import threading
import time
import traceback
import urllib.error
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
import torch
from fastapi import FastAPI, File, HTTPException, Query, UploadFile
from fastapi.middleware.cors import CORSMiddleware
from pydantic import BaseModel

ROOT = Path(os.environ.get("PS2_GVHMR_ROOT", "/content/ps2_gvhmr")).resolve()
ROOT.mkdir(parents=True, exist_ok=True)
WEIGHTS = Path(os.environ.setdefault("GVHMR_CHECKPOINTS", str(ROOT / "weights")))
BODY_MODELS = Path(os.environ.setdefault("GVHMR_BODY_MODELS", str(ROOT / "body_models")))
CACHE = ROOT / "cache"
CACHE.mkdir(parents=True, exist_ok=True)

SMPLX_PATH = BODY_MODELS / "smplx" / "SMPLX_NEUTRAL.npz"
DETECTOR = os.environ.get("HQ_DETECTOR", "fast")
TRACKER = os.environ.get("HQ_TRACKER", "bytetrack.yaml")
POSE2D = os.environ.get("HQ_POSE2D", "vitpose")
POSE_FLIP = os.environ.get("HQ_POSE_FLIP", "0") == "1"
HANDS_PREF = os.environ.get("HQ_HANDS", "auto").lower()

FIREBASE_RTDB_URL = os.environ.get(
    "PS2_FIREBASE_RTDB_URL",
    "https://buymepuri-default-rtdb.asia-southeast1.firebasedatabase.app/ps2_gvhmr.json",
)
FIREBASE_DB_AUTH = os.environ.get("PS2_FIREBASE_AUTH", "").strip()
PORT = int(os.environ.get("GVHMR_PORT", "5178"))

app = FastAPI(title="PS2-Engine GVHMR API")
app.add_middleware(
    CORSMiddleware,
    allow_origins=["*"],
    allow_methods=["*"],
    allow_headers=["*"],
)

GPU = ThreadPoolExecutor(max_workers=1, thread_name_prefix="gpu")
HANDS_EXEC = ThreadPoolExecutor(max_workers=1, thread_name_prefix="hands")

state: dict = {
    "pipe": None,
    "backend": "loading",
    "error": None,
    "device": torch.cuda.get_device_name(0) if torch.cuda.is_available() else "cpu",
    "api_url": "",
    "status": "loading",
    "busy": False,
    "jobs_done": 0,
    "last_job_sec": 0.0,
    "hands_mode": "off",
}
_BODY: dict = {}
_HAND_PIPE: dict = {}
FRAME_CACHE: dict[str, list] = {}


def log(msg: str) -> None:
    print(f"[ps2-gvhmr {time.strftime('%H:%M:%S')}] {msg}", flush=True)


def firebase_patch(payload: dict) -> bool:
    url = FIREBASE_RTDB_URL
    if FIREBASE_DB_AUTH:
        sep = "&" if "?" in url else "?"
        url = f"{url}{sep}auth={FIREBASE_DB_AUTH}"
    data = json.dumps(payload).encode("utf-8")
    req = urllib.request.Request(
        url,
        data=data,
        method="PATCH",
        headers={"Content-Type": "application/json"},
    )
    try:
        with urllib.request.urlopen(req, timeout=10) as resp:
            return 200 <= resp.status < 300
    except urllib.error.HTTPError as e:
        if e.code in (401, 403):
            log(
                f"FIREBASE AUTH ERROR ({e.code}): Open RTDB rules for /ps2_gvhmr or set PS2_FIREBASE_AUTH!"
            )
        else:
            log(f"Firebase HTTP error {e.code}: {e.reason}")
        return False
    except Exception as e:  # noqa: BLE001
        log(f"Firebase update error: {e}")
        return False


def publish_firebase_state(status: str | None = None) -> None:
    if status is not None:
        state["status"] = status
    payload = {
        "api_url": state["api_url"],
        "status": state["status"],
        "model": state["backend"].upper(),
        "gpu": state["device"],
        "smplx_ready": SMPLX_PATH.exists(),
        "hands_mode": state["hands_mode"],
        "busy": bool(state["busy"]),
        "jobs_done": int(state["jobs_done"]),
        "last_job_sec": round(float(state["last_job_sec"]), 2),
        "last_error": str(state["error"] or ""),
        "updated_at": int(time.time()),
    }
    firebase_patch(payload)


def fast_read_video_np(video_path, start_frame=0, end_frame=-1, scale=1.0):
    import cv2

    frames = FRAME_CACHE.get(str(Path(video_path).resolve()))
    if frames is None:
        cap = cv2.VideoCapture(str(video_path))
        frames = []
        while True:
            ok, img = cap.read()
            if not ok:
                break
            frames.append(img)
        cap.release()
    frames = frames[start_frame : (None if end_frame == -1 else end_frame)]
    if scale != 1.0:
        h, w = frames[0].shape[:2]
        size = (int(w * scale), int(h * scale))
        frames = [cv2.resize(f, size, interpolation=cv2.INTER_CUBIC) for f in frames]
    return np.ascontiguousarray(np.stack(frames)[..., ::-1])


class FastSingleDetector:
    """Batched YOLO person detector keeping the largest subject per frame (~5x faster)."""

    _inst = None

    @classmethod
    def get(cls):
        cls._inst = cls._inst or cls()
        return cls._inst

    def __init__(self, ckpt: Path = WEIGHTS / "yolo11m.pt", batch: int = 32):
        from ultralytics import YOLO
        from ultralytics.utils.downloads import attempt_download_asset

        ckpt.parent.mkdir(parents=True, exist_ok=True)
        self.yolo, self.batch = YOLO(attempt_download_asset(str(ckpt))), batch

    def get_one_track(self, video_path) -> torch.Tensor:
        import cv2
        from gvhmr.utils.net_utils import moving_average_smooth

        cap = cv2.VideoCapture(str(video_path))
        frames = []
        while True:
            ok, img = cap.read()
            if not ok:
                break
            frames.append(img)
        cap.release()
        if not frames:
            raise RuntimeError("video contains zero readable frames")
        FRAME_CACHE.clear()
        FRAME_CACHE[str(Path(video_path).resolve())] = frames
        boxes = np.zeros((len(frames), 4), np.float32)
        found = np.zeros(len(frames), bool)
        for i in range(0, len(frames), self.batch):
            chunk = frames[i : i + self.batch]
            pad = [chunk[-1]] * (self.batch - len(chunk))
            results = self.yolo.predict(
                chunk + pad, classes=[0], conf=0.3, half=torch.cuda.is_available(), device=0 if torch.cuda.is_available() else "cpu", verbose=False
            )[: len(chunk)]
            for j, r in enumerate(results):
                if len(r.boxes):
                    xyxy = r.boxes.xyxy.cpu().numpy()
                    area = (xyxy[:, 2] - xyxy[:, 0]) * (xyxy[:, 3] - xyxy[:, 1])
                    boxes[i + j], found[i + j] = xyxy[area.argmax()], True
        if not found.any():
            raise RuntimeError("no person detected in uploaded video")
        idx = np.arange(len(frames))
        for k in range(4):
            boxes[:, k] = np.interp(idx, idx[found], boxes[found, k])
        return moving_average_smooth(torch.from_numpy(boxes), window_size=5, dim=0)


def active_hands_method(requested: str | None = None) -> str:
    m = (requested or HANDS_PREF or "auto").lower()
    if m == "off":
        return "off"
    task = WEIGHTS / "hand_landmarker.task"
    if m in ("auto", "mediapipe") and task.exists():
        try:
            import mediapipe  # noqa: F401
            return "mediapipe"
        except Exception:
            pass
    return "off"


def ensure_mp_model(filename: str, url: str) -> Path:
    dst = WEIGHTS / filename
    if not dst.exists():
        dst.parent.mkdir(parents=True, exist_ok=True)
        log(f"Downloading {filename}...")
        urllib.request.urlretrieve(url, dst)
    return dst


def load_pipeline() -> None:
    if not SMPLX_PATH.exists():
        # Zero-gate MediaPipe 3D Pose + Hands backend (works immediately without SMPLX_NEUTRAL.npz!)
        try:
            ensure_mp_model(
                "pose_landmarker_heavy.task",
                "https://storage.googleapis.com/mediapipe-models/pose_landmarker/pose_landmarker_heavy/float16/1/pose_landmarker_heavy.task",
            )
            ensure_mp_model(
                "hand_landmarker.task",
                "https://storage.googleapis.com/mediapipe-models/hand_landmarker/hand_landmarker/float16/1/hand_landmarker.task",
            )
            state["backend"] = "mediapipe_3d"
            state["pipe"] = "mediapipe_3d"
            state["hands_mode"] = active_hands_method(None)
            state["error"] = None
            state["status"] = "online"
            log(f"Ready in MediaPipe-3D mode on {state['device']} (SMPLX optional)")
            publish_firebase_state("online")
            return
        except Exception as e:  # noqa: BLE001
            state["error"] = f"{type(e).__name__}: {e}"
            state["status"] = "error"
            publish_firebase_state("error")
            return
    try:
        import gvhmr
        import gvhmr.cli.demo as demo

        if DETECTOR == "fast":
            demo.make_detector = lambda *a, **kw: FastSingleDetector.get()
            import gvhmr.utils.imgcrop as imgcrop

            imgcrop.read_video_np = fast_read_video_np

        t0 = time.perf_counter()
        dev = "cuda" if torch.cuda.is_available() else "cpu"
        state["pipe"] = gvhmr.pipeline("human-motion-recovery", device=dev)
        state["backend"] = "gvhmr"
        state["device"] = torch.cuda.get_device_name(0) if torch.cuda.is_available() else "cpu"
        state["hands_mode"] = active_hands_method(None)
        state["error"] = None
        state["status"] = "online"
        log(f"GVHMR loaded on {state['device']} in {time.perf_counter() - t0:.1f}s (hands={state['hands_mode']})")
        publish_firebase_state("online")
    except Exception as e:  # noqa: BLE001
        state["error"] = f"{type(e).__name__}: {e}"
        state["status"] = "error"
        traceback.print_exc()
        publish_firebase_state("error")


def leg_length(params) -> float:
    from einops import einsum
    from gvhmr import PROJ_ROOT
    from gvhmr.utils.smplx_utils import make_smplx

    dev = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    if not _BODY:
        _BODY["smplx"] = make_smplx("supermotion").to(dev)
        _BODY["x2s"] = torch.load(
            PROJ_ROOT / "gvhmr/utils/body_model/smplx2smpl_sparse.pt", weights_only=False
        ).to(dev)
        _BODY["jreg"] = torch.load(
            PROJ_ROOT / "gvhmr/utils/body_model/smpl_neutral_J_regressor.pt", weights_only=False
        ).to(dev)
    p = {k: v[:1].to(dev) for k, v in params.items() if hasattr(v, "to")}
    with torch.no_grad():
        verts = _BODY["smplx"](**p).vertices
        verts = torch.stack([torch.matmul(_BODY["x2s"], v) for v in verts])
        j = einsum(_BODY["jreg"], verts, "j v, l v i -> l j i")[0].cpu().numpy()
    seg = lambda a, b: float(np.linalg.norm(j[a] - j[b]))  # noqa: E731
    return (seg(1, 4) + seg(4, 7) + seg(2, 5) + seg(5, 8)) / 2


def recover(video: Path, out_dir: Path):
    from motion2mixamorig.extract import _stabilize_pose_cache

    kwargs = dict(
        static_camera=True,
        detector="yolo11m" if DETECTOR == "fast" else DETECTOR,
        pose2d=POSE2D,
        set_overrides=[f"++detector.tracker={TRACKER}"]
        + ([] if POSE_FLIP else ["++pose2d.flip_test=false"]),
        output_dir=str(out_dir),
        output_root=str(out_dir.parent),
        progress=False,
    )
    t0 = time.perf_counter()
    result = state["pipe"](str(video), **kwargs)
    t1 = time.perf_counter()
    pose_cache = out_dir / "preprocess" / "vitpose.pt"
    if pose_cache.exists() and _stabilize_pose_cache(pose_cache):
        (out_dir / "hmr4d_results.pt").unlink(missing_ok=True)
        result = state["pipe"](str(video), **kwargs)
    return result, {"recover": round(t1 - t0, 3), "stabilize": round(time.perf_counter() - t1, 3)}


def _aa_to_rotmat(aa: np.ndarray) -> np.ndarray:
    ang = float(np.linalg.norm(aa))
    if ang < 1e-8:
        return np.eye(3, dtype=np.float32)
    kx, ky, kz = aa / ang
    K = np.array([[0, -kz, ky], [kz, 0, -kx], [-ky, kx, 0]], dtype=np.float32)
    return np.eye(3, dtype=np.float32) + np.sin(ang) * K + (1.0 - np.cos(ang)) * (K @ K)


def detect_mediapipe_hands(src_video: Path, go: np.ndarray, incam_go: np.ndarray, n_target: int, fps: float):
    import cv2
    import mediapipe as mp

    task_path = WEIGHTS / "hand_landmarker.task"
    if not task_path.exists():
        return None
    cap = cv2.VideoCapture(str(src_video))
    frames = []
    while True:
        ok, img = cap.read()
        if not ok:
            break
        frames.append(img)
    src_fps = cap.get(cv2.CAP_PROP_FPS) or fps
    cap.release()
    if not frames:
        return None

    opts = mp.tasks.vision.HandLandmarkerOptions(
        base_options=mp.tasks.BaseOptions(model_asset_path=str(task_path)),
        running_mode=mp.tasks.vision.RunningMode.VIDEO,
        num_hands=2,
        min_hand_detection_confidence=0.35,
        min_hand_presence_confidence=0.35,
        min_tracking_confidence=0.35,
    )
    det = mp.tasks.vision.HandLandmarker.create_from_options(opts)
    r_kp = np.zeros((n_target, 21, 3), np.float32)
    l_kp = np.zeros((n_target, 21, 3), np.float32)
    r_val = np.zeros(n_target, bool)
    l_val = np.zeros(n_target, bool)

    cam_to_world = _aa_to_rotmat(go[0]) @ _aa_to_rotmat(incam_go[0]).T
    for fi in range(n_target):
        sf = min(len(frames) - 1, int(round(fi * src_fps / max(1.0, fps))))
        rgb = cv2.cvtColor(frames[sf], cv2.COLOR_BGR2RGB)
        img_mp = mp.Image(image_format=mp.ImageFormat.SRGB, data=rgb)
        res = det.detect_for_video(img_mp, int(fi * 1000.0 / max(1.0, fps)))
        for wl, hd in zip(res.hand_world_landmarks, res.handedness):
            arr = np.array([(p.x, -p.y, -p.z) for p in wl], dtype=np.float32)
            arr -= arr[0:1]
            # Transform into GVHMR world space
            arr = (cam_to_world @ arr.T).T
            # Note: selfie vs external camera handedness matches user viewer; store subject's hand
            label = hd[0].category_name.lower()
            if label == "left":
                l_kp[fi] = arr
                l_val[fi] = True
            else:
                r_kp[fi] = arr
                r_val[fi] = True
    det.close()
    if not (r_val.any() or l_val.any()):
        return None
    return {
        "method": "mediapipe",
        "L": {"valid": l_val.tolist(), "kp": np.round(l_kp.reshape(-1), 4).tolist()},
        "R": {"valid": r_val.tolist(), "kp": np.round(r_kp.reshape(-1), 4).tolist()},
    }


class _OneEuroNp:
    def __init__(self, n: int, min_cutoff: float = 1.6, beta: float = 0.7, d_cutoff: float = 1.0):
        self.n, self.min_cutoff, self.beta, self.d_cutoff = n, min_cutoff, beta, d_cutoff
        self.x = None
        self.dx = np.zeros(n, np.float32)
        self.t = 0.0

    @staticmethod
    def _alpha(cutoff: float, dt: float) -> float:
        r = 2.0 * np.pi * cutoff * dt
        return float(r / (r + 1.0))

    def filter(self, vals: np.ndarray, t: float) -> np.ndarray:
        if self.x is None or t <= self.t:
            self.x = vals.astype(np.float32).copy()
            self.dx.fill(0.0)
            self.t = t
            return self.x
        dt = min(0.2, t - self.t)
        self.t = t
        ad = self._alpha(self.d_cutoff, dt)
        dx = (vals - self.x) / max(1e-4, dt)
        self.dx += ad * (dx - self.dx)
        cutoff = self.min_cutoff + self.beta * np.abs(self.dx)
        a = (2.0 * np.pi * cutoff * dt) / (2.0 * np.pi * cutoff * dt + 1.0)
        self.x += a * (vals - self.x)
        return self.x


def run_mediapipe_3d_pose(video_path: Path, hands_req: str | None) -> dict:
    import cv2
    import mediapipe as mp

    pose_task = ensure_mp_model(
        "pose_landmarker_heavy.task",
        "https://storage.googleapis.com/mediapipe-models/pose_landmarker/pose_landmarker_heavy/float16/1/pose_landmarker_heavy.task",
    )
    cap = cv2.VideoCapture(str(video_path))
    frames = []
    while True:
        ok, img = cap.read()
        if not ok:
            break
        frames.append(img)
    fps = float(cap.get(cv2.CAP_PROP_FPS) or 30.0)
    if fps <= 1.0:
        fps = 30.0
    cap.release()
    if not frames:
        raise RuntimeError("video contains zero readable frames")

    h, w = frames[0].shape[:2]
    opts = mp.tasks.vision.PoseLandmarkerOptions(
        base_options=mp.tasks.BaseOptions(model_asset_path=str(pose_task)),
        running_mode=mp.tasks.vision.RunningMode.VIDEO,
        num_poses=1,
        min_pose_detection_confidence=0.45,
        min_pose_presence_confidence=0.45,
        min_tracking_confidence=0.45,
    )
    det = mp.tasks.vision.PoseLandmarker.create_from_options(opts)
    world_flt = _OneEuroNp(99, min_cutoff=1.8, beta=0.8)
    hip_flt = _OneEuroNp(2, min_cutoff=1.8, beta=0.6)

    n = len(frames)
    lm_out = np.zeros((n, 33, 3), np.float32)
    vis_out = np.zeros((n, 33), np.float32)
    root_d = np.zeros((n, 3), np.float32)
    hip0 = None
    mpp_avg = None
    leg_sum = 0.0
    leg_cnt = 0
    last_lm = np.zeros((33, 3), np.float32)
    last_vis = np.ones(33, np.float32)

    for fi, bgr in enumerate(frames):
        t_s = fi / fps
        rgb = cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB)
        mp_img = mp.Image(image_format=mp.ImageFormat.SRGB, data=rgb)
        res = det.detect_for_video(mp_img, int(round(t_s * 1000.0)))
        if res.pose_world_landmarks:
            wl = res.pose_world_landmarks[0]
            nl = res.pose_landmarks[0]
            raw = np.array([(p.x, -p.y, -p.z) for p in wl], np.float32).reshape(-1)
            filt = world_flt.filter(raw, t_s).reshape(33, 3)
            vis = np.array([getattr(p, "visibility", 1.0) or 1.0 for p in wl], np.float32)
            last_lm = filt.copy()
            last_vis = vis.copy()

            hip_px = np.array([(nl[23].x + nl[24].x) * 0.5 * w, (nl[23].y + nl[24].y) * 0.5 * h], np.float32)
            sh_px = np.array([(nl[11].x + nl[12].x) * 0.5 * w, (nl[11].y + nl[12].y) * 0.5 * h], np.float32)
            hf = hip_flt.filter(hip_px, t_s)
            mid_hip = (filt[23] + filt[24]) * 0.5
            mid_sh = (filt[11] + filt[12]) * 0.5
            mpp = float(np.linalg.norm(mid_sh - mid_hip) / max(1.0, float(np.linalg.norm(sh_px - hip_px))))
            mpp_avg = mpp if mpp_avg is None else (mpp_avg + 0.05 * (mpp - mpp_avg))
            if hip0 is None:
                hip0 = hf.copy()
            root_d[fi, 0] = (hf[0] - hip0[0]) * mpp_avg
            root_d[fi, 1] = -(hf[1] - hip0[1]) * mpp_avg

            l_leg = np.linalg.norm(filt[23] - filt[25]) + np.linalg.norm(filt[25] - filt[27])
            r_leg = np.linalg.norm(filt[24] - filt[26]) + np.linalg.norm(filt[26] - filt[28])
            leg_sum += float(l_leg + r_leg) * 0.5
            leg_cnt += 1
        elif fi > 0:
            root_d[fi] = root_d[fi - 1]
        lm_out[fi] = last_lm
        vis_out[fi] = last_vis
    det.close()

    ll = (leg_sum / leg_cnt) if leg_cnt > 0 else 0.85
    if ll < 0.2:
        ll = 0.85

    hands_out = None
    if active_hands_method(hands_req) == "mediapipe":
        try:
            ident = np.zeros((n, 3), np.float32)
            hands_out = detect_mediapipe_hands(video_path, ident, ident, n, fps)
        except Exception as he:  # noqa: BLE001
            log(f"hands skipped: {he}")

    return {
        "mode": "mediapipe_3d",
        "n": n,
        "fps": round(fps, 3),
        "leg_length": round(ll, 5),
        "landmarks": np.round(lm_out.reshape(-1), 5).tolist(),
        "vis": np.round(vis_out.reshape(-1), 3).tolist(),
        "root_d": np.round(root_d.reshape(-1), 5).tolist(),
        "hands": hands_out,
        "device": f"{state['device']} (MP-3D)",
    }


def process_video_path(src_path: Path, cache_key: str, hands_req: str | None) -> dict:
    if state["pipe"] is None:
        GPU.submit(load_pipeline).result()
        if state["pipe"] is None:
            raise HTTPException(503, state["error"] or "Pipeline not loaded")

    t0 = time.perf_counter()
    state["busy"] = True
    publish_firebase_state("busy")
    try:
        out_dir = CACHE / cache_key
        out_dir.mkdir(parents=True, exist_ok=True)
        video = out_dir / "input.mp4"
        fit = "scale='if(gt(iw,ih),min(854,iw),-2)':'if(gt(iw,ih),-2,min(854,ih))'"
        subprocess.run(
            [
                "ffmpeg", "-y", "-loglevel", "error", "-i", str(src_path),
                "-vf", f"fps=30,{fit}", "-an",
                "-c:v", "libx264", "-preset", "ultrafast", "-crf", "16",
                str(video),
            ],
            check=True,
        )
        t_prep = time.perf_counter() - t0

        if state["backend"] == "mediapipe_3d":
            out = run_mediapipe_3d_pose(video, hands_req)
            total = time.perf_counter() - t0
            out["elapsed"] = round(total, 3)
            out["timings"] = {"prep": round(t_prep, 3), "pose": round(total - t_prep, 3)}
            state["jobs_done"] += 1
            state["last_job_sec"] = total
            log(f"{cache_key} [mediapipe_3d]: {out['n']}f @ {out['fps']}fps | total={total:.2f}s")
            return out

        to_np = lambda x: (x.detach().cpu().numpy() if hasattr(x, "detach") else np.asarray(x)).astype(np.float32)  # noqa: E731

        def run():
            result, timings = recover(video, out_dir)
            world = result.smpl_params_world
            t_ll0 = time.perf_counter()
            ll = leg_length(world)
            timings["leg_length"] = round(time.perf_counter() - t_ll0, 3)
            return result, timings, world, ll, to_np(result.smpl_params_camera["global_orient"])

        result, timings, world, ll, incam_go = GPU.submit(run).result()
        go = to_np(world["global_orient"])
        bp = to_np(world["body_pose"])
        tr = to_np(world["transl"])
        n = int(go.shape[0])

        from motion2mixamorig.extract import playback_fps
        fps = float(playback_fps(video, n, fallback=30.0))

        hands_out = None
        hmethod = active_hands_method(hands_req)
        if hmethod == "mediapipe":
            try:
                hands_out = HANDS_EXEC.submit(detect_mediapipe_hands, src_path, go, incam_go, n, fps).result()
            except Exception as he:  # noqa: BLE001
                log(f"hands skipped: {he}")

        total = time.perf_counter() - t0
        state["jobs_done"] += 1
        state["last_job_sec"] = total
        log(f"{cache_key}: {n}f @ {fps:.1f}fps | prep={t_prep:.2f}s gvhmr={timings['recover']}s total={total:.2f}s")
        return {
            "mode": "gvhmr",
            "n": n,
            "fps": round(fps, 3),
            "leg_length": round(ll, 5),
            "global_orient": np.round(go.reshape(-1), 5).tolist(),
            "body_pose": np.round(bp.reshape(n, -1)[:, :63].reshape(-1), 5).tolist(),
            "transl": np.round(tr.reshape(-1), 5).tolist(),
            "incam_global_orient0": np.round(incam_go[0], 5).tolist(),
            "hands": hands_out,
            "elapsed": round(total, 3),
            "device": state["device"],
            "timings": {"prep": round(t_prep, 3), **timings},
        }
    finally:
        state["busy"] = False
        publish_firebase_state("online" if state["pipe"] is not None else "error")


class ProcessUrlIn(BaseModel):
    video_url: str
    hands: str | None = None


@app.get("/health")
def health():
    return {
        "ok": state["pipe"] is not None,
        "status": state["status"],
        "model": state["backend"].upper(),
        "device": state["device"],
        "smplx_ready": SMPLX_PATH.exists(),
        "hands_mode": state["hands_mode"],
        "busy": state["busy"],
        "jobs_done": state["jobs_done"],
        "error": state["error"],
    }


@app.post("/process_upload")
async def process_upload(
    video: UploadFile = File(...),
    hands: str | None = Query(default=None),
):
    raw = await video.read()
    if not raw or len(raw) > 100 * 1024 * 1024:
        raise HTTPException(400, "Empty video or size > 100 MB")
    key = hashlib.sha1(raw).hexdigest()[:12]
    out_dir = CACHE / key
    out_dir.mkdir(parents=True, exist_ok=True)
    ext = Path(video.filename or "clip.mp4").suffix or ".mp4"
    src_path = out_dir / f"source{ext}"
    src_path.write_bytes(raw)
    try:
        return process_video_path(src_path, key, hands)
    except HTTPException:
        raise
    except Exception as e:  # noqa: BLE001
        traceback.print_exc()
        state["error"] = str(e)
        publish_firebase_state("online")
        raise HTTPException(500, str(e))


@app.post("/process")
def process_url(body: ProcessUrlIn):
    key = hashlib.sha1(body.video_url.encode()).hexdigest()[:12]
    out_dir = CACHE / key
    out_dir.mkdir(parents=True, exist_ok=True)
    src_path = out_dir / "source.mp4"
    if not src_path.exists():
        with urllib.request.urlopen(body.video_url, timeout=30) as r, open(src_path, "wb") as f:
            shutil.copyfileobj(r, f)
    return process_video_path(src_path, key, body.hands)


def ensure_ssh_key() -> None:
    ssh_dir = Path.home() / ".ssh"
    ssh_dir.mkdir(parents=True, exist_ok=True)
    key = ssh_dir / "id_ed25519"
    if not key.exists():
        subprocess.run(
            ["ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-f", str(key)],
            check=False,
        )


def _run_tunnel_attempt(cmd: list[str], url_regex: str, name: str, timeout_s: float = 14.0):
    got_evt = threading.Event()
    fail_evt = threading.Event()
    url_pat = re.compile(url_regex)
    ansi_pat = re.compile(r"\x1b\[[0-9;]*[a-zA-Z]")
    proc = subprocess.Popen(
        cmd,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        bufsize=1,
    )

    def reader():
        for line in proc.stdout:
            clean = ansi_pat.sub("", line)
            s = clean.strip()
            m = url_pat.search(clean)
            if m:
                u = m.group(0).rstrip("/")
                if u.startswith("http://"):
                    u = "https://" + u[len("http://"):]
                low = u.lower()
                if "dashboard." in low or "app.pinggy" in low or low in ("https://pinggy.io", "https://free.pinggy.io", "https://localhost.run", "https://admin.localhost.run"):
                    continue
                if state["api_url"] != u:
                    state["api_url"] = u
                    log("==================================================")
                    log(f"LIVE {name} TUNNEL URL: {state['api_url']}")
                    log("==================================================")
                    publish_firebase_state()
                got_evt.set()
            elif "429" in clean or "Tunnelstore request failed" in clean:
                log(f"[{name}] {s}")
                fail_evt.set()
            elif "Registered tunnel connection" in clean:
                log(f"[{name}] {s}")
                if state["api_url"]:
                    publish_firebase_state()
            elif "ERR" in clean or "Permission denied" in clean or "failed" in clean.lower():
                log(f"[{name}] {s}")

    threading.Thread(target=reader, daemon=True).start()
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        if got_evt.is_set():
            return proc
        if fail_evt.is_set() or proc.poll() is not None:
            break
        time.sleep(0.25)
    if proc.poll() is None:
        proc.terminate()
    return None


def tunnel_supervisor(port: int, stop_evt: threading.Event, proc_holder: dict) -> None:
    cf_bin = shutil.which("cloudflared") or "/usr/local/bin/cloudflared"
    has_cf = Path(cf_bin).exists() or bool(shutil.which("cloudflared"))
    ensure_ssh_key()

    while not stop_evt.is_set():
        proc = None
        if has_cf:
            log("Starting Cloudflare Quick Tunnel...")
            proc = _run_tunnel_attempt(
                [cf_bin, "tunnel", "--no-autoupdate", "--protocol", "http2", "--url", f"http://127.0.0.1:{port}"],
                r"https://[a-zA-Z0-9-]+\.trycloudflare\.com",
                "CLOUDFLARE",
                timeout_s=12.0,
            )
            if not proc:
                log("Cloudflare rate-limited (429) or timed out -> switching to Pinggy HTTPS tunnel...")
        if not proc and not stop_evt.is_set():
            proc = _run_tunnel_attempt(
                [
                    "ssh", "-p", "443", "-T",
                    "-o", "StrictHostKeyChecking=no",
                    "-o", "UserKnownHostsFile=/dev/null",
                    "-o", "ConnectTimeout=10",
                    "-o", "ServerAliveInterval=30",
                    "-R", f"0:127.0.0.1:{port}",
                    "free.pinggy.io",
                ],
                r"https?://[a-zA-Z0-9-]+\.[a-zA-Z0-9.-]*pinggy\.(?:link|io)",
                "PINGGY",
                timeout_s=15.0,
            )
        if not proc and not stop_evt.is_set():
            log("Pinggy unavailable -> switching to localhost.run HTTPS tunnel...")
            proc = _run_tunnel_attempt(
                [
                    "ssh", "-T",
                    "-o", "StrictHostKeyChecking=no",
                    "-o", "UserKnownHostsFile=/dev/null",
                    "-o", "ConnectTimeout=10",
                    "-o", "ServerAliveInterval=30",
                    "-R", f"80:127.0.0.1:{port}",
                    "nokey@localhost.run",
                ],
                r"https://[a-zA-Z0-9-]+\.lhr\.life",
                "LOCALHOST.RUN",
                timeout_s=15.0,
            )

        proc_holder["proc"] = proc
        if proc:
            while not stop_evt.is_set() and proc.poll() is None:
                time.sleep(1.0)
            if not stop_evt.is_set():
                log("Tunnel exited unexpectedly; reconnecting in 2s...")
                state["api_url"] = ""
                time.sleep(2.0)
        else:
            log("All tunnels busy; retrying in 5s...")
            time.sleep(5.0)


def heartbeat_loop(stop_evt: threading.Event) -> None:
    while not stop_evt.wait(15.0):
        publish_firebase_state()


if __name__ == "__main__":
    import uvicorn

    stop_evt = threading.Event()
    proc_holder: dict = {"proc": None}
    GPU.submit(load_pipeline)
    threading.Thread(target=tunnel_supervisor, args=(PORT, stop_evt, proc_holder), daemon=True).start()

    def shutdown_cleanup(*_args):
        stop_evt.set()
        state["busy"] = False
        publish_firebase_state("offline")
        p = proc_holder.get("proc")
        if p and p.poll() is None:
            p.terminate()

    atexit.register(shutdown_cleanup)
    signal.signal(signal.SIGTERM, lambda s, f: (shutdown_cleanup(), sys.exit(0)))

    threading.Thread(target=heartbeat_loop, args=(stop_evt,), daemon=True).start()
    uvicorn.run(app, host="0.0.0.0", port=PORT, log_level="warning")
