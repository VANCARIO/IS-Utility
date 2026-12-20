@echo off
rem ---------------------------------------------------------------------------
rem  Ivan Susanin (IS) — portable-сборка одним файлом MSVC.
rem  Скрипт сам находит Visual Studio через vswhere и вызывает vcvars64.bat,
rem  поэтому его можно запускать двойным щелчком.
rem
rem  Иконка (необязательно): положите app.ico рядом с main.cpp и пересоберите.
rem ---------------------------------------------------------------------------
setlocal
cd /d "%~dp0"

where cl >nul 2>nul
if not errorlevel 1 goto build

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto no_vs

set "VSDIR="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR goto no_vs

set "VCVARS=%VSDIR%\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" goto no_vs

call "%VCVARS%" >nul
if errorlevel 1 goto no_vs

:build
set "RES="
if not exist app.ico goto no_icon
> app.rc echo 1 ICON "app.ico"
rc /nologo /fo app.res app.rc
if errorlevel 1 goto failed
set "RES=app.res"
echo [icon] app.ico найден — иконка будет встроена в exe.
:no_icon

set "CFLAGS=/nologo /std:c++17 /utf-8 /EHsc /O2 /W4 /permissive- /MT /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX"
set "LIBS=/link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib shell32.lib advapi32.lib ole32.lib comctl32.lib"

echo [1/1] Ivan_Susanin.exe
cl %CFLAGS% main.cpp %RES% /Fe:Ivan_Susanin.exe %LIBS%
if errorlevel 1 goto failed

del /q *.obj *.res >nul 2>nul
echo.
echo Готово: Ivan_Susanin.exe
echo Portable: статическая CRT (/MT), сторонние DLL не нужны.
echo Настройки: config.ini создаётся рядом с exe.
exit /b 0

:failed
echo.
echo [ERROR] Сборка не удалась.
exit /b 1

:no_vs
echo.
echo [ERROR] Не найден компилятор MSVC.
echo Установите Visual Studio с компонентом "Desktop development with C++".
exit /b 1
