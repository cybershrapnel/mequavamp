"""MEQUAVAMP ACE-Step generation worker.

Runs under the ACE-Step venv python (J:\\AceStep\\ACE-Step-1.5\\.venv), spawned
by the player. File-based job protocol that mirrors the player's agent
protocol — the C++ side never talks Python directly:

  %APPDATA%\\Mequavamp\\ace\\
    incoming\\<id>.json   job          (written by the player)
    done\\<id>.json       result       (written by the worker)
    failed\\<id>.json     error result (written by the worker)
    status.json          heartbeat + progress (refreshed constantly)

Job fields (id required; everything else optional):
  tier        "fast" (2B DiT turbo) | "quality" (4B XL turbo)   [fast]
  dit         explicit DiT model name (overrides tier)
  lm          explicit 5Hz LM model name (overrides tier)
  caption     prompt text (<=512 chars)
  lyrics      lyrics (<=4096); "[Instrumental]" for instrumental
  instrumental bool
  bpm         int 30-300 (omitted = auto)
  duration    float seconds 10-600 (omitted/<0 = auto)
  keyscale    e.g. "C Major" (omitted = auto)
  vocal_language  "en"/"unknown"/... (default unknown)
  thinking    bool — use the 5Hz LM (default true; false = DiT-only, faster)
  steps       inference steps (default: tier default, 8 for turbo)
  guidance    CFG scale (non-turbo only; turbo auto-corrects to 1.0)
  shift       timestep shift (default 3.0 for turbo)
  seed        int, -1 = random
  batch       batch_size 1-8 (default 1)
  offload     "auto" | "on" | "off"  (auto = CPU offload when VRAM < 20GB)
  dit_offload bool — additionally offload the DiT itself to CPU
  quant       null | "int8_weight_only"
  format      "wav" | "flac" | "mp3" (default wav — the player plays wav/mp3)

status.json states: idle | loading | generating | error.  While generating,
`pct` (0-100) and `desc` track the pipeline; `vram_mb` reports reserved VRAM.
"""
import argparse
import dataclasses
import json
import os
import sys
import time
import traceback
from pathlib import Path

# tier defaults — the two model sizes the player offers
TIERS = {
    "fast":    {"dit": "acestep-v15-turbo",    "lm": "acestep-5Hz-lm-1.7B", "steps": 8, "shift": 3.0},
    "quality": {"dit": "acestep-v15-xl-turbo", "lm": "acestep-5Hz-lm-1.7B", "steps": 8, "shift": 3.0},
}


def write_json(path, obj):
    tmp = str(path) + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(obj, f, ensure_ascii=False)
    os.replace(tmp, str(path))


# --------------------------------------------------------------------------
# Cross-app GPU orchestration.
#
# A shared dir (%APPDATA%\gpu-orch) lets every GPU app on the box agree on who
# holds the GPU, so MEQUAVAMP's ACE-Step worker and e.g. ltx-strata (LTX-Video)
# never OOM each other on one card. Protocol (see docs/GPU_ORCHESTRATOR.md):
#   gpu-owner.json   {"owner": "<app>"|null, "ts": <epoch>, "ttl": <sec>}
#   <app>.json       each app's published state (queue depth, vram, wants_gpu)
# The holder must refresh ts during work (we do, from the progress callback);
# a lock older than ttl is considered stale (holder crashed) and may be taken.
# --------------------------------------------------------------------------
GPU_ORCH_DIR = Path(os.environ.get("APPDATA") or (Path.home() / "AppData" / "Roaming")) / "gpu-orch"
GPU_ORCH_ME = "mequavamp"
GPU_ORCH_TTL = 240.0        # seconds a lock stays valid without a refresh
GPU_ORCH_MAX_WAIT = 1800.0  # last-resort deadlock escape (then take it anyway)


def _unique_out_path(dirpath, title):
    # Sanitize a user title into a safe filename, then append _1, _2, ... until
    # the name is free, so an existing take is NEVER overwritten. Character
    # codes (92=\\ 47=/ 58=: 42=* 63=? 34=" 60=< 62=> 124=|) avoid literal escapes.
    bad = {92, 47, 58, 42, 63, 34, 60, 62, 124}
    clean = "".join("_" if ord(ch) in bad else ch for ch in title).strip()
    if not clean:
        clean = "track"
    clean = clean[:80]
    cand = os.path.join(dirpath, clean + ".wav")
    n = 1
    while os.path.exists(cand) and n < 10000:
        cand = os.path.join(dirpath, clean + "_" + str(n) + ".wav")
        n += 1
    return cand


