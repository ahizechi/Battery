// FNATIC BOLT and EWEADN X23 Pro.
#include "drivers.h"

#include <map>
#include <memory>

#include "ask.h"

// FNATIC BOLT on its wireless receiver (2F0E:0203) or USB cable (2F0E:0204); from USBPcap captures. A read-only 0C query on the receiver's interface 1 (vendor collection
// 00FF:0001, 65-byte reports) answers 0C LL (level %). The cable's own 0C reply can say 100 % all along, so it is
// never asked: with the cable plugged in the mouse is shown on the cable, charging (inferred, not a hardware flag),
// with the receiver's level, or the last receiver level for up to 15 minutes.
void PollFnatic(PollContext& ctx) {
    constexpr USHORT kVid = 0x2F0E, kReceiver = 0x0203, kCable = 0x0204;
    static int lastLevel = -1;
    static ULONGLONG lastAt = 0;
    auto any = [](const HidColl&) { return true; };
    bool cable = !ctx.Find(kVid, kCable, any).empty(), dongle = !ctx.Find(kVid, kReceiver, any).empty();
    if (!cable && !dongle) return;
    if ((cable && ctx.IsClaimed(kVid, kCable)) || (dongle && ctx.IsClaimed(kVid, kReceiver))) return;
    int level = -1;
    if (dongle) {
        for (const HidColl* c : ctx.Find(kVid, kReceiver, [](const HidColl& c) {
                 return c.iface == 1 && c.page() == 0x00FF && c.usage() == 0x0001 && c.inLen() == 65 && c.outLen() == 65;
             })) {
            HidDev d;
            if (!d.Open(*c)) continue;
            if (AskHid(d, { 0x00, 0x0C }, 1200, [&](const std::vector<BYTE>& r) {
                    if (r.size() != 64 || r[0] != 0x0C || r[1] > 100) return false;
                    level = r[1];
                    return true;
                }))
                break;
        }
    }
    ULONGLONG now = GetTickCount64();
    if (level >= 0) {
        lastLevel = level;
        lastAt = now;
    } else if (lastLevel >= 0 && now - lastAt <= 15 * 60 * 1000) {
        level = lastLevel;
    } else {
        lastLevel = -1;
    }
    DeviceStatus s;
    s.key = L"fnatic:bolt";
    s.name = L"FNATIC BOLT";
    s.kind = DeviceKind::Mouse;
    s.via = cable ? L"USB cable" : L"2.4 GHz receiver";
    s.graceSec = 60;
    s.percent = level;
    s.charging = cable && level != 100;
    if (!cable && level < 0) s.connected = false;
    ctx.Add(s, kVid, cable ? kCable : kReceiver);
    if (cable) ctx.Claim(kVid, kCable);
    if (dongle) ctx.Claim(kVid, kReceiver);
}

// EWEADN X23 Pro on its 2.4 GHz receiver (04F3:026F, "X23 Pro Receiver"). Protocol as documented by
// eweadn-battery-tray (MIT, github.com/17iii/eweadn-battery-tray, EweadnBattery.cs), verified on real 04F3:026F
// hardware: the 000A:0000 collection (32-byte input report) pushes
// 04 01 02 02 LL ... (LL = level %) about every 5 s with nothing written. No charging flag. The handle stays open
// between polls so the reports queue up.
void PollEweadnX23(PollContext& ctx) {
    constexpr USHORT kVid = 0x04F3, kPid = 0x026F;
    struct Listener {
        std::unique_ptr<HidDev> dev;
        ULONGLONG openedAt = 0;
    };
    static std::map<std::wstring, Listener> open;
    if (ctx.IsClaimed(kVid, kPid)) return;
    auto colls = ctx.Find(kVid, kPid, [](const HidColl& c) { return c.page() == 0x000A && c.inLen() == 32; });
    if (colls.empty()) {
        open.clear();
        return;
    }
    DeviceStatus s;
    s.key = L"eweadn:026f";
    s.name = L"EWEADN X23 Pro";
    s.kind = DeviceKind::Mouse;
    s.via = L"2.4 GHz receiver";
    s.graceSec = 1800;
    s.connected = false;
    bool starting = false;
    for (const HidColl* c : colls) {
        Listener& l = open[c->path];
        if (!l.dev) {
            l.dev = std::make_unique<HidDev>();
            if (!l.dev->OpenReadOnly(*c)) { open.erase(c->path); continue; }
            l.openedAt = GetTickCount64();
        }
        std::vector<BYTE> r;
        int level = -1;
        // Drain what queued since the last poll; the newest counts.
        const ULONGLONG drained = GetTickCount64() + 500;  // a device that never pauses must not hold the poll
        while (GetTickCount64() < drained && l.dev->Read(r, 30) >= 0)
            if (r.size() >= 5 && r[0] == 0x04 && (r[1] | r[2] | r[3]) && r[4] <= 100) level = r[4];
        if (level >= 0) {
            s.percent = level;
            s.connected = true;
            break;
        }
        // Nothing queued means the mouse is asleep or off, once the handle has been open for a report's time.
        const ULONGLONG listening = GetTickCount64() - l.openedAt;
        if (listening < 6000) {
            starting = true;
            ctx.PollAgain((unsigned)(6000 - listening));
        }
    }
    if (starting && !s.connected) {
        ctx.Claim(kVid, kPid);
        return;
    }
    s.silent = !s.connected;
    ctx.Add(s, kVid, kPid);
}
