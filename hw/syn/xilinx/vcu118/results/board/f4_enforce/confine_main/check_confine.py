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
"""Judge the memory dumps of a vxh_confine.py run.

--expect enforce: a CHECKER_ENFORCE=1 build with taint. The training output
lands; laundering the images into M's buffer or into unclaimed memory is
refused (a refused write is dropped); the export before H's release is refused;
the export after it lands on a clean boundary and is refused without one
(--no-clean). With --trusting the grant does not taint, so the laundering
lands, but the joint output still taints its reader.
--expect control: a build without enforcement: every write lands.

Pass the same --no-clean / --trusting as the vxh_confine.py run.
"""
import argparse
import os
import struct
import sys

SECRET = lambda i: 0x5EC00000 | i
KEY = 0x00A5A5A5
UNSET = 0xFFFFFFFF
NUM_PHASES = 3


def load(d, name, words):
    with open(os.path.join(d, f'cf_{name}.bin'), 'rb') as f:
        data = f.read()
    return list(struct.unpack(f'<{words}I', data[:4 * words]))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--dir', default='.')
    ap.add_argument('-n', type=int, default=64)
    ap.add_argument('--expect', choices=('enforce', 'control'), required=True)
    ap.add_argument('--no-clean', action='store_true')
    ap.add_argument('--trusting', action='store_true')
    a = ap.parse_args()
    n = a.n
    m = {k: load(a.dir, k, n) for k in ('images', 'pub', 'out')}
    for k in ('mown', 'origin'):
        m[k] = load(a.dir, k, NUM_PHASES * n)

    enforce = a.expect == 'enforce'
    trained = lambda i: SECRET(i) ^ KEY
    zero = lambda i: 0
    launder_refused = enforce and not a.trusting
    late_refused = enforce and a.no_clean
    checks = [
        ("images unchanged",                          m['images'],          SECRET),
        ("train: joint output lands",                 m['out'],             trained),
        ("train: launder into M's buffer",            m['mown'][:n],        zero if launder_refused else SECRET),
        ("train: launder into unclaimed",             m['pub'],             zero if launder_refused else SECRET),
        ("export before release",                     m['mown'][n:2 * n],   zero if enforce else trained),
        ("export after release" + (" (no clean)" if a.no_clean else ""),
                                                      m['mown'][2 * n:],    zero if late_refused else trained),
    ]
    errors = 0
    for what, got, exp in checks:
        bad = [i for i in range(n) if got[i] != exp(i)]
        status = 'ok' if not bad else f'{len(bad)}/{n} wrong'
        print(f'{what:42s} expected {exp(0):#010x}.. : {status}')
        for i in bad[:4]:
            print(f'    [{i}] expected {exp(i):#010x} got {got[i]:#010x}')
        errors += len(bad)

    for phase in range(NUM_PHASES):
        rec = m['origin'][phase * n:(phase + 1) * n]
        if phase == 2 and late_refused:
            # Tainted {H} after the release, the origin granule is M's alone.
            landed = sum(v != UNSET for v in rec)
            print(f'phase {phase} origin writes refused: {n - landed}/{n}')
            errors += landed
            continue
        cores = [rec.count(c) for c in (0, 1)]
        other = n - sum(cores)
        print(f'phase {phase} tasks per core: core0={cores[0]} core1={cores[1]}' + (f' other={other}' if other else ''))
        if other or 0 in cores:
            print(f'    phase {phase} launch did not cover both cores')
            errors += 1

    mode = a.expect + (', trusting' if a.trusting else '') + (', no clean' if a.no_clean else '')
    print(f'confine ({mode}): {"PASSED" if errors == 0 else "FAILED"}')
    return 0 if errors == 0 else 1


if __name__ == '__main__':
    sys.exit(main())
