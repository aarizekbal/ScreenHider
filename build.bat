@echo off
REM ScreenHider build. Produces a self-contained set in build\:
REM   ScreenHider.exe            (x64 app)
REM   ScreenHiderHook64.dll      (x64 injection payload)
REM   ScreenHiderHook32.dll      (x86 injection payload, for 32-bit targets)
REM   ScreenHiderInject32.exe    (x86 hook installer, for 32-bit targets)
REM All static-CRT (/MT) => no VC++ redistributable needed on the target machine.

set VCBASE=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build
if not exist "%VCBASE%\vcvars64.bat" (
  echo ERROR: VS Build Tools 2022 C++ workload not found.
  exit /b 1
)

cd /d "%~dp0"
if not exist build mkdir build

REM ---------- x64: payload DLL, resources, app ----------
setlocal
call "%VCBASE%\vcvars64.bat" >nul 2>&1

echo [x64] injection payload...
cl /nologo /std:c++17 /O2 /MT /EHsc /W3 /LD /DUNICODE /D_UNICODE ^
   /Fo:build\payload64_ /Fe:build\ScreenHiderHook64.dll ^
   src\payload.cpp /link /DLL /DEF:src\payload.def user32.lib ole32.lib
if errorlevel 1 (echo X64 PAYLOAD FAILED & exit /b 1)

echo [x64] resources...
rc /nologo /fo build\app.res src\app.rc
if errorlevel 1 (echo RESOURCE FAILED & exit /b 1)

echo [x64] app...
cl /nologo /std:c++17 /O2 /MT /EHsc /W3 /DUNICODE /D_UNICODE ^
   /Fo:build\app_ /Fe:build\ScreenHider.exe ^
   src\main.cpp build\app.res ^
   /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED /MANIFESTINPUT:src\app.manifest
if errorlevel 1 (echo APP FAILED & exit /b 1)
endlocal

echo.
echo BUILD OK
for %%F in (build\ScreenHider.exe)         do echo   ScreenHider.exe        %%~zF bytes
for %%F in (build\ScreenHiderHook64.dll)   do echo   ScreenHiderHook64.dll  %%~zF bytes
