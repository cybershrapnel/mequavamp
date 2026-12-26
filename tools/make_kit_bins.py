# Convert torch-only chain inputs to raw binaries the C++ kernel can read.
#   silence_ref.bin : magic "MQSIL001" + u32 frames + u32 dim(64) + [frames,64] f32
#                     (from acestep-v15-turbo/silence_latent.pt, [1,frames,64] layout)
#   x0_seed0.bin    : numpy default_rng(0).standard_normal((1,250,64)) f32 — the
#                     EXACT init noise of verify_chain.py, for C++ chain parity tests.
import os, struct
import numpy as np
import torch

SILENCE = r"J:\AceStep\models\acestep-v15-turbo\silence_latent.pt"
OUTDIR = r"J:\AceStep\onnx-community\verify"
os.makedirs(OUTDIR, exist_ok=True)

sil = torch.load(SILENCE, map_location="cpu", weights_only=True).float().numpy()
print("loaded", SILENCE, "shape", sil.shape)
if sil.ndim == 2:
    sil = sil.T[None]
elif sil.shape[1] == 64:
    sil = np.transpose(sil, (0, 2, 1))
sil = np.ascontiguousarray(sil, dtype=np.float32)
assert sil.shape[0] == 1 and sil.shape[2] == 64, sil.shape
frames = sil.shape[1]

out = os.path.join(OUTDIR, "silence_ref.bin")
with open(out, "wb") as f:
    f.write(b"MQSIL001")
    f.write(struct.pack("<II", frames, 64))
    f.write(sil.tobytes())
print("wrote", out, frames, "frames,", os.path.getsize(out), "bytes")

rng = np.random.default_rng(0)
x = rng.standard_normal((1, 250, 64), dtype=np.float32)
xbin = os.path.join(OUTDIR, "x0_seed0.bin")
x.tofile(xbin)
print("wrote", xbin, x.nbytes, "bytes; x[0,0,:4] =", x[0, 0, :4])
print("=== kits done ===")