def _orch_read(path):
    try:
        return json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None


def gpu_peer_holder():
    """Name of the app currently holding a FRESH gpu lock (other than us), else None."""
    o = _orch_read(GPU_ORCH_DIR / "gpu-owner.json")
    if not o:
        return None
    owner = o.get("owner")
    if not owner or owner == GPU_ORCH_ME:
        return None
    ttl = float(o.get("ttl") or GPU_ORCH_TTL)
    if time.time() - float(o.get("ts") or 0) <= ttl:
        return str(owner)
    return None


def gpu_acquire(force=False):
    """Take GPU ownership if free / stale / ours (or force). True if we hold it."""
    try:
        GPU_ORCH_DIR.mkdir(parents=True, exist_ok=True)
        if not force:
            o = _orch_read(GPU_ORCH_DIR / "gpu-owner.json")
            if o and o.get("owner") and o.get("owner") != GPU_ORCH_ME:
                ttl = float(o.get("ttl") or GPU_ORCH_TTL)
                if time.time() - float(o.get("ts") or 0) <= ttl:
                    return False  # a live peer holds it
        write_json(GPU_ORCH_DIR / "gpu-owner.json",
                   {"owner": GPU_ORCH_ME, "ts": time.time(), "ttl": GPU_ORCH_TTL})
        return True
    except OSError:
        return True  # never block generation on the coordination layer


def gpu_refresh():
    try:
        o = _orch_read(GPU_ORCH_DIR / "gpu-owner.json")
        if o and o.get("owner") == GPU_ORCH_ME:
            write_json(GPU_ORCH_DIR / "gpu-owner.json",
                       {"owner": GPU_ORCH_ME, "ts": time.time(),
                        "ttl": float(o.get("ttl") or GPU_ORCH_TTL)})
    except OSError:
        pass


def gpu_release():
    try:
        o = _orch_read(GPU_ORCH_DIR / "gpu-owner.json")
        if o and o.get("owner") == GPU_ORCH_ME:
            write_json(GPU_ORCH_DIR / "gpu-owner.json",
                       {"owner": None, "ts": time.time(), "ttl": GPU_ORCH_TTL})
    except OSError:
        pass


def gpu_wait_for_turn(on_wait=None, max_wait=GPU_ORCH_MAX_WAIT):
    """Block until we hold the GPU (peer released / lock stale), heartbeating via
    on_wait(peer) each poll so the player never sees us as dead. Returns True once
    held; force-takes after max_wait so a hung peer can't deadlock us forever."""
    t0 = time.time()
    while True:
        if gpu_acquire():
            return True
        peer = gpu_peer_holder()
        if on_wait:
            try:
                on_wait(peer)
            except Exception:
                pass
        if time.time() - t0 >= max_wait:
            return gpu_acquire(force=True)  # peer hung/crashed without stale lock
        time.sleep(2.0)


