# ============================================================
# Constraints for the KR260 system top (Block Design wrapper)
#   din[7:0] : Pmod inputs, asynchronous -> 2-FF sync in lc_input_sync
# ============================================================
set_property IOSTANDARD LVCMOS33 [get_ports {din[*]}]
set_false_path -from [get_ports {din[*]}]

# CH0..CH3 -> PMOD2 row A (IO1..IO4), CH4..CH7 -> PMOD1 row B (IO5..IO8)
# PMOD1 row A is not used.
set_property PACKAGE_PIN J11 [get_ports {din[0]}]
set_property PACKAGE_PIN J10 [get_ports {din[1]}]
set_property PACKAGE_PIN K13 [get_ports {din[2]}]
set_property PACKAGE_PIN K12 [get_ports {din[3]}]
set_property PACKAGE_PIN B10 [get_ports {din[4]}]
set_property PACKAGE_PIN E12 [get_ports {din[5]}]
set_property PACKAGE_PIN D11 [get_ports {din[6]}]
set_property PACKAGE_PIN B11 [get_ports {din[7]}]
