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
# Board host for the VCU118 proof of concept: executes host scripts (.vxh)
# over the JTAG-to-AXI master. The same scripts run in the Verilator
# testbench (tb/tb_main.cpp), which is the reference for every op here.
#
#   vivado -mode batch -source vx_host.tcl -tclargs <script.vxh> [bitstream.bit [probes.ltx]]
#
# Without a bitstream argument the FPGA is assumed to be programmed already.
# NOT YET RUN ON A BOARD: the first session must start with vx_selftest,
# which also settles the burst word order of create_hw_axi_txn.
# =============================================================================

# ---- address map (project.tcl, address_map.txt) ----
set ::VX_CTRL      0x44A00000
set ::VX_SCRATCH   0x000FFFF0   ;# last 16 bytes of the LOW window (1 MB default)
set ::VX_BURST_MAX 256          ;# 32-bit beats per JTAG-to-AXI transaction

# control registers (vx_vcu118_ctrl.sv)
array set ::R {
  ID 0x00 CTRL 0x04 STATUS 0x08 DCR_ADDR 0x0C DCR_DATA 0x10 DCR_ISSUER 0x14
  DCR_CMD 0x18 DCR_RSP 0x1C CYC_LO 0x20 CYC_HI 0x24 RUN_CYC 0x28 DCR_WRS 0x2C
  SETUP_SEQ 0x30 SETUP_REF 0x34
}

# Vortex memory-map constants (build tree VX_types.h; checked by vx_selftest
# against nothing -- keep in step with the build).
set ::VX_DCR_BASE_CACHE_FLUSH 0x000
set ::VX_DCR_CHECKER_BUF_COMMIT 0x305
set ::VX_MEM_IO_COUT_ADDR     64
set ::VX_MEM_IO_COUT_SLOTS    64
set ::VX_MEM_IO_COUT_RING     512
set ::VX_MEM_IO_EXIT_CODE     33608

set ::vx_axi        ""
set ::vx_lsw_first  1    ;# burst word order; settled by vx_selftest
set ::vx_txn        0
set ::vx_failures   0
set ::vx_held       0    ;# tenants whose claim was refused (op commit)
set ::vx_skipped    0    ;# the last start was skipped

# ---------------------------------------------------------------------------
# connection
# ---------------------------------------------------------------------------
proc vx_connect {{bit ""} {ltx ""}} {
  open_hw_manager
  connect_hw_server
  open_hw_target
  set dev [lindex [get_hw_devices xcvu9p*] 0]
  current_hw_device $dev
  if {$bit ne ""} {
    set_property PROGRAM.FILE $bit $dev
    if {$ltx ne ""} { set_property PROBES.FILE $ltx $dev }
    program_hw_devices $dev
  }
  refresh_hw_device $dev
  set ::vx_axi [lindex [get_hw_axis] 0]
  if {$::vx_axi eq ""} { error "vx_host: no JTAG-to-AXI master found" }
  reset_hw_axi $::vx_axi
}

# ---------------------------------------------------------------------------
# AXI primitives
# ---------------------------------------------------------------------------
proc hex32 {v} { return [format %08X [expr {$v & 0xFFFFFFFF}]] }

proc axi_w32 {addr val} {
  set n "w[incr ::vx_txn]"
  create_hw_axi_txn $n $::vx_axi -type write -address [hex32 $addr] -data [hex32 $val] -len 1 -force
  run_hw_axi -quiet [get_hw_axi_txns $n]
  delete_hw_axi_txn [get_hw_axi_txns $n]
}

proc axi_r32 {addr} {
  set n "r[incr ::vx_txn]"
  create_hw_axi_txn $n $::vx_axi -type read -address [hex32 $addr] -len 1 -force
  run_hw_axi -quiet [get_hw_axi_txns $n]
  set d [get_property DATA [get_hw_axi_txns $n]]
  delete_hw_axi_txn [get_hw_axi_txns $n]
  return [expr {"0x$d" + 0}]
}

# words: list of 32-bit integers, written from addr upward
proc axi_wburst {addr words} {
  set len [llength $words]
  set hex {}
  foreach w $words { lappend hex [hex32 $w] }
  if {!$::vx_lsw_first} { set hex [lreverse $hex] }
  set n "wb[incr ::vx_txn]"
  create_hw_axi_txn $n $::vx_axi -type write -address [hex32 $addr] -data [join $hex _] -len $len -force
  run_hw_axi -quiet [get_hw_axi_txns $n]
  delete_hw_axi_txn [get_hw_axi_txns $n]
}

