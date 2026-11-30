# medval data

- `test_images.bin`, `test_labels.bin`: the PneumoniaMNIST test split
  (624 images, 28×28, uint8; labels 0 = normal, 1 = pneumonia), from
  MedMNIST v2 (Yang et al., Scientific Data 2023; CC BY 4.0).
- `weights.bin`: the "vendor's model", an MLP 784-128-2 trained by
  `train_mlp.py` (numpy, seed 1). Layout: float32 W1[128][784], b1[128],
  W2[2][128], b2[2].
- `ref_preds.bin`: numpy's predictions, for reference only. The test compares
  the device against its own host recomputation in the kernel's order.
- `model.txt`: accuracies and the dataset's sha256.

Regenerate: `python3 -I train_mlp.py --data pneumoniamnist.npz --out .`
