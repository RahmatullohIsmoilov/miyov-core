@echo off
rem Idle memory of hello_window under each GPU setting, one line each.
rem Run from the repository root in a prompt where the build exists:
rem   tools\mem_matrix.cmd [path\to\hello_window.exe]
rem Close every hello_window first.
setlocal
set "HW=%~1"
if "%HW%"=="" if exist "%~dp0hello_window.exe" set "HW=%~dp0hello_window.exe"
if "%HW%"=="" set "HW=build\windows-release\examples\hello_window.exe"
if not exist "%HW%" (
    echo %HW% not found. Build first: cmake --build --preset windows-release
    exit /b 1
)
set MIYOV_D3D_DRIVER=
set MIYOV_D3D_SINGLETHREADED=
set MIYOV_D3D_LEVEL=
set MIYOV_DCOMP_DEVICE=
call :run "default"
set MIYOV_D3D_SINGLETHREADED=1
call :run "single-threaded D3D"
set MIYOV_D3D_SINGLETHREADED=
set MIYOV_D3D_LEVEL=10
call :run "feature level 10"
set MIYOV_D3D_LEVEL=9
call :run "feature level 9"
set MIYOV_D3D_LEVEL=
set MIYOV_DCOMP_DEVICE=none
call :run "DComp without D3D link"
set MIYOV_D3D_SINGLETHREADED=1
set MIYOV_D3D_LEVEL=10
call :run "all three"
set MIYOV_D3D_SINGLETHREADED=
set MIYOV_D3D_LEVEL=
set MIYOV_DCOMP_DEVICE=
call :run "opaque window" --opaque
set MIYOV_D3D_DRIVER=warp
call :run "WARP (MiyovUI's own memory)"
set MIYOV_D3D_DRIVER=
endlocal
exit /b 0

:run
set "LABEL=%~1"
"%HW%" --exercise --measure-idle 5 --memory-info-only %2 > "%TEMP%\miyov_mem.txt" 2>&1
for /f "tokens=*" %%L in ('findstr /b "idle" "%TEMP%\miyov_mem.txt"') do echo %LABEL%: %%L
exit /b 0
