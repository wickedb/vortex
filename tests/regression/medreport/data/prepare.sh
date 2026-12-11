#!/bin/bash
# Fetch PneumoniaMNIST at 224x224 (MedMNIST+, CC BY 4.0) and extract the test
# split the regression reads. With --train, also retrain the model.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
npz=${NPZ:-$here/pneumoniamnist_224.npz}
if [ ! -f "$npz" ]; then
    curl -fL -o "$npz" "https://zenodo.org/records/10519652/files/pneumoniamnist_224.npz?download=1"
fi
echo "d6a3c71de1b945ea11211b03746c1fe1  $npz" | md5sum -c -
if [ "${1:-}" = "--train" ]; then
    python3 -I "$here/train_medreport.py" --data "$npz" --out "$here" --epochs 30 --dec-epochs 40
else
    python3 -I -c "
import sys, numpy as np
d = np.load(sys.argv[1], allow_pickle=False)
d['test_images'].astype(np.uint8).tofile(sys.argv[2] + '/test_images.bin')
" "$npz" "$here"
fi
