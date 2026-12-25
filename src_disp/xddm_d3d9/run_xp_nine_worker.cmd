@echo off
setlocal
cd /d "%~dp0"
start "NVX XP D3D9 worker" "%~dp0nvx9worker.exe"
endlocal
