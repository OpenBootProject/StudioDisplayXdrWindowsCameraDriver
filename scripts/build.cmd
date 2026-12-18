@echo off
rem Builds and signs the driver package into build\pkg. The compiler environment must be set up first (scripts\env-ewdk.cmd, or a WDK prompt).
rem   scripts\build.cmd <path to hevcdec.dll> <path to the signing pfx>      (the pfx password comes from the PFX_PASSWORD variable)
setlocal
set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"
for %%i in ("%ROOT%") do set "ROOT=%%~dpi"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"
set "HEVC=%~1"
set "PFX=%~2"
if "%HEVC%"=="" (echo usage: build.cmd ^<hevcdec.dll^> ^<signing.pfx^>, with PFX_PASSWORD set & exit /b 1)
if "%PFX%"=="" (echo missing pfx & exit /b 1)
if not exist "%ROOT%\build\pkg" mkdir "%ROOT%\build\pkg"
pushd "%ROOT%\src\driver"
cl /nologo /LD /MT /O2 /W3 /EHsc /std:c++17 /DUNICODE /D_UNICODE xdrcamsrc.cpp /Fe:"%ROOT%\build\pkg\xdrcamsrc.dll" /Fo"%ROOT%\build\\" /link /NOLOGO /DEF:xdrcamsrc.def mfplat.lib mfuuid.lib mf.lib mfsensorgroup.lib ole32.lib uuid.lib winusb.lib advapi32.lib || exit /b 1
popd
pushd "%ROOT%\src\tools"
cl /nologo /MT /O2 /W3 /EHsc /DUNICODE /D_UNICODE csctl.cpp /Fe:"%ROOT%\build\pkg\csctl.exe" /Fo"%ROOT%\build\\" /link /NOLOGO advapi32.lib || exit /b 1
cl /nologo /MT /O2 /W3 /EHsc /std:c++17 /DUNICODE /D_UNICODE mfcap.cpp /Fe:"%ROOT%\build\pkg\mfcap.exe" /Fo"%ROOT%\build\\" /link /NOLOGO mfplat.lib mf.lib mfreadwrite.lib mfuuid.lib ole32.lib uuid.lib || exit /b 1
popd
copy /y "%ROOT%\src\driver\xdrcam.inf" "%ROOT%\build\pkg\" >nul
copy /y "%HEVC%" "%ROOT%\build\pkg\hevcdec.dll" >nul
powershell -NoProfile -ExecutionPolicy Bypass -File "%ROOT%\scripts\sign.ps1" -Pfx "%PFX%" -Files "%ROOT%\build\pkg\xdrcamsrc.dll","%ROOT%\build\pkg\hevcdec.dll" || exit /b 1
Inf2Cat /driver:"%ROOT%\build\pkg" /os:10_X64 || exit /b 1
powershell -NoProfile -ExecutionPolicy Bypass -File "%ROOT%\scripts\sign.ps1" -Pfx "%PFX%" -Files "%ROOT%\build\pkg\xdrcam.cat" || exit /b 1
copy /y "%ROOT%\certs\openboot-driver-signing.cer" "%ROOT%\build\pkg\" >nul
echo done: build\pkg