proc axi_rburst {addr len} {
  set n "rb[incr ::vx_txn]"
  create_hw_axi_txn $n $::vx_axi -type read -address [hex32 $addr] -len $len -force
  run_hw_axi -quiet [get_hw_axi_txns $n]
  set d [string map {_ ""} [get_property DATA [get_hw_axi_txns $n]]]
  delete_hw_axi_txn [get_hw_axi_txns $n]
  set words {}
  for {set i 0} {$i < $len} {incr i} {
    lappend words [expr {"0x[string range $d [expr {8*$i}] [expr {8*$i+7}]]" + 0}]
  }
  if {$::vx_lsw_first} { return $words }
  return [lreverse $words]
}

# byte-level helpers over word bursts (addresses and lengths multiple of 4)
proc mem_write_bytes {addr bytes} {
  set pad [expr {(4 - [string length $bytes] % 4) % 4}]
  append bytes [string repeat "\0" $pad]
  binary scan $bytes iu* words
  for {set i 0} {$i < [llength $words]} {incr i $::VX_BURST_MAX} {
    axi_wburst [expr {$addr + 4*$i}] [lrange $words $i [expr {$i + $::VX_BURST_MAX - 1}]]
  }
}

proc mem_read_bytes {addr len} {
  set nw [expr {($len + 3) / 4}]
  set out ""
  for {set i 0} {$i < $nw} {incr i $::VX_BURST_MAX} {
    set n [expr {min($::VX_BURST_MAX, $nw - $i)}]
    append out [binary format iu* [axi_rburst [expr {$addr + 4*$i}] $n]]
  }
  return [string range $out 0 [expr {$len - 1}]]
}

# ---------------------------------------------------------------------------
# control bridge
# ---------------------------------------------------------------------------
proc reg_w {name val} { axi_w32 [expr {$::VX_CTRL + $::R($name)}] $val }
proc reg_r {name}     { return [axi_r32 [expr {$::VX_CTRL + $::R($name)}]] }

proc dcr_write {addr val {issuer 0}} {
  reg_w DCR_ADDR $addr
  reg_w DCR_DATA $val
  reg_w DCR_ISSUER $issuer
  reg_w DCR_CMD 1
}

proc dcr_read {addr tag} {
  reg_w DCR_ADDR $addr
  reg_w DCR_DATA $tag
  reg_w DCR_CMD 2
  for {set i 0} {$i < 100000} {incr i} {
    if {[reg_r STATUS] & 4} { return [reg_r DCR_RSP] }
  }
  error "vx_host: DCR read $addr timed out"
}

proc cycles {} {
  set lo [reg_r CYC_LO]
  set hi [reg_r CYC_HI]
  return [expr {($hi << 32) | $lo}]
}

# ---------------------------------------------------------------------------
# COUT ring (sim/common/cout_drainer.cpp protocol)
# ---------------------------------------------------------------------------
proc cout_init {} {
  set S $::VX_MEM_IO_COUT_SLOTS
  set zeros [lrepeat $S 0]
  set wr $::VX_MEM_IO_COUT_ADDR
  set rd [expr {$wr + 4*$S}]
  set lost [expr {$wr + 8*$S + $S*$::VX_MEM_IO_COUT_RING}]
  axi_wburst $wr $zeros
  axi_wburst $rd $zeros
  axi_wburst $lost $zeros
  set ::cout_rd [lrepeat $S 0]
  set ::cout_line [lrepeat $S ""]
}

proc cout_drain {} {
  set S $::VX_MEM_IO_COUT_SLOTS
  set RING $::VX_MEM_IO_COUT_RING
  set WR $::VX_MEM_IO_COUT_ADDR
  set RD [expr {$WR + 4*$S}]
  set DATA [expr {$WR + 8*$S}]
  set wr [axi_rburst $WR $S]
  set adv 0
  for {set s 0} {$s < $S} {incr s} {
    set w [lindex $wr $s]
    set r [lindex $::cout_rd $s]
    if {$w == $r} continue
    set n [expr {($w - $r) & 0xFFFFFFFF}]
    if {$n > $RING} { set n $RING }
    set ring [mem_read_bytes [expr {$DATA + $s*$RING}] $RING]
    set line [lindex $::cout_line $s]
    for {set i 0} {$i < $n} {incr i} {
      set c [string index $ring [expr {($r + $i) & ($RING - 1)}]]
      append line $c
      if {$c eq "\n"} { puts -nonewline "#$s: $line"; set line "" }
    }
    lset ::cout_line $s $line
    lset ::cout_rd $s $w
    set adv 1
  }
  if {$adv} { axi_wburst $RD $::cout_rd }
}

