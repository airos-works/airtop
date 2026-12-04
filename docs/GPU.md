# GPU telemetry (NVIDIA)

On a machine where the nvidia_rm driver runs an NVIDIA card, AirTop shows what
the card's resource manager (resman, NVIDIA's RM running in the driver) knows:

| Shown | resman control | Notes |
|---|---|---|
| Name | `NV2080_CTRL_CMD_GPU_GET_NAME_STRING` (0x20800110) | asked once |
| P-state | `NV2080_CTRL_CMD_PERF_GET_CURRENT_PSTATE` (0x20802068) | a mask, bit n = Pn |
| Video memory | `NV2080_CTRL_CMD_FB_GET_INFO_V2` (0x20801303) | used = heap size − heap free; total RAM size as the capacity |
| Graphics, memory load, encoder, decoder | `NV2080_CTRL_CMD_PERF_GET_GPUMON_PERFMON_UTIL_SAMPLES_V2` (0x20802096) | resman samples every 1/6 s; AirTop averages the samples since its last look |
| Temperature | `NV2080_CTRL_CMD_THERMAL_CHANNEL_GET_INFO` / `_GET_STATUS` (0x2080853a / 0x2080853b) | the GPU's average channel; the Mobile view also shows the hottest |
| Power | `NV2080_CTRL_CMD_PMGR_PWR_MONITOR_GET_STATUS` (0x2080a613) | total GPU power, mW |
| Clocks | `NV2080_CTRL_CMD_CLK_GET_INFO_V2` (0x20809004) | graphics = GPC2CLK (domain 0x1000) / 2, memory = MCLK (0x10) |

The first four are in NVIDIA's open headers (open-gpu-kernel-modules). The
last three are not: their identifiers, sizes and layouts follow
[QuixiAI/nvdriver](https://github.com/QuixiAI/nvdriver) (MIT), a
reimplementation of NVIDIA's driver whose `src/nvidia/src/rmapi/control_table.rs`
lists every control of the 580 driver with its parameter size, and whose
`nvml_ctrl.rs` decodes the replies nvidia-smi reads. Each was then checked on the
X399's GTX 1070 (GP104) under resman 570.86.16:

- Temperature: the channel status holds channel n at 0x28 + 0x38 n, the reading at
  +4 in signed 24.8 fixed point; the info's byte at 0x24 names the average
  channel, the next one the hottest. Idle 34.8 / 45.8 °C, rising under load. The
  older `NV2080_CTRL_CMD_THERMAL_SYSTEM_EXECUTE_V2` (0x20800513) answers
  NOT_SUPPORTED on this card with every header version tried.
- Power: asked with zeros it fills total power at 8 (mW), then per channel
  power, current (mA), voltage (µV, 12.08 V on the 1070) and an energy count
  (mJ). Idle 6-8 W in P8, 29-34 W in P0 with 2D work, 42 W during an NVENC encode.
- Clocks: domains 0x1-0x8 answer NOT_SUPPORTED on Pascal. GPC2CLK reads
  278 MHz in P8 (the published 139 MHz idle clock) and 3772 MHz at full boost
  (1886 MHz); MCLK 405 MHz in P8 and 4006 MHz in P0.
- `NV2080_CTRL_CMD_PERF_GET_UTILIZATION_V2` (0x2080a097) and
  `_PMGR_PWR_MONITOR_GET_INFO` (0x2080a612) answer INVALID_ARGUMENT with zeros;
  AirTop does without them.

Every group is optional: when a control fails (another driver version, another
chip) only that value disappears. Fan speed is not shown; the fan controls were
not identified.

AirTop allocates its own resman client, device and subdevice on `/dev/nvidiactl`
and never opens `/dev/graphics/nvidia0`. While nothing has the card open (no
monitor, app_server on another driver) resman refuses the device and AirTop shows
no GPU figures; it looks again every 30 seconds. A sample is taken once a
second on the sampler thread and costs about 1.7 ms on the X399, nearly all of
it inside resman: the utilization ring 0.9 ms (56 KB of samples), power 0.3 ms,
thermal and clocks 0.15 ms each (both wait on the GPU's PMU), the rest a few
microseconds.

The decoding lives in `src/NvidiaTelemetry.h` (checked by `make check` with
replies recorded on the GTX 1070), the ioctls in `src/NvidiaGpu.cpp`.
