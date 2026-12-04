#include "../src/Metrics.h"
#include "../src/NvidiaTelemetry.h"
#include <vector>
#include <cassert>
#include <iostream>
int main() {
    assert(Metrics::Percent(1, 4) == 25); assert(Metrics::Percent(2, 1) == 100);
    assert(Metrics::Percent(-1, 1) == 0); assert(Metrics::Percent(1, 0) == 0);
    assert(Metrics::Rate(4096, 2048, .5) == 4096);
    assert(Metrics::Rate(0, 2048, 1) == 0); // reset/disappearing counter
    assert(Metrics::Rate(1, 0, 0) == 0);
    assert(Metrics::Bytes(1073741824) == "1.0 GiB");
    double temp = 0;
    assert(Metrics::Temperature("  Current Temperature: 52.5 C\n", temp) && temp == 52.5);
    assert(!Metrics::Temperature("Current Temperature: nan", temp));
    assert(!Metrics::Temperature("Current Temperature: 999", temp));
    assert(!Metrics::Temperature("unavailable", temp));
    assert(Metrics::Threadripper1950XTemperature(616u << 21, temp) && temp == 50);
    assert(Metrics::Threadripper1950XTemperature((1008u << 21) | (1u << 19), temp) && temp == 50);
    assert(Metrics::Threadripper1950XTemperature((1008u << 21) | (3u << 16), temp) && temp == 50);
    assert(!Metrics::Threadripper1950XTemperature(0, temp));
    assert(!Metrics::Threadripper1950XTemperature(UINT32_MAX, temp));
    assert(!Metrics::Threadripper1950XTemperature(2047u << 21, temp));
    // NVIDIA resman replies as a GTX 1070 (570.86.16) gave them, idle in P8.
    using namespace NvidiaTelemetry;
    assert(PState(0x100) == 8 && PState(0x1) == 0 && PState(0) == -1);
    std::vector<uint8_t> b(kClockInfoSize);
    ClockRequest(b.data(), b.size());
    assert(Word(b.data(), b.size(), 4) == 2 && Word(b.data(), b.size(), 12) == kClockGpc2);
    SetWord(b.data(), b.size(), 16, 278000); SetWord(b.data(), b.size(), 64, 405000);
    double gpc = 0, mclk = 0;
    assert(Clocks(b.data(), b.size(), gpc, mclk) && gpc == 139 && mclk == 405);
    SetWord(b.data(), b.size(), 16, 0);
    assert(!Clocks(b.data(), b.size(), gpc, mclk));
    std::vector<uint8_t> info(kThermalInfoSize), status(kThermalStatusSize);
    SetWord(info.data(), info.size(), 4, 3); SetWord(info.data(), info.size(), 0x24, 0xffff0100);
    assert(ThermalAverageChannel(info.data(), info.size()) == 0 && ThermalMaximumChannel(info.data(), info.size()) == 1);
    SetWord(status.data(), status.size(), 0x28, 1); SetWord(status.data(), status.size(), 0x2c, 0x22d8);
    SetWord(status.data(), status.size(), 0x60, 1); SetWord(status.data(), status.size(), 0x64, 0x2dd8);
    double celsius = 0;
    assert(ThermalChannel(status.data(), status.size(), 3, 0, celsius) && celsius == 34.84375);
    assert(ThermalChannel(status.data(), status.size(), 3, 1, celsius) && celsius == 45.84375);
    assert(!ThermalChannel(status.data(), status.size(), 1, 1, celsius));   // not in the mask
    assert(!ThermalChannel(status.data(), status.size(), 3, 0xff, celsius)); // no such channel
    std::vector<uint8_t> power(kPowerStatusSize);
    SetWord(power.data(), power.size(), 0, 0xff); SetWord(power.data(), power.size(), 8, 0x19f6);
    double watts = 0;
    assert(Power(power.data(), power.size(), watts) && watts == 6.646);
    SetWord(power.data(), power.size(), 8, 0);
    assert(!Power(power.data(), power.size(), watts));
    std::vector<uint8_t> util(kUtilSize);
    auto sample = [&](size_t i, uint64_t time, uint32_t gr, uint32_t fb, uint32_t enc) {
        size_t base = kUtilOffset + i * kUtilSampleSize;
        memcpy(&util[base], &time, 8);
        SetWord(util.data(), util.size(), base + 8, fb); SetWord(util.data(), util.size(), base + 136, gr);
        SetWord(util.data(), util.size(), base + 264, enc);
    };
    sample(0, 1000, 1260, 1190, 0); sample(1, 2000, 0, 200, 5000); sample(71, 3000, 2520, 2160, 0);
    Utilization u;
    assert(AverageUtilization(util.data(), util.size(), 0, u) == 3000 && u.samples == 3);
    assert(u.graphics == 12.6 && u.encoder == 50.0 / 3);
    assert(AverageUtilization(util.data(), util.size(), 1500, u) == 3000 && u.samples == 2 && u.graphics == 12.6);
    assert(AverageUtilization(util.data(), util.size(), 3000, u) == 3000 && u.samples == 0);
    std::cout << "metrics: 36 checks passed\n";
}
