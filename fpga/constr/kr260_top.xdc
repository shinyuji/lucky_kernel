# ============================================================
# Constraints for the KR260 system top (Block Design wrapper)
#   din[7:0] : Pmod inputs, asynchronous -> 2-FF sync in lc_input_sync
# ============================================================
set_property IOSTANDARD LVCMOS33 [get_ports {din[*]}]
set_false_path -from [get_ports {din[*]}]

# ---- Pmod pin assignment (TBD: confirm from the KR260 schematic / board files) ----
# set_property PACKAGE_PIN <pin> [get_ports {din[0]}]
# set_property PACKAGE_PIN <pin> [get_ports {din[1]}]
# set_property PACKAGE_PIN <pin> [get_ports {din[2]}]
# set_property PACKAGE_PIN <pin> [get_ports {din[3]}]
# set_property PACKAGE_PIN <pin> [get_ports {din[4]}]
# set_property PACKAGE_PIN <pin> [get_ports {din[5]}]
# set_property PACKAGE_PIN <pin> [get_ports {din[6]}]
# set_property PACKAGE_PIN <pin> [get_ports {din[7]}]
