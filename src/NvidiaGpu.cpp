#include "NvidiaGpu.h"
#include "NvidiaTelemetry.h"
#include <Drivers.h>
#include <OS.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstring>

// The resman ioctl interface as nvidia_rm publishes it: NVIDIA's escape
// codes above B_DEVICE_OP_CODES_END, with the parameter size as the length.
// The structures mirror nvos.h and the ctrl2080 headers of NVIDIA's
// open-gpu-kernel-modules (MIT); the sizes are checked below.
namespace {
enum : uint32 {
    kIoctlBase = B_DEVICE_OP_CODES_END + 1,
    kEscFree = 0x29, kEscControl = 0x2a, kEscAlloc = 0x2b,
    kRootClient = 0x41, kDevice = 0x80, kSubdevice = 0x2080,
    kGetName = 0x20800110, kGetFbInfo = 0x20801303, kGetPState = 0x20802068,
    kGetUtilSamples = 0x20802096, kGetClocks = 0x20809004,
    kGetThermalInfo = 0x2080853a, kGetThermalStatus = 0x2080853b, kGetPower = 0x2080a613,
};
struct AllocParams { uint32 hRoot, hParent, hNew, hClass; uint64 params; uint32 size, status; };
struct ControlParams { uint32 hClient, hObject, cmd, flags; uint64 params; uint32 size, status; };
struct FreeParams { uint32 hRoot, hParent, hOld, status; };
struct DeviceAllocParams { uint32 deviceId, hClientShare, hTargetClient, hTargetDevice, flags;
    uint32 pad; uint64 vaSpaceSize, vaStartInternal, vaLimitInternal; uint32 vaMode, pad2; };
struct FbInfo { uint32 index, data; };
struct FbInfoParams { uint32 count; FbInfo list[57]; };
struct NameParams { uint32 flags; char name[128]; };
static_assert(sizeof(AllocParams) == 32 && sizeof(ControlParams) == 32 && sizeof(FreeParams) == 16);
static_assert(sizeof(DeviceAllocParams) == 56 && sizeof(FbInfoParams) == 460 && sizeof(NameParams) == 132);
enum : uint32 { kFbTotalKiB = 8, kFbHeapKiB = 9, kFbHeapFreeKiB = 0x16 };

int Ioctl(int fd, uint32 escape, void* params, size_t size) {
    int result;
    do result = ioctl(fd, kIoctlBase + escape, params, size);
    while (result < 0 && (errno == EINTR || errno == EAGAIN));
    return result;
}
}

NvidiaGpu::~NvidiaGpu() { Close(); }

bool NvidiaGpu::Open() {
    fFd = open("/dev/nvidiactl", O_RDWR | O_CLOEXEC);
    if (fFd < 0) return false;
    AllocParams client{};
    client.hClass = kRootClient;
    if (Ioctl(fFd, kEscAlloc, &client, sizeof(client)) < 0 || client.status) { Close(); return false; }
    fClient = client.hNew;
    DeviceAllocParams deviceParams{};
    deviceParams.hClientShare = fClient;
    AllocParams device{fClient, fClient, 0, kDevice, uint64(addr_t(&deviceParams)), sizeof(deviceParams), 0};
    if (Ioctl(fFd, kEscAlloc, &device, sizeof(device)) < 0 || device.status) { Close(); return false; }
    fDevice = device.hNew;
    AllocParams subdevice{fClient, fDevice, 0, kSubdevice, 0, 0, 0};
    if (Ioctl(fFd, kEscAlloc, &subdevice, sizeof(subdevice)) < 0 || subdevice.status) { Close(); return false; }
    fSubdevice = subdevice.hNew;

    NameParams name{};
    if (Control(kGetName, &name, sizeof(name)) == 0) {
        name.name[sizeof(name.name) - 1] = 0;
        fName = name.name;
    }
    // Which thermal channels the GPU has, asked once.
    using namespace NvidiaTelemetry;
    fBuffer.assign(kThermalInfoSize, 0);
    fThermal = Control(kGetThermalInfo, fBuffer.data(), kThermalInfoSize) == 0;
    if (fThermal) {
        memcpy(fThermalHeader, fBuffer.data(), sizeof(fThermalHeader));
        fAverageChannel = ThermalAverageChannel(fBuffer.data(), fBuffer.size());
        fHottestChannel = ThermalMaximumChannel(fBuffer.data(), fBuffer.size());
    }
    fUtilizationTime = 0;
    return true;
}

