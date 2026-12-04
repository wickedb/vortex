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

# =============================================================================
# VCU118 proof-of-concept project: block design + build.
#
#   clk_250 (board) -> clk_wiz -> clk (VCU_CLK_MHZ) ------------------------+
#   cpu_reset (board) -> proc_sys_reset                                     |
#                                                                           |
#   jtag_axi (host) --+                      +--> axi_bram LOW   @ 0x00000000
#                     +--> smartconnect -----+--> axi_bram CODE  @ 0x80000000
#   Vortex_vcu118 ----+    (2 SI, 4 MI)      +--> axi_bram STACK @ 4G - STACK
#     m_axi_mem                              +--> Vortex_vcu118 s_axi_ctrl
#                                                 @ 0x44A00000 (jtag only)
#
# Driven by the Makefile through VCU_* environment variables. VCU_STAGE=bd
# stops after the validated block design; VCU_STAGE=bit runs through the
# bitstream.
# =============================================================================

if { $::argc != 1 } {
  puts "usage: vivado -mode batch -source project.tcl -tclargs <sources.txt>"
  exit 1
}
set vcs_file [lindex $::argv 0]

proc env_or {name dflt} {
  if {[info exists ::env($name)]} { return $::env($name) }
  return $dflt
}

set tool_dir   $::env(TOOL_DIR)
set src_dir    $::env(VCU_SRC_DIR)
set stage      [env_or VCU_STAGE bd]
set use_board  [env_or VCU_BOARD 1]
set board_part [env_or VCU_BOARD_PART xilinx.com:vcu118:part0:2.3]
set device     [env_or VCU_DEVICE xcvu9p-flga2104-2L-e]
set clk_mhz    [env_or VCU_CLK_MHZ 100]
set low_kb     [env_or VCU_LOW_KB 1024]
set code_kb    [env_or VCU_CODE_KB 2048]
set stack_kb   [env_or VCU_STACK_KB 512]
set coe_file   [env_or VCU_COE ""]
set num_jobs   [env_or MAX_JOBS 8]
set opt_level  [env_or OPT_LEVEL 3]

puts "vcu118: stage=$stage board=$use_board device=$device clk=${clk_mhz}MHz LOW=${low_kb}K CODE=${code_kb}K STACK=${stack_kb}K"

# -----------------------------------------------------------------------------
# Project and sources
# -----------------------------------------------------------------------------
source "${tool_dir}/parse_vcs_list.tcl"
set vlist [parse_vcs_list $vcs_file]
set vsources  [lindex $vlist 0]
set vincludes [lindex $vlist 1]
set vdefines  [lindex $vlist 2]

create_project project_1 project_1 -force -part $device
if {$use_board} {
  set_property board_part $board_part [current_project]
}
set_property target_language Verilog [current_project]

add_files -norecurse -fileset sources_1 $vsources
set obj [get_filesets sources_1]
set_property verilog_define $vdefines $obj
set_property include_dirs   $vincludes $obj
update_compile_order -fileset sources_1

if {$use_board} {
  add_files -fileset constrs_1 -norecurse "${src_dir}/vcu118.xdc"
}

# -----------------------------------------------------------------------------
# Block design
# -----------------------------------------------------------------------------
create_bd_design "design_1"

# board-facing ports
set clk_250 [create_bd_intf_port -mode Slave -vlnv xilinx.com:interface:diff_clock_rtl:1.0 clk_250]
set_property CONFIG.FREQ_HZ 250000000 $clk_250
set cpu_reset [create_bd_port -dir I -type rst cpu_reset]
set_property CONFIG.POLARITY ACTIVE_HIGH $cpu_reset
set led_busy [create_bd_port -dir O led_busy]

# clocking: 250 MHz differential in, VCU_CLK_MHZ out
set clk_wiz [create_bd_cell -type ip -vlnv xilinx.com:ip:clk_wiz:6.0 clk_wiz]
set_property -dict [list \
  CONFIG.PRIM_SOURCE {Differential_clock_capable_pin} \
  CONFIG.PRIM_IN_FREQ {250.000} \
  CONFIG.CLKOUT1_REQUESTED_OUT_FREQ $clk_mhz \
  CONFIG.USE_RESET {true} \
  CONFIG.RESET_TYPE {ACTIVE_HIGH} \
  CONFIG.USE_LOCKED {true} \
] $clk_wiz
connect_bd_intf_net $clk_250 [get_bd_intf_pins clk_wiz/CLK_IN1_D]
connect_bd_net $cpu_reset [get_bd_pins clk_wiz/reset]

