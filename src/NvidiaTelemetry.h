#pragma once
// Decoding of the NVIDIA resource manager's answers that AirTop shows. Kept
// free of Haiku headers so tests/metrics_test.cpp can check it on any host.
//
// Layouts of the controls NVIDIA leaves out of its open headers (clocks,
// thermal channels, power monitor) follow QuixiAI/nvdriver's notes on the
// 580 driver (MIT), checked against the 570.86.16 resman that nvidia_rm runs
// on a GTX 1070 (GP104); see docs/GPU.md.
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace NvidiaTelemetry {

inline uint32_t Word(const uint8_t* buffer, size_t size, size_t offset) {
    uint32_t value = 0;
    if (offset + 4 <= size) memcpy(&value, buffer + offset, 4);
    return value;
}
inline void SetWord(uint8_t* buffer, size_t size, size_t offset, uint32_t value) {
    if (offset + 4 <= size) memcpy(buffer + offset, &value, 4);
}

// NV2080_CTRL_CMD_PERF_GET_CURRENT_PSTATE answers a mask: bit n = Pn.
inline int PState(uint32_t mask) {
    if (mask == 0) return -1;
    int state = 0;
    while (!(mask & 1)) { mask >>= 1; ++state; }
    return state;
}

// NV2080_CTRL_CMD_CLK_GET_INFO_V2 (0x20809004, 1544 bytes): a count at 4,
// then 48-byte entries of flags, clock domain, actual and target kHz.
enum : uint32_t { kClockMemory = 0x10, kClockGpc2 = 0x1000 };
constexpr size_t kClockInfoSize = 1544, kClockEntry = 48;
inline void ClockRequest(uint8_t* buffer, size_t size) {
    memset(buffer, 0, size);
    SetWord(buffer, size, 4, 2);
    SetWord(buffer, size, 8 + 4, kClockGpc2);
    SetWord(buffer, size, 8 + kClockEntry + 4, kClockMemory);
}
// Graphics and memory clocks in MHz. GPC2CLK runs at twice the graphics
// clock (139 MHz idle on the GTX 1070 reads 278000 kHz).
inline bool Clocks(const uint8_t* buffer, size_t size, double& graphicsMHz, double& memoryMHz) {
    uint32_t count = Word(buffer, size, 4);
    graphicsMHz = memoryMHz = 0;
    for (uint32_t i = 0; i < count && i < 32; ++i) {
        size_t entry = 8 + i * kClockEntry;
        uint32_t domain = Word(buffer, size, entry + 4), kHz = Word(buffer, size, entry + 8);
        if (domain == kClockGpc2) graphicsMHz = kHz / 2000.0;
        else if (domain == kClockMemory) memoryMHz = kHz / 1000.0;
    }
    return graphicsMHz > 0 && graphicsMHz < 5000 && memoryMHz > 0 && memoryMHz < 20000;
}

// NV2080_CTRL_CMD_THERMAL_CHANNEL_GET_INFO (0x2080853a, 1456 bytes) and
// _GET_STATUS (0x2080853b, 1832 bytes): the status request repeats the
// first eight bytes of the info (the channel mask at 4). Channel n's status
// sits at 0x28 + 0x38 n, its temperature at +4 as signed 24.8 fixed point.
// The info names the GPU's channels at 0x24: byte 0 = average, 1 = maximum.
constexpr size_t kThermalInfoSize = 1456, kThermalStatusSize = 1832;
inline bool ThermalChannel(const uint8_t* status, size_t size, uint32_t mask, unsigned channel, double& celsius) {
    if (channel >= 32 || !(mask & (1u << channel))) return false;
    int32_t fixed = int32_t(Word(status, size, 0x28 + 0x38 * channel + 4));
    celsius = fixed / 256.0;
    return celsius > 0 && celsius < 150;
}
inline unsigned ThermalAverageChannel(const uint8_t* info, size_t size) {
    return Word(info, size, 0x24) & 0xff;
}
inline unsigned ThermalMaximumChannel(const uint8_t* info, size_t size) {
    return (Word(info, size, 0x24) >> 8) & 0xff;
}

// NV2080_CTRL_CMD_PMGR_PWR_MONITOR_GET_STATUS (0x2080a613, 16916 bytes),
// asked with everything zero: total GPU power in mW at 8.
constexpr size_t kPowerStatusSize = 16916;
inline bool Power(const uint8_t* buffer, size_t size, double& watts) {
    uint32_t milliwatts = Word(buffer, size, 8);
    watts = milliwatts / 1000.0;
    return milliwatts >= 100 && milliwatts <= 1500000;
}

// NV2080_CTRL_CMD_PERF_GET_GPUMON_PERFMON_UTIL_SAMPLES_V2: 72 samples, one
// every 1/6 s, of 776 bytes from offset 16: a 64-bit time stamp (ns), then
// 128-byte engine records (fb at 8, gr at 136, nvenc at 264, nvdec at 392)
// whose first word is busy percent * 100.
constexpr size_t kUtilSamples = 72, kUtilSampleSize = 776, kUtilOffset = 16;
constexpr size_t kUtilSize = kUtilOffset + kUtilSamples * kUtilSampleSize;
struct Utilization { double graphics = 0, memory = 0, encoder = 0, decoder = 0; int samples = 0; };
// Averages the samples newer than `after` (ns) and returns the newest time.
inline uint64_t AverageUtilization(const uint8_t* buffer, size_t size, uint64_t after, Utilization& result) {
    result = Utilization();
    uint64_t newest = after;
    for (size_t i = 0; i < kUtilSamples; ++i) {
        size_t base = kUtilOffset + i * kUtilSampleSize;
        if (base + kUtilSampleSize > size) break;
        uint64_t time;
        memcpy(&time, buffer + base, 8);
        if (time == 0 || time <= after) continue;
        result.memory += Word(buffer, size, base + 8);
        result.graphics += Word(buffer, size, base + 136);
        result.encoder += Word(buffer, size, base + 264);
        result.decoder += Word(buffer, size, base + 392);
        ++result.samples;
        if (time > newest) newest = time;
    }
    if (result.samples) {
        double scale = 100.0 * result.samples;
        result.graphics /= scale; result.memory /= scale; result.encoder /= scale; result.decoder /= scale;
    }
    return newest;
}

}
