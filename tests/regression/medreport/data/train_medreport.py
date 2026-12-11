#!/usr/bin/env python3
"""Train the larger case study's "vendor model" on PneumoniaMNIST at 224x224.

numpy only. Fixed seed. float32 throughout, as on the device.

Encoder: conv 5x5/4 pad 2 (1->8), conv 3x3/2 pad 1 (8->16), conv 3x3/2 pad 1
(16->16), ReLU after each, global average pool -> 16 features, linear head
16->2. Decoder: a GRU (hidden 32) with hard sigmoid and hard tanh, so the
device and the host compute it with no transcendental function; h0 =
hardtanh(Wi f + bi); greedy over a word vocabulary. Report targets are
synthetic templates of the label.

Writes to <out>/:
  weights.bin      float32 LE, the layout in common.h (encoder, head, decoder)
  test_images.bin  uint8: N x 224 x 224
  test_labels.bin  uint8: N
  vocab.txt        one word per line, index = token id
  model.txt        hyper-parameters, accuracies, dataset md5
"""
import argparse, hashlib
import numpy as np
from numpy.lib.stride_tricks import sliding_window_view as swv

ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
ap.add_argument("--epochs", type=int, default=12)
ap.add_argument("--dec-epochs", type=int, default=30)
ap.add_argument("--seed", type=int, default=1)
a = ap.parse_args()

S = 224
CONV = [(1, 8, 5, 4, 2), (8, 16, 3, 2, 1), (16, 16, 3, 2, 1)]  # cin, cout, k, stride, pad
F = 16
HD = 32
ED = 16
TMAX = 20
REPORTS = {
    0: "lungs are clear . no acute cardiopulmonary findings .",
    1: "patchy airspace opacity is present . findings are consistent with "
       "pneumonia . clinical correlation is recommended .",
}
words = sorted({w for r in REPORTS.values() for w in r.split()})
VOCAB = ["<bos>", "<eos>"] + words
TOK = {w: i for i, w in enumerate(VOCAB)}
V = len(VOCAB)
TGT = {c: [TOK[w] for w in r.split()] + [TOK["<eos>"]] for c, r in REPORTS.items()}
assert max(len(t) for t in TGT.values()) <= TMAX

d = np.load(a.data, allow_pickle=False)
md5 = hashlib.md5(open(a.data, "rb").read()).hexdigest()
X = {s: d[s + "_images"] for s in ("train", "val", "test")}
Y = {s: d[s + "_labels"].ravel().astype(np.int64) for s in ("train", "val", "test")}
rng = np.random.default_rng(a.seed)


def he(shape, fan):
    return (rng.standard_normal(shape) * np.sqrt(2.0 / fan)).astype(np.float32)


P = {}
for i, (ci, co, k, s, p) in enumerate(CONV):
    P[f"c{i}w"] = he((co, ci, k, k), ci * k * k)
    P[f"c{i}b"] = np.zeros(co, np.float32)
P["hw"] = he((2, F), F)
P["hb"] = np.zeros(2, np.float32)


def conv_fwd(x, w, b, s, p):
    n, c, hh, ww = x.shape
    co, _, k, _ = w.shape
    ho = (hh + 2 * p - k) // s + 1
    xp = np.pad(x, ((0, 0), (0, 0), (p, p), (p, p)))
    win = swv(xp, (k, k), axis=(2, 3))[:, :, ::s, ::s][:, :, :ho, :ho]  # n c ho wo k k
    cols = win.transpose(0, 2, 3, 1, 4, 5).reshape(n, ho, ho, c * k * k)
    out = cols @ w.reshape(co, -1).T + b
    return out.transpose(0, 3, 1, 2), (cols, xp.shape, ho)


def conv_bwd(dout, cache, w, s, p, need_dx):
    cols, xps, ho = cache
    co, c, k, _ = w.shape
    do = dout.transpose(0, 2, 3, 1)  # n ho wo co
    dw = (do.reshape(-1, co).T @ cols.reshape(-1, c * k * k)).reshape(w.shape)
    db = do.sum((0, 1, 2))
    if not need_dx:
        return None, dw, db
    dcols = (do @ w.reshape(co, -1)).reshape(do.shape[0], ho, ho, c, k, k)
    dxp = np.zeros(xps, np.float32)
    for ky in range(k):
        for kx in range(k):
            dxp[:, :, ky:ky + s * ho:s, kx:kx + s * ho:s] += dcols[:, :, :, :, ky, kx].transpose(0, 3, 1, 2)
    return dxp[:, :, p:xps[2] - p, p:xps[3] - p], dw, db


def encode(xb, train=False):
    h = (xb.astype(np.float32) * np.float32(1.0 / 255.0))[:, None]
    caches = []
    for i, (ci, co, k, s, p) in enumerate(CONV):
        z, cc = conv_fwd(h, P[f"c{i}w"], P[f"c{i}b"], s, p)
        caches.append((cc, z))
        h = np.maximum(z, 0)
    feat = h.mean((2, 3))
    return feat, caches, h.shape


