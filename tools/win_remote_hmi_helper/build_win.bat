@echo off
setlocal

set "SCRIPT_DIR=%~dp0"
for %%I in ("%SCRIPT_DIR%..\..\out") do set "OUT_DIR=%%~fI"
if not exist "%OUT_DIR%" mkdir "%OUT_DIR%"
set "OUT_EXE=%OUT_DIR%\BMW-CIC-RemoteHMI-Helper.exe"

set "CSC=C:\Windows\Microsoft.NET\Framework\v4.0.30319\csc.exe"
if not exist "%CSC%" (
    for %%P in (csc.exe) do set "CSC=%%~$PATH:P"
)
if "%CSC%"=="" goto :no_csc

echo Compiling BMW-CIC-RemoteHMI-Helper.exe with %CSC% ...
"%CSC%" -nologo -platform:x86 -target:winexe -optimize+ -warnaserror -utf8output -codepage:65001 ^
    -r:System.dll -r:System.Core.dll -r:System.Drawing.dll -r:System.Windows.Forms.dll ^
    -out:"%OUT_EXE%" ^
    "%SCRIPT_DIR%Program.cs" ^
    "%SCRIPT_DIR%TracePatcher.cs" ^
    "%SCRIPT_DIR%EnvManager.cs" ^
    "%SCRIPT_DIR%NcsAutomator.cs" ^
    "%SCRIPT_DIR%MainForm.cs" ^
    "%SCRIPT_DIR%SelfTests.cs"

if errorlevel 1 goto :build_fail

echo [OK] Built: %OUT_EXE%

if /I "%~1"=="--test" goto :run_test
exit /b 0

:run_test
set "LOG_FILE=%OUT_DIR%\win_remote_hmi_selftest.log"
if exist "%LOG_FILE%" del /f /q "%LOG_FILE%"
start "" /wait "%OUT_EXE%" --self-test "%LOG_FILE%"
set "RC=%ERRORLEVEL%"
if exist "%LOG_FILE%" type "%LOG_FILE%"
if not exist "%LOG_FILE%" echo [ERROR] Self-test log was not created.
exit /b %RC%

:no_csc
echo [ERROR] csc.exe for .NET Framework 4.x not found.
exit /b 1

:build_fail
echo [ERROR] Build failed.
exit /b 1
