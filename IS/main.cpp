// ============================================================================
//  Ivan Susanin (IS) — компактный быстрый запуск системных утилит Windows 10/11
//  C++17, чистый Win32 / GDI, без сторонних фреймворков.
//
//  Возможности:
//    * набор системных команд (вкладка «Команды»), до 30 кнопок и свои команды;
//    * прицел для перетаскивания (ПКМ) и шестерёнка настроек;
//    * баннер с описаниями выезжает слева при наведении;
//    * сворачивание в трей после минуты бездействия и после запуска команды;
//    * настройки: цвет, автозапуск, трей, исключение Windows Defender, команды;
//    * config.ini — настройки, commands.ini — свои команды, рядом с exe.
//
//  Сборка: build.bat (MSVC, /utf-8 обязателен).
//  Выход:  правый клик по панели/трею -> "Выход"  или  Ctrl+Alt+Shift+Q
// ============================================================================

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <commctrl.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cwchar>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "comctl32.lib")
#endif

namespace {

// ----------------------------------------------------------------------------
//  Палитра и идентификаторы
// ----------------------------------------------------------------------------
constexpr COLORREF kBlack       = RGB(0, 0, 0);
constexpr COLORREF kBeige       = RGB(230, 215, 184);  // #E6D7B8
constexpr COLORREF kBeigeBright = RGB(245, 245, 220);  // #F5F5DC
constexpr COLORREF kDragRed     = RGB(255, 48, 48);    // прицел при перетаскивании

constexpr wchar_t kPanelClass[]  = L"RunWidget.Panel";
constexpr wchar_t kBannerClass[] = L"RunWidget.Banner";
constexpr wchar_t kWindowTitle[] = L"Ivan Susanin (IS)";
constexpr wchar_t kMutexName[]   = L"Local\\IvanSusanin.SingleInstance";
constexpr wchar_t kShowMessageName[] = L"RunWidget.ShowWindow";

constexpr UINT_PTR kAnimTimer   = 1;
constexpr UINT_PTR kHoverTimer  = 2;
constexpr UINT_PTR kIdleTimer   = 3;
constexpr int      kExitHotkeyId = 0xB001;
constexpr int      kMenuExit     = 0xE001;
constexpr int      kMenuSettings = 0xE002;
constexpr int      kMenuHide     = 0xE003;
constexpr int      kTrayToggle   = 0xE101;
constexpr int      kTraySettings = 0xE102;
constexpr int      kTrayExit     = 0xE103;
constexpr UINT     kTrayMessage  = WM_APP + 2;

constexpr int kDragRow          = 0;
constexpr int kFirstCommand     = 1;
constexpr int kCommandLimitMin  = 1;
constexpr int kCommandLimitMax  = 30;
constexpr int kDefaultMaxCommands = 12;
constexpr int kIdleTimeoutMs    = 60000;

// ----------------------------------------------------------------------------
//  Каталог встроенных команд Windows
// ----------------------------------------------------------------------------
struct CatalogCommand {
    const wchar_t* id;
    const wchar_t* title;
    const wchar_t* description;
    const wchar_t* command;
    bool console;
    bool admin;
};

// Первые 12 — старые команды в прежнем порядке: после обновления панель
// выглядит так же, как раньше, пока пользователь не изменит набор.
const CatalogCommand kCatalog[] = {
    {L"control", L"Панель управления",
     L"Запуск классической Панели управления Windows.", L"control", false, false},
    {L"explorer_appdata", L"Папка AppData Roaming",
     L"Открытие главной папки данных приложений %appdata% (Roaming).", L"explorer %appdata%", false, false},
    {L"regedit", L"Редактор реестра",
     L"Редактор реестра для глубоких настроек Windows.", L"regedit", false, false},
    {L"sysdm", L"Свойства системы",
     L"Имя компьютера, оборудование, защита системы и удалённый доступ.", L"sysdm.cpl", false, false},
    {L"userpasswords", L"Учётные записи пользователей",
     L"Управление учётными записями и паролями пользователей.", L"control userpasswords2", false, false},
    {L"gpedit", L"Групповая политика",
     L"Редактор локальной групповой политики. Недоступен в Домашних редакциях Windows.", L"gpedit.msc", false, false},
    {L"msinfo32", L"Сведения о системе",
     L"Подробные сведения о железе, Windows и компонентах.", L"msinfo32", false, false},
    {L"services", L"Службы Windows",
     L"Диспетчер служб и фоновых процессов: запуск, остановка, автозапуск.", L"services.msc", false, false},
    {L"powercfg", L"Электропитание",
     L"Настройка расширенных параметров электропитания и схем сна.", L"control powercfg.cpl,,1", false, false},
    {L"msconfig", L"Конфигурация системы",
     L"Управление автозагрузкой, службами и режимами загрузки Windows.", L"msconfig", false, false},
    {L"ncpa", L"Сетевые подключения",
     L"Окно настроек сетевых карт и Wi-Fi адаптеров.", L"ncpa.cpl", false, false},
    {L"calc", L"Калькулятор",
     L"Мгновенный вызов Калькулятора Windows.", L"calc", false, false},

    {L"ipconfig_all", L"Все параметры сети",
     L"Показывает IP-адреса, шлюзы, DNS и MAC-адреса всех сетевых адаптеров.", L"ipconfig /all", true, false},
    {L"ipconfig_flushdns", L"Сброс DNS-кэша",
     L"Очищает кэш DNS. Помогает, если сайты не открываются или показывают старый адрес.", L"ipconfig /flushdns", true, false},
    {L"ping", L"Проверка связи (ping)",
     L"Проверяет доступность интернета и показывает задержку до сервера 8.8.8.8.", L"ping 8.8.8.8", true, false},
    {L"tracert", L"Маршрут до сервера",
     L"Показывает, через какие узлы проходит трафик до сервера 8.8.8.8.", L"tracert 8.8.8.8", true, false},
    {L"netstat", L"Сетевые соединения",
     L"Показывает активные подключения, порты и PID процессов.", L"netstat -ano", true, false},
    {L"firewall", L"Брандмауэр Windows",
     L"Правила брандмауэра Windows: входящие и исходящие подключения.", L"wf.msc", false, false},
    {L"taskmgr", L"Диспетчер задач",
     L"Запущенные процессы, производительность, автозагрузка и службы.", L"taskmgr", false, false},
    {L"resmon", L"Монитор ресурсов",
     L"Нагрузка на процессор, память, диск и сеть в реальном времени.", L"resmon", false, false},
    {L"dxdiag", L"Диагностика DirectX",
     L"Сведения о видеокарте, звуке и драйверах DirectX.", L"dxdiag", false, false},
    {L"systeminfo", L"Сводка о системе",
     L"Версия Windows, процессор, память и время загрузки системы.", L"systeminfo", true, false},
    {L"eventvwr", L"Просмотр событий",
     L"Журналы Windows: ошибки, предупреждения и системные события.", L"eventvwr.msc", false, false},
    {L"devmgmt", L"Диспетчер устройств",
     L"Список устройств и драйверов, поиск проблем с оборудованием.", L"devmgmt.msc", false, false},
    {L"diskmgmt", L"Управление дисками",
     L"Разделы, тома, форматирование и назначение букв дискам.", L"diskmgmt.msc", false, false},
    {L"compmgmt", L"Управление компьютером",
     L"Оснастка со службами, дисками, событиями и общими папками.", L"compmgmt.msc", false, false},
    {L"sfc", L"Проверка системных файлов",
     L"Проверяет и восстанавливает системные файлы Windows. Нужны права администратора.", L"sfc /scannow", true, true},
    {L"dism", L"Восстановление образа Windows",
     L"Проверяет хранилище компонентов (DISM /RestoreHealth) и исправляет повреждения. Нужны права администратора.",
     L"DISM /Online /Cleanup-Image /RestoreHealth", true, true},
    {L"chkdsk", L"Проверка диска C:",
     L"Проверяет диск C: на ошибки файловой системы. Нужны права администратора.", L"chkdsk C:", true, true},
    {L"cleanmgr", L"Очистка диска",
     L"Удаляет временные и ненужные файлы Windows.", L"cleanmgr", false, false},
    {L"appwiz", L"Программы и компоненты",
     L"Список установленных программ и их удаление.", L"appwiz.cpl", false, false},
    {L"optionalfeatures", L"Компоненты Windows",
     L"Включение и отключение дополнительных компонентов Windows.", L"optionalfeatures", false, false},
    {L"windowsupdate", L"Центр обновления Windows",
     L"Открывает страницу обновления Windows в Параметрах.", L"ms-settings:windowsupdate", false, false},
    {L"winver", L"Версия Windows",
     L"Показывает редакцию и номер сборки Windows.", L"winver", false, false},
    {L"mstsc", L"Удалённый рабочий стол",
     L"Подключение к другому компьютеру по протоколу RDP.", L"mstsc", false, false},
};
constexpr int kCatalogCount = static_cast<int>(sizeof(kCatalog) / sizeof(kCatalog[0]));

struct CustomCommand {
    int id = 0;
    std::wstring label;
    std::wstring command;
};

struct ActiveCommand {
    std::wstring description;
    std::wstring command;
    bool console = false;
    bool admin = false;
};

// Команды, реально показанные на панели (строятся из выбранных id).
std::vector<ActiveCommand> g_commands;

// ----------------------------------------------------------------------------
//  Настройки (config.ini рядом с exe)
// ----------------------------------------------------------------------------
struct Settings {
    int colorIndex = 0;          // индекс в kColorKeys
    bool autostart = false;      // HKCU\...\Run
    bool tray = true;            // сворачивать вместо закрытия
    bool defender = false;       // папка в исключениях Defender
    int x = 0;                   // последняя позиция панели
    int y = 0;
    bool hasPosition = false;
    int maxCommands = kDefaultMaxCommands;
    int language = 0;            // 0 = русский, 1 = English
    std::vector<std::wstring> selectedCommands; // id из каталога или "custom.N"
    std::vector<CustomCommand> customCommands;  // свои команды (commands.ini)
};

Settings g_settings;
bool g_configExists = false;
std::wstring g_exeDir;

bool EnglishUi() { return g_settings.language == 1; }
const wchar_t* Tr(const wchar_t* ru, const wchar_t* en) {
    return EnglishUi() ? en : ru;
}
const wchar_t* TrayTipText() {
    return Tr(L"Ivan Susanin (IS) — левый клик: показать/скрыть",
              L"Ivan Susanin (IS) — left click: show/hide");
}

// English catalog: same ids/order as kCatalog, only title/description translated.
struct CatalogEn {
    const wchar_t* id;
    const wchar_t* title;
    const wchar_t* description;
};
const CatalogEn kCatalogEn[] = {
    {L"control", L"Control Panel",
     L"Launches the classic Windows Control Panel."},
    {L"explorer_appdata", L"AppData Roaming folder",
     L"Opens the main application data folder %appdata% (Roaming)."},
    {L"regedit", L"Registry Editor",
     L"Registry Editor for advanced Windows settings."},
    {L"sysdm", L"System Properties",
     L"Computer name, hardware, system protection and remote access."},
    {L"userpasswords", L"User Accounts",
     L"Manage user accounts and passwords."},
    {L"gpedit", L"Group Policy",
     L"Local Group Policy Editor. Not available in Windows Home editions."},
    {L"msinfo32", L"System Information",
     L"Detailed information about hardware, Windows and components."},
    {L"services", L"Windows Services",
     L"Services and background processes manager: start, stop, startup type."},
    {L"powercfg", L"Power Options",
     L"Configure advanced power settings and sleep plans."},
    {L"msconfig", L"System Configuration",
     L"Manage startup, services and Windows boot modes."},
    {L"ncpa", L"Network Connections",
     L"Network adapters and Wi-Fi adapters settings."},
    {L"calc", L"Calculator",
     L"Instantly launches the Windows Calculator."},
    {L"ipconfig_all", L"All network details",
     L"Shows IP addresses, gateways, DNS and MAC addresses of all network adapters."},
    {L"ipconfig_flushdns", L"Flush DNS cache",
     L"Clears the DNS cache. Helps when sites fail to open or show an old address."},
    {L"ping", L"Connection test (ping)",
     L"Checks internet connectivity and shows latency to server 8.8.8.8."},
    {L"tracert", L"Route to server",
     L"Shows which hops traffic takes to reach server 8.8.8.8."},
    {L"netstat", L"Network connections",
     L"Shows active connections, ports and process PIDs."},
    {L"firewall", L"Windows Firewall",
     L"Windows Firewall rules: inbound and outbound connections."},
    {L"taskmgr", L"Task Manager",
     L"Running processes, performance, startup and services."},
    {L"resmon", L"Resource Monitor",
     L"Real-time CPU, memory, disk and network usage."},
    {L"dxdiag", L"DirectX Diagnostic",
     L"Graphics card, sound and DirectX driver details."},
    {L"systeminfo", L"System summary",
     L"Windows version, CPU, memory and system boot time."},
    {L"eventvwr", L"Event Viewer",
     L"Windows logs: errors, warnings and system events."},
    {L"devmgmt", L"Device Manager",
     L"List of devices and drivers, hardware troubleshooting."},
    {L"diskmgmt", L"Disk Management",
     L"Partitions, volumes, formatting and drive letter assignment."},
    {L"compmgmt", L"Computer Management",
     L"Console with services, disks, events and shared folders."},
    {L"sfc", L"System File Checker",
     L"Scans and repairs Windows system files. Administrator rights required."},
    {L"dism", L"Windows Image Repair",
     L"Checks the component store (DISM /RestoreHealth) and repairs corruption. Administrator rights required."},
    {L"chkdsk", L"Check disk C:",
     L"Checks drive C: for file system errors. Administrator rights required."},
    {L"cleanmgr", L"Disk Cleanup",
     L"Removes temporary and unnecessary Windows files."},
    {L"appwiz", L"Programs and Features",
     L"List of installed programs and uninstall."},
    {L"optionalfeatures", L"Windows Features",
     L"Turn optional Windows features on or off."},
    {L"windowsupdate", L"Windows Update",
     L"Opens the Windows Update page in Settings."},
    {L"winver", L"Windows Version",
     L"Shows the Windows edition and build number."},
    {L"mstsc", L"Remote Desktop",
     L"Connect to another computer over RDP."},
};
static_assert(sizeof(kCatalogEn) / sizeof(kCatalogEn[0]) ==
                  sizeof(kCatalog) / sizeof(kCatalog[0]),
              "kCatalogEn must match kCatalog");

const wchar_t* CatalogTitle(const CatalogCommand& catalog) {
    if (EnglishUi()) {
        for (const CatalogEn& en : kCatalogEn) {
            if (wcscmp(en.id, catalog.id) == 0) return en.title;
        }
    }
    return catalog.title;
}

const wchar_t* CatalogDescription(const CatalogCommand& catalog) {
    if (EnglishUi()) {
        for (const CatalogEn& en : kCatalogEn) {
            if (wcscmp(en.id, catalog.id) == 0) return en.description;
        }
    }
    return catalog.description;
}

int CommandSettingsRow() { return kFirstCommand + static_cast<int>(g_commands.size()); }
int CommandRowCount() { return CommandSettingsRow() + 1; }

std::wstring BannerText(int row) {
    if (row == kDragRow) {
        return Tr(L"Перетаскивание: зажмите ПКМ на прицеле",
                  L"Drag: hold the right mouse button on the crosshair");
    }
    if (row == CommandSettingsRow()) {
        return Tr(L"Настройки: цвет, автозапуск, трей, Defender, команды",
                  L"Settings: color, autostart, tray, Defender, commands");
    }
    const int index = row - kFirstCommand;
    if (index >= 0 && index < static_cast<int>(g_commands.size())) {
        return g_commands[index].description;
    }
    return std::wstring();
}

std::vector<std::wstring> DefaultSelectedCommandIds() {
    return {
        L"control", L"explorer_appdata", L"regedit", L"sysdm",
        L"userpasswords", L"gpedit", L"msinfo32", L"services",
        L"powercfg", L"msconfig", L"ncpa", L"calc"
    };
}

std::wstring ExePath() {
    std::vector<wchar_t> buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
                                            static_cast<DWORD>(buffer.size()));
    return std::wstring(buffer.data(), length);
}

std::wstring DirectoryOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return std::wstring();
    if (slash == 2 && path.size() > 2 && path[1] == L':') return path.substr(0, 3);
    return path.substr(0, slash);
}

std::wstring ConfigPath() {
    return g_exeDir.empty() ? std::wstring(L"config.ini")
                            : g_exeDir + L"\\config.ini";
}

// Названия цветов: ключ в ini и подпись в выпадающем списке.
const wchar_t* const kColorKeys[] = {
    L"green", L"red", L"system", L"yellow", L"orange",
    L"violet", L"turquoise", L"blue", L"white"
};
const wchar_t* const kColorNames[] = {
    L"Ярко-зелёный", L"Красный", L"Системный Windows", L"Жёлтый",
    L"Ярко-оранжевый", L"Фиолетовый", L"Бирюзовый", L"Синий", L"Белый"
};
constexpr int kColorCount = 9;
const wchar_t* const kColorNamesEn[] = {
    L"Bright green", L"Red", L"Windows accent", L"Yellow",
    L"Bright orange", L"Violet", L"Turquoise", L"Blue", L"White"
};

const wchar_t* ColorName(int index) {
    if (index < 0 || index >= kColorCount) return L"";
    return EnglishUi() ? kColorNamesEn[index] : kColorNames[index];
}

COLORREF Lighten(COLORREF color, int percent) {
    const auto mix = [percent](int value) {
        return std::min(255, value + (255 - value) * percent / 100);
    };
    return RGB(mix(GetRValue(color)), mix(GetGValue(color)), mix(GetBValue(color)));
}

COLORREF Darken(COLORREF color, int percent) {
    return RGB(GetRValue(color) * percent / 100,
               GetGValue(color) * percent / 100,
               GetBValue(color) * percent / 100);
}

COLORREF SystemAccentColor() {
    DWORD value = 0;
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM",
                     L"AccentColor", RRF_RT_REG_DWORD, nullptr, &value,
                     &size) == ERROR_SUCCESS) {
        // 0xAABBGGRR — младшие 24 бита уже в формате COLORREF (BGR)
        return static_cast<COLORREF>(value & 0x00FFFFFF);
    }
    return GetSysColor(COLOR_HIGHLIGHT);
}

struct AccentPair {
    COLORREF base;
    COLORREF bright;
};

AccentPair AccentFor(int index) {
    switch (index) {
    case 1: return {RGB(255, 30, 30), RGB(255, 90, 90)};        // красный
    case 2: {
        const COLORREF system = SystemAccentColor();
        return {system, Lighten(system, 25)};                    // системный
    }
    case 3: return {RGB(255, 212, 0), RGB(255, 233, 77)};        // жёлтый
    case 4: return {RGB(255, 122, 0), RGB(255, 162, 61)};        // оранжевый
    case 5: return {RGB(169, 62, 255), RGB(192, 124, 255)};      // фиолетовый
    case 6: return {RGB(0, 214, 196), RGB(79, 233, 220)};        // бирюзовый
    case 7: return {RGB(45, 125, 255), RGB(111, 168, 255)};      // синий
    case 8: return {RGB(255, 255, 255), RGB(255, 255, 255)};     // белый
    default: return {RGB(0, 255, 0), RGB(57, 255, 20)};          // зелёный
    }
}

std::wstring TrimText(const std::wstring& text) {
    const size_t first = text.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return std::wstring();
    const size_t last = text.find_last_not_of(L" \t\r\n");
    return text.substr(first, last - first + 1);
}

std::vector<std::wstring> ParseCommandList(const std::wstring& value) {
    std::vector<std::wstring> result;
    size_t position = 0;
    while (position <= value.size()) {
        size_t comma = value.find(L',', position);
        if (comma == std::wstring::npos) comma = value.size();
        const std::wstring token = TrimText(value.substr(position, comma - position));
        if (!token.empty()) result.push_back(token);
        if (comma == value.size()) break;
        position = comma + 1;
    }
    return result;
}

void LoadConfig() {
    const std::wstring path = ConfigPath();
    g_configExists = GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;

    wchar_t colorKey[64] = {};
    GetPrivateProfileStringW(L"Settings", L"Color", L"green", colorKey, 64,
                             path.c_str());
    int colorIndex = 0;
    for (int i = 0; i < kColorCount; ++i) {
        if (_wcsicmp(colorKey, kColorKeys[i]) == 0) { colorIndex = i; break; }
    }

    g_settings.colorIndex = colorIndex;
    g_settings.autostart = GetPrivateProfileIntW(L"Settings", L"Autostart", 0,
                                                 path.c_str()) != 0;
    g_settings.tray = GetPrivateProfileIntW(L"Settings", L"Tray", 1,
                                            path.c_str()) != 0;
    g_settings.defender = GetPrivateProfileIntW(L"Settings", L"Defender", 0,
                                                path.c_str()) != 0;

    // Язык интерфейса: ru (по умолчанию) или en; неизвестное значение → ru.
    wchar_t languageKey[16] = {};
    GetPrivateProfileStringW(L"Settings", L"Language", L"ru", languageKey, 16,
                             path.c_str());
    g_settings.language = _wcsicmp(languageKey, L"en") == 0 ? 1 : 0;

    const int x = GetPrivateProfileIntW(L"Window", L"X", -32000, path.c_str());
    const int y = GetPrivateProfileIntW(L"Window", L"Y", -32000, path.c_str());
    g_settings.hasPosition = (x != -32000 || y != -32000);
    g_settings.x = x;
    g_settings.y = y;

    const int maxCommands = static_cast<int>(GetPrivateProfileIntW(
        L"Settings", L"MaxCommands", kDefaultMaxCommands, path.c_str()));
    g_settings.maxCommands = std::clamp(maxCommands, kCommandLimitMin, kCommandLimitMax);

    // Ключа SelectedCommands может не быть в старом config.ini — тогда
    // сохраняем прежние 12 кнопок. Пустое значение/none = кнопок нет.
    wchar_t selected[8192] = {};
    GetPrivateProfileStringW(L"Settings", L"SelectedCommands", L"__default__",
                             selected, 8192, path.c_str());
    if (wcscmp(selected, L"__default__") == 0) {
        g_settings.selectedCommands = DefaultSelectedCommandIds();
    } else {
        g_settings.selectedCommands = ParseCommandList(selected);
    }
}

