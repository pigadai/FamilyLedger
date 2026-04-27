@echo off
echo === Family Ledger Build Script ===

if exist build (
    echo Cleaning previous build...
    rmdir /s /q build
)
mkdir build
cd build

echo.
echo [1/2] Configuring with CMake...
cmake .. -G "Visual Studio 17 2022" -A x64
if errorlevel 1 (
    echo CMake configure failed.
    cd ..
    exit /b 1
)

echo.
echo [2/2] Building...
cmake --build . --config Release
if errorlevel 1 (
    echo Build failed.
    cd ..
    exit /b 1
)

echo.
if exist Release\family_ledger.exe (
    echo Build successful!
    echo Run: cd build\Release ^&^& family_ledger.exe
    echo Then open: http://localhost:8080
) else if exist family_ledger.exe (
    echo Build successful!
    echo Run: cd build ^&^& family_ledger.exe
    echo Then open: http://localhost:8080
) else (
    echo Build may have failed, check output above.
)
cd ..
