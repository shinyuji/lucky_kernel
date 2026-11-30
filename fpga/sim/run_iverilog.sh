#!/usr/bin/env bash
# Icarus Verilog simulation (Linux / WSL / MSYS2)
#   ./run_iverilog.sh                  -> tb_logiccap_ip
#   ./run_iverilog.sh tb_lc_sample_tick
# Waveform: open build/<tb>.vcd with GTKWave
set -e
cd "$(dirname "$0")"
TB=${1:-tb_logiccap_ip}
mkdir -p build
iverilog -g2005 -Wall -o "build/${TB}.vvp" -s "${TB}" $(cat files_rtl.txt) "../tb/${TB}.v"
vvp -n "build/${TB}.vvp" +vcd="build/${TB}.vcd"
