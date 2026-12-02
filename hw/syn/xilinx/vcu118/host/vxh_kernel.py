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

"""Emit a host script (.vxh) that runs a bare-metal kernel image the way
standalone rtlsim does (sim/rtlsim/main.cpp): load the flat image at
STARTUP_ADDR, the base KMU DCRs, launch, wait, flush, check the exit code.

The DCR addresses are read from the build tree's VX_types.h so the script
matches the hardware it runs on.
"""

import argparse
import os
import re
import sys


def read_defines(path):
    defs = {}
    with open(path) as f:
        for line in f:
            m = re.match(r'#define\s+(VX_\w+)\s+(\S+)', line)
            if m:
                defs[m.group(1)] = m.group(2)
    return defs


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--bin', required=True, help='flat kernel image (llvm-objcopy -O binary)')
    ap.add_argument('--types', required=True, help='VX_types.h of the build tree')
    ap.add_argument('--cores', type=int, required=True, help='total cores (NUM_CORES * NUM_CLUSTERS)')
    ap.add_argument('--threads', type=int, required=True, help='VX_CFG_NUM_THREADS')
    ap.add_argument('--startup', default='0x80000000')
    ap.add_argument('--max-cycles', default='200000000')
    ap.add_argument('--out', required=True)
    a = ap.parse_args()

    d = read_defines(a.types)

    def dcr(name):
        v = d[name]
        v = v.replace("12'h", '0x')
        return int(v, 0)

    seq = [
        ('VX_DCR_KMU_STARTUP_ADDR0', int(a.startup, 0) & 0xffffffff),
        ('VX_DCR_KMU_STARTUP_ARG0', 0), ('VX_DCR_KMU_STARTUP_ARG1', 0),
        ('VX_DCR_KMU_GRID_DIM_X', 1), ('VX_DCR_KMU_GRID_DIM_Y', 1), ('VX_DCR_KMU_GRID_DIM_Z', 1),
        ('VX_DCR_KMU_BLOCK_DIM_X', 1), ('VX_DCR_KMU_BLOCK_DIM_Y', 1), ('VX_DCR_KMU_BLOCK_DIM_Z', 1),
        ('VX_DCR_KMU_LMEM_SIZE', 0), ('VX_DCR_KMU_BLOCK_SIZE', 1),
        ('VX_DCR_KMU_WARP_STEP_X', a.threads), ('VX_DCR_KMU_WARP_STEP_Y', 0), ('VX_DCR_KMU_WARP_STEP_Z', 0),
        ('VX_DCR_KMU_CLUSTER_DIM_X', 1), ('VX_DCR_KMU_CLUSTER_DIM_Y', 1), ('VX_DCR_KMU_CLUSTER_DIM_Z', 1),
    ]

    binpath = os.path.relpath(os.path.abspath(a.bin), os.path.dirname(os.path.abspath(a.out)))
    with open(a.out, 'w') as o:
        o.write(f'# {os.path.basename(a.bin)}: bare-metal run, sim/rtlsim/main.cpp sequence\n')
        o.write('reset 1\n')
        o.write(f'load {a.startup} {binpath}\n')
        o.write('coutinit\n')
        o.write('reset 0\n')
        o.write('wait 64\n')
        for name, val in seq:
            o.write(f'dcrw 0x{dcr(name):03x} {val:#x}   # {name}\n')
        o.write('start\n')
        o.write(f'waitidle {a.max_cycles}\n')
        o.write(f'flush {a.cores}\n')
        o.write('exitcode 0\n')


if __name__ == '__main__':
    sys.exit(main())
