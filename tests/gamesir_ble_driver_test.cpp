// unit: needs a paired pad; Windows' device lists and Bluetooth calls are answered by fakes.
// GameSir Cyclone Pro over Bluetooth LE: the query outlasts the poll, so what a poll shows depends on the reading's age
// and on when the next poll comes ("Check every").
#include <windows.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <devpropdef.h>
#include <bthledef.h>
#include <bluetoothleapis.h>

#include <cassert>
#include <cstdio>
#include <cwchar>
#include <mutex>
#include <string>
#include <vector>


namespace fake {
ULONGLONG now = 1000000;
int level = 73;  // -1: the pad is off
LPTHREAD_START_ROUTINE query = nullptr;  // started and not finished
PFNBLUETOOTH_GATT_EVENT_CALLBACK onValue = nullptr;
void* context = nullptr;
int waitedMs = 0;

BOOL WINAPI Enum(HDEVINFO, PSP_DEVINFO_DATA, const GUID*, DWORD i, PSP_DEVICE_INTERFACE_DATA) { return i == 0; }
BOOL WINAPI Detail(HDEVINFO, PSP_DEVICE_INTERFACE_DATA, PSP_DEVICE_INTERFACE_DETAIL_DATA_W d, DWORD, PDWORD need, PSP_DEVINFO_DATA) {
    if (need) *need = 64;
    if (d) wcscpy(d->DevicePath, L"pad");
    return d != nullptr;
}
BOOL WINAPI Property(HDEVINFO, PSP_DEVINFO_DATA, const DEVPROPKEY*, DEVPROPTYPE* t, PBYTE b, DWORD, PDWORD, DWORD) {
    *t = DEVPROP_TYPE_STRING;
    wcscpy((wchar_t*)b, L"GameSir-Cyclone Pro");
    return TRUE;
}
BOOL WINAPI Instance(HDEVINFO, PSP_DEVINFO_DATA, PWSTR s, DWORD, PDWORD) {
    wcscpy(s, L"BTHLEDEVICE\\{service}_Dev_VID&1_001122334455\\1");
    return TRUE;
}
HANDLE WINAPI Thread(LPSECURITY_ATTRIBUTES, SIZE_T, LPTHREAD_START_ROUTINE f, LPVOID, DWORD, LPDWORD) {
    assert(!query);
    query = f;
    return CreateEventW(nullptr, TRUE, FALSE, nullptr);
}
DWORD WINAPI Wait(HANDLE h, DWORD ms) {
    if (WaitForSingleObject(h, 0) == WAIT_OBJECT_0) return WAIT_OBJECT_0;
    waitedMs += (int)ms;
    return WAIT_TIMEOUT;
}
HANDLE WINAPI File(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE) {
    return level < 0 ? INVALID_HANDLE_VALUE : CreateEventW(nullptr, TRUE, FALSE, nullptr);
}
HRESULT WINAPI Services(HANDLE, USHORT, PBTH_LE_GATT_SERVICE, USHORT* n, ULONG) { *n = 1; return S_OK; }
HRESULT WINAPI Chars(HANDLE, PBTH_LE_GATT_SERVICE, USHORT, PBTH_LE_GATT_CHARACTERISTIC c, USHORT* n, ULONG);
HRESULT WINAPI Descs(HANDLE, PBTH_LE_GATT_CHARACTERISTIC, USHORT, PBTH_LE_GATT_DESCRIPTOR d, USHORT* n, ULONG) {
    *n = 1;
    if (d) d->DescriptorType = ClientCharacteristicConfiguration;
    return S_OK;
}
HRESULT WINAPI Register(HANDLE, BTH_LE_GATT_EVENT_TYPE, PVOID, PFNBLUETOOTH_GATT_EVENT_CALLBACK f, PVOID ctx, BLUETOOTH_GATT_EVENT_HANDLE* e, ULONG) {
    onValue = f;
    context = ctx;
    *e = nullptr;
    return S_OK;
}
HRESULT WINAPI SetDesc(HANDLE, PBTH_LE_GATT_DESCRIPTOR, PBTH_LE_GATT_DESCRIPTOR_VALUE, ULONG) { return S_OK; }
HRESULT WINAPI SetValue(HANDLE, PBTH_LE_GATT_CHARACTERISTIC, PBTH_LE_GATT_CHARACTERISTIC_VALUE, BTH_LE_GATT_RELIABLE_WRITE_CONTEXT, ULONG) {
    BYTE buf[sizeof(BTH_LE_GATT_CHARACTERISTIC_VALUE) + 19] = {};
    auto* v = (PBTH_LE_GATT_CHARACTERISTIC_VALUE)buf;
    v->DataSize = 19;
    v->Data[18] = (BYTE)level;
    BLUETOOTH_GATT_VALUE_CHANGED_EVENT ev{};
    ev.CharacteristicValue = v;
    onValue(CharacteristicValueChangedEvent, &ev, context);
    return S_OK;
}
}  // namespace fake

