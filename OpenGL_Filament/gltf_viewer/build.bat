@echo off
setlocal enabledelayedexpansion

:: Project root (directory of this bat file)
set "ROOT=%~dp0"
set "BUILD_DIR=%ROOT%build"
set "EXE_REL=build\Release\modelviewer.exe"
set "CONFIG=Release"
set "GENERATOR=Visual Studio 17 2022"

:BUILD_LOOP
cd /d "%ROOT%"
cls
echo ========================================
echo   ModelViewer Build and Run
echo ========================================
echo.

:: Configure CMake on first run or if project is missing
if not exist "%BUILD_DIR%\modelviewer.vcxproj" (
    echo [DEBUG] No project found, running CMake configure...
    if not exist "%BUILD_DIR%" mkdir "%BUILD_DIR%"
    cmake -G "%GENERATOR%" -A x64 -S "%ROOT%" -B "%BUILD_DIR%"
    if errorlevel 1 (
        echo.
        echo [ERROR] CMake configure failed!
        goto RETRY_PROMPT
    )
) else (
    echo [DEBUG] Project found, skipping configure
)

:: Build
echo [DEBUG] Building [%CONFIG%]...
cmake --build "%BUILD_DIR%" --config %CONFIG%
if errorlevel 1 (
    echo.
    echo [ERROR] Build failed!
    goto RETRY_PROMPT
)

:: Run from project root so relative assets/ path works
:: (CMake also copies assets/ next to the exe, so either way works)
if exist "%ROOT%%EXE_REL%" (
    cd /d "%ROOT%"
    "%ROOT%%EXE_REL%"
    echo.
    echo [DEBUG] Program exited, return code: !errorlevel!
) else (
    echo.
    echo [ERROR] Executable not found: %EXE_REL%
)

:RETRY_PROMPT
echo.
choice /c BRQ /n /m "[B] Rebuild and run  |  [R] Reset CMake  |  [Q] Quit: "
if errorlevel 3 exit /b 0
if errorlevel 2 (
    echo [DEBUG] Cleaning build directory...
    cd /d "%ROOT%"
    rd /s /q build 2>nul
)
goto BUILD_LOOP