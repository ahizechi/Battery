// unit: the speaker is reached only over Bluetooth; the device list and the minute between reads are simulated.
// JBL Flip 7: the background reader stops with Bluetooth and starts again with it.
#include <windows.h>
#include <setupapi.h>
#include <atomic>
static std::atomic<int> reads{ 0 };
static HANDLE minute = CreateEventW(nullptr, FALSE, FALSE, nullptr);
static std::atomic<int> waiting{ 0 };
static HDEVINFO FakeDevices(const GUID*, const wchar_t*, HWND, DWORD) { ++reads; return INVALID_HANDLE_VALUE; }
static void FakeSleep(DWORD ms) {
    if (ms < 1000) return Sleep(ms);
    ++waiting;
    WaitForSingleObject(minute, INFINITE);
    --waiting;
}
#define SetupDiGetClassDevsW FakeDevices
#define Sleep FakeSleep
#include "../src/drivers/jbl_speaker.cpp"
#undef Sleep

#include <cassert>

namespace {
void Poll() { PollContext ctx; PollJblSpeaker(ctx); }
void WaitForReads(int n) {
    for (int i = 0; i < 300 && !(reads == n && waiting == 1); ++i) Sleep(10);
    assert(reads == n && waiting == 1);
}
void MinutePasses() { SetEvent(minute); Sleep(100); }
}  // namespace

int main() {
    Poll();
    WaitForReads(1);
    MinutePasses();
    WaitForReads(2);  // keeps reading between polls that are far apart

    StopJblSpeaker();
    MinutePasses();
    assert(reads == 2 && waiting == 0);  // the thread is gone
    Poll();
    WaitForReads(3);

    StopJblSpeaker();
    Poll();  // off and on again within the minute: still one reader
    MinutePasses();
    WaitForReads(4);
    std::puts("JBL Flip 7 tests passed (reads only while Bluetooth is on).");
}
