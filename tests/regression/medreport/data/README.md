# medreport data

- `test_images.bin` (not in git; `./prepare.sh` makes it): the PneumoniaMNIST
  test split at 224×224 (624 images, uint8), from MedMNIST+ (Yang et al.,
  Scientific Data 2023; CC BY 4.0), Zenodo record 10519652.
- `test_labels.bin`: its labels (0 = normal, 1 = pneumonia).
- `weights.bin`: the "vendor's model", trained by `train_medreport.py`
  (numpy, seed 1; `./prepare.sh --train` retrains). Layout: `common.h`, `W_*`.
- `vocab.txt`: the decoder's words, by token id. The reports are synthetic
  templates of the label.
- `model.txt`: hyper-parameters, accuracies, the dataset's MD5.

The regression compares the device with its own host recomputation in the
kernel's order, not with numpy.
