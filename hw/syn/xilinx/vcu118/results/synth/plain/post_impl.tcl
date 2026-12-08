# Same post-impl steps as project.tcl after open_run impl_1, from the routed checkpoint.
open_checkpoint project_1/project_1.runs/impl_1/design_1_wrapper_routed.dcp
report_utilization    -file utilization_impl.rpt -hierarchical -hierarchical_percentages
report_timing_summary -file timing.rpt -max_paths 20
report_route_status   -file route.rpt
report_drc            -file drc.rpt
set bit [glob -nocomplain project_1/project_1.runs/impl_1/*.bit]
if {$bit ne ""} { file copy -force [lindex $bit 0] vcu118_vortex.bit }
write_debug_probes -force vcu118_vortex.ltx
puts "vcu118: build done"
