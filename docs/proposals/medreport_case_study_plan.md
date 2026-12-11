# A larger case study: `medreport`

Status: plan, 11 Dec 2026. Answers review item 9: "Kernels unchanged" is
shown only on a 28×28 MLP (`medval`), and a host that can download nothing
tainted cannot obviously drive autoregressive decoding.

## What it shows that `medval` does not

| | `medval` | `medreport` |
|---|---|---|
| Images | 624 × 28×28 (489 KB, one granule) | 624 × 224×224 (31 MB, 32 granules of 20 patients) |
| Model | MLP 784-128-2, one launch | CNN (3 conv) + GRU report decoder |
| Launches | 2 | per batch of 64: 4 encoder launches + up to T decode steps |
| Intermediates | none | activations in joint {M, H} scratch, across launches |
| Host loop | fixed | data-dependent: decoding stops at each report's end token |
| Revocation | H's whole epoch | also one granule (20 patients) narrowed, the rest unchanged |

## Scenario

H (tenant 0, the hospital) owns the PneumoniaMNIST test split at 224×224
(MedMNIST+, Zenodo 10519652, `pneumoniamnist_224.npz`, MD5
`d6a3c71de1b945ea11211b03746c1fe1`) and grants M a confined read. M
(tenant 1, the vendor) owns a model that writes a short structured report
per X-ray. The reports go to H; M receives only the aggregate accuracy,
which H releases.

The model, trained with numpy on the training split (fixed seed):

- Encoder: conv 5×5/4 (1→8) → conv 3×3/2 (8→16) → conv 3×3/2 (16→16),
  ReLU after each, global average pool → 16 features; a linear head gives
  the class. About 2 M multiply-adds per image.
- Decoder: a GRU (hidden 32) over a word vocabulary, initialised from the
  features, greedy. Reports are synthetic templates of the label, of
  different lengths (normal reports are shorter). The decoder's quality is
  not the point; its loop is.

## How the host drives a loop it cannot see

The end-of-report flags are tainted (joint, derived from H's images), so M's
host cannot download them. The plan's claim, to be measured:

1. **Fixed bound (the default).** The host launches T_max decode steps for
   every batch; a thread whose report has ended returns at once. The host's
   control flow depends on nothing confined: it reveals T_max and the batch
   count, both public.
2. **On-device loop (`-P`).** One launch runs all steps, with a grid barrier
   between them; it exits when every report in the batch has ended. The
   host sees only the launch's completion time (the timing channel the
   paper already states).
3. **Control (`-E`).** The host tries to download the batch's "all done"
   word after each step to stop early. Under the checker the download is
   refused (poison), so the loop cannot end early; with the checker off, it
   succeeds, and the step at which it stops leaks the longest report's
   length per batch.

Measured: cycles and launches for 1 and 2 against the early-exit loop of the
checker-off control, so the paper can give the cost of not seeing the loop.

## Checks (each with a control)

- Every class and every report token equals the host's recomputation in the
  kernel's order (no FMA), for all 624 images (SimX) and a subset (rtlsim,
  xrtsim).
- M downloads images, activations, flags or reports: refused.
- M's kernel copies pixels or features into M's own buffer (`-A`): dropped.
- H narrows its grant on one image granule (20 patients) mid-study: those
  patients' next reports derive only from poison, the other 604 are
  unchanged. H's epoch revoke: everything poison.
- H downloads the reports after M leaves them; M downloads the aggregate
  after H leaves it.
- Taint off (`--checker-taint` off / `VX_CHECKER_TAINT=0`): the launder and
  the early-exit download succeed.

## Runs

- SimX, 2 cores (the evaluation's configuration): n = 624, base vs full arm
  for the overhead; all modes.
- rtlsim L2+L3 and xrtsim: a subset (n = 32), all modes, verdicts equal to
  SimX.
- No FPGA run (no command processor on the board).

## Files

- `tests/regression/medreport/` (kernel, host, `data/` with the training
  script, weights, the 224×224 test split, `model.txt`).
- `eval/results/medreport/`.
