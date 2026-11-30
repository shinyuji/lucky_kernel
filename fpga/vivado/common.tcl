# Common settings (sourced by the other scripts)
# Team environment (Jira SCRUM-7): Vitis / Vivado 2026.1, KR260
set LK_VIVADO_VER 2026.1
if {[version -short] ne $LK_VIVADO_VER} {
    puts "WARNING: this is Vivado [version -short], team version is $LK_VIVADO_VER"
}
set LK_ROOT  [file normalize [file join [file dirname [info script]] ..]]
set LK_BUILD [file join $LK_ROOT build]
set LK_PART  xck26-sfvc784-2LV-c

# Kria K26 (KR260) needs Vivado 2022.1 or newer. On an older Vivado the part
# does not exist: fall back to another installed part so RTL viewing and
# simulation still work. Synthesis results then are NOT for the KR260.
set LK_PART_OK 1
if {[llength [get_parts -quiet $LK_PART]] == 0} {
    set LK_PART_OK 0
    set alt [lindex [get_parts -quiet xczu*] 0]
    if {$alt eq ""} { set alt [lindex [get_parts -quiet] 0] }
    puts "WARNING: part $LK_PART not available in this Vivado ([version -short])."
    puts "WARNING: KR260 needs Vivado 2022.1+. Using $alt for RTL view / simulation only."
    set LK_PART $alt
}
file mkdir $LK_BUILD

# Returns the installed KR260 board part name, or "" if board files are missing
proc lk_kr260_board {} {
    set bps [lsort [get_board_parts -quiet *kr260*]]
    if {[llength $bps] == 0} { return "" }
    return [lindex $bps end]
}

# Latest installed VLNV for vendor:library:name (IP versions differ between Vivado releases)
proc lk_vlnv {vln} {
    set defs [lsort -dictionary [get_ipdefs -all -quiet "${vln}:*"]]
    if {[llength $defs] == 0} { return "" }
    return [lindex $defs end]
}
