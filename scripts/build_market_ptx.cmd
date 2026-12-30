@echo off
setlocal
pushd "%~dp0.." || exit /b 1
if not exist .local mkdir .local
where nvcc >nul 2>nul || (echo CUDA Toolkit nvcc is required & exit /b 1)
where cl >nul 2>nul || call :load_vs
where cl >nul 2>nul || (echo Run from an x64 MSVC developer prompt & exit /b 1)
set "flags="
if "%~1"=="ordered" set "flags=-DV3_ORDERED_BATCH"
if "%~1"=="values" set "flags=-DV3_VALUE_STUDY"
nvcc %flags% -std=c++20 -arch=compute_75 -O3 --ptx -Xcompiler "/utf-8" native\cuda\live_basis.cu -o .local\live_basis.ptx
set "rc=%errorlevel%"
popd
exit /b %rc%

:load_vs
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do call "%%i\VC\Auxiliary\Build\vcvars64.bat"
exit /b
