@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"

wscript.exe //B "%~dp0ttn_web_launcher.vbs" remove
echo Автозагрузка отключена. Для остановки сервера запустите stop-ttn-web.bat
%SystemRoot%\System32\timeout.exe /t 3 /nobreak >nul
endlocal