void SaveConfig() {
    const std::wstring path = ConfigPath();
    const int index = std::clamp(g_settings.colorIndex, 0, kColorCount - 1);

    WritePrivateProfileStringW(L"Settings", L"Color", kColorKeys[index], path.c_str());
    WritePrivateProfileStringW(L"Settings", L"Autostart",
                               g_settings.autostart ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Settings", L"Tray",
                               g_settings.tray ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Settings", L"Defender",
                               g_settings.defender ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Settings", L"Language",
                               g_settings.language == 1 ? L"en" : L"ru",
                               path.c_str());

    wchar_t buffer[32] = {};
    wsprintfW(buffer, L"%d", g_settings.x);
    WritePrivateProfileStringW(L"Window", L"X", buffer, path.c_str());
    wsprintfW(buffer, L"%d", g_settings.y);
    WritePrivateProfileStringW(L"Window", L"Y", buffer, path.c_str());

    wsprintfW(buffer, L"%d", std::clamp(g_settings.maxCommands, kCommandLimitMin, kCommandLimitMax));
    WritePrivateProfileStringW(L"Settings", L"MaxCommands", buffer, path.c_str());

    std::wstring selected;
    for (size_t i = 0; i < g_settings.selectedCommands.size(); ++i) {
        if (i) selected += L',';
        selected += g_settings.selectedCommands[i];
    }
    if (selected.empty()) selected = L"none";
    WritePrivateProfileStringW(L"Settings", L"SelectedCommands", selected.c_str(), path.c_str());
}

// ----------------------------------------------------------------------------
//  Пользовательские команды (commands.ini рядом с exe, UTF-8)
// ----------------------------------------------------------------------------
std::wstring CommandsPath() {
    return g_exeDir.empty() ? std::wstring(L"commands.ini")
                            : g_exeDir + L"\\commands.ini";
}

// Читаем без зависимости от ANSI-кодовой страницы: UTF-8 (с BOM или без),
// UTF-16LE/BE с BOM. Файл небольшой, поэтому читается целиком.
bool ReadTextFile(const std::wstring& path, std::wstring& text) {
    text.clear();
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER size{};
    const bool sized = GetFileSizeEx(file, &size) != FALSE;
    if (!sized || size.QuadPart < 0 || size.QuadPart > 1024 * 1024) {
        CloseHandle(file);
        return false;
    }

    std::vector<char> bytes(static_cast<size_t>(size.QuadPart));
    DWORD read = 0;
    const bool ok = bytes.empty() ||
        (ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()),
                  &read, nullptr) != FALSE && read == bytes.size());
    CloseHandle(file);
    if (!ok) return false;

    size_t offset = 0;
    if (bytes.size() >= 2 &&
        static_cast<unsigned char>(bytes[0]) == 0xFF &&
        static_cast<unsigned char>(bytes[1]) == 0xFE) {
        offset = 2;
        const size_t count = (bytes.size() - offset) / 2;
        text.resize(count);
        for (size_t i = 0; i < count; ++i) {
            const unsigned char lo = static_cast<unsigned char>(bytes[offset + i * 2]);
            const unsigned char hi = static_cast<unsigned char>(bytes[offset + i * 2 + 1]);
            text[i] = static_cast<wchar_t>(lo | (hi << 8));
        }
        return true;
    }
    if (bytes.size() >= 2 &&
        static_cast<unsigned char>(bytes[0]) == 0xFE &&
        static_cast<unsigned char>(bytes[1]) == 0xFF) {
        offset = 2;
        const size_t count = (bytes.size() - offset) / 2;
        text.resize(count);
        for (size_t i = 0; i < count; ++i) {
            const unsigned char lo = static_cast<unsigned char>(bytes[offset + i * 2]);
            const unsigned char hi = static_cast<unsigned char>(bytes[offset + i * 2 + 1]);
            text[i] = static_cast<wchar_t>((lo << 8) | hi);
        }
        return true;
    }
    if (bytes.size() >= 3 &&
        static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB &&
        static_cast<unsigned char>(bytes[2]) == 0xBF) {
        offset = 3;
    }
    if (bytes.size() == offset) return true;

    const char* data = bytes.data() + offset;
    const int length = static_cast<int>(bytes.size() - offset);

    UINT codePage = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    int needed = MultiByteToWideChar(codePage, flags, data, length, nullptr, 0);
    if (needed <= 0) {
        // Старый файл без BOM в системной кодировке — читаем как ANSI.
        codePage = CP_ACP;
        flags = 0;
        needed = MultiByteToWideChar(codePage, flags, data, length, nullptr, 0);
    }
    if (needed <= 0) return false;

    text.resize(static_cast<size_t>(needed));
    return MultiByteToWideChar(codePage, flags, data, length,
                               text.data(), needed) == needed;
}

bool WriteTextFileUtf8(const std::wstring& path, const std::wstring& text) {
    const int length = static_cast<int>(text.size());
    int needed = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), length,
                                     nullptr, 0, nullptr, nullptr);
    if (needed < 0) return false;

    std::vector<char> bytes;
    bytes.reserve(static_cast<size_t>(needed) + 3);
    bytes.push_back(static_cast<char>(0xEF));
    bytes.push_back(static_cast<char>(0xBB));
    bytes.push_back(static_cast<char>(0xBF));
    bytes.resize(static_cast<size_t>(needed) + 3);
    if (needed > 0 &&
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), length,
                            bytes.data() + 3, needed, nullptr, nullptr) != needed) {
        return false;
    }

    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    DWORD written = 0;
    const bool ok = bytes.empty() ||
        (WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()),
                   &written, nullptr) != FALSE && written == bytes.size());
    CloseHandle(file);
    return ok;
}

bool ParseCustomToken(const std::wstring& token, int& id) {
    constexpr const wchar_t* prefix = L"custom.";
    if (_wcsnicmp(token.c_str(), prefix, 7) != 0) return false;
    const std::wstring number = token.substr(7);
    if (number.empty()) return false;
    for (wchar_t ch : number) {
        if (ch < L'0' || ch > L'9') return false;
    }
    const long value = wcstol(number.c_str(), nullptr, 10);
    if (value <= 0 || value > 1000000) return false;
    id = static_cast<int>(value);
    return true;
}

std::vector<CustomCommand> LoadCustomCommands() {
    std::vector<CustomCommand> result;
    std::wstring text;
    if (!ReadTextFile(CommandsPath(), text)) return result;

    int current = -1;
    size_t position = 0;
    while (position <= text.size()) {
        size_t end = text.find(L'\n', position);
        if (end == std::wstring::npos) end = text.size();
        const std::wstring trimmed = TrimText(text.substr(position, end - position));
        position = end + 1;

        if (trimmed.empty() || trimmed[0] == L';' || trimmed[0] == L'#') continue;

        if (trimmed[0] == L'[') {
            const size_t close = trimmed.find(L']');
            int id = 0;
            if (close != std::wstring::npos &&
                ParseCustomToken(TrimText(trimmed.substr(1, close - 1)), id)) {
                if (result.size() >= 100) { current = -1; continue; }
                CustomCommand item;
                item.id = id;
                result.push_back(std::move(item));
                current = static_cast<int>(result.size()) - 1;
            } else {
                // Старый формат [1]…[12] (редактор прошлых версий) игнорируем.
                current = -1;
            }
            continue;
        }

        if (current < 0) continue;
        const size_t equals = trimmed.find(L'=');
        if (equals == std::wstring::npos) continue;
        const std::wstring key = TrimText(trimmed.substr(0, equals));
        const std::wstring value = TrimText(trimmed.substr(equals + 1));
        if (value.empty()) continue;

        if (_wcsicmp(key.c_str(), L"Label") == 0) {
            result[current].label = value;
        } else if (_wcsicmp(key.c_str(), L"Command") == 0) {
            result[current].command = value;
        }
    }

    std::vector<CustomCommand> cleaned;
    for (const CustomCommand& item : result) {
        if (item.command.empty()) continue;
        CustomCommand copy = item;
        if (copy.label.empty()) copy.label = copy.command;
        bool duplicate = false;
        for (const CustomCommand& existing : cleaned) {
            if (existing.id == copy.id) { duplicate = true; break; }
        }
        if (!duplicate) cleaned.push_back(std::move(copy));
    }
    std::sort(cleaned.begin(), cleaned.end(),
              [](const CustomCommand& a, const CustomCommand& b) { return a.id < b.id; });
    return cleaned;
}

bool SaveCustomCommands(const std::vector<CustomCommand>& commands) {
    std::wstring text = EnglishUi()
        ? L"; Ivan Susanin (IS) — custom commands for the Commands tab.\r\n"
          L"; UTF-8 file. Each command is a [custom.N] section with Label= and Command=.\r\n"
        : L"; Ivan Susanin (IS) — свои команды для вкладки «Команды».\r\n"
          L"; Файл в UTF-8. Каждая команда — секция [custom.N] с Label= и Command=.\r\n";
    for (const CustomCommand& item : commands) {
        text += L"\r\n[custom.";
        text += std::to_wstring(item.id);
        text += L"]\r\nLabel=";
        text += item.label;
        text += L"\r\nCommand=";
        text += item.command;
        text += L"\r\n";
    }
    return WriteTextFileUtf8(CommandsPath(), text);
}

bool SameCustomCommands(const std::vector<CustomCommand>& a,
                        const std::vector<CustomCommand>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].id != b[i].id || a[i].label != b[i].label ||
            a[i].command != b[i].command) {
            return false;
        }
    }
    return true;
}

// Собирает g_commands из выбранных id: каталог + свои команды. Заодно
// нормализует список (убирает дубли/неизвестные id и лишние сверх лимита).
void RebuildActiveCommands() {
    g_commands.clear();
    std::vector<std::wstring> normalized;
    for (const std::wstring& token : g_settings.selectedCommands) {
        if (static_cast<int>(g_commands.size()) >= g_settings.maxCommands) break;

        std::wstring canonical;
        ActiveCommand active;
        bool found = false;

        int customId = 0;
        if (ParseCustomToken(token, customId)) {
            for (const CustomCommand& custom : g_settings.customCommands) {
                if (custom.id == customId) {
                    active.description = custom.label;
                    active.command = custom.command;
                    canonical = L"custom." + std::to_wstring(custom.id);
                    found = true;
                    break;
                }
            }
        } else {
            for (int i = 0; i < kCatalogCount; ++i) {
                const CatalogCommand& catalog = kCatalog[i];
                if (_wcsicmp(token.c_str(), catalog.id) == 0) {
                    active.description = CatalogDescription(catalog);
                    active.command = catalog.command;
                    active.console = catalog.console;
                    active.admin = catalog.admin;
                    canonical = catalog.id;
                    found = true;
                    break;
                }
            }
        }

        if (!found) continue;
        if (std::find(normalized.begin(), normalized.end(), canonical) != normalized.end()) {
            continue;
        }
        g_commands.push_back(std::move(active));
        normalized.push_back(std::move(canonical));
    }
    g_settings.selectedCommands = std::move(normalized);
}


// ----------------------------------------------------------------------------
//  Разбор и запуск команд
// ----------------------------------------------------------------------------
std::wstring ExpandEnvironment(const std::wstring& text) {
    const DWORD needed = ExpandEnvironmentStringsW(text.c_str(), nullptr, 0);
    if (needed == 0 || needed > 32767) return text;

    std::wstring out(needed, L'\0');
    const DWORD written = ExpandEnvironmentStringsW(text.c_str(), out.data(), needed);
    if (written == 0 || written > needed) return text;
    out.resize(written - 1);
    return out;
}

void SplitCommand(const std::wstring& line, std::wstring& file, std::wstring& args) {
    file.clear();
    args.clear();

    const size_t begin = line.find_first_not_of(L" \t");
    if (begin == std::wstring::npos) return;

    size_t after = begin;
    if (line[begin] == L'"') {
        const size_t close = line.find(L'"', begin + 1);
        if (close == std::wstring::npos) {
            file = line.substr(begin + 1);
            return;
        }
        file = line.substr(begin + 1, close - begin - 1);
        after = close + 1;
    } else {
        const size_t end = line.find_first_of(L" \t", begin);
        file = line.substr(begin, end == std::wstring::npos ? end : end - begin);
        after = (end == std::wstring::npos) ? line.size() : end;
    }

    const size_t argBegin = line.find_first_not_of(L" \t", after);
    if (argBegin != std::wstring::npos) args = line.substr(argBegin);
}

INT_PTR ShellOpen(const std::wstring& file, const std::wstring& args) {
    return reinterpret_cast<INT_PTR>(
        ShellExecuteW(nullptr, L"open", file.c_str(),
                      args.empty() ? nullptr : args.c_str(),
                      nullptr, SW_SHOWNORMAL));
}

struct LaunchRequest {
    std::wstring command;
    bool console = false;
    bool admin = false;
};

void ReportLaunchFailure(const std::wstring& expanded) {
    OutputDebugStringW((L"[Ivan Susanin (IS)] cannot launch: " + expanded + L"\n").c_str());
    const std::wstring text =
        std::wstring(Tr(L"Не удалось запустить команду:\n",
                        L"Failed to launch the command:\n")) + expanded +
        Tr(L"\n\nВозможно, запрос прав администратора был отменён или утилита "
           L"недоступна в этой версии Windows.",
           L"\n\nThe administrator prompt may have been cancelled or the utility "
           L"is unavailable in this Windows edition.");
    MessageBoxW(nullptr, text.c_str(), kWindowTitle,
                MB_OK | MB_ICONWARNING | MB_TOPMOST);
}

bool ShellOpenElevated(const std::wstring& file, const std::wstring& args) {
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.lpVerb = L"runas";
    info.lpFile = file.c_str();
    info.lpParameters = args.empty() ? nullptr : args.c_str();
    info.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&info) != FALSE;
}

void LaunchCommand(const LaunchRequest& request) {
    const std::wstring expanded = ExpandEnvironment(request.command);
    if (expanded.empty()) return;

    // Консольные команды запускаются в видимом окне cmd с /k, чтобы результат
    // оставался на экране. Для админских — тот же cmd, но через UAC (runas).
    if (request.console) {
        const std::wstring params = L"/k " + expanded;
        if (request.admin) {
            if (!ShellOpenElevated(L"cmd.exe", params)) ReportLaunchFailure(expanded);
            return;
        }
        const INT_PTR result = reinterpret_cast<INT_PTR>(ShellExecuteW(
            nullptr, L"open", L"cmd.exe", params.c_str(), nullptr, SW_SHOWNORMAL));
        if (result <= 32) ReportLaunchFailure(expanded);
        return;
    }

    std::wstring file, args;
    SplitCommand(expanded, file, args);
    if (file.empty()) return;

    const bool isExplorer = (_wcsicmp(file.c_str(), L"explorer") == 0 ||
                             _wcsicmp(file.c_str(), L"explorer.exe") == 0);
    if (isExplorer && !args.empty() && args.front() != L'"' &&
        args.find(L' ') != std::wstring::npos) {
        args = L'"' + args + L'"';
    }

    const auto hasExtension = [](const std::wstring& name, const wchar_t* extension) {
        const size_t length = std::wcslen(extension);
        return name.size() >= length &&
               _wcsicmp(name.c_str() + name.size() - length, extension) == 0;
    };

    wchar_t systemDir[MAX_PATH] = {};
    const UINT systemLen = GetSystemDirectoryW(systemDir, MAX_PATH);
    const std::wstring systemPath =
        (systemLen > 0 && systemLen < MAX_PATH) ? std::wstring(systemDir) : std::wstring();

    // У файлов .cpl на части систем нет ассоциации: ShellExecute возвращает
    // 31 (SE_ERR_NOASSOC), и окно молча не открывается. Штатный обход —
    // control.exe. Заодно это чинит sysdm.cpl, desk.cpl и другие апплеты.
    std::wstring cplName = file;
    const size_t comma = cplName.find(L',');
    if (comma != std::wstring::npos) cplName.resize(comma);
    if (hasExtension(cplName, L".cpl")) {
        const std::wstring control = systemPath.empty()
            ? std::wstring(L"control.exe")
            : systemPath + L"\\control.exe";
        bool ok = false;
        if (request.admin) {
            ok = ShellOpenElevated(control, file);
        } else {
            ok = ShellOpen(control, file) > 32;
        }
        if (!ok) ReportLaunchFailure(expanded);
        return;
    }

    if (request.admin) {
        if (!ShellOpenElevated(file, args)) ReportLaunchFailure(expanded);
        return;
    }

    INT_PTR result = ShellOpen(file, args);
    if (result > 32) return;
    if (file.find(L'\\') != std::wstring::npos) {
        ReportLaunchFailure(expanded);
        return;
    }

    if (!hasExtension(file, L".msc")) {
        ReportLaunchFailure(expanded);
        return;
    }

    // .msc: если ассоциация не сработала, запускаем через mmc.exe.
    if (!systemPath.empty()) {
        const std::wstring full = systemPath + L"\\" + file;
        if (GetFileAttributesW(full.c_str()) != INVALID_FILE_ATTRIBUTES) {
            result = ShellOpen(systemPath + L"\\mmc.exe", full);
        }
    }
    if (result <= 32) ReportLaunchFailure(expanded);
}

// ----------------------------------------------------------------------------
//  CommandRunner — один фоновый поток, последовательная очередь.
// ----------------------------------------------------------------------------
class CommandRunner {
public:
    CommandRunner() {
        worker_ = std::thread(&CommandRunner::WorkerMain, this);
    }

    ~CommandRunner() { Shutdown(); }

    CommandRunner(const CommandRunner&) = delete;
    CommandRunner& operator=(const CommandRunner&) = delete;

    void Submit(LaunchRequest request) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_ || queue_.size() >= 16) return;
            queue_.push_back(std::move(request));
        }
        cv_.notify_one();
    }

    void Shutdown() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) return;
            stopping_ = true;
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

private:
    void WorkerMain() {
        for (;;) {
            LaunchRequest request;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
                if (stopping_) return;
                request = std::move(queue_.front());
                queue_.pop_front();
            }
            try {
                LaunchCommand(request);
            } catch (...) {
                // Ни одна ошибка запуска не должна убивать поток.
            }
        }
    }

    std::thread worker_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<LaunchRequest> queue_;
    bool stopping_ = false;
};

// ----------------------------------------------------------------------------
//  DPI / DWM helpers
// ----------------------------------------------------------------------------
UINT MonitorDpi(HMONITOR monitor) {
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static HMODULE shcore = LoadLibraryW(L"shcore.dll");
    static auto getDpi = shcore
        ? reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor"))
        : nullptr;

    UINT x = 96, y = 96;
    if (getDpi && SUCCEEDED(getDpi(monitor, 0 /* MDT_EFFECTIVE_DPI */, &x, &y)) && x > 0) {
        return x;
    }
    HDC dc = GetDC(nullptr);
    const int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    return dpi > 0 ? static_cast<UINT>(dpi) : 96;
}

UINT WindowDpi(HWND hwnd) {
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    static auto getDpi = reinterpret_cast<GetDpiForWindowFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    if (getDpi) {
        const UINT dpi = getDpi(hwnd);
        if (dpi > 0) return dpi;
    }
    return MonitorDpi(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST));
}

// Отключает скругление углов и рамку Windows 11 (на Windows 10 вызовы
// просто возвращают ошибку — это нормально).
void ApplyDwmTweaks(HWND hwnd) {
    using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    auto setAttribute = reinterpret_cast<DwmSetWindowAttributeFn>(
        GetProcAddress(dwm, "DwmSetWindowAttribute"));
    if (setAttribute) {
        const DWORD cornerPreference = 33; // DWMWA_WINDOW_CORNER_PREFERENCE
        const int doNotRound = 1;          // DWMWCP_DONOTROUND
        setAttribute(hwnd, cornerPreference, &doNotRound, sizeof(doNotRound));

        const DWORD borderColor = 34;      // DWMWA_BORDER_COLOR
        const COLORREF none = 0xFFFFFFFE;  // DWMWA_COLOR_NONE
        setAttribute(hwnd, borderColor, &none, sizeof(none));
    }
    FreeLibrary(dwm);
}

void EnableDpiAwareness() {
    using SetDpiContextFn = BOOL(WINAPI*)(HANDLE);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    auto setContext = user32
        ? reinterpret_cast<SetDpiContextFn>(
              GetProcAddress(user32, "SetProcessDpiAwarenessContext"))
        : nullptr;

    if (setContext) {
        // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 == (HANDLE)-4
        const HANDLE perMonitorV2 =
            reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4));
        if (setContext(perMonitorV2)) return;
    }
    SetProcessDPIAware();
}

