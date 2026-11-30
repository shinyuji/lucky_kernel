#!/usr/bin/env bash
# Vivado xsim simulation (Linux)
#   ./run_xsim.sh                    -> tb_logiccap_ip
#   ./run_xsim.sh tb_lc_sample_tick
#   ./run_xsim.sh tb_logiccap_ip gui
# Finds the team Vivado (2026.1) via ../vivado/env.sh
set -e
cd "$(dirname "$0")"
source ../vivado/env.sh
TB=${1:-tb_logiccap_ip}
MODE=${2:-}
command -v xvlog >/dev/null || { echo "[error] xvlog not found"; exit 1; }
rm -rf xsim.dir
xvlog --nolog $(cat files_rtl.txt) "../tb/${TB}.v"
xelab --nolog -debug typical -s "${TB}_snap" "${TB}"
if [ "$MODE" = "gui" ]; then
  xsim "${TB}_snap" -gui -tclbatch wave.tcl
else
  xsim "${TB}_snap" -R --nolog
fi