void NvidiaGpu::Close() {
    if (fFd >= 0 && fClient) {
        FreeParams free{fClient, 0, fClient, 0};
        Ioctl(fFd, kEscFree, &free, sizeof(free));
    }
    if (fFd >= 0) close(fFd);
    fFd = -1; fClient = fDevice = fSubdevice = 0; fThermal = false;
}

int NvidiaGpu::Control(uint32 command, void* params, uint32 size) {
    ControlParams control{fClient, fSubdevice, command, 0, uint64(addr_t(params)), size, 0};
    if (Ioctl(fFd, kEscControl, &control, sizeof(control)) < 0) return errno ? errno : -1;
    return int(control.status);
}

bool NvidiaGpu::Sample(GpuStats& stats) {
    using namespace NvidiaTelemetry;
    stats = GpuStats();
    bigtime_t now = system_time();
    if (fFd < 0) {
        // Look again now and then: the card may come up after a monitor does.
        if (now < fRetry) return false;
        fRetry = now + 30000000;
        if (!Open()) return false;
    }
    uint32 pstate = 0;
    if (Control(kGetPState, &pstate, sizeof(pstate)) != 0) {
        // The card went away (or was never usable): start over later.
        Close();
        fRetry = now + 30000000;
        return false;
    }
    stats.valid = true;
    stats.name = fName;
    stats.pstate = PState(pstate);

    FbInfoParams fb{};
    fb.count = 3;
    fb.list[0].index = kFbTotalKiB; fb.list[1].index = kFbHeapKiB; fb.list[2].index = kFbHeapFreeKiB;
    if (Control(kGetFbInfo, &fb, sizeof(fb)) == 0 && fb.list[0].data && fb.list[1].data >= fb.list[2].data) {
        stats.hasMemory = true;
        stats.memoryTotal = uint64(fb.list[0].data) * 1024;
        stats.memoryUsed = uint64(fb.list[1].data - fb.list[2].data) * 1024;
    }

    fBuffer.assign(kUtilSize, 0);
    fBuffer[0] = 2;                                      // perfmon utilization samples
    SetWord(fBuffer.data(), fBuffer.size(), 4, kUtilSamples * kUtilSampleSize);
    if (Control(kGetUtilSamples, fBuffer.data(), kUtilSize) == 0) {
        Utilization u;
        uint64 after = fUtilizationTime;
        if (after == 0) {
            // First look: only the last second, not the whole ring.
            uint64 newest = AverageUtilization(fBuffer.data(), fBuffer.size(), 0, u);
            after = newest > 1000000000 ? newest - 1000000000 : 0;
        }
        uint64 newest = AverageUtilization(fBuffer.data(), fBuffer.size(), after, u);
        if (u.samples) {
            fUtilizationTime = newest;
            stats.hasLoad = true;
            stats.load = u.graphics; stats.memoryLoad = u.memory;
            stats.encoder = u.encoder; stats.decoder = u.decoder;
        }
    }

    if (fThermal) {
        fBuffer.assign(kThermalStatusSize, 0);
        memcpy(fBuffer.data(), fThermalHeader, sizeof(fThermalHeader));
        uint32 mask = Word(fThermalHeader, sizeof(fThermalHeader), 4);
        if (Control(kGetThermalStatus, fBuffer.data(), kThermalStatusSize) == 0
            && ThermalChannel(fBuffer.data(), fBuffer.size(), mask, fAverageChannel, stats.temperature)) {
            stats.hasTemperature = true;
            if (!ThermalChannel(fBuffer.data(), fBuffer.size(), mask, fHottestChannel, stats.hottest))
                stats.hottest = stats.temperature;
        }
    }

    fBuffer.assign(kPowerStatusSize, 0);
    if (Control(kGetPower, fBuffer.data(), kPowerStatusSize) == 0)
        stats.hasPower = Power(fBuffer.data(), fBuffer.size(), stats.watts);

    fBuffer.assign(kClockInfoSize, 0);
    ClockRequest(fBuffer.data(), fBuffer.size());
    if (Control(kGetClocks, fBuffer.data(), kClockInfoSize) == 0)
        stats.hasClocks = Clocks(fBuffer.data(), fBuffer.size(), stats.graphicsMHz, stats.memoryMHz);
    return true;
}