# ---------------------------------------------------------------------------
# bring-up self test: ID, register file, burst order, memory windows
# ---------------------------------------------------------------------------
proc vx_selftest {} {
  set id [reg_r ID]
  if {$id != 0x56583138} { error "vx_host: bad ID [hex32 $id] (bitstream? address map?)" }
  puts "vx_host: ID ok ([hex32 $id])"
  reg_w DCR_ADDR 0x5A5
  if {[reg_r DCR_ADDR] != 0x5A5} { error "vx_host: DCR_ADDR does not read back" }
  # burst order: write two words as a burst, read them back one by one
  set ::vx_lsw_first 1
  axi_wburst $::VX_SCRATCH {0x11111111 0x22222222}
  set w0 [axi_r32 $::VX_SCRATCH]
  set w1 [axi_r32 [expr {$::VX_SCRATCH + 4}]]
  if {$w0 == 0x11111111 && $w1 == 0x22222222} {
    set ::vx_lsw_first 1
  } elseif {$w0 == 0x22222222 && $w1 == 0x11111111} {
    set ::vx_lsw_first 0
  } else {
    error "vx_host: burst write read back as [hex32 $w0] [hex32 $w1]"
  }
  puts "vx_host: burst word order: [expr {$::vx_lsw_first ? {first word leftmost} : {first word rightmost}}]"
  # rewrite with the order now settled, then check burst reads
  axi_wburst $::VX_SCRATCH {0x11111111 0x22222222}
  if {[axi_r32 $::VX_SCRATCH] != 0x11111111} { error "vx_host: burst write order not settled" }
  set rb [axi_rburst $::VX_SCRATCH 2]
  if {[lindex $rb 0] != 0x11111111 || [lindex $rb 1] != 0x22222222} {
    error "vx_host: burst read order mismatch: $rb"
  }
  # top of each window: clear of the IO page, a preloaded image and the stacks
  foreach {name a} {LOW 0x000FFF00 CODE 0x801FFF00 STACK 0xFFF80000} {
    axi_w32 $a 0xC0DE0000
    if {[axi_r32 $a] != 0xC0DE0000} { error "vx_host: $name window at [hex32 $a] does not read back" }
  }
  puts "vx_host: memory windows ok; [cycles] cycles since reset"
}

# ---------------------------------------------------------------------------
# script interpreter (ops and semantics as tb/tb_main.cpp)
# ---------------------------------------------------------------------------
proc fail {msg} { puts "vx_host: FAIL $msg"; incr ::vx_failures }