def adam(params, grads, st, t, lr):
    for k, g in grads.items():
        m, v = st.setdefault(k, (np.zeros_like(g), np.zeros_like(g)))
        m = 0.9 * m + 0.1 * g
        v = 0.999 * v + 0.001 * g * g
        st[k] = (m, v)
        params[k] -= (lr * (m / (1 - 0.9 ** t)) / (np.sqrt(v / (1 - 0.999 ** t)) + 1e-8)).astype(np.float32)


def classify(xs):
    out = []
    for i in range(0, len(xs), 128):
        f, _, _ = encode(xs[i:i + 128])
        out.append(f)
    f = np.concatenate(out)
    return f, (f @ P["hw"].T + P["hb"]).argmax(1)


# 1. Encoder and head.
st, t, best = {}, 0, (-1, None, -1)
for ep in range(a.epochs):
    idx = rng.permutation(len(X["train"]))
    for b0 in range(0, len(idx), 64):
        bi = idx[b0:b0 + 64]
        feat, caches, hs = encode(X["train"][bi], True)
        logits = feat @ P["hw"].T + P["hb"]
        pr = np.exp(logits - logits.max(1, keepdims=True)); pr /= pr.sum(1, keepdims=True)
        dl = pr; dl[np.arange(len(bi)), Y["train"][bi]] -= 1; dl /= len(bi)
        g = {"hw": dl.T @ feat, "hb": dl.sum(0)}
        dh = np.broadcast_to((dl @ P["hw"])[:, :, None, None] / (hs[2] * hs[3]), hs).astype(np.float32)
        for i in reversed(range(len(CONV))):
            cc, z = caches[i]
            dz = dh * (z > 0)
            dx, g[f"c{i}w"], g[f"c{i}b"] = conv_bwd(dz, cc, P[f"c{i}w"], CONV[i][3], CONV[i][4], i > 0)
            dh = dx
        t += 1
        adam(P, g, st, t, 2e-3)
    _, pv = classify(X["val"])
    acc = (pv == Y["val"]).mean()
    print(f"enc epoch {ep} val {acc:.4f}", flush=True)
    if acc > best[0]:
        best = (acc, {k: v.copy() for k, v in P.items()}, ep)
P.update(best[1])
enc_epoch = best[2]

# 2. Decoder on the frozen encoder's features, teacher forcing.
ftr, _ = classify(X["train"])
fva, _ = classify(X["val"])
D = {"Wi": he((HD, F), F), "bi": np.zeros(HD, np.float32), "E": (rng.standard_normal((V, ED)) * 0.3).astype(np.float32)}
for gname in ("z", "r", "n"):
    D["W" + gname] = he((HD, ED), ED)
    D["U" + gname] = he((HD, HD), HD) * 0.5
    D["b" + gname] = np.zeros(HD, np.float32)
D["Wo"] = he((V, HD), HD)
D["bo"] = np.zeros(V, np.float32)


def hsig(x): return np.clip(0.2 * x + 0.5, 0, 1).astype(np.float32)
def dhsig(x): return ((x > -2.5) & (x < 2.5)).astype(np.float32) * 0.2
def htanh(x): return np.clip(x, -1, 1).astype(np.float32)
def dhtanh(x): return ((x > -1) & (x < 1)).astype(np.float32)


def dec_greedy(f):
    h = htanh(f @ D["Wi"].T + D["bi"])
    tok = np.zeros(len(f), np.int64)
    out = np.full((len(f), TMAX), -1)
    done = np.zeros(len(f), bool)
    for s in range(TMAX):
        x = D["E"][tok]
        z = hsig(x @ D["Wz"].T + h @ D["Uz"].T + D["bz"])
        r = hsig(x @ D["Wr"].T + h @ D["Ur"].T + D["br"])
        n = htanh(x @ D["Wn"].T + (r * h) @ D["Un"].T + D["bn"])
        h = (1 - z) * n + z * h
        tok = (h @ D["Wo"].T + D["bo"]).argmax(1)
        out[~done, s] = tok[~done]
        done |= tok == TOK["<eos>"]
    return out


def report_ok(out, y):
    return np.array([list(o[:len(TGT[c])]) == TGT[c] for o, c in zip(out, y)])