set rst [create_bd_cell -type ip -vlnv xilinx.com:ip:proc_sys_reset:5.0 rst]
set_property CONFIG.C_EXT_RST_WIDTH 1 $rst
connect_bd_net $cpu_reset [get_bd_pins rst/ext_reset_in]
connect_bd_net [get_bd_pins clk_wiz/locked] [get_bd_pins rst/dcm_locked]
connect_bd_net [get_bd_pins clk_wiz/clk_out1] [get_bd_pins rst/slowest_sync_clk]

set clk  [get_bd_pins clk_wiz/clk_out1]
set aresetn [get_bd_pins rst/interconnect_aresetn]

# Vortex + control bridge (module reference to the harness top)
set vx [create_bd_cell -type module -reference Vortex_vcu118 vortex]
connect_bd_net $clk [get_bd_pins vortex/clk]
connect_bd_net [get_bd_pins rst/peripheral_reset] [get_bd_pins vortex/reset]
connect_bd_net [get_bd_pins vortex/busy] $led_busy

# host: JTAG-to-AXI master
set jtag [create_bd_cell -type ip -vlnv xilinx.com:ip:jtag_axi:1.2 jtag_axi]
set_property -dict [list CONFIG.PROTOCOL {0} CONFIG.M_AXI_DATA_WIDTH {32} CONFIG.M_AXI_ADDR_WIDTH {32}] $jtag
connect_bd_net $clk [get_bd_pins jtag_axi/aclk]
connect_bd_net $aresetn [get_bd_pins jtag_axi/aresetn]

# interconnect
set sc [create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect:1.0 smartconnect]
set_property -dict [list CONFIG.NUM_SI {2} CONFIG.NUM_MI {4}] $sc
connect_bd_net $clk [get_bd_pins smartconnect/aclk]
connect_bd_net $aresetn [get_bd_pins smartconnect/aresetn]
connect_bd_intf_net [get_bd_intf_pins vortex/m_axi_mem] [get_bd_intf_pins smartconnect/S00_AXI]
connect_bd_intf_net [get_bd_intf_pins jtag_axi/M_AXI]   [get_bd_intf_pins smartconnect/S01_AXI]
connect_bd_intf_net [get_bd_intf_pins smartconnect/M03_AXI] [get_bd_intf_pins vortex/s_axi_ctrl]

# memory windows: axi_bram_ctrl (512-bit, Vortex's width) + blk_mem_gen in
# stand-alone mode with an explicit depth (as the upstream sandbox): in
# BRAM_Controller mode the IP resets and ignores a .coe.
proc add_window {name mi kb coe} {
  set ctrl [create_bd_cell -type ip -vlnv xilinx.com:ip:axi_bram_ctrl:4.1 ${name}_ctrl]
  set_property -dict [list CONFIG.DATA_WIDTH {512} CONFIG.SINGLE_PORT_BRAM {1} CONFIG.ECC_TYPE {0}] $ctrl
  set mem [create_bd_cell -type ip -vlnv xilinx.com:ip:blk_mem_gen:8.4 ${name}_mem]
  set depth [expr {$kb * 1024 / 64}]
  set_property -dict [list \
    CONFIG.use_bram_block {Stand_Alone} \
    CONFIG.Memory_Type {Single_Port_RAM} \
    CONFIG.Enable_32bit_Address {true} \
    CONFIG.Use_Byte_Write_Enable {true} \
    CONFIG.Byte_Size {8} \
    CONFIG.Write_Width_A {512} \
    CONFIG.Read_Width_A {512} \
    CONFIG.Write_Depth_A $depth \
    CONFIG.Operating_Mode_A {WRITE_FIRST} \
    CONFIG.Register_PortA_Output_of_Memory_Primitives {false} \
    CONFIG.Use_RSTA_Pin {true} \
    CONFIG.EN_SAFETY_CKT {false} \
  ] $mem
  if {$coe ne "" && [file exists $coe]} {
    set_property -dict [list CONFIG.Load_Init_File {true} CONFIG.Coe_File $coe \
                             CONFIG.Fill_Remaining_Memory_Locations {true} CONFIG.Remaining_Memory_Locations {0}] $mem
  }
  connect_bd_intf_net [get_bd_intf_pins ${name}_ctrl/BRAM_PORTA] [get_bd_intf_pins ${name}_mem/BRAM_PORTA]
  connect_bd_net [get_bd_pins clk_wiz/clk_out1] [get_bd_pins ${name}_ctrl/s_axi_aclk]
  connect_bd_net [get_bd_pins rst/peripheral_aresetn] [get_bd_pins ${name}_ctrl/s_axi_aresetn]
  connect_bd_intf_net [get_bd_intf_pins smartconnect/${mi}] [get_bd_intf_pins ${name}_ctrl/S_AXI]
}
add_window low   M00_AXI $low_kb   ""
add_window code  M01_AXI $code_kb  $coe_file
add_window stack M02_AXI $stack_kb ""