proc vx_run_script {path} {
  set dir [file dirname [file normalize $path]]
  set fp [open $path r]
  set lineno 0
  while {[gets $fp line] >= 0} {
    incr lineno
    set h [string first "#" $line]
    if {$h >= 0} { set line [string range $line 0 [expr {$h - 1}]] }
    set t [regexp -all -inline {\S+} $line]
    if {[llength $t] == 0} continue
    set op [lindex $t 0]
    switch -- $op {
      reset    { reg_w CTRL [expr {[lindex $t 1] ? 1 : 0}] }
      wait     { }
      load     {
        set f [lindex $t 2]
        if {[file pathtype $f] ne "absolute"} { set f [file join $dir $f] }
        set ch [open $f rb]; set bytes [read $ch]; close $ch
        mem_write_bytes [expr {[lindex $t 1]}] $bytes
        puts "vx_host: load [string length $bytes] bytes at [lindex $t 1]"
      }
      zero     {
        set n [expr {[lindex $t 2]}]
        mem_write_bytes [expr {[lindex $t 1]}] [string repeat "\0" $n]
      }
      w32      { axi_w32 [expr {[lindex $t 1]}] [expr {[lindex $t 2]}] }
      coutinit { cout_init }
      dcrw     {
        set iss [expr {[llength $t] > 3 ? [lindex $t 3] : 0}]
        if {!(($::vx_held >> $iss) & 1)} { dcr_write [expr {[lindex $t 1]}] [expr {[lindex $t 2]}] $iss }
      }
      commit   {
        set iss [expr {[lindex $t 1]}]
        set ignore [expr {[llength $t] > 2 && [lindex $t 2] eq "ignore"}]
        if {($::vx_held >> $iss) & 1} continue
        set seq0 [expr {([reg_r SETUP_SEQ] >> (2 * $iss)) & 3}]
        dcr_write $::VX_DCR_CHECKER_BUF_COMMIT 1 $iss
        set polls 0
        while {(([reg_r SETUP_SEQ] >> (2 * $iss)) & 3) == $seq0} {
          if {[incr polls] > 1000} { error "vx_host: commit by tenant $iss never resolved" }
        }
        set refused [expr {([reg_r SETUP_REF] >> $iss) & 1}]
        puts "vx_host: commit by tenant $iss: [expr {$refused ? {REFUSED} : {installed}}][expr {$refused ? ($ignore ? { (ignored)} : {, tenant held}) : {}}]"
        if {$refused && !$ignore} { set ::vx_held [expr {$::vx_held | (1 << $iss)}] }
      }
      dcrr     {
        set v [dcr_read [expr {[lindex $t 1]}] [expr {[lindex $t 2]}]]
        if {[llength $t] > 3 && $v != [expr {[lindex $t 3]}]} { fail "dcrr [lindex $t 1] = [hex32 $v], expected [lindex $t 3]" }
      }
      start    {
        set ::vx_skipped [expr {[llength $t] > 1 && (($::vx_held >> [lindex $t 1]) & 1)}]
        if {$::vx_skipped} { puts "vx_host: start skipped, tenant [lindex $t 1] is held" } else { reg_w CTRL 2 }
      }
      waitidle {
        if {$::vx_skipped} continue
        set maxc [expr {[llength $t] > 1 ? [lindex $t 1] : 50000000}]
        set c0 [cycles]
        set seen 0
        while {1} {
          set st [reg_r STATUS]
          if {$st & 1} { set seen 1 } elseif {$seen} { break }
          cout_drain
          set el [expr {[cycles] - $c0}]
          if {!$seen && $el > 100000} break
          if {$el > $maxc} { error "vx_host: timeout after $maxc cycles" }
        }
        cout_drain
        # A JTAG poll takes milliseconds: a short kernel can start and finish
        # before the first one. start_ack (cleared by start) shows it was
        # accepted, and RUN_CYCLES is latched in hardware when busy falls.
        if {!$seen && ([reg_r STATUS] & 3) == 2} {
          puts "vx_host: run finished before the first busy poll (start_ack seen)"
          set seen 1
        }
        if {!$seen} { error "vx_host: busy never rose" }
        puts "vx_host: run done, RUN_CYCLES=[reg_r RUN_CYC] start_ack=[expr {([reg_r STATUS] >> 1) & 1}]"
      }
      flush    {
        for {set c 0} {$c < [lindex $t 1]} {incr c} { dcr_read $::VX_DCR_BASE_CACHE_FLUSH $c }
      }
      expect32 {
        set v [axi_r32 [expr {[lindex $t 1]}]]
        if {$v != ([expr {[lindex $t 2]}] & 0xFFFFFFFF)} { fail "expect32 [lindex $t 1] = [hex32 $v], expected [lindex $t 2]" }
      }
      exitcode {
        set v [axi_r32 $::VX_MEM_IO_EXIT_CODE]
        if {$v & 0x80000000} { set v [expr {$v - 0x100000000}] }
        set e [expr {[llength $t] > 1 ? [lindex $t 1] : 0}]
        puts "vx_host: exit code $v"
        if {$v != $e} { fail "exit code $v, expected $e" }
      }
      dump     {
        set f [lindex $t 3]
        if {[file pathtype $f] ne "absolute"} { set f [file join $dir $f] }
        set ch [open $f wb]
        puts -nonewline $ch [mem_read_bytes [expr {[lindex $t 1]}] [expr {[lindex $t 2]}]]
        close $ch
      }
      print    { puts "vx_host: [lrange $t 1 end]" }
      default  { error "vx_host: $path:$lineno: unknown op '$op'" }
    }
  }
  close $fp
  puts "vx_host: DCR writes [reg_r DCR_WRS], [expr {$::vx_failures ? {FAILED} : {PASSED}}]"
  return $::vx_failures
}

# ---------------------------------------------------------------------------
if {[info exists ::argv] && [llength $::argv] >= 1} {
  set script [lindex $::argv 0]
  set bit [expr {[llength $::argv] > 1 ? [lindex $::argv 1] : ""}]
  set ltx [expr {[llength $::argv] > 2 ? [lindex $::argv 2] : ""}]
  vx_connect $bit $ltx
  vx_selftest
  set rc [vx_run_script $script]
  exit [expr {$rc ? 1 : 0}]
}
