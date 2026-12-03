@echo off
setlocal EnableExtensions
cd /d "%~dp0.."
echo Kiem tra Git, CMake va MSYS2 MinGW64...
where git >nul 2>&1 || (echo [ERROR] Cai Git for Windows va them vao PATH. & exit /b 1)
if exist "C:\Program Files\CMake\bin\cmake.exe" set "PATH=C:\Program Files\CMake\bin;%PATH%"
if exist "C:\msys64\mingw64\bin\g++.exe" set "PATH=C:\msys64\mingw64\bin;%PATH%"
where cmake >nul 2>&1 || (echo [ERROR] Cai CMake va them vao PATH. & exit /b 1)
where g++ >nul 2>&1 || (echo [ERROR] Cai MSYS2 va goi mingw-w64-x86_64-toolchain. & exit /b 1)
where mingw32-make >nul 2>&1 || (echo [ERROR] Cai MSYS2 MinGW64 make. & exit /b 1)
where make >nul 2>&1 || if exist "C:\msys64\usr\bin\make.exe" set "PATH=C:\msys64\usr\bin;%PATH%"
mingw32-make build
if errorlevel 1 exit /b 1
echo Build thanh cong. Xem docs\BUILD-ALL-PLATFORMS.md.
