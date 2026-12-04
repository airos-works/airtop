#pragma once
#include <SupportDefs.h>
#include <string>
#include <vector>

// What the NVIDIA resource manager (the nvidia_rm driver) tells about the
// GPU. Each group is independent: a driver that refuses one control still
// fills the others.
struct GpuStats {
    bool valid = false;
    std::string name;
    int pstate = -1;
    bool hasLoad = false; double load = 0, memoryLoad = 0, encoder = 0, decoder = 0;
    bool hasMemory = false; uint64 memoryTotal = 0, memoryUsed = 0;
    bool hasTemperature = false; double temperature = 0, hottest = 0;
    bool hasPower = false; double watts = 0;
    bool hasClocks = false; double graphicsMHz = 0, memoryMHz = 0;
};

// Reads GpuStats through /dev/nvidiactl with a resman client of its own. It
// never opens the card's own device (/dev/graphics/nvidia0), so it cannot
// power the GPU up or down: with no one using the card it reports nothing.
class NvidiaGpu {
public:
    ~NvidiaGpu();
    bool Sample(GpuStats& stats);
private:
    bool Open();
    void Close();
    int Control(uint32 command, void* params, uint32 size);
    int fFd = -1;
    uint32 fClient = 0, fDevice = 0, fSubdevice = 0;
    bigtime_t fRetry = 0;
    uint64 fUtilizationTime = 0;
    unsigned fAverageChannel = 0, fHottestChannel = 0;
    uint8 fThermalHeader[8] = {};
    bool fThermal = false;
    std::string fName;
    std::vector<uint8> fBuffer;
};
