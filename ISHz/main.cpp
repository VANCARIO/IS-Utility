// ============================================================================
//  Ivan Susanin (ISHz) — портативный переключатель частоты обновления
//  основного монитора. Сокращённо — IShz.
//  C++17, чистый Win32 / GDI, без сторонних фреймворков.
//
//  Возможности:
//    * 4 частоты: 60 / 144 / 165 / 180 Гц;
//    * прицел для перетаскивания (ПКМ) и шестерёнка настроек;
//    * баннер с описаниями выезжает слева при наведении;
//    * подтверждение первой смены частоты и автовозврат через 10 секунд;
//    * сворачивание в трей после минуты бездействия;
//    * настройки: цвет, автозапуск, трей, исключение Windows Defender;
//    * всё хранится в config.ini рядом с exe.
//
//  Сборка: build.bat (MSVC, /utf-8 обязателен).
//  Выход:  правый клик по панели/трею -> "Выход"  или  Ctrl+Alt+Shift+Q
//  Возврат на 60 Гц: Ctrl+Alt+Shift+R
//  Командная строка (для ярлыков/скриптов): --safe/--60, --144/--165/--180,
//  --settings, --hide, --exit; без ключей — показать панель.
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

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cwchar>
#include <cwctype>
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
#endif

namespace {

// ----------------------------------------------------------------------------
//  Палитра и идентификаторы
// ----------------------------------------------------------------------------
constexpr COLORREF kBlack       = RGB(0, 0, 0);
constexpr COLORREF kBeige       = RGB(230, 215, 184);  // #E6D7B8
constexpr COLORREF kBeigeBright = RGB(245, 245, 220);  // #F5F5DC
constexpr COLORREF kDragRed     = RGB(255, 48, 48);    // прицел при перетаскивании

constexpr wchar_t kPanelClass[]  = L"IShz.Panel";
constexpr wchar_t kBannerClass[] = L"IShz.Banner";
constexpr wchar_t kWindowTitle[] = L"Ivan Susanin (ISHz)";
constexpr wchar_t kMutexName[]   = L"Local\\IShz.SingleInstance";
constexpr wchar_t kShowMessageName[] = L"IShz.ShowWindow";

constexpr UINT_PTR kAnimTimer   = 1;
constexpr UINT_PTR kHoverTimer  = 2;
constexpr UINT_PTR kIdleTimer   = 3;
constexpr int      kExitHotkeyId = 0xB001;
constexpr int      kSafeHotkeyId = 0xB002;
constexpr int      kMenuExit     = 0xE001;
constexpr int      kMenuSettings = 0xE002;
constexpr int      kMenuHide     = 0xE003;
constexpr int      kMenuSafe     = 0xE004;
constexpr int      kTrayToggle   = 0xE101;
constexpr int      kTraySettings = 0xE102;
constexpr int      kTrayExit     = 0xE103;
constexpr int      kTraySafe     = 0xE104;
constexpr int      kTrayHzBase   = 0xE110; // + индекс частоты в kPresetHz
constexpr UINT     kTrayMessage  = WM_APP + 2;
constexpr UINT     kDisplayResultMessage = WM_APP + 3;

// Команды, которые повторный запуск exe передаёт уже работающему виджету
// через зарегистрированное сообщение kShowMessageName.
constexpr WPARAM kCmdShow      = 0;
constexpr WPARAM kCmdSafe      = 1;
constexpr WPARAM kCmdSettings  = 2;
constexpr WPARAM kCmdExit      = 3;
constexpr WPARAM kCmdHide      = 4;
constexpr WPARAM kCmdFrequency = 5;

constexpr int kRowCount     = 6; // прицел + 4 частоты + настройки
constexpr int kDragRow      = 0;
constexpr int kFirstCommand = 1;
constexpr int kLastCommand  = 4;
constexpr int kSettingsRow  = 5;
constexpr int kPresetCount  = 4;
constexpr DWORD kPresetHz[kPresetCount] = {60, 144, 165, 180};
constexpr DWORD kSafeHz     = 60;
constexpr int kIdleTimeoutMs = 60000;

// ----------------------------------------------------------------------------
//  Частоты и подписи баннера
// ----------------------------------------------------------------------------
DWORD g_currentHz = 0;

// ----------------------------------------------------------------------------
//  Настройки (config.ini рядом с exe)
// ----------------------------------------------------------------------------
struct Settings {
    int colorIndex = 0;          // индекс в kColorKeys
    int language = 0;            // 0 — русский, 1 — английский
    bool autostart = false;      // HKCU\...\Run
    bool tray = true;            // сворачивать вместо закрытия
    bool defender = false;       // папка в исключениях Defender
    int x = 0;                   // последняя позиция панели
    int y = 0;
    bool hasPosition = false;
    DWORD trustedMask = 1;       // биты подтверждённых частот; 60 Гц — всегда
};

Settings g_settings;
bool g_configExists = false;
std::wstring g_exeDir;

// ----------------------------------------------------------------------------
//  Локализация интерфейса: русский (по умолчанию) и английский
// ----------------------------------------------------------------------------
bool UiEnglish() {
    return g_settings.language == 1;
}

const wchar_t* Tr(const wchar_t* ru, const wchar_t* en) {
    return UiEnglish() ? en : ru;
}

std::wstring BannerText(int row) {
    if (row == kDragRow) {
        return Tr(L"Перетаскивание: зажмите ПКМ на прицеле",
                  L"Drag: hold RMB on the target");
    }
    if (row == kSettingsRow) {
        return Tr(L"Настройки: цвет, автозапуск, трей, Defender",
                  L"Settings: color, autostart, tray, Defender");
    }
    const int slot = row - kFirstCommand;
    if (slot >= 0 && slot < kPresetCount) {
        const DWORD hz = kPresetHz[slot];
        if (hz == g_currentHz) {
            return (UiEnglish() ? L"Current refresh rate: " : L"Текущая частота: ") +
                   std::to_wstring(hz) + (UiEnglish() ? L" Hz" : L" Гц");
        }
        return (UiEnglish() ? L"Switch to " : L"Переключить на ") +
               std::to_wstring(hz) + (UiEnglish() ? L" Hz" : L" Гц");
    }
    return std::wstring();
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
const wchar_t* const kColorNamesEn[] = {
    L"Bright green", L"Red", L"Windows accent", L"Yellow",
    L"Bright orange", L"Violet", L"Turquoise", L"Blue", L"White"
};
constexpr int kColorCount = 9;

const wchar_t* ColorName(int index) {
    index = std::clamp(index, 0, kColorCount - 1);
    return UiEnglish() ? kColorNamesEn[index] : kColorNames[index];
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

    wchar_t language[16] = {};
    GetPrivateProfileStringW(L"Settings", L"Language", L"ru", language, 16,
                             path.c_str());
    // Неизвестное или отсутствующее значение — русский, как раньше.
    g_settings.language = _wcsicmp(language, L"en") == 0 ? 1 : 0;

    g_settings.autostart = GetPrivateProfileIntW(L"Settings", L"Autostart", 0,
                                                 path.c_str()) != 0;
    g_settings.tray = GetPrivateProfileIntW(L"Settings", L"Tray", 1,
                                            path.c_str()) != 0;
    g_settings.defender = GetPrivateProfileIntW(L"Settings", L"Defender", 0,
                                                path.c_str()) != 0;
    g_settings.trustedMask = static_cast<DWORD>(
        GetPrivateProfileIntW(L"Safety", L"TrustedMask", 1, path.c_str())) & 0xFu;
    g_settings.trustedMask |= 1u; // 60 Гц — безопасная частота, доверяем всегда

    const int x = GetPrivateProfileIntW(L"Window", L"X", -32000, path.c_str());
    const int y = GetPrivateProfileIntW(L"Window", L"Y", -32000, path.c_str());
    g_settings.hasPosition = (x != -32000 || y != -32000);
    g_settings.x = x;
    g_settings.y = y;
}

void SaveConfig() {
    const std::wstring path = ConfigPath();
    const int index = std::clamp(g_settings.colorIndex, 0, kColorCount - 1);

    WritePrivateProfileStringW(L"Settings", L"Color", kColorKeys[index], path.c_str());
    WritePrivateProfileStringW(L"Settings", L"Language",
                               g_settings.language == 1 ? L"en" : L"ru", path.c_str());
    WritePrivateProfileStringW(L"Settings", L"Autostart",
                               g_settings.autostart ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Settings", L"Tray",
                               g_settings.tray ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Settings", L"Defender",
                               g_settings.defender ? L"1" : L"0", path.c_str());

    wchar_t buffer[32] = {};
    wsprintfW(buffer, L"%u", g_settings.trustedMask & 0xFu);
    WritePrivateProfileStringW(L"Safety", L"TrustedMask", buffer, path.c_str());

    wsprintfW(buffer, L"%d", g_settings.x);
    WritePrivateProfileStringW(L"Window", L"X", buffer, path.c_str());
    wsprintfW(buffer, L"%d", g_settings.y);
    WritePrivateProfileStringW(L"Window", L"Y", buffer, path.c_str());
}

// ----------------------------------------------------------------------------
//  Основной монитор и смена частоты (только штатный Win32 API)
// ----------------------------------------------------------------------------
// Работаем строго с основным монитором. Второй экран (DISPLAY2) программа
// не перечисляет для смены режима и никогда не трогает.
std::wstring PrimaryDisplayDevice() {
    DISPLAY_DEVICEW device{};
    device.cb = sizeof(device);
    for (DWORD index = 0; EnumDisplayDevicesW(nullptr, index, &device, 0); ++index) {
        if ((device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) != 0 &&
            (device.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) != 0) {
            return std::wstring(device.DeviceName);
        }
    }
    return std::wstring(L"\\\\.\\DISPLAY1");
}

bool ReadCurrentMode(const std::wstring& deviceName, DEVMODEW& mode) {
    mode = DEVMODEW{};
    mode.dmSize = sizeof(mode);
    return EnumDisplaySettingsW(deviceName.c_str(), ENUM_CURRENT_SETTINGS, &mode) != FALSE;
}

DWORD CurrentHz(const std::wstring& deviceName) {
    DEVMODEW mode{};
    return ReadCurrentMode(deviceName, mode) ? mode.dmDisplayFrequency : 0;
}

// Проверяем, что драйвер действительно отдаёт такую частоту при текущем
// разрешении и глубине цвета. Разрешение и битность мы не меняем.
bool FrequencySupported(const std::wstring& deviceName, const DEVMODEW& current,
                        DWORD hz) {
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    for (int index = 0; EnumDisplaySettingsW(deviceName.c_str(), index, &mode); ++index) {
        if (mode.dmPelsWidth == current.dmPelsWidth &&
            mode.dmPelsHeight == current.dmPelsHeight &&
            mode.dmBitsPerPel == current.dmBitsPerPel &&
            mode.dmDisplayFrequency == hz) {
            return true;
        }
    }
    return false;
}

int SlotForHz(DWORD hz) {
    for (int slot = 0; slot < kPresetCount; ++slot) {
        if (kPresetHz[slot] == hz) return slot;
    }
    return -1;
}

DWORD TrustBit(DWORD hz) {
    const int slot = SlotForHz(hz);
    return slot < 0 ? 0u : (1u << slot);
}

bool IsTrusted(DWORD hz) {
    if (hz == kSafeHz) return true;
    return (g_settings.trustedMask & TrustBit(hz)) != 0;
}

void TrustFrequency(DWORD hz) {
    g_settings.trustedMask |= TrustBit(hz);
    SaveConfig();
}

enum class ApplyResult {
    Ok = 0,
    Unsupported = 1,
    TestFailed = 2,
    Failed = 3,
};

// Единственный способ, которым программа меняет экран: штатный
// ChangeDisplaySettingsExW, как в «Параметрах экрана» Windows.
// Сначала CDS_TEST, и только если режим подтверждён — применение.
// Флаги 0: режим действует в текущем сеансе и не прописывается в реестр,
// поэтому после перезагрузки Windows вернёт своё сохранённое значение.
ApplyResult ApplyFrequencyBlocking(const std::wstring& deviceName, DWORD hz,
                                   LONG& code) {
    DEVMODEW current{};
    if (!ReadCurrentMode(deviceName, current)) {
        code = DISP_CHANGE_FAILED;
        return ApplyResult::Failed;
    }
    if (current.dmDisplayFrequency == hz) {
        code = DISP_CHANGE_SUCCESSFUL;
        return ApplyResult::Ok;
    }
    if (!FrequencySupported(deviceName, current, hz)) {
        code = DISP_CHANGE_BADMODE;
        return ApplyResult::Unsupported;
    }

    DEVMODEW mode = current;
    mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
    mode.dmPelsWidth = current.dmPelsWidth;
    mode.dmPelsHeight = current.dmPelsHeight;
    mode.dmBitsPerPel = current.dmBitsPerPel;
    mode.dmDisplayFrequency = hz;

    code = ChangeDisplaySettingsExW(deviceName.c_str(), &mode, nullptr,
                                    CDS_TEST, nullptr);
    if (code != DISP_CHANGE_SUCCESSFUL) return ApplyResult::TestFailed;

    code = ChangeDisplaySettingsExW(deviceName.c_str(), &mode, nullptr,
                                    0, nullptr);
    if (code != DISP_CHANGE_SUCCESSFUL) return ApplyResult::Failed;
    return ApplyResult::Ok;
}

// Один фоновый поток: смена режима не должна подвешивать интерфейс.
class DisplayRunner {
public:
    DisplayRunner() {
        worker_ = std::thread(&DisplayRunner::WorkerMain, this);
    }

    ~DisplayRunner() { Shutdown(); }

    DisplayRunner(const DisplayRunner&) = delete;
    DisplayRunner& operator=(const DisplayRunner&) = delete;

    bool Submit(HWND target, UINT message, DWORD hz) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_ || busy_) return false;
            busy_ = true;
            target_ = target;
            message_ = message;
            hz_ = hz;
        }
        cv_.notify_one();
        return true;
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
            HWND target = nullptr;
            UINT message = 0;
            DWORD hz = 0;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this] { return stopping_ || busy_; });
                // Уже начатую смену режима доводим до конца даже при выходе.
                if (stopping_ && !busy_) return;
                target = target_;
                message = message_;
                hz = hz_;
            }

            const std::wstring device = PrimaryDisplayDevice();
            LONG code = DISP_CHANGE_FAILED;
            const ApplyResult result = device.empty()
                ? ApplyResult::Failed
                : ApplyFrequencyBlocking(device, hz, code);

            {
                std::lock_guard<std::mutex> lock(mutex_);
                busy_ = false;
            }

            if (target && IsWindow(target)) {
                PostMessageW(target, message, static_cast<WPARAM>(hz),
                             static_cast<LPARAM>(result));
            }
        }
    }

    std::thread worker_;
    std::mutex mutex_;
    std::condition_variable cv_;
    HWND target_ = nullptr;
    UINT message_ = 0;
    DWORD hz_ = 0;
    bool busy_ = false;
    bool stopping_ = false;
};

