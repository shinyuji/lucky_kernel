@echo off
rem ============================================================
rem  Run a Vivado batch script from this folder (Windows)
rem  usage:  vivado\run.bat create_project
rem          vivado\run.bat ooc_synth
rem          vivado\run.bat package_ip
rem          vivado\run.bat build_bd
rem          vivado\run.bat build_bitstream [allow_unplaced_io]
rem ============================================================
setlocal
if "%1"=="" ( echo usage: run.bat ^<script name without .tcl^> [args] & exit /b 1 )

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
where vivado >nul 2>nul
if errorlevel 1 ( echo [error] vivado not found. Run your Vivado settings64.bat first. & exit /b 1 )

cd /d "%~dp0.."
if not exist build mkdir build
if "%2"=="" (
  call vivado -mode batch -nojournal -log build\%1.log -source vivado\%1.tcl
) else (
  call vivado -mode batch -nojournal -log build\%1.log -source vivado\%1.tcl -tclargs %2 %3
)
endlocal
