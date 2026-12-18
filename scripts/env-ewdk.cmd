@echo off
rem Sets up the compiler environment from an EWDK (Enterprise WDK) image: call scripts\env-ewdk.cmd <path to the EWDK env script>
rem (default C:\tools\ewdk-env.cmd). Adds the UCRT/UM/shared/WinRT headers and libs that the plain env script leaves out.
if "%~1"=="" (set "EW=C:\tools\ewdk-env.cmd") else (set "EW=%~1")
call "%EW%" amd64 >nul 2>&1
set "KIT=%EWDK_ROOT%\Program Files\Windows Kits\10"
for /d %%v in ("%KIT%\Include\10.*") do set "SDKV=%%~nxv"
set "INCLUDE=%INCLUDE%;%KIT%\Include\%SDKV%\ucrt;%KIT%\Include\%SDKV%\um;%KIT%\Include\%SDKV%\shared;%KIT%\Include\%SDKV%\winrt"
set "LIB=%LIB%;%KIT%\Lib\%SDKV%\ucrt\x64;%KIT%\Lib\%SDKV%\um\x64"
