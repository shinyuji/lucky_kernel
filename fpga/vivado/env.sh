#!/usr/bin/env bash
# Source this to put the team Vivado on PATH (Linux / WSL2).
#   LK_VIVADO_VER=2026.1 (default) ; LK_VIVADO_SETTINGS=/path/settings64.sh to force one
LK_VIVADO_VER=${LK_VIVADO_VER:-2026.1}
if [ -z "$LK_VIVADO_SETTINGS" ]; then
  for d in /tools/Xilinx/$LK_VIVADO_VER/Vivado /tools/Xilinx/Vivado/$LK_VIVADO_VER \
           /opt/Xilinx/$LK_VIVADO_VER/Vivado  /opt/Xilinx/Vivado/$LK_VIVADO_VER \
           /opt/amd/$LK_VIVADO_VER/Vivado     /opt/AMD/$LK_VIVADO_VER/Vivado \
           $HOME/Xilinx/$LK_VIVADO_VER/Vivado $HOME/Xilinx/Vivado/$LK_VIVADO_VER \
           /tools/AMD/$LK_VIVADO_VER/Vivado; do
    [ -f "$d/settings64.sh" ] && { LK_VIVADO_SETTINGS=$d/settings64.sh; break; }
  done
fi
if [ -n "$LK_VIVADO_SETTINGS" ]; then
  echo "[info] using $LK_VIVADO_SETTINGS"
  # shellcheck disable=SC1090
  source "$LK_VIVADO_SETTINGS"
elif command -v vivado >/dev/null; then
  echo "[warn] Vivado $LK_VIVADO_VER not found in the usual places; using $(command -v vivado)"
else
  echo "[error] Vivado $LK_VIVADO_VER not found. Set LK_VIVADO_SETTINGS=/path/to/Vivado/settings64.sh"
  return 1 2>/dev/null || exit 1
fi
