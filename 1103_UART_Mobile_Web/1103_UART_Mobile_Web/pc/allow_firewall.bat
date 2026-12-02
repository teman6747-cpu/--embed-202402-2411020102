@echo off
chcp 65001 >nul
rem 放行手机访问：入站 TCP 8765（网页/API）与 9000（只读调试）
rem 首次运行会弹 UAC，点“是”即可；以后不用再跑。

net session >nul 2>&1
if %errorlevel% neq 0 (
    echo 正在请求管理员权限...
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)

echo [1/2] 清理同名旧规则...
netsh advfirewall firewall delete rule name="SmartEnvWeb 8765" >nul 2>&1

echo [2/2] 添加入站放行规则 TCP 8765,9000 ...
netsh advfirewall firewall add rule name="SmartEnvWeb 8765" dir=in action=allow protocol=TCP localport=8765,9000
if errorlevel 1 (
    echo [FAIL] 添加失败，请确认是以管理员身份运行
) else (
    echo [OK] 已放行。现在手机可以访问 http://本机IP:8765/
)

echo.
echo 当前本机 IPv4 地址：
ipconfig | findstr /i "IPv4"
echo.
pause
