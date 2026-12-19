# ПОХМЕЛЬЕ · v2.2.0 «похмелье на C++»

Фанатский лаунчер-прототип в духе **VODKA** ([skuza](https://github.com/skuza-oss))
для неофициального порта GTA VI. Не связан с Rockstar Games, Take-Two, NVIDIA или AMD.

Полная переработка на **C++17 + SDL3** (нативное окно; на Windows рендер —
Direct3D 12). Версия 1.x на Go+WebView2 остаётся в истории репозитория.

## Возможности v2.2.0

- **Графика реально применяется**: быстрые настройки (апскейлер, MFG, разрешение,
  лимит FPS, окно, HDR, Reflex) уходят в переменные `LARP_*` при запуске — как в VODKA;
  настройки в журнале запуска видны строками `[env]`.
- **Авто-настройка**: папка игры ищется по дискам, профиль подстраивается под объём
  видеопамяти (≤8 ГБ → DLSS Баланс).

- **Портативность**: распаковал — запустил. Рантаймы ставятся кнопками в
  папку рядом с exe (`runtimes/`), данные — в `%LOCALAPPDATA%\app.dohwio.samogon`
  (`instance/`, `.lock`-файлы). Установщик не нужен.
- **Реальные установщики рантаймов** (8 шт.): DLSS 310.9.16 и Frame Generation
  с NGX-серверов NVIDIA (SHA-256 ✓), Streamline, Agility SDK и DirectStorage с NuGet,
  FSR3 signed bin от AMD, SDL3 с GitHub, а также **слой VODKA** (официальный
  релиз GPLv3, skuza — sha256 ✓). Прогресс в реальном времени.
- **Самостоятельный запуск игры**: слой VODKA **уже в комплекте**
  (`runtimes/runner/vodka.exe` + shader-replace + LICENSE, GPLv3 skuza-oss) —
  игра идёт через него (`vodka.exe run ... --execute --console series-s`),
  никаких чужих лаунчеров и dll рядом с exe не нужно. Если слой удалён —
  лаунчер качает его сам (GitHub + зеркало gtahub, sha256-pinned).
  Запасные пути: пакетный Launcher/victory, установленный VODKA, прямой запуск.
  Вывод запуска — в `instance/launch.log` (хвост показывается в журнале).
  Плюс: запись config.json в папку игры, копирование DLSS/MFG dll,
  авто-подхват уже запущенного процесса, расшифровка кодов выхода Windows
  (0xC0000135 = нет DLL → подсказка про VC++ Redist).
- **MFG 2x/3x/4x** и «настройки до мелочей»: пресет, разрешение, апскейлер,
  лимит FPS, RT, Rain Fix, пул текстур, трафик, население, анисотропия, яркость.
- **Профиль RTX 3050 по умолчанию** — под i5-11400F + RTX 3050 8GB + 16GB RAM
  + 16GB pagefile + 512GB SATA SSD: 1080p, DLSS Quality, MFG 2x, cap 60, без RT,
  текстуры 2048, трафик 40%, население 45%, предзагрузка геометрии.
- **Импорт сейвов из VODKA**: скан AppData/Documents/папки игры,
  копирование в `instance/saves`, возврат обратно.
- **Сжатые шейдеры игрового пайплайна — HLSL** (`native/shaders/postfx.hlsl`:
  тонмап ACES, виньетка, микро-резкость после DLSS — компилируется DXC,
  подключается на стороне D3D12-игры).

## Структура

```
native/                 C++/SDL3 ядро (это и есть лаунчер)
  src/main.cpp          точка входа, selftest
  src/core.*            пути, config, .lock, лог, SHA-256, коды выхода
  src/net.*             WinHTTP (Windows) / curl (Linux-тесты)
  src/runtimes.*        установщики рантаймов -> ./runtimes/<id>/
  src/game.*            запуск/мониторинг, импорт сейвов
  src/ui.*              SDL3 immediate-mode UI (шрифт stb_truetype)
  shaders/postfx.hlsl   пост-эффекты игры (HLSL, D3D12)
  third_party/          miniz, nlohmann/json, stb_truetype, DejaVu
  Makefile              make win / make linux / selftest
```

## Сборка

```bash
# зависимости (портативные тарболы, без установки в систему):
#   llvm-mingw (x86_64-ucrt), SDL3-devel-3.4.22-mingw, SDL3 source (для linux-тестов)
cd native
make win     # -> samogon-ot-bati.exe (x86_64, Windows)
make linux   # -> samogon-native (тесты в песочнице)

./samogon-native --selftest            # 24 проверки, ожидается 0 провалов
./samogon-native --selftest --net-test # + реальные скачивания (NuGet/SDL/NGX)
SDL_VIDEODRIVER=dummy ./samogon-native --smoke  #150 кадров UI без экрана
```

## Дистрибутив

`dist/SAMOGON-OT-BATI-v2.2.0-win64.zip`: exe + `SDL3.dll` + `libc++.dll` +
`libunwind.dll` + `DejaVuSans.ttf` + `ЗАПУСТИТЬ.bat` + `ИНСТРУКЦИЯ.txt`
+ `LICENSE` + `SHA256SUMS.txt`. Игровые файлы не включены.

## Лицензия

GPL-3.0 (см. `LICENSE`). Фанатский прототип; анти-стеалер: сеть — только для
установки рантаймов с официальных источников.

— Батя.
