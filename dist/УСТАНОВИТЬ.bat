@echo off
chcp 65001 >nul
title САМОГОН ОТ БАТИ — установка
color 0B
echo.
echo   ========================================================
echo      С А М О Г О Н   О Т   Б А Т И   v1.2.0
echo      "железная перегонка" — установка в AppData
echo   ========================================================
echo.
echo   Ставим лаунчер в: %LOCALAPPDATA%\SAMOGON
echo   Ярлыки: рабочий стол + меню "Пуск"
echo.
timeout /t 2 >nul

rem -install: копирует exe+конфиг в %LOCALAPPDATA%\SAMOGON, делает ярлыки,
rem запускает установленную копию и завершает этот экземпляр.
samogon-ot-bati.exe -install
if errorlevel 1 (
  echo.
  echo   [ОШИБКА] Установка не завершена. Запусти от имени обычного
  echo   пользователя (не администратора) и попробуй снова.
  echo.
  pause
  exit /b 1
)
exit /b 0
