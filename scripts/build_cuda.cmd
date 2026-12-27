@echo off
setlocal
pushd "%~dp0.." || exit /b 1
if not exist .local mkdir .local
where nvcc >nul 2>nul || (echo CUDA Toolkit nvcc is required & exit /b 1)
where cl >nul 2>nul || call :load_vs
where cl >nul 2>nul || (echo Run from an x64 MSVC developer prompt & exit /b 1)
if not defined V3_CUDA_ARCH set "V3_CUDA_ARCH=sm_75"
nvcc -std=c++20 -O3 -arch=%V3_CUDA_ARCH% -Xcompiler "/O2,/openmp,/utf-8" native\cuda\market_replay.cu -o .local\market_replay.exe
set "rc=%errorlevel%"
popd
exit /b %rc%

:load_vs
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do call "%%i\VC\Auxiliary\Build\vcvars64.bat"
exit /b
