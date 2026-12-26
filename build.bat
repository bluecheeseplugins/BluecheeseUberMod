@echo off
setlocal EnableDelayedExpansion
cd /d "%~dp0"
rem ===========================================================================
rem  Bluecheese UberMod - Windows build (Visual Studio generator).
rem  Usage: build.bat [--release|--debug] [--tests-only] [--plugin-only]
rem                     [--clean] [-j N] [--juce-dir <path>] [--generator <name>]
rem  Detailed instructions: BUILDING.txt
rem ===========================================================================

set "CONFIG=Release"
set "BUILD_PLUGIN=ON"
set "BUILD_TESTS=ON"
set "CLEAN=0"
set "JOBS="
set "JUCE_DIR=%BLUECHEESE_JUCE_DIR%"
set "GENERATOR=Visual Studio 17 2022"

:parse
if "%~1"=="" goto parsed
if /i "%~1"=="-h" goto usage
if /i "%~1"=="--help" goto usage
if /i "%~1"=="--release" set "CONFIG=Release"& shift& goto parse
if /i "%~1"=="--debug" set "CONFIG=Debug"& shift& goto parse
if /i "%~1"=="--tests-only" set "BUILD_PLUGIN=OFF"& shift& goto parse
if /i "%~1"=="--plugin-only" set "BUILD_TESTS=OFF"& shift& goto parse
if /i "%~1"=="--clean" set "CLEAN=1"& shift& goto parse
if /i "%~1"=="-j" set "JOBS=%~2"& shift& shift& goto parse
if /i "%~1"=="--jobs" set "JOBS=%~2"& shift& shift& goto parse
if /i "%~1"=="--juce-dir" set "JUCE_DIR=%~2"& shift& shift& goto parse
if /i "%~1"=="--generator" set "GENERATOR=%~2"& shift& shift& goto parse
echo Unknown option: %~1
goto usage_fail
:parsed

where cmake >nul 2>&1
if errorlevel 1 goto no_cmake

if "%CLEAN%"=="1" if exist build rmdir /s /q build

set "JUCE_OPT="
if defined JUCE_DIR set "JUCE_OPT=-DBLUECHEESE_JUCE_DIR="%JUCE_DIR%""
set "WEBVIEW2_OPT="
if defined JUCE_WEBVIEW2_PACKAGE_LOCATION set "WEBVIEW2_OPT=-DJUCE_WEBVIEW2_PACKAGE_LOCATION="%JUCE_WEBVIEW2_PACKAGE_LOCATION%""

echo === Configuring (%CONFIG%, plugin=%BUILD_PLUGIN%, tests=%BUILD_TESTS%)...
cmake -S . -B build -G "%GENERATOR%" -A x64 -DBLUECHEESE_BUILD_PLUGIN=%BUILD_PLUGIN% -DBLUECHEESE_BUILD_TESTS=%BUILD_TESTS% %JUCE_OPT% %WEBVIEW2_OPT%
if errorlevel 1 goto fail

echo === Building...
if defined JOBS (
    cmake --build build --config %CONFIG% --parallel %JOBS%
) else (
    cmake --build build --config %CONFIG% --parallel
)
if errorlevel 1 goto fail

if "%BUILD_TESTS%"=="ON" (
    echo === DSP tests...
    ctest --test-dir build -C %CONFIG% --output-on-failure
    if errorlevel 1 goto fail
)

if "%BUILD_PLUGIN%"=="ON" (
    echo === Ready plugin:
    for /r build %%F in (*.vst3) do echo     %%F
    echo Install: copy the .vst3 folder to "C:\Program Files\Common Files\VST3"
    echo          or to %%LOCALAPPDATA%%\Programs\VST3
)

echo Done.
exit /b 0

:no_cmake
echo Error: cmake not found in PATH. >&2
echo Install CMake 3.22+ from https://cmake.org/download/ ^(tick "Add cmake to PATH"^), >&2
echo or add the CMake bundled with Visual Studio to PATH ^(see BUILDING.txt^). >&2
exit /b 1

:usage_fail
exit /b 2

:usage
echo Usage: build.bat [--release^|--debug] [--tests-only] [--plugin-only] [--clean] [-j N] [--generator ^<name^>]
echo        build.bat --juce-dir ^<path to JUCE 8.0.4^>
echo.
echo   --release       Release build ^(default^)
echo   --debug         Debug build
echo   --tests-only    DSP tests only, no plugin ^(JUCE not needed^)
echo   --plugin-only   plugin only, no DSP tests
echo   --clean         delete the build folder first
echo   -j N            parallel jobs ^(default: all cores^)
echo   --juce-dir      local JUCE 8.0.4 folder instead of downloading
echo   --generator     CMake generator ^(default: Visual Studio 17 2022^)
exit /b 0

:fail
echo.
echo BUILD FAILED, exit code %ERRORLEVEL%.
exit /b %ERRORLEVEL%
