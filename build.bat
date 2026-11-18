@echo off
REM Build assetlister.asi. Needs Visual Studio Build Tools with the "Desktop development with
REM C++" workload. Adapted from texoverride's build.bat.
cd /d "%~dp0"

if "%VSCMD_ARG_TGT_ARCH%"=="x64" goto build
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
  echo Visual Studio Build Tools not found. Install "Desktop development with C++".
  exit /b 1
)
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -all -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if "%VSPATH%"=="" (
  echo Found Visual Studio but not the C++ tools. Add the "Desktop development with C++" workload.
  exit /b 1
)
call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

:build
rc /nologo /fo assetlister.res assetlister.rc || exit /b 1
REM /MT: no VC runtime DLLs needed in FiveM's directory. No /clr: asi-five refuses managed DLLs.
REM minhook is vendored C, compiled on its own so the warnings printed are only ever ours.
cl /nologo /c /W0 /O2 /MT /DNDEBUG /I minhook\include ^
   minhook\src\buffer.c minhook\src\hook.c minhook\src\trampoline.c minhook\src\hde\hde64.c || exit /b 1
cl /nologo /std:c++17 /W4 /O2 /MT /EHsc /DNDEBUG /LD /I minhook\include ^
   dllmain.cpp src\*.cpp ^
   buffer.obj hook.obj trampoline.obj hde64.obj ^
   assetlister.res /Fe:assetlister.asi /link /DLL user32.lib /Brepro || exit /b 1

del /q *.obj *.res *.exp *.lib 2>nul
echo.
echo Built assetlister.asi
echo Copy it to: %LOCALAPPDATA%\FiveM\FiveM.app\plugins\
