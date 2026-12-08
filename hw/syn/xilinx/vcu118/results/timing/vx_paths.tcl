lassign $argv dcp out
open_checkpoint $dcp
set seq [get_cells -hier -filter {IS_SEQUENTIAL && NAME =~ design_1_i/vortex/*}]
set paths [get_timing_paths -setup -from $seq -to $seq -max_paths 1000 -nworst 1 -unique_pins]
set re {(?i)taint|tenant|chk|checker|scrub|epoch|label|lbl|poison|sec_|g_checker}
set fh [open $out w]
puts $fh "slack,levels,datapath,route,skew,sec_on_path,start,end,first_sec"
foreach p $paths {
  set objs [concat [get_property NAME [get_cells -quiet -of_objects $p]] [get_property NAME [get_nets -quiet -of_objects $p]]]
  set hit ""
  foreach o $objs { if {[regexp $re $o]} { set hit $o; break } }
  puts $fh [join [list [get_property SLACK $p] [get_property LOGIC_LEVELS $p] [get_property DATAPATH_DELAY $p] \
     [get_property DATAPATH_NET_DELAY $p] [get_property SKEW $p] [expr {$hit ne ""}] \
     [get_property STARTPOINT_PIN $p] [get_property ENDPOINT_PIN $p] $hit] ,]
}
close $fh
foreach {tag pat} {checker *chk_inst* label *label*} {
  set c [get_cells -quiet -hier -filter "IS_SEQUENTIAL && NAME =~ design_1_i/vortex/$pat"]
  if {[llength $c] == 0} { puts "$tag: no cells"; continue }
  set pf [get_timing_paths -setup -from $c -max_paths 1]
  set pt [get_timing_paths -setup -to $c -max_paths 1]
  puts "$tag cells=[llength $c] worst_from=[get_property SLACK $pf] worst_to=[get_property SLACK $pt]"
}
