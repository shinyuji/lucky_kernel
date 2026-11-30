# ============================================================
# Vivado GUI project with the RTL + testbenches (no Block Design)
#   vivado\run.bat create_project
#   then open build\logiccap_rtl\logiccap_rtl.xpr in Vivado
#
# Sources : rtl/*.v           (top = logiccap_ip)
# Sim     : tb/*.v            (top = tb_logiccap_ip, CHUNK_LOG2 = 6 inside the TB)
# Constr  : constr/logiccap_ooc.xdc (100 MHz aclk)
# ============================================================
source [file join [file dirname [info script]] common.tcl]

set proj_dir [file join $LK_BUILD logiccap_rtl]
create_project logiccap_rtl $proj_dir -part $LK_PART -force

add_files -norecurse [glob [file join $LK_ROOT rtl *.v]]
set_property top logiccap_ip [current_fileset]

add_files -fileset constrs_1 -norecurse [file join $LK_ROOT constr logiccap_ooc.xdc]
set_property used_in_implementation false [get_files logiccap_ooc.xdc]

add_files -fileset sim_1 -norecurse [glob [file join $LK_ROOT tb *.v]]
set_property top tb_logiccap_ip [get_filesets sim_1]
set_property top_lib xil_defaultlib [get_filesets sim_1]
set_property -name {xsim.simulate.runtime} -value {all} -objects [get_filesets sim_1]

update_compile_order -fileset sources_1
update_compile_order -fileset sim_1
close_project

puts "\n[OK] Project created: $proj_dir/logiccap_rtl.xpr"
puts "     Open it in Vivado: File > Project > Open..."
