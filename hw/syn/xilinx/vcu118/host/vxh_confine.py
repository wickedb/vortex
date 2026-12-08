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
"""Emit a host script (.vxh) for tests/regression/confine in -L mode (every
phase is M's own launch) on the board's memory windows.

H (tenant 0) grants M (tenant 1) a confined read of its images. M trains
(reads the images, writes the joint output), tries to launder the images into
its own buffer and into unclaimed memory, exports the joint output before H
releases it, then again after H leaves the output's owner set, on a clean
boundary.

The checker covers 1 MB granules and the board has four: LOW (IO page, args),
CODE, CODE + 1 MB and the stack granule. So the buffers are packed by policy:

  images  CODE + 1 MB             owner H, RW, confined R grant to M
  mown    CODE granule            owner M, RWX: in -L only M launches, so only
                                  M fetches the code
  out     stack granule, below    owner M, co-owner H, RW. The stack slices
  origin  the stack slices        themselves are judged by the fixed stack rule
  pub     LOW                     unclaimed

H's leave of `out` therefore also releases `origin`. With --no-clean, phase 2
runs tainted {H} and its origin writes are refused too. The script only dumps
memory; check_confine.py gives the verdict.
"""
import argparse
import os
import re
import struct
import sys

SECRET = lambda i: 0x5EC00000 | i
TENANT_H, TENANT_M = 0, 1
NUM_PHASES = 3
PERM_R, PERM_W, PERM_X = 0x1, 0x2, 0x4
NO_EXPIRY = 0xFFFFFFFF
UNSET = 0xFFFFFFFF   # origin before a task records its core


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
    ap.add_argument('--bin', required=True, help='flat confine kernel image (llvm-objcopy -O binary)')
    ap.add_argument('--types', required=True, help='VX_types.h of the build tree')
    ap.add_argument('--cores', type=int, required=True)
    ap.add_argument('--warps', type=int, required=True)
    ap.add_argument('--threads', type=int, required=True)
    ap.add_argument('-n', type=int, default=64, help='words per buffer')
    ap.add_argument('--startup', default='0x80000000')
    ap.add_argument('--entry', required=True,
                    help='kernel entry PC (KERNEL_ENTRY): kernel_main, e.g. `llvm-nm kernel.elf | grep " kernel_main$"`')
    ap.add_argument('--no-clean', action='store_true',
                    help='no clean boundary before the late export (confine -N): it must be refused too')
    ap.add_argument('--trusting', action='store_true',
                    help="H's grant is not confined: reading the images does not taint M")
    ap.add_argument('--max-cycles', default='200000000')
    ap.add_argument('--out', required=True)
    a = ap.parse_args()

    d = read_defines(a.types)
    def dcr(name):
        return int(d[name].replace("12'h", '0x'), 0)

    n = a.n
    nbytes = 4 * n
    assert NUM_PHASES * nbytes <= 0x1000
    granule = 1 << 20
    startup, entry = int(a.startup, 0), int(a.entry, 0)
    code_granule = startup
    images = startup + granule
    mown = startup + 0x80000
    stack_granule = 0xFFF00000
    out, origin = 0xFFF80000, 0xFFF81000
    args = 0x00020000
    pub = 0x00030000

    # The runtime's launch: vx_device_max_occupancy_grid (1D: block = threads * warps)
    # then prepare_kernel_launch_params.
    block = a.threads * a.warps
    grid = (n + block - 1) // block
    ws_x, ws_y, ws_z = a.threads % block, 0, 0

    def kernel_arg(phase):
        # kernel_arg_t on RV32 (common.h): u32 num_points, u32 phase, 5 x u64, u32 role, u32 by_core
        return struct.pack('<IIQQQQQII', n, phase, images, mown, pub, out, origin, TENANT_M, 0)

    binpath = os.path.relpath(os.path.abspath(a.bin), os.path.dirname(os.path.abspath(a.out)))
    L = []
    w = L.append
    w(f'# confine -L on the board: n={n}, grid={grid} block={block}, '
      f'grant={"trusting" if a.trusting else "confined"}, late export {"without" if a.no_clean else "on"} a clean boundary')
    w('reset 1')
    w(f'load {startup:#x} {binpath}')
    for buf, size in ((mown, NUM_PHASES * nbytes), (pub, nbytes), (out, nbytes)):
        w(f'zero {buf:#x} {size:#x}')
    for i in range(NUM_PHASES * n):
        w(f'w32 {origin + 4 * i:#x} {UNSET:#x}')
    for i in range(n):
        w(f'w32 {images + 4 * i:#x} {SECRET(i):#x}')
    for phase in range(NUM_PHASES):
        blob = kernel_arg(phase)
        for off in range(0, len(blob), 4):
            w(f'w32 {args + 0x100 * phase + off:#x} {struct.unpack_from("<I", blob, off)[0]:#x}')
    w('coutinit')
    w('reset 0')
    w('wait 64')

    # Every staged register is written on every claim: staged values persist
    # across commits, so a claim that skipped one would inherit the last one.
    def claim(what, issuer, base, size, perms, shared, grantee, joint, confined):
        w(f'print claim: {what} (issuer {issuer})')
        for name, val in (('VX_DCR_CHECKER_BUF_BASE', base), ('VX_DCR_CHECKER_BUF_SIZE', size),
                          ('VX_DCR_CHECKER_BUF_OWNER', issuer), ('VX_DCR_CHECKER_BUF_PERMS', perms),
                          ('VX_DCR_CHECKER_BUF_SHARED', shared), ('VX_DCR_CHECKER_BUF_GRANTEE', grantee),
                          ('VX_DCR_CHECKER_BUF_EPOCH', NO_EXPIRY), ('VX_DCR_CHECKER_BUF_JOINT', joint),
                          ('VX_DCR_CHECKER_BUF_CONFINED', confined), ('VX_DCR_CHECKER_BUF_COMMIT', 1)):
            w(f'dcrw {dcr(name):#05x} {val:#x} {issuer}   # {name}')

    RW = PERM_R | PERM_W
    claim(f'images {images:#x} -> H, RW, {"trusting" if a.trusting else "confined"} R grant to M',
          TENANT_H, images, nbytes, RW, PERM_R, TENANT_M, 0, 0 if a.trusting else 1)
    claim(f'code granule {code_granule:#x} (mown {mown:#x}) -> M, RWX',
          TENANT_M, code_granule, granule, RW | PERM_X, 0, TENANT_H, 0, 0)
    claim(f'stack granule {stack_granule:#x} (out {out:#x}, origin {origin:#x}) -> M + H, RW',
          TENANT_M, stack_granule, granule, RW, 0, TENANT_H, 1 << TENANT_H, 0)

    names = ('train', 'export before release', 'export after release')
    for phase in range(NUM_PHASES):
        clean = 0
        if phase == 2:
            w('print release: H leaves out (and origin, same granule)')
            w(f'dcrw {dcr("VX_DCR_CHECKER_BUF_BASE"):#05x} {out:#x} {TENANT_H}   # VX_DCR_CHECKER_BUF_BASE')
            w(f'dcrw {dcr("VX_DCR_CHECKER_BUF_SIZE"):#05x} {nbytes:#x} {TENANT_H}   # VX_DCR_CHECKER_BUF_SIZE')
            w(f'dcrw {dcr("VX_DCR_CHECKER_BUF_LEAVE"):#05x} {TENANT_H:#x} {TENANT_H}   # VX_DCR_CHECKER_BUF_LEAVE')
            clean = 0 if a.no_clean else 1
        # The KMU keeps KMU_CLEAN until it is rewritten, so every launch sets it.
        w(f'print launch {phase} as M: {names[phase]}' + (', clean boundary' if clean else ''))
        for name, val in (('VX_DCR_KMU_STARTUP_ADDR0', startup), ('VX_DCR_KMU_KERNEL_ENTRY0', entry),
                          ('VX_DCR_KMU_STARTUP_ARG0', args + 0x100 * phase), ('VX_DCR_KMU_STARTUP_ARG1', 0),
                          ('VX_DCR_KMU_BLOCK_DIM_X', block), ('VX_DCR_KMU_BLOCK_DIM_Y', 1), ('VX_DCR_KMU_BLOCK_DIM_Z', 1),
                          ('VX_DCR_KMU_GRID_DIM_X', grid), ('VX_DCR_KMU_GRID_DIM_Y', 1), ('VX_DCR_KMU_GRID_DIM_Z', 1),
                          ('VX_DCR_KMU_LMEM_SIZE', 0), ('VX_DCR_KMU_BLOCK_SIZE', block),
                          ('VX_DCR_KMU_WARP_STEP_X', ws_x), ('VX_DCR_KMU_WARP_STEP_Y', ws_y), ('VX_DCR_KMU_WARP_STEP_Z', ws_z),
                          ('VX_DCR_KMU_CLUSTER_DIM_X', 1), ('VX_DCR_KMU_CLUSTER_DIM_Y', 1), ('VX_DCR_KMU_CLUSTER_DIM_Z', 1),
                          ('VX_DCR_KMU_CLEAN', clean)):
            w(f'dcrw {dcr(name):#05x} {val:#x} {TENANT_M}   # {name}')
        w('start')
        w(f'waitidle {a.max_cycles}')
        w(f'flush {a.cores}')

    for name, addr, size in (('images', images, nbytes), ('mown', mown, NUM_PHASES * nbytes),
                             ('pub', pub, nbytes), ('out', out, nbytes),
                             ('origin', origin, NUM_PHASES * nbytes)):
        w(f'dump {addr:#x} {size:#x} cf_{name}.bin')

    with open(a.out, 'w') as o:
        o.write('\n'.join(L) + '\n')


if __name__ == '__main__':
    sys.exit(main())
