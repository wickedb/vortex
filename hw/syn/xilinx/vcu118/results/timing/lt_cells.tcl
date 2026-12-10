# Worst setup slack from and to launch-wide taint's registers: the pool (lt_r, lt_ctx_r, lt_ctx_valid_r) and each socket's taint_r.
# vivado -mode batch -source lt_cells.tcl -tclargs <routed.dcp>
open_checkpoint [lindex $argv 0]
proc report {tag c} {
  if {[llength $c] == 0} { puts "LT $tag: no cells"; return }
  set pf [get_timing_paths -quiet -setup -from $c -max_paths 1]
  set pt [get_timing_paths -quiet -setup -to $c -max_paths 1]
  set sf [expr {[llength $pf] ? [get_property SLACK $pf] : "none"}]
  set st [expr {[llength $pt] ? [get_property SLACK $pt] : "none"}]
  puts "LT $tag: cells=[llength $c] worst_from=$sf worst_to=$st"
}
foreach {tag pat} {lt_r {*/lt_r_reg*} lt_ctx_r {*/lt_ctx_r_reg*} lt_ctx_valid_r {*/lt_ctx_valid_r_reg*}} {
  report $tag [get_cells -quiet -hier -filter "IS_SEQUENTIAL && NAME =~ $pat"]
}
set all [get_cells -quiet -hier -filter {IS_SEQUENTIAL && NAME =~ *socket/taint_r_reg*}]
set groups [dict create]
foreach c $all {
  regexp {g_clusters\[(\d+)\].*g_sockets\[(\d+)\]} [get_property NAME $c] -> cl so
  dict lappend groups "taint_r c${cl}s${so}" $c
}
if {[dict size $groups] == 0} { puts "LT taint_r: no cells" }
dict for {tag cs} $groups { report $tag $cs }
