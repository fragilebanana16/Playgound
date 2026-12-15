@echo off
REM Move to the directory containing this script
cd /d "%~dp0"

REM Configure CMake: source is current dir, build dir is "build"
cmake -B build -S .
if errorlevel 1 (
    echo [FAILED] CMake configure failed
    exit /b 1
)

echo [DONE] Configure complete, build directory created