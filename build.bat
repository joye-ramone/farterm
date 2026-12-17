@echo off
setlocal
rem Usage: build.bat [build-dir]   (default: .\build)
call "C:\Program Files\Microsoft Visual Studio\18\Professional\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1

set "CLANG_BIN=C:/Program Files/Microsoft Visual Studio/18/Professional/VC/Tools/Llvm/x64/bin"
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
