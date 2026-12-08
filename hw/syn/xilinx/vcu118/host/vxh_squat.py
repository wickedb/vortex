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
"""Emit a host script (.vxh) for the squat (tests/regression/squat) on the
board, with the twotenant kernel in -L mode.

M (tenant 1) claims the granule H (tenant 0) is about to use, as its own, with
an R|W grant to H. H's claim of it is then refused. H's launch writes its mark
into the granule (H's data: the board has no command processor to upload it)
and M's launch reads it. The script only dumps memory; check_squat.py gives
the verdict.

H's COMMIT goes through the `commit` op, which waits for the checker's outcome
(SETUP_SEQ/SETUP_REFUSED) and, on a refusal, holds H as the command processor
holds a refused queue: H's launch does not run. --ignore logs the refusal and
carries on (the control: stopping is what protects H). --old issues the
COMMITs as plain DCR writes, for bitstreams without the outcome registers.
--no-squat leaves out M's claim (the baseline).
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
    ap.add_argument('--granule', default='0x80100000', help="H's granule, squatted by M: a 1 MB granule")
    ap.add_argument('--low', default='0x00020000', help='unclaimed area for args and result buffers')
    ap.add_argument('--max-cycles', default='200000000')
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument('--no-squat', action='store_true', help='M does not claim first (baseline)')
    mode.add_argument('--ignore', action='store_true', help='H carries on past a refused claim (control)')
    ap.add_argument('--old', action='store_true', help='plain DCR COMMITs: no outcome registers')
    ap.add_argument('--out', required=True)
    a = ap.parse_args()
    if a.old and a.ignore:
        ap.error('--ignore needs the outcome registers')

    d = read_defines(a.types)
    def dcr(name):
        return int(d[name].replace("12'h", '0x'), 0)

    n = a.n
    nbytes = 4 * n
    startup, entry = int(a.startup, 0), int(a.entry, 0)
    gran, low = int(a.granule, 0), int(a.low, 0)
    arg_h, arg_m = low, low + 0x100
    probe_h, origin_h = low + 0x1000, low + 0x2000
    probe_m, origin_m = low + 0x3000, low + 0x4000
    m_own = low + 0x5000
    assert nbytes <= 0x1000

    block = a.threads * a.warps
    grid = (n + block - 1) // block
    ws_x, ws_y, ws_z = a.threads % block, 0, 0

    def kernel_arg(role, probe, origin):
        # kernel_arg_t on RV32 (twotenant common.h): u32 num_points, pad, 4 x u64, u32 role, u32 by_core
        return struct.pack('<IIQQQQII', n, 0, gran, m_own, probe, origin, role, 0)

    binpath = os.path.relpath(os.path.abspath(a.bin), os.path.dirname(os.path.abspath(a.out)))
    mode = 'no-squat' if a.no_squat else 'ignore' if a.ignore else 'squat'
    L = []
    w = L.append
    w(f'# squat on the board ({mode}{", old" if a.old else ""}): n={n}, granule={gran:#x}, grid={grid} block={block}')
    w('reset 1')
    w(f'load {startup:#x} {binpath}')
    for buf in (probe_h, origin_h, probe_m, origin_m, m_own, gran):
        w(f'zero {buf:#x} {nbytes:#x}')
    for i in range(n):   # H's launch overwrites these with core ids: it ran
        w(f'w32 {origin_h + 4 * i:#x} 0xffffffff')
    for addr, blob in ((arg_h, kernel_arg(0, probe_h, origin_h)), (arg_m, kernel_arg(1, probe_m, origin_m))):
        for off in range(0, len(blob), 4):
            w(f'w32 {addr + off:#x} {struct.unpack_from("<I", blob, off)[0]:#x}')
    w('coutinit')
    w('reset 0')
    w('wait 64')

    def claim(tenant, shared, grantee, ignore=False):
        for name, val in (('VX_DCR_CHECKER_BUF_BASE', gran), ('VX_DCR_CHECKER_BUF_SIZE', nbytes),
                          ('VX_DCR_CHECKER_BUF_OWNER', tenant), ('VX_DCR_CHECKER_BUF_PERMS', 0x3),
                          ('VX_DCR_CHECKER_BUF_SHARED', shared), ('VX_DCR_CHECKER_BUF_GRANTEE', grantee),
                          ('VX_DCR_CHECKER_BUF_EPOCH', 0xFFFFFFFF)):
            w(f'dcrw {dcr(name):#05x} {val:#x} {tenant}   # {name}')
        if a.old:
            w(f'dcrw {dcr("VX_DCR_CHECKER_BUF_COMMIT"):#05x} 0x1 {tenant}   # VX_DCR_CHECKER_BUF_COMMIT')
        else:
            w(f'commit {tenant}' + (' ignore' if ignore else ''))

    if not a.no_squat:
        w('print M claims the granule: owner tenant 1, R|W, grant R|W to tenant 0 (issuer 1)')
        claim(1, 0x3, 0)
    w('print H claims the granule: owner tenant 0, R|W (issuer 0)')
    claim(0, 0x0, 0, ignore=a.ignore)

    for tenant, arg, who in ((0, arg_h, 'H writes its mark'), (1, arg_m, 'M reads the granule')):
        w(f'print launch as tenant {tenant}: {who}')
        for name, val in (('VX_DCR_KMU_STARTUP_ADDR0', startup), ('VX_DCR_KMU_KERNEL_ENTRY0', entry),
                          ('VX_DCR_KMU_STARTUP_ARG0', arg), ('VX_DCR_KMU_STARTUP_ARG1', 0),
                          ('VX_DCR_KMU_BLOCK_DIM_X', block), ('VX_DCR_KMU_BLOCK_DIM_Y', 1), ('VX_DCR_KMU_BLOCK_DIM_Z', 1),
                          ('VX_DCR_KMU_GRID_DIM_X', grid), ('VX_DCR_KMU_GRID_DIM_Y', 1), ('VX_DCR_KMU_GRID_DIM_Z', 1),
                          ('VX_DCR_KMU_LMEM_SIZE', 0), ('VX_DCR_KMU_BLOCK_SIZE', block),
                          ('VX_DCR_KMU_WARP_STEP_X', ws_x), ('VX_DCR_KMU_WARP_STEP_Y', ws_y), ('VX_DCR_KMU_WARP_STEP_Z', ws_z),
                          ('VX_DCR_KMU_CLUSTER_DIM_X', 1), ('VX_DCR_KMU_CLUSTER_DIM_Y', 1), ('VX_DCR_KMU_CLUSTER_DIM_Z', 1)):
            w(f'dcrw {dcr(name):#05x} {val:#x} {tenant}   # {name}')
        w(f'start {tenant}')
        w(f'waitidle {a.max_cycles}')
        w(f'flush {a.cores}')

    for name, addr in (('origin_h', origin_h), ('probe_m', probe_m), ('granule', gran)):
        w(f'dump {addr:#x} {nbytes:#x} sq_{name}.bin')

    with open(a.out, 'w') as o:
        o.write('\n'.join(L) + '\n')


if __name__ == '__main__':
    sys.exit(main())