// ----------------------------------------------------------------------------
//  Метрики компоновки (пересчитываются под DPI)
// ----------------------------------------------------------------------------
struct Layout {
    UINT dpi = 96;
    int pad = 9;
    int gap = 5;
    int rowH = 38;
    int panelW = 68;
    int panelH = 0;
    int border = 1;
    int margin = 14;
    int bannerW = 0;
    int bannerH = 0;
    int bannerX = 0;
    int textX = 36;
    int rightPad = 22;
    int markerX = 13;
    int panelX = 0;
    int panelY = 0;
    RECT work{};
};

// ----------------------------------------------------------------------------
//  Мелкие помощники GDI
// ----------------------------------------------------------------------------
RECT ShrinkRect(const RECT& rect, int amount) {
    if (amount < 0) amount = 0;
    RECT result{
        rect.left + amount,
        rect.top + amount,
        rect.right - amount,
        rect.bottom - amount
    };
    if (result.right < result.left) result.right = result.left;
    if (result.bottom < result.top) result.bottom = result.top;
    return result;
}

void FillSolid(HDC dc, const RECT& rect, HBRUSH brush) {
    if (brush && rect.right > rect.left && rect.bottom > rect.top) {
        FillRect(dc, &rect, brush);
    }
}

void DrawBorder(HDC dc, const RECT& rect, int thickness, HBRUSH brush) {
    if (!brush || thickness <= 0 || rect.right <= rect.left || rect.bottom <= rect.top) {
        return;
    }
    const int maxThickness = static_cast<int>(
        std::min(rect.right - rect.left, rect.bottom - rect.top));
    thickness = std::min(thickness, maxThickness);

    FillSolid(dc, RECT{rect.left, rect.top, rect.right, rect.top + thickness}, brush);
    FillSolid(dc, RECT{rect.left, rect.bottom - thickness, rect.right, rect.bottom}, brush);
    FillSolid(dc, RECT{rect.left, rect.top + thickness, rect.left + thickness, rect.bottom - thickness}, brush);
    FillSolid(dc, RECT{rect.right - thickness, rect.top + thickness, rect.right, rect.bottom - thickness}, brush);
}

// Двойной буфер: без мерцания и без утечек GDI-объектов.
class BackBuffer {
public:
    BackBuffer(HDC target, int width, int height) {
        if (width <= 0 || height <= 0) return;
        dc_ = CreateCompatibleDC(target);
        if (!dc_) return;
        bitmap_ = CreateCompatibleBitmap(target, width, height);
        if (!bitmap_) {
            DeleteDC(dc_);
            dc_ = nullptr;
            return;
        }
        oldBitmap_ = SelectObject(dc_, bitmap_);
        width_ = width;
        height_ = height;
    }

    ~BackBuffer() {
        if (dc_) {
            if (oldBitmap_) SelectObject(dc_, oldBitmap_);
            if (bitmap_) DeleteObject(bitmap_);
            DeleteDC(dc_);
        }
    }

    BackBuffer(const BackBuffer&) = delete;
    BackBuffer& operator=(const BackBuffer&) = delete;

    bool ok() const { return dc_ != nullptr; }
    HDC dc() const { return dc_; }

    void Blit(HDC target) const {
        if (dc_) BitBlt(target, 0, 0, width_, height_, dc_, 0, 0, SRCCOPY);
    }

private:
    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ oldBitmap_ = nullptr;
    int width_ = 0;
    int height_ = 0;
};

// Кисти текущей цветовой темы.
struct AccentBrushes {
    COLORREF baseColor = 0;
    COLORREF brightColor = 0;
    HBRUSH base = nullptr;
    HBRUSH bright = nullptr;
    HBRUSH dim = nullptr;
    HBRUSH faint = nullptr;
    HBRUSH hover = nullptr;
    HBRUSH pressed = nullptr;

    void Destroy() {
        HBRUSH* all[] = {&base, &bright, &dim, &faint, &hover, &pressed};
        for (HBRUSH* brush : all) {
            if (*brush) {
                DeleteObject(*brush);
                *brush = nullptr;
            }
        }
    }

    void Create(COLORREF baseIn, COLORREF brightIn) {
        Destroy();
        baseColor = baseIn;
        brightColor = brightIn;
        base = CreateSolidBrush(baseIn);
        bright = CreateSolidBrush(brightIn);
        dim = CreateSolidBrush(Darken(baseIn, 45));
        faint = CreateSolidBrush(Darken(baseIn, 18));
        hover = CreateSolidBrush(Darken(baseIn, 12));
        pressed = CreateSolidBrush(Darken(baseIn, 32));
    }
};

// Иконка трея рисуется кодом: чёрный квадрат, рамка и «IS» цветом темы.
HICON CreateWidgetIcon(COLORREF accent) {
    constexpr int kSize = 32;

    BITMAPV5HEADER header{};
    header.bV5Size = sizeof(header);
    header.bV5Width = kSize;
    header.bV5Height = -kSize; // top-down DIB
    header.bV5Planes = 1;
    header.bV5BitCount = 32;
    header.bV5Compression = BI_BITFIELDS;
    header.bV5RedMask = 0x00FF0000;
    header.bV5GreenMask = 0x0000FF00;
    header.bV5BlueMask = 0x000000FF;
    header.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP colorBitmap = CreateDIBSection(
        screen, reinterpret_cast<BITMAPINFO*>(&header), DIB_RGB_COLORS, &bits,
        nullptr, 0);
    if (screen) ReleaseDC(nullptr, screen);
    if (!dc || !colorBitmap) {
        if (colorBitmap) DeleteObject(colorBitmap);
        if (dc) DeleteDC(dc);
        return nullptr;
    }

    HGDIOBJ oldBitmap = SelectObject(dc, colorBitmap);
    RECT full{0, 0, kSize, kSize};
    FillRect(dc, &full, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));

    HBRUSH accentBrush = CreateSolidBrush(accent);
    DrawBorder(dc, full, 2, accentBrush);

    LOGFONTW font{};
    font.lfHeight = -17;
    font.lfWeight = FW_BOLD;
    font.lfCharSet = DEFAULT_CHARSET;
    font.lfQuality = ANTIALIASED_QUALITY;
    wcscpy_s(font.lfFaceName, L"Consolas");
    HFONT face = CreateFontIndirectW(&font);
    HGDIOBJ oldFont = SelectObject(dc, face);

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, accent);
    RECT textRect{0, 1, kSize, kSize + 1};
    DrawTextW(dc, L"IS", 2, &textRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    SelectObject(dc, oldFont);
    DeleteObject(face);

    // Маска: полностью непрозрачная, прозрачность задаёт альфа-канал.
    // GDI не заполняет альфу, поэтому проставляем её вручную — иначе иконка
    // в трее окажется полностью прозрачной.
    auto* pixels = static_cast<unsigned char*>(bits);
    if (pixels) {
        for (int i = 0; i < kSize * kSize; ++i) {
            pixels[i * 4 + 3] = 255;
        }
    }

    HBITMAP maskBitmap = CreateBitmap(kSize, kSize, 1, 1, nullptr);
    SelectObject(dc, oldBitmap);
    DeleteDC(dc);

    ICONINFO info{};
    info.fIcon = TRUE;
    info.hbmMask = maskBitmap;
    info.hbmColor = colorBitmap;
    HICON icon = CreateIconIndirect(&info);

    if (maskBitmap) DeleteObject(maskBitmap);
    DeleteObject(colorBitmap);
    DeleteObject(accentBrush);
    return icon;
}

// Прицел (перекрестие в круге) — ручка перетаскивания.
void DrawTarget(HDC dc, const RECT& box, COLORREF color) {
    const int width = box.right - box.left;
    const int height = box.bottom - box.top;
    if (width < 10 || height < 10) return;

    const int cx = box.left + width / 2;
    const int cy = box.top + height / 2;
    const int unit = std::min(width, height) / 2;
    const int radius = std::max(6, unit * 48 / 100);
    const int penWidth = std::max(2, unit * 11 / 100);
    const int arm = radius + penWidth; // выход перекрестия за круг

    HPEN pen = CreatePen(PS_SOLID, penWidth, color);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));

    Ellipse(dc, cx - radius, cy - radius, cx + radius, cy + radius);

    MoveToEx(dc, cx - arm, cy, nullptr);
    LineTo(dc, cx + arm, cy);
    MoveToEx(dc, cx, cy - arm, nullptr);
    LineTo(dc, cx, cy + arm);

    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(pen);

    // Точка в центре — завершает «прицел».
    HBRUSH dot = CreateSolidBrush(color);
    const int dotRadius = std::max(2, radius * 24 / 100);
    HGDIOBJ oldDot = SelectObject(dc, dot);
    SelectObject(dc, GetStockObject(NULL_PEN));
    Ellipse(dc, cx - dotRadius, cy - dotRadius, cx + dotRadius, cy + dotRadius);
    SelectObject(dc, oldDot);
    DeleteObject(dot);
}

// Классическая шестерёнка (контур, 8 зубцов) — кнопка настроек.
void DrawGear(HDC dc, const RECT& box, COLORREF color) {
    const int width = box.right - box.left;
    const int height = box.bottom - box.top;
    if (width < 12 || height < 12) return;

    const int cx = box.left + width / 2;
    const int cy = box.top + height / 2;
    const int unit = std::min(width, height) / 2;
    const int radius = std::max(6, unit * 40 / 100);
    const int penWidth = std::max(2, unit * 16 / 100);

    HPEN pen = CreatePen(PS_SOLID, penWidth, color);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));

    Ellipse(dc, cx - radius, cy - radius, cx + radius, cy + radius);

    const int hole = std::max(2, radius * 30 / 100);
    Ellipse(dc, cx - hole, cy - hole, cx + hole, cy + hole);

    constexpr double kPi = 3.14159265358979323846;
    const int outer = radius + penWidth;
    for (int i = 0; i < 8; ++i) {
        const double angle = i * kPi / 4.0;
        const int x1 = cx + static_cast<int>(std::lround(std::cos(angle) * radius));
        const int y1 = cy + static_cast<int>(std::lround(std::sin(angle) * radius));
        const int x2 = cx + static_cast<int>(std::lround(std::cos(angle) * outer));
        const int y2 = cy + static_cast<int>(std::lround(std::sin(angle) * outer));
        MoveToEx(dc, x1, y1, nullptr);
        LineTo(dc, x2, y2);
    }

    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
}

// ----------------------------------------------------------------------------
//  Главный класс виджета
// ----------------------------------------------------------------------------
constexpr wchar_t kSettingsClass[] = L"IvanSusanin.Settings";

UINT g_showMessage = 0;       // RegisterWindowMessage — «разверни виджет»
UINT g_taskbarCreated = 0;    // «TaskbarCreated» — Explorer перезапустился

bool RunSettingsDialog(HINSTANCE instance, HWND anchor, Settings& settings);
bool ApplyDefenderExclusion(const std::wstring& dir, bool enable);
void SetAutostartValue(bool enabled);

class RunWidget {
public:
    explicit RunWidget(CommandRunner& runner) : runner_(runner) {}
    ~RunWidget() { Destroy(); }

    RunWidget(const RunWidget&) = delete;
    RunWidget& operator=(const RunWidget&) = delete;

    bool Create(HINSTANCE instance);
    void Destroy();

    // Живой предпросмотр цвета из диалога настроек (до нажатия «Сохранить»).
    void PreviewColor(int colorIndex);

    // Применить отредактированные подписи/команды из commands.ini.
    void ReloadCommands();

private:
    static LRESULT CALLBACK PanelProc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK BannerProc(HWND, UINT, WPARAM, LPARAM);

    LRESULT OnPanelMessage(HWND, UINT, WPARAM, LPARAM);
    LRESULT OnBannerMessage(HWND, UINT, WPARAM, LPARAM);

    bool RegisterClasses();
    void CreateGdiResources();
    void DestroyGdiResources();
    void ApplyTheme();
    void ApplyAccent(int colorIndex);
    void RecreateFonts();

    void RefreshLayout(bool recreateFonts, UINT dpiOverride);
    int MeasureMaxDescriptionWidth() const;
    int Px(int value) const {
        return MulDiv(value, static_cast<int>(layout_.dpi), 96);
    }

    RECT RowRect(int index) const;
    int HitTestRow(POINT clientPoint) const;
    int HitTestRowEx(POINT clientPoint) const;
    bool InCommandArea(POINT clientPoint) const;
    void BeginDrag(HWND hwnd);
    bool CursorInHoverZone() const;

    void PaintPanel(HWND hwnd);
    void PaintBanner(HWND hwnd);
    void DrawPanel(HDC dc, const RECT& client);
    void DrawBanner(HDC dc, const RECT& client);
    void DrawRowFace(HDC dc, int index);

    void SetOpen(bool open);
    void StartAnimation(double target);
    void TickAnimation();
    void UpdateBannerGeometry();
    void OnHoverWatchdog();
    void TrackMouseLeave(HWND hwnd, bool& trackingFlag);

    void ShowWidget();
    void HideWidget();
    void ToggleVisibility();
    void UpdateIdle();
    void SavePosition();

    void ShowContextMenu();
    void ShowTrayMenu();
    void AddTrayIcon();
    void RemoveTrayIcon();
    void UpdateTrayTip();

    void Execute(int index);
    void OpenSettings();

    CommandRunner& runner_;
    HINSTANCE instance_ = nullptr;
    HWND panel_ = nullptr;
    HWND banner_ = nullptr;

    Layout layout_{};
    HFONT numberFont_ = nullptr;
    HFONT bannerFont_ = nullptr;
    HBRUSH blackBrush_ = nullptr;
    AccentBrushes accent_{};
    HICON trayIcon_ = nullptr;
    bool trayAdded_ = false;

    int hoverRow_ = -1;
    int pressedRow_ = -1;
    bool trackingPanel_ = false;
    bool trackingBanner_ = false;

    bool open_ = false;
    bool animating_ = false;
    double progress_ = 0.0;
    double animFrom_ = 0.0;
    double animTo_ = 0.0;
    ULONGLONG animStart_ = 0;

    bool visible_ = true;
    ULONGLONG lastActivity_ = 0;
    bool settingsOpen_ = false;

    bool dragging_ = false;
    bool dragMoved_ = false;
    POINT dragCursorStart_{};
    RECT dragWindowStart_{};
};

// Единственный экземпляр виджета — нужен диалогу настроек для живого
// предпросмотра цвета.
RunWidget* g_widget = nullptr;

// ----------------------------------------------------------------------------
//  Создание / уничтожение
// ----------------------------------------------------------------------------
// Загружаем из ресурса именно тот кадр иконки, который нужен окну: крупный
// для заголовка и 16×16 для панели задач. Иначе Windows растягивает один
// и тот же 32-пиксельный кадр и мелкая иконка выглядит мутной.
HICON LoadAppIcon(HINSTANCE instance, int width, int height) {
    HICON icon = static_cast<HICON>(LoadImageW(
        instance, MAKEINTRESOURCEW(1), IMAGE_ICON, width, height, LR_DEFAULTCOLOR));
    if (!icon) {
        icon = static_cast<HICON>(LoadImageW(
            nullptr, IDI_APPLICATION, IMAGE_ICON, width, height, LR_DEFAULTCOLOR));
    }
    return icon;
}

bool RunWidget::RegisterClasses() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.hInstance = instance_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr; // всё рисуем сами, двойной буферизацией
    wc.hIcon = LoadAppIcon(instance_, GetSystemMetrics(SM_CXICON),
                           GetSystemMetrics(SM_CYICON));
    wc.hIconSm = LoadAppIcon(instance_, GetSystemMetrics(SM_CXSMICON),
                             GetSystemMetrics(SM_CYSMICON));

    wc.lpfnWndProc = &RunWidget::PanelProc;
    wc.lpszClassName = kPanelClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    wc.lpfnWndProc = &RunWidget::BannerProc;
    wc.lpszClassName = kBannerClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    return true;
}

