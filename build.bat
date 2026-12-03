@echo off
REM ============================================================
REM  Mini DNS Resolution System - Windows build (MinGW-w64 gcc)
REM  Usage:  build.bat          build everything
REM          build.bat test     build, then run the offline tests
REM ============================================================
setlocal
set SRC=src
set CORE=%SRC%\dns_protocol.c %SRC%\dns_engine.c %SRC%\dns_cache.c %SRC%\analytics.c %SRC%\logger.c %SRC%\health_monitor.c %SRC%\platform.c
set FLAGS=-Wall -Wextra -O2 -I%SRC%

echo [1/4] dns_dashboard.exe  (GUI)
gcc %FLAGS% %SRC%\main.c %CORE% -o dns_dashboard.exe -mwindows -lws2_32 -lgdi32 -luser32 || goto :err
echo [2/4] dns_test.exe       (real DNS test, needs internet)
gcc %FLAGS% tests\dns_test.c %CORE% -o dns_test.exe -lws2_32 || goto :err
echo [3/4] unit_tests.exe     (parser / cache / analytics / logger)
gcc %FLAGS% tests\unit_tests.c %CORE% -o unit_tests.exe -lws2_32 || goto :err
echo [4/4] engine_test.exe    (UDP engine + health monitor vs local mock server)
gcc %FLAGS% tests\engine_test.c %CORE% -o engine_test.exe -lws2_32 || goto :err

echo.
echo Build OK.
if /I "%1"=="test" (
    echo Running offline tests...
    unit_tests.exe   || goto :err
    engine_test.exe  || goto :err
    echo All offline tests passed.
)
exit /b 0

:err
echo.
echo BUILD OR TEST FAILED
exit /b 1
