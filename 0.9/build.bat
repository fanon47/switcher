@echo off
setlocal

set "SRC=%~dp0switcher_0_9.cpp"
set "OUT=%~dp0switcher_0_9.exe"
set "GPP="

where g++.exe >nul 2>&1
if not errorlevel 1 (
    for /f "delims=" %%I in ('where g++.exe') do (
        set "GPP=%%I"
        goto :compile
    )
)

if exist "C:\Program Files\CodeBlocks\MinGW\bin\g++.exe" (set "GPP=C:\Program Files\CodeBlocks\MinGW\bin\g++.exe" & goto :compile)
if exist "C:\msys64\ucrt64\bin\g++.exe" (set "GPP=C:\msys64\ucrt64\bin\g++.exe" & goto :compile)
if exist "C:\msys64\mingw64\bin\g++.exe" (set "GPP=C:\msys64\mingw64\bin\g++.exe" & goto :compile)
if exist "C:\mingw64\bin\g++.exe" (set "GPP=C:\mingw64\bin\g++.exe" & goto :compile)

echo [ERROR] g++.exe compiler not found!
exit /b 1

:compile
echo Compiler: "%GPP%"
echo Building: "%OUT%"
"%GPP%" -std=c++17 -O3 -s -static -mwindows -Wall -Wextra -finput-charset=UTF-8 "%SRC%" -o "%OUT%" -lgdi32 -luser32 -lshell32 -ladvapi32
if errorlevel 1 (
    echo [ERROR] Build failed!
    exit /b 1
)

echo [OK] Build succeeded: "%OUT%"
exit /b 0
