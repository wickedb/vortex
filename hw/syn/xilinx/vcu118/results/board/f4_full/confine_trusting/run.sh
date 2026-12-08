#!/bin/bash
cd "$(dirname "$0")"
unset LD_PRELOAD
source /tools/Xilinx/Vivado_Lab/2024.2/settings64.sh
vivado_lab -mode batch -nojournal -log board_confine_trusting.log -source vx_host.tcl -tclargs confine.vxh ../vcu118_vortex.bit ../vcu118_vortex.ltx > run.out 2>&1
echo $? > rc.txt
