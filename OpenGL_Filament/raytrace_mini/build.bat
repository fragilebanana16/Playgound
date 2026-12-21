@echo off
REM Move to the directory containing this script
cd /d "%~dp0"

REM Ensure the build directory exists
if not exist "build" (
    echo [ERROR] build directory not found. Run 1_configure.bat first.
    exit /b 1
)

REM Step 1: Build the project
echo [1/2] Building...
cmake --build build --config Debug
if errorlevel 1 (
    echo [FAILED] Build failed
    pause
    exit /b 1
)

REM Step 2: Run the executable and redirect output to image.ppm
echo [2/2] Running and writing image.ppm...

REM Auto-detect executable path:
REM   VS multi-config generator -> build\Debug\raytracer.exe
REM   MinGW/Ninja single-config -> build\raytracer.exe
set "EXE=build\Debug\raytracer.exe"
if not exist "%EXE%" set "EXE=build\raytracer.exe"

if not exist "%EXE%" (
    echo [ERROR] raytracer.exe not found
    exit /b 1
)

"%EXE%" > image.ppm
if errorlevel 1 (
    echo [FAILED] Run failed
    pause
    exit /b 1
)

echo [DONE] Output written to: %cd%\image.ppm
