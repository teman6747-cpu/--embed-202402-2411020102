@echo off
chcp 65001 >nul
cd /d "%~dp0"
echo ==============================================
echo  Smart Environmental Station - PC Gateway
echo  HTTP 8765 / debug 9000 / fallback 8766
echo ==============================================
python -c "import serial" >nul 2>nul
if errorlevel 1 (
    echo [INFO] pyserial 未安装，正在安装...
    python -m pip install pyserial
)
python pc_gateway.py %*
echo.
echo [INFO] 服务已结束
pause
