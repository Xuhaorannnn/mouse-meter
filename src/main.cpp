// 鼠量 (MouseMeter) — a tiny taskbar battery indicator for ATK mice.
// Native Win32 + GDI+: one fixed 32×16 layered taskbar child; no panel, no service.
// Left click does nothing; hover shows details; right click has autostart/quit.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <shellapi.h>
#include <dbt.h>
#include <setupapi.h>
#include <devpkey.h>
#include <hidsdi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <strsafe.h>
#include <algorithm>
#include <cstdint>
#include <cstring>

namespace Gp = Gdiplus;

static constexpr wchar_t kClass[] = L"MouseMeter.Tray.v1";
static constexpr wchar_t kMutex[] = L"Local\\MouseMeter.SingleInstance.v1";
static constexpr wchar_t kRunValue[] = L"MouseMeter";
static constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static constexpr wchar_t kSettingsKey[] = L"Software\\MouseMeter";

static constexpr UINT_PTR TIMER_POLL = 1;
static constexpr UINT_PTR TIMER_DEBOUNCE = 2;
static constexpr UINT_PTR ID_AUTOSTART = 102;
static constexpr UINT_PTR ID_EXIT = 104;
static constexpr UINT_PTR TIMER_LAYOUT = 3;
static constexpr UINT_PTR TIMER_TIP = 4;
static constexpr wchar_t kOverlayClass[] = L"MouseMeter.Bar.v1";
static constexpr wchar_t kInfoClass[] = L"MouseMeter.Info.v1";

enum LinkState : unsigned char {
    LINK_SEARCHING,
    LINK_NO_RECEIVER,
    LINK_UNRESPONSIVE,
    LINK_ASLEEP,
    LINK_WAITING,
    LINK_CONNECTED
};

struct State {
    HWND hwnd = nullptr;
    HINSTANCE instance = nullptr;
    HANDLE receiver = nullptr;
    HANDLE instanceMutex = nullptr;
    HDEVNOTIFY hidNotify = nullptr;
    UINT taskbarMsg = 0;

    LinkState link = LINK_SEARCHING;
    bool hasReading = false;
    int percent = 0;
    bool charging = false;
    int millivolts = 0;
    int anchorPercent = 0;   // last trustworthy reading while on battery
    int anchorMv = 0;
    bool chargeEstimated = false;
    bool taskbarLight = true; // Windows taskbar theme decides Apple-style black/white glyph
    bool pnpBattery = false;  // experimental universal fallback (no ATK handle)
    wchar_t pnpName[160]{};   // Windows friendly name of the fallback mouse

    ULONGLONG trayKey = 0;

    // Only defined in the separate preview build (see build.ps1).
    bool preview = false;
    int previewWidth = 0;
    int previewHeight = 0;

    // A borderless layered child of Shell_TrayWnd, fixed immediately left of
    // the notification area. One 32x16 surface is also the complete hit area.
    HWND overlay = nullptr;
    HWND tip = nullptr;
    bool overlayPainted = false;
    bool overlayVisible = false;
    bool tipShown = false;
    int tipAlpha = 0;
    int tipX = 0, tipY = 0, tipW = 0, tipH = 0;
    int pillX = 0, pillY = 0, pillW = 0, pillH = 0;
    // Win11 briefly shows its notification bell during the Start animation in
    // borderless-full-screen apps. That widens TrayNotifyWnd and shifts its
    // left edge for a fraction of a second. A new horizontal target must stay
    // stable before we follow it, otherwise the badge visibly jumps with it.
    int pendingLayoutX = 0;
    ULONGLONG pendingLayoutSince = 0;
    // Normal-desktop left edge of TrayNotifyWnd. While a full-screen window
    // (a borderless game, or the Start menu over it) covers the taskbar,
    // Windows temporarily widens the tray by one placeholder icon. Keep using
    // the desktop baseline so the badge stays at the exact same screen X when
    // the taskbar rises on Win instead of flashing 28 logical pixels left.
    int desktopTrayLeft = 0;
    int candidateTrayLeft = 0;
    ULONGLONG candidateTraySince = 0;
    wchar_t tipText[768]{};
} g;

static ULONG_PTR gdiToken = 0;

// The charger raises the voltage used by the mouse's own fuel gauge, so a
// charging X1 Ultimate over-reports 95% and stays there until full. Keep the
// last on-battery reading; while charging, advance an estimate from the rising
// voltage and trust the hardware's 100% end-of-charge signal.
static void SaveChargeAnchor() {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return;
    const DWORD p = DWORD(g.anchorPercent), mv = DWORD(g.anchorMv);
    RegSetValueExW(key, L"AnchorPercent", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&p), sizeof(p));
    RegSetValueExW(key, L"AnchorMillivolts", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&mv), sizeof(mv));
    RegCloseKey(key);
}
static void LoadChargeAnchor() {
    DWORD p = 0, mv = 0, cb = sizeof(DWORD), type = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"AnchorPercent", RRF_RT_REG_DWORD, &type, &p, &cb) == ERROR_SUCCESS &&
        p >= 1 && p <= 100) g.anchorPercent = int(p);
    cb = sizeof(DWORD);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"AnchorMillivolts", RRF_RT_REG_DWORD, &type, &mv, &cb) == ERROR_SUCCESS &&
        mv >= 3000 && mv <= 4500) g.anchorMv = int(mv);
}
static void ApplyPowerReading(int rawPercent, int mv, bool wasCharging) {
    g.millivolts = mv;
    const int oldPercent = g.anchorPercent, oldMv = g.anchorMv;
    if (!g.charging) {
        g.percent = rawPercent;
        if (g.anchorPercent != rawPercent || g.anchorMv == 0) {
            g.anchorPercent = rawPercent;
            g.anchorMv = mv;
        }
        g.chargeEstimated = false;
    } else if (rawPercent >= 100) {
        g.percent = 100;
        g.anchorPercent = 100;
        g.anchorMv = mv;
        g.chargeEstimated = false;
    } else if (g.anchorPercent >= 1 && g.anchorPercent < 100 && g.anchorMv >= 3000 && mv > g.anchorMv) {
        const float t = std::clamp(float(mv - g.anchorMv) / float(4205 - g.anchorMv), 0.0f, 1.0f);
        int estimate = g.anchorPercent + int((99 - g.anchorPercent) * t * t * t + 0.5f);
        estimate = std::clamp(estimate, g.anchorPercent, 99);
        g.percent = wasCharging ? std::max(g.percent, estimate) : estimate;
        g.chargeEstimated = true;
    } else {
        g.percent = rawPercent;
        g.chargeEstimated = false;
    }
    if (g.anchorPercent != oldPercent || g.anchorMv != oldMv) SaveChargeAnchor();
}


static bool ReadTaskbarLight() {
    DWORD value = 1, size = sizeof(value), type = 0;
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"SystemUsesLightTheme", RRF_RT_REG_DWORD, &type, &value, &size) == ERROR_SUCCESS)
        return value != 0;
    return true;
}

// ---------------------------------------------------------------------------
// Per-user autostart only. No administrator rights, no service, no installer daemon.
// ---------------------------------------------------------------------------
static bool QuoteExePath(wchar_t* out, size_t cap, DWORD* outLen = nullptr) {
    wchar_t exe[2048];
    const DWORD n = GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
    if (!n || n >= ARRAYSIZE(exe)) return false;
    if (FAILED(StringCchPrintfW(out, cap, L"\"%s\"", exe))) return false;
    if (outLen) *outLen = DWORD((wcslen(out) + 1) * sizeof(wchar_t));
    return true;
}
static bool IsAutostartEnabled() {
    wchar_t expected[2100];
    if (!QuoteExePath(expected, ARRAYSIZE(expected))) return false;
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE, &h) != ERROR_SUCCESS) return false;
    wchar_t value[2100]; DWORD cb = sizeof(value) - sizeof(wchar_t), type = 0;
    const LONG r = RegQueryValueExW(h, kRunValue, nullptr, &type, reinterpret_cast<LPBYTE>(value), &cb);
    RegCloseKey(h);
    if (r != ERROR_SUCCESS || type != REG_SZ) return false;
    value[(sizeof(value) / sizeof(wchar_t)) - 1] = 0;
    return _wcsicmp(value, expected) == 0;
}
static bool SetAutostart(bool enable) {
    if (enable) {
        wchar_t value[2100]; DWORD cb = 0;
        if (!QuoteExePath(value, ARRAYSIZE(value), &cb)) return false;
        HKEY h = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &h, nullptr) != ERROR_SUCCESS)
            return false;
        const LONG r = RegSetValueExW(h, kRunValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(value), cb);
        RegCloseKey(h);
        return r == ERROR_SUCCESS;
    }
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &h) != ERROR_SUCCESS) return false;
    const LONG r = RegDeleteValueW(h, kRunValue);
    RegCloseKey(h);
    return r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND;
}
static void ToggleAutostart() {
    const bool now = IsAutostartEnabled();
    if (!SetAutostart(!now))
        MessageBoxW(g.hwnd, L"无法更新开机自启设置，请稍后重试。", L"鼠量", MB_OK | MB_ICONWARNING);
}

