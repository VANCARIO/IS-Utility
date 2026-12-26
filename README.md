# Ivan Susanin (IS Utility)

**v1.0.0 · Windows 10/11 · portable · C++17 + Win32/GDI · без сторонних DLL**

[Русский](#русский) · [English](#english)

---

## English

Two small **portable Windows 10/11 utilities**, written in pure C++17 + Win32/GDI
with zero dependencies (static CRT, no Qt/.NET/Electron, no installer, no
third-party DLLs): **Ivan Susanin (IS)** — a quick launcher for 35 built-in
Windows system and admin tools, and **Ivan Susanin (ISHz)** — a Windows monitor
refresh rate switcher with hotkeys (`Ctrl+Alt+Shift+R` / `Ctrl+Alt+Shift+Q`).

| Utility | What it does |
|---|---|
| **Ivan Susanin (IS)** — `Ivan_Susanin.exe` | Quick launcher for 35 built-in Windows system/admin tools plus your own commands. Configurable panel: 0–30 buttons (default 12), order = list order, empty set = clean panel. Console commands open in `cmd /k`, admin tools request UAC, GUI tools open normally. |
| **Ivan Susanin (ISHz)** — `IShz.exe` | Switches the **primary** monitor refresh rate between 60 / 144 / 165 / 180 Hz. Untrusted modes show a 10-second confirmation dialog with automatic rollback. Tray menu, hotkeys (`Ctrl+Alt+Shift+R` — back to 60 Hz, `Ctrl+Alt+Shift+Q` — emergency exit with rollback), command-line flags. Changes only the current session; no registry/driver hacks. |

Both apps have a **RU / EN** interface language selector in Settings
(`Language=ru|en` in `config.ini`) and an **About** dialog (version v1.0).

**Source only in Git:** ready-to-run EXE files are attached to
[GitHub Releases](../../releases) — no binaries are committed to the repository.

### Screenshots

The screenshots show the English UI; the language is switched in Settings.

**Ivan Susanin (IS)**

| Panel with banner | Compact panel | Settings |
|---|---|---|
| <a href="docs/screenshots/is-panel.png"><img src="docs/screenshots/is-panel.png" width="380" alt="Ivan Susanin (IS) panel with banner"></a> | <a href="docs/screenshots/is-compact.png"><img src="docs/screenshots/is-compact.png" width="64" alt="Ivan Susanin (IS) compact panel"></a> | <a href="docs/screenshots/is-settings.png"><img src="docs/screenshots/is-settings.png" width="380" alt="Ivan Susanin (IS) settings"></a> |

**Ivan Susanin (ISHz)**

| Panel with banner | Compact panel | Settings |
|---|---|---|
| <a href="docs/screenshots/ishz-panel.png"><img src="docs/screenshots/ishz-panel.png" width="380" alt="Ivan Susanin (ISHz) panel with banner"></a> | <a href="docs/screenshots/ishz-compact.png"><img src="docs/screenshots/ishz-compact.png" width="64" alt="Ivan Susanin (ISHz) compact panel"></a> | <a href="docs/screenshots/ishz-settings.png"><img src="docs/screenshots/ishz-settings.png" width="380" alt="Ivan Susanin (ISHz) settings"></a> |

### Build

Requirements: Windows 10/11 and Visual Studio with the MSVC C++ toolchain
(`build.bat` finds it via `vswhere`).

```bat
cd IS
build.bat

cd ..\ISHz
build.bat
```

The EXE is built next to the source (`Ivan_Susanin.exe` / `IShz.exe`).
Close the running app before rebuilding.

### SmartScreen

The binaries are **not code-signed**, so Windows may show
"Windows protected your PC". Click **More info → Run anyway**.

### License

MIT © 2026 VANCARIO. Idea by IVANCARDAN. Started by DeepSeek 1017,
improved by DeepSeek 1214.

---

## Русский

Две небольшие **портативные утилиты для Windows 10/11** на чистом C++17 + Win32/GDI
без зависимостей (статическая CRT, без Qt/.NET/Electron, без установщика и
сторонних DLL): **Ivan Susanin (IS)** — быстрый запуск 35 системных и
административных средств Windows, и **Ivan Susanin (ISHz)** — переключение
герцовки монитора Windows горячими клавишами.

### Утилиты

| Утилита | Что умеет |
|---|---|
| **Ivan Susanin (IS)** — `Ivan_Susanin.exe` | Быстрый запуск 35 встроенных системных и административных средств Windows и своих команд. На панели от 0 до 30 кнопок (по умолчанию 12), порядок — как во вкладке «Команды»; пустой набор — чистая панель. Консольные команды открываются в `cmd /k`, административные (`sfc`, `DISM`, `chkdsk` и др.) запрашивают UAC, GUI-утилиты запускаются как обычно. Свои команды хранятся в `commands.ini` (`[custom.N]`). |
| **Ivan Susanin (ISHz)** — `IShz.exe` | Переключает частоту обновления **основного** монитора: 60 / 144 / 165 / 180 Гц. Неподтверждённые режимы показывают окно подтверждения на 10 секунд с автовозвратом; подтверждённые запоминаются в `[Safety] TrustedMask`. Меню в трее с быстрым выбором частоты, горячие клавиши `Ctrl+Alt+Shift+R` (аварийный возврат на 60 Гц) и `Ctrl+Alt+Shift+Q` (аварийный выход с откатом), ключи командной строки. Меняет только частоту в текущем сеансе — без драйверов и записи в реестр. |

### Что общего

- **Портативность:** один EXE, настройки (`config.ini`) создаются рядом с ним.
- **Язык RU / EN** переключается в настройках: `Language=ru|en` в `config.ini`.
  Переведены панель, баннер, меню трея, настройки, подсказки, окно «О программе»;
  в IS — ещё и 35 встроенных команд. Свои команды из `commands.ini` не переводятся.
- **О программе:** версия v1.0, дата релиза, автор идеи и исполнители.
- **Трей и автозапуск:** скрытие после простоя, запуск при входе в Windows (`HKCU\...\Run`),
  добавление папки в исключения Windows Defender (по желанию).
- **Перетаскивание:** панель перетаскивается за прицел и запоминает позицию.

### Скриншоты

На скриншотах интерфейс на английском — язык переключается в настройках.

**Ivan Susanin (IS)**

| Панель с описанием | Компактная панель | Настройки |
|---|---|---|
| <a href="docs/screenshots/is-panel.png"><img src="docs/screenshots/is-panel.png" width="380" alt="Ivan Susanin (IS) — панель с описанием"></a> | <a href="docs/screenshots/is-compact.png"><img src="docs/screenshots/is-compact.png" width="64" alt="Ivan Susanin (IS) — компактная панель"></a> | <a href="docs/screenshots/is-settings.png"><img src="docs/screenshots/is-settings.png" width="380" alt="Ivan Susanin (IS) — настройки"></a> |

**Ivan Susanin (ISHz)**

| Панель с описанием | Компактная панель | Настройки |
|---|---|---|
| <a href="docs/screenshots/ishz-panel.png"><img src="docs/screenshots/ishz-panel.png" width="380" alt="Ivan Susanin (ISHz) — панель с описанием"></a> | <a href="docs/screenshots/ishz-compact.png"><img src="docs/screenshots/ishz-compact.png" width="64" alt="Ivan Susanin (ISHz) — компактная панель"></a> | <a href="docs/screenshots/ishz-settings.png"><img src="docs/screenshots/ishz-settings.png" width="380" alt="Ivan Susanin (ISHz) — настройки"></a> |

### Скачать

Готовые exe лежат в [Releases](../../releases) — в репозитории бинарников нет:

- `Ivan_Susanin.exe` — Ivan Susanin (IS), v1.0.0;
- `IShz.exe` — Ivan Susanin (ISHz), v1.0.0.

Установщик не нужен: положите exe в любую папку и запустите. Рядом с ним
появятся `config.ini` (и `commands.ini` у IS после добавления своей команды).

> **SmartScreen.** Файлы не подписаны цифровой подписью, поэтому Windows может
> показать «Система Windows защитила ваш компьютер». Нажмите **«Подробнее» →
> «Выполнить в любом случае»**.

### Сборка

Нужны Windows 10/11 и Visual Studio с инструментами C++ (MSVC, Windows SDK).
`build.bat` сам находит Visual Studio через `vswhere`; параметры компиляции —
C++17, `/utf-8`, `/MT`, `/W4`.

```bat
cd IS
build.bat

cd ..\ISHz
build.bat
```

Exe собирается рядом с исходником. Перед пересборкой закройте запущенный exe,
иначе линковщик не сможет перезаписать файл (`LNK1104`).

### Структура репозитория

```text
IS-Utility/
├─ IS/
│  ├─ main.cpp          исходник Ivan Susanin (IS), ~185 КБ, UTF-8 без BOM
│  ├─ app.ico           иконка
│  ├─ app.rc            ресурс иконки
│  ├─ build.bat         сборка MSVC
│  └─ README.md         подробная документация IS
├─ ISHz/
│  ├─ main.cpp          исходник Ivan Susanin (ISHz), ~156 КБ, UTF-8 без BOM
│  ├─ app.ico           иконка
│  ├─ app.rc            ресурс иконки
│  ├─ build.bat         сборка MSVC
│  └─ README.md         подробная документация ISHz
├─ docs/screenshots/    скриншоты интерфейса (PNG)
├─ .gitignore
├─ LICENSE              MIT, © 2026 VANCARIO
└─ README.md            этот файл
```

### Настройки (кратко)

**IS** — `config.ini`:

```ini
[Settings]
Color=white
Autostart=1
Tray=1
Defender=1
Language=ru
MaxCommands=12
SelectedCommands=control,explorer_appdata,regedit,sysdm,userpasswords
[Window]
X=1200
Y=300
```

`SelectedCommands` — список id команд через запятую (или `none` — пустая панель);
порядок в списке = порядок кнопок. Подробности и полный каталог 35 команд —
в [`IS/README.md`](IS/README.md).

**ISHz** — `config.ini`:

```ini
[Settings]
Color=green
Autostart=1
Tray=1
Defender=1
Language=ru
[Safety]
TrustedMask=15
[Window]
X=1200
Y=300
```

`TrustedMask` — биты подтверждённых частот: 60=1, 144=2, 165=4, 180=8.
Ключи командной строки (`--safe`/`--60`, `--144`, `--165`, `--180`,
`--settings`, `--hide`, `--exit`) и подробности — в [`ISHz/README.md`](ISHz/README.md).

### Лицензия и авторы

MIT © 2026 VANCARIO. Автор идеи — IVANCARDAN. Начинал DeepSeek 1017,
дорабатывал DeepSeek 1214.
