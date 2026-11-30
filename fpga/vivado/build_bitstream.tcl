# ============================================================
# Synthesis -> implementation -> bitstream -> XSA (+ .bit.bin for xmutil)
#   vivado -mode batch -source vivado/build_bitstream.tcl
#   vivado -mode batch -source vivado/build_bitstream.tcl -tclargs allow_unplaced_io
#
# allow_unplaced_io : Pmod pins are still TBD. With this flag the unassigned-pin DRCs
#                     (NSTD-1, UCIO-1) are demoted to warnings so a bitstream can be made
#                     for register / DMA bring-up with SRC_SEL = 1 (counter8).
#                     Do NOT use it for the final build.
# ============================================================
source [file join [file dirname [info script]] common.tcl]

set proj [file join $LK_BUILD lk_system lk_system.xpr]
if {![file exists $proj]} { error "Run vivado/build_bd.tcl first ($proj not found)" }
open_project $proj

set allow_unplaced [expr {[lsearch $argv allow_unplaced_io] >= 0}]
set jobs 8

reset_run synth_1
launch_runs synth_1 -jobs $jobs
wait_on_run synth_1
if {[get_property PROGRESS [get_runs synth_1]] ne "100%"} { error "synthesis failed" }

if {$allow_unplaced} {
    puts "WARNING: unplaced I/O allowed (bring-up build only)"
    set hook [file join $LK_BUILD drc_relax.tcl]
    set fh [open $hook w]
    puts $fh "set_property SEVERITY {Warning} \[get_drc_checks NSTD-1\]"
    puts $fh "set_property SEVERITY {Warning} \[get_drc_checks UCIO-1\]"
    close $fh
    set_property STEPS.WRITE_BITSTREAM.TCL.PRE $hook [get_runs impl_1]
} else {
    set_property STEPS.WRITE_BITSTREAM.TCL.PRE "" [get_runs impl_1]
}

launch_runs impl_1 -to_step write_bitstream -jobs $jobs
wait_on_run impl_1
if {[get_property PROGRESS [get_runs impl_1]] ne "100%"} { error "implementation / bitstream failed" }

open_run impl_1
set out [file join $LK_BUILD out]
file mkdir $out
report_utilization    -file [file join $out utilization.rpt]
report_timing_summary -file [file join $out timing.rpt]

set bit [lindex [glob [file join $LK_BUILD lk_system lk_system.runs impl_1 *.bit]] 0]
file copy -force $bit [file join $out logiccap.bit]
write_hw_platform -fixed -include_bit -force [file join $out logiccap.xsa]

# .bit.bin for xmutil (Kria Ubuntu) via bootgen
set bif [file join $out logiccap.bif]
set fh [open $bif w]
puts $fh "all:\n{\n    logiccap.bit\n}"
close $fh
set cwd [pwd]
cd $out
if {[catch {exec bootgen -arch zynqmp -image logiccap.bif -process_bitstream bin -w on} msg]} {
    puts "WARNING: bootgen failed or not in PATH: $msg"
    puts "         Run manually in $out : bootgen -arch zynqmp -image logiccap.bif -process_bitstream bin -w on"
}
cd $cwd

set wns [get_property SLACK [get_timing_paths -max_paths 1 -nworst 1 -setup]]
puts "\n[OK] Build done. Outputs in $out"
puts "     logiccap.bit, logiccap.bit.bin, logiccap.xsa, utilization.rpt, timing.rpt"
puts "     Worst setup slack (WNS): $wns ns  (must be >= 0)"
