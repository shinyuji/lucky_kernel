# ============================================================
# KR260 system project + Block Design (reference / bring-up)
#   vivado -mode batch -source vivado/build_bd.tcl
#
# Needs: Vivado 2026.1 (team version) with KR260 board files, and package_ip.tcl run first.
# Owner of the final Block Design is to be agreed with the driver side;
# this script encodes the interface spec so both sides start from the same BD.
#
#   PS M_AXI_HPM0_FPD -> SmartConnect -> logiccap_0/s_axi   (0xA000_0000, 4 KB)
#                                     -> axi_dma_0/S_AXI_LITE (0xA001_0000, 64 KB)
#   logiccap_0/m_axis -> axi_dma_0/S_AXIS_S2MM
#   axi_dma_0/M_AXI_SG, M_AXI_S2MM -> SmartConnect -> PS S_AXI_HP0_FPD
#   irq: logiccap_0/irq -> xlconcat In0, axi_dma_0/s2mm_introut -> In1 -> pl_ps_irq0
#        => GIC SPI 89 (logiccap), SPI 90 (DMA)
#   clock: pl_clk0 100 MHz for everything, one reset (proc_sys_reset)
#   din[7:0] -> external port "din"
# ============================================================
source [file join [file dirname [info script]] common.tcl]

set proj_dir [file join $LK_BUILD lk_system]
set ip_repo  [file join $LK_BUILD ip_repo]

if {![file exists [file join $ip_repo logiccap_ip component.xml]]} {
    error "IP not packaged yet. Run vivado/package_ip.tcl first."
}

if {!$LK_PART_OK} { error "KR260 (xck26) part not in this Vivado. Use the team Vivado $LK_VIVADO_VER." }
create_project lk_system $proj_dir -part $LK_PART -force
set bp [lk_kr260_board]
if {$bp eq ""} {
    error "KR260 board files not found. Install them (Vivado: Tools > Vivado Store > Boards) and retry."
}
set_property board_part $bp [current_project]
puts "Using board part: $bp"

set_property ip_repo_paths $ip_repo [current_project]
update_ip_catalog

create_bd_design lk_bd

# ---------------- Zynq UltraScale+ PS ----------------
set ps [create_bd_cell -type ip -vlnv [lk_vlnv xilinx.com:ip:zynq_ultra_ps_e] zynq_ps]
apply_bd_automation -rule xilinx.com:bd_rule:zynq_ultra_ps_e \
    -config {apply_board_preset "1"} $ps
set_property -dict [list \
    CONFIG.PSU__USE__M_AXI_GP0             {1} \
    CONFIG.PSU__USE__M_AXI_GP1             {0} \
    CONFIG.PSU__USE__M_AXI_GP2             {0} \
    CONFIG.PSU__USE__S_AXI_GP2             {1} \
    CONFIG.PSU__USE__IRQ0                  {1} \
    CONFIG.PSU__FPGA_PL0_ENABLE            {1} \
    CONFIG.PSU__CRL_APB__PL0_REF_CTRL__FREQMHZ {100} \
] $ps

# ---------------- logiccap_ip ----------------
set lc_vlnv [lindex [get_ipdefs -all *:logiccap_ip:*] 0]
if {$lc_vlnv eq ""} { error "logiccap_ip not found in IP catalog ($ip_repo)" }
set lc [create_bd_cell -type ip -vlnv $lc_vlnv logiccap_0]

# ---------------- AXI DMA (SG, S2MM only) ----------------
set dma [create_bd_cell -type ip -vlnv [lk_vlnv xilinx.com:ip:axi_dma] axi_dma_0]
set_property -dict [list \
    CONFIG.c_include_sg              {1} \
    CONFIG.c_include_mm2s            {0} \
    CONFIG.c_include_s2mm            {1} \
    CONFIG.c_sg_length_width         {26} \
    CONFIG.c_s2mm_burst_size         {16} \
    CONFIG.c_sg_include_stscntrl_strm {0} \
] $dma

# ---------------- control path: PS -> logiccap / DMA registers ----------------
apply_bd_automation -rule xilinx.com:bd_rule:axi4 -config [list \
    Clk_master {Auto} Clk_slave {Auto} Clk_xbar {Auto} \
    Master {/zynq_ps/M_AXI_HPM0_FPD} Slave {/logiccap_0/s_axi} \
    ddr_seg {Auto} intc_ip {New AXI SmartConnect} master_apm {0}] \
    [get_bd_intf_pins logiccap_0/s_axi]
apply_bd_automation -rule xilinx.com:bd_rule:axi4 -config [list \
    Clk_master {Auto} Clk_slave {Auto} Clk_xbar {Auto} \
    Master {/zynq_ps/M_AXI_HPM0_FPD} Slave {/axi_dma_0/S_AXI_LITE} \
    ddr_seg {Auto} intc_ip {Auto} master_apm {0}] \
    [get_bd_intf_pins axi_dma_0/S_AXI_LITE]

