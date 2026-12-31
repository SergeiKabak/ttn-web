@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"

echo Запуск ttn_web в консоли: http://127.0.0.1:8080/
echo Остановка: Ctrl+C.
echo.
"%~dp0ttn_web.exe" --port 8080 --host 127.0.0.1 --config "%~dp0settings.ini"
pause
endlocal
