# PowerLimitCheck

**PowerLimitCheck** is a single-file, zero-install, zero-kernel-driver portable Windows x64 utility built primarily for **Lenovo** and **ASUS** laptops. Its goal is to determine whether the system is running in a lower power limit or reduced-performance mode caused by manufacturer firmware/EC settings, underpowered adapters, or OS power policies—and distinguish those from thermal throttling.

## Key Properties

- **Portable single EXE (`PowerLimitCheck.exe`)**: statically linked C++20 Win32 app with zero external runtime DLL dependencies (only built-in Windows system DLLs).
- **Read-only by default, opt-in Apply Max Performance**: scans are strictly read-only and install no kernel driver. When you explicitly click **Apply Max Perf** (with confirmation) or pass `--apply-max-perf`, it applies Windows Balanced + **Best Performance** overlay + unconstrained AC CPU policy (`PROCTHROTTLEMAX=100`, `PERFBOOSTMODE=2`, `SYSCOOLPOL=1`) and switches Lenovo (`LENOVO_GAMEZONE_DATA.SetSmartFanMode(3)` / `EnergyDrv`) or ASUS (`ATKACPI` `DEVS` / `AsusAtkWmi_WMNB`) to Performance/Turbo mode if supported, then automatically re-scans to verify whether the cap cleared. No BIOS settings are written.
- **No UAC nag on launch**: runs as `asInvoker`, detects if Lenovo WMI or ASUS ATKACPI returned access denied, and offers a one-click **Relaunch as Admin** button.
- **GUI + CLI modes**: double-click for a dark-slate Per-Monitor DPI-aware dashboard, or pass flags for scripting and automated diagnostics.

## What It Checks

### Lenovo Laptops (ThinkPad, ThinkBook, Legion, LOQ, IdeaPad/Yoga)
- Automatic Lenovo family detection from both `SystemProductName` and `SystemFamily` (ThinkPad, ThinkBook, Legion, LOQ, IdeaPad/Yoga) with family-specific mode names and remediation (`Fn+T` + Windows Power Mode on ThinkPad; `Fn+Q` + Vantage on ThinkBook/Legion).
- **ThinkPad & ThinkBook Intelligent Thermal Solution (`LITSSVC`)**: reads `HKLM\SYSTEM\CurrentControlSet\Services\LITSSVC\IC\PSC\CurrentSetting` (`0=Unset/Stuck Win11 24H2 bug`, `2=Energy Savings ~20W cap`, `3=Power Saver`, `5=Balanced`, `7=High Performance`), `IC\CONFIG\MSC`, and detects GPO/Intune non-Balanced power-plan decoupling conflicts.
- **ThinkPad & ThinkBook BIOS (`root\WMI` `Lenovo_BiosSetting`)**: inspects AC thermal/power and CPU settings including `AdaptiveThermalManagementAC`, `SchemeForAC`, `ModeForAC`, `SystemPerformanceMode`, `PerformanceMode`, `PowerMode`, `ThermalMode`, `IntelligentCooling`, `QuietMode`, `TurboBoost`, `UltraPerformanceMode`, `CoreMultiProcessing`, and `HyperThreading`.
- **Legion / LOQ / ThinkBook Gaming & Creator (`LENOVO_GAMEZONE_DATA`, `LENOVO_OTHER_METHOD`, `LENOVO_CAPABILITY_DATA_01`, V1 fallback)**: Smart Fan mode (`Quiet/Battery Saving=1`, `Balance/Intelligent Cooling=2`, `Performance/Extreme Performance=3`, `Extreme=224`, `Custom=255`), EC real thermal mode (`GetThermalMode`) mismatch, adapter suitability (`IsACFitForOC == 0`, `GetPowerChargeMode != 1`), and active vs Performance-mode CPU/GPU limits (`PL1/SPL`, `PL2/sPPT`, `fPPT`, cross-load, `cTGP`, `PPAB`).
- Running Lenovo/Intel thermal services (`LITSSVC`, `LenovoVantageService`, `CommercialVantageService`, `ImControllerService`, `IBMPMSVC`/`LenovoPMService`, `ipfsvc`, `esif_uf`) and read-only `\\.\EnergyDrv` presence.

### ASUS Laptops (`\\.\ATKACPI` read-only `DSTS` + `AsusAtkWmi_WMNB` fallback)
- ROG/TUF performance mode (`0x00120075`: `0=Balanced`, `1=Turbo`, `2=Silent`, `3=Full Speed`, `4=Manual`).
- VivoBook/ZenBook fan profile (`0x00110019`: `0=Standard`, `1=Whisper/Silent`, `2=Performance`, `3=Full Speed` — properly handling ASUS's swapped IDs).
- Charger input (`0x0012006C`): flags USB-C PD-only charging when the barrel AC bit is absent.
- Power Saving Mode (`0x00090032`), GPU Eco mode (`0x00090020` / `0x00090120`), active vs max P/E cores (`0x001200D2` / `0x001200D3`).
- Optional PPT/TGP, temperature, and fan RPM readbacks.

### Windows, GPU & History Layers (All Brands)
- AC/DC status, battery percentage, Windows Energy Saver.
- Active power plan, effective/actual Windows power overlay (`Best Power Efficiency` vs `Balanced` vs `Best Performance`), CPU boost mode, `PROCTHROTTLEMAX`, `PROCTHROTTLEMAX1`, `PROCFREQMAX`, `PERFEPP`, and `SYSCOOLPOL`.
- `CallNtPowerInformation(ProcessorInformation)` `MhzLimit` vs `MaxMhz`.
- Locale-independent PDH counters (`PdhAddEnglishCounterW`): CPU frequency, `% Processor Performance`, `% Performance Limit`, `Performance Limit Flags`, thermal zone `% Passive Limit` & temperature.
- Windows Event Log (`wevtapi.dll`): `Microsoft-Windows-Kernel-Processor-Power` Event ID `37` over the past 7 days, filtering out events within 10 minutes of boot (`Kernel-General` Event ID `12`).
- NVIDIA GPU (`nvml.dll` dynamic load): default vs enforced power limit (flags `< 90%`), `HwPowerBrakeSlowdown`, `SwPowerCap`, and thermal slowdown flags.
- Optional **6-second controlled CPU load probe** to distinguish sustained power caps/droop (cool CPU, reduced clocks or `% Performance Limit < 95%`) from thermal throttling (`>= 90 °C` or passive thermal limit).

## CLI Usage

```text
PowerLimitCheck.exe                    Launch GUI
PowerLimitCheck.exe --cli              Run scan and print text report
PowerLimitCheck.exe --json             Run scan and print JSON report
PowerLimitCheck.exe --stress           Include 6-second controlled CPU load probe
PowerLimitCheck.exe --apply-max-perf   Opt-in: apply Best Performance / OEM Performance mode, then re-scan
PowerLimitCheck.exe --export <path>    Write report to file (.json -> JSON format)
PowerLimitCheck.exe --help             Show help
```

### Exit Codes
| Code | Verdict |
|---|---|
| `0` | `FULL_PERFORMANCE` or `BALANCED_OEM_MODE` |
| `1` | Error or `INCONCLUSIVE` |
| `2` | `WINDOWS_OR_BATTERY_LIMITED` |
| `3` | `OEM_POWER_LIMITED` |

## Building from Ubuntu/Linux

Requires `g++`, `python3`, and `mingw-w64` (`x86_64-w64-mingw32-g++`, `x86_64-w64-mingw32-windres`).

```bash
make test     # Compile and run core unit tests natively on Linux
make windows  # Cross-compile portable build/PowerLimitCheck.exe
```