#define GetTickCount64() fake::now
#include "../src/drivers/drivers.h"
#include "../src/drivers/gamesir_ble_protocol.h"
#define Sleep(ms) ((void)0)
#define SetupDiGetClassDevsW(a, b, c, d) ((HDEVINFO)1)
#define SetupDiDestroyDeviceInfoList(a) TRUE
#define SetupDiCreateDeviceInfoList(a, b) ((HDEVINFO)1)
#define SetupDiOpenDeviceInfoW(a, b, c, d, e) TRUE
#define SetupDiEnumDeviceInterfaces fake::Enum
#define SetupDiGetDeviceInterfaceDetailW fake::Detail
#define SetupDiGetDevicePropertyW fake::Property
#define SetupDiGetDeviceInstanceIdW fake::Instance
#define CM_Get_Parent(a, b, c) (*(a) = 1, CR_SUCCESS)
#define CM_Get_Device_IDW(a, b, c, d) ((void)(b), CR_SUCCESS)
#define CreateThread fake::Thread
#define WaitForSingleObject fake::Wait
#define CreateFileW fake::File
#define BluetoothGATTGetServices fake::Services
#define BluetoothGATTGetCharacteristics fake::Chars
#define BluetoothGATTGetDescriptors fake::Descs
#define BluetoothGATTRegisterEvent fake::Register
#define BluetoothGATTUnregisterEvent(a, b) S_OK
#define BluetoothGATTSetDescriptorValue fake::SetDesc
#define BluetoothGATTSetCharacteristicValue fake::SetValue
#include "../src/drivers/gamesir_ble.cpp"

HRESULT WINAPI fake::Chars(HANDLE, PBTH_LE_GATT_SERVICE, USHORT, PBTH_LE_GATT_CHARACTERISTIC c, USHORT* n, ULONG) {
    *n = 1;
    if (c) {
        c->CharacteristicUuid.IsShortUuid = TRUE;
        c->CharacteristicUuid.Value.ShortUuid = kInfoChar;
        c->IsNotifiable = TRUE;
    }
    return S_OK;
}

namespace {
PollContext Poll(unsigned nextPollMs, bool early = false) {
    PollContext ctx;
    ctx.early = early;
    ctx.nextPollMs = nextPollMs;
    PollGameSirBle(ctx);
    return ctx;
}
void FinishQuery(unsigned afterMs) {
    fake::now += afterMs;
    assert(fake::query);
    auto f = fake::query;
    fake::query = nullptr;
    f(nullptr);
}
}  // namespace

int main() {
    const unsigned hour = 3600 * 1000, minute = 60 * 1000;

    // "Check every hour". The level arrives after the poll: a second poll comes for it, and nothing waits.
    auto ctx = Poll(hour);
    assert(fake::waitedMs == 0 && ctx.out.empty() && ctx.againMs > 0 && ctx.againMs <= 5000);
    FinishQuery(ctx.againMs);
    ctx = Poll(hour, true);
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 73 && ctx.againMs == 0);

    // An hour later: the old level stays until the new one is in.
    fake::now += hour;
    fake::level = 60;
    ctx = Poll(hour);
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 73 && ctx.againMs > 0);
    FinishQuery(ctx.againMs);
    ctx = Poll(hour, true);
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 60 && ctx.againMs == 0);

    // The pad was switched off: a few early polls while the query runs, then its old level is no longer reported.
    fake::now += hour;
    fake::level = -1;
    int polls = 0;
    ULONGLONG began = fake::now;
    for (ctx = Poll(hour); fake::now - began < 60 * 1000; ctx = Poll(hour, true)) {
        assert(ctx.againMs > 0 && ++polls <= 6);
        fake::now += ctx.againMs;
    }
    FinishQuery(0);
    ctx = Poll(hour, true);  // more than the retry time later, yet it is not asked again before the next hour
    assert(ctx.out.empty() && ctx.againMs == 0 && !fake::query);
    fake::now += hour;
    ctx = Poll(hour);
    assert(ctx.out.empty());  // also not while it is asked again
    FinishQuery(1000);

    // "Check every minute": the next poll is soon enough, so no extra ones; one failed query keeps the level.
    fake::now += hour;
    fake::level = 50;
    ctx = Poll(minute);
    assert(ctx.againMs == 0);
    FinishQuery(3000);
    fake::now += minute;
    ctx = Poll(minute);
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 50);
    fake::level = -1;
    fake::now += 2 * minute;
    Poll(minute);
    FinishQuery(3000);
    ctx = Poll(minute);
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 50 && ctx.againMs == 0);

    std::puts("gamesir_ble_driver_test: ok");
}
