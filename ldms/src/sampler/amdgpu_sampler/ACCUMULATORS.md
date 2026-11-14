# gpu_metrics accumulators: units and derived fields

This file records what the amdgpu kernel driver puts in each `amdsmi_gpu_metrics_t`
accumulator, and how that supports the sampler's `derived:` rate fields
(`derived_rates[]` in `amdgpu_sampler.c`).

## Sources

- Linux kernel amdgpu driver at commit `f818e1c3f` (2026-11-05), under
  `drivers/gpu/drm/amd/pm/swsmu/`:
  - `smu13/smu_v13_0_6_ppt.c`, `smu_v13_0_6_get_gpu_metrics()`: the gpu_metrics fill for the
    MI300 family. `smu13/smu_v13_0_12_ppt.c`, `smu_v13_0_12_get_gpu_metrics()`, does the same.
  - `inc/pmfw_if/smu_v13_0_6_pmfw.h`: `MetricsTableV0_t`, the firmware metrics table.
  - `inc/smu_v13_0.h`: `SMUQ10_ROUND(x)` = `(x >> 10) + ((x & 0x3ff) >= 0x200)`. This converts
    the firmware's Q10 fixed-point values to integers, rounding to nearest.
- amd-smi (rocm-systems `projects/amdsmi`):
  - `src/amd_smi/amd_smi.cc`, `amdsmi_get_violation_status()`: computes throttle percentages
    as `delta residency_acc * 100 / delta accumulation_counter`. `amdsmi.h` documents the same
    formula for PVIOL and TVIOL.
  - `rocm_smi/src/rocm_smi.cc`, `rsmi_dev_energy_count_get()`: returns `energy_accumulator`,
    with gpu_metrics `system_clock_counter` as the timestamp and a hard-coded resolution
    `kEnergyCounterResolution = 15.3F` (uJ per tick).

Line numbers are left out because they drift. Search for the function names instead.

## What the driver does with each accumulator (SMU 13.0.6 / 13.0.12)

| gpu_metrics field | Driver code | Meaning |
|---|---|---|
| `average_gfx_activity` | `SMUQ10_ROUND(SocketGfxBusy)` | Instantaneous GFX busy % |
| `gfx_activity_acc` | `SMUQ10_ROUND(SocketGfxBusyAcc)` | Running sum of the GFX busy % |
| `average_umc_activity` | `SMUQ10_ROUND(DramBandwidthUtilization)` | Instantaneous memory bandwidth utilization % |
| `mem_activity_acc` | `SMUQ10_ROUND(DramBandwidthUtilizationAcc)` | Running sum of the memory bandwidth utilization % |
| `accumulation_counter` | `AccumulationCounter`, raw | Firmware accumulation cycle count (uint32 in firmware) |
| `prochot_residency_acc`, `ppt_residency_acc`, `socket_thm_residency_acc`, `vr_thm_residency_acc`, `hbm_thm_residency_acc` | `*ResidencyAcc`, raw | Firmware throttle residency counters (uint32 in firmware). The driver gives no units. |
| `energy_accumulator` | `SocketEnergyAcc`, raw | Driver comment: "Energy counter reported in 15.259uJ (2^-16) units" |
| `system_clock_counter` | `ktime_get_boottime_ns()` | Kernel boot time in ns when the driver built the table. Not firmware time. |
| `firmware_timestamp` | `Timestamp`, raw | Firmware timestamp |
| `pcie_bandwidth_acc` | `SMUQ10_ROUND(PcieBandwidthAcc[0])` | Running sum of PCIe bandwidth in GB/s |
| `xgmi_read_data_acc[]`, `xgmi_write_data_acc[]` | `SMUQ10_ROUND(Xgmi*DataSizeAcc[])` | Running total of data transferred, in KB |
| `xcp_stats[p].gfx_busy_acc[]` | `SMUQ10_ROUND(GfxBusyAcc[])` | Per-XCC running sum of the GFX busy % |
| `pcie_*_count_acc` | raw | PCIe event counters (firmware comment: "The Pcie counter itself is accumulated") |

## Status of the derived fields

| Field | Formula | Status |
|---|---|---|
| `derived:gfx_util` | delta `gfx_activity_acc` / delta `accumulation_counter` | Confirmed by the driver and on MI300A hardware (see below): the accumulator adds the busy % once per cycle, so scale 1 is correct. |
| `derived:mem_util` | delta `mem_activity_acc` / delta `accumulation_counter` | Confirmed by the driver, scale 1. It measures memory *bandwidth* utilization. Hardware gave plausible values (about 0 idle, under 1% during a compute-bound load) but no memory-bound load has been tested. |
| `derived:*_pct` (throttle) | delta `*_residency_acc` * 100 / delta `accumulation_counter` | Matches amd-smi's formula. The driver copies the counters raw and gives no units, so the scale of 100 relies on amd-smi. |
| `derived:avg_power` | delta `energy_accumulator` * resolution * 1000 / delta `system_clock_counter` | Formula is correct. The resolution is off by about 0.27%; see below. |
| `derived:gpu_energy` | `energy_accumulator` * resolution | Same resolution problem as `avg_power`. |