// ---------------------------------------------------------------------------
// ATK 8K (CompX report 8) HID battery protocol.
// Only two read-only commands are used: 0x03 status, 0x04 power.
// ---------------------------------------------------------------------------
static constexpr int kReportLen = 17;
static constexpr BYTE kReportId = 0x08;
static constexpr BYTE kCmdStatus = 0x03;
static constexpr BYTE kCmdPower = 0x04;
static constexpr DWORD kReplyTimeoutMs = 300;

static bool IsSupportedAtk(UINT16 pid) {
    // ATK 8K receivers plus the wired X1 Ultimate (PID 103D), all verified to
    // expose the same CompX FF02:0002 collection and 17-byte report protocol.
    // PID 103D returns the same power layout: [6]=percent, [7]=charging, [8:9]=mV.
    return pid == 0x101B || pid == 0x103D || pid == 0x111A || pid == 0x11D9 || pid == 0x11FE;
}
static void CloseReceiver() {
    if (g.receiver) { CloseHandle(g.receiver); g.receiver = nullptr; }
}
static HANDLE FindReceiver() {
    GUID guid{};
    HidD_GetHidGuid(&guid);
    HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return nullptr;
    HANDLE found = nullptr;
    for (DWORD i = 0; found == nullptr; ++i) {
        SP_DEVICE_INTERFACE_DATA did{};
        did.cbSize = sizeof(did);
        if (!SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &did)) break;
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &did, nullptr, 0, &need, nullptr);
        if (!need) continue;
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, need));
        if (!detail) continue;
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (SetupDiGetDeviceInterfaceDetailW(set, &did, detail, need, nullptr, nullptr)) {
            HANDLE h = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                   FILE_FLAG_OVERLAPPED, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                HIDD_ATTRIBUTES attr{};
                attr.Size = sizeof(attr);
                bool ok = HidD_GetAttributes(h, &attr) && attr.VendorID == 0x373B && IsSupportedAtk(attr.ProductID);
                if (ok) {
                    PHIDP_PREPARSED_DATA pp = nullptr;
                    HIDP_CAPS caps{};
                    if (HidD_GetPreparsedData(h, &pp)) {
                        ok = HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS &&
                             caps.UsagePage == 0xFF02 && caps.Usage == 0x0002 &&
                             caps.InputReportByteLength >= kReportLen && caps.OutputReportByteLength >= kReportLen;
                        HidD_FreePreparsedData(pp);
                    } else ok = false;
                }
                if (ok) found = h; else CloseHandle(h);
            }
        }
        HeapFree(GetProcessHeap(), 0, detail);
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

// ---------------------------------------------------------------------------
// Experimental universal fallback (v1.1): the battery percentage Windows
// itself exposes for some Bluetooth / HID mice. This is the community-known
// DEVPKEY_Bluetooth_Battery property; it is undocumented by Microsoft and not
// every vendor populates it. We only accept it on a device that looks like a
// mouse (class Mouse or a friendly name containing mouse/鼠标/鼠標), validate
// 0..100, and never mix its percentage with the ATK voltage/charging estimate.
// It has no charging bit or voltage, so the tooltip says "系统电量 · 设备名".
// ---------------------------------------------------------------------------
static const DEVPROPKEY kPnpBatteryKey = {
    {0x104ea319, 0x6ee2, 0x4701, {0xbd, 0x47, 0x8d, 0xdb, 0xf4, 0x25, 0xbb, 0xe5}}, 2};

static bool GenericMouseName(const wchar_t* name, const wchar_t* cls) {
    if (cls && _wcsicmp(cls, L"Mouse") == 0) return true;
    if (!name) return false;
    return wcsstr(name, L"mouse") || wcsstr(name, L"Mouse") || wcsstr(name, L"MOUSE") ||
           wcsstr(name, L"鼠标") || wcsstr(name, L"鼠標");
}

