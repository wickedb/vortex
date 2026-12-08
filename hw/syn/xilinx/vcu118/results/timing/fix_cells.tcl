# Worst setup slack from and to the setup-path fix's new registers.
# vivado -mode batch -source fix_cells.tcl -tclargs <routed.dcp>
open_checkpoint [lindex $argv 0]
foreach {tag pat} {
  seq_r      {*chk_inst*seq_r_reg*}
  refused_r  {*chk_inst*refused_r_reg*}
  ins_iss    {*chk_inst*ins_iss_reg*}
  pend_fifo  {*chk_inst*pend*}
  ctrl_setup {*ctrl*setup*}
} {
  set c [get_cells -quiet -hier -filter "IS_SEQUENTIAL && NAME =~ $pat"]
  if {[llength $c] == 0} { puts "FIX $tag: no cells"; continue }
  set pf [get_timing_paths -quiet -setup -from $c -max_paths 1]
  set pt [get_timing_paths -quiet -setup -to $c -max_paths 1]
  set sf [expr {[llength $pf] ? [get_property SLACK $pf] : "none"}]
  set st [expr {[llength $pt] ? [get_property SLACK $pt] : "none"}]
  puts "FIX $tag: cells=[llength $c] worst_from=$sf worst_to=$st"
}