### Hardware check on MI300A (2026-12-02)

A small probe read `amdsmi_gpu_metrics_t` at the start and end of a 10 s interval on
an MI300A node (4 GPUs, gpu_metrics v1.9, amd-smi 27.1 headers and library). During the
interval it also polled `average_gfx_activity` and `xcp_stats[].gfx_busy_inst[]` every
100 ms. The probe ran once idle and once while `gpu_burn.py` was running.

| | delta `gfx_activity_acc` / delta `accumulation_counter` | Mean polled `average_gfx_activity` |
|---|---|---|
| Idle, all 4 GPUs | 0.00 | 0.01 % |
| Load, GPU 0 | 48.31 | 46.66 % |
| Load, GPU 1 | 45.54 | 43.94 % |
| Load, GPU 2 | 46.67 | 45.06 % |
| Load, GPU 3 | 47.54 | 45.95 % |

What this shows:

- The ratio is a percentage with scale 1. It runs about 1.6 points above the polled mean,
  which is expected: the accumulator counts every firmware cycle, while polling only takes
  about 98 snapshots.
- `accumulation_counter` ticks at about 1000/s (1 ms firmware cycle).
  `firmware_timestamp` ticks at about 1e8/s (10 ns units).
- Each of the 6 XCCs' `xcp_stats[0].gfx_busy_acc[x]` gives the same ratio as the
  whole-GPU value, to 3 decimal places. So `gfx_activity_acc` is the *average* over the
  XCCs, not their sum.
- The load only reached about 47% busy, and the GPUs were power throttled for about 48% of
  the interval (delta `ppt_residency_acc` * 100 / delta `accumulation_counter`). A fully
  saturated GPU reading close to 100 has not been observed directly, but the scale does not
  depend on load.

On MI200 (aldebaran, gpu_metrics v1.3), `accumulation_counter` is not available
(UINT64_MAX), so every `derived:` rate that divides by it returns no data on that hardware.

### Header/library version mismatch

Large, meaningless values for `derived:gfx_util` turned out to be a build problem. The
plugin was compiled against amd-smi 27 headers but loaded the system's amd-smi 26 library at
runtime. In 26, `gfx_activity_acc` and `mem_activity_acc` are uint32, so every later field
of `amdsmi_gpu_metrics_t` is at a different offset (for example, `accumulation_counter` is
at 424 instead of 440, and the struct is 4544 bytes instead of 4736). The plugin now checks
`amdsmi_get_lib_version()` against `AMDSMI_LIB_VERSION_MAJOR` at init, and refuses to
start if they differ.

A second bug had the same symptom with matching headers and library on ROCm 7.14 (amd-smi
26). The derived-rate code read every counter as 8 bytes, so a 4-byte `gfx_activity_acc`
was read together with the `mem_activity_acc` that follows it. The derived-rate table now
records each member's size from the headers. 32-bit numerators are subtracted modulo 2^32,
because at 100% busy and 1000 cycles/s they wrap in about 12 hours.

### Energy resolution discrepancy (not fixed)

The driver says each energy tick is 2^-16 J = 15.2587890625 uJ. amd-smi hard-codes 15.3 uJ,
and `amdsmi_get_energy_count()` returns that value. Both `derived:gpu_energy` and
`derived:avg_power` take their resolution from that call, so on MI300-class GPUs both read
about 0.27% high (for example, about 702 W for a true 700 W).

We decided not to change the sampler. It keeps using the resolution reported by the
library, because other GPU families fill `energy_accumulator` from different firmware fields
(`smu_v13_0_0`, `smu_v13_0_7`, `smu_v14_0_2`, aldebaran), and their units have not been
checked. A hard-coded 2^-16 J could be wrong on those GPUs. If amd-smi later reports a correct
per-ASIC resolution, the sampler will pick it up automatically.

## HSMP metrics table: per-rail socket energy (MI300A)

On an APU, `energy_accumulator` is `SocketEnergyAcc` from the firmware metrics table, so it
covers the whole socket (CPU, GPU, IO dies, HBM). The same firmware table is also available
through the CPU socket as the HSMP metrics table (`amdsmi_get_hsmp_metrics_table()`, which
needs the `amd_hsmp` driver and HSMP protocol version 6). It also has per-rail accumulators:
`xcd_energy_acc` (GPU compute dies), `ccd_energy_acc` (CPU core dies), `aid_energy_acc`
(IO dies) and `hbm_energy_acc`. The `hsmp_*_energy` and `derived:hsmp_*_power` fields read
these.

