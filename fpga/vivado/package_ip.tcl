# Package logiccap_ip as a Vivado IP -> build/ip_repo/logiccap_ip
#   vivado -mode batch -source vivado/package_ip.tcl
source [file join [file dirname [info script]] common.tcl]
if {!$LK_PART_OK} { error "KR260 (xck26) part not in this Vivado. Use the team Vivado $LK_VIVADO_VER." }

set ip_dir   [file join $LK_BUILD ip_repo logiccap_ip]
set pkg_proj [file join $LK_BUILD pkg_proj]
file delete -force $ip_dir $pkg_proj

create_project pkg_proj $pkg_proj -part $LK_PART -force
add_files [glob [file join $LK_ROOT rtl *.v]]
set_property top logiccap_ip [current_fileset]
update_compile_order -fileset sources_1

ipx::package_project -root_dir $ip_dir -vendor luckykernel -library user \
    -taxonomy /UserIP -import_files -set_current true -force
set core [ipx::current_core]

set_property name         logiccap_ip                       $core
set_property version      1.0                               $core
set_property display_name "LuckyKernel logiccap_ip"         $core
set_property description  "8ch continuous capture, 64 KiB AXIS chunks with TLAST" $core
set_property vendor_display_name "LuckyKernel"              $core

# s_axi / m_axis are inferred from the port names. Associate clock / reset.
ipx::associate_bus_interfaces -busif s_axi  -clock aclk $core
ipx::associate_bus_interfaces -busif m_axis -clock aclk $core
ipx::associate_bus_interfaces -clock aclk -reset aresetn $core

# irq -> interrupt interface (level-high)
if {[llength [ipx::get_bus_interfaces irq -of_objects $core]] == 0} {
    ipx::infer_bus_interface irq xilinx.com:signal:interrupt_rtl:1.0 $core
}
set irq_if [ipx::get_bus_interfaces irq -of_objects $core]
set sens [ipx::get_bus_parameters SENSITIVITY -of_objects $irq_if]
if {[llength $sens] == 0} { set sens [ipx::add_bus_parameter SENSITIVITY $irq_if] }
set_property value LEVEL_HIGH $sens

# CHUNK_LOG2 is fixed at 14 (64 KiB chunks) by contract -> not editable in the GUI
set p [ipx::get_user_parameters CHUNK_LOG2 -of_objects $core]
if {[llength $p] != 0} { set_property enablement_value false $p }

ipx::create_xgui_files $core
ipx::update_checksums  $core
ipx::check_integrity   $core
ipx::save_core         $core
close_project

puts "\n[OK] IP packaged: $ip_dir"
puts "     Add [file join $LK_BUILD ip_repo] as an IP repository in your Block Design project."
