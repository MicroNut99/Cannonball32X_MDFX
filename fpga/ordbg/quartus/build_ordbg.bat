@echo off
rem build_ordbg.bat - OutRun CD32X: the EverDrive PRO's debug core (mega-pro.rbf)
rem
rem Double-click it. It copies this repository's recorder and mapper (fpga\ordbg) into krikzz's FPGA tree, builds
rem the map_ordbg project with Quartus, and copies the result to disc\mega-pro.rbf in this repository (with
rem disc\mega-pro.rbf.ares, the line that tells ares which model it is). Put mega-pro.rbf on the SD card in the
rem same folder as EDCD_<name>.32X (edcd\build_edcd.sh), or send both over USB with fpga\ordbg\usb\or_usb.bat.
rem Delete the file and the cart is the standard EverDrive again; the game runs the same, its panel says NONE.
rem
rem The two folders below are the ones on the owner's PC; change them if yours differ.
set QUARTUS=S:\KoboPort\sega-toolchain-12.1\sega\altera_lite\quartus\bin64\quartus_sh.exe
set FPGA=S:\KoboPort\sega-toolchain-12.1\sega\fpga_work\mega-ed-pub\fpga

set REPO=%~dp0..\..\..
set SRC=%~dp0..
if not exist "%QUARTUS%" ( echo *** Quartus not found: %QUARTUS% & pause & exit /b 1 )
if not exist "%FPGA%\fpga_pro\map_ssf\mega-pro.qsf" ( echo *** krikzz's FPGA tree not found: %FPGA% & pause & exit /b 1 )

if not exist "%FPGA%\mapper\map_ordbg" mkdir "%FPGA%\mapper\map_ordbg"
if not exist "%FPGA%\fpga_pro\map_ordbg" mkdir "%FPGA%\fpga_pro\map_ordbg"
copy /y "%SRC%\mapper\hub.sv"       "%FPGA%\mapper\map_ordbg\" >nul
copy /y "%SRC%\mapper\map_ordbg.sv" "%FPGA%\mapper\map_ordbg\" >nul
copy /y "%SRC%\rtl\ordbg_core.sv"   "%FPGA%\mapper\map_ordbg\" >nul
rem krikzz's SSF mapper, unchanged: map_ordbg runs it inside (as Rayman CD32X's map_rayfx and Jumping Flash's map_jfgeo do)
copy /y "%FPGA%\mapper\map_ssf\map_ssf.sv" "%FPGA%\mapper\map_ordbg\" >nul
copy /y "%SRC%\quartus\mega-pro.qpf" "%FPGA%\fpga_pro\map_ordbg\" >nul
copy /y "%SRC%\quartus\mega-pro.qsf" "%FPGA%\fpga_pro\map_ordbg\" >nul
copy /y "%SRC%\quartus\topcfg.sv"    "%FPGA%\fpga_pro\map_ordbg\" >nul

echo Building map_ordbg with Quartus (a few minutes)...
pushd "%FPGA%\fpga_pro"
"%QUARTUS%" --flow compile map_ordbg/mega-pro > map_ordbg\build.log 2>&1
set RC=%ERRORLEVEL%
popd
echo.
type "%FPGA%\fpga_pro\map_ordbg\output_files\mega-pro.fit.summary" 2>nul
type "%FPGA%\fpga_pro\map_ordbg\output_files\mega-pro.sta.summary" 2>nul | findstr /i "Slack Clock"
if not "%RC%"=="0" ( echo *** Quartus stopped: see %FPGA%\fpga_pro\map_ordbg\build.log & pause & exit /b 1 )
if not exist "%REPO%\disc" mkdir "%REPO%\disc"
copy /y "%FPGA%\fpga_pro\map_ordbg\output_files\mega-pro.rbf" "%REPO%\disc\mega-pro.rbf" >nul
copy /y "%FPGA%\fpga_pro\map_ordbg\output_files\mega-pro.fit.summary" "%REPO%\disc\ordbg.fit.summary.txt" >nul
copy /y "%FPGA%\fpga_pro\map_ordbg\output_files\mega-pro.sta.summary" "%REPO%\disc\ordbg.sta.summary.txt" >nul
rem ares (ares_android, branch ordbg-model): the sidecar names the model
>"%REPO%\disc\mega-pro.rbf.ares" echo ordbg
certutil -hashfile "%REPO%\disc\mega-pro.rbf" MD5
echo.
echo Done: disc\mega-pro.rbf - copy it next to the EDCD_*.32X launcher on the SD card (or use usb\or_usb.bat).
echo Check the slack lines above: none may be negative.
pause