static bool ReadPnpMouseBattery(int* outPercent, wchar_t* outName, size_t nameCap) {
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    int best = 101;
    for (DWORD i = 0; i < 512; ++i) {
        SP_DEVINFO_DATA did{};
        did.cbSize = sizeof(did);
        if (!SetupDiEnumDeviceInfo(set, i, &did)) break;
        wchar_t name[260]{}, cls[64]{};
        DWORD type = 0, bytes = 0;
        const bool hasName = SetupDiGetDeviceRegistryPropertyW(set, &did, SPDRP_FRIENDLYNAME, &type,
                               reinterpret_cast<PBYTE>(name), sizeof(name) - sizeof(wchar_t), &bytes) != FALSE;
        bytes = 0;
        const bool hasClass = SetupDiGetDeviceRegistryPropertyW(set, &did, SPDRP_CLASS, &type,
                               reinterpret_cast<PBYTE>(cls), sizeof(cls) - sizeof(wchar_t), &bytes) != FALSE;
        if ((!hasName && !hasClass) || !GenericMouseName(hasName ? name : nullptr, hasClass ? cls : nullptr)) continue;
        DEVPROPTYPE propType = 0;
        BYTE data[64]{};
        DWORD need = 0;
        if (!SetupDiGetDevicePropertyW(set, &did, &kPnpBatteryKey, &propType, data, sizeof(data), &need, 0)) continue;
        int value = -1;
        if (propType == DEVPROP_TYPE_BYTE && need >= 1) value = data[0];
        else if (propType == DEVPROP_TYPE_UINT16 && need >= 2) value = *reinterpret_cast<const WORD*>(data);
        else if (propType == DEVPROP_TYPE_UINT32 && need >= 4) value = int(*reinterpret_cast<const DWORD*>(data));
        if (value < 0 || value > 100 || value >= best) continue;
        best = value;
        found = true;
        if (outName && nameCap) {
            if (name[0]) StringCchCopyW(outName, nameCap, name);
            else StringCchCopyW(outName, nameCap, L"Windows 通用鼠标电量");
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    if (!found) return false;
    *outPercent = best;
    return true;
}

static void MakeRequest(BYTE* out, BYTE cmd) {
    ZeroMemory(out, kReportLen);
    out[0] = kReportId; out[1] = cmd;
    BYTE sum = 0;
    for (int i = 0; i < kReportLen - 1; ++i) sum += out[i];
    out[kReportLen - 1] = BYTE(0x55 - sum);
}
static bool ValidReply(const BYTE* b, BYTE cmd) {
    if (b[0] != kReportId || b[1] != cmd) return false;
    BYTE sum = 0;
    for (int i = 0; i < kReportLen; ++i) sum += b[i];
    return sum == 0x55;
}
static bool Exchange(HANDLE h, BYTE cmd, BYTE* response) {
    BYTE req[kReportLen];
    MakeRequest(req, cmd);
    HidD_FlushQueue(h);
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return false;
    bool ok = false;
    DWORD n = 0;
    BOOL wr = WriteFile(h, req, kReportLen, &n, &ov);
    if (!wr && GetLastError() == ERROR_IO_PENDING) {
        if (WaitForSingleObject(ov.hEvent, kReplyTimeoutMs) == WAIT_OBJECT_0) {
            DWORD got = 0;
            if (GetOverlappedResult(h, &ov, &got, TRUE) && got == kReportLen) { wr = TRUE; n = got; }
        } else {
            CancelIoEx(h, &ov);
            DWORD got = 0; GetOverlappedResult(h, &ov, &got, TRUE);
        }
    }
    if (!wr || n != kReportLen) { CloseHandle(ov.hEvent); return false; }
    const ULONGLONG deadline = GetTickCount64() + kReplyTimeoutMs;
    for (;;) {
        ResetEvent(ov.hEvent);
        n = 0;
        BOOL rd = ReadFile(h, response, kReportLen, &n, &ov);
        if (!rd && GetLastError() == ERROR_IO_PENDING) {
            const ULONGLONG now = GetTickCount64();
            if (now >= deadline) {
                CancelIoEx(h, &ov);
                DWORD got = 0; GetOverlappedResult(h, &ov, &got, TRUE);
                break;
            }
            if (WaitForSingleObject(ov.hEvent, DWORD(deadline - now)) != WAIT_OBJECT_0) {
                CancelIoEx(h, &ov);
                DWORD got = 0; GetOverlappedResult(h, &ov, &got, TRUE);
                break;
            }
            DWORD got = 0;
            if (!GetOverlappedResult(h, &ov, &got, TRUE)) break;
            n = got;
            rd = TRUE;
        }
        if (!rd) break;
        if (n == kReportLen && ValidReply(response, cmd)) { ok = true; break; }
        if (n == 0) break;
    }
    CloseHandle(ov.hEvent);
    return ok;
}

// ---------------------------------------------------------------------------
// Polling: event-driven rescan; slow cadence when the mouse sleeps.
// There is no background thread; one-shot timers run on the tray message loop.
// ---------------------------------------------------------------------------
static void SchedulePoll(UINT ms) {
    if (g.hwnd) SetTimer(g.hwnd, TIMER_POLL, ms, nullptr);
}
static void UpdateTray(bool force = false);
static void PollNow() {
    if (g.preview) return;
    if (!g.receiver) {
        g.receiver = FindReceiver();
        if (!g.receiver) {
            int percent = 0;
            wchar_t name[160]{};
            if (ReadPnpMouseBattery(&percent, name, ARRAYSIZE(name))) {
                g.pnpBattery = true;
                g.percent = percent;
                g.charging = false;
                g.chargeEstimated = false;
                g.millivolts = 0;
                g.hasReading = true;
                g.link = LINK_CONNECTED;
                StringCchCopyW(g.pnpName, ARRAYSIZE(g.pnpName), name);
                UpdateTray();
                SchedulePoll(15000);
                return;
            }
            g.pnpBattery = false;
            g.pnpName[0] = 0;
            g.link = LINK_NO_RECEIVER;
            UpdateTray(); SchedulePoll(3000);
            return;
        }
    }
    BYTE response[kReportLen]{};
    if (!Exchange(g.receiver, kCmdStatus, response)) {
        CloseReceiver(); g.link = LINK_UNRESPONSIVE;
        UpdateTray(); SchedulePoll(1500);
        return;
    }
    if (response[6] == 1) {
        const bool power = Exchange(g.receiver, kCmdPower, response);
        if (power && ValidReply(response, kCmdPower) && response[6] <= 100 && response[7] <= 1) {
            const bool wasCharging = g.charging;
            g.pnpBattery = false;
            g.pnpName[0] = 0;
            g.charging = response[7] == 1;
            ApplyPowerReading(response[6], (int(response[8]) << 8) | response[9], wasCharging);
            g.hasReading = true;
            g.link = LINK_CONNECTED;
            // Charging percentage advances visibly; poll it every second.
            UpdateTray(); SchedulePoll(g.charging ? 1000 : 3000);
            return;
        }
        g.link = LINK_WAITING;
        UpdateTray(); SchedulePoll(1000);
        return;
    }
    if (response[6] == 0) {
        g.link = LINK_ASLEEP;
        g.pnpBattery = false;
        g.charging = false;
        // A sleeping mouse can wait a little longer between idle probes.
        // Entering the widget still calls PollNow immediately on hover.
        UpdateTray(); SchedulePoll(5000);
        return;
    }
    CloseReceiver(); g.link = LINK_UNRESPONSIVE;
    UpdateTray(); SchedulePoll(1500);
}

static Gp::Color Hex(uint32_t rgb, BYTE alpha = 255) {
    return Gp::Color(alpha, BYTE(rgb >> 16), BYTE(rgb >> 8), BYTE(rgb));
}

static void RoundedPath(Gp::GraphicsPath& path, float x, float y, float w, float h, float r) {
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    const float d = r * 2;
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();
}

static void FillRoundGradient(Gp::Graphics& gr, float x, float y, float w, float h, float r,
                              uint32_t topRgb, uint32_t bottomRgb, BYTE alpha = 255) {
    Gp::GraphicsPath p;
    RoundedPath(p, x, y, w, h, r);
    Gp::LinearGradientBrush brush(Gp::PointF(0, y), Gp::PointF(0, y + h),
                                  Hex(topRgb, alpha), Hex(bottomRgb, alpha));
    gr.FillPath(&brush, &p);
}

static constexpr wchar_t kDigitFamily[] = L"Arial Rounded MT Bold";
static int TrayDigitStyle() {
    // The family itself is already a rounded bold face; GDI+ reports Regular
    // for it. Keep a fallback in case that font is absent on another machine.
    static int style = -1;
    if (style < 0) {
        Gp::FontFamily family(kDigitFamily);
        if (family.GetLastStatus() == Gp::Ok && family.IsStyleAvailable(Gp::FontStyleRegular) != FALSE)
            style = Gp::FontStyleRegular;
        else
            style = Gp::FontStyleBold;
    }
    return style;
}

static Gp::RectF InkBounds(const wchar_t* text, const wchar_t* familyName, int style, float px) {
    Gp::FontFamily family(familyName);
    Gp::GraphicsPath path;
    Gp::StringFormat fmt(Gp::StringFormat::GenericTypographic());
    path.AddString(text, -1, &family, style, px, Gp::PointF(0, 0), &fmt);
    Gp::RectF b{};
    if (path.GetPointCount() > 0) path.GetBounds(&b);
    return b;
}

static void DrawInk(Gp::Graphics& gr, const wchar_t* text, const wchar_t* familyName,
                    int style, float px, const Gp::Color& col, float x, float y) {
    Gp::FontFamily family(familyName);
    Gp::GraphicsPath path;
    Gp::StringFormat fmt(Gp::StringFormat::GenericTypographic());
    path.AddString(text, -1, &family, style, px, Gp::PointF(0, 0), &fmt);
    Gp::RectF b{};
    if (path.GetPointCount() == 0) return;
    path.GetBounds(&b);
    Gp::Matrix mat(1, 0, 0, 1, x - b.X, y - b.Y);
    path.Transform(&mat);
    Gp::SolidBrush ink(col);
    gr.FillPath(&ink, &path);
}

// ---------------------------------------------------------------------------
// V14: the actual iPhone status-bar percentage battery.
// It is a solid rounded fill with contrasting digits and a little terminal,
// not an empty gauge: >20% is one solid capsule, charging is solid green with
// digits + bolt, and only <=20% shows a red fifth against a translucent rest.
// Light/dark status bars invert the neutral foreground, just like iOS.
// ---------------------------------------------------------------------------
static bool RenderIOSBattery(Gp::Bitmap& target, int width, int height) {
    const int ss = 8;
    const int canvasW = width * ss, canvasH = height * ss;
    if (canvasW <= 0 || canvasH <= 0) return false;
    Gp::Bitmap large(canvasW, canvasH, PixelFormat32bppPARGB);
    Gp::Graphics gr(&large);
    gr.SetSmoothingMode(Gp::SmoothingModeAntiAlias);
    gr.SetPixelOffsetMode(Gp::PixelOffsetModeHighQuality);
    gr.SetCompositingQuality(Gp::CompositingQualityHighQuality);
    gr.Clear(Gp::Color(0, 0, 0, 0));

    // Scale from the width so the 32-unit design grid is identical at every
    // output size. A 32x16 taskbar widget centres that grid vertically.
    const float u = float(canvasW) / 32.0f;
    auto X = [&](float v) { return (float(canvasW) - 32.0f * u) * 0.5f + v * u; };
    auto Y = [&](float v) { return (float(canvasH) - 32.0f * u) * 0.5f + v * u; };
    const bool live = g.link == LINK_CONNECTED && g.hasReading;
    const bool charging = live && g.charging;
    const bool low = live && !charging && g.percent <= 20;
    const bool light = g.taskbarLight;

    // iOS solid-capsule treatment, with its visible box calibrated to the
    // Windows tray battery glyph: about 21.8 x 12.6 px instead of the too-flat
    // 1.85:1 drafts. Same one-slot footprint (32 px), a little more presence.
    const float bx = 5.15f, by = 9.70f, bw = 19.0f, bh = 12.6f, br = 4.2f;
    const float tx = bx + bw + 0.65f, tw = 2.1f, th = 6.0f, tr = 1.05f;
    // The terminal must be centred on the body's horizontal axis. It is a
    // smaller echo of the capsule, exactly like the iOS battery, not an off-
    // centre bump.
    const float ty = by + (bh - th) * 0.5f;

    Gp::GraphicsPath body, terminal;
    RoundedPath(body, X(bx), Y(by), bw * u, bh * u, br * u);
    RoundedPath(terminal, X(tx), Y(ty), tw * u, th * u, tr * u);

    Gp::Color neutral = light ? Hex(0x1D1D1F) : Hex(0xF7F7FA);
    Gp::Color digit = neutral;
    Gp::Color bodyCol = neutral, termCol = neutral;
    if (!live) {
        // Not a reading: muted neutral grey; never pretend it is a real level.
        bodyCol = Hex(0x636366, 230); termCol = Hex(0x7C7C82, 230); digit = Hex(0xE5E5EA);
    } else if (charging) {
        // iOS charging: full Apple green battery, white percentage + bolt.
        bodyCol = termCol = Hex(0x2FC557);
        digit = Hex(0xFFFFFF);
    } else if (low) {
        // iOS <=20%: a red fifth on the left, translucent remainder, white digits.
        if (light) { bodyCol = Hex(0x1D1D1F, 158); termCol = Hex(0x1D1D1F, 185); }
        else { bodyCol = Hex(0xF7F7FA, 92); termCol = Hex(0xF7F7FA, 125); }
        digit = Hex(0xFFFFFF);
    } else {
        // iOS normal: a single solid capsule. Inverse (black) digits on a white
        // battery in dark appearance; white digits on a dark battery in light.
        digit = light ? Hex(0xFFFFFF) : Hex(0x111113);
    }

    // Solid translucent body first.
    {
        Gp::SolidBrush b(bodyCol);
        gr.FillPath(&b, &body);
        if (!low) gr.FillPath(&b, &terminal);
        else {
            Gp::SolidBrush t(termCol);
            gr.FillPath(&t, &terminal);
        }
    }
    // Low charge: the red fifth sits OVER the translucent body, clipped by the
    // rounded left cap. This keeps the warning red vivid, like iOS.
    if (low) {
        const Gp::GraphicsState saved = gr.Save();
        gr.SetClip(&body);
        Gp::LinearGradientBrush redBrush(Gp::PointF(0, Y(by)), Gp::PointF(0, Y(by + bh)),
                                         Hex(0xFF5045), Hex(0xFF2D20));
        gr.FillRectangle(&redBrush, X(bx), Y(by), bw * 0.20f * u, bh * u);
        gr.Restore(saved);
    }

    if (g.hasReading) {
        wchar_t digits[8]{};
        StringCchPrintfW(digits, ARRAYSIZE(digits), L"%d", std::clamp(g.percent, 0, 100));
        const int style = TrayDigitStyle();
        Gp::FontFamily probe(kDigitFamily);
        const wchar_t* family = (probe.GetLastStatus() == Gp::Ok) ? kDigitFamily : L"Segoe UI";
        const Gp::RectF unit = InkBounds(digits, family, style, 100.0f);
        if (unit.Width > 0 && unit.Height > 0) {
            const float maxTextH = bh * 0.60f * u;
            float fontPx = 100.0f * maxTextH / unit.Height;
            float boltW = 0.0f, boltH = 0.0f, gap = 0.0f;
            if (charging) {
                gap = 0.42f * u; boltW = 3.15f * u; boltH = 5.95f * u;
                const float avail = (bw - 4.2f) * u - boltW - gap;
                fontPx = std::min(fontPx, 100.0f * avail / unit.Width);
            } else if (g.percent >= 100) {
                // 100 is the only 3-digit value: gently tighten so all three fit.
                fontPx = std::min(fontPx, 100.0f * (bw - 4.8f) * u / unit.Width);
            }
            const Gp::RectF bounds = InkBounds(digits, family, style, fontPx);
            const float groupW = bounds.Width + gap + boltW;
            const float gx = X(bx) + (bw * u - groupW) * 0.5f;
            const float gy = Y(by) + (bh * u - bounds.Height) * 0.5f;
            DrawInk(gr, digits, family, style, fontPx, digit, gx, gy);
            if (charging) {
                const float sx = gx + bounds.Width + gap;
                const float sy = Y(by) + (bh * u - boltH) * 0.5f;
                Gp::PointF bolt[6] = {
                    {sx + boltW * 0.62f, sy},
                    {sx + boltW * 0.02f, sy + boltH * 0.57f},
                    {sx + boltW * 0.40f, sy + boltH * 0.57f},
                    {sx + boltW * 0.30f, sy + boltH},
                    {sx + boltW, sy + boltH * 0.38f},
                    {sx + boltW * 0.60f, sy + boltH * 0.38f},
                };
                Gp::SolidBrush whiteBolt(Hex(0xFFFFFF));
                gr.FillPolygon(&whiteBolt, bolt, 6);
            }
        }
    } else {
        const float dashW = 2.4f * u, dashH = 1.05f * u, gap = 0.95f * u;
        const float left = X(bx) + (bw * u - (dashW * 2 + gap)) * 0.5f;
        const float top = Y(by) + (bh * u - dashH) * 0.5f;
        FillRoundGradient(gr, left, top, dashW, dashH, dashH * 0.5f, 0xE5E5EA, 0xE5E5EA);
        FillRoundGradient(gr, left + dashW + gap, top, dashW, dashH, dashH * 0.5f, 0xE5E5EA, 0xE5E5EA);
    }

    Gp::Graphics out(&target);
    out.SetInterpolationMode(Gp::InterpolationModeHighQualityBicubic);
    out.SetPixelOffsetMode(Gp::PixelOffsetModeHighQuality);
    out.SetCompositingMode(Gp::CompositingModeSourceCopy);
    out.SetCompositingQuality(Gp::CompositingQualityHighQuality);
    out.Clear(Gp::Color(0, 0, 0, 0));
    out.DrawImage(&large, Gp::RectF(0, 0, float(width), float(height)));
    return target.GetLastStatus() == Gp::Ok;
}

static void BuildTooltip(wchar_t* tip, size_t cap) {
    const unsigned v = unsigned(g.millivolts);
    switch (g.link) {
    case LINK_CONNECTED:
        if (g.hasReading) {
            if (g.pnpBattery)
                StringCchPrintfW(tip, cap, L"鼠量 · %d%%\n系统电量 · %ls", g.percent,
                                 g.pnpName[0] ? g.pnpName : L"Windows 鼠标");
            else if (g.charging)
                StringCchPrintfW(tip, cap, g.chargeEstimated ? L"鼠量 · 约%d%%（充电估算）\n正在充电 · %u.%02u V"
                                                           : L"鼠量 · %d%%\n正在充电 · %u.%02u V",
                                 g.percent, v / 1000, (v % 1000) / 10);
            else if (g.percent <= 20)
                StringCchPrintfW(tip, cap, L"鼠量 · %d%%\n建议充电 · %u.%02u V", g.percent, v / 1000, (v % 1000) / 10);
            else
                StringCchPrintfW(tip, cap, L"鼠量 · %d%%\n电池供电 · %u.%02u V", g.percent, v / 1000, (v % 1000) / 10);
        } else StringCchCopyW(tip, cap, L"鼠量 · 正在读取鼠标电量…");
        break;
    case LINK_WAITING: StringCchCopyW(tip, cap, L"鼠量 · 已连接\n正在读取电量…"); break;
    case LINK_ASLEEP:
        if (g.hasReading) StringCchPrintfW(tip, cap, L"鼠量 · %d%%（上次读数）\n鼠标休眠，唤醒后自动更新", g.percent);
        else StringCchCopyW(tip, cap, L"鼠量 · 鼠标已休眠\n请唤醒鼠标");
        break;
    case LINK_NO_RECEIVER: StringCchCopyW(tip, cap, L"鼠量 · 未检测到鼠标电量\nATK 即插即用；其他型号逐步适配"); break;
    case LINK_UNRESPONSIVE: StringCchCopyW(tip, cap, L"鼠量 · 接收器暂时无响应\n稍后会自动重试"); break;
    default: StringCchCopyW(tip, cap, L"鼠量 · 正在查找鼠标接收器…"); break;
    }
}
static ULONGLONG TrayKey() {
    return ULONGLONG(g.link) | (ULONGLONG(g.hasReading) << 4) | (ULONGLONG(g.charging) << 5) |
           (ULONGLONG(g.percent) << 8);
}

// ---------------------------------------------------------------------------
// Wide taskbar capsule. The notification icon slot is fixed at 16x16 on
// Windows 11; this larger horizontal battery lives in the taskbar's free
// space just left of the tray, uses per-pixel alpha and never takes focus.
// ---------------------------------------------------------------------------
static void PaintOverlay();
static void UpdateOverlayTip();
static bool LayoutOverlay();

static void UpdateTray(bool force) {
    if (!g.overlay) return;
    const ULONGLONG key = TrayKey();
    if (!force && g.overlayPainted && key == g.trayKey) return;
    if (g.overlayVisible && g.pillW > 0 && g.pillH > 0) {
        PaintOverlay();
        g.overlayPainted = true;
        g.trayKey = key;
    }
    UpdateOverlayTip();
}

static void PaintOverlay() {
    if (!g.overlay || g.pillW <= 0 || g.pillH <= 0) return;
    Gp::Bitmap surface(g.pillW, g.pillH, PixelFormat32bppPARGB);
    if (!RenderIOSBattery(surface, g.pillW, g.pillH)) return;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = g.pillW;
    bi.bmiHeader.biHeight = -g.pillH;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!mem || !dib || !bits) {
        if (dib) DeleteObject(dib);
        if (mem) DeleteDC(mem);
        if (screen) ReleaseDC(nullptr, screen);
        return;
    }
    Gp::Rect r(0, 0, g.pillW, g.pillH);
    Gp::BitmapData bd{};
    if (surface.LockBits(&r, Gp::ImageLockModeRead, PixelFormat32bppPARGB, &bd) == Gp::Ok) {
        for (int row = 0; row < g.pillH; ++row)
            memcpy(static_cast<BYTE*>(bits) + row * g.pillW * 4,
                   static_cast<BYTE*>(bd.Scan0) + row * bd.Stride, g.pillW * 4);
        surface.UnlockBits(&bd);
        HGDIOBJ old = SelectObject(mem, dib);
        POINT dst{g.pillX, g.pillY};
        SIZE size{g.pillW, g.pillH};
        POINT src{0, 0};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        const bool embedded = (GetWindowLongPtrW(g.overlay, GWL_STYLE) & WS_CHILD) != 0;
        const BOOL ok = UpdateLayeredWindow(g.overlay, nullptr, embedded ? nullptr : &dst, &size, mem, &src, 0, &blend, ULW_ALPHA);
        SelectObject(mem, old);
        if (ok && !g.overlayVisible) {
            ShowWindow(g.overlay, SW_SHOWNOACTIVATE);
            g.overlayVisible = true;
            if (!embedded)
                SetWindowPos(g.overlay, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        }
    }
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

// ---------------------------------------------------------------------------
// V25 information card. The old tracked Win32 tooltip was repositioned after
// activation and updated its text while visible, causing a visible flicker.
// This small, click-through layered window is painted atomically. It fades in
// and rises 4 logical px, reverses smoothly on re-hover, and updates its text
// in place without resizing, relocating, or flicker.
// ---------------------------------------------------------------------------
static int TipDpi() {
    UINT dpi = g.overlay ? GetDpiForWindow(g.overlay) : 0;
    if (!dpi) dpi = GetDpiForSystem();
    return int(dpi ? dpi : 96);
}

// V27: fit the glass card to its actual text. Width used to be fixed at 246 px
// for every state, leaving over half of the card empty for ordinary readings.
static const wchar_t* TipUiFamily() {
    static int cached = -1;
    if (cached < 0) {
        Gp::FontFamily probe(L"Microsoft YaHei UI");
        cached = probe.GetLastStatus() == Gp::Ok ? 1 : 0;
    }
    return cached ? L"Microsoft YaHei UI" : L"Segoe UI";
}

static float MeasureTipText(const wchar_t* text, int style, float px) {
    if (!text || !*text) return 0.0f;
    Gp::Bitmap scratch(1, 1, PixelFormat32bppPARGB);
    Gp::Graphics gr(&scratch);
    Gp::Font font(TipUiFamily(), px, style, Gp::UnitPixel);
    Gp::RectF bounds{};
    gr.MeasureString(text, -1, &font, Gp::PointF(0, 0), &bounds);
    return bounds.Width;
}

static void EllipsizeTipText(wchar_t* text, size_t cap, int style, float px, float maxWidth) {
    if (!text || !*text || MeasureTipText(text, style, px) <= maxWidth) return;
    size_t n = wcslen(text);
    while (n > 0) {
        --n;
        wchar_t tail[2]{};
        // Replace the final visible code unit with an ellipsis, shrinking the
        // candidate until it fits. Built-in short states never take this path.
        if (n + 2 >= cap) continue;
        text[n] = L'…';
        text[n + 1] = 0;
        if (MeasureTipText(text, style, px) <= maxWidth) return;
    }
}

static void PositionOverlayTip() {
    if (!g.overlay || !g.tip) return;
    const int dpi = TipDpi();
    g.tipH = MulDiv(68, dpi, 96);
    const bool canMeasure = g.tipW <= 0 || g.tipAlpha <= 0;
    if (canMeasure) {
        // Keep vertical rhythm/typography identical to V26; only horizontal
        // padding follows the measured text instead of a fixed 288u/230px card.
        const float s = float(g.tipH) / 84.0f;
        wchar_t line1[768]{};
        const wchar_t* nl = wcschr(g.tipText, L'\n');
        const size_t n1 = nl ? std::min<size_t>(size_t(nl - g.tipText), ARRAYSIZE(line1) - 1) : wcslen(g.tipText);
        wmemcpy(line1, g.tipText, n1);
        const float w1 = MeasureTipText(line1, Gp::FontStyleBold, 15.5f * s);
        const float w2 = (nl && nl[1]) ? MeasureTipText(nl + 1, Gp::FontStyleRegular, 13.8f * s) : 0.0f;
        const int maxW = MulDiv(246, dpi, 96);
        const int minW = MulDiv(124, dpi, 96);
        // 68 master px covers both shadow insets + text inset + right breathing
        // room. 1 px guards integer rounding and ClearType overhang.
        const int fitted = int(std::ceil(std::max(w1, w2) + 68.0f * s + 1.0f));
        g.tipW = std::clamp(fitted, minW, maxW);
    }
    RECT wr{};
    if (!GetWindowRect(g.overlay, &wr)) return;
    int x = (wr.left + wr.right - g.tipW) / 2;
    int y = wr.top - MulDiv(4, dpi, 96) - g.tipH;
    const HMONITOR mon = MonitorFromWindow(g.overlay, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{}; mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        x = std::clamp(x, int(mi.rcWork.left) + 4, std::max(int(mi.rcWork.left) + 4, int(mi.rcWork.right) - g.tipW - 4));
        y = std::max(y, int(mi.rcWork.top) + 4);
    }
    g.tipX = x;
    g.tipY = y;
}

static void PaintOverlayTip() {
    if (!g.overlay || !g.tip || g.tipW <= 0 || g.tipH <= 0 || g.tipAlpha <= 0) return;
    Gp::Bitmap surface(g.tipW, g.tipH, PixelFormat32bppPARGB);
    Gp::Graphics gr(&surface);
    gr.Clear(Gp::Color(0, 0, 0, 0));
    gr.SetSmoothingMode(Gp::SmoothingModeAntiAlias);
    gr.SetPixelOffsetMode(Gp::PixelOffsetModeHighQuality);
    gr.SetCompositingQuality(Gp::CompositingQualityHighQuality);
    gr.SetTextRenderingHint(Gp::TextRenderingHintAntiAliasGridFit);
    // V27: typography and height stay at the V26 80% scale. Only the glass
    // card's right edge moves with its measured text.
    const float s = float(g.tipH) / 84.0f;
    const float maxTextW = std::max(20.0f, float(g.tipW) - 68.0f * s);

    // Floating dark-glass card, inset 10 units for a soft layered shadow.
    const float cx = 10.0f * s, cy = 8.0f * s, cw = float(g.tipW) - 20.0f * s, ch = 66.0f * s;
    for (int i = 7; i >= 1; --i) {
        Gp::GraphicsPath halo;
        RoundedPath(halo, cx - i * s, cy - i * s + 2.0f * s, cw + 2.0f * i * s, ch + 2.0f * i * s, 14.0f * s + i * s);
        Gp::SolidBrush sh(Gp::Color(13, 0, 0, 0));
        gr.FillPath(&sh, &halo);
    }
    Gp::GraphicsPath card;
    RoundedPath(card, cx, cy, cw, ch, 14.0f * s);
    Gp::LinearGradientBrush fill(Gp::PointF(0, cy), Gp::PointF(0, cy + ch),
                                 Gp::Color(251, 37, 40, 48), Gp::Color(252, 20, 22, 28));
    gr.FillPath(&fill, &card);
    Gp::Pen border(Gp::Color(72, 255, 255, 255), 1.0f * s);
    gr.DrawPath(&border, &card);
    // Subtle top inner highlight.
    Gp::Pen sheen(Gp::Color(26, 255, 255, 255), 1.0f * s);
    gr.DrawLine(&sheen, cx + 18.0f * s, cy + 2.0f * s, cx + cw - 18.0f * s, cy + 2.0f * s);

    // State-coloured LED beside the title.
    uint32_t accentRgb = 0x9A9AA2;
    if (g.link == LINK_CONNECTED && g.hasReading)
        accentRgb = g.charging ? 0x30D158 : (g.percent <= 20 ? 0xFF453A : 0xF5F5F7);
    Gp::SolidBrush led(Hex(accentRgb));
    gr.FillEllipse(&led, cx + 17.0f * s, cy + 16.0f * s, 6.5f * s, 6.5f * s);

    wchar_t line1[768]{};
    const wchar_t* nl = wcschr(g.tipText, L'\n');
    if (nl) {
        const size_t len1 = std::min<size_t>(size_t(nl - g.tipText), ARRAYSIZE(line1) - 1);
        wmemcpy(line1, g.tipText, len1);
        line1[len1] = 0;
    } else {
        StringCchCopyW(line1, ARRAYSIZE(line1), g.tipText);
    }
    const bool two = nl && nl[1];
    wchar_t line2[768]{};
    if (two) StringCchCopyW(line2, ARRAYSIZE(line2), nl + 1);
    const wchar_t* family = TipUiFamily();
    EllipsizeTipText(line1, ARRAYSIZE(line1), Gp::FontStyleBold, 15.5f * s, maxTextW);
    if (two) EllipsizeTipText(line2, ARRAYSIZE(line2), Gp::FontStyleRegular, 13.8f * s, maxTextW);
    Gp::Font titleFont(family, 15.5f * s, Gp::FontStyleBold, Gp::UnitPixel);
    Gp::SolidBrush titleInk(Gp::Color(255, 248, 248, 250));
    const float textX = cx + 31.0f * s;
    const float titleY = two ? cy + 10.5f * s : cy + 22.0f * s;
    gr.DrawString(line1, -1, &titleFont, Gp::PointF(textX, titleY), &titleInk);
    if (two) {
        Gp::Font bodyFont(family, 13.8f * s, Gp::FontStyleRegular, Gp::UnitPixel);
        Gp::SolidBrush bodyInk(Gp::Color(255, 199, 203, 212));
        gr.DrawString(line2, -1, &bodyFont, Gp::PointF(textX, cy + 34.5f * s), &bodyInk);
    }

    // Apply the animation's global opacity to premultiplied RGBA.
    if (g.tipAlpha < 255) {
        Gp::Rect rr(0, 0, g.tipW, g.tipH);
        Gp::BitmapData bd{};
        if (surface.LockBits(&rr, Gp::ImageLockModeRead, PixelFormat32bppPARGB, &bd) == Gp::Ok) {
            for (int y = 0; y < g.tipH; ++y) {
                BYTE* p = static_cast<BYTE*>(bd.Scan0) + ptrdiff_t(y) * bd.Stride;
                for (int x = 0; x < g.tipW * 4; ++x)
                    p[x] = BYTE((unsigned(p[x]) * unsigned(g.tipAlpha)) / 255u);
            }
            surface.UnlockBits(&bd);
        }
    }

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = g.tipW;
    bi.bmiHeader.biHeight = -g.tipH;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!mem || !dib || !bits) {
        if (dib) DeleteObject(dib);
        if (mem) DeleteDC(mem);
        if (screen) ReleaseDC(nullptr, screen);
        return;
    }
    Gp::Rect r(0, 0, g.tipW, g.tipH);
    Gp::BitmapData bd{};
    if (surface.LockBits(&r, Gp::ImageLockModeRead, PixelFormat32bppPARGB, &bd) == Gp::Ok) {
        for (int y = 0; y < g.tipH; ++y)
            memcpy(static_cast<BYTE*>(bits) + ptrdiff_t(y) * g.tipW * 4,
                   static_cast<BYTE*>(bd.Scan0) + ptrdiff_t(y) * bd.Stride, g.tipW * 4);
        surface.UnlockBits(&bd);
        HGDIOBJ old = SelectObject(mem, dib);
        const int dpi = TipDpi();
        const int rise = MulDiv(4, dpi, 96);
        const int slide = ((255 - g.tipAlpha) * rise + 127) / 255;
        POINT dst{g.tipX, g.tipY + slide};
        SIZE size{g.tipW, g.tipH};
        POINT src{0, 0};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(g.tip, nullptr, &dst, &size, mem, &src, 0, &blend, ULW_ALPHA);
        SelectObject(mem, old);
    }
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    if (g.tipAlpha > 0 && !IsWindowVisible(g.tip)) ShowWindow(g.tip, SW_SHOWNOACTIVATE);
}

static void UpdateOverlayTip() {
    if (!g.overlay || !g.tip) return;
    wchar_t next[ARRAYSIZE(g.tipText)]{};
    BuildTooltip(next, ARRAYSIZE(next));
    if (wcscmp(next, g.tipText) == 0 && g.tipW > 0) return;
    StringCchCopyW(g.tipText, ARRAYSIZE(g.tipText), next);
    PositionOverlayTip();
    if (g.tipAlpha > 0) PaintOverlayTip();
}

static void HideOverlayTip() {
    if (!g.tip) return;
    g.tipShown = false;
    if (g.tipAlpha <= 0) {
        if (IsWindowVisible(g.tip)) ShowWindow(g.tip, SW_HIDE);
        return;
    }
    SetTimer(g.hwnd, TIMER_TIP, 15, nullptr);
}

static void ShowOverlayTip() {
    if (!g.overlay || !g.tip || g.tipShown || !g.overlayVisible) return;
    if (!g.tipText[0] || g.tipW <= 0) UpdateOverlayTip();
    PositionOverlayTip();
    g.tipShown = true;
    if (g.tipAlpha <= 0) g.tipAlpha = 24;
    PaintOverlayTip();
    SetTimer(g.hwnd, TIMER_TIP, 15, nullptr);
}

static void AnimateOverlayTip() {
    if (!g.tip || !g.overlay) {
        KillTimer(g.hwnd, TIMER_TIP);
        return;
    }
    g.tipAlpha = g.tipShown ? std::min(255, g.tipAlpha + 34)
                            : std::max(0, g.tipAlpha - 28);
    if (g.tipAlpha <= 0) {
        ShowWindow(g.tip, SW_HIDE);
        KillTimer(g.hwnd, TIMER_TIP);
        return;
    }
    PaintOverlayTip();
    if (g.tipShown && g.tipAlpha >= 255) KillTimer(g.hwnd, TIMER_TIP);
}

static bool TaskBarVisibleForOverlay() {
    QUERY_USER_NOTIFICATION_STATE qs = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&qs))) {
        // QUNS_BUSY (2) is also reported when a foreground app is busy; the
        // taskbar itself is still visible, so only back off for real
        // full-screen/presentation/absence states.
        if (qs == QUNS_NOT_PRESENT || qs == QUNS_RUNNING_D3D_FULL_SCREEN || qs == QUNS_PRESENTATION_MODE)
            return false;
    }
    return true;
}

