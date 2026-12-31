@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"

wscript.exe //B "%~dp0ttn_web_launcher.vbs" install
if errorlevel 1 (
    echo Не удалось включить автозагрузку.
    pause
    exit /b 1
)

start "" wscript.exe //B "%~dp0ttn_web_launcher.vbs"
%SystemRoot%\System32\timeout.exe /t 2 /nobreak >nul
start "" "http://127.0.0.1:8080/"
echo Автозагрузка включена. Сервер запущен: http://127.0.0.1:8080/
%SystemRoot%\System32\timeout.exe /t 3 /nobreak >nul
endlocal
