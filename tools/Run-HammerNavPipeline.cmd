@echo off
setlocal
if "%~1"=="" (
  echo Drag a .vmap or .vpk file onto this CMD file, or pass its path as the first argument.
  pause
  exit /b 2
)
if /i "%~x1"==".vpk" (
  pwsh.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Invoke-VpkHammerNavPipeline.ps1" -VpkPath "%~f1" -AllowInjection
) else (
  pwsh.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Invoke-HammerNavPipeline.ps1" -VMapPath "%~f1" -AllowInjection
)
set "exit_code=%errorlevel%"
echo.
if not "%exit_code%"=="0" echo Pipeline failed with exit code %exit_code%.
pause
exit /b %exit_code%
