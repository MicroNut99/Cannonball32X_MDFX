@echo off
rem or_usb.bat - OutRun CD32X: start the game from the PC over the Mega EverDrive PRO's USB port, with the debug
rem core, and read what the core recorded (krikzz's edlink.exe, github.com/krikzz/MEGA-PRO).
rem
rem   or_usb.bat                      the launcher and core named below, read after 60 s
rem   or_usb.bat 120                  read after 120 s
rem   or_usb.bat read                 only read (the game already running, or hung): nothing restarted
rem
rem The console must be ON and at the EverDrive's file list, the disc in the Sega CD. Reading the core does not
rem stop the game (the core's bytes are its own, not the cart's memory): read as often as you like. Each read
rem writes or_<time>.bin and or_<time>.txt (or_dump.py's report) here. Send the .txt (or the .bin) to Claude.
cd /d %~dp0
rem --- change these to yours ---------------------------------------------------------------------------
set EDLINK=edlink.exe
set PORT=
rem   (set PORT=--port COM6 if edlink does not find the cart by itself)
set LAUNCHER=..\..\..\disc\EDCD_OR_CD32X_EDCD14_V2.32X
set CORE=..\..\..\disc\mega-pro.rbf
rem -------------------------------------------------------------------------------------------------------
set WAIT=%1
if "%WAIT%"=="" set WAIT=60
for /f "tokens=1-3 delims=:.," %%a in ("%time: =0%") do set T=%%a%%b%%c
if /i "%WAIT%"=="read" goto read
if not exist "%LAUNCHER%" ( echo *** no launcher %LAUNCHER% & pause & exit /b 1 )
if not exist "%CORE%" ( echo *** no core %CORE% - build it with fpga\ordbg\quartus\build_ordbg.bat & pause & exit /b 1 )
echo Starting %LAUNCHER% with %CORE% ...
%EDLINK% %PORT% run --file "%LAUNCHER%" --fpga "%CORE%"
echo Waiting %WAIT% s (play, or let the attract mode run) ...
timeout /t %WAIT% /nobreak > nul
:read
echo Reading the core (4 KB of the mapper's own bytes, 0x1830000) ...
%EDLINK% %PORT% memrd --addr 0x1830000 --len 0x1000 --file or_%T%.bin
python or_dump.py or_%T%.bin > or_%T%.txt 2>&1 || py or_dump.py or_%T%.bin > or_%T%.txt 2>&1
type or_%T%.txt
echo.
echo Wrote or_%T%.bin and or_%T%.txt
pause
