// MouseMeterDiag -- read-only compatibility report for bug reports / device support.
// Build: zig c++ -std=c++17 -Os -municode -DUNICODE -D_UNICODE MouseMeterDiag.cpp -o MouseMeterDiag.exe -static -s -lsetupapi -lhid -lole32
// It reads present PnP devices + the undocumented DEVPKEY_Bluetooth_Battery property.
// No files are modified, nothing is sent over the network. Review before sharing.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <setupapi.h>
#include <devpkey.h>
#include <hidsdi.h>
#include <strsafe.h>
#include <cstdio>

static const DEVPROPKEY kPnpBattery = {{0x104ea319,0x6ee2,0x4701,{0xbd,0x47,0x8d,0xdb,0xf4,0x25,0xbb,0xe5}},2};
static bool has(const wchar_t* s, const wchar_t* q) { return s && wcsstr(s, q) != nullptr; }
static bool LooksMouse(const wchar_t* name, const wchar_t* cls) {
    return (cls && _wcsicmp(cls, L"Mouse") == 0) || has(name, L"mouse") || has(name, L"Mouse") || has(name, L"MOUSE") || has(name, L"鼠标") || has(name, L"鼠標");
}
static bool ReadString(HDEVINFO set, SP_DEVINFO_DATA& did, DWORD prop, wchar_t* out, DWORD chars) {
    DWORD type = 0, need = 0; out[0] = 0;
    return SetupDiGetDeviceRegistryPropertyW(set, &did, prop, &type, reinterpret_cast<PBYTE>(out), chars * sizeof(wchar_t), &need) != FALSE && type == REG_SZ;
}
int wmain() {
    wprintf(L"MouseMeter compatibility report (read-only)\n");
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE) { wprintf(L"Cannot enumerate PnP: %lu\n", GetLastError()); return 1; }
    int count = 0, mice = 0, withProp = 0;
    for (DWORD i = 0; i < 1024; ++i) {
        SP_DEVINFO_DATA did{}; did.cbSize = sizeof(did);
        if (!SetupDiEnumDeviceInfo(set, i, &did)) break;
        ++count;
        wchar_t name[512]{}, cls[128]{};
        ReadString(set, did, SPDRP_FRIENDLYNAME, name, ARRAYSIZE(name));
        ReadString(set, did, SPDRP_CLASS, cls, ARRAYSIZE(cls));
        const bool candidate = LooksMouse(name, cls);
        if (candidate) ++mice;
        DEVPROPTYPE type = 0; BYTE data[64]{}; DWORD need = 0;
        bool prop = SetupDiGetDevicePropertyW(set, &did, &kPnpBattery, &type, data, sizeof(data), &need, 0) != FALSE;
        if (prop) ++withProp;
        if (!candidate && !prop) continue;
        wprintf(L"%ls | class=%ls | name=%ls", candidate ? L"MOUSE" : L"BATTERY-PROPERTY", cls, name[0] ? name : L"(none)");
        if (prop) {
            wprintf(L" | PnP-battery=");
            if (type == DEVPROP_TYPE_BYTE && need >= 1) wprintf(L"%u", unsigned(data[0]));
            else if (type == DEVPROP_TYPE_UINT16 && need >= 2) wprintf(L"%u", unsigned(*reinterpret_cast<WORD*>(data)));
            else if (type == DEVPROP_TYPE_UINT32 && need >= 4) wprintf(L"%u", unsigned(*reinterpret_cast<DWORD*>(data)));
            else wprintf(L"(type%lu,bytes%lu)", (unsigned long)type, (unsigned long)need);
        }
        wprintf(L"\n");
    }
    wprintf(L"Summary: %d present devices, %d mouse-like, %d expose DEVPKEY_Bluetooth_Battery\n", count, mice, withProp);
    SetupDiDestroyDeviceInfoList(set);

    GUID guid{}; HidD_GetHidGuid(&guid);
    HDEVINFO hs = SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (hs != INVALID_HANDLE_VALUE) {
        wprintf(L"Vendor HID interfaces (VID:PID, usage page:usage, input/output bytes):\n");
        for (DWORD i = 0; i < 256; ++i) {
            SP_DEVICE_INTERFACE_DATA id{}; id.cbSize = sizeof(id);
            if (!SetupDiEnumDeviceInterfaces(hs, nullptr, &guid, i, &id)) break;
            DWORD need = 0; SetupDiGetDeviceInterfaceDetailW(hs, &id, nullptr, 0, &need, nullptr);
            if (need < 8) continue;
            auto* d = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, need));
            if (!d) continue; d->cbSize = sizeof(*d);
            if (SetupDiGetDeviceInterfaceDetailW(hs, &id, d, need, nullptr, nullptr)) {
                HANDLE h = CreateFileW(d->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (h != INVALID_HANDLE_VALUE) {
                    HIDD_ATTRIBUTES a{}; a.Size = sizeof(a); PHIDP_PREPARSED_DATA pp = nullptr; HIDP_CAPS c{};
                    if (HidD_GetAttributes(h, &a) && HidD_GetPreparsedData(h, &pp)) {
                        if (HidP_GetCaps(pp, &c) == HIDP_STATUS_SUCCESS && (c.UsagePage >= 0xFF00 || c.UsagePage == 0x0001)) {
                            wchar_t product[130]{}; HidD_GetProductString(h, product, sizeof(product));
                            if (a.VendorID == 0x373B || c.UsagePage >= 0xFF00)
                                wprintf(L"%04X:%04X | %04X:%04X | in=%u out=%u | %ls\n", a.VendorID, a.ProductID, c.UsagePage, c.Usage, c.InputReportByteLength, c.OutputReportByteLength, product);
                        }
                        HidD_FreePreparsedData(pp);
                    }
                    CloseHandle(h);
                }
            }
            HeapFree(GetProcessHeap(), 0, d);
        }
        SetupDiDestroyDeviceInfoList(hs);
    }
    wprintf(L"Report complete. No network access and no files changed.\n");
    return 0;
}
