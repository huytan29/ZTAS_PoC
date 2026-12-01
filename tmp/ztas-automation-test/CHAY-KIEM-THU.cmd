@echo off
chcp 65001 >nul
cd /d "%~dp0"
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "$s = [System.IO.File]::ReadAllText((Join-Path $PWD 'kiem-thu.ps1'), [System.Text.Encoding]::UTF8); & ([scriptblock]::Create($s))"
echo.
pause
