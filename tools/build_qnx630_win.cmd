@echo off
setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0\.." || exit /b 1

echo ============================================================
echo   BMW E92 CIC MOIP Read-Only Probe - QNX 6.3.x SH-4 Builder
echo ============================================================

if defined QNX_HOST if defined QNX_TARGET goto :found_env

for %%R in (
  "C:\QNX630"
  "D:\QNX630"
  "C:\QNX632"
  "D:\QNX632"
  "C:\Program Files\QNX630"
  "C:\Program Files (x86)\QNX630"
  "C:\Program Files\QNX632"
  "C:\Program Files (x86)\QNX632"
) do (
  if exist "%%~R\host\win32\x86\usr\bin" if exist "%%~R\target\qnx6" (
    set "QNX_HOST=%%~R\host\win32\x86"
    set "QNX_TARGET=%%~R\target\qnx6"
    goto :found_env
  )
)

echo [ERROR] QNX_HOST / QNX_TARGET not found.
echo Please set QNX_HOST and QNX_TARGET environment variables, or install QNX Momentics 6.3.0 to C:\QNX630.
pause
exit /b 1

:found_env
set "PATH=%QNX_HOST%\usr\bin;%PATH%"
echo QNX_HOST=%QNX_HOST%
echo QNX_TARGET=%QNX_TARGET%

if not exist "out\qnx_sh4" mkdir "out\qnx_sh4"

set "SRCS=src\core\math_u32.c src\core\moip_ro.c src\core\telemetry.c src\core\statusbar_b0909.c src\core\ui_model.c src\plat\plat_qnx_sh4.c tools\moip_probe.c"
set "FLAGS=-O2 -Wall -Wextra -fno-builtin -DSDATA_NO_THREADS -Iinclude"
set "BUILT=0"

if exist "%QNX_HOST%\usr\bin\qcc.exe" (
  echo [1/3] Trying qcc -Vgcc_ntoshle -Wc,-std=c99 ...
  "%QNX_HOST%\usr\bin\qcc.exe" -Vgcc_ntoshle -Wc,-std=c99 %FLAGS% %SRCS% -lsocket -o "out\qnx_sh4\moip_probe"
  if not errorlevel 1 set "BUILT=1"
)

if "%BUILT%"=="0" if exist "%QNX_HOST%\usr\bin\ntosh-gcc-3.3.5.exe" (
  echo [1/3] Trying ntosh-gcc-3.3.5 -m4 -ml -std=c99 ...
  "%QNX_HOST%\usr\bin\ntosh-gcc-3.3.5.exe" -m4 -ml -std=c99 %FLAGS% %SRCS% -lsocket -o "out\qnx_sh4\moip_probe"
  if not errorlevel 1 set "BUILT=1"
)

if "%BUILT%"=="0" if exist "%QNX_HOST%\usr\bin\ntosh-gcc.exe" (
  echo [1/3] Trying ntosh-gcc -m4 -ml -std=c99 ...
  "%QNX_HOST%\usr\bin\ntosh-gcc.exe" -m4 -ml -std=c99 %FLAGS% %SRCS% -lsocket -o "out\qnx_sh4\moip_probe"
  if not errorlevel 1 set "BUILT=1"
)

if "%BUILT%"=="0" (
  echo [ERROR] Failed to compile moip_probe with QNX SH-4 toolchain.
  pause
  exit /b 1
)

echo [2/3] Built out\qnx_sh4\moip_probe successfully.
where python >nul 2>&1
if not errorlevel 1 (
  if exist "tools\verify_sh4_elf.py" (
    python "tools\verify_sh4_elf.py" --exec "out\qnx_sh4\moip_probe"
    if errorlevel 1 (
      echo [ERROR] SH-4 ELF whitelist verification failed.
      pause
      exit /b 1
    )
  )
)

echo [3/3] Packaging USB_OUT (with encrypted copie_scr.sh) ...
where python >nul 2>&1
if not errorlevel 1 (
  python "tools\make_probe_usb.py" --out "USB_OUT" --probe-bin "out\qnx_sh4\moip_probe"
) else (
  echo Python not found; using built-in PowerShell encoder fallback...
  powershell -NoProfile -ExecutionPolicy Bypass -File "tools\make_probe_usb.ps1" -OutDir "USB_OUT" -ProbeBin "out\qnx_sh4\moip_probe"
)
if errorlevel 1 (
  echo [ERROR] Failed to package USB_OUT.
  pause
  exit /b 1
)

echo.
echo ============================================================
echo   DONE! Copy ALL contents inside USB_OUT\ to the root of a
echo   FAT32 USB flash drive, then insert into BMW E92 glovebox.
echo ============================================================
pause
exit /b 0
