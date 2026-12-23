#pragma once
// Battery readers of protocol families that several vendors share, next to the driver named in each comment.
#include "drivers.h"

// Nordic FFA0 feature report 05, command 15 status (sprime.cpp; Ninjutso Sora V2 speaks it too).
// Fills connected / percent / charging / full; true when the device answered.
bool NordicStatusRead(HidDev& device, bool cable, DeviceStatus& status);

// DriverCore ("XVI") feature report 0: SET 00 00 00 02 02 00 83, GET [A1 .. 02 .. 83 charging percent]
// (lamzu.cpp; Glorious, WLMouse, Arbiter, Hitscan, G-Wolves and MCHOSE A5 use it too). Percent 0 means a
// dongle without its mouse.
bool DriverCoreRead(HidDev& device, int& percent, bool& charging);
