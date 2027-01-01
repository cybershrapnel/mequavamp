# ltx-strata Integration — the Music-Video Bridge

MEQUAVAMP generates the **music**; [ltx-strata](https://github.com/cybershrapnel) renders
the **music video**. This bridge hands a generated track to ltx-strata as the **source-audio
driver** for a full music-video generation — a dual-app pipeline with no file juggling.

## The flow

```
MEQUAVAMP studio                         ltx-strata (:8791)
────────────────                         ──────────────────
finished track row  ──[ LTX ]──┐
                               │  probe GET /api/status (every 5 s) ──► is it up?
                               │
                               ├── local  ──► POST /api/audio-import  path:<file>
                               └── remote ──► POST /api/upload (b64) ─► path
                                              POST /api/audio-import  path:<uploaded>
                                                                       │
                                                                       ▼
                                                        stages the track in its UI
                                                        (loads the Audio/video drive
                                                         card — renders NOTHING yet)
                                                                       │
                                          you set ltx's prompt/images/knobs,
                                          press Generate  ◄─────────────┘
```

## Detection — the button only appears when ltx-strata is up

A background probe thread (`ltxProbeThread`) hits `GET http://<host>:<port>/api/status`
every **5 seconds** and sets a reachability flag. Each finished track in the studio grows
an amber **LTX** button *only while ltx-strata is reachable*; when it closes, the buttons
vanish. The probe fires immediately at launch, so the buttons are there the moment the
studio opens (if ltx-strata is running).

## The hand-off — stage, don't auto-run

Clicking **LTX** runs `aceTakeSendToLtx`:

1. **Transport** (`ltxDeliverAudio`) gets the audio to ltx-strata and returns a path it can
   use:
   - **Local** (host is `127.0.0.1` / `localhost` / `::1`) → the track's own **file path**,
     passed straight over (no copy).
   - **Remote** (any other host) → the audio **file is uploaded** (`POST /api/upload`,
     base64 body, original filename + extension preserved) and the **server-side path** it
     lands on is returned.
2. **Stage** → `POST /api/audio-import` with `path:<the path from step 1>`. ltx-strata
   copies the track into its `uploads\import_*.wav`, loads it into the **Audio/video drive
   card**, and toasts *"🎵 Audio imported — set your prompt/images/knobs and press
   Generate. Nothing is rendering yet."*

The key property: **staging does not start a render.** You land in ltx-strata's UI with the
track already loaded as the audio driver, free to set its prompt, images, and knobs, and
press Generate yourself. (An earlier auto-generate hand-off is kept in the source as the
`/api/generate` path but is no longer the default.)

## API contract

| Call | Body | Response |
|---|---|---|
| `GET /api/status` | — | `{running, …, staged_audio{path,src,ts}}` — used for the reachability probe |
| `POST /api/upload` | `name:<filename>\ndata:<base64>` | `{ok:true, path:"…\uploads\…", url:"…"}` |
| `POST /api/audio-import` | `path:<absolute path>` | `{ok:true}` on success, `{ok:false, error:"…"}` otherwise |

`/api/audio-import` also accepts `name:`+`data:` (base64) or a JSON `{"path":…}` body; the
bridge uses the plain `path:` form. The upload endpoint whitelists audio/video extensions
(`wav`, `mp3`, `flac`, …), so an uploaded track keeps a playable extension.

## Configuration

| ini key | Default | Meaning |
|---|---|---|
| `LtxHost` | `127.0.0.1` | ltx-strata address — this PC, or a LAN/internet host |
| `LtxPort` | `8791` | ltx-strata's HTTP port |

Point `LtxHost` at another machine to run ltx-strata off-box; the bridge automatically
switches from path-hand-off to upload-hand-off. (There's no settings UI for these yet —
edit the ini.)

## GPU coordination

The two apps also share the GPU through the [orchestrator](GPU_ORCHESTRATOR.md): each
publishes state to `%APPDATA%\gpu-orch\` and they agree on who holds the card, so a music
generation and a video render don't OOM each other. The ltx-strata side refreshes its lock
during long renders; MEQUAVAMP's PY worker does the same around each job.

## Error handling

Every failure surfaces as a console note in MEQUAVAMP rather than a crash: unreachable
host, unreadable file, upload rejected, or an import error from ltx-strata (e.g. a path it
can't find). If ltx-strata is mid-build or the endpoint isn't live yet, the import returns
a clean error and the note tells you.
