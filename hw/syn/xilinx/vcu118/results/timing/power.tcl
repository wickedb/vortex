# Vectorless power estimate (default activity) of a routed checkpoint.
# vivado -mode batch -source power.tcl -tclargs <routed.dcp> <out.rpt>
open_checkpoint [lindex $argv 0]
report_power -file [lindex $argv 1]
report_power -hierarchical_depth 6 -file [file rootname [lindex $argv 1]]_hier.rpt
