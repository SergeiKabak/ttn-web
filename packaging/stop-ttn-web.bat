@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"

"%~dp0ttn_web.exe" --stop --pid-file "%~dp0ttn_web.pid"
%SystemRoot%\System32\timeout.exe /t 2 /nobreak >nul
endlocal
