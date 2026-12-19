# САМОГОН ОТ БАТИ · v1.2.0 «железная перегонка»

Фанатский лаунчер-прототип в духе **VODKA** (автор — [skuza](https://github.com/skuza-oss)) для
неофициального порта GTA VI. Не связан с Rockstar Games, Take-Two, NVIDIA или AMD.

## Возможности

- **Нативное окно** — WebView2, не браузер; ядро на Go, отдаёт API и страницу
- **Реальные установщики рантаймов** — DLSS 310.9.16 и Frame Generation с официальных
  NGX-серверов NVIDIA (SHA-256 ✓), Streamline, Agility SDK и DirectStorage с NuGet,
  FSR3 signed bin от AMD, SDL3 с GitHub — всё в `%LOCALAPPDATA%\SAMOGON\runtimes`
- **Генерация кадров 2× / 3× / 4×** — выбор MFG в быстрых настройках
- **Профиль «RTX 3050 · стабильный»** — под i5-11400F + RTX 3050 8GB + 16GB RAM
  + 16GB pagefile + 512GB SATA SSD: 1080p, DLSS Quality, MFG 2×, лимит 60, без RT
- **Установка в AppData** — `УСТАНОВИТЬ.bat` или флаг `-install`: копия в
  `%LOCALAPPDATA%\SAMOGON` + ярлыки на рабочий стол и в «Пуск»
- **11 разделов настроек** (~130 контролов), авто-подгон по железу, FPS-бенч,
  крепостной индикатор, профили, чек-листы, сводка сравнения с VODKA

## Сборка

```bash
go run ./tools/genicon                                   # иконка из cover.jpg
go run github.com/josephspurrier/goversioninfo/cmd/goversioninfo@latest \
  -icon icon.ico -application-icon icon.ico -manifest app.manifest \
  -o rsrc_windows_amd64.syso versioninfo.json             # ресурсы Windows
GOOS=windows GOARCH=amd64 CGO_ENABLED=0 go build -ldflags "-s -w" \
  -o samogon-ot-bati.exe .                                # exe
```

Требования: Go 1.24+, на целевой машине — Windows 10/11 x64 с WebView2.

## Запуск (разработка)

```bash
go run . -addr 127.0.0.1:7777    # ядро + страница
go run . -install                # установка в AppData (Windows)
```

## Дистрибутив

См. `dist/` — архив в стиле VODKA: exe + `УСТАНОВИТЬ.bat` + `ИНСТРУКЦИЯ.txt`
+ `SHA256SUMS.txt`. Игровые файлы не включены: нужна своя копия игры
и слой совместимости `vodka.exe` из официальных релизов skuza-oss.

## Лицензия

GPL-3.0 (см. `LICENSE`). Фанатский прототип; анти-стеалер: лаунчер не
выгружает пользовательские файлы, сеть — только для установки рантаймов.

— Батя.