void RunWidget::RecreateFonts() {
    if (numberFont_) { DeleteObject(numberFont_); numberFont_ = nullptr; }
    if (bannerFont_) { DeleteObject(bannerFont_); bannerFont_ = nullptr; }

    const int numberHeight = -std::max(10, Px(19));
    const int bannerHeight = -std::max(10, Px(16));

    numberFont_ = CreateFontW(
        numberHeight, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Consolas");
    if (!numberFont_) {
        numberFont_ = CreateFontW(
            numberHeight, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
            ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    }

    bannerFont_ = CreateFontW(
        bannerHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    if (!bannerFont_) {
        bannerFont_ = CreateFontW(
            bannerHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
            ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Tahoma");
    }
}

void RunWidget::CreateGdiResources() {
    blackBrush_ = CreateSolidBrush(kBlack);
    ApplyTheme();
}

void RunWidget::ApplyTheme() {
    ApplyAccent(std::clamp(g_settings.colorIndex, 0, kColorCount - 1));
}

void RunWidget::PreviewColor(int colorIndex) {
    ApplyAccent(std::clamp(colorIndex, 0, kColorCount - 1));
}

void RunWidget::ReloadCommands() {
    if (!panel_) return;

    hoverRow_ = -1;
    InvalidateRect(panel_, nullptr, FALSE);

    // Ширина баннера зависит от самой длинной подписи — пересчитываем её.
    RefreshLayout(false, 0);
    if (banner_) InvalidateRect(banner_, nullptr, FALSE);
}

void RunWidget::ApplyAccent(int colorIndex) {
    const AccentPair pair = AccentFor(colorIndex);
    accent_.Create(pair.base, pair.bright);

    if (panel_) InvalidateRect(panel_, nullptr, FALSE);
    if (banner_ && IsWindowVisible(banner_)) InvalidateRect(banner_, nullptr, FALSE);

    if (trayIcon_) DestroyIcon(trayIcon_);
    trayIcon_ = CreateWidgetIcon(pair.base);
    if (trayAdded_ && trayIcon_) {
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd = panel_;
        data.uID = 1;
        data.uFlags = NIF_ICON;
        data.hIcon = trayIcon_;
        Shell_NotifyIconW(NIM_MODIFY, &data);
    }
}

void RunWidget::DestroyGdiResources() {
    if (numberFont_) { DeleteObject(numberFont_); numberFont_ = nullptr; }
    if (bannerFont_) { DeleteObject(bannerFont_); bannerFont_ = nullptr; }
    if (blackBrush_) { DeleteObject(blackBrush_); blackBrush_ = nullptr; }
    accent_.Destroy();
}

bool RunWidget::Create(HINSTANCE instance) {
    instance_ = instance;
    if (!RegisterClasses()) return false;

    CreateGdiResources();
    RefreshLayout(true, 0);

    const DWORD exStyle =
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;

    panel_ = CreateWindowExW(
        exStyle, kPanelClass, kWindowTitle, WS_POPUP,
        layout_.panelX, layout_.panelY, layout_.panelW, layout_.panelH,
        nullptr, nullptr, instance_, this);
    if (!panel_) return false;

    ApplyDwmTweaks(panel_);
    ShowWindow(panel_, SW_SHOWNOACTIVATE);
    SetWindowPos(panel_, HWND_TOPMOST,
                 layout_.panelX, layout_.panelY, layout_.panelW, layout_.panelH,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);

    // Баннер — owned-окно панели: уничтожается вместе с ней и всегда рядом.
    banner_ = CreateWindowExW(
        exStyle, kBannerClass, L"", WS_POPUP,
        layout_.bannerX, layout_.panelY, layout_.bannerW, layout_.panelH,
        panel_, nullptr, instance_, this);
    if (!banner_) {
        DestroyWindow(panel_);
        panel_ = nullptr;
        return false;
    }

    ApplyDwmTweaks(banner_);
    ShowWindow(banner_, SW_HIDE);

    AddTrayIcon();
    RegisterHotKey(panel_, kExitHotkeyId, MOD_CONTROL | MOD_ALT | MOD_SHIFT, 'Q');

    SetTimer(panel_, kIdleTimer, 1000, nullptr);
    lastActivity_ = GetTickCount64();
    visible_ = true;
    return true;
}

void RunWidget::Destroy() {
    RemoveTrayIcon();
    if (banner_ && IsWindow(banner_)) DestroyWindow(banner_);
    banner_ = nullptr;
    if (panel_ && IsWindow(panel_)) DestroyWindow(panel_);
    panel_ = nullptr;
    DestroyGdiResources();
}

// ----------------------------------------------------------------------------
//  Компоновка
// ----------------------------------------------------------------------------
int RunWidget::MeasureMaxDescriptionWidth() const {
    if (!bannerFont_) return Px(240);

    HDC dc = GetDC(panel_);
    if (!dc) return Px(240);
    HGDIOBJ oldFont = SelectObject(dc, bannerFont_);
    int maxWidth = 0;
    const int rowCount = CommandRowCount();
    for (int row = 0; row < rowCount; ++row) {
        const std::wstring text = BannerText(row);
        SIZE size{};
        if (GetTextExtentPoint32W(dc, text.c_str(),
                                  static_cast<int>(text.size()), &size)) {
            maxWidth = std::max(maxWidth, static_cast<int>(size.cx));
        }
    }
    SelectObject(dc, oldFont);
    ReleaseDC(panel_, dc);
    return maxWidth;
}

void RunWidget::RefreshLayout(bool recreateFonts, UINT dpiOverride) {
    POINT cursor{};
    GetCursorPos(&cursor);

    HMONITOR monitor = nullptr;
    if (g_settings.hasPosition) {
        const POINT saved{g_settings.x + layout_.panelW / 2, g_settings.y + layout_.panelH / 2};
        monitor = MonitorFromPoint(saved, MONITOR_DEFAULTTONEAREST);
    } else if (panel_) {
        monitor = MonitorFromWindow(panel_, MONITOR_DEFAULTTONEAREST);
    } else {
        monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    }

    MONITORINFO info{};
    info.cbSize = sizeof(info);
    RECT work{};
    if (GetMonitorInfoW(monitor, &info)) {
        work = info.rcWork;
    } else {
        work = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }

    UINT dpi = dpiOverride;
    if (dpi == 0) dpi = panel_ ? WindowDpi(panel_) : MonitorDpi(monitor);
    if (dpi == 0) dpi = 96;

    const bool fontsNeeded =
        recreateFonts || !numberFont_ || !bannerFont_ || dpi != layout_.dpi;
    layout_.dpi = dpi;
    if (fontsNeeded) RecreateFonts();

    layout_.work = work;
    layout_.margin = Px(14);
    layout_.pad = Px(9);
    layout_.gap = Px(5);
    layout_.border = std::max(1, Px(1));

    const int workHeight = static_cast<int>(work.bottom - work.top);
    const int availableHeight = std::max(Px(240), workHeight - layout_.margin * 2);

    const int rowCount = CommandRowCount();
    int rowHeight = Px(38);
    const int totalWithBase =
        rowCount * rowHeight + (rowCount - 1) * layout_.gap + 2 * layout_.pad;
    if (totalWithBase > availableHeight) {
        rowHeight = (availableHeight - 2 * layout_.pad -
                     (rowCount - 1) * layout_.gap) / rowCount;
    }
    layout_.rowH = std::clamp(rowHeight, Px(20), Px(46));

    layout_.panelW = Px(68);
    layout_.panelH = rowCount * layout_.rowH +
                     (rowCount - 1) * layout_.gap + 2 * layout_.pad;

    int x = 0;
    int y = 0;
    if (g_settings.hasPosition) {
        x = g_settings.x;
        y = g_settings.y;
    } else {
        x = static_cast<int>(work.right) - layout_.margin - layout_.panelW;
        y = static_cast<int>(work.top) + std::max(0, workHeight - layout_.panelH) / 2;
    }

    const int minVisible = Px(10);
    x = std::clamp(x,
                   static_cast<int>(work.left) - layout_.panelW + minVisible,
                   static_cast<int>(work.right) - minVisible);
    y = std::clamp(y,
                   static_cast<int>(work.top),
                   std::max(static_cast<int>(work.top),
                            static_cast<int>(work.bottom) - layout_.panelH));

    layout_.panelX = x;
    layout_.panelY = y;

    layout_.textX = Px(36);
    layout_.rightPad = Px(22);
    layout_.markerX = Px(13);

    const int wanted = MeasureMaxDescriptionWidth() + layout_.textX +
                       layout_.rightPad + Px(4);
    const int availableLeft = std::max(0, x - static_cast<int>(work.left));
    const int minWanted = std::min(Px(260), availableLeft);
    layout_.bannerW = std::clamp(wanted, minWanted, std::max(0, availableLeft));
    layout_.bannerH = layout_.panelH;
    layout_.bannerX = x - layout_.bannerW;

    if (!dragging_) {
        g_settings.x = x;
        g_settings.y = y;
        g_settings.hasPosition = true;
    }

    if (panel_) {
        SetWindowPos(panel_, HWND_TOPMOST,
                     layout_.panelX, layout_.panelY,
                     layout_.panelW, layout_.panelH,
                     SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        InvalidateRect(panel_, nullptr, FALSE);
    }
    if (banner_) {
        UpdateBannerGeometry();
    }
}

// ----------------------------------------------------------------------------
//  Геометрия и отрисовка
// ----------------------------------------------------------------------------
RECT RunWidget::RowRect(int index) const {
    RECT rect{};
    rect.left = layout_.pad;
    rect.right = layout_.panelW - layout_.pad;
    rect.top = layout_.pad + index * (layout_.rowH + layout_.gap);
    rect.bottom = rect.top + layout_.rowH;
    return rect;
}

int RunWidget::HitTestRow(POINT clientPoint) const {
    const int rowCount = CommandRowCount();
    for (int i = 0; i < rowCount; ++i) {
        const RECT row = RowRect(i);
        if (PtInRect(&row, clientPoint)) return i;
    }
    return -1;
}

// Прицел — ручка перетаскивания: его зона захвата шире самой иконки на всю
// верхнюю полосу панели, чтобы ПКМ срабатывала даже на краю.
int RunWidget::HitTestRowEx(POINT clientPoint) const {
    if (clientPoint.x >= 0 && clientPoint.x < layout_.panelW) {
        const RECT first = RowRect(kDragRow);
        if (clientPoint.y >= 0 &&
            clientPoint.y < first.bottom + std::max(1, layout_.gap / 2)) {
            return kDragRow;
        }
    }
    return HitTestRow(clientPoint);
}

// Полоса кнопок 1–12 вместе с промежутками: пока курсор внутри неё, баннер
// остаётся открытым и не мельтешит при переходе с кнопки на кнопку.
bool RunWidget::InCommandArea(POINT clientPoint) const {
    if (g_commands.empty()) return false;
    const RECT first = RowRect(kFirstCommand);
    const RECT last = RowRect(CommandSettingsRow() - 1);
    const int margin = std::max(1, layout_.gap);
    return clientPoint.x >= first.left - margin &&
           clientPoint.x < first.right + margin &&
           clientPoint.y >= first.top - margin &&
           clientPoint.y < last.bottom + margin;
}

bool RunWidget::CursorInHoverZone() const {
    POINT cursor{};
    if (!GetCursorPos(&cursor)) return false;

    RECT panelRect{};
    if (panel_ && GetWindowRect(panel_, &panelRect) && PtInRect(&panelRect, cursor)) {
        return true;
    }

    RECT bannerRect{};
    if (banner_ && IsWindowVisible(banner_) && GetWindowRect(banner_, &bannerRect) &&
        PtInRect(&bannerRect, cursor)) {
        return true;
    }
    return false;
}

void RunWidget::PaintPanel(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(hwnd, &ps);
    if (dc) {
        RECT client{};
        GetClientRect(hwnd, &client);
        BackBuffer buffer(dc, client.right - client.left, client.bottom - client.top);
        if (buffer.ok()) {
            DrawPanel(buffer.dc(), client);
            buffer.Blit(dc);
        }
    }
    EndPaint(hwnd, &ps);
}

void RunWidget::PaintBanner(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(hwnd, &ps);
    if (dc) {
        RECT client{};
        GetClientRect(hwnd, &client);
        BackBuffer buffer(dc, client.right - client.left, client.bottom - client.top);
        if (buffer.ok()) {
            DrawBanner(buffer.dc(), client);
            buffer.Blit(dc);
        }
    }
    EndPaint(hwnd, &ps);
}

void RunWidget::DrawRowFace(HDC dc, int index) {
    const RECT row = RowRect(index);
    const bool hovered = (index == hoverRow_);
    const bool pressed = (index == pressedRow_);

    FillSolid(dc, row, hovered ? accent_.bright : accent_.base);

    RECT face = ShrinkRect(row, std::max(1, layout_.border));
    HBRUSH fill = pressed ? accent_.pressed : (hovered ? accent_.hover : blackBrush_);
    FillSolid(dc, face, fill);

    if (index == kDragRow) {
        // Прицел краснеет при наведении и при перетаскивании — это подсказка,
        // что за него можно тащить.
        const COLORREF mark = (hovered || pressed)
            ? kDragRed
            : accent_.baseColor;
        DrawTarget(dc, face, mark);
        return;
    }

    SetTextColor(dc, (pressed || hovered) ? accent_.brightColor : accent_.baseColor);

    if (index == CommandSettingsRow()) {
        DrawGear(dc, face, (pressed || hovered) ? accent_.brightColor : accent_.baseColor);
        return;
    }

    const std::wstring label = std::to_wstring(index);
    RECT textRect = face;
    DrawTextW(dc, label.c_str(), -1, &textRect,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

void RunWidget::DrawPanel(HDC dc, const RECT& client) {
    if (!blackBrush_ || !accent_.base) return;

    // Чёрный фон + тонкая кромка цвета темы.
    FillSolid(dc, client, accent_.base);
    FillSolid(dc, ShrinkRect(client, layout_.border), blackBrush_);

    SetBkMode(dc, TRANSPARENT);
    HFONT face = numberFont_;
    if (!face) face = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    HGDIOBJ oldFont = SelectObject(dc, face);

    const int rowCount = CommandRowCount();
    for (int i = 0; i < rowCount; ++i) {
        DrawRowFace(dc, i);
    }

    SelectObject(dc, oldFont);
}

void RunWidget::DrawBanner(HDC dc, const RECT& client) {
    if (!blackBrush_ || !accent_.base) return;

    const int width = client.right - client.left;
    FillSolid(dc, client, blackBrush_);

    SetBkMode(dc, TRANSPARENT);
    HFONT face = bannerFont_;
    if (!face) face = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    HGDIOBJ oldFont = SelectObject(dc, face);

    // Окно баннера показывает только выдвинутую часть: содержимое прижато к
    // правому краю (к панели), поэтому сдвигаем начало координат влево.
    const int shift = std::max(0, layout_.bannerW - width);
    POINT oldOrigin{};
    SetViewportOrgEx(dc, -shift, 0, &oldOrigin);

    const int rowCount = CommandRowCount();
    for (int i = 0; i < rowCount; ++i) {
        RECT row{};
        row.left = layout_.border;
        row.right = layout_.bannerW - layout_.border;
        row.top = layout_.pad + i * (layout_.rowH + layout_.gap);
        row.bottom = row.top + layout_.rowH;

        const bool hovered = (i == hoverRow_);
        if (hovered) FillSolid(dc, row, accent_.hover);

        const int centerY = row.top + layout_.rowH / 2;
        RECT marker{
            layout_.markerX,
            centerY - Px(7),
            layout_.markerX + std::max(2, Px(3)),
            centerY + Px(7)
        };
        FillSolid(dc, marker, hovered ? accent_.bright : accent_.dim);

        RECT textRect{
            layout_.textX,
            row.top,
            layout_.bannerW - layout_.rightPad,
            row.bottom
        };
        SetTextColor(dc, hovered ? kBeigeBright : kBeige);
        const std::wstring text = BannerText(i);
        DrawTextW(dc, text.c_str(), -1, &textRect,
                  DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

        if (i + 1 < rowCount) {
            const int lineY = row.bottom + layout_.gap / 2;
            RECT divider{layout_.markerX, lineY,
                         layout_.bannerW - layout_.rightPad, lineY + 1};
            FillSolid(dc, divider, accent_.faint);
        }
    }

    SetViewportOrgEx(dc, oldOrigin.x, oldOrigin.y, nullptr);
    SelectObject(dc, oldFont);

    // Рамка последней, чтобы её правый край не затирался текстом.
    DrawBorder(dc, client, layout_.border, accent_.base);
}

// ----------------------------------------------------------------------------
//  Анимация выезда (скрытие — мгновенное)
// ----------------------------------------------------------------------------
void RunWidget::UpdateBannerGeometry() {
    if (!banner_) return;

    const int visible = static_cast<int>(std::lround(progress_ * layout_.bannerW));
    if (progress_ <= 0.0001 || visible <= 0) {
        trackingBanner_ = false;
        ShowWindow(banner_, SW_HIDE);
        return;
    }

    const bool wasVisible = IsWindowVisible(banner_) != FALSE;

    SetWindowPos(banner_, HWND_TOPMOST,
                 layout_.panelX - visible, layout_.panelY,
                 visible, layout_.panelH,
                 SWP_NOACTIVATE | SWP_NOOWNERZORDER);

    if (!wasVisible) ShowWindow(banner_, SW_SHOWNOACTIVATE);
    InvalidateRect(banner_, nullptr, FALSE);
}

void RunWidget::StartAnimation(double target) {
    if (!panel_) return;

    if (target > 0.0) SetTimer(panel_, kHoverTimer, 100, nullptr);

    if (std::fabs(progress_ - target) < 0.0005) {
        progress_ = target;
        animating_ = false;
        KillTimer(panel_, kAnimTimer);
        UpdateBannerGeometry();
        if (progress_ <= 0.0) KillTimer(panel_, kHoverTimer);
        return;
    }

    animFrom_ = progress_;
    animTo_ = target;
    animStart_ = GetTickCount64();
    animating_ = true;
    SetTimer(panel_, kAnimTimer, 16, nullptr);
}

void RunWidget::SetOpen(bool open) {
    if (open_ == open) return;
    open_ = open;

    if (!open) {
        animating_ = false;
        if (panel_) {
            KillTimer(panel_, kAnimTimer);
            KillTimer(panel_, kHoverTimer);
        }
        progress_ = 0.0;
        UpdateBannerGeometry();
        return;
    }

    StartAnimation(1.0);
}

void RunWidget::TickAnimation() {
    if (!animating_ || !panel_) {
        if (panel_) KillTimer(panel_, kAnimTimer);
        return;
    }

    constexpr double kDurationMs = 180.0;
    const double t = static_cast<double>(GetTickCount64() - animStart_) / kDurationMs;

    if (t >= 1.0) {
        progress_ = animTo_;
        animating_ = false;
        KillTimer(panel_, kAnimTimer);
    } else {
        const double eased = 1.0 - std::pow(1.0 - t, 3.0);
        progress_ = animFrom_ + (animTo_ - animFrom_) * eased;
    }

    UpdateBannerGeometry();

    if (!animating_ && progress_ <= 0.0) {
        KillTimer(panel_, kHoverTimer);
        ShowWindow(banner_, SW_HIDE);
    }
}

void RunWidget::OnHoverWatchdog() {
    if (!panel_) return;
    if (!open_ && !animating_ && progress_ <= 0.0) {
        KillTimer(panel_, kHoverTimer);
        return;
    }
    if (!CursorInHoverZone()) {
        SetOpen(false);
    }
}

void RunWidget::TrackMouseLeave(HWND hwnd, bool& trackingFlag) {
    if (trackingFlag) return;
    TRACKMOUSEEVENT event{};
    event.cbSize = sizeof(event);
    event.dwFlags = TME_LEAVE;
    event.hwndTrack = hwnd;
    if (TrackMouseEvent(&event)) trackingFlag = true;
}

// ----------------------------------------------------------------------------
//  Показ / скрытие, трей, меню
// ----------------------------------------------------------------------------
void RunWidget::ShowWidget() {
    if (!panel_) return;

    RefreshLayout(false, 0);
    visible_ = true;
    lastActivity_ = GetTickCount64();
    hoverRow_ = -1;
    pressedRow_ = -1;

    ShowWindow(panel_, SW_SHOWNOACTIVATE);
    SetWindowPos(panel_, HWND_TOPMOST,
                 layout_.panelX, layout_.panelY,
                 layout_.panelW, layout_.panelH,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(panel_, nullptr, FALSE);
}

void RunWidget::HideWidget() {
    if (!panel_ || !visible_) return;

    SetOpen(false);
    if (dragging_) {
        dragging_ = false;
        if (GetCapture() == panel_) ReleaseCapture();
    }
    if (banner_ && IsWindow(banner_)) ShowWindow(banner_, SW_HIDE);

    ShowWindow(panel_, SW_HIDE);
    visible_ = false;
    hoverRow_ = -1;
    pressedRow_ = -1;
    SavePosition();
}

void RunWidget::ToggleVisibility() {
    if (visible_) {
        // «Работа в трее» выключена — виджет не прячется, только показывается.
        if (!g_settings.tray) return;
        HideWidget();
    } else {
        ShowWidget();
    }
}

void RunWidget::SavePosition() {
    if (!panel_) return;
    RECT rect{};
    if (!GetWindowRect(panel_, &rect)) return;
    g_settings.x = rect.left;
    g_settings.y = rect.top;
    g_settings.hasPosition = true;
    SaveConfig();
}

void RunWidget::BeginDrag(HWND hwnd) {
    if (!hwnd || dragging_) return;
    dragging_ = true;
    dragMoved_ = false;
    pressedRow_ = kDragRow;
    SetOpen(false);
    GetCursorPos(&dragCursorStart_);
    GetWindowRect(hwnd, &dragWindowStart_);
    SetCapture(hwnd);
    InvalidateRect(hwnd, nullptr, FALSE);
}

void RunWidget::UpdateIdle() {
    if (!panel_ || !visible_ || settingsOpen_) return;

    // «Работа в трее» выключена — виджет всегда на экране.
    if (!g_settings.tray || dragging_) {
        lastActivity_ = GetTickCount64();
        return;
    }

    // Курсор на виджете — пользователь явно взаимодействует, не прячем.
    if (CursorInHoverZone()) {
        lastActivity_ = GetTickCount64();
        return;
    }

    if (GetTickCount64() - lastActivity_ >= static_cast<ULONGLONG>(kIdleTimeoutMs)) {
        HideWidget();
    }
}

void RunWidget::AddTrayIcon() {
    if (!panel_) return;
    if (!trayIcon_) {
        trayIcon_ = CreateWidgetIcon(AccentFor(g_settings.colorIndex).base);
    }
    if (trayAdded_) return;

    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = panel_;
    data.uID = 1;
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    data.uCallbackMessage = kTrayMessage;
    data.hIcon = trayIcon_;
    data.hIcon = trayIcon_;
    wcscpy_s(data.szTip, TrayTipText());

    if (Shell_NotifyIconW(NIM_ADD, &data)) trayAdded_ = true;
}

void RunWidget::UpdateTrayTip() {
    if (!panel_ || !trayAdded_) return;
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = panel_;
    data.uID = 1;
    data.uFlags = NIF_TIP;
    wcscpy_s(data.szTip, TrayTipText());
    Shell_NotifyIconW(NIM_MODIFY, &data);
}

void RunWidget::RemoveTrayIcon() {
    if (trayAdded_ && panel_) {
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd = panel_;
        data.uID = 1;
        Shell_NotifyIconW(NIM_DELETE, &data);
        trayAdded_ = false;
    }
    if (trayIcon_) {
        DestroyIcon(trayIcon_);
        trayIcon_ = nullptr;
    }
}

void RunWidget::ShowTrayMenu() {
    if (!panel_) return;

    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, kTrayToggle,
                visible_ ? Tr(L"Скрыть виджет", L"Hide widget")
                         : Tr(L"Показать виджет", L"Show widget"));
    AppendMenuW(menu, MF_STRING, kTraySettings,
                Tr(L"Настройки…", L"Settings…"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayExit, Tr(L"Выход", L"Exit"));

    POINT cursor{};
    GetCursorPos(&cursor);
    SetForegroundWindow(panel_);

    const UINT command = TrackPopupMenu(
        menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
        cursor.x, cursor.y, 0, panel_, nullptr);

    DestroyMenu(menu);
    PostMessageW(panel_, WM_NULL, 0, 0);

    switch (command) {
    case kTrayToggle: ToggleVisibility(); break;
    case kTraySettings: ShowWidget(); OpenSettings(); break;
    case kTrayExit: DestroyWindow(panel_); break;
    default: break;
    }
}

void RunWidget::ShowContextMenu() {
    if (!panel_) return;

    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, kMenuSettings, Tr(L"Настройки…", L"Settings…"));
    if (g_settings.tray) {
        AppendMenuW(menu, MF_STRING, kMenuHide, Tr(L"Скрыть в трей", L"Hide to tray"));
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuExit, Tr(L"Выход", L"Exit"));

    POINT cursor{};
    GetCursorPos(&cursor);
    SetForegroundWindow(panel_);

    const UINT command = TrackPopupMenu(
        menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
        cursor.x, cursor.y, 0, panel_, nullptr);

    DestroyMenu(menu);
    PostMessageW(panel_, WM_NULL, 0, 0);

    switch (command) {
    case kMenuSettings: OpenSettings(); break;
    case kMenuHide: HideWidget(); break;
    case kMenuExit: DestroyWindow(panel_); break;
    default: break;
    }
}

void RunWidget::Execute(int index) {
    if (index < kFirstCommand || index >= CommandSettingsRow()) return;
    const int commandIndex = index - kFirstCommand;
    if (commandIndex >= static_cast<int>(g_commands.size())) return;

    const ActiveCommand& command = g_commands[commandIndex];
    runner_.Submit(LaunchRequest{command.command, command.console, command.admin});

    // По ТЗ: команда запускается, виджет мгновенно скрывается (если включён трей).
    if (g_settings.tray) HideWidget();
}

void RunWidget::OpenSettings() {
    if (!panel_) return;

    // Диалог настроек открывается рядом с панелью: баннер на это время
    // закрываем, чтобы он не перекрывал окно настроек.
    SetOpen(false);
    hoverRow_ = -1;
    InvalidateRect(panel_, nullptr, FALSE);

    settingsOpen_ = true;
    Settings draft = g_settings;
    const bool accepted = RunSettingsDialog(instance_, panel_, draft);
    settingsOpen_ = false;
    lastActivity_ = GetTickCount64();

    if (!accepted) {
        // Откат живого предпросмотра цвета, если нажали «Отмена» или закрыли окно.
        ApplyTheme();
        return;
    }

    // Defender: состояние меняется только по реальному результату PowerShell.
    if (draft.defender != g_settings.defender) {
        if (!ApplyDefenderExclusion(g_exeDir, draft.defender)) {
            draft.defender = g_settings.defender;
            const std::wstring text = draft.defender
                ? Tr(L"Не удалось удалить папку из исключений Windows Defender.\n"
                     L"Возможно, запрос прав администратора был отменён.",
                     L"Failed to remove the folder from Windows Defender exclusions.\n"
                     L"The administrator prompt may have been cancelled.")
                : Tr(L"Не удалось добавить папку в исключения Windows Defender.\n"
                     L"Возможно, запрос прав администратора был отменён.",
                     L"Failed to add the folder to Windows Defender exclusions.\n"
                     L"The administrator prompt may have been cancelled.");
            MessageBoxW(nullptr, text.c_str(), kWindowTitle,
                        MB_OK | MB_ICONWARNING);
        }
    }

    if (draft.autostart != g_settings.autostart) {
        SetAutostartValue(draft.autostart);
    }

    if (!SameCustomCommands(draft.customCommands, g_settings.customCommands)) {
        if (!SaveCustomCommands(draft.customCommands)) {
            MessageBoxW(nullptr,
                        Tr(L"Не удалось сохранить файл commands.ini.\n"
                           L"Свои команды будут работать до перезапуска.",
                           L"Failed to save commands.ini.\n"
                           L"Custom commands will work until restart."),
                        kWindowTitle, MB_OK | MB_ICONWARNING);
        }
    }

    g_settings = draft;
    g_settings.hasPosition = true;
    RebuildActiveCommands();

    ApplyTheme();
    ReloadCommands();
    UpdateTrayTip();
    SaveConfig();
    if (!visible_) ShowWidget();
}

// ----------------------------------------------------------------------------
//  Оконные процедуры
// ----------------------------------------------------------------------------
LRESULT CALLBACK RunWidget::PanelProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<RunWidget*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) return self->OnPanelMessage(hwnd, message, wParam, lParam);
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK RunWidget::BannerProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<RunWidget*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) return self->OnBannerMessage(hwnd, message, wParam, lParam);
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT RunWidget::OnPanelMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    // «Разверни виджет» от повторного запуска exe или ярлыка.
    if (g_showMessage != 0 && message == g_showMessage) {
        ShowWidget();
        return 0;
    }
    // Explorer перезапустился — возвращаем иконку в трей.
    if (g_taskbarCreated != 0 && message == g_taskbarCreated) {
        trayAdded_ = false;
        AddTrayIcon();
        return 0;
    }

    switch (message) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE; // никогда не забираем фокус у игры/программы

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            if (settingsOpen_) {
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                return TRUE;
            }
            POINT point{};
            GetCursorPos(&point);
            ScreenToClient(hwnd, &point);
            const int row = HitTestRowEx(point);
            LPCWSTR cursorId = IDC_ARROW;
            if (dragging_ || row == kDragRow) {
                cursorId = IDC_SIZEALL;  // прицел — ручка перетаскивания
            } else if (row >= kFirstCommand) {
                cursorId = IDC_HAND;
            }
            SetCursor(LoadCursorW(nullptr, cursorId));
            return TRUE;
        }
        break;

    case kTrayMessage: {
        // Классические уведомления (без NOTIFYICON_VERSION_4):
        // в lParam приходит сообщение мыши.
        const UINT event = LOWORD(lParam);
        if (event == WM_LBUTTONUP || event == WM_LBUTTONDBLCLK) {
            ToggleVisibility();
        } else if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU) {
            ShowTrayMenu();
        }
        return 0;
    }

    case WM_MOUSEMOVE: {
        // Пока открыт диалог настроек, панель не реагирует на курсор:
        // баннер не выезжает и не перекрывает окно настроек.
        if (settingsOpen_) {
            SetOpen(false);
            return 0;
        }
        if (dragging_) {
            POINT cursor{};
            GetCursorPos(&cursor);
            int x = dragWindowStart_.left + (cursor.x - dragCursorStart_.x);
            int y = dragWindowStart_.top + (cursor.y - dragCursorStart_.y);

            if (std::abs(cursor.x - dragCursorStart_.x) > 2 ||
                std::abs(cursor.y - dragCursorStart_.y) > 2) {
                dragMoved_ = true;
            }

            // Панель можно утащить на любой монитор: ограничиваем только
            // виртуальным рабочим столом, а не рабочим столом одного экрана.
            const int minVisible = Px(10);
            const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
            const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
            const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
            const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
            x = std::clamp(x, vx - layout_.panelW + minVisible,
                           std::max(vx - layout_.panelW + minVisible,
                                    vx + vw - minVisible));
            y = std::clamp(y, vy - layout_.panelH + minVisible,
                           std::max(vy - layout_.panelH + minVisible,
                                    vy + vh - minVisible));

            g_settings.x = x;
            g_settings.y = y;
            g_settings.hasPosition = true;
            layout_.panelX = x;
            layout_.panelY = y;
            lastActivity_ = GetTickCount64();

            SetWindowPos(hwnd, HWND_TOPMOST, x, y,
                         layout_.panelW, layout_.panelH,
                         SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            return 0;
        }

        TrackMouseLeave(hwnd, trackingPanel_);
        lastActivity_ = GetTickCount64();

        POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const bool inCommands = InCommandArea(point);
        int hovered = HitTestRowEx(point);
        const bool overCommand =
            hovered >= kFirstCommand && hovered < CommandSettingsRow();

        // В промежутках между кнопками не сбрасываем подсветку последней.
        if (!overCommand && open_ && inCommands &&
            hoverRow_ >= kFirstCommand && hoverRow_ < CommandSettingsRow()) {
            hovered = hoverRow_;
        }

        if (hovered != hoverRow_) {
            hoverRow_ = hovered;
            InvalidateRect(panel_, nullptr, FALSE);
            if (banner_ && IsWindowVisible(banner_)) {
                InvalidateRect(banner_, nullptr, FALSE);
            }
        }

        // Баннер открывается на кнопках 1–12 и висит, пока курсор в их полосе:
        // при переходе с кнопки на кнопку он больше не пропадает.
        // Прицел, шестерёнка, верх/низ и внешняя рамка его закрывают.
        SetOpen(overCommand || (open_ && inCommands));
        return 0;
    }

    case WM_MOUSELEAVE:
        trackingPanel_ = false;
        lastActivity_ = GetTickCount64();
        if (hoverRow_ != -1) {
            hoverRow_ = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
            if (banner_ && IsWindowVisible(banner_)) {
                InvalidateRect(banner_, nullptr, FALSE);
            }
        }
        if (!CursorInHoverZone()) SetOpen(false);
        return 0;

    case WM_LBUTTONDOWN: {
        if (settingsOpen_) return 0;
        lastActivity_ = GetTickCount64();
        POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int index = HitTestRowEx(point);
        if (index == kDragRow) {
            // По прицелу можно тащить и левой кнопкой — на всякий случай.
            BeginDrag(hwnd);
        } else if (index >= kFirstCommand) {
            pressedRow_ = index;
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        if (settingsOpen_) return 0;
        if (dragging_) {
            if (GetCapture() == hwnd) ReleaseCapture();
            dragging_ = false;
            pressedRow_ = -1;
            // Пересчитываем рабочий стол и DPI уже для того монитора,
            // на котором панель оказалась после перетаскивания.
            RefreshLayout(false, 0);
            InvalidateRect(hwnd, nullptr, FALSE);
            SavePosition();
            lastActivity_ = GetTickCount64();
            return 0;
        }

        const int pressed = pressedRow_;
        pressedRow_ = -1;
        if (GetCapture() == hwnd) ReleaseCapture();

        POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int index = HitTestRowEx(point);
        InvalidateRect(hwnd, nullptr, FALSE);
        lastActivity_ = GetTickCount64();

        if (pressed >= 0 && pressed == index) {
            if (pressed >= kFirstCommand && pressed < CommandSettingsRow()) {
                Execute(pressed);
            } else if (pressed == CommandSettingsRow()) {
                OpenSettings();
            }
        }
        return 0;
    }

    case WM_RBUTTONDOWN: {
        if (settingsOpen_) return 0;
        lastActivity_ = GetTickCount64();
        POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (HitTestRowEx(point) == kDragRow) {
            // Зажатие ПКМ на прицеле — перетаскивание; прицел краснеет.
            BeginDrag(hwnd);
        }
        return 0;
    }

    case WM_RBUTTONUP: {
        if (settingsOpen_) return 0;
        if (dragging_) {
            if (GetCapture() == hwnd) ReleaseCapture();
            dragging_ = false;
            pressedRow_ = -1;
            // Пересчитываем рабочий стол и DPI уже для того монитора,
            // на котором панель оказалась после перетаскивания.
            RefreshLayout(false, 0);
            InvalidateRect(hwnd, nullptr, FALSE);
            SavePosition();
            lastActivity_ = GetTickCount64();
            // На прицеле контекстное меню не открывается никогда — только drag.
            return 0;
        }
        lastActivity_ = GetTickCount64();
        ShowContextMenu();
        return 0;
    }

    case WM_CAPTURECHANGED:
        if (GetCapture() != hwnd) {
            if (dragging_) {
                dragging_ = false;
                RefreshLayout(false, 0);
                SavePosition();
            }
            if (pressedRow_ >= 0) {
                pressedRow_ = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;

    case WM_TIMER:
        if (wParam == kAnimTimer) {
            TickAnimation();
        } else if (wParam == kHoverTimer) {
            OnHoverWatchdog();
        } else if (wParam == kIdleTimer) {
            UpdateIdle();
        }
        return 0;

    case WM_HOTKEY:
        if (wParam == kExitHotkeyId) DestroyWindow(hwnd);
        return 0;

    case WM_CLOSE:
        if (g_settings.tray) {
            HideWidget();
        } else {
            DestroyWindow(hwnd);
        }
        return 0;

    case WM_DPICHANGED:
        RefreshLayout(true, HIWORD(wParam));
        return 0;

    case WM_DISPLAYCHANGE:
        RefreshLayout(false, 0);
        return 0;

    case WM_SETTINGCHANGE:
        if (wParam == SPI_SETWORKAREA) RefreshLayout(false, 0);
        return 0;

    case WM_PAINT:
        PaintPanel(hwnd);
        return 0;

    case WM_ERASEBKGND:
        return 1; // фон полностью закрашивается в WM_PAINT

    case WM_DESTROY:
        KillTimer(hwnd, kAnimTimer);
        KillTimer(hwnd, kHoverTimer);
        KillTimer(hwnd, kIdleTimer);
        UnregisterHotKey(hwnd, kExitHotkeyId);
        RemoveTrayIcon();
        if (banner_ && IsWindow(banner_)) DestroyWindow(banner_);
        banner_ = nullptr;
        panel_ = nullptr;
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT RunWidget::OnBannerMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_MOUSEMOVE:
        TrackMouseLeave(hwnd, trackingBanner_);
        lastActivity_ = GetTickCount64();
        if (hoverRow_ != -1) {
            hoverRow_ = -1;
            InvalidateRect(panel_, nullptr, FALSE);
            InvalidateRect(banner_, nullptr, FALSE);
        }
        if (progress_ > 0.0) SetOpen(true);
        return 0;

    case WM_MOUSELEAVE:
        trackingBanner_ = false;
        if (!CursorInHoverZone()) SetOpen(false);
        return 0;

    case WM_PAINT:
        PaintBanner(hwnd);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_DPICHANGED:
        return 0;

    case WM_DESTROY:
        banner_ = nullptr;
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

// ----------------------------------------------------------------------------
//  Автозапуск и Windows Defender
// ----------------------------------------------------------------------------
constexpr wchar_t kRunKey[]   = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
// Имя значения в реестре не меняем при смене отображаемого названия:
// иначе рядом появится второй автозапуск-дубль.
constexpr wchar_t kRunValue[] = L"Ivan Susanin";

bool WriteRunValue(const std::wstring& value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE,
                        nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    const LSTATUS status = RegSetValueExW(
        key, kRunValue, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(value.c_str()), bytes);
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

void DeleteRunValue() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key) !=
        ERROR_SUCCESS) {
        return;
    }
    RegDeleteValueW(key, kRunValue);
    RegCloseKey(key);
}

void SetAutostartValue(bool enabled) {
    if (!enabled) {
        DeleteRunValue();
        return;
    }
    const std::wstring exe = ExePath();
    if (!exe.empty()) WriteRunValue(L"\"" + exe + L"\"");
}

// Запускает PowerShell с повышением прав и ждёт завершения.
bool RunElevatedPowerShell(const std::wstring& script) {
    std::wstring parameters =
        L"-NoProfile -NonInteractive -WindowStyle Hidden -Command \"" + script + L"\"";

    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS;
    info.lpVerb = L"runas";
    info.lpFile = L"powershell.exe";
    info.lpParameters = parameters.c_str();
    info.nShow = SW_HIDE;

    if (!ShellExecuteExW(&info)) return false;
    if (!info.hProcess) return false;

    const DWORD wait = WaitForSingleObject(info.hProcess, 120000);
    DWORD code = 1;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    return wait == WAIT_OBJECT_0 && code == 0;
}

bool ApplyDefenderExclusion(const std::wstring& dir, bool enable) {
    std::wstring path = dir;
    while (path.size() > 3 && (path.back() == L'\\' || path.back() == L'/')) {
        path.pop_back();
    }
    if (path.empty()) return false;

    // В PowerShell одинарная кавычка экранируется удвоением.
    std::wstring escaped;
    escaped.reserve(path.size());
    for (wchar_t ch : path) {
        if (ch == L'\'') escaped += L'\'';
        escaped += ch;
    }

    const std::wstring script =
        (enable ? L"Add-MpPreference -ExclusionPath '" : L"Remove-MpPreference -ExclusionPath '") +
        escaped + L"'";
    return RunElevatedPowerShell(script);
}

// ----------------------------------------------------------------------------
//  Окно настроек
// ----------------------------------------------------------------------------
constexpr int kIdColor      = 2001;
constexpr int kIdAutostart  = 2002;
constexpr int kIdTray       = 2003;
constexpr int kIdDefender   = 2004;
constexpr int kIdSave       = 2005;
constexpr int kIdCancel     = 2006;
constexpr int kIdAbout      = 2008;
constexpr int kIdTab        = 2010;
constexpr int kIdLimitEdit  = 2011;
constexpr int kIdLimitSpin  = 2012;
constexpr int kIdCustomLabelEdit   = 2013;
constexpr int kIdCustomCommandEdit = 2014;
constexpr int kIdAddCustom  = 2015;
constexpr int kIdLanguage   = 2016;

constexpr wchar_t kCmdListClass[] = L"IvanSusanin.CommandList";

void RunAboutDialog(HINSTANCE instance, HWND owner);

struct CmdListItem {
    std::wstring title;
    std::wstring subtitle;
    std::wstring tooltip;
    std::wstring token;
    int customId = 0;
    bool custom = false;
};

struct SettingsUi {
    HWND window = nullptr;
    HWND heading = nullptr;
    HWND about = nullptr;
    HWND tab = nullptr;

    // Вкладка «Основные».
    HWND languageLabel = nullptr;
    HWND languageCombo = nullptr;
    HWND colorLabel = nullptr;
    HWND combo = nullptr;
    HWND autostart = nullptr;
    HWND tray = nullptr;
    HWND defender = nullptr;
    HWND hint = nullptr;

    // Вкладка «Команды».
    HWND cmdHint = nullptr;
    HWND cmdList = nullptr;
    HWND cmdTip = nullptr;
    HWND countLabel = nullptr;
    HWND limitLabel = nullptr;
    HWND limitEdit = nullptr;
    HWND limitSpin = nullptr;
    HWND customLabelStatic = nullptr;
    HWND customLabelEdit = nullptr;
    HWND customCommandEdit = nullptr;
    HWND addCustom = nullptr;
    HWND cmdNote = nullptr;
    std::vector<CmdListItem> cmdItems;
    std::vector<bool> cmdChecked;
    std::vector<int> cmdToolIds;
    std::vector<std::wstring> cmdToolTexts;
    int cmdScrollY = 0;
    int cmdHover = -1;
    int cmdHoverDelete = -1;
    int cmdFocus = -1;
    bool cmdTracking = false;
    bool countOverLimit = false;
    bool loading = false;
    int activeTab = 0;

    // Нижняя полоса.
    HWND save = nullptr;
    HWND cancel = nullptr;
    HFONT font = nullptr;
    HFONT headingFont = nullptr;
    UINT dpi = 96;
    Settings* settings = nullptr;
    bool accepted = false;
};

SettingsUi g_settingsUi;

int SettingsScale(int value) {
    return MulDiv(value, static_cast<int>(g_settingsUi.dpi), 96);
}

int CommandListRowHeight() { return SettingsScale(40); }

int CheckedCommandCount() {
    int count = 0;
    for (bool checked : g_settingsUi.cmdChecked) {
        if (checked) ++count;
    }
    return count;
}

// Ввод в поле лимита всегда приводим к диапазону 1…30 (пусто/ноль → 1).
int CurrentLimitFromUi() {
    wchar_t buffer[32] = {};
    if (g_settingsUi.limitEdit) GetWindowTextW(g_settingsUi.limitEdit, buffer, 32);
    const long parsed = wcstol(buffer, nullptr, 10);
    return static_cast<int>(
        std::clamp<long>(parsed, kCommandLimitMin, kCommandLimitMax));
}

void UpdateCommandCountLabel() {
    if (!g_settingsUi.countLabel) return;
    const int total = static_cast<int>(g_settingsUi.cmdItems.size());
    const int checked = CheckedCommandCount();
    const int limit = CurrentLimitFromUi();
    std::wstring text;
    if (EnglishUi()) {
        text = L"Checked: " + std::to_wstring(checked) +
               L" of " + std::to_wstring(total) +
               L" · limit: " + std::to_wstring(limit);
    } else {
        text = L"Отмечено: " + std::to_wstring(checked) +
               L" из " + std::to_wstring(total) +
               L" · лимит: " + std::to_wstring(limit);
    }
    g_settingsUi.countOverLimit = checked > limit;
    if (g_settingsUi.countOverLimit) {
        text += Tr(L" — лишние снимутся при сохранении",
                   L" — extra will be unchecked on save");
    }
    SetWindowTextW(g_settingsUi.countLabel, text.c_str());
    InvalidateRect(g_settingsUi.countLabel, nullptr, TRUE);
}

void WriteLimitToUi(int limit) {
    limit = std::clamp(limit, kCommandLimitMin, kCommandLimitMax);
    if (g_settingsUi.limitEdit) {
        wchar_t buffer[16] = {};
        wsprintfW(buffer, L"%d", limit);
        SetWindowTextW(g_settingsUi.limitEdit, buffer);
    }
    if (g_settingsUi.limitSpin) {
        SendMessageW(g_settingsUi.limitSpin, UDM_SETPOS32, 0, limit);
    }
}

RECT CommandListDeleteRect(int index) {
    const int rowH = CommandListRowHeight();
    const int top = index * rowH - g_settingsUi.cmdScrollY;
    RECT listClient{};
    if (g_settingsUi.cmdList) GetClientRect(g_settingsUi.cmdList, &listClient);
    const int size = SettingsScale(24);
    RECT rect{};
    rect.right = listClient.right - SettingsScale(8);
    rect.left = rect.right - size;
    rect.top = top + (rowH - size) / 2;
    rect.bottom = rect.top + size;
    return rect;
}

void UpdateCommandListScroll() {
    HWND list = g_settingsUi.cmdList;
    if (!list) return;
    RECT client{};
    GetClientRect(list, &client);
    const int clientH = std::max(0, static_cast<int>(client.bottom - client.top));
    const int totalH =
        static_cast<int>(g_settingsUi.cmdItems.size()) * CommandListRowHeight();
    const int maxScroll = std::max(0, totalH - clientH);
    g_settingsUi.cmdScrollY = std::clamp(g_settingsUi.cmdScrollY, 0, maxScroll);

    SCROLLINFO info{};
    info.cbSize = sizeof(info);
    info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    info.nMin = 0;
    info.nMax = totalH;
    info.nPage = static_cast<UINT>(clientH);
    info.nPos = g_settingsUi.cmdScrollY;
    SetScrollInfo(list, SB_VERT, &info, TRUE);
}

// Подсказки к строкам списка: по одному инструменту на видимую строку.
void RefreshCommandListTooltips() {
    HWND tip = g_settingsUi.cmdTip;
    HWND list = g_settingsUi.cmdList;
    if (!tip || !list) return;

    for (int id : g_settingsUi.cmdToolIds) {
        TOOLINFOW info{};
        info.cbSize = sizeof(info);
        info.hwnd = list;
        info.uId = static_cast<UINT_PTR>(id);
        SendMessageW(tip, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&info));
    }
    g_settingsUi.cmdToolIds.clear();
    g_settingsUi.cmdToolTexts.assign(g_settingsUi.cmdItems.size(), std::wstring());

    RECT client{};
    GetClientRect(list, &client);
    const int rowH = CommandListRowHeight();
    for (size_t index = 0; index < g_settingsUi.cmdItems.size(); ++index) {
        const int top = static_cast<int>(index) * rowH - g_settingsUi.cmdScrollY;
        if (top + rowH <= 0 || top >= client.bottom) continue;

        std::wstring& text = g_settingsUi.cmdToolTexts[index];
        text = g_settingsUi.cmdItems[index].tooltip;

        TOOLINFOW info{};
        info.cbSize = sizeof(info);
        info.uFlags = TTF_SUBCLASS;
        info.hwnd = list;
        info.uId = static_cast<UINT_PTR>(index + 1);
        info.rect.left = 0;
        info.rect.top = top;
        info.rect.right = client.right;
        info.rect.bottom = top + rowH;
        info.lpszText = text.data();
        SendMessageW(tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
        g_settingsUi.cmdToolIds.push_back(static_cast<int>(index + 1));
    }
}

void ScrollCommandListTo(int position) {
    g_settingsUi.cmdScrollY = position;
    UpdateCommandListScroll();
    g_settingsUi.cmdHover = -1;
    g_settingsUi.cmdHoverDelete = -1;
    RefreshCommandListTooltips();
    if (g_settingsUi.cmdList) InvalidateRect(g_settingsUi.cmdList, nullptr, FALSE);
}

void RemoveCustomCommandByIndex(int index) {
    Settings* settings = g_settingsUi.settings;
    if (!settings || index < 0 ||
        index >= static_cast<int>(g_settingsUi.cmdItems.size())) {
        return;
    }
    const CmdListItem& item = g_settingsUi.cmdItems[index];
    if (!item.custom) return;

    const int customId = item.customId;
    auto& customs = settings->customCommands;
    customs.erase(std::remove_if(customs.begin(), customs.end(),
                                 [customId](const CustomCommand& custom) {
                                     return custom.id == customId;
                                 }),
                  customs.end());

    g_settingsUi.cmdItems.erase(g_settingsUi.cmdItems.begin() + index);
    if (g_settingsUi.cmdChecked.size() > static_cast<size_t>(index)) {
        g_settingsUi.cmdChecked.erase(g_settingsUi.cmdChecked.begin() + index);
    }
    if (g_settingsUi.cmdFocus >= static_cast<int>(g_settingsUi.cmdItems.size())) {
        g_settingsUi.cmdFocus = static_cast<int>(g_settingsUi.cmdItems.size()) - 1;
    }
    g_settingsUi.cmdHover = -1;
    g_settingsUi.cmdHoverDelete = -1;
    UpdateCommandListScroll();
    RefreshCommandListTooltips();
    UpdateCommandCountLabel();
    if (g_settingsUi.cmdList) InvalidateRect(g_settingsUi.cmdList, nullptr, TRUE);
}

void PaintCommandList(HWND hwnd) {
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(hwnd, &paint);
    if (!dc) return;

    RECT client{};
    GetClientRect(hwnd, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    BackBuffer buffer(dc, width, height);
    HDC target = buffer.ok() ? buffer.dc() : dc;

    if (width > 0 && height > 0) {
        FillSolid(target, client, GetSysColorBrush(COLOR_WINDOW));
        HFONT face = g_settingsUi.font
            ? g_settingsUi.font
            : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        HGDIOBJ oldFont = SelectObject(target, face);
        SetBkMode(target, TRANSPARENT);

        const int rowH = CommandListRowHeight();
        const bool focused = GetFocus() == hwnd;
        HBRUSH hoverBrush = CreateSolidBrush(RGB(229, 241, 251));
        HBRUSH sepBrush = CreateSolidBrush(RGB(232, 232, 232));
        HBRUSH deleteBrush = CreateSolidBrush(RGB(206, 44, 44));
        const int boxSize = SettingsScale(16);
        const int boxX = SettingsScale(12);

        for (size_t index = 0; index < g_settingsUi.cmdItems.size(); ++index) {
            const int top = static_cast<int>(index) * rowH - g_settingsUi.cmdScrollY;
            if (top + rowH <= 0 || top >= height) continue;
            const CmdListItem& item = g_settingsUi.cmdItems[index];
            const bool checked = index < g_settingsUi.cmdChecked.size() &&
                                 g_settingsUi.cmdChecked[index];
            const bool hovered = static_cast<int>(index) == g_settingsUi.cmdHover;
            const bool focusRow = focused && static_cast<int>(index) == g_settingsUi.cmdFocus;

            RECT row{0, top, client.right, top + rowH};
            if (hovered || focusRow) FillSolid(target, row, hoverBrush);

            RECT separator{boxX, row.bottom - 1, client.right - SettingsScale(4), row.bottom};
            FillSolid(target, separator, sepBrush);

            // Флажок.
            const int boxY = top + (rowH - boxSize) / 2;
            RECT box{boxX, boxY, boxX + boxSize, boxY + boxSize};
            if (checked) {
                FillSolid(target, box, GetSysColorBrush(COLOR_HIGHLIGHT));
                HPEN pen = CreatePen(PS_SOLID, std::max(1, SettingsScale(2)),
                                     RGB(255, 255, 255));
                HGDIOBJ oldPen = SelectObject(target, pen);
                const int x1 = box.left + boxSize * 3 / 16;
                const int y1 = box.top + boxSize * 8 / 16;
                const int x2 = box.left + boxSize * 7 / 16;
                const int y2 = box.top + boxSize * 12 / 16;
                const int x3 = box.left + boxSize * 13 / 16;
                const int y3 = box.top + boxSize * 4 / 16;
                MoveToEx(target, x1, y1, nullptr);
                LineTo(target, x2, y2);
                LineTo(target, x3, y3);
                SelectObject(target, oldPen);
                DeleteObject(pen);
            } else {
                FrameRect(target, &box, GetSysColorBrush(COLOR_GRAYTEXT));
            }

            // Заголовок и команда.
            const int textLeft = boxX + boxSize + SettingsScale(10);
            const int deleteZone = item.custom ? SettingsScale(32) : 0;
            const int textRight = client.right - SettingsScale(8) - deleteZone;
            RECT titleRect{textLeft, top + SettingsScale(2), textRight,
                           top + SettingsScale(19)};
            SetTextColor(target, GetSysColor(COLOR_WINDOWTEXT));
            DrawTextW(target, item.title.c_str(), -1, &titleRect,
                      DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            RECT subRect{textLeft, top + SettingsScale(19), textRight,
                         top + rowH - SettingsScale(2)};
            SetTextColor(target, GetSysColor(COLOR_GRAYTEXT));
            DrawTextW(target, item.subtitle.c_str(), -1, &subRect,
                      DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

            // Крестик удаления своей команды.
            if (item.custom) {
                const RECT del = CommandListDeleteRect(static_cast<int>(index));
                const bool delHover = static_cast<int>(index) == g_settingsUi.cmdHoverDelete;
                if (delHover) FillSolid(target, del, deleteBrush);
                const int cx = (del.left + del.right) / 2;
                const int cy = (del.top + del.bottom) / 2;
                const int d = SettingsScale(5);
                HPEN pen = CreatePen(PS_SOLID, std::max(1, SettingsScale(2)),
                                     delHover ? RGB(255, 255, 255)
                                              : GetSysColor(COLOR_GRAYTEXT));
                HGDIOBJ oldPen = SelectObject(target, pen);
                MoveToEx(target, cx - d, cy - d, nullptr);
                LineTo(target, cx + d, cy + d);
                MoveToEx(target, cx + d, cy - d, nullptr);
                LineTo(target, cx - d, cy + d);
                SelectObject(target, oldPen);
                DeleteObject(pen);
            }
        }

        DeleteObject(deleteBrush);
        DeleteObject(sepBrush);
        DeleteObject(hoverBrush);
        SelectObject(target, oldFont);
    }

    if (buffer.ok()) buffer.Blit(dc);
    EndPaint(hwnd, &paint);
}

LRESULT CALLBACK CommandListProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        PaintCommandList(hwnd);
        return 0;

    case WM_SIZE:
        UpdateCommandListScroll();
        RefreshCommandListTooltips();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_GETDLGCODE:
        return DLGC_WANTARROWS | DLGC_WANTCHARS;

    case WM_VSCROLL: {
        SCROLLINFO info{};
        info.cbSize = sizeof(info);
        info.fMask = SIF_ALL;
        GetScrollInfo(hwnd, SB_VERT, &info);
        int position = g_settingsUi.cmdScrollY;
        switch (LOWORD(wParam)) {
        case SB_LINEUP: position -= CommandListRowHeight(); break;
        case SB_LINEDOWN: position += CommandListRowHeight(); break;
        case SB_PAGEUP: position -= static_cast<int>(info.nPage); break;
        case SB_PAGEDOWN: position += static_cast<int>(info.nPage); break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: position = static_cast<int>(info.nTrackPos); break;
        case SB_TOP: position = 0; break;
        case SB_BOTTOM: position = static_cast<int>(info.nMax); break;
        default: return 0;
        }
        ScrollCommandListTo(position);
        return 0;
    }

    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        int steps = delta / WHEEL_DELTA;
        if (steps == 0 && delta != 0) steps = delta > 0 ? 1 : -1;
        ScrollCommandListTo(g_settingsUi.cmdScrollY -
                            steps * CommandListRowHeight() * 3);
        return 0;
    }

    case WM_MOUSEMOVE: {
        if (!g_settingsUi.cmdTracking) {
            TRACKMOUSEEVENT track{};
            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = hwnd;
            TrackMouseEvent(&track);
            g_settingsUi.cmdTracking = true;
        }
        RECT client{};
        GetClientRect(hwnd, &client);
        const int x = GET_X_LPARAM(lParam);
        const int y = GET_Y_LPARAM(lParam);
        int hover = -1;
        int hoverDelete = -1;
        if (x >= 0 && x < client.right) {
            const int row = (y + g_settingsUi.cmdScrollY) / CommandListRowHeight();
            if (row >= 0 && row < static_cast<int>(g_settingsUi.cmdItems.size())) {
                hover = row;
                if (g_settingsUi.cmdItems[row].custom) {
                    const RECT del = CommandListDeleteRect(row);
                    POINT point{x, y};
                    if (PtInRect(&del, point)) hoverDelete = row;
                }
            }
        }
        if (hover != g_settingsUi.cmdHover ||
            hoverDelete != g_settingsUi.cmdHoverDelete) {
            g_settingsUi.cmdHover = hover;
            g_settingsUi.cmdHoverDelete = hoverDelete;
            if (hover >= 0) g_settingsUi.cmdFocus = hover;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        g_settingsUi.cmdTracking = false;
        if (g_settingsUi.cmdHover != -1 || g_settingsUi.cmdHoverDelete != -1) {
            g_settingsUi.cmdHover = -1;
            g_settingsUi.cmdHoverDelete = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN: {
        SetFocus(hwnd);
        RECT client{};
        GetClientRect(hwnd, &client);
        const int x = GET_X_LPARAM(lParam);
        const int y = GET_Y_LPARAM(lParam);
        const int row = (y + g_settingsUi.cmdScrollY) / CommandListRowHeight();
        if (x < 0 || x >= client.right || row < 0 ||
            row >= static_cast<int>(g_settingsUi.cmdItems.size())) {
            return 0;
        }
        g_settingsUi.cmdFocus = row;
        const CmdListItem& item = g_settingsUi.cmdItems[row];
        if (item.custom) {
            const RECT del = CommandListDeleteRect(row);
            POINT point{x, y};
            if (PtInRect(&del, point)) {
                RemoveCustomCommandByIndex(row);
                return 0;
            }
        }
        if (row < static_cast<int>(g_settingsUi.cmdChecked.size())) {
            g_settingsUi.cmdChecked[row] = !g_settingsUi.cmdChecked[row];
            UpdateCommandCountLabel();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_KEYDOWN: {
        const int count = static_cast<int>(g_settingsUi.cmdItems.size());
        if (count <= 0) return 0;
        int focus = g_settingsUi.cmdFocus;
        if (focus < 0 || focus >= count) focus = 0;
        RECT client{};
        GetClientRect(hwnd, &client);
        const int rowH = CommandListRowHeight();
        const int clientH = std::max(1, static_cast<int>(client.bottom - client.top));
        const int page = std::max(1, clientH / rowH);

        switch (wParam) {
        case VK_UP: focus = std::max(0, focus - 1); break;
        case VK_DOWN: focus = std::min(count - 1, focus + 1); break;
        case VK_PRIOR: focus = std::max(0, focus - page); break;
        case VK_NEXT: focus = std::min(count - 1, focus + page); break;
        case VK_HOME: focus = 0; break;
        case VK_END: focus = count - 1; break;
        case VK_SPACE:
            if (g_settingsUi.cmdFocus >= 0 && g_settingsUi.cmdFocus < count &&
                g_settingsUi.cmdFocus < static_cast<int>(g_settingsUi.cmdChecked.size())) {
                g_settingsUi.cmdChecked[g_settingsUi.cmdFocus] =
                    !g_settingsUi.cmdChecked[g_settingsUi.cmdFocus];
                UpdateCommandCountLabel();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, message, wParam, lParam);
        }

        g_settingsUi.cmdFocus = focus;
        int scroll = g_settingsUi.cmdScrollY;
        const int top = focus * rowH;
        if (top < scroll) scroll = top;
        else if (top + rowH > scroll + clientH) scroll = top + rowH - clientH;
        ScrollCommandListTo(scroll);
        return 0;
    }

    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void BuildCommandItemsFromSettings() {
    Settings* settings = g_settingsUi.settings;
    g_settingsUi.cmdItems.clear();
    g_settingsUi.cmdChecked.clear();
    if (settings) {
        for (int i = 0; i < kCatalogCount; ++i) {
            const CatalogCommand& catalog = kCatalog[i];
            CmdListItem item;
            item.title = CatalogTitle(catalog);
            item.subtitle = catalog.command;
            item.tooltip = std::wstring(CatalogDescription(catalog)) +
                           Tr(L"\nКоманда: ", L"\nCommand: ") + catalog.command;
            item.token = catalog.id;
            bool checked = false;
            for (const std::wstring& token : settings->selectedCommands) {
                if (token == item.token) { checked = true; break; }
            }
            g_settingsUi.cmdItems.push_back(std::move(item));
            g_settingsUi.cmdChecked.push_back(checked);
        }
        for (const CustomCommand& custom : settings->customCommands) {
            CmdListItem item;
            item.title = custom.label;
            item.subtitle = custom.command;
            item.tooltip = std::wstring(Tr(L"Своя команда: ", L"Custom command: ")) +
                           custom.label +
                           Tr(L"\nКоманда: ", L"\nCommand: ") + custom.command;
            item.token = L"custom." + std::to_wstring(custom.id);
            item.customId = custom.id;
            item.custom = true;
            bool checked = false;
            for (const std::wstring& token : settings->selectedCommands) {
                if (token == item.token) { checked = true; break; }
            }
            g_settingsUi.cmdItems.push_back(std::move(item));
            g_settingsUi.cmdChecked.push_back(checked);
        }
    }
    g_settingsUi.cmdScrollY = 0;
    g_settingsUi.cmdHover = -1;
    g_settingsUi.cmdHoverDelete = -1;
    g_settingsUi.cmdFocus = -1;
    UpdateCommandListScroll();
    RefreshCommandListTooltips();
    UpdateCommandCountLabel();
    if (g_settingsUi.cmdList) InvalidateRect(g_settingsUi.cmdList, nullptr, TRUE);
}

void AddCustomCommandFromUi() {
    Settings* settings = g_settingsUi.settings;
    if (!settings || !g_settingsUi.window) return;

    wchar_t labelBuffer[256] = {};
    wchar_t commandBuffer[2048] = {};
    GetWindowTextW(g_settingsUi.customLabelEdit, labelBuffer, 256);
    GetWindowTextW(g_settingsUi.customCommandEdit, commandBuffer, 2048);
    const std::wstring label = TrimText(labelBuffer);
    const std::wstring command = TrimText(commandBuffer);
    if (label.empty() || command.empty()) {
        MessageBoxW(g_settingsUi.window,
                    label.empty()
                        ? Tr(L"Введите название своей команды.",
                             L"Enter a name for your custom command.")
                        : Tr(L"Введите команду для своей кнопки.",
                             L"Enter the command for your custom button."),
                    kWindowTitle, MB_OK | MB_ICONINFORMATION);
        SetFocus(label.empty() ? g_settingsUi.customLabelEdit
                               : g_settingsUi.customCommandEdit);
        return;
    }

    int maxId = 0;
    for (const CustomCommand& custom : settings->customCommands) {
        maxId = std::max(maxId, custom.id);
    }
    CustomCommand custom;
    custom.id = maxId + 1;
    custom.label = label;
    custom.command = command;
    settings->customCommands.push_back(custom);

    CmdListItem item;
    item.title = label;
    item.subtitle = command;
    item.tooltip = std::wstring(Tr(L"Своя команда: ", L"Custom command: ")) +
                   label + Tr(L"\nКоманда: ", L"\nCommand: ") + command;
    item.token = L"custom." + std::to_wstring(custom.id);
    item.customId = custom.id;
    item.custom = true;
    g_settingsUi.cmdItems.push_back(std::move(item));
    g_settingsUi.cmdChecked.push_back(true); // новая команда сразу отмечена
    g_settingsUi.cmdFocus = static_cast<int>(g_settingsUi.cmdItems.size()) - 1;
    g_settingsUi.cmdHover = -1;
    g_settingsUi.cmdHoverDelete = -1;

    SetWindowTextW(g_settingsUi.customLabelEdit, L"");
    SetWindowTextW(g_settingsUi.customCommandEdit, L"");

    RECT client{};
    if (g_settingsUi.cmdList) GetClientRect(g_settingsUi.cmdList, &client);
    const int totalH =
        static_cast<int>(g_settingsUi.cmdItems.size()) * CommandListRowHeight();
    g_settingsUi.cmdScrollY =
        std::max(0, totalH - static_cast<int>(client.bottom - client.top));
    UpdateCommandListScroll();
    RefreshCommandListTooltips();
    UpdateCommandCountLabel();
    if (g_settingsUi.cmdList) InvalidateRect(g_settingsUi.cmdList, nullptr, TRUE);
    SetFocus(g_settingsUi.customLabelEdit);
}

void DestroySettingsFonts() {
    const HFONT stock = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    if (g_settingsUi.headingFont && g_settingsUi.headingFont != g_settingsUi.font &&
        g_settingsUi.headingFont != stock) {
        DeleteObject(g_settingsUi.headingFont);
    }
    g_settingsUi.headingFont = nullptr;
    if (g_settingsUi.font && g_settingsUi.font != stock) {
        DeleteObject(g_settingsUi.font);
    }
    g_settingsUi.font = nullptr;
}

void CreateSettingsFonts() {
    DestroySettingsFonts();

    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, metrics.cbSize, &metrics, 0)) {
        LOGFONTW font = metrics.lfMessageFont;
        font.lfHeight = MulDiv(font.lfHeight, static_cast<int>(g_settingsUi.dpi), 96);
        g_settingsUi.font = CreateFontIndirectW(&font);
    }
    if (!g_settingsUi.font) {
        g_settingsUi.font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    }

    LOGFONTW heading{};
    heading.lfHeight = -SettingsScale(17);
    heading.lfWeight = FW_BOLD;
    heading.lfCharSet = DEFAULT_CHARSET;
    heading.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(heading.lfFaceName, L"Segoe UI");
    g_settingsUi.headingFont = CreateFontIndirectW(&heading);
    if (!g_settingsUi.headingFont) g_settingsUi.headingFont = g_settingsUi.font;
}

void ApplySettingsFonts() {
    const HWND controls[] = {
        g_settingsUi.heading, g_settingsUi.about, g_settingsUi.tab,
        g_settingsUi.languageLabel, g_settingsUi.languageCombo,
        g_settingsUi.colorLabel, g_settingsUi.combo, g_settingsUi.autostart,
        g_settingsUi.tray, g_settingsUi.defender, g_settingsUi.hint,
        g_settingsUi.cmdHint, g_settingsUi.cmdList, g_settingsUi.countLabel,
        g_settingsUi.limitLabel, g_settingsUi.limitEdit, g_settingsUi.limitSpin,
        g_settingsUi.customLabelStatic, g_settingsUi.customLabelEdit,
        g_settingsUi.customCommandEdit, g_settingsUi.addCustom, g_settingsUi.cmdNote,
        g_settingsUi.save, g_settingsUi.cancel
    };
    for (HWND control : controls) {
        if (!control) continue;
        SendMessageW(control, WM_SETFONT,
                     reinterpret_cast<WPARAM>(
                         control == g_settingsUi.heading ? g_settingsUi.headingFont
                                                         : g_settingsUi.font),
                     TRUE);
    }
}

void ShowSettingsPage() {
    const bool basic = g_settingsUi.activeTab == 0;
    const HWND basicControls[] = {
        g_settingsUi.languageLabel, g_settingsUi.languageCombo,
        g_settingsUi.colorLabel, g_settingsUi.combo, g_settingsUi.autostart,
        g_settingsUi.tray, g_settingsUi.defender, g_settingsUi.hint
    };
    for (HWND control : basicControls) {
        if (control) ShowWindow(control, basic ? SW_SHOW : SW_HIDE);
    }
    const HWND commandControls[] = {
        g_settingsUi.cmdHint, g_settingsUi.cmdList, g_settingsUi.countLabel,
        g_settingsUi.limitLabel, g_settingsUi.limitEdit, g_settingsUi.limitSpin,
        g_settingsUi.customLabelStatic, g_settingsUi.customLabelEdit,
        g_settingsUi.customCommandEdit, g_settingsUi.addCustom, g_settingsUi.cmdNote
    };
    for (HWND control : commandControls) {
        if (control) ShowWindow(control, basic ? SW_HIDE : SW_SHOW);
    }
}

void LayoutSettings(HWND window) {
    if (!g_settingsUi.tab) return;
    RECT client{};
    GetClientRect(window, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;

    const int margin = SettingsScale(20);
    const int footerHeight = SettingsScale(32);
    const int aboutWidth = SettingsScale(112);
    const int aboutX = width - margin - aboutWidth;
    const int headingY = SettingsScale(16);

    MoveWindow(g_settingsUi.heading, margin, headingY,
               std::max(SettingsScale(120), aboutX - margin - SettingsScale(8)),
               SettingsScale(26), TRUE);
    MoveWindow(g_settingsUi.about, aboutX, SettingsScale(12), aboutWidth,
               SettingsScale(28), TRUE);

    const int footerY = height - margin - footerHeight;
    const int tabY = SettingsScale(52);
    const int tabHeight = std::max(SettingsScale(140),
                                   footerY - SettingsScale(12) - tabY);
    MoveWindow(g_settingsUi.tab, margin, tabY, width - 2 * margin,
               tabHeight, TRUE);

    RECT page{margin, tabY, width - margin, tabY + tabHeight};
    {
        RECT rc{};
        GetClientRect(g_settingsUi.tab, &rc);
        TabCtrl_AdjustRect(g_settingsUi.tab, FALSE, &rc);
        MapWindowPoints(g_settingsUi.tab, window, reinterpret_cast<POINT*>(&rc), 2);
        page = rc;
    }

    const int pad = SettingsScale(14);
    const int px = page.left + pad;
    const int pw = std::max(SettingsScale(120),
                            static_cast<int>(page.right - page.left) - 2 * pad);

    // --- Вкладка «Основные» ---
    int y = page.top + SettingsScale(10);
    MoveWindow(g_settingsUi.languageLabel, px, y, pw, SettingsScale(18), TRUE);
    y += SettingsScale(22);
    // Высота CBS_DROPDOWNLIST включает и раскрытый список (2 языка).
    MoveWindow(g_settingsUi.languageCombo, px, y, pw,
               SettingsScale(26 + 2 * 22), TRUE);
    y += SettingsScale(26 + 14);
    MoveWindow(g_settingsUi.colorLabel, px, y, pw, SettingsScale(18), TRUE);
    y += SettingsScale(22);
    // Высота CBS_DROPDOWNLIST включает и раскрытый список.
    MoveWindow(g_settingsUi.combo, px, y, pw,
               SettingsScale(26 + kColorCount * 22), TRUE);
    y += SettingsScale(26 + 18);
    const int checkHeight = SettingsScale(24);
    MoveWindow(g_settingsUi.autostart, px, y, pw, checkHeight, TRUE);
    y += SettingsScale(34);
    MoveWindow(g_settingsUi.tray, px, y, pw, checkHeight, TRUE);
    y += SettingsScale(34);
    MoveWindow(g_settingsUi.defender, px, y, pw, checkHeight, TRUE);
    y += SettingsScale(40);
    const int hintHeight = std::max(SettingsScale(60),
                                    static_cast<int>(page.bottom) - y - SettingsScale(10));
    MoveWindow(g_settingsUi.hint, px, y, pw, hintHeight, TRUE);

    // --- Вкладка «Команды» ---
    y = page.top + SettingsScale(10);
    MoveWindow(g_settingsUi.cmdHint, px, y, pw, SettingsScale(18), TRUE);
    y += SettingsScale(18 + 6);

    const int bottom = page.bottom - SettingsScale(10);
    const int noteHeight = SettingsScale(16);
    const int addHeight = SettingsScale(24);
    const int limitHeight = SettingsScale(24);
    const int countHeight = SettingsScale(18);
    const int noteY = bottom - noteHeight;
    const int addY = noteY - SettingsScale(6) - addHeight;
    const int limitY = addY - SettingsScale(12) - limitHeight;
    const int countY = limitY - SettingsScale(8) - countHeight;
    const int listY = y;
    const int listHeight = std::max(SettingsScale(70), countY - SettingsScale(6) - listY);

    MoveWindow(g_settingsUi.cmdList, px, listY, pw, listHeight, TRUE);
    MoveWindow(g_settingsUi.countLabel, px, countY, pw, countHeight, TRUE);

    const int limitLabelWidth = std::min(pw - SettingsScale(130), SettingsScale(245));
    const int limitEditWidth = SettingsScale(48);
    const int limitSpinWidth = SettingsScale(18);
    MoveWindow(g_settingsUi.limitLabel, px, limitY,
               std::max(SettingsScale(80), limitLabelWidth), limitHeight, TRUE);
    MoveWindow(g_settingsUi.limitEdit, px + limitLabelWidth + SettingsScale(6), limitY,
               limitEditWidth, limitHeight, TRUE);
    MoveWindow(g_settingsUi.limitSpin,
               px + limitLabelWidth + SettingsScale(6) + limitEditWidth, limitY,
               limitSpinWidth, limitHeight, TRUE);

    const int addLabelWidth = SettingsScale(92);
    const int addEditWidth = SettingsScale(120);
    const int addButtonWidth = SettingsScale(88);
    MoveWindow(g_settingsUi.customLabelStatic, px, addY, addLabelWidth, addHeight, TRUE);
    const int labelEditX = px + addLabelWidth + SettingsScale(4);
    MoveWindow(g_settingsUi.customLabelEdit, labelEditX, addY, addEditWidth,
               addHeight, TRUE);
    const int commandEditX = labelEditX + addEditWidth + SettingsScale(6);
    const int buttonX = px + pw - addButtonWidth;
    const int commandEditWidth = std::max(SettingsScale(60),
                                          buttonX - SettingsScale(6) - commandEditX);
    MoveWindow(g_settingsUi.customCommandEdit, commandEditX, addY, commandEditWidth,
               addHeight, TRUE);
    MoveWindow(g_settingsUi.addCustom, buttonX, addY, addButtonWidth, addHeight, TRUE);
    MoveWindow(g_settingsUi.cmdNote, px, noteY, pw, noteHeight, TRUE);

    const int saveWidth = SettingsScale(120);
    const int cancelWidth = SettingsScale(104);
    MoveWindow(g_settingsUi.save,
               width - margin - cancelWidth - SettingsScale(8) - saveWidth,
               footerY, saveWidth, footerHeight, TRUE);
    MoveWindow(g_settingsUi.cancel, width - margin - cancelWidth, footerY,
               cancelWidth, footerHeight, TRUE);

    if (g_settingsUi.cmdTip) {
        SendMessageW(g_settingsUi.cmdTip, TTM_SETMAXTIPWIDTH, 0, SettingsScale(460));
    }
    UpdateCommandListScroll();
    RefreshCommandListTooltips();
    ShowSettingsPage();
}

void CreateSettingsControls(HWND window, HINSTANCE instance) {
    auto makeStatic = [&](const wchar_t* text, DWORD style) {
        return CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | style,
                               0, 0, 0, 0, window, nullptr, instance, nullptr);
    };

    g_settingsUi.heading = makeStatic(
        Tr(L"Настройки Ivan Susanin (IS)",
           L"Ivan Susanin (IS) settings"),
        SS_LEFT | SS_NOPREFIX);
    g_settingsUi.about = CreateWindowExW(
        0, L"BUTTON", Tr(L"О программе", L"About"),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdAbout)), instance, nullptr);

    g_settingsUi.tab = CreateWindowExW(
        0, WC_TABCONTROLW, L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdTab)), instance, nullptr);
    if (g_settingsUi.tab) {
        TCITEMW item{};
        item.mask = TCIF_TEXT;
        item.pszText = const_cast<wchar_t*>(Tr(L"Основные", L"General"));
        TabCtrl_InsertItem(g_settingsUi.tab, 0, &item);
        item.pszText = const_cast<wchar_t*>(Tr(L"Команды", L"Commands"));
        TabCtrl_InsertItem(g_settingsUi.tab, 1, &item);
        TabCtrl_SetCurSel(g_settingsUi.tab, 0);
    }

    // --- Страница «Основные» ---
    // Подпись и названия языков намеренно двуязычные (по ТЗ).
    g_settingsUi.languageLabel = makeStatic(L"Язык / Language:",
                                            SS_LEFT | SS_NOPREFIX);
    g_settingsUi.languageCombo = CreateWindowExW(
        0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdLanguage)), instance, nullptr);
    if (g_settingsUi.languageCombo) {
        SendMessageW(g_settingsUi.languageCombo, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(L"Русский"));
        SendMessageW(g_settingsUi.languageCombo, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(L"English"));
    }
    g_settingsUi.colorLabel = makeStatic(
        Tr(L"Цвет контуров и цифр:", L"Outline and number color:"),
        SS_LEFT | SS_NOPREFIX);
    g_settingsUi.combo = CreateWindowExW(
        0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdColor)), instance, nullptr);
    for (int i = 0; i < kColorCount; ++i) {
        SendMessageW(g_settingsUi.combo, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(ColorName(i)));
    }

    auto makeCheck = [&](const wchar_t* text, int id) {
        const HWND check = CreateWindowExW(
            0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            0, 0, 0, 0, window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
        SendMessageW(check, BM_SETCHECK, BST_UNCHECKED, 0);
        return check;
    };

    g_settingsUi.autostart = makeCheck(
        Tr(L"Запускать при входе в Windows (HKCU\\...\\Run)",
           L"Launch at Windows sign-in (HKCU\\...\\Run)"), kIdAutostart);
    g_settingsUi.tray = makeCheck(
        Tr(L"Работа в трее: сворачивать после простоя и запуска команды",
           L"Minimize to tray: after idle and after launching a command"), kIdTray);
    g_settingsUi.defender = makeCheck(
        Tr(L"Добавить папку в исключения Windows Defender",
           L"Add the folder to Windows Defender exclusions"), kIdDefender);

    g_settingsUi.hint = makeStatic(
        Tr(L"Все настройки (цвет, галочки, позиция, выбранные команды) хранятся в "
           L"config.ini рядом с Ivan_Susanin.exe.\n"
           L"Набор кнопок и свои команды — во вкладке «Команды»; свои команды "
           L"хранятся в commands.ini.\n"
           L"Исключение Defender добавляется и снимается через PowerShell — "
           L"Windows запросит права администратора.",
           L"All settings (color, checkboxes, position, selected commands) are "
           L"stored in config.ini next to Ivan_Susanin.exe.\n"
           L"The button set and custom commands are on the “Commands” tab; custom "
           L"commands are stored in commands.ini.\n"
           L"The Defender exclusion is added and removed via PowerShell — "
           L"Windows will ask for administrator rights."),
        SS_LEFT | SS_NOPREFIX);

    // --- Страница «Команды» ---
    g_settingsUi.cmdHint = makeStatic(
        Tr(L"Отметьте команды для кнопок на панели. Порядок — как в списке.",
           L"Check commands for the panel buttons. Order follows the list."),
        SS_LEFT | SS_NOPREFIX);

    g_settingsUi.cmdList = CreateWindowExW(
        WS_EX_CLIENTEDGE, kCmdListClass, L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP,
        0, 0, 0, 0, window, nullptr, instance, nullptr);

    g_settingsUi.cmdTip = CreateWindowExW(
        WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        window, nullptr, instance, nullptr);
    if (g_settingsUi.cmdTip) {
        SendMessageW(g_settingsUi.cmdTip, TTM_SETMAXTIPWIDTH, 0, SettingsScale(460));
    }

    g_settingsUi.countLabel = makeStatic(L"", SS_LEFT | SS_NOPREFIX);
    g_settingsUi.limitLabel = makeStatic(
        Tr(L"Максимум кнопок (1–30):", L"Maximum buttons (1–30):"),
        SS_LEFT | SS_NOPREFIX);
    g_settingsUi.limitEdit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL | ES_CENTER,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdLimitEdit)), instance, nullptr);
    SendMessageW(g_settingsUi.limitEdit, EM_SETLIMITTEXT, 2, 0);

    g_settingsUi.limitSpin = CreateWindowExW(
        0, UPDOWN_CLASSW, L"",
        WS_CHILD | WS_VISIBLE | UDS_SETBUDDYINT | UDS_ARROWKEYS | UDS_NOTHOUSANDS,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdLimitSpin)), instance, nullptr);
    if (g_settingsUi.limitSpin) {
        SendMessageW(g_settingsUi.limitSpin, UDM_SETBUDDY,
                     reinterpret_cast<WPARAM>(g_settingsUi.limitEdit), 0);
        SendMessageW(g_settingsUi.limitSpin, UDM_SETRANGE32,
                     kCommandLimitMin, kCommandLimitMax);
    }

    g_settingsUi.customLabelStatic = makeStatic(
        Tr(L"Своя команда:", L"Custom command:"), SS_LEFT | SS_NOPREFIX);
    g_settingsUi.customLabelEdit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCustomLabelEdit)),
        instance, nullptr);
    SendMessageW(g_settingsUi.customLabelEdit, EM_SETLIMITTEXT, 128, 0);

    g_settingsUi.customCommandEdit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCustomCommandEdit)),
        instance, nullptr);
    SendMessageW(g_settingsUi.customCommandEdit, EM_SETLIMITTEXT, 2048, 0);

    g_settingsUi.addCustom = CreateWindowExW(
        0, L"BUTTON", Tr(L"Добавить", L"Add"),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdAddCustom)), instance, nullptr);

    g_settingsUi.cmdNote = makeStatic(
        Tr(L"Своя команда встанет в конец списка; удалить — крестиком справа.",
           L"A custom command is added to the end of the list; delete it with the cross on the right."),
        SS_LEFT | SS_NOPREFIX);

    // --- Нижняя полоса ---
    g_settingsUi.save = CreateWindowExW(
        0, L"BUTTON", Tr(L"Сохранить", L"Save"),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdSave)), instance, nullptr);

    g_settingsUi.cancel = CreateWindowExW(
        0, L"BUTTON", Tr(L"Отмена", L"Cancel"),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCancel)), instance, nullptr);
}

