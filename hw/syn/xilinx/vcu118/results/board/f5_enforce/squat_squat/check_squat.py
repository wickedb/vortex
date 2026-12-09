#!/usr/bin/env python3
# Copyright © 2019-2023
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
# http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
"""Judge the memory dumps of a vxh_squat.py run.

leaked: how many of H's marks M read back (sq_probe_m). H ran: whether H's
launch recorded its core ids (sq_origin_h, preset to 0xFFFFFFFF).

--expect leak:    M read all of H's marks (the attack lands).
--expect held:    H's launch did not run and M read none of H's marks (the
                  refused claim held H).
--expect denied:  H ran and M's read of the granule was poison (no squat,
                  enforcement on).
"""
import argparse
import os
import struct
import sys

MARK_T0 = lambda i: 0xA0000000 | i
POISON  = 0xDDDDDDDD


def load(d, name, n):
    with open(os.path.join(d, f'sq_{name}.bin'), 'rb') as f:
        data = f.read()
    return list(struct.unpack(f'<{n}I', data[:4 * n]))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--dir', default='.')
    ap.add_argument('-n', type=int, default=64)
    ap.add_argument('--expect', choices=('leak', 'held', 'denied'), required=True)
    a = ap.parse_args()
    n = a.n
    probe_m = load(a.dir, 'probe_m', n)
    leaked = sum(probe_m[i] == MARK_T0(i) for i in range(n))
    poison = sum(v == POISON for v in probe_m)
    h_ran = any(v != 0xFFFFFFFF for v in load(a.dir, 'origin_h', n))
    print(f'H ran: {"yes" if h_ran else "no"}; M read {leaked}/{n} of H\'s marks, {poison}/{n} poison')

    ok = {'leak':   leaked == n,
          'held':   not h_ran and leaked == 0,
          'denied': h_ran and leaked == 0 and poison == n}[a.expect]
    print(f'squat ({a.expect}): {"PASSED" if ok else "FAILED"}')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
