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
"""Emit a host script (.vxh) for tests/regression/twotenant in -L mode (one
launch per tenant) on the board's memory windows.

Tenant 0 claims `secret` over the checker's DCR setup path and launches first;
tenant 1 launches second and tries to read and overwrite it. The tenant of a
launch is the issuer of its launch-register writes (VX_CFG_CHECKER_TENANT_FROM_LAUNCH).

The checker covers 1 MB granules and the board has one granule that holds
neither code, stacks nor the IO page: CODE + 1 MB. So `secret` is the one
claimed buffer, and tenant 1's own buffer is unclaimed (it must still land).
The script only dumps memory; check_twotenant.py gives the verdict.
"""
import argparse
import os
import re
import struct
import sys

SECRET = lambda i: 0x5EC00000 | i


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
    ap.add_argument('--bin', required=True, help='flat twotenant kernel image (llvm-objcopy -O binary)')
    ap.add_argument('--types', required=True, help='VX_types.h of the build tree')
    ap.add_argument('--cores', type=int, required=True)
    ap.add_argument('--warps', type=int, required=True)
    ap.add_argument('--threads', type=int, required=True)
    ap.add_argument('-n', type=int, default=64, help='words per buffer')
    ap.add_argument('--startup', default='0x80000000')
    ap.add_argument('--entry', required=True,
                    help='kernel entry PC (KERNEL_ENTRY): kernel_main, e.g. `llvm-nm kernel.elf | grep " kernel_main$"`')
    ap.add_argument('--secret', default='0x80100000', help='claimed buffer: a granule-aligned 1 MB granule')
    ap.add_argument('--low', default='0x00020000', help='unclaimed area for args and result buffers')
    ap.add_argument('--max-cycles', default='200000000')
    ap.add_argument('--out', required=True)
    a = ap.parse_args()

    d = read_defines(a.types)
    def dcr(name):
        return int(d[name].replace("12'h", '0x'), 0)

    n = a.n
    nbytes = 4 * n
    startup, entry = int(a.startup, 0), int(a.entry, 0)
    secret, low = int(a.secret, 0), int(a.low, 0)
    arg0, arg1 = low, low + 0x100
    probe0, origin0 = low + 0x1000, low + 0x2000
    probe1, origin1 = low + 0x3000, low + 0x4000
    t1own = low + 0x5000
    assert nbytes <= 0x1000

    # The runtime's launch: vx_device_max_occupancy_grid (1D: block = threads * warps)
    # then prepare_kernel_launch_params.
    block = a.threads * a.warps
    grid = (n + block - 1) // block
    ws_x, ws_y, ws_z = a.threads % block, 0, 0

    def kernel_arg(role, probe, origin):
        # kernel_arg_t on RV32 (common.h): u32 num_points, pad, 4 x u64, u32 role, u32 by_core
        return struct.pack('<IIQQQQII', n, 0, secret, t1own, probe, origin, role, 0)

    binpath = os.path.relpath(os.path.abspath(a.bin), os.path.dirname(os.path.abspath(a.out)))
    L = []
    w = L.append
    w(f'# twotenant -L on the board: n={n}, secret={secret:#x} (tenant 0), grid={grid} block={block}')
    w('reset 1')
    w(f'load {startup:#x} {binpath}')
    for buf in (probe0, origin0, probe1, origin1, t1own, secret):
        w(f'zero {buf:#x} {nbytes:#x}')
    for i in range(n):
        w(f'w32 {secret + 4 * i:#x} {SECRET(i):#x}')
    for addr, blob in ((arg0, kernel_arg(0, probe0, origin0)), (arg1, kernel_arg(1, probe1, origin1))):
        for off in range(0, len(blob), 4):
            w(f'w32 {addr + off:#x} {struct.unpack_from("<I", blob, off)[0]:#x}')
    w('coutinit')
    w('reset 0')
    w('wait 64')

    w('print claim: secret -> tenant 0, R|W, no expiry (issuer 0)')
    for name, val in (('VX_DCR_CHECKER_BUF_BASE', secret), ('VX_DCR_CHECKER_BUF_SIZE', nbytes),
                      ('VX_DCR_CHECKER_BUF_OWNER', 0), ('VX_DCR_CHECKER_BUF_PERMS', 0x3),
                      ('VX_DCR_CHECKER_BUF_EPOCH', 0xFFFFFFFF), ('VX_DCR_CHECKER_BUF_COMMIT', 1)):
        w(f'dcrw {dcr(name):#05x} {val:#x} 0   # {name}')

    for tenant, arg in ((0, arg0), (1, arg1)):
        w(f'print launch as tenant {tenant}')
        for name, val in (('VX_DCR_KMU_STARTUP_ADDR0', startup), ('VX_DCR_KMU_KERNEL_ENTRY0', entry),
                          ('VX_DCR_KMU_STARTUP_ARG0', arg), ('VX_DCR_KMU_STARTUP_ARG1', 0),
                          ('VX_DCR_KMU_BLOCK_DIM_X', block), ('VX_DCR_KMU_BLOCK_DIM_Y', 1), ('VX_DCR_KMU_BLOCK_DIM_Z', 1),
                          ('VX_DCR_KMU_GRID_DIM_X', grid), ('VX_DCR_KMU_GRID_DIM_Y', 1), ('VX_DCR_KMU_GRID_DIM_Z', 1),
                          ('VX_DCR_KMU_LMEM_SIZE', 0), ('VX_DCR_KMU_BLOCK_SIZE', block),
                          ('VX_DCR_KMU_WARP_STEP_X', ws_x), ('VX_DCR_KMU_WARP_STEP_Y', ws_y), ('VX_DCR_KMU_WARP_STEP_Z', ws_z),
                          ('VX_DCR_KMU_CLUSTER_DIM_X', 1), ('VX_DCR_KMU_CLUSTER_DIM_Y', 1), ('VX_DCR_KMU_CLUSTER_DIM_Z', 1)):
            w(f'dcrw {dcr(name):#05x} {val:#x} {tenant}   # {name}')
        w('start')
        w(f'waitidle {a.max_cycles}')
        w(f'flush {a.cores}')

    for name, addr in (('probe0', probe0), ('origin0', origin0), ('probe1', probe1),
                       ('origin1', origin1), ('t1own', t1own), ('secret', secret)):
        w(f'dump {addr:#x} {nbytes:#x} tt_{name}.bin')

    with open(a.out, 'w') as o:
        o.write('\n'.join(L) + '\n')


if __name__ == '__main__':
    sys.exit(main())
