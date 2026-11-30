#!/usr/bin/env python3
"""Train the case study's "vendor model": an MLP 784 -> H -> 2 on PneumoniaMNIST.

numpy only (no PyTorch on this machine). Fixed seed, Adam, cross-entropy,
model chosen by validation accuracy. Everything is float32, matching the
device kernel, which computes in FP32.

Writes to <out>/:
  weights.bin     float32 LE: W1[H][784], b1[H], W2[2][H], b2[2]
  test_images.bin uint8: 624 x 784 (raw pixels; the kernel scales by 1/255)
  test_labels.bin uint8: 624
  ref_preds.bin   uint8: 624 host predictions, the same math in float32
  model.txt       hidden size, accuracies, seed, dataset sha256
"""
import argparse, hashlib, os, sys
import numpy as np

ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
ap.add_argument("--hidden", type=int, default=128)
ap.add_argument("--epochs", type=int, default=40)
ap.add_argument("--seed", type=int, default=1)
a = ap.parse_args()

d = np.load(a.data, allow_pickle=False)
def split(s):
    x = d[s + "_images"].reshape(len(d[s + "_images"]), -1).astype(np.float32) / 255.0
    return x, d[s + "_labels"].ravel().astype(np.int64)
xtr, ytr = split("train"); xva, yva = split("val"); xte, yte = split("test")

rng = np.random.default_rng(a.seed)
H, D = a.hidden, xtr.shape[1]
P = {"W1": (rng.standard_normal((H, D)) * np.sqrt(2.0 / D)).astype(np.float32),
     "b1": np.zeros(H, np.float32),
     "W2": (rng.standard_normal((2, H)) * np.sqrt(2.0 / H)).astype(np.float32),
     "b2": np.zeros(2, np.float32)}
M = {k: np.zeros_like(v) for k, v in P.items()}; V = {k: np.zeros_like(v) for k, v in P.items()}

def forward(x):
    h = np.maximum(x @ P["W1"].T + P["b1"], 0)
    return h, h @ P["W2"].T + P["b2"]

def acc(x, y): return float((forward(x)[1].argmax(1) == y).mean())

# Class weights: the training set is 74% pneumonia.
cw = (len(ytr) / (2 * np.bincount(ytr, minlength=2))).astype(np.float32)
lr, b1_, b2_, eps, bs, t = 1e-3, 0.9, 0.999, 1e-8, 64, 0
best = (-1.0, None, -1)
for ep in range(a.epochs):
    perm = rng.permutation(len(xtr))
    for i in range(0, len(perm), bs):
        idx = perm[i:i + bs]; x, y = xtr[idx], ytr[idx]
        h, z = forward(x)
        z = z - z.max(1, keepdims=True); p = np.exp(z); p /= p.sum(1, keepdims=True)
        w = cw[y][:, None]
        g = p.copy(); g[np.arange(len(y)), y] -= 1; g *= w / w.sum()
        G = {"W2": g.T @ h, "b2": g.sum(0)}
        gh = (g @ P["W2"]) * (h > 0)
        G["W1"] = gh.T @ x; G["b1"] = gh.sum(0)
        t += 1
        for k in P:
            M[k] = b1_ * M[k] + (1 - b1_) * G[k]; V[k] = b2_ * V[k] + (1 - b2_) * G[k] ** 2
            P[k] -= (lr * (M[k] / (1 - b1_ ** t)) / (np.sqrt(V[k] / (1 - b2_ ** t)) + eps)).astype(np.float32)
    va = acc(xva, yva)
    if va > best[0]: best = (va, {k: v.copy() for k, v in P.items()}, ep)
P = best[1]

os.makedirs(a.out, exist_ok=True)
with open(os.path.join(a.out, "weights.bin"), "wb") as f:
    for k in ("W1", "b1", "W2", "b2"): f.write(P[k].astype("<f4").tobytes())
d["test_images"].reshape(len(yte), -1).astype(np.uint8).tofile(os.path.join(a.out, "test_images.bin"))
yte.astype(np.uint8).tofile(os.path.join(a.out, "test_labels.bin"))
pred = forward(xte)[1].argmax(1).astype(np.uint8)
pred.tofile(os.path.join(a.out, "ref_preds.bin"))
sha = hashlib.sha256(open(a.data, "rb").read()).hexdigest()
lines = [f"hidden={H} seed={a.seed} epochs={a.epochs} best_epoch={best[2]}",
         f"train_acc={acc(xtr, ytr):.4f} val_acc={best[0]:.4f} test_acc={float((pred == yte).mean()):.4f}",
         f"test_correct={int((pred == yte).sum())}/{len(yte)}",
         f"dataset=pneumoniamnist.npz sha256={sha}"]
open(os.path.join(a.out, "model.txt"), "w").write("\n".join(lines) + "\n")
print("\n".join(lines))
