#!/bin/bash
# Program the VCU118 and run vecadd over JTAG-to-AXI. Needs Vivado or
# Vivado Lab (no licence) on PATH, and the board on USB-JTAG.
cd "$(dirname "$0")"
unset LD_PRELOAD   # a preloaded system Tcl breaks Vivado's own Tcl
V=$(command -v vivado || command -v vivado_lab) || { echo "vivado/vivado_lab not on PATH: source <install>/settings64.sh"; exit 2; }
exec "$V" -mode batch -nojournal -log board_vecadd.log -source vx_host.tcl \
  -tclargs vecadd.vxh vcu118_vortex.bit vcu118_vortex.ltx