bool RunConfirmDialog(HINSTANCE instance, HWND owner, DWORD hz, DWORD revertHz,
                      int seconds);

// Общее состояние диалога подтверждения новой частоты.
struct ConfirmUi {
    HWND window = nullptr;
    HWND title = nullptr;
    HWND detail = nullptr;
    HWND countdown = nullptr;
    HWND keep = nullptr;
    HWND revert = nullptr;
    HFONT font = nullptr;
    HFONT titleFont = nullptr;
    UINT dpi = 96;
    int secondsLeft = 0;
    DWORD hz = 0;
    DWORD revertHz = 0;
    bool accepted = false;
};

ConfirmUi g_confirmUi;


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

// Иконка трея рисуется кодом: чёрный квадрат, рамка и «Hz» цветом темы.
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
    DrawTextW(dc, L"Hz", 2, &textRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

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
constexpr wchar_t kSettingsClass[] = L"IShz.Settings";

UINT g_showMessage = 0;       // RegisterWindowMessage — команда виджету
UINT g_taskbarCreated = 0;    // «TaskbarCreated» — Explorer перезапустился
bool g_exitHotkeyOk = false;  // Ctrl+Alt+Shift+Q зарегистрирована
bool g_safeHotkeyOk = false;  // Ctrl+Alt+Shift+R зарегистрирована

bool RunSettingsDialog(HINSTANCE instance, HWND anchor, Settings& settings);
bool ApplyDefenderExclusion(const std::wstring& dir, bool enable);
void SetAutostartValue(bool enabled);

class RunWidget {
public:
    explicit RunWidget(DisplayRunner& display) : display_(display) {}
    ~RunWidget() { Destroy(); }

    RunWidget(const RunWidget&) = delete;
    RunWidget& operator=(const RunWidget&) = delete;

    bool Create(HINSTANCE instance);
    void Destroy();

    // Живой предпросмотр цвета из диалога настроек (до нажатия «Сохранить»).
    void PreviewColor(int colorIndex);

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
    void RequestExit(HWND hwnd);

    void ShowContextMenu();
    void ShowTrayMenu();
    void AddTrayIcon();
    void RemoveTrayIcon();

    void Execute(int index);
    void OpenSettings();

    bool SubmitFrequency(DWORD hz, bool confirm);
    void RequestFrequency(DWORD hz);
    void ApplySafeFrequency();
    void OnDisplayResult(DWORD hz, ApplyResult result);
    void RefreshCurrentHz();
    void UpdateTrayTip();
    void ShowApplyError(DWORD hz, ApplyResult result);

    DisplayRunner& display_;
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
    ULONGLONG lastTrayToggle_ = 0;    // защита от двойного клика по трею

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

    // Состояние переключения частоты.
    bool switching_ = false;          // фоновая смена режима уже идёт
    bool pendingConfirm_ = false;     // новая частота ждёт подтверждения
    bool confirming_ = false;         // открыт диалог подтверждения
    bool safePending_ = false;        // нажали «вернуть 60 Гц» во время смены
    bool forceSafeOnRevert_ = false;  // откат должен вернуть именно 60 Гц
    bool exitAfterRevert_ = false;    // выйти после возврата на 60 Гц
    DWORD previousHz_ = 0;            // частота до переключения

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

    // Текущая частота считается доверенной: при первом запуске она уже стоит
    // на экране, значит подтверждать её не нужно.
    g_currentHz = CurrentHz(PrimaryDisplayDevice());
    g_settings.trustedMask |= TrustBit(g_currentHz);

    AddTrayIcon();
    g_exitHotkeyOk =
        RegisterHotKey(panel_, kExitHotkeyId, MOD_CONTROL | MOD_ALT | MOD_SHIFT, 'Q') != FALSE;
    g_safeHotkeyOk =
        RegisterHotKey(panel_, kSafeHotkeyId, MOD_CONTROL | MOD_ALT | MOD_SHIFT, 'R') != FALSE;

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
    for (int row = 0; row < kRowCount; ++row) {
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

    int rowHeight = Px(38);
    const int totalWithBase =
        kRowCount * rowHeight + (kRowCount - 1) * layout_.gap + 2 * layout_.pad;
    if (totalWithBase > availableHeight) {
        rowHeight = (availableHeight - 2 * layout_.pad -
                     (kRowCount - 1) * layout_.gap) / kRowCount;
    }
    layout_.rowH = std::clamp(rowHeight, Px(20), Px(46));

    layout_.panelW = Px(68);
    layout_.panelH = kRowCount * layout_.rowH +
                     (kRowCount - 1) * layout_.gap + 2 * layout_.pad;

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
    for (int i = 0; i < kRowCount; ++i) {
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
    const RECT first = RowRect(kFirstCommand);
    const RECT last = RowRect(kLastCommand);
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
    const bool frequency = (index >= kFirstCommand && index <= kLastCommand);
    const bool current = frequency && kPresetHz[index - kFirstCommand] == g_currentHz;

    // Текущая частота залита цветом темы целиком — её видно с одного взгляда.
    FillSolid(dc, row, (hovered || current) ? accent_.bright : accent_.base);

    RECT face = ShrinkRect(row, std::max(1, layout_.border));
    HBRUSH fill = current ? accent_.base
                          : (pressed ? accent_.pressed
                                     : (hovered ? accent_.hover : blackBrush_));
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

    SetTextColor(dc, current ? kBlack
                             : ((pressed || hovered) ? accent_.brightColor
                                                     : accent_.baseColor));

    if (index == kSettingsRow) {
        DrawGear(dc, face, (pressed || hovered) ? accent_.brightColor : accent_.baseColor);
        return;
    }

    if (frequency) {
        const std::wstring label =
            std::to_wstring(kPresetHz[index - kFirstCommand]);
        RECT textRect = face;
        DrawTextW(dc, label.c_str(), -1, &textRect,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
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

    for (int i = 0; i < kRowCount; ++i) {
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

    for (int i = 0; i < kRowCount; ++i) {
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

        if (i + 1 < kRowCount) {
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
    if (g_currentHz != 0) {
        wsprintfW(data.szTip,
                  UiEnglish()
                      ? L"Ivan Susanin (ISHz) — %lu Hz · LMB: show/hide, RMB: menu"
                      : L"Ivan Susanin (ISHz) — %lu Гц · ЛКМ: показать/скрыть, ПКМ: меню",
                  g_currentHz);
    } else {
        wcscpy_s(data.szTip,
                 Tr(L"Ivan Susanin (ISHz) — ЛКМ: показать/скрыть, ПКМ: меню",
                    L"Ivan Susanin (ISHz) — LMB: show/hide, RMB: menu"));
    }

    if (Shell_NotifyIconW(NIM_ADD, &data)) trayAdded_ = true;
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

    wchar_t header[64] = {};
    if (g_currentHz != 0) {
        wsprintfW(header,
                  UiEnglish() ? L"Current refresh rate: %lu Hz"
                              : L"Текущая частота: %lu Гц",
                  g_currentHz);
    } else {
        wcscpy_s(header, Tr(L"Текущая частота: неизвестна",
                            L"Current refresh rate: unknown"));
    }
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, header);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTraySafe,
                Tr(L"Вернуть 60 Гц", L"Back to 60 Hz"));
    if (g_currentHz == kSafeHz) {
        EnableMenuItem(menu, kTraySafe, MF_BYCOMMAND | MF_GRAYED);
    }
    // Быстрое переключение на остальные частоты прямо из трея.
    for (int slot = 1; slot < kPresetCount; ++slot) {
        wchar_t item[32] = {};
        wsprintfW(item, UiEnglish() ? L"%lu Hz" : L"%lu Гц", kPresetHz[slot]);
        AppendMenuW(menu, MF_STRING, kTrayHzBase + slot, item);
        if (g_currentHz == kPresetHz[slot]) {
            EnableMenuItem(menu, kTrayHzBase + slot, MF_BYCOMMAND | MF_GRAYED);
        }
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayToggle,
                visible_ ? Tr(L"Скрыть виджет", L"Hide widget")
                         : Tr(L"Показать виджет", L"Show widget"));
    AppendMenuW(menu, MF_STRING, kTraySettings, Tr(L"Настройки…", L"Settings…"));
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

    if (command >= static_cast<UINT>(kTrayHzBase) &&
        command < static_cast<UINT>(kTrayHzBase + kPresetCount)) {
        RequestFrequency(kPresetHz[command - kTrayHzBase]);
        return;
    }

    switch (command) {
    case kTraySafe: ApplySafeFrequency(); break;
    case kTrayToggle: ToggleVisibility(); break;
    case kTraySettings: ShowWidget(); OpenSettings(); break;
    case kTrayExit: RequestExit(panel_); break;
    default: break;
    }
}

void RunWidget::ShowContextMenu() {
    if (!panel_) return;

    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    wchar_t header[64] = {};
    if (g_currentHz != 0) {
        wsprintfW(header,
                  UiEnglish() ? L"Current refresh rate: %lu Hz"
                              : L"Текущая частота: %lu Гц",
                  g_currentHz);
    } else {
        wcscpy_s(header, Tr(L"Текущая частота: неизвестна",
                            L"Current refresh rate: unknown"));
    }
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, header);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuSafe,
                Tr(L"Вернуть 60 Гц", L"Back to 60 Hz"));
    if (g_currentHz == kSafeHz) {
        EnableMenuItem(menu, kMenuSafe, MF_BYCOMMAND | MF_GRAYED);
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuSettings, Tr(L"Настройки…", L"Settings…"));
    if (g_settings.tray) {
        AppendMenuW(menu, MF_STRING, kMenuHide,
                    Tr(L"Скрыть в трей", L"Hide to tray"));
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
    case kMenuSafe: ApplySafeFrequency(); break;
    case kMenuSettings: OpenSettings(); break;
    case kMenuHide: HideWidget(); break;
    case kMenuExit: RequestExit(panel_); break;
    default: break;
    }
}

void RunWidget::Execute(int index) {
    if (index < kFirstCommand || index > kLastCommand) return;
    RequestFrequency(kPresetHz[index - kFirstCommand]);
}

bool RunWidget::SubmitFrequency(DWORD hz, bool confirm) {
    if (!panel_) return false;
    if (!display_.Submit(panel_, kDisplayResultMessage, hz)) return false;

    switching_ = true;
    pendingConfirm_ = confirm && !IsTrusted(hz);
    previousHz_ = g_currentHz != 0 ? g_currentHz : CurrentHz(PrimaryDisplayDevice());
    if (previousHz_ == 0) previousHz_ = kSafeHz;
    return true;
}

void RunWidget::RequestFrequency(DWORD hz) {
    if (SlotForHz(hz) < 0 || hz == g_currentHz) return;
    if (switching_) return;

    if (!SubmitFrequency(hz, true)) {
        MessageBoxW(panel_,
                    Tr(L"Предыдущее переключение ещё выполняется. Подождите секунду.",
                       L"The previous switch is still in progress. Wait a second."),
                    kWindowTitle, MB_OK | MB_ICONINFORMATION);
    }
}

// Аварийный возврат на 60 Гц: Ctrl+Alt+Shift+R или пункт меню.
// 60 Гц считается безопасной частотой и никогда не требует подтверждения.
void RunWidget::ApplySafeFrequency() {
    if (switching_) {
        safePending_ = true;
        return;
    }
    if (confirming_) {
        // Закрываем диалог, а откат направим сразу на 60 Гц.
        forceSafeOnRevert_ = true;
        if (g_confirmUi.window && IsWindow(g_confirmUi.window)) {
            PostMessageW(g_confirmUi.window, WM_CLOSE, 0, 0);
        }
        return;
    }
    if (g_currentHz == kSafeHz) return;
    SubmitFrequency(kSafeHz, false);
}

// Единый безопасный выход: если идёт смена или открыт диалог подтверждения,
// сначала возвращаем 60 Гц и только потом закрываем панель.
void RunWidget::RequestExit(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    if (confirming_) {
        exitAfterRevert_ = true;
        forceSafeOnRevert_ = true;
        if (g_confirmUi.window && IsWindow(g_confirmUi.window)) {
            PostMessageW(g_confirmUi.window, WM_CLOSE, 0, 0);
        }
    } else if (switching_) {
        exitAfterRevert_ = true;
        safePending_ = true;
    } else {
        DestroyWindow(hwnd);
    }
}

void RunWidget::ShowApplyError(DWORD hz, ApplyResult result) {
    std::wstring text = UiEnglish()
        ? L"Could not switch the refresh rate to " + std::to_wstring(hz) + L" Hz."
        : L"Не удалось переключить частоту на " + std::to_wstring(hz) + L" Гц.";
    if (result == ApplyResult::Unsupported) {
        text += Tr(L"\n\nДрайвер не сообщает такую частоту для текущего разрешения.",
                   L"\n\nThe driver does not report this refresh rate for the current resolution.");
    } else if (result == ApplyResult::TestFailed) {
        text += Tr(L"\n\nWindows отклонила режим на проверке CDS_TEST.\n"
                   L"Экран остался как был.",
                   L"\n\nWindows rejected the mode during the CDS_TEST check.\n"
                   L"The display was left unchanged.");
    } else {
        text += Tr(L"\n\nРежим не применён. Экран остался как был.",
                   L"\n\nThe mode was not applied. The display was left unchanged.");
    }
    MessageBoxW(panel_, text.c_str(), kWindowTitle, MB_OK | MB_ICONWARNING);
}

void RunWidget::RefreshCurrentHz() {
    const DWORD hz = CurrentHz(PrimaryDisplayDevice());
    if (hz != 0) g_currentHz = hz;

    if (panel_) InvalidateRect(panel_, nullptr, FALSE);
    if (banner_ && IsWindowVisible(banner_)) InvalidateRect(banner_, nullptr, FALSE);
    UpdateTrayTip();
}

void RunWidget::UpdateTrayTip() {
    if (!trayAdded_ || !panel_) return;

    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = panel_;
    data.uID = 1;
    data.uFlags = NIF_TIP;
    if (g_currentHz != 0) {
        wsprintfW(data.szTip,
                  UiEnglish()
                      ? L"Ivan Susanin (ISHz) — %lu Hz · LMB: show/hide, RMB: menu"
                      : L"Ivan Susanin (ISHz) — %lu Гц · ЛКМ: показать/скрыть, ПКМ: меню",
                  g_currentHz);
    } else {
        wcscpy_s(data.szTip,
                 Tr(L"Ivan Susanin (ISHz) — ЛКМ: показать/скрыть, ПКМ: меню",
                    L"Ivan Susanin (ISHz) — LMB: show/hide, RMB: menu"));
    }
    Shell_NotifyIconW(NIM_MODIFY, &data);
}

void RunWidget::OnDisplayResult(DWORD hz, ApplyResult result) {
    const bool needConfirm = pendingConfirm_;
    switching_ = false;
    pendingConfirm_ = false;
    RefreshCurrentHz();

    // Ctrl+Alt+Shift+R (или аварийный выход) во время смены — возвращаем 60 Гц.
    if (safePending_) {
        safePending_ = false;
        forceSafeOnRevert_ = false;
        if (result != ApplyResult::Ok) ShowApplyError(hz, result);
        if (g_currentHz != kSafeHz) SubmitFrequency(kSafeHz, false);
    } else if (result != ApplyResult::Ok) {
        ShowApplyError(hz, result);
    } else if (needConfirm) {
        confirming_ = true;
        const bool keep = RunConfirmDialog(instance_, panel_, hz, previousHz_, 10);
        confirming_ = false;

        if (keep) {
            TrustFrequency(hz);
            RefreshCurrentHz();
        } else {
            // Не подтвердили (таймаут, Esc, «Вернуть») — прежняя частота обратно.
            const DWORD revert = forceSafeOnRevert_
                ? kSafeHz
                : (previousHz_ != 0 ? previousHz_ : kSafeHz);
            forceSafeOnRevert_ = false;
            if (revert != hz && g_currentHz != revert) {
                SubmitFrequency(revert, false);
            }
        }
    }

    // Аварийный выход откладывали до завершения отката — теперь можно выйти.
    if (exitAfterRevert_ && !switching_) {
        exitAfterRevert_ = false;
        if (panel_) DestroyWindow(panel_);
    }
}

void RunWidget::OpenSettings() {
    if (!panel_) return;
    // Не открываем второй диалог поверх уже открытого (трей, повторный клик)
    // и не мешаем окну подтверждения частоты.
    if (settingsOpen_ || confirming_) return;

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

    // Язык применяется сразу после «Сохранить»: следующие сообщения и
    // подсказки уже на новом языке.
    g_settings.language = draft.language == 1 ? 1 : 0;

    // Defender: состояние меняется только по реальному результату PowerShell.
    if (draft.defender != g_settings.defender) {
        if (!ApplyDefenderExclusion(g_exeDir, draft.defender)) {
            draft.defender = g_settings.defender;
            MessageBoxW(nullptr,
                        draft.defender
                            ? Tr(L"Не удалось удалить папку из исключений Windows Defender.\n"
                                 L"Возможно, запрос прав администратора был отменён.",
                                 L"Could not remove the folder from Windows Defender exclusions.\n"
                                 L"The administrator prompt may have been cancelled.")
                            : Tr(L"Не удалось добавить папку в исключения Windows Defender.\n"
                                 L"Возможно, запрос прав администратора был отменён.",
                                 L"Could not add the folder to Windows Defender exclusions.\n"
                                 L"The administrator prompt may have been cancelled."),
                        kWindowTitle, MB_OK | MB_ICONWARNING);
        }
    }

    if (draft.autostart != g_settings.autostart) {
        SetAutostartValue(draft.autostart);
    }

    g_settings = draft;
    g_settings.hasPosition = true;
    SaveConfig();

    ApplyTheme();
    // Пересчёт баннера и ширины панели: подписи могли сменить язык.
    RefreshLayout(true, 0);
    UpdateTrayTip();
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
    // Команда от повторного запуска exe, ярлыка или скрипта.
    if (g_showMessage != 0 && message == g_showMessage) {
        switch (wParam) {
        case kCmdSafe:
            ShowWidget();
            ApplySafeFrequency();
            break;
        case kCmdSettings:
            ShowWidget();
            OpenSettings();
            break;
        case kCmdExit:
            RequestExit(hwnd);
            break;
        case kCmdHide:
            HideWidget();
            break;
        case kCmdFrequency:
            ShowWidget();
            RequestFrequency(static_cast<DWORD>(lParam));
            break;
        case kCmdShow:
        default:
            ShowWidget();
            break;
        }
        return 0;
    }
    // Explorer перезапустился — возвращаем иконку в трей.
    if (g_taskbarCreated != 0 && message == g_taskbarCreated) {
        trayAdded_ = false;
        AddTrayIcon();
        return 0;
    }
    // Фоновый поток закончил смену режима.
    if (message == kDisplayResultMessage) {
        OnDisplayResult(static_cast<DWORD>(wParam),
                        static_cast<ApplyResult>(static_cast<int>(lParam)));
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
        if (event == WM_LBUTTONUP) {
            // Двойной клик не должен мигать панелью: второе WM_LBUTTONUP
            // в пределах системного интервала игнорируем.
            const ULONGLONG now = GetTickCount64();
            if (lastTrayToggle_ == 0 ||
                now - lastTrayToggle_ >= static_cast<ULONGLONG>(GetDoubleClickTime())) {
                lastTrayToggle_ = now;
                ToggleVisibility();
            }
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
            hovered >= kFirstCommand && hovered <= kLastCommand;

        // В промежутках между кнопками не сбрасываем подсветку последней.
        if (!overCommand && open_ && inCommands &&
            hoverRow_ >= kFirstCommand && hoverRow_ <= kLastCommand) {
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
            if (pressed >= kFirstCommand && pressed <= kLastCommand) {
                Execute(pressed);
            } else if (pressed == kSettingsRow) {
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
        if (wParam == kExitHotkeyId) {
            RequestExit(hwnd);
        } else if (wParam == kSafeHotkeyId) {
            ApplySafeFrequency();
        }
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
        RefreshCurrentHz();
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
        UnregisterHotKey(hwnd, kSafeHotkeyId);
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
constexpr wchar_t kRunValue[] = L"IShz";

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
constexpr int kIdColor     = 2001;
constexpr int kIdAutostart = 2002;
constexpr int kIdTray      = 2003;
constexpr int kIdDefender  = 2004;
constexpr int kIdSave      = 2005;
constexpr int kIdCancel    = 2006;
constexpr int kIdLanguage  = 2007;
constexpr int kIdAbout     = 2008;

void RunAboutDialog(HINSTANCE instance, HWND owner);

struct SettingsUi {
    HWND window = nullptr;
    HWND heading = nullptr;
    HWND about = nullptr;
    HWND colorLabel = nullptr;
    HWND combo = nullptr;
    HWND languageLabel = nullptr;
    HWND languageCombo = nullptr;
    HWND autostart = nullptr;
    HWND tray = nullptr;
    HWND defender = nullptr;
    HWND hint = nullptr;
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

void CreateSettingsFonts() {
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
        g_settingsUi.heading, g_settingsUi.about, g_settingsUi.colorLabel,
        g_settingsUi.combo, g_settingsUi.languageLabel, g_settingsUi.languageCombo,
        g_settingsUi.autostart, g_settingsUi.tray,
        g_settingsUi.defender, g_settingsUi.hint,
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

void LayoutSettings(HWND window) {
    RECT client{};
    GetClientRect(window, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;

    const int margin = SettingsScale(20);
    const int checkHeight = SettingsScale(24);
    const int footerHeight = SettingsScale(32);

    int y = SettingsScale(16);
    const int aboutWidth = SettingsScale(112);
    const int aboutX = width - margin - aboutWidth;
    MoveWindow(g_settingsUi.heading, margin, y,
               std::max(SettingsScale(120), aboutX - margin - SettingsScale(8)),
               SettingsScale(26), TRUE);
    MoveWindow(g_settingsUi.about, aboutX, SettingsScale(12), aboutWidth,
               SettingsScale(28), TRUE);

    y = SettingsScale(66);
    MoveWindow(g_settingsUi.colorLabel, margin, y, width - 2 * margin,
               SettingsScale(18), TRUE);

    y += SettingsScale(22);
    // Высота CBS_DROPDOWNLIST включает и раскрытый список: без запаса
    // выпадающее меню получается нулевой высоты и не открывается.
    MoveWindow(g_settingsUi.combo, margin, y, width - 2 * margin,
               SettingsScale(26 + kColorCount * 22), TRUE);

    y = SettingsScale(126);
    MoveWindow(g_settingsUi.languageLabel, margin, y, width - 2 * margin,
               SettingsScale(18), TRUE);

    y += SettingsScale(20);
    MoveWindow(g_settingsUi.languageCombo, margin, y, width - 2 * margin,
               SettingsScale(26 + 2 * 22), TRUE);

    y = SettingsScale(188);
    MoveWindow(g_settingsUi.autostart, margin, y, width - 2 * margin,
               checkHeight, TRUE);
    y += SettingsScale(34);
    MoveWindow(g_settingsUi.tray, margin, y, width - 2 * margin,
               checkHeight, TRUE);
    y += SettingsScale(34);
    MoveWindow(g_settingsUi.defender, margin, y, width - 2 * margin,
               checkHeight, TRUE);

    y += SettingsScale(34);
    MoveWindow(g_settingsUi.hint, margin, y, width - 2 * margin,
               SettingsScale(140), TRUE);

    const int saveWidth = SettingsScale(120);
    const int cancelWidth = SettingsScale(104);
    const int footerY = height - margin - footerHeight;
    MoveWindow(g_settingsUi.save,
               width - margin - cancelWidth - SettingsScale(8) - saveWidth,
               footerY, saveWidth, footerHeight, TRUE);
    MoveWindow(g_settingsUi.cancel, width - margin - cancelWidth, footerY,
               cancelWidth, footerHeight, TRUE);
}

void CreateSettingsControls(HWND window, HINSTANCE instance) {
    auto makeStatic = [&](const wchar_t* text, DWORD style) {
        return CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | style,
                               0, 0, 0, 0, window, nullptr, instance, nullptr);
    };

    g_settingsUi.heading = makeStatic(
        Tr(L"Настройки Ivan Susanin (ISHz)", L"Ivan Susanin (ISHz) settings"),
        SS_LEFT | SS_NOPREFIX);
    g_settingsUi.about = CreateWindowExW(
        0, L"BUTTON", Tr(L"О программе", L"About"),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdAbout)), instance, nullptr);
    g_settingsUi.colorLabel = makeStatic(
        Tr(L"Цвет контуров и цифр:", L"Outline and digit color:"),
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

    // Подпись двуязычная, пункты списка — всегда «Русский» и «English».
    g_settingsUi.languageLabel = makeStatic(L"Язык / Language:",
                                            SS_LEFT | SS_NOPREFIX);
    g_settingsUi.languageCombo = CreateWindowExW(
        0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdLanguage)), instance, nullptr);
    SendMessageW(g_settingsUi.languageCombo, CB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>(L"Русский"));
    SendMessageW(g_settingsUi.languageCombo, CB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>(L"English"));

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
           L"Run at Windows sign-in (HKCU\\...\\Run)"), kIdAutostart);
    g_settingsUi.tray = makeCheck(
        Tr(L"Работа в трее: сворачивать после простоя",
           L"Tray mode: hide after idle"), kIdTray);
    g_settingsUi.defender = makeCheck(
        Tr(L"Добавить папку в исключения Windows Defender",
           L"Add the folder to Windows Defender exclusions"), kIdDefender);

    std::wstring hint;
    if (UiEnglish()) {
        hint =
            L"All settings (color, language, checkboxes, position) are stored in "
            L"config.ini next to IShz.exe.\n"
            L"Refresh rates: 60 / 144 / 165 / 180 Hz. Ctrl+Alt+Shift+R — back to "
            L"60 Hz, Ctrl+Alt+Shift+Q — exit.\n";
        if (!g_exitHotkeyOk && !g_safeHotkeyOk) {
            hint += L"Warning: the Ctrl+Alt+Shift+R and Ctrl+Alt+Shift+Q hotkeys "
                    L"are taken by another program. You can run IShz.exe --safe or "
                    L"--exit instead.\n";
        } else if (!g_safeHotkeyOk) {
            hint += L"Warning: the Ctrl+Alt+Shift+R hotkey is taken by another "
                    L"program. You can run IShz.exe --safe instead.\n";
        } else if (!g_exitHotkeyOk) {
            hint += L"Warning: the Ctrl+Alt+Shift+Q hotkey is taken by another "
                    L"program. You can run IShz.exe --exit instead.\n";
        }
        hint += L"The Defender exclusion is added and removed through PowerShell — "
                L"Windows will ask for administrator rights.";
    } else {
        hint =
            L"Все настройки (цвет, галочки, позиция) хранятся в config.ini рядом с "
            L"IShz.exe.\n"
            L"Частоты: 60 / 144 / 165 / 180 Гц. Ctrl+Alt+Shift+R — вернуть 60 Гц, "
            L"Ctrl+Alt+Shift+Q — выход.\n";
        if (!g_exitHotkeyOk && !g_safeHotkeyOk) {
            hint += L"Внимание: горячие клавиши Ctrl+Alt+Shift+R и Ctrl+Alt+Shift+Q "
                    L"заняты другой программой. Вместо них можно запускать "
                    L"IShz.exe --safe или --exit.\n";
        } else if (!g_safeHotkeyOk) {
            hint += L"Внимание: горячая клавиша Ctrl+Alt+Shift+R занята другой "
                    L"программой. Вместо неё можно запускать IShz.exe --safe.\n";
        } else if (!g_exitHotkeyOk) {
            hint += L"Внимание: горячая клавиша Ctrl+Alt+Shift+Q занята другой "
                    L"программой. Вместо неё можно запускать IShz.exe --exit.\n";
        }
        hint += L"Исключение Defender добавляется и снимается через PowerShell — "
                L"Windows запросит права администратора.";
    }
    g_settingsUi.hint = makeStatic(hint.c_str(), SS_LEFT | SS_NOPREFIX);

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

    SendMessageW(g_settingsUi.combo, CB_SETCURSEL,
                 static_cast<WPARAM>(std::clamp(settings->colorIndex, 0, kColorCount - 1)),
                 0);
    SendMessageW(g_settingsUi.languageCombo, CB_SETCURSEL,
                 static_cast<WPARAM>(settings->language == 1 ? 1 : 0), 0);
    SendMessageW(g_settingsUi.autostart, BM_SETCHECK,
                 settings->autostart ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_settingsUi.tray, BM_SETCHECK,
                 settings->tray ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_settingsUi.defender, BM_SETCHECK,
                 settings->defender ? BST_CHECKED : BST_UNCHECKED, 0);
}

void ReadSettingsFromUi() {
    Settings* settings = g_settingsUi.settings;
    if (!settings) return;

    const LRESULT selection = SendMessageW(g_settingsUi.combo, CB_GETCURSEL, 0, 0);
    if (selection >= 0 && selection < kColorCount) {
        settings->colorIndex = static_cast<int>(selection);
    }
    const LRESULT languageSelection =
        SendMessageW(g_settingsUi.languageCombo, CB_GETCURSEL, 0, 0);
    if (languageSelection == 0 || languageSelection == 1) {
        settings->language = static_cast<int>(languageSelection);
    }
    settings->autostart =
        SendMessageW(g_settingsUi.autostart, BM_GETCHECK, 0, 0) == BST_CHECKED;
    settings->tray =
        SendMessageW(g_settingsUi.tray, BM_GETCHECK, 0, 0) == BST_CHECKED;
    settings->defender =
        SendMessageW(g_settingsUi.defender, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

LRESULT CALLBACK SettingsProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE:
        CreateSettingsControls(window, GetModuleHandleW(nullptr));
        CreateSettingsFonts();
        ApplySettingsFonts();
        FillSettingsFromState();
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

    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        const HWND control = reinterpret_cast<HWND>(lParam);
        SetBkMode(dc, TRANSPARENT);
        if (control == g_settingsUi.hint) SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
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
        case kIdAbout:
            RunAboutDialog(GetModuleHandleW(nullptr), window);
            return 0;
        case kIdSave:
            ReadSettingsFromUi();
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

    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        if (dc) {
            RECT line{SettingsScale(20), SettingsScale(52),
                      SettingsScale(20) + (SettingsScale(470) - SettingsScale(40)),
                      SettingsScale(54)};
            HBRUSH brush = CreateSolidBrush(GetSysColor(COLOR_HIGHLIGHT));
            if (brush) {
                FillRect(dc, &line, brush);
                DeleteObject(brush);
            }
        }
        EndPaint(window, &paint);
        return 0;
    }

    case WM_CLOSE:
        DestroyWindow(window);
        return 0;

    case WM_DESTROY:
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
    g_settingsUi.dpi = MonitorDpi(
        MonitorFromWindow(anchor ? anchor : GetForegroundWindow(),
                          MONITOR_DEFAULTTONEAREST));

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

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    // Панель виджета — topmost, поэтому диалог тоже topmost: он всегда
    // остаётся выше панели и баннера.
    const DWORD exStyle = WS_EX_CONTROLPARENT | WS_EX_TOPMOST;

    RECT rect{0, 0, SettingsScale(470), SettingsScale(520)};
    AdjustWindowRectEx(&rect, style, FALSE, exStyle);
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;

    int x = 0;
    int y = 0;
    RECT anchorRect{};
    if (anchor && GetWindowRect(anchor, &anchorRect)) {
        x = anchorRect.left - width - SettingsScale(12);
        y = anchorRect.top + ((anchorRect.bottom - anchorRect.top) - height) / 2;
    }

    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (GetMonitorInfoW(
            MonitorFromWindow(anchor ? anchor : GetForegroundWindow(),
                              MONITOR_DEFAULTTONEAREST),
            &monitor)) {
        const RECT work = monitor.rcWork;
        if (x < work.left + SettingsScale(8)) x = work.left + SettingsScale(8);
        if (y < work.top + SettingsScale(8)) y = work.top + SettingsScale(8);
        if (x + width > work.right - SettingsScale(8)) {
            x = work.right - SettingsScale(8) - width;
        }
        if (y + height > work.bottom - SettingsScale(8)) {
            y = work.bottom - SettingsScale(8) - height;
        }
    }

    g_settingsUi.window = CreateWindowExW(
        exStyle, kSettingsClass,
        Tr(L"Настройки — Ivan Susanin (ISHz)", L"Settings — Ivan Susanin (ISHz)"),
        style, x, y, width, height, nullptr, nullptr, instance, nullptr);
    if (!g_settingsUi.window) {
        if (g_settingsUi.font &&
            g_settingsUi.font != static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT))) {
            DeleteObject(g_settingsUi.font);
        }
        if (g_settingsUi.headingFont && g_settingsUi.headingFont != g_settingsUi.font) {
            DeleteObject(g_settingsUi.headingFont);
        }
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

    if (g_settingsUi.font &&
        g_settingsUi.font != static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT))) {
        DeleteObject(g_settingsUi.font);
    }
    if (g_settingsUi.headingFont && g_settingsUi.headingFont != g_settingsUi.font) {
        DeleteObject(g_settingsUi.headingFont);
    }
    g_settingsUi.font = nullptr;
    g_settingsUi.headingFont = nullptr;

    return g_settingsUi.accepted;
}

// ----------------------------------------------------------------------------
//  Подтверждение новой частоты (10 секунд, затем автовозврат)
// ----------------------------------------------------------------------------
constexpr wchar_t kConfirmClass[] = L"IShz.Confirm";
constexpr int kIdConfirmKeep = 5001;
constexpr int kIdConfirmRevert = 5002;
constexpr UINT_PTR kConfirmTimer = 1;

int ConfirmScale(int value) {
    return MulDiv(value, static_cast<int>(g_confirmUi.dpi), 96);
}

void UpdateConfirmCountdown() {
    if (!g_confirmUi.countdown) return;

    wchar_t text[160] = {};
    if (g_confirmUi.secondsLeft > 0) {
        wsprintfW(text,
                  UiEnglish() ? L"Auto-revert to %lu Hz in %d s"
                              : L"Автовозврат на %lu Гц через %d с",
                  g_confirmUi.revertHz, g_confirmUi.secondsLeft);
    } else {
        wsprintfW(text,
                  UiEnglish() ? L"Reverting to %lu Hz…" : L"Возвращаем %lu Гц…",
                  g_confirmUi.revertHz);
    }
    SetWindowTextW(g_confirmUi.countdown, text);
}

void LayoutConfirm(HWND window) {
    RECT client{};
    GetClientRect(window, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    const int margin = ConfirmScale(22);

    MoveWindow(g_confirmUi.title, margin, ConfirmScale(18),
               width - 2 * margin, ConfirmScale(30), TRUE);
    MoveWindow(g_confirmUi.detail, margin, ConfirmScale(54),
               width - 2 * margin, ConfirmScale(46), TRUE);
    MoveWindow(g_confirmUi.countdown, margin, ConfirmScale(106),
               width - 2 * margin, ConfirmScale(20), TRUE);

    const int buttonHeight = ConfirmScale(32);
    const int buttonY = height - margin - buttonHeight;
    const int revertWidth = ConfirmScale(150);
    const int keepWidth = ConfirmScale(170);
    MoveWindow(g_confirmUi.revert, width - margin - revertWidth, buttonY,
               revertWidth, buttonHeight, TRUE);
    MoveWindow(g_confirmUi.keep,
               width - margin - revertWidth - ConfirmScale(8) - keepWidth,
               buttonY, keepWidth, buttonHeight, TRUE);
}

void CreateConfirmFonts() {
    const HFONT stock = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    if (g_confirmUi.titleFont && g_confirmUi.titleFont != g_confirmUi.font &&
        g_confirmUi.titleFont != stock) {
        DeleteObject(g_confirmUi.titleFont);
    }
    g_confirmUi.titleFont = nullptr;
    if (g_confirmUi.font && g_confirmUi.font != stock) {
        DeleteObject(g_confirmUi.font);
    }
    g_confirmUi.font = nullptr;

    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, metrics.cbSize, &metrics, 0)) {
        LOGFONTW font = metrics.lfMessageFont;
        font.lfHeight = MulDiv(font.lfHeight, static_cast<int>(g_confirmUi.dpi), 96);
        g_confirmUi.font = CreateFontIndirectW(&font);
    }
    if (!g_confirmUi.font) {
        g_confirmUi.font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    }

    LOGFONTW title{};
    title.lfHeight = -ConfirmScale(18);
    title.lfWeight = FW_BOLD;
    title.lfCharSet = DEFAULT_CHARSET;
    title.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(title.lfFaceName, L"Segoe UI");
    g_confirmUi.titleFont = CreateFontIndirectW(&title);
    if (!g_confirmUi.titleFont) g_confirmUi.titleFont = g_confirmUi.font;
}

void ApplyConfirmFonts() {
    if (g_confirmUi.title) {
        SendMessageW(g_confirmUi.title, WM_SETFONT,
                     reinterpret_cast<WPARAM>(g_confirmUi.titleFont), TRUE);
    }
    const HWND regular[] = {
        g_confirmUi.detail, g_confirmUi.countdown,
        g_confirmUi.keep, g_confirmUi.revert
    };
    for (HWND control : regular) {
        if (!control) continue;
        SendMessageW(control, WM_SETFONT,
                     reinterpret_cast<WPARAM>(g_confirmUi.font), TRUE);
    }
}

void CreateConfirmControls(HWND window, HINSTANCE instance) {
    auto makeStatic = [&](const wchar_t* text, DWORD style) {
        return CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | style,
                               0, 0, 0, 0, window, nullptr, instance, nullptr);
    };

    wchar_t title[128] = {};
    wsprintfW(title, UiEnglish() ? L"Keep %lu Hz?" : L"Оставить частоту %lu Гц?",
              g_confirmUi.hz);

    wchar_t detail[320] = {};
    wsprintfW(detail,
              UiEnglish()
                  ? L"If the image looks fine, click \"Keep\".\n"
                    L"If the screen went dark, do nothing — %lu Hz will be restored."
                  : L"Если изображение в порядке — нажмите «Оставить».\n"
                    L"Если экран погас — ничего не делайте, вернётся %lu Гц.",
              g_confirmUi.revertHz);

    wchar_t keepText[64] = {};
    wsprintfW(keepText, UiEnglish() ? L"Keep %lu Hz" : L"Оставить %lu Гц",
              g_confirmUi.hz);
    wchar_t revertText[64] = {};
    wsprintfW(revertText, UiEnglish() ? L"Revert to %lu Hz" : L"Вернуть %lu Гц",
              g_confirmUi.revertHz);

    g_confirmUi.title = makeStatic(title, SS_LEFT | SS_NOPREFIX);
    g_confirmUi.detail = makeStatic(detail, SS_LEFT | SS_NOPREFIX);
    g_confirmUi.countdown = makeStatic(L"", SS_LEFT | SS_NOPREFIX);

    g_confirmUi.keep = CreateWindowExW(
        0, L"BUTTON", keepText,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdConfirmKeep)),
        instance, nullptr);
    g_confirmUi.revert = CreateWindowExW(
        0, L"BUTTON", revertText,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdConfirmRevert)),
        instance, nullptr);

    ApplyConfirmFonts();
    UpdateConfirmCountdown();
}

