#pragma once
#include <string>
#include <vector>
#include <utility>

enum class DeviceKind { Other, Mouse, Headset, Keyboard, Gamepad, Phone, Microphone, Speaker };

// One battery-powered device, as seen during a single poll.
struct DeviceStatus {
    std::wstring key;          // stable identity across polls (used for the tray icon id)
    std::wstring name;         // human readable name
    std::wstring via;          // "2.4 GHz receiver", "Bluetooth", "USB cable", ...
    DeviceKind kind = DeviceKind::Other;
    int  percent    = -1;      // 0..100, or -1 when unknown right now
    std::wstring detail;       // extra breakdown for the tooltip, e.g. "L 80%, R 75%, case 40%"
    std::wstring levelText;    // set when the device only reports coarse levels ("Low", "Full"...)
    bool charging   = false;
    bool full       = false;   // on power and fully charged (charging may also be set)
    bool asleep     = false;   // receiver answered but the device is sleeping (keep last value)
    bool connected  = true;    // false: receiver present, device switched off (hidden)
    int  millivolts = 0;       // battery voltage when reported (0 = unknown)
    int  graceSec   = 0;       // keep showing the last value this long if the device stops answering
    bool silent     = false;   // receiver present but the device gave no answer: the last value counts for
                               // graceSec, then it is off (set with connected = false)
    unsigned short vid = 0;    // USB / Bluetooth HID vendor id when known (picks the brand color)
    unsigned short pid = 0;    // HID product id of the collection the driver read (0 = not a HID device)
};

// Drops repeats of the same device. Two nodes can describe one physical device (a mouse behind its
// receiver answers on the receiver's node and on its own), and every driver names a device by its
// identity, so entries that share a key are one device and only the first is kept.
inline std::vector<DeviceStatus> DedupeByKey(std::vector<DeviceStatus> list) {
    std::vector<DeviceStatus> out;
    out.reserve(list.size());
    for (auto& s : list) {
        bool seen = false;
        for (const auto& k : out) seen = seen || k.key == s.key;
        if (!seen) out.push_back(std::move(s));
    }
    return out;
}

// Queries every supported device (Linux build). Blocking (can take a second or two); call from a worker thread.
std::vector<DeviceStatus> PollAllDevices();

// What a poll may read (Windows). A source that is off is not touched at all: no device opened, no
// program run, no Bluetooth scan.
struct PollOptions {
    bool bluetooth = true;       // Bluetooth devices: Windows' levels, AirPods / Fast Pair broadcasts,
                                 // Galaxy Buds, Nothing Ear, GameSir over BLE, and every Bluetooth HID device
    bool xinput = true;          // Xbox / XInput controllers
    std::vector<std::pair<unsigned short, unsigned short>> skip;  // VID:PID never opened (hidden devices)
    unsigned nextPollMs = ~0u;   // when the next poll comes anyway; ~0u: there is none
    bool early = false;          // this is the poll that `againMs` asked for
};
// `againMs` (optional) receives how soon to poll again for a level that is on its way; 0 when there is none.
std::vector<DeviceStatus> PollDevices(const PollOptions& options, unsigned* againMs = nullptr);

// Prints every HID collection (for adding support for new devices).
std::wstring DumpHidCollections();
