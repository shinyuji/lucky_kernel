#!/usr/bin/env bash
# Run a Vivado batch script (Linux / WSL2)
#   bash vivado/run.sh create_project
#   bash vivado/run.sh ooc_synth
#   bash vivado/run.sh package_ip
#   bash vivado/run.sh build_bd
#   bash vivado/run.sh build_bitstream [allow_unplaced_io]
set -e
[ -z "$1" ] && { echo "usage: run.sh <script name without .tcl> [args]"; exit 1; }
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/vivado/env.sh"
cd "$ROOT"; mkdir -p build
S=$1; shift
if [ $# -gt 0 ]; then
  vivado -mode batch -nojournal -log "build/$S.log" -source "vivado/$S.tcl" -tclargs "$@"
else
  vivado -mode batch -nojournal -log "build/$S.log" -source "vivado/$S.tcl"
fi