# address map
proc kb2hex {kb} { return [format "0x%08X" [expr {$kb * 1024}]] }
set vx_as   [get_bd_addr_spaces vortex/m_axi_mem]
set jtag_as [get_bd_addr_spaces jtag_axi/Data]
set stack_base [format "0x%08X" [expr {0x100000000 - $stack_kb * 1024}]]
foreach as [list $vx_as $jtag_as] {
  assign_bd_address -offset 0x00000000  -range [kb2hex $low_kb]   -target_address_space $as [get_bd_addr_segs low_ctrl/S_AXI/Mem0]   -force
  assign_bd_address -offset 0x80000000  -range [kb2hex $code_kb]  -target_address_space $as [get_bd_addr_segs code_ctrl/S_AXI/Mem0]  -force
  assign_bd_address -offset $stack_base -range [kb2hex $stack_kb] -target_address_space $as [get_bd_addr_segs stack_ctrl/S_AXI/Mem0] -force
}
# control registers: host only. Vortex must not reach its own control port.
assign_bd_address -offset 0x44A00000 -range 64K -target_address_space $jtag_as [get_bd_addr_segs vortex/s_axi_ctrl/reg0] -force
exclude_bd_addr_seg -target_address_space $vx_as [get_bd_addr_segs vortex/s_axi_ctrl/reg0]

validate_bd_design
save_bd_design

set wrapper [make_wrapper -fileset sources_1 -files [get_files design_1.bd] -top]
add_files -norecurse -fileset sources_1 $wrapper
set_property top design_1_wrapper [get_filesets sources_1]
update_compile_order -fileset sources_1

# address map record, for the host scripts
set fp [open "address_map.txt" w]
foreach as [list $vx_as $jtag_as] {
  foreach seg [get_bd_addr_segs -of_objects $as] {
    puts $fp "[get_property NAME $as] [get_property NAME $seg] [get_property OFFSET $seg] [get_property RANGE $seg] excluded=[get_property EXCLUDED $seg]"
  }
}
close $fp

if {$stage eq "bd"} {
  puts "vcu118: block design validated (stage=bd); see address_map.txt"
  exit 0
}

# -----------------------------------------------------------------------------
# Build
# -----------------------------------------------------------------------------
set_property STEPS.OPT_DESIGN.TCL.PRE ${src_dir}/pre_opt_hook.tcl [get_runs impl_1]
if {$opt_level == 0} {
  set_property strategy "Flow_RuntimeOptimized"        [get_runs synth_1]
  set_property strategy "Performance_RuntimeOptimized" [get_runs impl_1]
}

launch_runs synth_1 -jobs $num_jobs
wait_on_run synth_1
if {[get_property PROGRESS [get_runs synth_1]] ne "100%"} {
  puts "vcu118: ERROR synthesis failed"; exit 1
}
open_run synth_1
report_utilization -file utilization_synth.rpt -hierarchical -hierarchical_percentages

if {$use_board} {
  launch_runs impl_1 -to_step write_bitstream -jobs $num_jobs
} else {
  # stand-in part: no board pins, so stop after routing
  launch_runs impl_1 -to_step route_design -jobs $num_jobs
}
wait_on_run impl_1
open_run impl_1
report_utilization    -file utilization_impl.rpt -hierarchical -hierarchical_percentages
report_timing_summary -file timing.rpt -max_paths 20
report_route_status   -file route.rpt
report_drc            -file drc.rpt
if {$use_board} {
  set bit [glob -nocomplain project_1/project_1.runs/impl_1/*.bit]
  if {$bit ne ""} { file copy -force [lindex $bit 0] vcu118_vortex.bit }
  write_debug_probes -force vcu118_vortex.ltx
}
puts "vcu118: build done"
