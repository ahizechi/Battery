// Glorious Model I 2 Wireless (receiver 093A:821D).
//
// The receiver broadcasts the level every 20-40 s as input report 6 on the vendor collection
// FF00:FF00 (interface 1). It answers no query, so this driver only listens: one read-only handle
// stays open per receiver between polls, and Windows queues the frames meanwhile.
//
// The cable (093A:821A) sends nothing; when it is present the mouse is on its cable and shown as
// charging, keeping the last level the receiver reported.
//
// Protocol: glorious_model_i2_protocol.h. Frames only come over the receiver; Bluetooth uses a
// different layout and is not handled here.
#include "drivers.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <memory>
#include <set>

#include "glorious_model_i2_protocol.h"

namespace {

constexpr USHORT kVid = 0x093A;
constexpr USHORT kReceiver = 0x821D;
constexpr USHORT kCable = 0x821A;
constexpr ULONGLONG kFrameFreshMs = 90000;  // frames every 20-40 s; older means the mouse is off

struct Listener {
    std::unique_ptr<HidDev> dev;
    int percent = -1;
    ULONGLONG lastFrameAt = 0;
};

std::map<std::wstring, Listener> g_listeners;

bool IsBatteryCollection(const HidColl& c) {
    return c.iface == 1 && c.page() == 0xFF00 && c.usage() == 0xFF00 && c.inLen() == 8;
}

}  // namespace

void PollGloriousModelI2(PollContext& ctx) {
    if (ctx.IsClaimed(kVid, kReceiver)) return;
    std::set<std::wstring> present;
    for (const HidColl* c : ctx.Find(kVid, kReceiver, IsBatteryCollection)) {
        present.insert(c->path);
        Listener& l = g_listeners[c->path];
        const bool fresh = !l.dev;
        if (fresh) {
            l.dev = std::make_unique<HidDev>();
            if (!l.dev->OpenReadOnly(*c)) {
                g_listeners.erase(c->path);
                continue;
            }
        }
        // Drain everything queued since the last poll. A new listener waits up to 5 s for its first
        // frame; afterwards a short read is enough.
        const ULONGLONG until = GetTickCount64() + (fresh ? 5000 : 0);
        std::vector<BYTE> report;
        for (;;) {
            const LONGLONG left = (LONGLONG)until - (LONGLONG)GetTickCount64();
            const int wait = fresh ? (int)std::max<LONGLONG>(1, left) : 30;
            if (fresh && left <= 0) break;
            if (l.dev->Read(report, wait) < 3) break;
            int percent = -1;
            if (!glorious_model_i2::ParseBatteryReport(report, percent)) continue;
            l.percent = percent;
            l.lastFrameAt = GetTickCount64();
        }
        if (l.percent < 0) continue;
        const bool cable = !ctx.Find(kVid, kCable, [](const HidColl&) { return true; }).empty();
        if (!cable && GetTickCount64() - l.lastFrameAt > kFrameFreshMs) continue;  // off: grace keeps the value
        DeviceStatus s;
        s.key = L"glorious:model-i-2";
        s.name = L"Glorious Model I 2 Wireless";
        s.kind = DeviceKind::Mouse;
        s.via = L"2.4 GHz receiver";
        s.percent = l.percent;
        s.charging = cable;
        s.graceSec = 1800;
        ctx.Add(s, kVid, kReceiver);
        break;
    }
    for (auto it = g_listeners.begin(); it != g_listeners.end();)
        it = present.count(it->first) ? std::next(it) : g_listeners.erase(it);
}