- **Units:** the accumulators count 2^-16 J (UQ16), as decoded by amd-smi's Python
  `amdsmi_get_hsmp_metrics_table()`. `timestamp` counts 10 ns.
- **GPU-to-socket mapping:** GPU PCI device `numa_node` -> first CPU of that node ->
  `physical_package_id`, which must match the HSMP socket index from
  `amdsmi_get_processor_info()` on the CPU handle.
- **Header guard:** `amdsmi.h` declares the HSMP API only with `ENABLE_ESMI_LIB` defined.
  configure checks that the library links `amdsmi_get_hsmp_metrics_table()` and then defines
  `AMDGPU_HAVE_HSMP`.

### Hardware check on MI300A (2026-12-04)

`hsmp_energy_probe` read the HSMP table and gpu_metrics 10 s apart on an MI300A node
(4 sockets, amd-smi 27.1, HSMP proto 6, metrics table version 0xf), once idle and once while
`gpu_burn.py` loaded all 4 GPUs. Socket 0 (the other sockets were within a few watts under
load):

| Rail | Idle | Under load |
|---|---|---|
| socket | 112.97 W | 512.38 W |
| xcd (GPU) | 1.36 W | 373.03 W |
| ccd (CPU) | 9.71 W | 5.98 W |
| aid (IO) | 92.99 W | 114.75 W |
| hbm | 8.91 W | 18.62 W |

What this shows:

- The four rails sum to the socket total within 0.01 J on all 4 sockets, idle and loaded, so
  the rails partition the socket energy.
- The XCD rail tracks the GPU load: it rose by about 370 W of the socket's roughly 400 W
  increase, and was about 72% of socket power under load (364 to 373 W across sockets). The
  AID and HBM rails rose modestly with the GPU's memory traffic, and the CCD rail stayed
  flat. So the whole-socket `energy_accumulator` overstates GPU power by about 140 W per
  socket under load.
- The HSMP `socket_energy_acc` and the gpu_metrics `energy_accumulator` are the same counter:
  they differed by 12,000 to 300,000 ticks (0.2 to 4.6 J), which is the energy used between
  the two reads, and gave the same power to within 0.03%.
- The 2^-16 J unit gives a socket power matching the instantaneous `socket_power`.
- The HSMP timestamp advanced by the wall time, so it counts 10 ns.
- Each GPU's NUMA node mapped to the CPU socket of the same index.
- When idle, most of the socket power is in the AIDs (about 55 to 93 W), not the GPU dies
  (1 to 3 W).

Under load the sockets were held at a lowered power cap. In a second load run the CPU socket
cap (`amdsmi_get_cpu_socket_power_cap()`), the GPU power cap (`amdsmi_get_power_cap_info()`,
default 550 W) and the HSMP table's enforced `socket_power_limit` were all 511 W, with a
maximum of 550 W, and every socket drew 511 W. On an MI300A the CPU and GPU caps are one
socket limit, and the firmware enforces the configured value. The cap was 550 W during the
idle run and 512.4 W during the first load run, so it was changed between runs by something
outside the sampler. The per-rail split may be different at the full 550 W.

## Caveats

- **Rounding:** the driver rounds the running total with `SMUQ10_ROUND`, not each step, so
  each reading is within +/-0.5 of the true value. This error is negligible for the deltas.
- **32-bit firmware counters:** `AccumulationCounter` and the `*ResidencyAcc` counters are
  uint32 in firmware and are widened to uint64 in gpu_metrics, so they will eventually wrap.
  When that happens, the sampler's "counters went backwards" check reports 0 for that one
  sample and the next sample recovers. How often a wrap happens depends on how fast the
  counter ticks, which has not been checked.
- **Mixed time bases:** `avg_power` divides a firmware energy count by a kernel timestamp.
  The driver's metrics cache is refreshed when it is more than 1 ms old, so any timing skew
  should be small compared with typical sampling intervals.
- **Scope:** everything here covers the MI300 family only (SMU 13.0.6 and 13.0.12), except
  the MI200 note above. Other GPU families have not been checked.

## Candidates for future derived fields

- Per-partition GFX utilization: delta `xcp_stats[p].gfx_busy_acc[]` / delta
  `accumulation_counter`, combining the valid XCCs of the partition.
- Per-partition clock limiting: `xcp_stats[p].gfx_below_host_limit{,_ppt,_thm,_total}_acc[]`
  and `gfx_low_utilization_acc[]`. amd-smi reports these in `amdsmi_get_violation_status()`.
- Average PCIe bandwidth: delta `pcie_bandwidth_acc` / delta `accumulation_counter` (GB/s).
- XGMI rate per link: delta `xgmi_*_data_acc[]` / delta `system_clock_counter` (KB/s).