# ---------------- data path: DMA -> PS HP0 (DDR) ----------------
apply_bd_automation -rule xilinx.com:bd_rule:axi4 -config [list \
    Clk_master {Auto} Clk_slave {Auto} Clk_xbar {Auto} \
    Master {/axi_dma_0/M_AXI_SG} Slave {/zynq_ps/S_AXI_HP0_FPD} \
    ddr_seg {Auto} intc_ip {New AXI SmartConnect} master_apm {0}] \
    [get_bd_intf_pins zynq_ps/S_AXI_HP0_FPD]
apply_bd_automation -rule xilinx.com:bd_rule:axi4 -config [list \
    Clk_master {Auto} Clk_slave {Auto} Clk_xbar {Auto} \
    Master {/axi_dma_0/M_AXI_S2MM} Slave {/zynq_ps/S_AXI_HP0_FPD} \
    ddr_seg {Auto} intc_ip {Auto} master_apm {0}] \
    [get_bd_intf_pins axi_dma_0/M_AXI_S2MM]

# ---------------- AXIS: logiccap -> DMA ----------------
connect_bd_intf_net [get_bd_intf_pins logiccap_0/m_axis] [get_bd_intf_pins axi_dma_0/S_AXIS_S2MM]

# ---------------- make sure every clock pin is on pl_clk0 ----------------
set clk_net [get_bd_nets -of_objects [get_bd_pins zynq_ps/pl_clk0]]
foreach pin {logiccap_0/aclk axi_dma_0/s_axi_lite_aclk axi_dma_0/m_axi_sg_aclk \
             axi_dma_0/m_axi_s2mm_aclk zynq_ps/maxihpm0_fpd_aclk zynq_ps/saxihp0_fpd_aclk} {
    set p [get_bd_pins -quiet $pin]
    if {$p ne "" && [llength [get_bd_nets -quiet -of_objects $p]] == 0} {
        connect_bd_net [get_bd_pins zynq_ps/pl_clk0] $p
        puts "connected $pin to pl_clk0"
    }
}
# same reset for logiccap and DMA (automation creates rst_ps8_0_*)
set rst_cell [lindex [get_bd_cells -quiet -filter {VLNV =~ "*proc_sys_reset*"}] 0]
if {$rst_cell ne ""} {
    foreach pin {logiccap_0/aresetn axi_dma_0/axi_resetn} {
        set p [get_bd_pins -quiet $pin]
        if {$p ne "" && [llength [get_bd_nets -quiet -of_objects $p]] == 0} {
            connect_bd_net [get_bd_pins $rst_cell/peripheral_aresetn] $p
            puts "connected $pin to $rst_cell/peripheral_aresetn"
        }
    }
}

# ---------------- interrupts ----------------
# Vivado 2024.2+ : inline_hdl ilconcat; older : xlconcat (same ports)
set cc_vlnv [lk_vlnv xilinx.com:inline_hdl:ilconcat]
if {$cc_vlnv eq ""} { set cc_vlnv [lk_vlnv xilinx.com:ip:xlconcat] }
set cc [create_bd_cell -type ip -vlnv $cc_vlnv irq_concat]
set_property CONFIG.NUM_PORTS {2} $cc
connect_bd_net [get_bd_pins logiccap_0/irq]         [get_bd_pins irq_concat/In0]
connect_bd_net [get_bd_pins axi_dma_0/s2mm_introut] [get_bd_pins irq_concat/In1]
connect_bd_net [get_bd_pins irq_concat/dout]        [get_bd_pins zynq_ps/pl_ps_irq0]

# ---------------- external din ----------------
make_bd_pins_external [get_bd_pins logiccap_0/din]
set_property name din [get_bd_ports -filter {NAME =~ "din*"}]

# ---------------- addresses ----------------
assign_bd_address
proc lk_set_seg {pattern off rng} {
    set segs [get_bd_addr_segs -quiet zynq_ps/Data/$pattern]
    if {[llength $segs] == 0} {
        puts "WARNING: address segment zynq_ps/Data/$pattern not found - set it in Address Editor"
        return
    }
    foreach s $segs {
        set_property offset $off $s
        set_property range  $rng $s
    }
}
lk_set_seg SEG_logiccap_0_*  0xA0000000 4K
lk_set_seg SEG_axi_dma_0_*   0xA0010000 64K

validate_bd_design
regenerate_bd_layout
save_bd_design

# ---------------- wrapper + constraints ----------------
set bd_file [get_files lk_bd.bd]
generate_target all $bd_file
set wrapper [make_wrapper -files $bd_file -top]
add_files -norecurse $wrapper
set_property top lk_bd_wrapper [current_fileset]
add_files -fileset constrs_1 [file join $LK_ROOT constr kr260_top.xdc]
update_compile_order -fileset sources_1

puts "\n[OK] Block Design created: $proj_dir/lk_system.xpr"
puts "     Address map:"
foreach aseg [get_bd_addr_segs -quiet zynq_ps/Data/*] {
    puts [format "       %-45s offset %s range %s" $aseg [get_property offset $aseg] [get_property range $aseg]]
}
puts "     Next: vivado -mode batch -source vivado/build_bitstream.tcl"