static void ClearOverlayPosition() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
        RegDeleteValueW(key, L"OverlayX");
        RegCloseKey(key);
    }
}

// V20: make the widget a real child of the Windows taskbar itself rather than
// a topmost window floating above it. Explorer now paints it as part of the
// taskbar, so opening/closing the tray flyout no longer leaves a hole or makes
// the badge flicker.
static bool EnsureOverlayEmbedded(HWND tray) {
    if (!g.overlay || !tray) return false;
    if (g.preview) return true;
    if ((GetWindowLongPtrW(g.overlay, GWL_STYLE) & WS_CHILD) && GetParent(g.overlay) == tray) return true;
    if (g.overlayVisible) { ShowWindow(g.overlay, SW_HIDE); g.overlayVisible = false; }
    g.tipShown = false;
    LONG_PTR style = GetWindowLongPtrW(g.overlay, GWL_STYLE);
    style = (style & ~WS_POPUP) | WS_CHILD;
    SetWindowLongPtrW(g.overlay, GWL_STYLE, style);
    LONG_PTR ex = GetWindowLongPtrW(g.overlay, GWL_EXSTYLE);
    ex &= ~WS_EX_TOPMOST;
    SetWindowLongPtrW(g.overlay, GWL_EXSTYLE, ex);
    if (!SetParent(g.overlay, tray)) return false;
    // Changing parentage through SetParent needs a frame refresh to make the
    // new child style effective on some Windows builds.
    SetWindowPos(g.overlay, HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    g.overlayPainted = false;
    return true;
}

// A borderless full-screen app (or the Start menu over it) owns the pixels
// where the taskbar lives. Windows then gives TrayNotifyWnd an extra temporary
// slot for its notification bell. Do not use that expanded tray edge as our X
// while the taskbar is being covered / revealed by Win.
static bool ForegroundCoversTaskbar(const RECT& taskbar) {
    HWND foreground = GetForegroundWindow();
    // A zero foreground HWND happens during the Task View (Win+Tab)
    // transition. Do not treat that momentary gap as evidence of a new
    // desktop tray width.
    if (!foreground || foreground == g.hwnd || foreground == g.overlay) return true;
    RECT fr{};
    if (!GetWindowRect(foreground, &fr)) return true;
    if (fr.left <= taskbar.left && fr.right >= taskbar.right &&
        fr.top < taskbar.bottom && fr.bottom >= taskbar.bottom) return true;
    // The Start/Search surface is a CoreWindow docked to the bottom of the
    // work area (above, not over, the taskbar). It is what Win opens while a
    // borderless game is foreground, so it also owns the revealed-tray state.
    wchar_t cls[64]{};
    if (GetClassNameW(foreground, cls, 64)) {
        // Start/Search are CoreWindow; Task View is hosted by
        // XamlExplorerHostIslandWindow; during the shell transition the
        // foreground can also be the taskbar or a staging window.
        if (_wcsicmp(cls, L"Windows.UI.Core.CoreWindow") == 0 ||
            _wcsicmp(cls, L"XamlExplorerHostIslandWindow") == 0 ||
            _wcsicmp(cls, L"MultitaskingViewFrame") == 0 ||
            _wcsicmp(cls, L"ForegroundStaging") == 0 ||
            _wcsicmp(cls, L"Shell_TrayWnd") == 0 ||
            _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0) return true;
    }
    return false;
}

static bool LayoutOverlay() {
    if (!g.overlay) return false;
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    HWND notify = tray ? FindWindowExW(tray, nullptr, L"TrayNotifyWnd", nullptr) : nullptr;
    RECT tr{}, nr{};
    if (!tray || !notify || !GetWindowRect(tray, &tr) || !GetWindowRect(notify, &nr)) {
        if (g.overlayVisible) { ShowWindow(g.overlay, SW_HIDE); g.overlayVisible = false; }
        return false;
    }
    if (!EnsureOverlayEmbedded(tray)) {
        if (g.overlayVisible) { ShowWindow(g.overlay, SW_HIDE); g.overlayVisible = false; }
        return false;
    }
    const int taskbarH = int(tr.bottom - tr.top);
    UINT dpi = GetDpiForWindow(tray);
    if (!dpi) dpi = GetDpiForSystem();
    if (!dpi) dpi = 96;
    // Fixed 1 x 2 widget: 32 x 16 logical px at 100% DPI, drawn only by us.
    int pillW = MulDiv(32, int(dpi), 96);
    int pillH = MulDiv(16, int(dpi), 96);
#ifdef PREVIEW_STATES
    if (g.preview && g.previewWidth > 0) pillW = g.previewWidth;
    if (g.preview && g.previewHeight > 0) pillH = g.previewHeight;
#endif
    // Put the badge immediately left of the tray, with a small breathing gap.
    if (tr.bottom - tr.top > tr.right - tr.left || taskbarH < pillH) {
        if (g.overlayVisible) { ShowWindow(g.overlay, SW_HIDE); g.overlayVisible = false; }
        return false;
    }
    const int margin = MulDiv(2, int(dpi), 96);
    const int gap = MulDiv(10, int(dpi), 96);
    // Remember the normal desktop tray edge. Full-screen foreground windows
    // temporarily widen TrayNotifyWnd (bell placeholder), so their measurement
    // must not drag the badge sideways with the Win-key animation.
    const ULONGLONG layoutNow = GetTickCount64();
    if (ForegroundCoversTaskbar(tr)) {
        // Shell animation: never adopt its temporary tray width as a baseline.
        g.candidateTrayLeft = 0;
        g.candidateTraySince = 0;
    } else if (g.desktopTrayLeft == 0) {
        g.desktopTrayLeft = int(nr.left);
    } else if (int(nr.left) == g.desktopTrayLeft) {
        g.candidateTrayLeft = 0;
        g.candidateTraySince = 0;
    } else if (g.candidateTrayLeft != int(nr.left)) {
        g.candidateTrayLeft = int(nr.left);
        g.candidateTraySince = layoutNow;
    } else if (layoutNow - g.candidateTraySince >= 1200) {
        // A genuine desktop layout change (new pinned tray icon, DPI change)
        // must persist before replacing the saved anchor.
        g.desktopTrayLeft = int(nr.left);
        g.candidateTrayLeft = 0;
        g.candidateTraySince = 0;
    }
    const int anchorLeft = g.desktopTrayLeft > 0 ? g.desktopTrayLeft : int(nr.left);
    const int defaultX = anchorLeft - margin - pillW;
    HWND rebar = FindWindowExW(tray, nullptr, L"ReBarWindow32", nullptr);
    RECT rb{};
    const bool haveRebar = rebar && GetWindowRect(rebar, &rb);
    const int x = defaultX;
    if (haveRebar && x < rb.right + gap) {
        if (g.overlayVisible) { ShowWindow(g.overlay, SW_HIDE); g.overlayVisible = false; }
        return false;
    }
    int y = int(tr.top) + (taskbarH - pillH) / 2;
    if (!TaskBarVisibleForOverlay()) {
        if (g.overlayVisible) { ShowWindow(g.overlay, SW_HIDE); g.overlayVisible = false; }
        return true;
    }
    RECT actual{};
    const bool actualOk = GetWindowRect(g.overlay, &actual) != FALSE;
    const bool sameSizeAndY = actualOk && actual.top == y &&
        actual.right - actual.left == pillW && actual.bottom - actual.top == pillH;
    if (g.overlayVisible && sameSizeAndY) {
        if (actual.left == x) {
            g.pendingLayoutX = 0;
            return true;
        }
        // Only horizontal tray-width jitter is debounced. Real taskbar moves
        // (vertical change, DPI change, size change) still take effect at once.
        const ULONGLONG now = GetTickCount64();
        if (g.pendingLayoutX != x) {
            g.pendingLayoutX = x;
            g.pendingLayoutSince = now;
            return true;
        }
        if (now - g.pendingLayoutSince < 1100) return true;
    }
    g.pendingLayoutX = 0;
    HideOverlayTip();
    g.pillX = x; g.pillY = y; g.pillW = pillW; g.pillH = pillH;
    POINT childPos{x, y};
    const bool embedded = (GetWindowLongPtrW(g.overlay, GWL_STYLE) & WS_CHILD) != 0;
    if (embedded) {
        // WS_CHILD coordinates are relative to the taskbar's client area.
        ScreenToClient(tray, &childPos);
        SetWindowPos(g.overlay, HWND_TOP, childPos.x, childPos.y, pillW, pillH,
                     SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
    g.overlayPainted = false;
    PaintOverlay();
    if (!g.overlayPainted) { g.overlayPainted = true; g.trayKey = TrayKey(); UpdateOverlayTip(); }
    return g.overlayVisible;
}


// ---------------------------------------------------------------------------
// Right click only: the two things that are not shown by the icon itself.
// Left click deliberately does nothing.
// ---------------------------------------------------------------------------
static void ShowTrayMenu(HWND owner, POINT pt) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    const bool autoOn = IsAutostartEnabled();
    AppendMenuW(menu, MF_STRING | (autoOn ? MF_CHECKED : MF_UNCHECKED), ID_AUTOSTART, L"开机自启");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_EXIT, L"退出");
    SetForegroundWindow(owner);
    const UINT cmd = UINT(TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, owner, nullptr));
    DestroyMenu(menu);
    if (cmd == ID_AUTOSTART) ToggleAutostart();
    else if (cmd == ID_EXIT) DestroyWindow(g.hwnd);
    PostMessageW(owner, WM_NULL, 0, 0);
}