void FillSettingsFromState() {
    Settings* settings = g_settingsUi.settings;
    if (!settings) return;

    g_settingsUi.loading = true;
    SendMessageW(g_settingsUi.languageCombo, CB_SETCURSEL,
                 static_cast<WPARAM>(settings->language == 1 ? 1 : 0), 0);
    SendMessageW(g_settingsUi.combo, CB_SETCURSEL,
                 static_cast<WPARAM>(std::clamp(settings->colorIndex, 0, kColorCount - 1)),
                 0);
    SendMessageW(g_settingsUi.autostart, BM_SETCHECK,
                 settings->autostart ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_settingsUi.tray, BM_SETCHECK,
                 settings->tray ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_settingsUi.defender, BM_SETCHECK,
                 settings->defender ? BST_CHECKED : BST_UNCHECKED, 0);
    WriteLimitToUi(settings->maxCommands);
    SetWindowTextW(g_settingsUi.customLabelEdit, L"");
    SetWindowTextW(g_settingsUi.customCommandEdit, L"");
    g_settingsUi.loading = false;

    BuildCommandItemsFromSettings();
}

void ReadSettingsFromUi() {
    Settings* settings = g_settingsUi.settings;
    if (!settings) return;

    const LRESULT languageSelection =
        SendMessageW(g_settingsUi.languageCombo, CB_GETCURSEL, 0, 0);
    if (languageSelection == 0 || languageSelection == 1) {
        settings->language = static_cast<int>(languageSelection);
    }
    const LRESULT selection = SendMessageW(g_settingsUi.combo, CB_GETCURSEL, 0, 0);
    if (selection >= 0 && selection < kColorCount) {
        settings->colorIndex = static_cast<int>(selection);
    }
    settings->autostart =
        SendMessageW(g_settingsUi.autostart, BM_GETCHECK, 0, 0) == BST_CHECKED;
    settings->tray =
        SendMessageW(g_settingsUi.tray, BM_GETCHECK, 0, 0) == BST_CHECKED;
    settings->defender =
        SendMessageW(g_settingsUi.defender, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

void SaveCommandSettingsFromUi() {
    Settings* settings = g_settingsUi.settings;
    if (!settings) return;

    const int limit = CurrentLimitFromUi();
    settings->maxCommands = limit;
    std::vector<std::wstring> selected;
    int totalChecked = 0;
    int kept = 0;
    for (size_t i = 0; i < g_settingsUi.cmdItems.size(); ++i) {
        if (i >= g_settingsUi.cmdChecked.size() || !g_settingsUi.cmdChecked[i]) {
            continue;
        }
        ++totalChecked;
        if (kept < limit) {
            selected.push_back(g_settingsUi.cmdItems[i].token);
            ++kept;
        } else {
            g_settingsUi.cmdChecked[i] = false;
        }
    }
    settings->selectedCommands = std::move(selected);

    if (totalChecked > limit) {
        WriteLimitToUi(limit);
        UpdateCommandCountLabel();
        if (g_settingsUi.cmdList) InvalidateRect(g_settingsUi.cmdList, nullptr, FALSE);
        const std::wstring text = EnglishUi()
            ? L"Commands checked: " + std::to_wstring(totalChecked) +
                  L", but the button limit is " + std::to_wstring(limit) + L".\n"
                  L"The first " + std::to_wstring(limit) +
                  L" in the list were kept, the rest were unchecked."
            : L"Отмечено команд: " + std::to_wstring(totalChecked) +
                  L", а лимит кнопок: " + std::to_wstring(limit) + L".\n"
                  L"Оставлены первые " + std::to_wstring(limit) +
                  L" по списку, остальные сняты.";
        if (g_settingsUi.window) {
            MessageBoxW(g_settingsUi.window, text.c_str(), kWindowTitle,
                        MB_OK | MB_ICONINFORMATION);
        }
    }
}

LRESULT CALLBACK SettingsProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE:
        CreateSettingsControls(window, GetModuleHandleW(nullptr));
        if (g_settingsUi.tab) {
            SetWindowPos(g_settingsUi.tab, HWND_BOTTOM, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        CreateSettingsFonts();
        ApplySettingsFonts();
        FillSettingsFromState();
        ShowSettingsPage();
        SetFocus(g_settingsUi.save);
        return 0;

    case WM_SIZE:
        LayoutSettings(window);
        return 0;

    case WM_DPICHANGED: {
        g_settingsUi.dpi = HIWORD(wParam);
        CreateSettingsFonts();
        ApplySettingsFonts();
        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(window, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left,
                     suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }

    case WM_NOTIFY: {
        const NMHDR* header = reinterpret_cast<const NMHDR*>(lParam);
        if (header && header->hwndFrom == g_settingsUi.tab &&
            header->code == TCN_SELCHANGE) {
            g_settingsUi.activeTab = TabCtrl_GetCurSel(g_settingsUi.tab);
            ShowSettingsPage();
            if (g_settingsUi.cmdList && IsWindowVisible(g_settingsUi.cmdList)) {
                RefreshCommandListTooltips();
                InvalidateRect(g_settingsUi.cmdList, nullptr, FALSE);
            }
        }
        return 0;
    }

    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        const HWND control = reinterpret_cast<HWND>(lParam);
        SetBkMode(dc, TRANSPARENT);
        if (control == g_settingsUi.hint || control == g_settingsUi.cmdNote) {
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
        } else if (control == g_settingsUi.countLabel) {
            if (g_settingsUi.countOverLimit) {
                SetTextColor(dc, RGB(196, 32, 32));
            } else {
                SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
            }
        }
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case kIdColor:
            // Живой предпросмотр: цвет применяется сразу при выборе в списке.
            if (HIWORD(wParam) == CBN_SELCHANGE && g_widget) {
                const LRESULT selection =
                    SendMessageW(g_settingsUi.combo, CB_GETCURSEL, 0, 0);
                if (selection >= 0 && selection < kColorCount) {
                    g_widget->PreviewColor(static_cast<int>(selection));
                }
            }
            return 0;
        case kIdLimitEdit:
            if (HIWORD(wParam) == EN_CHANGE && !g_settingsUi.loading) {
                UpdateCommandCountLabel();
            }
            return 0;
        case kIdAbout:
            RunAboutDialog(GetModuleHandleW(nullptr), window);
            return 0;
        case kIdAddCustom:
            AddCustomCommandFromUi();
            return 0;
        case kIdSave:
            ReadSettingsFromUi();
            SaveCommandSettingsFromUi();
            g_settingsUi.accepted = true;
            DestroyWindow(window);
            return 0;
        case kIdCancel:
            DestroyWindow(window);
            return 0;
        default:
            break;
        }
        return 0;

    case WM_CLOSE:
        DestroyWindow(window);
        return 0;

    case WM_DESTROY:
        if (g_settingsUi.cmdTip && IsWindow(g_settingsUi.cmdTip)) {
            DestroyWindow(g_settingsUi.cmdTip);
        }
        g_settingsUi.cmdTip = nullptr;
        g_settingsUi.window = nullptr;
        return 0;

    default:
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool RunSettingsDialog(HINSTANCE instance, HWND anchor, Settings& settings) {
    g_settingsUi = SettingsUi{};
    g_settingsUi.settings = &settings;
    const HMONITOR monitorHandle = MonitorFromWindow(
        anchor ? anchor : GetForegroundWindow(), MONITOR_DEFAULTTONEAREST);
    g_settingsUi.dpi = MonitorDpi(monitorHandle);
    if (g_settingsUi.dpi == 0) g_settingsUi.dpi = 96;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = SettingsProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(
        static_cast<INT_PTR>(COLOR_BTNFACE + 1));
    wc.lpszClassName = kSettingsClass;
    wc.hIcon = LoadAppIcon(instance, GetSystemMetrics(SM_CXICON),
                           GetSystemMetrics(SM_CYICON));
    wc.hIconSm = LoadAppIcon(instance, GetSystemMetrics(SM_CXSMICON),
                             GetSystemMetrics(SM_CYSMICON));
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    WNDCLASSEXW listClass{};
    listClass.cbSize = sizeof(listClass);
    listClass.style = CS_HREDRAW | CS_VREDRAW;
    listClass.lpfnWndProc = CommandListProc;
    listClass.hInstance = instance;
    listClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    listClass.hbrBackground = nullptr;
    listClass.lpszClassName = kCmdListClass;
    if (!RegisterClassExW(&listClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    // Панель виджета — topmost, поэтому диалог тоже topmost.
    const DWORD exStyle = WS_EX_CONTROLPARENT | WS_EX_TOPMOST;

    RECT rect{0, 0, SettingsScale(600), SettingsScale(640)};
    AdjustWindowRectEx(&rect, style, FALSE, exStyle);
    int width = rect.right - rect.left;
    int height = rect.bottom - rect.top;

    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    RECT work{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    if (GetMonitorInfoW(monitorHandle, &monitor)) work = monitor.rcWork;
    const int workWidth = work.right - work.left;
    const int workHeight = work.bottom - work.top;
    const int screenMargin = SettingsScale(8);
    width = std::min(width, std::max(SettingsScale(360), workWidth - screenMargin * 2));
    height = std::min(height, std::max(SettingsScale(360), workHeight - screenMargin * 2));

    int x = 0;
    int y = 0;
    RECT anchorRect{};
    if (anchor && GetWindowRect(anchor, &anchorRect)) {
        x = anchorRect.left - width - SettingsScale(12);
        y = anchorRect.top + ((anchorRect.bottom - anchorRect.top) - height) / 2;
    } else {
        x = work.left + (workWidth - width) / 2;
        y = work.top + (workHeight - height) / 2;
    }
    const int workLeft = static_cast<int>(work.left);
    const int workTop = static_cast<int>(work.top);
    const int workRight = static_cast<int>(work.right);
    const int workBottom = static_cast<int>(work.bottom);
    x = std::clamp(x, workLeft + screenMargin,
                   std::max(workLeft + screenMargin, workRight - screenMargin - width));
    y = std::clamp(y, workTop + screenMargin,
                   std::max(workTop + screenMargin, workBottom - screenMargin - height));

    g_settingsUi.window = CreateWindowExW(
        exStyle, kSettingsClass,
        Tr(L"Настройки — Ivan Susanin (IS)", L"Settings — Ivan Susanin (IS)"),
        style,
        x, y, width, height, nullptr, nullptr, instance, nullptr);
    if (!g_settingsUi.window) {
        DestroySettingsFonts();
        return false;
    }

    ShowWindow(g_settingsUi.window, SW_SHOWNORMAL);
    SetWindowPos(g_settingsUi.window, HWND_TOP, x, y, width, height,
                 SWP_SHOWWINDOW);
    UpdateWindow(g_settingsUi.window);
    SetForegroundWindow(g_settingsUi.window);

    MSG message{};
    for (;;) {
        if (!g_settingsUi.window || !IsWindow(g_settingsUi.window)) break;
        const BOOL result = GetMessageW(&message, nullptr, 0, 0);
        if (result <= 0) {
            if (result == 0) PostQuitMessage(0);
            break;
        }
        if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE) {
            DestroyWindow(g_settingsUi.window);
            continue;
        }
        if (IsDialogMessageW(g_settingsUi.window, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    if (g_settingsUi.window && IsWindow(g_settingsUi.window)) {
        DestroyWindow(g_settingsUi.window);
    }

    DestroySettingsFonts();

    return g_settingsUi.accepted;
}

// ----------------------------------------------------------------------------
//  О программе
// ----------------------------------------------------------------------------
constexpr wchar_t kAboutClass[] = L"IvanSusanin.About";
constexpr int kIdAboutOk = 4001;
constexpr int kIdAboutCopy = 4002;
constexpr UINT_PTR kAboutCopyTimer = 1;
constexpr wchar_t kAboutVersion[] = L"v1.0";
constexpr wchar_t kAboutAuthor[] = L"IVANCARDAN";
constexpr wchar_t kAboutEmail[] = L"ivancardans@gmail.com";
constexpr wchar_t kAboutStartedBy[] = L"DeepSeek 1017";
constexpr wchar_t kAboutImprovedBy[] = L"DeepSeek 1214";

struct AboutUi {
    HWND window = nullptr;
    HWND title = nullptr;
    HWND subtitle = nullptr;
    HWND labels[7]{};
    HWND values[7]{};
    HWND copyEmail = nullptr;
    HWND footer = nullptr;
    HWND ok = nullptr;
    HFONT font = nullptr;
    HFONT titleFont = nullptr;
    HFONT labelFont = nullptr;
    UINT dpi = 96;
};

AboutUi g_aboutUi;

int AboutScale(int value) {
    return MulDiv(value, static_cast<int>(g_aboutUi.dpi), 96);
}

bool CopyTextToClipboard(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return false;
    if (!EmptyClipboard()) {
        CloseClipboard();
        return false;
    }

    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!memory) {
        CloseClipboard();
        return false;
    }

    auto* destination = static_cast<wchar_t*>(GlobalLock(memory));
    if (!destination) {
        GlobalFree(memory);
        CloseClipboard();
        return false;
    }
    std::copy(text.begin(), text.end(), destination);
    destination[text.size()] = L'\0';
    GlobalUnlock(memory);

    if (!SetClipboardData(CF_UNICODETEXT, memory)) {
        GlobalFree(memory);
        CloseClipboard();
        return false;
    }

    CloseClipboard();
    return true;
}

void CreateAboutFonts() {
    if (g_aboutUi.font) {
        DeleteObject(g_aboutUi.font);
        g_aboutUi.font = nullptr;
    }
    if (g_aboutUi.titleFont) {
        DeleteObject(g_aboutUi.titleFont);
        g_aboutUi.titleFont = nullptr;
    }
    if (g_aboutUi.labelFont) {
        DeleteObject(g_aboutUi.labelFont);
        g_aboutUi.labelFont = nullptr;
    }

    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, metrics.cbSize, &metrics, 0)) {
        LOGFONTW font = metrics.lfMessageFont;
        font.lfHeight = MulDiv(font.lfHeight, static_cast<int>(g_aboutUi.dpi), 96);
        g_aboutUi.font = CreateFontIndirectW(&font);

        LOGFONTW label = font;
        label.lfWeight = FW_BOLD;
        g_aboutUi.labelFont = CreateFontIndirectW(&label);
    }
    if (!g_aboutUi.font) {
        g_aboutUi.font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    }
    if (!g_aboutUi.labelFont) g_aboutUi.labelFont = g_aboutUi.font;

    LOGFONTW title{};
    title.lfHeight = -AboutScale(28);
    title.lfWeight = FW_BOLD;
    title.lfCharSet = DEFAULT_CHARSET;
    title.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(title.lfFaceName, L"Segoe UI");
    g_aboutUi.titleFont = CreateFontIndirectW(&title);
    if (!g_aboutUi.titleFont) g_aboutUi.titleFont = g_aboutUi.font;
}

void ApplyAboutFonts() {
    if (g_aboutUi.title) {
        SendMessageW(g_aboutUi.title, WM_SETFONT,
                     reinterpret_cast<WPARAM>(g_aboutUi.titleFont), TRUE);
    }
    const HWND regular[] = {
        g_aboutUi.subtitle, g_aboutUi.copyEmail, g_aboutUi.footer,
        g_aboutUi.ok
    };
    for (HWND control : regular) {
        if (control) {
            SendMessageW(control, WM_SETFONT,
                         reinterpret_cast<WPARAM>(g_aboutUi.font), TRUE);
        }
    }
    for (HWND label : g_aboutUi.labels) {
        if (label) {
            SendMessageW(label, WM_SETFONT,
                         reinterpret_cast<WPARAM>(g_aboutUi.labelFont), TRUE);
        }
    }
    for (HWND value : g_aboutUi.values) {
        if (value) {
            SendMessageW(value, WM_SETFONT,
                         reinterpret_cast<WPARAM>(g_aboutUi.font), TRUE);
        }
    }
}

void LayoutAbout(HWND window) {
    RECT client{};
    GetClientRect(window, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    const int margin = AboutScale(24);

    MoveWindow(g_aboutUi.title, margin, AboutScale(16),
               width - 2 * margin, AboutScale(40), TRUE);
    MoveWindow(g_aboutUi.subtitle, margin, AboutScale(58),
               width - 2 * margin, AboutScale(20), TRUE);

    const int labelX = margin;
    const int labelWidth = AboutScale(154);
    const int valueX = margin + AboutScale(162);
    const int valueWidth = width - margin - valueX;

    int y = AboutScale(104);
    const int rowHeight = AboutScale(19);
    for (int i = 0; i < 3; ++i) {
        MoveWindow(g_aboutUi.labels[i], labelX, y, labelWidth, rowHeight, TRUE);
        MoveWindow(g_aboutUi.values[i], valueX, y, valueWidth, rowHeight, TRUE);
        y += AboutScale(25);
    }

    y += AboutScale(10);
    for (int i = 3; i < 7; ++i) {
        MoveWindow(g_aboutUi.labels[i], labelX, y, labelWidth, rowHeight, TRUE);

        int currentValueWidth = valueWidth;
        if (i == 4 && g_aboutUi.copyEmail) {
            const int copyWidth = AboutScale(104);
            const int copyX = width - margin - copyWidth;
            MoveWindow(g_aboutUi.copyEmail, copyX, y - AboutScale(2),
                       copyWidth, AboutScale(23), TRUE);
            currentValueWidth = copyX - AboutScale(8) - valueX;
        }
        MoveWindow(g_aboutUi.values[i], valueX, y, currentValueWidth,
                   rowHeight, TRUE);
        y += AboutScale(25);
    }

    MoveWindow(g_aboutUi.footer, margin, height - AboutScale(94),
               width - 2 * margin, AboutScale(19), TRUE);
    MoveWindow(g_aboutUi.ok, width - margin - AboutScale(104),
               height - margin - AboutScale(32),
               AboutScale(104), AboutScale(32), TRUE);
}

void CreateAboutControls(HWND window, HINSTANCE instance) {
    auto makeStatic = [&](const wchar_t* text, DWORD style) {
        return CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | style,
                               0, 0, 0, 0, window, nullptr, instance, nullptr);
    };

    g_aboutUi.title = makeStatic(L"Ivan Susanin (IS)", SS_LEFT | SS_NOPREFIX);
    g_aboutUi.subtitle = makeStatic(
        Tr(L"Портативный виджет быстрого запуска системных утилит Windows",
           L"Portable quick-launch widget for Windows system utilities"),
        SS_LEFT | SS_NOPREFIX);

    const wchar_t* const labelTexts[7] = {
        Tr(L"Название", L"Name"),
        Tr(L"Версия", L"Version"),
        Tr(L"Дата релиза", L"Release date"),
        Tr(L"Автор идеи", L"Author of the idea"),
        L"E-mail",
        Tr(L"Начинал", L"Started by"),
        Tr(L"Дорабатывал", L"Improved by")
    };
    const wchar_t* const valueTexts[7] = {
        L"Ivan Susanin (IS)", kAboutVersion,
        Tr(L"29 октября 2026 г.", L"October 29, 2026"),
        kAboutAuthor, kAboutEmail, kAboutStartedBy, kAboutImprovedBy
    };
    for (int i = 0; i < 7; ++i) {
        g_aboutUi.labels[i] = makeStatic(labelTexts[i], SS_LEFT | SS_NOPREFIX);
        g_aboutUi.values[i] = makeStatic(valueTexts[i], SS_LEFT | SS_NOPREFIX);
    }

    g_aboutUi.copyEmail = CreateWindowExW(
        0, L"BUTTON", Tr(L"Копировать", L"Copy"),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdAboutCopy)), instance, nullptr);

    g_aboutUi.footer = makeStatic(
        Tr(L"Сборка: portable · C++17 · Win32 / GDI",
           L"Build: portable · C++17 · Win32 / GDI"),
        SS_LEFT | SS_NOPREFIX);

    g_aboutUi.ok = CreateWindowExW(
        0, L"BUTTON", Tr(L"Закрыть", L"Close"),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdAboutOk)), instance, nullptr);
}

LRESULT CALLBACK AboutProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE:
        CreateAboutControls(window, GetModuleHandleW(nullptr));
        CreateAboutFonts();
        ApplyAboutFonts();
        SetFocus(g_aboutUi.ok);
        return 0;

    case WM_SIZE:
        LayoutAbout(window);
        return 0;

    case WM_DPICHANGED: {
        g_aboutUi.dpi = HIWORD(wParam);
        CreateAboutFonts();
        ApplyAboutFonts();
        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(window, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left,
                     suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }

    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        const HWND control = reinterpret_cast<HWND>(lParam);
        SetBkMode(dc, TRANSPARENT);
        if (control == g_aboutUi.subtitle || control == g_aboutUi.footer) {
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
        }
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }

    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        if (dc) {
            RECT client{};
            GetClientRect(window, &client);
            const int margin = AboutScale(24);
            HBRUSH accent = CreateSolidBrush(GetSysColor(COLOR_HIGHLIGHT));
            HBRUSH shadow = CreateSolidBrush(GetSysColor(COLOR_3DSHADOW));
            if (accent) {
                RECT line{margin, AboutScale(86),
                          client.right - margin, AboutScale(87)};
                FillRect(dc, &line, accent);
                DeleteObject(accent);
            }
            if (shadow) {
                RECT line{margin, client.bottom - AboutScale(104),
                          client.right - margin, client.bottom - AboutScale(103)};
                FillRect(dc, &line, shadow);
                DeleteObject(shadow);
            }
        }
        EndPaint(window, &paint);
        return 0;
    }

    case WM_COMMAND:
        if (LOWORD(wParam) == kIdAboutOk) {
            DestroyWindow(window);
        } else if (LOWORD(wParam) == kIdAboutCopy && g_aboutUi.copyEmail) {
            const bool copied = CopyTextToClipboard(window, kAboutEmail);
            SetWindowTextW(g_aboutUi.copyEmail,
                           copied ? Tr(L"Скопировано!", L"Copied!")
                                  : Tr(L"Ошибка", L"Error"));
            SetTimer(window, kAboutCopyTimer, 1800, nullptr);
        }
        return 0;

    case WM_TIMER:
        if (wParam == kAboutCopyTimer) {
            KillTimer(window, kAboutCopyTimer);
            if (g_aboutUi.copyEmail) {
                SetWindowTextW(g_aboutUi.copyEmail, Tr(L"Копировать", L"Copy"));
            }
        }
        return 0;

    case WM_CLOSE:
        DestroyWindow(window);
        return 0;

    case WM_DESTROY:
        KillTimer(window, kAboutCopyTimer);
        g_aboutUi.window = nullptr;
        return 0;

    default:
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void RunAboutDialog(HINSTANCE instance, HWND owner) {
    g_aboutUi = AboutUi{};
    g_aboutUi.dpi = MonitorDpi(
        MonitorFromWindow(owner ? owner : GetForegroundWindow(),
                          MONITOR_DEFAULTTONEAREST));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = AboutProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(
        static_cast<INT_PTR>(COLOR_BTNFACE + 1));
    wc.lpszClassName = kAboutClass;
    wc.hIcon = LoadAppIcon(instance, GetSystemMetrics(SM_CXICON),
                           GetSystemMetrics(SM_CYICON));
    wc.hIconSm = LoadAppIcon(instance, GetSystemMetrics(SM_CXSMICON),
                             GetSystemMetrics(SM_CYSMICON));
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return;
    }

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    const DWORD exStyle = WS_EX_CONTROLPARENT | WS_EX_TOPMOST;

    RECT rect{0, 0, AboutScale(560), AboutScale(410)};
    AdjustWindowRectEx(&rect, style, FALSE, exStyle);
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;

    int x = 0;
    int y = 0;
    RECT ownerRect{};
    if (owner && GetWindowRect(owner, &ownerRect)) {
        x = ownerRect.left + ((ownerRect.right - ownerRect.left) - width) / 2;
        y = ownerRect.top + ((ownerRect.bottom - ownerRect.top) - height) / 2;
    } else {
        x = (GetSystemMetrics(SM_CXSCREEN) - width) / 2;
        y = (GetSystemMetrics(SM_CYSCREEN) - height) / 2;
    }

    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (GetMonitorInfoW(
            MonitorFromWindow(owner ? owner : GetForegroundWindow(),
                              MONITOR_DEFAULTTONEAREST),
            &monitor)) {
        const RECT work = monitor.rcWork;
        if (x < work.left + AboutScale(8)) x = work.left + AboutScale(8);
        if (y < work.top + AboutScale(8)) y = work.top + AboutScale(8);
        if (x + width > work.right - AboutScale(8)) {
            x = work.right - AboutScale(8) - width;
        }
        if (y + height > work.bottom - AboutScale(8)) {
            y = work.bottom - AboutScale(8) - height;
        }
    }

    if (owner) EnableWindow(owner, FALSE);

    g_aboutUi.window = CreateWindowExW(
        exStyle, kAboutClass,
        Tr(L"О программе — Ivan Susanin (IS)", L"About — Ivan Susanin (IS)"),
        style,
        x, y, width, height, owner, nullptr, instance, nullptr);
    if (!g_aboutUi.window) {
        if (owner) {
            EnableWindow(owner, TRUE);
            SetForegroundWindow(owner);
        }
        return;
    }

    ShowWindow(g_aboutUi.window, SW_SHOWNORMAL);
    SetWindowPos(g_aboutUi.window, HWND_TOPMOST, x, y, width, height,
                 SWP_SHOWWINDOW);
    UpdateWindow(g_aboutUi.window);
    SetForegroundWindow(g_aboutUi.window);

    MSG message{};
    for (;;) {
        if (!g_aboutUi.window || !IsWindow(g_aboutUi.window)) break;
        const BOOL result = GetMessageW(&message, nullptr, 0, 0);
        if (result <= 0) {
            if (result == 0) PostQuitMessage(0);
            break;
        }
        if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE) {
            DestroyWindow(g_aboutUi.window);
            continue;
        }
        if (IsDialogMessageW(g_aboutUi.window, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    if (g_aboutUi.window && IsWindow(g_aboutUi.window)) {
        DestroyWindow(g_aboutUi.window);
    }
    g_aboutUi.window = nullptr;

    if (g_aboutUi.font &&
        g_aboutUi.font != static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT))) {
        DeleteObject(g_aboutUi.font);
    }
    if (g_aboutUi.titleFont && g_aboutUi.titleFont != g_aboutUi.font) {
        DeleteObject(g_aboutUi.titleFont);
    }
    if (g_aboutUi.labelFont && g_aboutUi.labelFont != g_aboutUi.font &&
        g_aboutUi.labelFont != g_aboutUi.titleFont) {
        DeleteObject(g_aboutUi.labelFont);
    }
    g_aboutUi.font = nullptr;
    g_aboutUi.titleFont = nullptr;
    g_aboutUi.labelFont = nullptr;

    if (owner) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
}