st, t, dbest = {}, 0, (-1, None, -1)
for ep in range(a.dec_epochs):
    idx = rng.permutation(len(ftr))
    for b0 in range(0, len(idx), 64):
        bi = idx[b0:b0 + 64]
        f, y = ftr[bi], Y["train"][bi]
        L = max(len(TGT[c]) for c in y)
        tg = np.full((len(bi), L), -1)
        for j, c in enumerate(y):
            tg[j, :len(TGT[c])] = TGT[c]
        inp = np.concatenate([np.zeros((len(bi), 1), np.int64), np.where(tg[:, :-1] < 0, 0, tg[:, :-1])], 1)
        a0 = f @ D["Wi"].T + D["bi"]
        h = htanh(a0)
        cache = []
        g = {k: np.zeros_like(v) for k, v in D.items()}
        dhs = []
        for s in range(L):
            x = D["E"][inp[:, s]]
            az = x @ D["Wz"].T + h @ D["Uz"].T + D["bz"]
            ar = x @ D["Wr"].T + h @ D["Ur"].T + D["br"]
            z, r = hsig(az), hsig(ar)
            an = x @ D["Wn"].T + (r * h) @ D["Un"].T + D["bn"]
            n = htanh(an)
            hn = (1 - z) * n + z * h
            lo = hn @ D["Wo"].T + D["bo"]
            pr = np.exp(lo - lo.max(1, keepdims=True)); pr /= pr.sum(1, keepdims=True)
            m = tg[:, s] >= 0
            dl = pr * m[:, None]; dl[np.arange(len(bi))[m], tg[m, s]] -= 1; dl /= max(1, m.sum())
            g["Wo"] += dl.T @ hn; g["bo"] += dl.sum(0)
            cache.append((x, h, az, ar, an, z, r, n, dl))
            h = hn
        dh = np.zeros_like(h)
        for s in reversed(range(L)):
            x, hp, az, ar, an, z, r, n, dl = cache[s]
            dh = dh + dl @ D["Wo"]
            dn = dh * (1 - z) * dhtanh(an)
            dz = dh * (hp - n) * dhsig(az)
            dhp = dh * z
            g["Wn"] += dn.T @ x; g["Un"] += dn.T @ (r * hp); g["bn"] += dn.sum(0)
            drh = dn @ D["Un"]
            dr = drh * hp * dhsig(ar)
            dhp += drh * r
            g["Wz"] += dz.T @ x; g["Uz"] += dz.T @ hp; g["bz"] += dz.sum(0)
            g["Wr"] += dr.T @ x; g["Ur"] += dr.T @ hp; g["br"] += dr.sum(0)
            dhp += dz @ D["Uz"] + dr @ D["Ur"]
            dx = dn @ D["Wn"] + dz @ D["Wz"] + dr @ D["Wr"]
            np.add.at(g["E"], inp[:, s], dx)
            dh = dhp
        da0 = dh * dhtanh(a0)
        g["Wi"] += da0.T @ f; g["bi"] += da0.sum(0)
        t += 1
        adam(D, g, st, t, 3e-3)
    ok = report_ok(dec_greedy(fva), Y["val"]).mean()
    print(f"dec epoch {ep} val report-exact {ok:.4f}", flush=True)
    if ok > dbest[0]:
        dbest = (ok, {k: v.copy() for k, v in D.items()}, ep)
D.update(dbest[1])

fte, pte = classify(X["test"])
cls_acc = (pte == Y["test"]).mean()
rep = dec_greedy(fte)
rep_ok = report_ok(rep, Y["test"]).mean()
lens = (rep >= 0).sum(1)

order = [P["c0w"], P["c0b"], P["c1w"], P["c1b"], P["c2w"], P["c2b"], P["hw"], P["hb"],
         D["Wi"], D["bi"], D["E"],
         D["Wz"], D["Uz"], D["bz"], D["Wr"], D["Ur"], D["br"], D["Wn"], D["Un"], D["bn"],
         D["Wo"], D["bo"]]
blob = b"".join(np.ascontiguousarray(x, np.float32).tobytes() for x in order)
open(f"{a.out}/weights.bin", "wb").write(blob)
X["test"].astype(np.uint8).tofile(f"{a.out}/test_images.bin")
Y["test"].astype(np.uint8).tofile(f"{a.out}/test_labels.bin")
open(f"{a.out}/vocab.txt", "w").write("\n".join(VOCAB) + "\n")
open(f"{a.out}/model.txt", "w").write(
    f"conv={CONV} feat={F} gru_hidden={HD} embed={ED} vocab={V} tmax={TMAX} seed={a.seed}\n"
    f"enc_epochs={a.epochs} best_enc_epoch={enc_epoch} val_acc={best[0]:.4f} test_acc={cls_acc:.4f} "
    f"test_correct={int((pte == Y['test']).sum())}/{len(pte)}\n"
    f"dec_epochs={a.dec_epochs} best_dec_epoch={dbest[2]} val_report_exact={dbest[0]:.4f} "
    f"test_report_exact={rep_ok:.4f} report_len min/mean/max={lens.min()}/{lens.mean():.2f}/{lens.max()}\n"
    f"weights_floats={len(blob) // 4}\n"
    f"dataset=pneumoniamnist_224.npz md5={md5}\n")
print(open(f"{a.out}/model.txt").read())