static LRESULT CALLBACK OverlayProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            return TRUE;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE:
        if (g.tip) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
            // Show immediately on entry; the smooth entrance is painted by
            // our own layered card (no native Tooltip timing or reflow).
            if (!g.tipShown && g.tipText[0]) {
                // A sleeping mouse wakes on movement. Its new reading should
                // already be visible on the very first hover, not one poll later.
                if (!g.preview && (g.link == LINK_ASLEEP || g.link == LINK_WAITING ||
                                   g.link == LINK_UNRESPONSIVE)) PollNow();
                ShowOverlayTip();
            }
        }
        return 0;
    case WM_MOUSELEAVE:
        HideOverlayTip();
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        // V22: fixed beside the tray, left clicks do nothing.
        return 0;
    case WM_RBUTTONUP:
    case WM_CONTEXTMENU: {
        KillTimer(hwnd, TIMER_TIP);
        HideOverlayTip();
        POINT pt{};
        GetCursorPos(&pt);
        ShowTrayMenu(hwnd, pt);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_NCDESTROY: {
        if (g.overlay == hwnd) {
            KillTimer(g.hwnd, TIMER_TIP);
            g.overlay = nullptr;
            g.tip = nullptr;
            g.overlayVisible = false;
            g.tipShown = false;
            g.tipAlpha = 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static bool CreateOverlay(HINSTANCE instance) {
    WNDCLASSEXW oc{};
    oc.cbSize = sizeof(oc);
    oc.lpfnWndProc = OverlayProc;
    oc.hInstance = instance;
    oc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    oc.lpszClassName = kOverlayClass;
    if (!RegisterClassExW(&oc)) return false;
    g.overlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                kOverlayClass, L"鼠量", WS_POPUP, 0, 0, 80, 28,
                                nullptr, nullptr, instance, nullptr);
    if (!g.overlay) return false;
    WNDCLASSEXW info{};
    info.cbSize = sizeof(info);
    info.lpfnWndProc = DefWindowProcW;
    info.hInstance = instance;
    info.lpszClassName = kInfoClass;
    RegisterClassExW(&info);
    g.tip = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW |
                                WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                            kInfoClass, L"鼠量详情", WS_POPUP, 0, 0, 246, 68,
                            g.overlay, nullptr, instance, nullptr);
    g.tipAlpha = 0;
    g.tipShown = false;
    g.tipW = 0;
    g.tipH = 0;
    g.tipText[0] = 0;
    if (!g.tip) return false;
    return true;
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_TIMER:
        if (wp == TIMER_DEBOUNCE) { KillTimer(hwnd, TIMER_DEBOUNCE); PollNow(); }
        else if (wp == TIMER_POLL) PollNow();
        else if (wp == TIMER_LAYOUT) LayoutOverlay();
        else if (wp == TIMER_TIP) AnimateOverlayTip();
        return 0;
    case WM_DEVICECHANGE:
        if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE || wp == DBT_DEVNODES_CHANGED)
            SetTimer(hwnd, TIMER_DEBOUNCE, 350, nullptr);
        return TRUE;
    case WM_POWERBROADCAST:
        if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND)
            SetTimer(hwnd, TIMER_DEBOUNCE, 600, nullptr);
        return TRUE;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        LayoutOverlay();
        g.trayKey = 0;
        UpdateTray(true);
        return 0;
    case WM_SETTINGCHANGE:
        if (lp && _wcsicmp(reinterpret_cast<LPCWSTR>(lp), L"ImmersiveColorSet") == 0) {
            const bool nowLight = ReadTaskbarLight();
            if (nowLight != g.taskbarLight) {
                g.taskbarLight = nowLight;
                g.trayKey = 0;
                g.overlayPainted = false;
                UpdateTray(true);
            }
        }
        return 0;
    case WM_DESTROY:
        if (g.tip) { DestroyWindow(g.tip); g.tip = nullptr; }
        if (g.overlay) { DestroyWindow(g.overlay); g.overlay = nullptr; }
        PostQuitMessage(0);
        return 0;
    default:
        if (msg == g.taskbarMsg && msg != 0) {
            g.trayKey = 0;
            if (!g.overlay) CreateOverlay(g.instance);
            LayoutOverlay();
            UpdateTray(true);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

// ---------------------------------------------------------------------------
// Startup, preview-only simulation, and clean shutdown
// ---------------------------------------------------------------------------
#ifdef PREVIEW_STATES
static void ApplyPreviewState(const wchar_t* cmd) {
    if (!wcsstr(cmd, L"--preview")) return;
    g.preview = true;
    if (wcsstr(cmd, L"--darkbar")) g.taskbarLight = false;
    if (const wchar_t* p = wcsstr(cmd, L"--width=")) g.previewWidth = _wtoi(p + 8);
    if (const wchar_t* p = wcsstr(cmd, L"--height=")) g.previewHeight = _wtoi(p + 9);
    g.hasReading = true;
    g.percent = 68; g.millivolts = 3920; g.charging = false; g.link = LINK_CONNECTED;
    if (wcsstr(cmd, L"lowcharge")) { g.percent = 12; g.millivolts = 3580; g.charging = true; }
    else if (wcsstr(cmd, L"charging")) { g.charging = true; g.millivolts = 4150; }
    else if (wcsstr(cmd, L"low")) { g.percent = 12; g.millivolts = 3580; }
    else if (wcsstr(cmd, L"mid")) { g.percent = 38; g.millivolts = 3730; }
    else if (wcsstr(cmd, L"single")) { g.percent = 7; g.millivolts = 3520; }
    else if (wcsstr(cmd, L"full")) { g.percent = 100; g.millivolts = 4260; g.charging = true; }
    else if (wcsstr(cmd, L"sleep")) { g.link = LINK_ASLEEP; g.charging = false; }
    else if (wcsstr(cmd, L"empty")) { g.hasReading = false; g.link = LINK_NO_RECEIVER; g.percent = 0; }
}

// High-resolution, transparent PNG export for the design/QA preview only.
// The taskbar itself can never show more pixels than its 32 px logical slot,
// but the same vector renderer can produce pristine 1024 px artwork.
static bool ExportPreviewPng(const wchar_t* path, int px) {
    if (px < 64 || px > 2048) return false;
    Gp::Bitmap art(px, px, PixelFormat32bppPARGB);
    if (!RenderIOSBattery(art, px, px)) return false;
    // Save as straight alpha PNG (PARGB image encoders write premultiplied RGB).
    Gp::Bitmap straight(px, px, PixelFormat32bppARGB);
    {
        Gp::Graphics g(&straight);
        g.SetCompositingMode(Gp::CompositingModeSourceCopy);
        g.DrawImage(&art, 0, 0, px, px);
    }
    UINT count = 0, bytes = 0;
    Gp::GetImageEncodersSize(&count, &bytes);
    if (!bytes) return false;
    auto* info = static_cast<Gp::ImageCodecInfo*>(HeapAlloc(GetProcessHeap(), 0, bytes));
    if (!info) return false;
    bool ok = false;
    if (Gp::GetImageEncoders(count, bytes, info) == Gp::Ok) {
        for (UINT i = 0; i < count; ++i) {
            if (wcscmp(info[i].MimeType, L"image/png") == 0) {
                ok = straight.Save(path, &info[i].Clsid, nullptr) == Gp::Ok;
                break;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, info);
    return ok;
}
#endif

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR cmd, int) {
    // The manifest also requests PerMonitorV2; this keeps preview builds crisp
    // even when compiled without the resource script.
    if (HMODULE user = GetModuleHandleW(L"user32.dll")) {
        using SetCtx = BOOL(WINAPI*)(HANDLE);
        if (auto setCtx = reinterpret_cast<SetCtx>(GetProcAddress(user, "SetProcessDpiAwarenessContext")))
            setCtx(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4)));
    }
    g.instance = instance;
    wchar_t cmdCopy[1024]; StringCchCopyW(cmdCopy, ARRAYSIZE(cmdCopy), cmd ? cmd : L"");
    g.taskbarLight = ReadTaskbarLight();
#ifdef PREVIEW_STATES
    ApplyPreviewState(cmdCopy);
#endif
    if (!g.preview) { ClearOverlayPosition(); LoadChargeAnchor(); } // fixed position; restore trusted battery anchor
    g.instanceMutex = CreateMutexW(nullptr, FALSE, kMutex);
    if (g.instanceMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(g.instanceMutex);
        return 0;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    wc.hIconSm = wc.hIcon;
    wc.lpszClassName = kClass;
    if (!RegisterClassExW(&wc)) return 1;
    // A hidden message-only-style top-level window: never shown, never painted.
    g.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kClass, L"鼠量", WS_OVERLAPPED,
                             0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (!g.hwnd) return 1;
    g.taskbarMsg = RegisterWindowMessageW(L"TaskbarCreated");
    {
        GUID guid{}; HidD_GetHidGuid(&guid);
        DEV_BROADCAST_DEVICEINTERFACE_W f{};
        f.dbcc_size = sizeof(f);
        f.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
        f.dbcc_classguid = guid;
        g.hidNotify = RegisterDeviceNotificationW(g.hwnd, &f, DEVICE_NOTIFY_WINDOW_HANDLE);
    }
    Gp::GdiplusStartupInput gdipInput;
    if (Gp::GdiplusStartup(&gdiToken, &gdipInput, nullptr) != Gp::Ok) return 1;
#ifdef PREVIEW_STATES
    if (const wchar_t* ex = wcsstr(cmdCopy, L"--export=")) {
        wchar_t outPath[1024]{};
        StringCchCopyW(outPath, ARRAYSIZE(outPath), ex + 9);
        if (wchar_t* space = wcschr(outPath, L' ')) *space = 0;
        int px = 1024;
        if (const wchar_t* sz = wcsstr(cmdCopy, L"--size=")) px = _wtoi(sz + 7);
        const bool ok = ExportPreviewPng(outPath, px);
        if (g.instanceMutex) CloseHandle(g.instanceMutex);
        Gp::GdiplusShutdown(gdiToken);
        return ok ? 0 : 2;
    }
#endif
    // Fixed 1×2 taskbar child immediately left of the tray; no drag/persistence.
    if (CreateOverlay(instance)) {
        LayoutOverlay();
        SetTimer(g.hwnd, TIMER_LAYOUT, 500, nullptr);
    }
    UpdateTray(true);
    PollNow();
    MSG m{};
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    CloseReceiver();
    if (g.hidNotify) UnregisterDeviceNotification(g.hidNotify);
    if (g.instanceMutex) CloseHandle(g.instanceMutex);
    Gp::GdiplusShutdown(gdiToken);
    return int(m.wParam);
}