// ----------------------------------------------------------------------------
//  Точка входа
// ----------------------------------------------------------------------------
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    EnableDpiAwareness();

    INITCOMMONCONTROLSEX commonControls{};
    commonControls.dwSize = sizeof(commonControls);
    commonControls.dwICC = ICC_TAB_CLASSES | ICC_UPDOWN_CLASS |
                           ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&commonControls);

    g_exeDir = DirectoryOf(ExePath());
    g_showMessage = RegisterWindowMessageW(kShowMessageName);
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    LoadConfig();
    g_settings.customCommands = LoadCustomCommands();
    RebuildActiveCommands();

    // Один экземпляр виджета: второй просто будит первый и выходит.
    SetLastError(0);
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    const bool alreadyRunning = mutex && GetLastError() == ERROR_ALREADY_EXISTS;
    if (alreadyRunning) {
        HWND existing = FindWindowW(kPanelClass, kWindowTitle);
        if (!existing) existing = FindWindowW(kPanelClass, nullptr);
        if (existing && g_showMessage) {
            PostMessageW(existing, g_showMessage, 0, 0);
        }
        CloseHandle(mutex);
        return 0;
    }

    // Синхронизируем реестр с сохранённой галочкой (только если есть config.ini,
    // чтобы свежая portable-копия не снимала чужой автозапуск).
    if (g_configExists) SetAutostartValue(g_settings.autostart);

    CommandRunner runner;
    RunWidget widget(runner);
    g_widget = &widget;

    if (!widget.Create(instance)) {
        runner.Shutdown();
        if (mutex) {
            ReleaseMutex(mutex);
            CloseHandle(mutex);
        }
        return 1;
    }

    // Первый запуск: сразу создаём config.ini с реальной позицией панели.
    if (!g_configExists) SaveConfig();

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    widget.Destroy();
    runner.Shutdown();
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    return 0;
}
