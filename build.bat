@echo off
setlocal
rem Usage: build.bat [build-dir]   (default: .\build)
rem Needs Visual Studio, any edition, with the "C++ Clang tools for Windows" component.

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VS="
if exist "%VSWHERE%" for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -property installationPath`) do set "VS=%%i"
if not defined VS echo build.bat: Visual Studio was not found.>&2& exit /b 1
if not exist "%VS%\VC\Auxiliary\Build\vcvars64.bat" echo build.bat: "%VS%" has no C++ tools. Add "Desktop development with C++" in the Visual Studio Installer.>&2& exit /b 1

set "llvmX64="
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
if not exist "%llvmX64%\clang-cl.exe" goto :no_clang
if not exist "%llvmX64%\lld-link.exe" goto :no_clang

set "CLANG_BIN=%llvmX64:\=/%"
set "BUILD_DIR=%~1"
if "%BUILD_DIR%"=="" set "BUILD_DIR=%~dp0build"

cmake -S "%~dp0." -B "%BUILD_DIR%" -G Ninja ^
  -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_C_COMPILER="%CLANG_BIN%/clang-cl.exe" ^
  -DCMAKE_CXX_COMPILER="%CLANG_BIN%/clang-cl.exe" ^
  -DCMAKE_LINKER="%CLANG_BIN%/lld-link.exe"
if errorlevel 1 exit /b 1

cmake --build "%BUILD_DIR%"
if errorlevel 1 exit /b 1
exit /b 0

:no_clang
echo build.bat: "%VS%" has no clang-cl and lld-link. Add "C++ Clang tools for Windows" in the Visual Studio Installer.>&2
exit /b 1
