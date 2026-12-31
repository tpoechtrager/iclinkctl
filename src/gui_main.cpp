// Copyright 2026 Thomas Poechtrager
// SPDX-License-Identifier: GPL-2.0-only

#include "emergency.h"
#include "iclinkctl.h"
#include "schedule.h"

#include <atomic>
#include <chrono>
#include <cwchar>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <powrprof.h>
#include <shellapi.h>

namespace {

typedef std::chrono::steady_clock Clock;

static const wchar_t WindowClass[] = L"iclinkctl";
static const wchar_t SettingsClass[] = L"iclinkctl-settings";
static const wchar_t InstanceMutex[] = L"Local\\iclinkctl-gui";
static const wchar_t SettingsKey[] = L"Software\\iclinkctl\\GUI";
static const wchar_t RunKey[] =
  L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t RunValue[] = L"iclinkctl-gui";

static const UINT MessageRefresh = WM_APP + 1;
static const UINT MessageTray = WM_APP + 2;
static const UINT MessageShow = WM_APP + 3;
static const UINT TrayIconID = 1;
static const UINT MenuOpen = 100;
static const UINT MenuExit = 101;
static const UINT MenuRefreshBase = 200;
static const UINT MenuActionBase = 300;

static const DWORD MainStyle =
  WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
static const DWORD DialogStyle = WS_POPUP | WS_CAPTION | WS_SYSMENU;
static const int MainWidth = 544;
static const int MainHeight = 472;
static const int DialogWidth = 384;
static const int DialogHeight = 414;

static const unsigned RefreshIntervals[] = {250, 500, 1000, 2000};
static const unsigned RPMTolerance = 150;
static const unsigned UnknownPercent = 0xFFFF;
static const std::chrono::seconds HoldDelay(10);
static const std::chrono::seconds StaleLimit(10);
static const std::chrono::seconds ConnectRetry(5);
/* A recovery may rewrite the hub configuration, so keep attempts apart. */
static const std::chrono::seconds RecoveryCooldown(90);
static const std::chrono::seconds FullSpeedDelay(3);
static const std::chrono::seconds FullSpeedRetry(30);
static const std::chrono::seconds CriticalDelay(10);
/* Still hot this long after an action: act again. */
static const std::chrono::minutes CriticalRepeat(5);
static const DWORD ShutdownTimeout = 30;

/* Client coordinates of every control, shared by painting and hit testing. */
static const RECT GearArea = {484, 20, 520, 56};
static const RECT TemperatureCard = {24, 80, 264, 172};
static const RECT RPMCard = {280, 80, 520, 172};
static const RECT PumpCard = {24, 184, 520, 320};
static const RECT SliderTrack = {44, 240, 500, 246};
static const RECT SliderHit = {34, 228, 510, 260};
static const RECT HoldBox = {44, 281, 62, 299};
static const RECT HoldHit = {44, 275, 230, 305};
static const RECT ApplyButton = {336, 272, 500, 308};
static const RECT TimedCard = {24, 332, 520, 436};
static const RECT TimedBox = {44, 350, 62, 368};
static const RECT TimedHit = {44, 344, 220, 374};
static const RECT StartField = {90, 386, 166, 418};
static const RECT EndField = {206, 386, 282, 418};
static const RECT SpeedField = {382, 386, 446, 418};

static const RECT RefreshField = {200, 52, 360, 84};
static const RECT TrayBox = {24, 140, 42, 158};
static const RECT TopmostBox = {24, 174, 42, 192};
static const RECT AutostartBox = {24, 208, 42, 226};
static const RECT TrayHit = {24, 134, 376, 164};
static const RECT TopmostHit = {24, 168, 376, 198};
static const RECT AutostartHit = {24, 202, 376, 232};
static const RECT FullSpeedBox = {24, 282, 42, 300};
static const RECT FullSpeedHit = {24, 276, 376, 306};
static const RECT ActionField = {200, 314, 360, 346};
static const RECT CancelButton = {168, 362, 258, 396};
static const RECT SaveButton = {270, 362, 360, 396};

/* Stored in the registry; do not renumber. */
enum CriticalAction {
  ACTION_NONE,
  ACTION_SHUTDOWN,
  ACTION_STANDBY
};

static const wchar_t *const ActionNames[] = {
  L"Do nothing", L"Shut down", L"Standby"
};

enum Field {
  NO_FIELD,
  START_FIELD,
  END_FIELD,
  SPEED_FIELD
};

struct Colors {
  COLORREF background;
  COLORREF card;
  COLORREF border;
  COLORREF text;
  COLORREF secondary;
  COLORREF accent;
  COLORREF success;
  COLORREF track;
};

/*
 * The worker thread owns the USB device. It shares only the atomics and the
 * mutex-protected status text with the window thread.
 */
struct Shared {
  std::atomic<bool> stopping;
  std::atomic<bool> connected;
  std::atomic<bool> busy;
  std::atomic<bool> holdTarget;
  std::atomic<bool> holdResume;
  std::atomic<bool> timedMode;
  std::atomic<bool> timedRunning;
  std::atomic<unsigned> timedStart;
  std::atomic<unsigned> timedEnd;
  std::atomic<unsigned> timedPercent;
  std::atomic<unsigned> targetPercent;
  std::atomic<bool> fullSpeedGuard;
  std::atomic<bool> emergency;
  std::atomic<unsigned> criticalAction;
  std::atomic<unsigned> updateInterval;
  std::atomic<unsigned> temperature;
  std::atomic<unsigned> rpm;
  std::atomic<int> request;
  std::mutex statusMutex;
  std::wstring statusText;
};

struct Gui {
  HWND window;
  Shared shared;
  std::thread worker;
  UINT taskbarCreated;
  bool dark;
  bool dragging;
  bool sliderEdited;
  bool hiddenToTray;
  bool minimizeToTray;
  bool alwaysOnTop;
  bool autostart;
  unsigned sliderPercent;
  Field focus;
  std::wstring input;
};

struct SettingsDialog {
  Gui *gui;
  HWND window;
  unsigned interval;
  bool minimizeToTray;
  bool alwaysOnTop;
  bool autostart;
  bool fullSpeedGuard;
  unsigned criticalAction;
};

unsigned readSetting(const wchar_t *name, unsigned fallback,
                     unsigned maximum) {
  DWORD value = 0;
  DWORD size = sizeof(value);
  const LSTATUS status = RegGetValueW(
    HKEY_CURRENT_USER, SettingsKey, name, RRF_RT_REG_DWORD, nullptr,
    &value, &size);
  return status == ERROR_SUCCESS && value <= maximum
         ? static_cast<unsigned>(value) : fallback;
}

void writeSetting(const wchar_t *name, unsigned value) {
  const DWORD data = value;
  RegSetKeyValueW(HKEY_CURRENT_USER, SettingsKey, name, REG_DWORD, &data,
                  sizeof(data));
}

bool autostartEnabled() {
  return RegGetValueW(HKEY_CURRENT_USER, RunKey, RunValue, RRF_RT_REG_SZ,
                      nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

void setAutostart(bool enabled) {
  if (!enabled) {
    RegDeleteKeyValueW(HKEY_CURRENT_USER, RunKey, RunValue);
    return;
  }
  wchar_t executable[MAX_PATH];
  const DWORD length = GetModuleFileNameW(nullptr, executable, MAX_PATH);
  std::wstring command = L"\"";
  command.append(executable, length);
  command += L"\" --tray";
  RegSetKeyValueW(
    HKEY_CURRENT_USER, RunKey, RunValue, REG_SZ, command.c_str(),
    static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
}

void loadSettings(Gui *gui) {
  Shared &shared = gui->shared;
  const unsigned interval = readSetting(L"UpdateInterval", 500, 2000);
  shared.updateInterval.store(interval < 250 ? 500 : interval);
  gui->minimizeToTray = readSetting(L"MinimizeToTray", 1, 1) != 0;
  gui->alwaysOnTop = readSetting(L"AlwaysOnTop", 1, 1) != 0;
  gui->autostart = autostartEnabled();
  shared.holdTarget.store(readSetting(L"HoldTarget", 1, 1) != 0);
  shared.fullSpeedGuard.store(readSetting(L"FullSpeedGuard", 1, 1) != 0);
  shared.criticalAction.store(
    readSetting(L"CriticalAction", ACTION_NONE, ACTION_STANDBY));
  shared.timedMode.store(readSetting(L"TimedMode", 0, 1) != 0);
  shared.timedStart.store(readSetting(L"TimedStart", 22 * 60, 24 * 60 - 1));
  shared.timedEnd.store(readSetting(L"TimedEnd", 7 * 60, 24 * 60 - 1));
  shared.timedPercent.store(readSetting(L"TimedPercent", 100, 100));
  const unsigned target = readSetting(L"TargetPercent", UnknownPercent, 100);
  shared.targetPercent.store(target);
  gui->sliderPercent = target == UnknownPercent ? 100 : target;
}

Colors colors(bool dark) {
  if (dark) {
    return Colors{RGB(18, 18, 20), RGB(29, 29, 32), RGB(52, 52, 58),
                  RGB(242, 242, 245), RGB(150, 150, 160),
                  RGB(86, 156, 255), RGB(77, 196, 144), RGB(61, 61, 67)};
  }
  return Colors{RGB(243, 244, 247), RGB(255, 255, 255), RGB(214, 217, 224),
                RGB(28, 30, 34), RGB(105, 110, 120),
                RGB(25, 103, 210), RGB(28, 140, 90), RGB(200, 204, 213)};
}

bool usesDarkMode() {
  DWORD value = 1;
  DWORD size = sizeof(value);
  const LSTATUS status = RegGetValueW(
    HKEY_CURRENT_USER,
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
    L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
  return status == ERROR_SUCCESS && value == 0;
}

void applyTitleBarTheme(HWND window, bool dark) {
  const BOOL value = dark ? TRUE : FALSE;
  DwmSetWindowAttribute(window, 20, &value, sizeof(value));
}

void showTrayIcon(Gui *gui) {
  NOTIFYICONDATAW data = {};
  data.cbSize = sizeof(data);
  data.hWnd = gui->window;
  data.uID = TrayIconID;
  data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
  data.uCallbackMessage = MessageTray;
  data.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
  lstrcpynW(data.szTip, L"iclinkctl", ARRAYSIZE(data.szTip));
  Shell_NotifyIconW(NIM_ADD, &data);
}

void removeTrayIcon(Gui *gui) {
  NOTIFYICONDATAW data = {};
  data.cbSize = sizeof(data);
  data.hWnd = gui->window;
  data.uID = TrayIconID;
  Shell_NotifyIconW(NIM_DELETE, &data);
}

void applyTopmost(Gui *gui) {
  SetWindowPos(gui->window, gui->alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
               0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
}

void showMainWindow(Gui *gui) {
  removeTrayIcon(gui);
  gui->hiddenToTray = false;
  ShowWindow(gui->window, SW_SHOW);
  ShowWindow(gui->window, SW_RESTORE);
  applyTopmost(gui);
  SetForegroundWindow(gui->window);
}

void hideToTray(Gui *gui) {
  showTrayIcon(gui);
  gui->hiddenToTray = true;
  ShowWindow(gui->window, SW_HIDE);
}

void showTrayMenu(Gui *gui) {
  HMENU menu = CreatePopupMenu();
  AppendMenuW(menu, MF_STRING, MenuOpen, L"Open");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, MenuExit, L"Exit");
  POINT point;
  GetCursorPos(&point);
  SetForegroundWindow(gui->window);
  const UINT command = TrackPopupMenu(
    menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0,
    gui->window, nullptr);
  DestroyMenu(menu);
  if (command == MenuOpen)
    showMainWindow(gui);
  else if (command == MenuExit)
    DestroyWindow(gui->window);
}

void setStatus(Gui *gui, const std::string &text) {
  {
    std::lock_guard<std::mutex> lock(gui->shared.statusMutex);
    gui->shared.statusText.assign(text.begin(), text.end());
  }
  PostMessageW(gui->window, MessageRefresh, 0, 0);
}

unsigned roundedPercent(unsigned rpm) {
  const unsigned percent = iclinkctl::percentFromRPM(rpm);
  return ((percent + 2) / 5) * 5;
}

bool matchesPercent(unsigned rpm, unsigned percent) {
  const unsigned expected = iclinkctl::expectedRPM(percent);
  return rpm <= expected + RPMTolerance && expected <= rpm + RPMTolerance;
}

bool timedWindowOpen(const Shared &shared) {
  if (!shared.timedMode.load())
    return false;
  SYSTEMTIME now;
  GetLocalTime(&now);
  return iclinkctl::inTimeWindow(
    static_cast<unsigned>(now.wHour * 60 + now.wMinute),
    shared.timedStart.load(), shared.timedEnd.load());
}

/*
 * Shutdown forces applications to close, since a hung one must not keep a hot
 * machine running. It can be aborted with `shutdown /a` during the timeout.
 */
bool runCriticalAction(unsigned action) {
  HANDLE token;
  if (!OpenProcessToken(GetCurrentProcess(),
                        TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
    return false;
  TOKEN_PRIVILEGES privileges = {};
  privileges.PrivilegeCount = 1;
  privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
  if (LookupPrivilegeValueW(nullptr, L"SeShutdownPrivilege",
                            &privileges.Privileges[0].Luid))
    AdjustTokenPrivileges(token, FALSE, &privileges, 0, nullptr, nullptr);
  CloseHandle(token);

  if (action == ACTION_STANDBY)
    return SetSuspendState(FALSE, FALSE, FALSE) != 0;
  wchar_t message[] =
    L"iclinkctl: the coolant is at 60 \u00B0C or more. "
    L"Run \"shutdown /a\" to abort.";
  return InitiateSystemShutdownExW(
    nullptr, message, ShutdownTimeout, /*bForceAppsClosed=*/TRUE,
    /*bRebootAfterShutdown=*/FALSE,
    SHTDN_REASON_MAJOR_HARDWARE | SHTDN_REASON_FLAG_PLANNED) != 0;
}

struct Link {
  Link()
    : errors(0),
      fullSpeed(iclinkctl::FullSpeedTemperature, iclinkctl::FullSpeedRelease,
                FullSpeedDelay),
      critical(iclinkctl::CriticalTemperature, iclinkctl::CriticalRelease,
               CriticalDelay),
      acted(false) {}

  iclinkctl::Hub hub;
  Clock::time_point lastTemperature;
  Clock::time_point lastRPM;
  Clock::time_point lastPost;
  unsigned errors;
  iclinkctl::TemperatureLatch fullSpeed;
  iclinkctl::TemperatureLatch critical;
  Clock::time_point lastAction;
  bool acted;
};

/* Runs for every sample, so that a speed ramp does not delay the guards. */
void checkTemperature(Gui *gui, Link *link, unsigned temperature) {
  Shared &shared = gui->shared;
  const Clock::time_point now = Clock::now();

  bool emergency = false;
  if (shared.fullSpeedGuard.load())
    emergency = link->fullSpeed.update(temperature, now);
  else
    link->fullSpeed.reset();
  if (shared.emergency.exchange(emergency) != emergency)
    PostMessageW(gui->window,
                 emergency ? MessageShow : MessageRefresh, 0, 0);

  const unsigned action = shared.criticalAction.load();
  if (action == ACTION_NONE) {
    link->critical.reset();
    return;
  }
  if (!link->critical.update(temperature, now)
      || (link->acted && now - link->lastAction < CriticalRepeat))
    return;
  link->acted = true;
  link->lastAction = now;
  if (!runCriticalAction(action))
    setStatus(gui, "coolant critical; shutdown or standby failed");
}

/* Poll once and publish the sample. Returns false on a transport error. */
bool pollDevice(Gui *gui, Link *link, std::string *error) {
  iclinkctl::Frame frame;
  bool timedOut = false;
  if (!link->hub.poll(&frame, &timedOut, error)) {
    ++link->errors;
    return false;
  }
  link->errors = 0;
  const Clock::time_point now = Clock::now();
  if (!timedOut && frame.usable) {
    const iclinkctl::Physical quantity = iclinkctl::physical(frame);
    if (quantity == iclinkctl::TEMPERATURE) {
      gui->shared.temperature.store(frame.value);
      link->lastTemperature = now;
      checkTemperature(gui, link, frame.value);
    } else if (quantity == iclinkctl::ROTATION) {
      gui->shared.rpm.store(frame.value);
      link->lastRPM = now;
    }
  }
  if (now - link->lastPost >= std::chrono::milliseconds(
        gui->shared.updateInterval.load())) {
    PostMessageW(gui->window, MessageRefresh, 0, 0);
    link->lastPost = now;
  }
  return true;
}

/*
 * Write a speed, keep the display live during the ramp, and verify the result.
 * Any failure leaves the pump at 100%.
 */
bool writePump(Gui *gui, Link *link, unsigned percent) {
  Shared &shared = gui->shared;
  std::string error;
  std::ostringstream applying;
  applying << "applying " << percent << "%";
  setStatus(gui, applying.str());

  const unsigned from = iclinkctl::percentFromRPM(shared.rpm.load());
  bool ok = link->hub.setPumpPercent(percent, &error);
  if (ok) {
    const Clock::time_point settled =
      Clock::now()
      + std::chrono::seconds(iclinkctl::rampSeconds(from, percent));
    while (!shared.stopping.load() && Clock::now() < settled) {
      if (!pollDevice(gui, link, &error))
        Sleep(200);
      /* Do not finish a slower ramp first. */
      if (percent < 100 && shared.emergency.load())
        return true;
    }
    if (shared.stopping.load())
      return true;
    uint16_t rpm = 0;
    ok = link->hub.readPump(3, &rpm, &error);
    if (ok && !matchesPercent(rpm, percent)) {
      ok = false;
      error = "verification failed";
    }
    if (ok) {
      shared.rpm.store(rpm);
      std::ostringstream verified;
      verified << percent << "% verified at " << rpm << " RPM";
      setStatus(gui, verified.str());
    }
  }
  if (!ok) {
    std::string restoreError;
    if (link->hub.setPumpPercent(100, &restoreError))
      setStatus(gui, error + "; restored 100%");
    else
      setStatus(gui, error + "; restore failed: " + restoreError);
  }
  link->lastRPM = link->lastTemperature = Clock::now();
  return ok;
}

void workerMain(Gui *gui) {
  Shared &shared = gui->shared;
  Link link;
  Clock::time_point nextFullSpeed;
  Clock::time_point nextConnect = Clock::now();
  Clock::time_point nextRecovery = Clock::now();
  Clock::time_point mismatchSince;
  /*
   * Set while the timer or the temperature guard overrides the target.
   * Persisted so that a restart afterwards still restores the speed.
   */
  bool overridden = readSetting(L"TimedApplied", 0, 1) != 0;
  unsigned timedWritten = UnknownPercent;
  bool holdSuspended = false;

  while (!shared.stopping.load()) {
    const bool timed = timedWindowOpen(shared);
    if (shared.timedRunning.exchange(timed) != timed)
      PostMessageW(gui->window, MessageRefresh, 0, 0);
    if (shared.holdResume.exchange(false))
      holdSuspended = false;

    if (!shared.connected.load()) {
      if (Clock::now() < nextConnect) {
        Sleep(100);
        continue;
      }
      std::string error;
      if (!link.hub.open(&error)) {
        setStatus(gui, error);
        nextConnect = Clock::now() + ConnectRetry;
        continue;
      }
      /* Probes first and writes only if the hub is not streaming. */
      if (!link.hub.ensureStreaming(&error)) {
        setStatus(gui, error);
        link.hub.close();
        nextConnect = Clock::now() + RecoveryCooldown;
        continue;
      }
      link.errors = 0;
      link.lastTemperature = link.lastRPM = Clock::now();
      timedWritten = UnknownPercent;
      shared.connected.store(true);
      setStatus(gui, "connected");
    }

    std::string error;
    if (!pollDevice(gui, &link, &error)) {
      setStatus(gui, error);
      Sleep(500);
    }
    const Clock::time_point now = Clock::now();
    if (link.errors >= 3 || now - link.lastTemperature > StaleLimit
        || now - link.lastRPM > StaleLimit) {
      link.hub.close();
      shared.connected.store(false);
      shared.temperature.store(0);
      shared.rpm.store(0);
      setStatus(gui, "connection lost, reconnecting");
      nextConnect = nextRecovery > now ? nextRecovery : now;
      nextRecovery = now + RecoveryCooldown;
      continue;
    }
    const unsigned rpm = shared.rpm.load();
    if (!rpm)
      continue;

    /* The device does not report its setting, so estimate it once. */
    if (shared.targetPercent.load() == UnknownPercent && !overridden) {
      shared.targetPercent.store(roundedPercent(rpm));
      writeSetting(L"TargetPercent", shared.targetPercent.load());
    }
    const unsigned target = shared.targetPercent.load();

    shared.busy.store(true);
    const int request = shared.request.exchange(-1);
    if (shared.emergency.load()) {
      if (!overridden) {
        overridden = true;
        writeSetting(L"TimedApplied", 1);
      }
      timedWritten = UnknownPercent;
      if (!matchesPercent(rpm, 100) && now >= nextFullSpeed) {
        writePump(gui, &link, 100);
        nextFullSpeed = Clock::now() + FullSpeedRetry;
      }
    } else if (timed) {
      const unsigned wanted = shared.timedPercent.load();
      if (wanted != timedWritten) {
        overridden = true;
        writeSetting(L"TimedApplied", 1);
        writePump(gui, &link, wanted);
        /* Do not retry a failed value in a loop; the pump is at 100%. */
        timedWritten = wanted;
      }
    } else if (overridden) {
      holdSuspended =
        !writePump(gui, &link, target == UnknownPercent ? 100 : target);
      /* An interrupted restore has to be repeated after the emergency. */
      if (!shared.emergency.load()) {
        overridden = false;
        writeSetting(L"TimedApplied", 0);
      }
      timedWritten = UnknownPercent;
      nextFullSpeed = Clock::time_point();
    } else if (request >= 0) {
      const unsigned percent = static_cast<unsigned>(request);
      shared.targetPercent.store(percent);
      writeSetting(L"TargetPercent", percent);
      holdSuspended = !writePump(gui, &link, percent);
    } else if (shared.holdTarget.load() && !holdSuspended
               && target != UnknownPercent && !matchesPercent(rpm, target)) {
      /* Ignore transients; only a lasting deviation is worth a write. */
      if (mismatchSince == Clock::time_point()) {
        mismatchSince = now;
      } else if (now - mismatchSince >= HoldDelay) {
        holdSuspended = !writePump(gui, &link, target);
        mismatchSince = Clock::time_point();
      }
    } else {
      mismatchSince = Clock::time_point();
    }
    if (shared.busy.exchange(false))
      PostMessageW(gui->window, MessageRefresh, 0, 0);
  }
}

void fillRectangle(HDC dc, const RECT &area, COLORREF color) {
  HBRUSH brush = CreateSolidBrush(color);
  FillRect(dc, &area, brush);
  DeleteObject(brush);
}

Gdiplus::Color opaque(COLORREF color) {
  return Gdiplus::Color(GetRValue(color), GetGValue(color),
                        GetBValue(color));
}

/*
 * Antialiased rounded rectangle; GDI's RoundRect leaves jagged edges. A
 * square with a diameter of its own size is drawn as a circle.
 */
void drawBox(HDC dc, const RECT &area, int diameter, COLORREF fill,
             COLORREF border) {
  Gdiplus::Graphics graphics(dc);
  graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
  /* Inset by half a pixel so that the one pixel border stays sharp. */
  const float left = area.left + 0.5f;
  const float top = area.top + 0.5f;
  const float width = static_cast<float>(area.right - area.left) - 1.0f;
  const float height = static_cast<float>(area.bottom - area.top) - 1.0f;
  float size = static_cast<float>(diameter);
  size = size > width ? width : size;
  size = size > height ? height : size;
  if (size <= 0.0f)
    return;

  Gdiplus::GraphicsPath path;
  path.AddArc(left, top, size, size, 180.0f, 90.0f);
  path.AddArc(left + width - size, top, size, size, 270.0f, 90.0f);
  path.AddArc(left + width - size, top + height - size, size, size,
              0.0f, 90.0f);
  path.AddArc(left, top + height - size, size, size, 90.0f, 90.0f);
  path.CloseFigure();
  const Gdiplus::SolidBrush brush(opaque(fill));
  const Gdiplus::Pen pen(opaque(border), 1.0f);
  graphics.FillPath(&brush, &path);
  graphics.DrawPath(&pen, &path);
}

/* Single line, vertically centered in `area`. */
void drawText(HDC dc, const std::wstring &text, const RECT &area, int size,
              int weight, COLORREF color, UINT align = DT_LEFT) {
  HFONT face = CreateFontW(
    size, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
    OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
    DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
  HGDIOBJ oldFont = SelectObject(dc, face);
  SetTextColor(dc, color);
  SetBkMode(dc, TRANSPARENT);
  RECT copy = area;
  DrawTextW(dc, text.c_str(), -1, &copy,
            align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
  SelectObject(dc, oldFont);
  DeleteObject(face);
}

void drawCheckbox(HDC dc, const RECT &area, bool checked,
                  const Colors &theme) {
  drawBox(dc, area, 5, checked ? theme.accent : theme.background,
          checked ? theme.accent : theme.secondary);
  if (checked)
    drawText(dc, L"\u2713", area, 15, FW_BOLD, RGB(255, 255, 255), DT_CENTER);
}

void drawButton(HDC dc, const RECT &area, const wchar_t *text, bool primary,
                bool enabled, const Colors &theme) {
  const COLORREF fill =
    !enabled ? theme.track : primary ? theme.accent : theme.card;
  drawBox(dc, area, 8, fill, primary || !enabled ? fill : theme.border);
  const COLORREF color =
    !enabled ? theme.secondary
    : primary ? RGB(255, 255, 255) : theme.text;
  drawText(dc, text, area, 15, FW_SEMIBOLD, color, DT_CENTER);
}

std::wstring clockText(unsigned minute) {
  std::wostringstream output;
  output << std::setfill(L'0') << std::setw(2) << minute / 60 << L":"
         << std::setw(2) << minute % 60;
  return output.str();
}

/* What the field shows while digits are being typed. */
std::wstring editText(Field field, const std::wstring &input) {
  if (field == SPEED_FIELD || input.size() < 3)
    return input;
  return input.substr(0, input.size() - 2) + L":"
         + input.substr(input.size() - 2);
}

void drawField(HDC dc, const Gui *gui, Field field, const RECT &area,
               const std::wstring &value, const Colors &theme) {
  const bool enabled = gui->shared.timedMode.load();
  const bool focused = gui->focus == field;
  drawBox(dc, area, 8, enabled ? theme.background : theme.card,
          focused ? theme.accent : theme.border);
  std::wstring text = value;
  if (focused && !gui->input.empty())
    text = editText(field, gui->input) + L"|";
  /* An accent colored value is selected: typing replaces it. */
  const COLORREF color =
    !enabled ? theme.secondary
    : focused && gui->input.empty() ? theme.accent : theme.text;
  drawText(dc, text, area, 16, FW_NORMAL, color, DT_CENTER);
}

void paintMain(Gui *gui, HDC dc) {
  Shared &shared = gui->shared;
  const Colors theme = colors(gui->dark);
  const RECT client = {0, 0, MainWidth, MainHeight};
  fillRectangle(dc, client, theme.background);

  drawText(dc, L"iclinkctl", RECT{24, 16, 320, 48}, 28, FW_SEMIBOLD,
           theme.text);
  drawText(dc, L"iCUE LINK SYSTEM HUB", RECT{24, 48, 320, 68}, 13,
           FW_NORMAL, theme.secondary);
  drawText(dc, L"\u2699", GearArea, 26, FW_NORMAL, theme.secondary,
           DT_CENTER);

  const unsigned temperature = shared.temperature.load();
  const unsigned rpm = shared.rpm.load();
  std::wostringstream temperatureText;
  std::wostringstream rpmText;
  if (temperature)
    temperatureText << temperature / 10 << L"." << temperature % 10;
  else
    temperatureText << L"--";
  temperatureText << L" \u00B0C";
  if (rpm)
    rpmText << rpm;
  else
    rpmText << L"--";
  rpmText << L" RPM";
  drawBox(dc, TemperatureCard, 12, theme.card, theme.border);
  drawBox(dc, RPMCard, 12, theme.card, theme.border);
  drawText(dc, L"COOLANT", RECT{44, 94, 240, 114}, 13, FW_SEMIBOLD,
           theme.secondary);
  const bool emergency = shared.emergency.load();
  drawText(dc, temperatureText.str(), RECT{44, 118, 250, 160}, 34,
           FW_SEMIBOLD, emergency ? RGB(232, 72, 72) : theme.text);
  drawText(dc, L"PUMP SPEED", RECT{300, 94, 500, 114}, 13, FW_SEMIBOLD,
           theme.secondary);
  drawText(dc, rpmText.str(), RECT{300, 118, 510, 160}, 34, FW_SEMIBOLD,
           theme.text);

  const bool connected = shared.connected.load();
  const bool busy = shared.busy.load() || shared.request.load() >= 0;
  const bool timed = shared.timedRunning.load();
  const bool enabled = connected && !busy && !timed && !emergency;
  const COLORREF sliderColor = enabled ? theme.accent : theme.secondary;

  drawBox(dc, PumpCard, 12, theme.card, theme.border);
  drawText(dc, L"Pump target", RECT{44, 198, 250, 224}, 17, FW_SEMIBOLD,
           theme.text);
  std::wostringstream percent;
  percent << gui->sliderPercent << L"%";
  drawText(dc, percent.str(), RECT{400, 198, 500, 224}, 17, FW_SEMIBOLD,
           sliderColor, DT_RIGHT);
  drawBox(dc, SliderTrack, 6, theme.track, theme.track);
  const int knob = SliderTrack.left + static_cast<int>(
    (SliderTrack.right - SliderTrack.left) * gui->sliderPercent / 100);
  if (knob > SliderTrack.left) {
    drawBox(dc, RECT{SliderTrack.left, SliderTrack.top, knob,
                     SliderTrack.bottom}, 6, sliderColor, sliderColor);
  }
  drawBox(dc, RECT{knob - 9, 234, knob + 9, 252}, 18, sliderColor,
          sliderColor);
  drawCheckbox(dc, HoldBox, shared.holdTarget.load(), theme);
  drawText(dc, L"Hold target speed", RECT{72, 275, 250, 305}, 15, FW_NORMAL,
           theme.text);
  const wchar_t *apply =
    !connected ? L"Not connected"
    : emergency ? L"Too hot: 100%"
    : busy ? L"Applying..."
    : timed ? L"Locked by timer" : L"Apply pump speed";
  drawButton(dc, ApplyButton, apply, /*primary=*/true, enabled, theme);

  const bool timedMode = shared.timedMode.load();
  const COLORREF label = timedMode ? theme.text : theme.secondary;
  drawBox(dc, TimedCard, 12, theme.card, theme.border);
  drawCheckbox(dc, TimedBox, timedMode, theme);
  drawText(dc, L"Timed mode", RECT{72, 344, 250, 374}, 17, FW_SEMIBOLD,
           theme.text);
  if (timedMode) {
    drawText(dc, timed ? L"Active now" : L"Waiting",
             RECT{300, 344, 500, 374}, 14, FW_SEMIBOLD,
             timed ? theme.success : theme.secondary, DT_RIGHT);
  }
  drawText(dc, L"From", RECT{44, 386, 86, 418}, 15, FW_NORMAL, label);
  drawField(dc, gui, START_FIELD, StartField,
            clockText(shared.timedStart.load()), theme);
  drawText(dc, L"to", RECT{166, 386, 206, 418}, 15, FW_NORMAL, label,
           DT_CENTER);
  drawField(dc, gui, END_FIELD, EndField,
            clockText(shared.timedEnd.load()), theme);
  drawText(dc, L"Speed", RECT{322, 386, 378, 418}, 15, FW_NORMAL, label);
  std::wostringstream timedPercent;
  timedPercent << shared.timedPercent.load();
  drawField(dc, gui, SPEED_FIELD, SpeedField, timedPercent.str(), theme);
  drawText(dc, L"%", RECT{456, 386, 480, 418}, 15, FW_NORMAL, label);

  std::wstring status;
  {
    std::lock_guard<std::mutex> lock(shared.statusMutex);
    status = shared.statusText;
  }
  drawText(dc, status, RECT{26, 442, 518, 464}, 13, FW_NORMAL,
           theme.secondary);
}

void paintSettings(SettingsDialog *dialog, HDC dc) {
  const Colors theme = colors(dialog->gui->dark);
  fillRectangle(dc, RECT{0, 0, DialogWidth, DialogHeight}, theme.background);
  drawText(dc, L"Display", RECT{24, 16, 360, 42}, 18, FW_SEMIBOLD,
           theme.text);
  drawText(dc, L"Refresh rate", RECT{24, 52, 190, 84}, 15, FW_NORMAL,
           theme.text);
  drawBox(dc, RefreshField, 8, theme.card, theme.border);
  std::wostringstream refresh;
  refresh << dialog->interval << L" ms";
  drawText(dc, refresh.str(), RECT{212, 52, 320, 84}, 15, FW_NORMAL,
           theme.text);
  drawText(dc, L"\u25BC", RECT{326, 52, 352, 84}, 11, FW_NORMAL,
           theme.secondary, DT_CENTER);

  drawText(dc, L"Behavior", RECT{24, 102, 360, 128}, 18, FW_SEMIBOLD,
           theme.text);
  drawCheckbox(dc, TrayBox, dialog->minimizeToTray, theme);
  drawText(dc, L"Minimize to notification area on close",
           RECT{52, 134, 376, 164}, 15, FW_NORMAL, theme.text);
  drawCheckbox(dc, TopmostBox, dialog->alwaysOnTop, theme);
  drawText(dc, L"Keep window always on top", RECT{52, 168, 376, 198}, 15,
           FW_NORMAL, theme.text);
  drawCheckbox(dc, AutostartBox, dialog->autostart, theme);
  drawText(dc, L"Start with Windows, minimized to tray",
           RECT{52, 202, 376, 232}, 15, FW_NORMAL, theme.text);

  drawText(dc, L"Coolant emergency", RECT{24, 244, 360, 270}, 18,
           FW_SEMIBOLD, theme.text);
  drawCheckbox(dc, FullSpeedBox, dialog->fullSpeedGuard, theme);
  drawText(dc, L"Full pump speed at 55 \u00B0C",
           RECT{52, 276, 376, 306}, 15, FW_NORMAL, theme.text);
  drawText(dc, L"At 60 \u00B0C", RECT{24, 314, 190, 346}, 15, FW_NORMAL,
           theme.text);
  drawBox(dc, ActionField, 8, theme.card, theme.border);
  drawText(dc, ActionNames[dialog->criticalAction],
           RECT{212, 314, 320, 346}, 15, FW_NORMAL, theme.text);
  drawText(dc, L"\u25BC", RECT{326, 314, 352, 346}, 11, FW_NORMAL,
           theme.secondary, DT_CENTER);

  drawButton(dc, CancelButton, L"Cancel", /*primary=*/false,
             /*enabled=*/true, theme);
  drawButton(dc, SaveButton, L"Save", /*primary=*/true,
             /*enabled=*/true, theme);
}

/* Paint into a bitmap and copy it once to avoid flicker. */
template <typename T>
void paintBuffered(HWND window, int width, int height, T *data,
                   void (*paint)(T *, HDC)) {
  PAINTSTRUCT paintStruct;
  HDC target = BeginPaint(window, &paintStruct);
  HDC dc = CreateCompatibleDC(target);
  HBITMAP bitmap = CreateCompatibleBitmap(target, width, height);
  HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
  paint(data, dc);
  BitBlt(target, 0, 0, width, height, dc, 0, 0, SRCCOPY);
  SelectObject(dc, oldBitmap);
  DeleteObject(bitmap);
  DeleteDC(dc);
  EndPaint(window, &paintStruct);
}

unsigned chooseRefresh(HWND owner, unsigned current) {
  HMENU menu = CreatePopupMenu();
  for (UINT i = 0; i < ARRAYSIZE(RefreshIntervals); ++i) {
    std::wostringstream label;
    label << RefreshIntervals[i] << L" ms";
    const UINT flags =
      MF_STRING | (RefreshIntervals[i] == current ? MF_CHECKED : 0);
    AppendMenuW(menu, flags, MenuRefreshBase + i, label.str().c_str());
  }
  POINT point = {RefreshField.left, RefreshField.bottom};
  ClientToScreen(owner, &point);
  const UINT selected = TrackPopupMenu(
    menu, TPM_RETURNCMD, point.x, point.y, 0, owner, nullptr);
  DestroyMenu(menu);
  return selected >= MenuRefreshBase
         ? RefreshIntervals[selected - MenuRefreshBase] : current;
}

unsigned chooseAction(HWND owner, unsigned current) {
  HMENU menu = CreatePopupMenu();
  for (UINT i = 0; i < ARRAYSIZE(ActionNames); ++i) {
    const UINT flags = MF_STRING | (i == current ? MF_CHECKED : 0);
    AppendMenuW(menu, flags, MenuActionBase + i, ActionNames[i]);
  }
  POINT point = {ActionField.left, ActionField.bottom};
  ClientToScreen(owner, &point);
  const UINT selected = TrackPopupMenu(
    menu, TPM_RETURNCMD, point.x, point.y, 0, owner, nullptr);
  DestroyMenu(menu);
  return selected >= MenuActionBase ? selected - MenuActionBase : current;
}

void saveDialog(SettingsDialog *dialog) {
  Gui *gui = dialog->gui;
  gui->shared.updateInterval.store(dialog->interval);
  gui->minimizeToTray = dialog->minimizeToTray;
  gui->alwaysOnTop = dialog->alwaysOnTop;
  gui->autostart = dialog->autostart;
  gui->shared.fullSpeedGuard.store(dialog->fullSpeedGuard);
  gui->shared.criticalAction.store(dialog->criticalAction);
  writeSetting(L"FullSpeedGuard", dialog->fullSpeedGuard ? 1 : 0);
  writeSetting(L"CriticalAction", dialog->criticalAction);
  writeSetting(L"UpdateInterval", dialog->interval);
  writeSetting(L"MinimizeToTray", dialog->minimizeToTray ? 1 : 0);
  writeSetting(L"AlwaysOnTop", dialog->alwaysOnTop ? 1 : 0);
  setAutostart(dialog->autostart);
  applyTopmost(gui);
}

void closeDialog(SettingsDialog *dialog) {
  /* Enable the owner first so that Windows can return focus to it. */
  EnableWindow(dialog->gui->window, TRUE);
  DestroyWindow(dialog->window);
}

LRESULT CALLBACK settingsProcedure(HWND window, UINT message,
                                   WPARAM parameter, LPARAM value) {
  SettingsDialog *dialog = reinterpret_cast<SettingsDialog *>(
    GetWindowLongPtrW(window, GWLP_USERDATA));
  if (message == WM_CREATE) {
    dialog = static_cast<SettingsDialog *>(
      reinterpret_cast<CREATESTRUCTW *>(value)->lpCreateParams);
    SetWindowLongPtrW(window, GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(dialog));
    dialog->window = window;
    applyTitleBarTheme(window, dialog->gui->dark);
    return 0;
  }
  if (!dialog)
    return DefWindowProcW(window, message, parameter, value);
  switch (message) {
  case WM_PAINT:
    paintBuffered(window, DialogWidth, DialogHeight, dialog, paintSettings);
    return 0;
  case WM_ERASEBKGND:
    return 1;
  case WM_LBUTTONDOWN: {
    const POINT point = {GET_X_LPARAM(value), GET_Y_LPARAM(value)};
    if (PtInRect(&RefreshField, point)) {
      dialog->interval = chooseRefresh(window, dialog->interval);
    } else if (PtInRect(&TrayHit, point)) {
      dialog->minimizeToTray = !dialog->minimizeToTray;
    } else if (PtInRect(&TopmostHit, point)) {
      dialog->alwaysOnTop = !dialog->alwaysOnTop;
    } else if (PtInRect(&AutostartHit, point)) {
      dialog->autostart = !dialog->autostart;
    } else if (PtInRect(&FullSpeedHit, point)) {
      dialog->fullSpeedGuard = !dialog->fullSpeedGuard;
    } else if (PtInRect(&ActionField, point)) {
      dialog->criticalAction = chooseAction(window, dialog->criticalAction);
    } else if (PtInRect(&CancelButton, point)) {
      closeDialog(dialog);
      return 0;
    } else if (PtInRect(&SaveButton, point)) {
      saveDialog(dialog);
      closeDialog(dialog);
      return 0;
    }
    InvalidateRect(window, nullptr, FALSE);
    return 0;
  }
  case WM_CLOSE:
    closeDialog(dialog);
    return 0;
  default:
    return DefWindowProcW(window, message, parameter, value);
  }
}

RECT windowRect(DWORD style, int width, int height) {
  RECT area = {0, 0, width, height};
  AdjustWindowRectEx(&area, style, FALSE, 0);
  return area;
}

void showSettings(Gui *gui) {
  SettingsDialog dialog = {};
  dialog.gui = gui;
  dialog.interval = gui->shared.updateInterval.load();
  dialog.minimizeToTray = gui->minimizeToTray;
  dialog.alwaysOnTop = gui->alwaysOnTop;
  dialog.autostart = gui->autostart;
  dialog.fullSpeedGuard = gui->shared.fullSpeedGuard.load();
  dialog.criticalAction = gui->shared.criticalAction.load();
  RECT owner;
  GetWindowRect(gui->window, &owner);
  const RECT size = windowRect(DialogStyle, DialogWidth, DialogHeight);
  const int width = size.right - size.left;
  const int height = size.bottom - size.top;
  HWND window = CreateWindowExW(
    0, SettingsClass, L"Settings", DialogStyle,
    (owner.left + owner.right - width) / 2,
    (owner.top + owner.bottom - height) / 2, width, height,
    gui->window, nullptr, GetModuleHandleW(nullptr), &dialog);
  if (!window)
    return;
  EnableWindow(gui->window, FALSE);
  ShowWindow(window, SW_SHOW);
  MSG message;
  while (IsWindow(window) && GetMessageW(&message, nullptr, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
}

/* Apply the typed digits to the focused field; invalid input is dropped. */
void commitField(Gui *gui) {
  Shared &shared = gui->shared;
  unsigned minute = 0;
  if (!gui->input.empty()) {
    if (gui->focus == SPEED_FIELD) {
      unsigned percent =
        static_cast<unsigned>(std::wcstoul(gui->input.c_str(), nullptr, 10));
      percent = percent > 100 ? 100 : percent;
      shared.timedPercent.store(percent);
      writeSetting(L"TimedPercent", percent);
    } else if (gui->focus != NO_FIELD
               && iclinkctl::parseClock(gui->input, &minute)) {
      const bool start = gui->focus == START_FIELD;
      (start ? shared.timedStart : shared.timedEnd).store(minute);
      writeSetting(start ? L"TimedStart" : L"TimedEnd", minute);
    }
  }
  gui->focus = NO_FIELD;
  gui->input.clear();
}

void dragSlider(Gui *gui, int x) {
  const int width = SliderTrack.right - SliderTrack.left;
  int offset = x - SliderTrack.left;
  offset = offset < 0 ? 0 : offset > width ? width : offset;
  gui->sliderPercent =
    static_cast<unsigned>((offset * 100 + width / 2) / width);
  gui->sliderEdited = true;
}

void click(Gui *gui, POINT point) {
  Shared &shared = gui->shared;
  const bool enabled = shared.connected.load() && !shared.busy.load()
                       && shared.request.load() < 0
                       && !shared.timedRunning.load()
                       && !shared.emergency.load();
  commitField(gui);
  SetFocus(gui->window);

  if (PtInRect(&GearArea, point)) {
    showSettings(gui);
  } else if (PtInRect(&SliderHit, point) && enabled) {
    gui->dragging = true;
    SetCapture(gui->window);
    dragSlider(gui, point.x);
  } else if (PtInRect(&HoldHit, point)) {
    const bool hold = !shared.holdTarget.load();
    shared.holdTarget.store(hold);
    shared.holdResume.store(true);
    writeSetting(L"HoldTarget", hold ? 1 : 0);
  } else if (PtInRect(&ApplyButton, point) && enabled) {
    shared.targetPercent.store(gui->sliderPercent);
    shared.request.store(static_cast<int>(gui->sliderPercent));
    gui->sliderEdited = false;
  } else if (PtInRect(&TimedHit, point)) {
    const bool timed = !shared.timedMode.load();
    shared.timedMode.store(timed);
    writeSetting(L"TimedMode", timed ? 1 : 0);
  } else if (shared.timedMode.load()) {
    if (PtInRect(&StartField, point))
      gui->focus = START_FIELD;
    else if (PtInRect(&EndField, point))
      gui->focus = END_FIELD;
    else if (PtInRect(&SpeedField, point))
      gui->focus = SPEED_FIELD;
  }
  InvalidateRect(gui->window, nullptr, FALSE);
}

void typeCharacter(Gui *gui, wchar_t character) {
  if (gui->focus == NO_FIELD)
    return;
  const size_t limit = gui->focus == SPEED_FIELD ? 3 : 4;
  if (character >= L'0' && character <= L'9') {
    if (gui->input.size() < limit)
      gui->input += character;
  } else if (character == VK_BACK) {
    if (!gui->input.empty())
      gui->input.erase(gui->input.size() - 1);
  } else if (character == VK_RETURN || character == VK_TAB) {
    commitField(gui);
  } else if (character == VK_ESCAPE) {
    gui->focus = NO_FIELD;
    gui->input.clear();
  }
  InvalidateRect(gui->window, nullptr, FALSE);
}

LRESULT CALLBACK windowProcedure(HWND window, UINT message,
                                 WPARAM parameter, LPARAM value) {
  Gui *gui = reinterpret_cast<Gui *>(
    GetWindowLongPtrW(window, GWLP_USERDATA));
  if (message == WM_CREATE) {
    gui = static_cast<Gui *>(
      reinterpret_cast<CREATESTRUCTW *>(value)->lpCreateParams);
    SetWindowLongPtrW(window, GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(gui));
    gui->window = window;
    gui->taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    loadSettings(gui);
    gui->dark = usesDarkMode();
    applyTitleBarTheme(window, gui->dark);
    applyTopmost(gui);
    gui->shared.statusText = L"connecting...";
    gui->worker = std::thread(workerMain, gui);
    return 0;
  }
  if (!gui)
    return DefWindowProcW(window, message, parameter, value);
  if (message == gui->taskbarCreated) {
    if (gui->hiddenToTray)
      showTrayIcon(gui);
    return 0;
  }
  switch (message) {
  case WM_PAINT:
    paintBuffered(window, MainWidth, MainHeight, gui, paintMain);
    return 0;
  case WM_ERASEBKGND:
    return 1;
  case WM_LBUTTONDOWN:
    click(gui, POINT{GET_X_LPARAM(value), GET_Y_LPARAM(value)});
    return 0;
  case WM_MOUSEMOVE:
    if (gui->dragging) {
      dragSlider(gui, GET_X_LPARAM(value));
      InvalidateRect(window, nullptr, FALSE);
    }
    return 0;
  case WM_LBUTTONUP:
    if (gui->dragging)
      ReleaseCapture();
    return 0;
  case WM_CAPTURECHANGED:
    gui->dragging = false;
    return 0;
  case WM_CHAR:
    typeCharacter(gui, static_cast<wchar_t>(parameter));
    return 0;
  case WM_KILLFOCUS:
    commitField(gui);
    InvalidateRect(window, nullptr, FALSE);
    return 0;
  case MessageRefresh: {
    const unsigned target = gui->shared.targetPercent.load();
    if (gui->shared.timedRunning.load())
      gui->sliderEdited = false;
    if (!gui->sliderEdited && !gui->dragging && target != UnknownPercent)
      gui->sliderPercent = target;
    InvalidateRect(window, nullptr, FALSE);
    return 0;
  }
  case WM_SETTINGCHANGE:
    gui->dark = usesDarkMode();
    applyTitleBarTheme(window, gui->dark);
    InvalidateRect(window, nullptr, FALSE);
    return 0;
  case WM_SIZE:
    if (parameter == SIZE_MINIMIZED && gui->minimizeToTray)
      hideToTray(gui);
    return 0;
  case WM_CLOSE:
    if (gui->minimizeToTray)
      hideToTray(gui);
    else
      DestroyWindow(window);
    return 0;
  case MessageTray:
    if (value == WM_LBUTTONUP)
      showMainWindow(gui);
    else if (value == WM_RBUTTONUP)
      showTrayMenu(gui);
    return 0;
  case MessageShow:
    showMainWindow(gui);
    return 0;
  case WM_DESTROY:
    commitField(gui);
    removeTrayIcon(gui);
    gui->shared.stopping.store(true);
    if (gui->worker.joinable())
      gui->worker.join();
    PostQuitMessage(0);
    return 0;
  default:
    return DefWindowProcW(window, message, parameter, value);
  }
}

void registerClass(HINSTANCE instance, const wchar_t *name,
                   WNDPROC procedure) {
  WNDCLASSW windowClass = {};
  windowClass.lpfnWndProc = procedure;
  windowClass.hInstance = instance;
  windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  windowClass.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
  windowClass.lpszClassName = name;
  RegisterClassW(&windowClass);
}

} // unnamed namespace

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int show) {
  /* A second instance could not claim the device; show the first instead. */
  CreateMutexW(nullptr, TRUE, InstanceMutex);
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    const HWND running = FindWindowW(WindowClass, nullptr);
    if (running) {
      AllowSetForegroundWindow(ASFW_ANY);
      PostMessageW(running, MessageShow, 0, 0);
    }
    return 0;
  }
  const Gdiplus::GdiplusStartupInput gdiplusInput;
  ULONG_PTR gdiplusToken = 0;
  if (Gdiplus::GdiplusStartup(&gdiplusToken, &gdiplusInput, nullptr)
      != Gdiplus::Ok)
    return 1;
  registerClass(instance, WindowClass, windowProcedure);
  registerClass(instance, SettingsClass, settingsProcedure);

  POINT cursor = {};
  GetCursorPos(&cursor);
  MONITORINFO monitor = {};
  monitor.cbSize = sizeof(monitor);
  GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST),
                  &monitor);
  const RECT size = windowRect(MainStyle, MainWidth, MainHeight);
  const int width = size.right - size.left;
  const int height = size.bottom - size.top;

  Gui gui = {};
  gui.shared.request.store(-1);
  const HWND window = CreateWindowExW(
    0, WindowClass, L"iclinkctl", MainStyle,
    (monitor.rcWork.left + monitor.rcWork.right - width) / 2,
    (monitor.rcWork.top + monitor.rcWork.bottom - height) / 2,
    width, height, nullptr, nullptr, instance, &gui);
  if (!window)
    return 1;
  if (std::wcsstr(GetCommandLineW(), L"--tray")) {
    hideToTray(&gui);
  } else {
    ShowWindow(window, show);
    UpdateWindow(window);
  }
  MSG message;
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  Gdiplus::GdiplusShutdown(gdiplusToken);
  return static_cast<int>(message.wParam);
}
