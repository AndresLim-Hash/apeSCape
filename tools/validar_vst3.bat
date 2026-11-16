@echo off
rem Compila el validador oficial de Steinberg (VST3 SDK) y lo pasa sobre el VST3 de apeSCape.
rem Necesita el SDK en tools\validadores\vst3sdk:
rem   git clone --depth 1 https://github.com/steinbergmedia/vst3sdk.git tools\validadores\vst3sdk
rem   git -C tools\validadores\vst3sdk submodule update --init --depth 1 base cmake pluginterfaces public.sdk
rem Resultado: research\measurements\vst3_validator.txt

setlocal
set "VSDIR=C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools"
set "CMAKE=%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || goto :fail

cd /d "%~dp0.."
set "SDK=tools\validadores\vst3sdk"
set "OUT=tools\validadores\vst3sdk_build"
"%CMAKE%" -S "%SDK%" -B "%OUT%" -G Ninja -DCMAKE_BUILD_TYPE=Release -DSMTG_ENABLE_VSTGUI_SUPPORT=OFF ^
    -DSMTG_ENABLE_VST3_PLUGIN_EXAMPLES=OFF -DSMTG_ENABLE_VST3_HOSTING_EXAMPLES=ON -DSMTG_RUN_VST_VALIDATOR=OFF ^
    -DSMTG_CREATE_PLUGIN_LINK=OFF || goto :fail
"%CMAKE%" --build "%OUT%" --config Release --target validator || goto :fail

for /r "%OUT%" %%f in (validator.exe) do if exist "%%f" set "VALIDATOR=%%f"
if "%VALIDATOR%"=="" goto :fail
echo Validador: %VALIDATOR%
"%VALIDATOR%" -e "build\apeSCape_artefacts\Release\VST3\apeSCape.vst3" > research\measurements\vst3_validator.txt 2>&1
echo Codigo de salida del validador: %errorlevel%
exit /b %errorlevel%

:fail
echo ERROR: no se ha podido compilar o encontrar el validador.
exit /b 99
