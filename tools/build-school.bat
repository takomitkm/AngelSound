@echo off
rem Build and test AngelSound on the school Windows host (MinGW).
rem
rem The school machine has no SDL3 install, so point SDL3_DIR at the SDL3
rem source tree that was configured there, and reuse its MSYS2 toolchain.
rem
rem Usage (from an ssh session):
rem   D:\yzd\build-school.bat D:\yzd\as-m2
rem The first argument is the source tree to build (default D:\yzd\AngelSound).
rem
rem Result: exit code 0 on success, plus %ROOT%\status.txt (RC=0 / RC=1x).
rem Logs land next to the source tree: config.log, build.log, test.log.
setlocal
set "ROOT=%~1"
if "%ROOT%"=="" set "ROOT=D:\yzd\AngelSound"
set "SDL3_DIR=D:\yzd\AngelSound-c-20261122\sdl3\cmake"
set "PATH=D:\yzd\MSYS2\ucrt64\bin;%PATH%"
cd /d "%ROOT%"
del /q "%ROOT%\status.txt" 2>nul
cmake -S "%ROOT%" -B "%ROOT%\build" -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release -DSDL3_DIR="%SDL3_DIR%" > "%ROOT%\config.log" 2>&1
if errorlevel 1 goto fail_config
cmake --build "%ROOT%\build" --parallel 8 > "%ROOT%\build.log" 2>&1
if errorlevel 1 goto fail_build
ctest --test-dir "%ROOT%\build" --output-on-failure > "%ROOT%\test.log" 2>&1
if errorlevel 1 goto fail_test
> "%ROOT%\status.txt" echo RC=0
exit /b 0
:fail_config
> "%ROOT%\status.txt" echo RC=10
exit /b 10
:fail_build
> "%ROOT%\status.txt" echo RC=11
exit /b 11
:fail_test
> "%ROOT%\status.txt" echo RC=12
exit /b 12
