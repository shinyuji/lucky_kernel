# Out-of-context synthesis of the IP alone (resources / timing). No board files needed.
#   vivado -mode batch -source vivado/ooc_synth.tcl
source [file join [file dirname [info script]] common.tcl]
if {!$LK_PART_OK} { error "KR260 (xck26) part not in this Vivado. Use the team Vivado $LK_VIVADO_VER." }

read_verilog [glob [file join $LK_ROOT rtl *.v]]
read_xdc -mode out_of_context [file join $LK_ROOT constr logiccap_ooc.xdc]
synth_design -top logiccap_ip -part $LK_PART -mode out_of_context
report_utilization     -file [file join $LK_BUILD ooc_utilization.rpt]
report_timing_summary  -file [file join $LK_BUILD ooc_timing.rpt]
report_ram_utilization -file [file join $LK_BUILD ooc_ram.rpt]
puts "\n[OK] OOC synthesis done. Reports in $LK_BUILD"
puts "     - ooc_utilization.rpt : LUT/FF/BRAM (expect about 32 RAMB36)"
puts "     - ooc_timing.rpt      : WNS >= 0 means 100 MHz is met"
