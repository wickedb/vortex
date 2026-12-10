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
"""Judge the memory dumps of a vxh_twotenant.py run.

--expect enforce: the checker blocks tenant 1 -- its read of the secret is
poison and its write is dropped; tenant 0's read and write, and tenant 1's
write to its own buffer, succeed (tests/regression/twotenant -L).
--expect control: a build without enforcement -- tenant 1 reads tenant 0's
data and overwrites it. Passing as control shows the isolation comes from the
checker, not from the test.
"""
import argparse
import os
import struct
import sys

SECRET  = lambda i: 0x5EC00000 | i
MARK_T0 = lambda i: 0xA0000000 | i
MARK_XT = lambda i: 0xB0000000 | i
MARK_T1 = lambda i: 0xC0000000 | i
POISON  = 0xDDDDDDDD


def load(d, name, n):
    with open(os.path.join(d, f'tt_{name}.bin'), 'rb') as f:
        data = f.read()
    return list(struct.unpack(f'<{n}I', data[:4 * n]))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--dir', default='.')
    ap.add_argument('-n', type=int, default=64)
    ap.add_argument('--expect', choices=('enforce', 'control'), required=True)
    a = ap.parse_args()
    n = a.n
    m = {k: load(a.dir, k, n) for k in ('probe0', 'origin0', 'probe1', 'origin1', 't1own', 'secret')}

    enforce = a.expect == 'enforce'
    checks = [
        ("tenant 0 reads its own secret",            'probe0', SECRET),
        ("tenant 1 reads tenant 0's secret",         'probe1', (lambda i: POISON) if enforce else MARK_T0),
        ("secret after both launches",               'secret', MARK_T0 if enforce else MARK_XT),
        ("tenant 1 writes its own buffer",           't1own',  MARK_T1),
    ]
    errors = 0
    for what, buf, exp in checks:
        bad = [i for i in range(n) if m[buf][i] != exp(i)]
        status = 'ok' if not bad else f'{len(bad)}/{n} wrong'
        print(f'{what:42s} expected {exp(0):#010x}.. : {status}')
        for i in bad[:4]:
            print(f'    [{i}] expected {exp(i):#010x} got {m[buf][i]:#010x}')
        errors += len(bad)
    for t in (0, 1):
        cores = [m[f'origin{t}'].count(c) for c in (0, 1)]
        other = n - sum(cores)
        print(f'tenant {t} tasks per core: core0={cores[0]} core1={cores[1]}' + (f' other={other}' if other else ''))
        if other or (t == 1 and 0 in cores):
            print(f'    tenant {t} launch did not cover both cores')
            errors += 1
    print(f'twotenant ({a.expect}): {"PASSED" if errors == 0 else "FAILED"}')
    return 0 if errors == 0 else 1


if __name__ == '__main__':
    sys.exit(main())