LRESULT CALLBACK ConfirmProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE:
        CreateConfirmFonts();
        CreateConfirmControls(window, GetModuleHandleW(nullptr));
        LayoutConfirm(window);
        SetFocus(g_confirmUi.keep);
        SetTimer(window, kConfirmTimer, 1000, nullptr);
        return 0;

    case WM_SIZE:
        LayoutConfirm(window);
        return 0;

    case WM_DPICHANGED: {
        g_confirmUi.dpi = HIWORD(wParam);
        CreateConfirmFonts();
        ApplyConfirmFonts();
        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
        if (suggested) {
            SetWindowPos(window, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    }

    case WM_TIMER:
        if (wParam == kConfirmTimer) {
            if (g_confirmUi.secondsLeft > 0) --g_confirmUi.secondsLeft;
            if (g_confirmUi.secondsLeft <= 0) {
                KillTimer(window, kConfirmTimer);
                DestroyWindow(window);
            } else {
                UpdateConfirmCountdown();
            }
        }
        return 0;

    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        const HWND control = reinterpret_cast<HWND>(lParam);
        SetBkMode(dc, TRANSPARENT);
        if (control == g_confirmUi.countdown) {
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
        }
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }

    case WM_COMMAND:
        if (LOWORD(wParam) == kIdConfirmKeep) {
            g_confirmUi.accepted = true;
            DestroyWindow(window);
        } else if (LOWORD(wParam) == kIdConfirmRevert ||
                   LOWORD(wParam) == IDCANCEL) {
            DestroyWindow(window);
        }
        return 0;

    case WM_CLOSE:
        DestroyWindow(window);
        return 0;

    case WM_DESTROY:
        KillTimer(window, kConfirmTimer);
        g_confirmUi.window = nullptr;
        return 0;

    default:
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool RunConfirmDialog(HINSTANCE instance, HWND owner, DWORD hz, DWORD revertHz,
                      int seconds) {
    if (revertHz == 0) revertHz = kSafeHz;

    g_confirmUi = ConfirmUi{};
    g_confirmUi.hz = hz;
    g_confirmUi.revertHz = revertHz;
    g_confirmUi.secondsLeft = std::max(1, seconds);
    // Окно показываем на основном мониторе — по его DPI и масштабируем.
    const HMONITOR primaryMonitor =
        MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    g_confirmUi.dpi = MonitorDpi(primaryMonitor);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = ConfirmProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(
        static_cast<INT_PTR>(COLOR_BTNFACE + 1));
    wc.lpszClassName = kConfirmClass;
    wc.hIcon = LoadAppIcon(instance, GetSystemMetrics(SM_CXICON),
                           GetSystemMetrics(SM_CYICON));
    wc.hIconSm = LoadAppIcon(instance, GetSystemMetrics(SM_CXSMICON),
                             GetSystemMetrics(SM_CYSMICON));
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    const DWORD style = WS_POPUP | WS_BORDER;
    const DWORD exStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW;

    RECT rect{0, 0, ConfirmScale(500), ConfirmScale(210)};
    AdjustWindowRectEx(&rect, style, FALSE, exStyle);
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;

    // Всегда по центру основного монитора — даже если виджет у края экрана
    // или перетащен на второй монитор: частота меняется именно на основном.
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    RECT work{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    if (GetMonitorInfoW(primaryMonitor, &monitor)) {
        work = monitor.rcWork;
    }
    const int x = work.left + ((work.right - work.left) - width) / 2;
    const int y = work.top + ((work.bottom - work.top) - height) / 2;

    if (owner) EnableWindow(owner, FALSE);
    g_confirmUi.window = CreateWindowExW(
        exStyle, kConfirmClass,
        Tr(L"Ivan Susanin (ISHz) — подтверждение частоты",
           L"Ivan Susanin (ISHz) — refresh rate confirmation"),
        style, x, y, width, height, owner, nullptr, instance, nullptr);
    if (!g_confirmUi.window) {
        if (owner) EnableWindow(owner, TRUE);
        return false;
    }

    ShowWindow(g_confirmUi.window, SW_SHOWNORMAL);
    SetWindowPos(g_confirmUi.window, HWND_TOPMOST, x, y, width, height,
                 SWP_SHOWWINDOW);
    UpdateWindow(g_confirmUi.window);
    SetForegroundWindow(g_confirmUi.window);
    SetFocus(g_confirmUi.keep);

    MSG message{};
    for (;;) {
        if (!g_confirmUi.window || !IsWindow(g_confirmUi.window)) break;
        const BOOL result = GetMessageW(&message, nullptr, 0, 0);
        if (result <= 0) {
            if (result == 0) PostQuitMessage(0);
            break;
        }
        if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE) {
            DestroyWindow(g_confirmUi.window);
            continue;
        }
        if (IsDialogMessageW(g_confirmUi.window, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    if (g_confirmUi.window && IsWindow(g_confirmUi.window)) {
        DestroyWindow(g_confirmUi.window);
    }
    g_confirmUi.window = nullptr;

    if (g_confirmUi.font &&
        g_confirmUi.font != static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT))) {
        DeleteObject(g_confirmUi.font);
    }
    if (g_confirmUi.titleFont && g_confirmUi.titleFont != g_confirmUi.font) {
        DeleteObject(g_confirmUi.titleFont);
    }
    g_confirmUi.font = nullptr;
    g_confirmUi.titleFont = nullptr;

    if (owner) {
        EnableWindow(owner, TRUE);
        // Панель не должна забирать фокус у игры.
        ShowWindow(owner, SW_SHOWNOACTIVATE);
    }

    return g_confirmUi.accepted;
}

// ----------------------------------------------------------------------------
//  О программе
// ----------------------------------------------------------------------------
constexpr wchar_t kAboutClass[] = L"IShz.About";
constexpr int kIdAboutOk = 4001;
constexpr int kIdAboutCopy = 4002;
constexpr UINT_PTR kAboutCopyTimer = 1;
constexpr wchar_t kAboutVersion[] = L"v1.0";
constexpr wchar_t kAboutReleaseDateRu[] = L"19 декабря 2026 г.";
constexpr wchar_t kAboutReleaseDateEn[] = L"December 19, 2026";
constexpr wchar_t kAboutAuthor[] = L"IVANCARDAN";
constexpr wchar_t kAboutEmail[] = L"ivancardans@gmail.com";
constexpr wchar_t kAboutStartedBy[] = L"DeepSeek 1017";
constexpr wchar_t kAboutImprovedBy[] = L"DeepSeek 1214";
constexpr int kAboutRowCount = 7;

struct AboutUi {
    HWND window = nullptr;
    HWND title = nullptr;
    HWND subtitle = nullptr;
    HWND labels[kAboutRowCount]{};
    HWND values[kAboutRowCount]{};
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
    const HFONT stock = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    if (g_aboutUi.titleFont && g_aboutUi.titleFont != g_aboutUi.font &&
        g_aboutUi.titleFont != g_aboutUi.labelFont && g_aboutUi.titleFont != stock) {
        DeleteObject(g_aboutUi.titleFont);
    }
    g_aboutUi.titleFont = nullptr;
    if (g_aboutUi.labelFont && g_aboutUi.labelFont != g_aboutUi.font &&
        g_aboutUi.labelFont != stock) {
        DeleteObject(g_aboutUi.labelFont);
    }
    g_aboutUi.labelFont = nullptr;
    if (g_aboutUi.font && g_aboutUi.font != stock) {
        DeleteObject(g_aboutUi.font);
    }
    g_aboutUi.font = nullptr;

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
    for (int i = 3; i < kAboutRowCount; ++i) {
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

    g_aboutUi.title = makeStatic(L"Ivan Susanin (ISHz)", SS_LEFT | SS_NOPREFIX);
    g_aboutUi.subtitle = makeStatic(
        Tr(L"Портативный переключатель частоты обновления основного монитора",
           L"Portable refresh rate switcher for the primary monitor"),
        SS_LEFT | SS_NOPREFIX);

    const wchar_t* const labelTexts[kAboutRowCount] = {
        Tr(L"Название", L"Name"),
        Tr(L"Версия", L"Version"),
        Tr(L"Дата релиза", L"Release date"),
        Tr(L"Автор идеи", L"Idea by"),
        L"E-mail",
        Tr(L"Начинал", L"Started by"),
        Tr(L"Дорабатывал", L"Improved by")
    };
    const wchar_t* const valueTexts[kAboutRowCount] = {
        L"Ivan Susanin (ISHz)",
        kAboutVersion,
        Tr(kAboutReleaseDateRu, kAboutReleaseDateEn),
        kAboutAuthor,
        kAboutEmail,
        kAboutStartedBy,
        kAboutImprovedBy
    };
    for (int i = 0; i < kAboutRowCount; ++i) {
        g_aboutUi.labels[i] = makeStatic(labelTexts[i], SS_LEFT | SS_NOPREFIX);
        g_aboutUi.values[i] = makeStatic(valueTexts[i], SS_LEFT | SS_NOPREFIX);
    }

    g_aboutUi.copyEmail = CreateWindowExW(
        0, L"BUTTON", Tr(L"Копировать", L"Copy"),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdAboutCopy)), instance, nullptr);

    g_aboutUi.footer = makeStatic(
        Tr(L"Сборка: portable · C++17 · Win32 / GDI · 60 / 144 / 165 / 180 Гц",
           L"Build: portable · C++17 · Win32 / GDI · 60 / 144 / 165 / 180 Hz"),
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

    // 7 строк (добавлены «Начинал» и «Дорабатывал») + футер.
    RECT rect{0, 0, AboutScale(560), AboutScale(400)};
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
        Tr(L"О программе — Ivan Susanin (ISHz)", L"About — Ivan Susanin (ISHz)"),
        style, x, y, width, height, owner, nullptr, instance, nullptr);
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
// Разбор командной строки: ключи для ярлыков и скриптов. Без ключей —
// обычный показ панели (как двойной клик по exe).
struct LaunchCommand {
    WPARAM code = kCmdShow;
    DWORD hz = 0;
};

LaunchCommand ParseCommandLine() {
    LaunchCommand command;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return command;

    for (int i = 1; i < argc; ++i) {
        std::wstring arg = argv[i];
        std::transform(arg.begin(), arg.end(), arg.begin(), [](wchar_t ch) {
            return static_cast<wchar_t>(towlower(ch));
        });
        if (arg == L"--safe" || arg == L"-safe" || arg == L"/safe" ||
            arg == L"--60" || arg == L"-60" || arg == L"/60") {
            command.code = kCmdSafe;
            command.hz = kSafeHz;
            continue;
        }
        if (arg == L"--settings" || arg == L"-settings" || arg == L"/settings") {
            command.code = kCmdSettings;
            command.hz = 0;
            continue;
        }
        if (arg == L"--exit" || arg == L"-exit" || arg == L"/exit" ||
            arg == L"--quit" || arg == L"-quit" || arg == L"/quit") {
            command.code = kCmdExit;
            command.hz = 0;
            continue;
        }
        if (arg == L"--hide" || arg == L"-hide" || arg == L"/hide") {
            command.code = kCmdHide;
            command.hz = 0;
            continue;
        }
        // Частота числом: --144, -144, /144 или просто 144.
        size_t start = 0;
        while (start < arg.size() && (arg[start] == L'-' || arg[start] == L'/')) ++start;
        const std::wstring digits = arg.substr(start);
        if (digits.empty() || digits.size() > 4 ||
            !std::all_of(digits.begin(), digits.end(),
                         [](wchar_t ch) { return ch >= L'0' && ch <= L'9'; })) {
            continue;
        }
        const DWORD hz = static_cast<DWORD>(wcstoul(digits.c_str(), nullptr, 10));
        if (hz == kSafeHz) {
            command.code = kCmdSafe;
            command.hz = hz;
        } else if (SlotForHz(hz) >= 0) {
            command.code = kCmdFrequency;
            command.hz = hz;
        }
    }
    LocalFree(argv);
    return command;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    EnableDpiAwareness();
    const LaunchCommand launch = ParseCommandLine();

    g_exeDir = DirectoryOf(ExePath());
    g_showMessage = RegisterWindowMessageW(kShowMessageName);
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    LoadConfig();

    // Один экземпляр виджета: второй просто передаёт команду первому и выходит.
    SetLastError(0);
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    const bool alreadyRunning = mutex && GetLastError() == ERROR_ALREADY_EXISTS;
    if (alreadyRunning) {
        HWND existing = FindWindowW(kPanelClass, kWindowTitle);
        if (!existing) existing = FindWindowW(kPanelClass, nullptr);
        if (existing && g_showMessage) {
            PostMessageW(existing, g_showMessage, launch.code,
                         static_cast<LPARAM>(launch.hz));
        }
        CloseHandle(mutex);
        return 0;
    }
    if (launch.code == kCmdExit) {
        // Виджет ещё не запущен — выходить нечему.
        if (mutex) {
            ReleaseMutex(mutex);
            CloseHandle(mutex);
        }
        return 0;
    }

    // Синхронизируем реестр с сохранённой галочкой (только если есть config.ini,
    // чтобы свежая portable-копия не снимала чужой автозапуск).
    if (g_configExists) SetAutostartValue(g_settings.autostart);

    DisplayRunner display;
    RunWidget widget(display);
    g_widget = &widget;

    if (!widget.Create(instance)) {
        display.Shutdown();
        if (mutex) {
            ReleaseMutex(mutex);
            CloseHandle(mutex);
        }
        return 1;
    }

    // Первый запуск: сразу создаём config.ini с реальной позицией панели.
    if (!g_configExists) SaveConfig();

    // Команда из командной строки при первом запуске: обрабатываем её уже
    // в цикле сообщений, как будто её прислал второй экземпляр.
    if (launch.code != kCmdShow && g_showMessage != 0) {
        if (HWND panel = FindWindowW(kPanelClass, kWindowTitle)) {
            PostMessageW(panel, g_showMessage, launch.code,
                         static_cast<LPARAM>(launch.hz));
        }
    }

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    widget.Destroy();
    display.Shutdown();
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    return 0;
}
