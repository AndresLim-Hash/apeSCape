@echo off
rem Compila las pruebas con AddressSanitizer en build_asan\ y las ejecuta.
rem Detecta accesos a memoria fuera de limites o ya liberada, que en una compilacion normal pasan sin avisar.

setlocal
set "VSDIR=C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools"
set "CMAKE=%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"

call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || goto :fail

cd /d "%~dp0"
"%CMAKE%" -S . -B build_asan -G Ninja -DCMAKE_BUILD_TYPE=Release -DAPESCAPE_ASAN=ON || goto :fail
"%CMAKE%" --build build_asan --config Release --target ApeHostTests ApeDspTests ApeAdvancedTests ApeOutputTests ApeAlignTests ApeUiSnapshot || goto :fail

build_asan\ApeDspTests.exe > build_asan\dsp.txt 2>&1 || goto :fail
build_asan\ApeAdvancedTests.exe > build_asan\advanced.txt 2>&1 || goto :fail
build_asan\ApeOutputTests.exe > build_asan\output.txt 2>&1 || goto :fail
build_asan\ApeHostTests_artefacts\Release\ApeHostTests.exe > build_asan\host.txt 2>&1 || goto :fail
build_asan\ApeAlignTests_artefacts\Release\ApeAlignTests.exe rapido > build_asan\align.txt 2>&1 || goto :fail
build_asan\ApeUiSnapshot_artefacts\Release\ApeUiSnapshot.exe build_asan\capturas > build_asan\ui.txt 2>&1 || goto :fail

echo.
echo Sin errores de memoria.
exit /b 0

:fail
echo.
echo ERROR: fallo de compilacion o de una prueba (ver build_asan\*.txt).
exit /b 1