def main():
    ap = argparse.ArgumentParser(description="MEQUAVAMP ACE-Step worker")
    ap.add_argument("--repo", required=True, help="ACE-Step-1.5 checkout (project_root)")
    ap.add_argument("--checkpoints", required=True, help="model directory (ACESTEP_CHECKPOINTS_DIR)")
    ap.add_argument("--outputs", required=True, help="generated audio directory")
    ap.add_argument("--jobs", required=True, help="%APPDATA%%\\Mequavamp\\ace")
    args = ap.parse_args()

    os.environ["ACESTEP_CHECKPOINTS_DIR"] = args.checkpoints
    os.environ.setdefault("ACESTEP_LM_BACKEND", "pt")  # vllm is not a Windows thing

    jobs_dir = Path(args.jobs)
    incoming, done, failed = jobs_dir / "incoming", jobs_dir / "done", jobs_dir / "failed"
    for d in (incoming, done, failed):
        d.mkdir(parents=True, exist_ok=True)
    Path(args.outputs).mkdir(parents=True, exist_ok=True)
    status_path = jobs_dir / "status.json"
    try:  # pid lock for the player's orphan-worker reaper
        (jobs_dir / "worker.pid").write_text(str(os.getpid()))
    except OSError:
        pass

    loaded = {"dit": None, "dit_cfg": None, "lm": None, "lm_cfg": None}
    vram = {"gb": 0.0}

    def status(**kw):
        vm = 0
        try:  # torch may not be imported yet on the first heartbeats
            try:
                # torch is a main() local (closure) — the old globals() check
                # never fired, so vram_mb was always 0
                if torch.cuda.is_available():
                    vm = int(torch.cuda.memory_reserved(0) / 1e6)
            except Exception:
                pass
        except Exception:
            vm = 0
        st = {"state": "idle", "ts": time.time(), "pct": 0, "desc": "", "msg": "",
              "dit": loaded["dit"], "lm": loaded["lm"], "vram_mb": vm}
        st.update(kw)
        try:
            write_json(status_path, st)
        except OSError:
            pass

    # --- imports (slow: torch) — heartbeat first so the player sees us alive
    status(state="loading", desc="importing torch / acestep")
    sys.path.insert(0, args.repo)
    import torch
    from acestep.handler import AceStepHandler
    from acestep.llm_inference import LLMHandler
    from acestep.inference import GenerationParams, GenerationConfig, generate_music
    from acestep import gpu_config as gcfg

    try:
        torch.set_num_threads(min(16, os.cpu_count() or 8))  # faster CPU fallbacks
    except Exception:
        pass

    if torch.cuda.is_available():
        vram["gb"] = torch.cuda.get_device_properties(0).total_memory / 1e9
    # Project's own per-tier defaults (tier4 8-12GB: CPU offload + DiT-to-RAM + INT8)
    try:
        gc = gcfg.get_gpu_config()
        auto_offload = bool(gc.offload_to_cpu_default)
        auto_dit_offload = bool(gc.offload_dit_to_cpu_default)
        auto_quant = "int8_weight_only" if gc.quantization_default else None
        tier_name = str(gc.tier)
    except Exception:
        auto_offload = 0 < vram["gb"] < gcfg.VRAM_AUTO_OFFLOAD_THRESHOLD_GB
        auto_dit_offload = auto_offload
        auto_quant = None
        tier_name = "fallback"
    # VRAM contention: another process holding memory? Then behave like a
    # small-VRAM card regardless of tier (DiT lives in system RAM instead).
    try:
        free0 = float(gcfg.get_effective_free_vram_gb())
    except Exception:
        free0 = vram["gb"]
    if 0 < free0 < 8.0:
        auto_offload, auto_dit_offload = True, True

    handler = AceStepHandler()
    llm = LLMHandler()

    def ensure_dit(dit_name, offload, dit_offload, quant):
        cfg = (dit_name, bool(offload), bool(dit_offload), quant)
        if loaded["dit"] == dit_name and loaded["dit_cfg"] == cfg:
            return
        ensure_handlers()
        status(state="loading",
               desc=f"loading DiT {dit_name} (offload={offload}, dit_offload={dit_offload}, quant={quant})")
        msg, ok = handler.initialize_service(
            project_root=args.repo, config_path=dit_name, device="auto",
            use_flash_attention=True, compile_model=False,
            offload_to_cpu=offload, offload_dit_to_cpu=dit_offload,
            quantization=quant)
        if not ok:
            raise RuntimeError(f"DiT init failed ({dit_name}): {msg}")
        loaded["dit"] = dit_name
        loaded["dit_cfg"] = cfg

    def ensure_lm(lm_name, lm_offload):
        cfg = (lm_name, bool(lm_offload))
        if loaded["lm"] == lm_name and loaded["lm_cfg"] == cfg:
            return
        ensure_handlers()
        status(state="loading", desc=f"loading LM {lm_name} (offload={lm_offload})")
        msg, ok = llm.initialize(
            checkpoint_dir=args.checkpoints, lm_model_path=lm_name,
            backend="pt", device="auto", offload_to_cpu=lm_offload)
        if not ok:
            raise RuntimeError(f"LM init failed ({lm_name}): {msg}")
        loaded["lm"] = lm_name
        loaded["lm_cfg"] = cfg

    # --- idle policy (the player writes ace\idle_policy.json) --------------
    policy_path = jobs_dir / "idle_policy.json"

    def read_policy():
        try:
            return json.loads(policy_path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return {}

    def ensure_handlers():
        nonlocal handler, llm
        if handler is None:
            handler = AceStepHandler()
            llm = LLMHandler()

    def release_models():
        """FREE-ON-IDLE: drop the handlers and reclaim VRAM/RAM. The next job
        re-initializes (page-cache-warm when RAM CACHE is on). Note: the name
        `gc` is shadowed by the gpu config above, hence the local import."""
        nonlocal handler, llm
        handler = None
        llm = None
        loaded["dit"] = None
        loaded["dit_cfg"] = None
        loaded["lm"] = None
        loaded["lm_cfg"] = None
        import gc as _gc
        _gc.collect()
        try:
            if torch.cuda.is_available():
                torch.cuda.synchronize()
                torch.cuda.empty_cache()
        except Exception:
            pass
        status(state="idle", desc="models freed from VRAM (idle policy)")

    P_FIELDS = {f.name for f in dataclasses.fields(GenerationParams)}
    C_FIELDS = {f.name for f in dataclasses.fields(GenerationConfig)}

    # Tasks that condition directly on provided audio — the pipeline skips the
    # LM for these (DIRECT_CONDITIONING_TASKS), so we don't load it either.
    DIRECT_TASKS = {"cover", "cover-nofsq", "repaint", "extract", "complete", "lego"}

    def build_params_cfg(job, tdef):
        pk = {}
        for k in ("caption", "lyrics", "instrumental", "bpm", "keyscale", "timesignature",
                  "vocal_language", "duration", "seed", "thinking", "shift",
                  "guidance_scale", "use_adg", "lm_temperature", "lm_top_k", "lm_top_p",
                  "task_type", "src_audio", "reference_audio", "audio_cover_strength",
                  "repainting_start", "repainting_end"):
            if k in job:
                pk[k] = job[k]
        # ACE-Step's real instrumental mechanism: the lyrics marker
        # "[Instrumental]" (official flow: lyrics = req.lyrics if not
        # is_instrumental else "[Instrumental]"). The params.instrumental
        # boolean alone is IGNORED by generate_music - without the marker the
        # LM writes (and sings) real lyrics.
        if job.get("instrumental"):
            pk["lyrics"] = "[Instrumental]"
            pk["instrumental"] = True
        # Spec range is 10..600 s; the DiT graphs are verified from T=250
        # (= 10 s at 25 Hz). Clamp shorter requests instead of failing late.
        d = pk.get("duration")
        if d is not None and 0 <= float(d) < 10:
            pk["duration"] = 10.0
        if "steps" in job:
            pk["inference_steps"] = job["steps"]
        elif "inference_steps" in job:
            pk["inference_steps"] = job["inference_steps"]
        else:
            pk["inference_steps"] = tdef["steps"]
        if "shift" not in pk:
            pk["shift"] = tdef["shift"]
        # light coercion: JSON gives ints/floats/bools/str already
        if "duration" in pk and pk["duration"] is not None:
            pk["duration"] = float(pk["duration"])
        if "bpm" in pk and pk["bpm"] is not None:
            pk["bpm"] = int(pk["bpm"])
        if "seed" in pk:
            pk["seed"] = int(pk["seed"])
        pk = {k: v for k, v in pk.items() if k in P_FIELDS}
        params = GenerationParams(**pk)

        ck = {}
        ck["batch_size"] = int(job.get("batch", 1))
        ck["audio_format"] = str(job.get("format", "wav"))
        ck = {k: v for k, v in ck.items() if k in C_FIELDS}
        config = GenerationConfig(**ck)
        return params, config

    def prog(ratio, desc=""):
        gpu_refresh()  # keep the cross-app GPU lock fresh during a long generation
        try:
            r = float(ratio)
        except (TypeError, ValueError):
            r = 0.0
        status(state="generating", pct=int(max(0.0, min(1.0, r)) * 100), desc=str(desc or ""))

    def process_job(job, job_path):
        jid = str(job.get("id", "job"))
        tier = str(job.get("tier", "fast")).lower()
        tdef = TIERS.get(tier, TIERS["fast"])
        dit_name = str(job.get("dit") or tdef["dit"])
        lm_name = str(job.get("lm") or tdef["lm"])
        thinking = bool(job.get("thinking", True))
        task_type = str(job.get("task_type") or "text2music")
        direct_task = task_type in DIRECT_TASKS   # audio-conditioned: pipeline skips the LM
        off = str(job.get("offload", "auto")).lower()
        offload = auto_offload if off == "auto" else (off == "on")
        dit_offload = bool(job["dit_offload"]) if "dit_offload" in job else auto_dit_offload
        quant = job["quant"] if job.get("quant") else auto_quant
        try:
            # Cross-app GPU orchestration: yield to whichever peer app holds the
            # GPU (heartbeating while we wait so the player sees us alive), then
            # take it and hold it for the whole job (model load + generate).
            gpu_wait_for_turn(on_wait=lambda peer: status(
                state="waiting_gpu",
                desc=f"GPU held by {peer or 'peer app'} - waiting our turn"))
            ensure_dit(dit_name, offload, dit_offload, quant)
            if thinking and not direct_task:
                # LM residency: quality tier on small cards offloads the LM too —
                # unless the DiT is already RAM-resident (VRAM is then free for it)
                lm_offload = (tier == "quality" and vram["gb"] < 20 and not auto_dit_offload)
                ensure_lm(lm_name, lm_offload)
            params, config = build_params_cfg(job, tdef)
            t0 = time.time()
            result = generate_music(handler, llm, params, config,
                                    save_dir=args.outputs, progress=prog)
            secs = time.time() - t0
            if result.success:
                files = [a["path"] for a in result.audios]
                title = str(job.get("title") or "").strip()
                if title:
                    renamed = []
                    for fp in files:
                        try:
                            tgt = _unique_out_path(os.path.dirname(fp), title)
                            os.replace(fp, tgt)
                            renamed.append(tgt)
                        except OSError:
                            renamed.append(fp)
                    files = renamed
                seeds = [(a.get("params") or {}).get("seed") for a in result.audios]
                meta = (result.extra_outputs or {}).get("lm_metadata") or {}
                write_json(done / (jid + ".json"), {
                    "id": jid, "ok": True, "files": files, "seeds": seeds,
                    "bpm": meta.get("bpm"), "duration": meta.get("duration"),
                    "keyscale": meta.get("keyscale"), "tier": tier,
                    "dit": dit_name,
                    "lm": lm_name if (thinking and not direct_task) else None,
                    "secs": round(secs, 1),
                    "title": str(job.get("title") or ""),
                    "caption": str(job.get("caption") or ""),
                    "lyrics": str(getattr(params, "lyrics", "") or ""),
                    "instrumental": bool(job.get("instrumental")),
                    "task_type": task_type,
                    "src_audio": str(job.get("src_audio") or "")})
                try:
                    job_path.unlink()
                except OSError:
                    pass
                status(state="idle", msg=f"done {jid}: {len(files)} file(s) in {secs:.0f}s")
            else:
                write_json(failed / (jid + ".json"),
                           {"id": jid, "ok": False, "error": str(result.error)})
                try:
                    job_path.unlink()
                except OSError:
                    pass
                status(state="idle", msg=f"failed {jid}: {result.error}")
        except Exception:
            err = traceback.format_exc(limit=5)
            write_json(failed / (jid + ".json"), {"id": jid, "ok": False, "error": err})
            try:
                job_path.unlink()
            except OSError:
                pass
            status(state="idle", msg=f"error {jid}: {err.splitlines()[-1][:300]}")
        finally:
            gpu_release()  # hand the GPU back so a peer app can run

    status(state="idle",
           msg=f"worker ready ({tier_name}, vram {vram['gb']:.1f}GB free {free0:.1f}GB, "
               f"offload={auto_offload}, dit_offload={auto_dit_offload}, quant={auto_quant})")
    while True:
        try:
            pol = read_policy()
            if pol.get("hold"):
                status(state="idle", desc="queue held by orchestrator")
                time.sleep(0.5)
                continue
            queue = sorted(incoming.glob("*.json"))
            if queue:
                jp = queue[0]
                try:
                    job = json.loads(jp.read_text(encoding="utf-8"))
                except (OSError, ValueError) as e:
                    status(state="idle", msg=f"bad job file {jp.name}: {e}")
                    try:
                        jp.rename(failed / jp.name)
                    except OSError:
                        pass
                    continue
                process_job(job, jp)
            else:
                if pol.get("free_idle") and (loaded["dit"] or loaded["lm"]):
                    release_models()
                else:
                    status()  # heartbeat
        except Exception:
            status(state="error", msg=traceback.format_exc(limit=3).splitlines()[-1][:300])
            time.sleep(2)
        time.sleep(0.4)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
