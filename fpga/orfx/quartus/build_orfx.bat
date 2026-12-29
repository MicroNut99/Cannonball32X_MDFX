@echo off
rem build_orfx.bat - OutRun CD32X: the EverDrive PRO's renderer core (mega-pro.rbf: the FPGA draws the game and plays the FM effects: kit 15)
rem
rem Double-click it. It copies this repository's renderer, the debug recorder and the mapper (fpga\orfx, fpga\ordbg)
rem into krikzz's FPGA tree, builds the map_orfx project with Quartus, and copies the result to disc\mega-pro.rbf in
rem this repository (with disc\mega-pro.rbf.ares: "orfx15", for ares). Use it with EDCD_OR_CD32X_EDCD14_V4.32X (or
rem later): beside it on the SD card, or over USB (the Linux kit). Without it the SH2s draw, as before.
rem
rem The two folders below are the ones on the owner's PC; change them if yours differ.
set QUARTUS=S:\KoboPort\sega-toolchain-12.1\sega\altera_lite\quartus\bin64\quartus_sh.exe
set FPGA=S:\KoboPort\sega-toolchain-12.1\sega\fpga_work\mega-ed-pub\fpga

set REPO=%~dp0..\..\..
set SRC=%~dp0..
set DBG=%~dp0..\..\ordbg
if not exist "%QUARTUS%" ( echo *** Quartus not found: %QUARTUS% & pause & exit /b 1 )
if not exist "%FPGA%\fpga_pro\map_ssf\mega-pro.qsf" ( echo *** krikzz's FPGA tree not found: %FPGA% & pause & exit /b 1 )

if not exist "%FPGA%\mapper\map_orfx" mkdir "%FPGA%\mapper\map_orfx"
if not exist "%FPGA%\fpga_pro\map_orfx" mkdir "%FPGA%\fpga_pro\map_orfx"
copy /y "%SRC%\mapper\hub.sv"       "%FPGA%\mapper\map_orfx\" >nul
copy /y "%SRC%\mapper\map_orfx.sv" "%FPGA%\mapper\map_orfx\" >nul
copy /y "%DBG%\rtl\ordbg_core.sv"   "%FPGA%\mapper\map_orfx\" >nul
copy /y "%SRC%\rtl\orfx_core.sv"    "%FPGA%\mapper\map_orfx\" >nul
copy /y "%SRC%\rtl\orfx_snd.sv"     "%FPGA%\mapper\map_orfx\" >nul
rem krikzz's everdrive.sv with one line changed (the effects added to MD+'s music); his own file is not touched
copy /y "%SRC%\mapper\everdrive.sv" "%FPGA%\mapper\map_orfx\" >nul
rem krikzz's SSF mapper, unchanged: map_orfx runs it inside (as Rayman CD32X's map_rayfx does)
copy /y "%FPGA%\mapper\map_ssf\map_ssf.sv" "%FPGA%\mapper\map_orfx\" >nul
copy /y "%SRC%\quartus\mega-pro.qpf" "%FPGA%\fpga_pro\map_orfx\" >nul
copy /y "%SRC%\quartus\mega-pro.qsf" "%FPGA%\fpga_pro\map_orfx\" >nul
copy /y "%SRC%\quartus\topcfg.sv"    "%FPGA%\fpga_pro\map_orfx\" >nul

echo Building map_orfx with Quartus (5-10 minutes)...
pushd "%FPGA%\fpga_pro"
"%QUARTUS%" --flow compile map_orfx/mega-pro > map_orfx\build.log 2>&1
set RC=%ERRORLEVEL%
popd
echo.
type "%FPGA%\fpga_pro\map_orfx\output_files\mega-pro.fit.summary" 2>nul
type "%FPGA%\fpga_pro\map_orfx\output_files\mega-pro.sta.summary" 2>nul | findstr /i "Slack Clock"
if not "%RC%"=="0" ( echo *** Quartus stopped: see %FPGA%\fpga_pro\map_orfx\build.log & pause & exit /b 1 )
if not exist "%REPO%\disc" mkdir "%REPO%\disc"
copy /y "%FPGA%\fpga_pro\map_orfx\output_files\mega-pro.rbf" "%REPO%\disc\mega-pro.rbf" >nul
copy /y "%FPGA%\fpga_pro\map_orfx\output_files\mega-pro.fit.summary" "%REPO%\disc\orfx.fit.summary.txt" >nul
copy /y "%FPGA%\fpga_pro\map_orfx\output_files\mega-pro.sta.summary" "%REPO%\disc\orfx.sta.summary.txt" >nul
rem ares (ares_android + fpga\orfx\ares-orfx-model.patch): the sidecar names the model
>"%REPO%\disc\mega-pro.rbf.ares" echo orfx15
rem (the SD card folder beside this kit, if there is one: everything for the card in one place)
if exist "%REPO%\OutRun" copy /y "%REPO%\disc\mega-pro.rbf" "%REPO%\OutRun\mega-pro.rbf" >nul
certutil -hashfile "%REPO%\disc\mega-pro.rbf" MD5
echo.
echo Done: disc\mega-pro.rbf - the core, kit 15 (and in the OutRun folder beside this kit, if it is there).
echo Check the slack lines above: none may be negative.
pause
