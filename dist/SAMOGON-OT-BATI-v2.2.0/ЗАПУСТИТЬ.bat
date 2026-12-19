@echo off
chcp 65001 >nul
title ПОХМЕЛЬЕ v2.2.0
color 0B
echo.
echo   ========================================================
echo      П О Х М Е Л Ь Е   v2.2.0
echo      "похмелье на C++" — C++ / SDL3, всё портативное
echo   ========================================================
echo.
echo   Рантаймы будут ставиться в: %~dp0runtimes
echo   Данные лаунчера: %%LOCALAPPDATA%%\app.dohwio.samogon
echo.
timeout /t 2 >nul
start "" "%~dp0samogon-ot-bati.exe"
