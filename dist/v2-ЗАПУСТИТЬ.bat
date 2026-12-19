@echo off
chcp 65001 >nul
title САМОГОН ОТ БАТИ v2.0.0
color 0B
echo.
echo   ========================================================
echo      С А М О Г О Н   О Т   Б А Т И   v2.0.0
echo      "самогон на C++" — C++ / SDL3, всё портативное
echo   ========================================================
echo.
echo   Рантаймы будут ставиться в: %~dp0runtimes
echo   Данные лаунчера: %%LOCALAPPDATA%%\app.dohwio.samogon
echo.
timeout /t 2 >nul
start "" "%~dp0samogon-ot-bati.exe"
