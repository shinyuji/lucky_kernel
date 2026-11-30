@echo off
rem ============================================================
rem  Vivado xsim simulation (Windows)
rem  usage:  run_xsim.bat                      -> tb_logiccap_ip (integration test)
rem          run_xsim.bat tb_lc_sample_tick
rem          run_xsim.bat tb_logiccap_ip gui  -> open waveform GUI
rem ============================================================
setlocal
cd /d "%~dp0"

set TB=%1
if "%TB%"=="" set TB=tb_logiccap_ip
set MODE=%2

rem ---- find the team Vivado (default 2026.1; set LK_VIVADO_VER to change) ----
if not defined LK_VIVADO_VER set LK_VIVADO_VER=2026.1
for %%D in ("C:\AMDDesignTools\%LK_VIVADO_VER%\Vivado" "C:\Xilinx\%LK_VIVADO_VER%\Vivado" "C:\Xilinx\Vivado\%LK_VIVADO_VER%" "D:\AMDDesignTools\%LK_VIVADO_VER%\Vivado" "D:\Xilinx\%LK_VIVADO_VER%\Vivado" "D:\Xilinx\Vivado\%LK_VIVADO_VER%") do (
  if not defined VIVADO_SETTINGS if exist "%%~D\settings64.bat" set "VIVADO_SETTINGS=%%~D\settings64.bat"
)
if defined VIVADO_SETTINGS (
  echo [info] using %VIVADO_SETTINGS%
  call "%VIVADO_SETTINGS%"
) else (
  echo [warn] Vivado %LK_VIVADO_VER% not found in C:\AMDDesignTools, C:\Xilinx, D:\ - using whatever is on PATH
)
where xvlog >nul 2>nul
if errorlevel 1 (
  echo [error] xvlog not found. Run your Vivado settings64.bat first.
  exit /b 1
)

if exist xsim.dir rmdir /s /q xsim.dir

call xvlog --nolog ^
  ../rtl/lc_input_sync.v ^
  ../rtl/lc_sample_tick.v ^
  ../rtl/lc_src_mux.v ^
  ../rtl/lc_packer.v ^
  ../rtl/lc_bram_pp.v ^
  ../rtl/lc_bank_ctrl.v ^
  ../rtl/lc_stream_tx.v ^
  ../rtl/lc_ctrl_fsm.v ^
  ../rtl/lc_axil_regs.v ^
  ../rtl/logiccap_ip.v ^
  ../tb/%TB%.v
if errorlevel 1 ( echo [error] xvlog failed & exit /b 1 )

call xelab --nolog -debug typical -s %TB%_snap %TB%
if errorlevel 1 ( echo [error] xelab failed & exit /b 1 )

if /i "%MODE%"=="gui" (
  call xsim %TB%_snap -gui -tclbatch wave.tcl
) else (
  call xsim %TB%_snap -R --nolog
)
endlocal
