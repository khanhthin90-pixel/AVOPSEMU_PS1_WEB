# AVOPSEMU PS1

### Experimental Sony PlayStation 1 emulator written in C++17

AVOPSEMU PS1 is an independent PlayStation 1 / PSX emulator project. The current source contains a shared C++17 emulation core, a Windows Win32/GDI frontend, an optional Qt 6 Widgets frontend, and a Linux CLI target designed for GitHub Codespaces.
https://github.com/nguyenthithinhbl88-code/AVOPSEMU_PS1

> **Special Web fork:** A separate fork ports AVOPSEMU PS1 to WebAssembly for browser-based use: [AVOPSEMU_PS1_WEB](https://github.com/khanhthin90-pixel/AVOPSEMU_PS1_WEB).


### AVOPSEMU Web Port — PlayStation 1 in your browser

Try the separate WebAssembly version here: **[Open AVOPSEMU Web Port](https://avopsemu-ps1.khanhthin90.workers.dev/#home)**.

The Web Port is a browser-based version of the AVOPSEMU PS1 emulator. It uses the C++ emulation core compiled to WebAssembly, so you can open the Play page and run the emulator directly in a supported web browser without installing the Windows desktop application.

- **Does it run?** Yes. The deployed Web Port opens and provides a Play interface for loading a BIOS and starting emulation. Actual performance and compatibility depend on the browser, device, BIOS, disc image, and game.
- **FIFA Football 2005 — PLAYABLE:** FIFA Football 2005 has been demonstrated running and playable in the AVOPSEMU Web Port. This is a user-recorded gameplay result; it is not a claim that every browser/device achieves the same speed or that the game is fully bug-free.
- **Samsung Galaxy J2 Prime — initial boot test:** FIFA Football 2005 reached the game logo in the Web Port, but performance was extremely slow at a user-reported **0.9 FPS**. The user also reported **100%** (the exact counter/metric label was not recorded) and **0.0089 Hz VBlank**. This confirms only that the logo appeared on this device; **gameplay / a playable match has not been confirmed on the J2 Prime**.
- **Required files:** supply your own PlayStation BIOS image (512 KiB) and game disc image. The page supports a CUE file with its referenced BIN file(s), or an ISO image. The emulator does not include BIOS or commercial games.
- **Controls:** keyboard, compatible gamepad, and on-screen touch controls are available.
- **Local file handling:** the page states that BIOS and game files are read in the browser and are not uploaded to the website. The BIOS can be remembered by the page using browser storage.

**Launch:** [Open the Web Port Home page](https://avopsemu-ps1.khanhthin90.workers.dev/#home) · [Go directly to Play](https://avopsemu-ps1.khanhthin90.workers.dev/#play) · [Web Port source code](https://github.com/khanhthin90-pixel/AVOPSEMU_PS1_WEB)


> **Repository status:** this README was refreshed against the <code>master</code> branch on 2026-12-11. The inspected HEAD before this README update was <code>149896bf473befcaaec10b0e4a1779621c9407aa</code>. The old v51 title and old v51 performance/test summary no longer describe the current development source. The current source line includes the v71-era updates and subsequent CPU/Codespaces work; this is a development snapshot, not a claim that a new release tag was published.

| Item | Current source |
|---|---|
| Language | C++17 |
| Core | <code>ps1_core</code> |
| Windows classic frontend | Win32 / GDI, executable <code>AVOPSEMU.exe</code> |
| Optional Windows frontend | Qt 6 Widgets, executable <code>AVOPSEMU_Qt.exe</code> |
| CLI executable | <code>ps1_lab</code> |
| Build system | CMake |
| Architectures | x64 host builds |
| License | MIT |

AVOPSEMU is software emulation. The default graphics path is the deterministic CPU software rasterizer, presented through GDI or the optional Qt frontend. An experimental Direct3D 11 hardware backend is also present in the optional Qt build; its Windows/MSVC build, driver behavior, and real-game performance remain unverified in the cited change notes.

---

## Gameplay compatibility and recent user-run results

The following figures are **user-reported results from recent gameplay tests**, not independently reproduced benchmark runs. Results depend on the build, host PC, BIOS, disc image, game scene, and display path.

| Test | Recent reported result | Notes |
|---|---|---|
| PlayStation BIOS | Boots and runs with excellent reported performance | No single FPS figure was supplied. This describes the user's observed run, not a claim of perfect hardware accuracy. |
| GTA 2 — in game | Average about **45 FPS (GDI)** and **45 Hz** | User-reported gameplay average. |
| Gran Turismo 2 — in game | Average about **32 FPS (GDI)** and **32 Hz** | User-reported gameplay average. |
| FIFA Football 2005 — entering a match | About **10 minutes** in the latest test | FPS was not reliably measured / is currently unknown. The previous v51 README recorded about 67 minutes to reach a match; this is a reported before/after comparison, not a controlled A/B benchmark. |

### Understanding the performance counters

- **FPS (GDI)** is the number of frames submitted through the Windows GDI presentation path. It is not the monitor's physical refresh rate.
- **Hz** in the emulator status display is the emulated PlayStation VBlank frequency. It is not the monitor refresh rate.
- These counters measure different parts of the presentation and emulation pipeline. Similar values in one game do not make them interchangeable.
- **MIPS** in CLI benchmark output measures emulated instructions per host second. It is not game FPS and should not be used as a substitute for real-game testing.

### Gameplay screenshot upload slots

The screenshot slots below are intentionally left empty so current in-game captures can be uploaded later. Replace each HTML comment with the Markdown image link generated by GitHub after uploading the corresponding screenshot.

#### FIFA Football 2005 — in-game
<img width="1920" height="1080" alt="image" src="https://github.com/user-attachments/assets/e98333b5-c578-433e-b7fa-3f1fecdad23c" />


#### Gran Turismo 2 — in-game

<img width="1920" height="1080" alt="image" src="https://github.com/user-attachments/assets/b9a82f93-bd25-494c-8d86-87d7b23bab33" />

#### GTA 2 — in-game

<img width="1920" height="1080" alt="image" src="https://github.com/user-attachments/assets/22f44f1e-bf4a-4e97-bc12-201f8ce8a47c" />

---

## Recent development highlights

### V73–V74: Experimental Direct3D 11 rendering backend

V73 added an optional GPU-only rendering path for the Qt frontend: PS1 primitives and VRAM operations run in a D3D11 shader, while the software path remains available for the CLI, tests, and other builds. Linux tests run the shared shader core as C++ and compare backend output pixel by pixel with the CPU renderer; this does not compile or exercise the real D3D11 shaders or drivers. V74 corrected command handling and batch ordering and added optional Rasterizer Ordered Views with a fallback. The notes report Linux/GCC tests (61/61 at V74), but no MSVC/Qt build, Windows runtime, or D3D11 performance validation. The backend also has documented ordering limitations for a primitive that samples from the same VRAM area it is drawing into; internal resolution increase is not implemented.

### V75–V76: CD/SIO timing batches and textured software rasterizer

V75 batches safe countdown-only CD and SIO ticks during CPU execution, stopping at event boundaries so sector loads, responses, IRQs, and transfers remain exact. The notes report equivalence against single-step execution and a Linux GCC Rascal demo measurement of 57–56 MIPS before versus 88–93 MIPS after for the first billion instructions during CD reading; this boot/loading result is not a loaded-game performance measurement. V75b–V76 specialized the CPU software rasterizer for textured triangles and added an SSE2 path for common opaque textured spans, with a scalar fallback when texture or palette reads could overlap writes. The documented Linux Rascal measurements showed rasterizer-time reductions; VRAM comparisons and equivalence tests passed.

### V77–V78: SSE2 software rasterizer coverage

V77 enabled the SSE2 path for MSVC x64 builds in source and reported about 14% faster software rasterizer timing on Linux/GCC versus V76. V78 extended SSE2 batching to untextured triangles and textured semi-transparent and raw modes, including dithering and mask handling. Its Linux/GCC 13.3 benchmark reports workload-specific gains, including 34.5 to 7.5 ms for one untextured Gouraud case and 70.1 to 24.6 ms for one textured semi-transparent case; CPU-bound MIPS did not change. The V78 note reports 63/63 CTest passes, seeded fuzz and benchmark comparisons, and BIOS/homebrew demo state matches. Neither V77 nor V78 was built or measured with MSVC/Windows; the notes report no commercial-game testing. These CPU rasterizer gains do not apply to the separate D3D11 backend.

### 1. CPU fast-run and side-effect-free MMIO reads

The interpreter has a fast execution path in <code>Cpu::run_fast()</code>. It runs safe instruction batches while deferring device ticks only inside a bounded quiet window. Recent work added a restricted set of side-effect-free MMIO reads directly inside this path, rather than exiting to the slower per-instruction interpreter path for every device poll.

The fast-read set includes selected reads for:

- Interrupt status and mask (<code>I_STAT</code> / <code>I_MASK</code>).
- <code>GPUSTAT</code>.
- Timer count and target registers.
- CD-ROM index/status registers.
- Safe SPU status/register reads.

Reads with side effects or unsafe exception behavior continue through the normal path. The code also clears the idle-loop candidate when a device read occurs, so a polling loop is not incorrectly skipped.

The engineering note reports these isolated Linux x86-64 microbenchmarks (g++ 13.3, <code>-O3</code>, 20 million instructions, best of five runs on a shared 1-vCPU environment):

| Workload | Before | After | Result |
|---|---:|---:|---:|
| ALU loop | 160.5 MIPS | 156.1 MIPS | Within measurement noise |
| RAM load/store loop | 132.5 MIPS | 133.4 MIPS | Within measurement noise |
| <code>I_STAT</code> polling | 49.1 MIPS | 115.7 MIPS | 2.36x |
| Timer 0 count polling | 65.6 MIPS | 104.3 MIPS | 1.59x |
| <code>GPUSTAT</code> polling | 68.8 MIPS | 117.0 MIPS | 1.70x |
| SPU status polling | 67.7 MIPS | 105.1 MIPS | 1.55x |
| CD status polling | 66.9 MIPS | 102.2 MIPS | 1.53x |
| Timer 0 MODE control read (side-effecting comparison) | 44.3 MIPS | 44.0 MIPS | No material change |

The note reports matching final state checksums against <code>step()</code> for the measured cases and passing targeted CPU equivalence / fast-path tests. These are focused synthetic CPU measurements, not a claim that every game becomes 2.36x faster.

Detailed engineering record: [CPU_RUN_FAST_MMIO.md](CPU_RUN_FAST_MMIO.md).

### 2. CPU idle-loop skip

The CPU fast path can recognize a short, repeated backward-branch loop when the relevant register, HI/LO, and pending-load state remains unchanged and the loop contains no disallowed memory writes. It accounts for the loop's modeled ticks and trace pattern instead of executing the same idle instructions repeatedly.

The optimization is deliberately conservative: changing state, a memory write, or a device interaction prevents the loop from being treated as idle. A dedicated <code>cpu_idle_skip</code> test target is registered in CMake.

### 3. Experimental x86-64 JIT — v6 work

The experimental JIT implementation in <code>src/jit.hpp</code> has advanced beyond an ALU-only prototype:

- Adds native x86-64 block handling for selected <code>LW</code> and <code>SW</code> operations on RAM and scratchpad.
- Preserves the MIPS load-delay behavior, including the case of consecutive loads targeting the same register.
- Keeps branch delay-slot handling restricted to supported ALU instructions.
- Leaves the generated block and returns to the interpreter for unsupported or unsafe cases, including MMIO/BIOS accesses, misaligned addresses, cache-isolation stores, watched-byte stores, and stores that may modify the currently executing block.
- Uses a bounded code cache; blocks are checked against the guest instruction words so self-modifying code is not blindly reused.

**JIT status and limitations:** this is an experimental compatibility/performance path, not a complete recompiler for the PS1 instruction set. The v6 engineering note says its validation was on Linux x86-64 with g++ 13; it was not verified there with MinGW/MSVC, a real BIOS boot, or commercial gameplay. The normal CMake presets do not currently define the <code>AVOPS_JIT</code> compile guard, so do not assume that simply switching the runtime JIT setting on makes generated code available in every standard build.

The Codespaces measurements also found the tested JIT configuration slower on <code>dma_polygon.exe</code> (about 125 MIPS with JIT versus about 197 MIPS with JIT off). JIT therefore remains off by default in the CLI. This is an important research milestone, but it is not advertised as a current real-game speedup.

Detailed implementation note: [JIT_LW_SW_V6.md](JIT_LW_SW_V6.md).

### 4. Long-running CLI execution and WAV output

The CLI now supports <code>--steps unlimited</code> instead of imposing the former one-billion-instruction ceiling.

When an unlimited run receives Ctrl+C / SIGINT or SIGTERM, it stops at a bounded execution boundary. It can then finalize the WAV header, save the final requested capture, and print statistics. A forced process kill such as SIGKILL cannot run this clean-up path.

WAV writer improvements include:

- Buffered sample writes.
- RIFF/WAV size-limit handling: when a file approaches the 4 GiB RIFF limit, output rolls over to files such as <code>out-2.wav</code> and <code>out-3.wav</code>.
- Rollover preserves stereo-frame boundaries and sample order.
- A dedicated <code>wav_writer_tests</code> target checks single-file output, split ordering, exact-limit behavior, and invalid odd sample counts.

The isolated WAV writer test measured about 785 MB/s versus 171 MB/s before the buffering change (about 4.6x for that writer-only workload). Normal emulated audio output is much smaller, so this does not imply a 4.6x increase in emulator MIPS.

### 5. GitHub Codespaces workflow

The repository includes <code>.devcontainer/devcontainer.json</code>, <code>tools/codespaces.sh</code>, and [CODESPACES.md](CODESPACES.md). The dev container is configured for Linux CLI development and requests two CPUs. Its create/update commands invoke the build script.

The script provides:

| Command | Purpose |
|---|---|
| <code>tools/codespaces.sh build</code> | Configure Release and build only <code>ps1_lab</code>; uses Ninja and ccache when available |
| <code>tools/codespaces.sh pgo</code> | Optional profile-guided optimization build |
| <code>tools/codespaces.sh run ...</code> | Run the selected CLI binary |
| <code>tools/codespaces.sh bench</code> | Run three included sample workloads and report the best of three MIPS runs |
| <code>tools/codespaces.sh clean</code> | Remove the Codespaces and PGO build directories |

The script prefers a PGO binary when one exists, then the regular Codespaces build. Set <code>JOBS</code> to change build parallelism or <code>BIN</code> to force a particular CLI executable.

The documented 1-vCPU sample measurements use synthetic/example workloads, seven-run medians, and roughly ±10% noise:

| Build variant | <code>catch_stars.exe</code> | <code>dma_polygon.exe</code> |
|---|---:|---:|
| Default <code>-O3</code> | 52 MIPS | 190 MIPS |
| LTO | 52 MIPS | 185 MIPS |
| <code>x86-64-v3</code> | 55 MIPS | 198 MIPS |
| PGO | 58 MIPS | 205 MIPS |

PGO is optional and requires an instrumented build, representative training runs, and a second build using the profile. The numbers above are not PS1 game FPS measurements. The project does not force <code>-march=native</code> because a Codespaces prebuild may run on a different CPU from the eventual execution host.

More details and the measurement caveats are in [CODESPACES.md](CODESPACES.md).

---

## Core emulation systems

### CPU — MIPS R3000A

The CPU core implements instruction execution, register and memory operations, COP0 system control, exceptions, interrupts, load-delay behavior, debug hooks, instruction tracing, profiling, and optimized run paths. Cycle accuracy and compatibility continue to evolve.

### GPU — software rendering

The GPU processes GP0/GP1 commands and renders into PlayStation VRAM (1024 × 512 pixels). The current renderer is a deterministic software rasterizer. Polygon, rectangle, line, texture, CLUT, blending, mask, and framebuffer behavior are under ongoing development. Hardware acceleration and global texture-filtering/internal-resolution overrides are not implemented.

### CD-ROM and disc images

The CD-ROM core models commands, sector reads, FIFO data, interrupts, and DMA integration. The frontends accept CUE/BIN and ISO images within the implemented format subset. Read-speed and seek-model overrides are not exposed as user settings.

For multi-track BIN/CUE images, open the CUE file and keep every referenced BIN file beside it with the expected filename.

### DMA

DMA channels handle transfers between RAM and PS1 devices, including GPU and CD-ROM data paths. Transfer timing and synchronization remain important correctness constraints.

### SPU audio

The SPU path includes voice processing, ADPCM/PCM output, ADSR handling, audio buffering, resampling/time-stretching, and Windows audio output. The Windows backend currently outputs 44.1 kHz, stereo, 16-bit PCM. Some audio behavior remains partial.

### SIO and controllers

Digital controller communication, serial transfer, RX FIFO, ACK/interrupt behavior, and keyboard input are implemented. Analog input, vibration, and per-game controller profiles are not currently implemented.

### Timers and interrupts

Timer clock sources, synchronization, IRQ status/mask, and device timing are modeled by the core. Timing-sensitive changes are validated separately from pure CPU throughput changes.

---

## Windows frontends

### Classic Win32 / GDI frontend

The classic Windows executable is <code>AVOPSEMU.exe</code>; the internal CMake target is <code>pslab</code>. It includes BIOS loading, disc mounting/booting, a Game Library, Settings Center, a debugger panel, GDI frame presentation, and diagnostic capture.

### Optional Qt 6 Widgets frontend

The optional Qt frontend is built from <code>qt/main.cpp</code> and shares <code>ps1_core</code>. It provides:

- Game Library with search, sorting, import, cover selection, and game metadata.
- BIOS selection and BIOS-only start.
- Disc boot through the BIOS.
- Performance panel with VBlank, presented frames, CPU instruction/MIPS and host timing information.
- Debugger tools for diagnostics, instruction trace, event log, breakpoints, and VRAM image export.
- Settings import/export.
- A separate game window with F5 resume, F6 pause, F11 fullscreen, and Escape to leave fullscreen.

The Qt target is optional and is not the same project as the former WinUI 3 documentation. It requires Qt 6 Widgets and the <code>AVOPSEMU_QT=ON</code> CMake option. The checked-in <code>vs2026-qt</code> preset expects Visual Studio 2026 and the <code>QT_ROOT_DIR</code> environment variable.

---

## Settings guide

The frontends share the user preferences model. The standard settings file is:

<code>%LOCALAPPDATA%\AVOPSEMU\settings.ini</code>

The game library is stored in:

<code>%LOCALAPPDATA%\AVOPSEMU\library.tsv</code>

The settings reader validates values, handles schema migration, and writes through a temporary file before replacing the settings file. Settings export/import is available in the UI.

### Interface settings

- Theme: Dark, Light, or AMOLED.
- Accent: Violet, Blue, Green, or Orange.
- Font size: 12, 14, 16, 18, 20, 22, or 24.
- Show/hide toolbar, status bar, FPS HUD, sidebar, and debugger panel.
- Restore UI defaults.
- Stretch Screen or preserve the 4:3 fit.
- Borderless fullscreen; F11 toggles it and Escape exits fullscreen.
- Import and export an INI settings profile.

### Emulation and timing settings

The Qt settings dialog exposes the following controls:

- **CPU fast run:** uses the batched CPU execution path. The implementation avoids unsafe batching around debug/profiler conditions.
- **JIT x86-64:** experimental; see the JIT limitations above.
- **Limit speed:** enables modeled 1x pacing.
- **Pace by PS1 device clock:** uses the modeled 33.8688 MHz machine clock rather than monitor refresh as the pacing reference. This is intended to avoid running too fast on high-refresh monitors.
- **Force BIOS to read non-PS1 discs:** changes the CD-ROM GetID response to report a licensed disc, using the loaded BIOS region. This is a compatibility experiment, not a real disc authentication mechanism.
- **Mute:** mute Windows audio output.
- **Stretch / fullscreen:** affect host presentation only; they do not change PS1 VRAM or framebuffer resolution.

The classic Win32 Settings Center also exposes information pages for CPU, GPU, CD-ROM, Audio, BIOS, Timing, Controller, Display, and Interface. Some pages are intentionally informational: for example, hardware acceleration, texture-filtering overrides, CD seek-speed overrides, audio sample-rate/latency controls, and analog/gamepad options are not implemented.

### CPU profiling and debugging settings

The CPU debug settings include:

- Live instruction count and measured MIPS.
- Optional host-time profiler; sample interval choices are 64, 256, 1,024, 4,096, 16,384, and 65,536 instructions.
- Optional instruction trace with buffers of 128, 512, 2,048, 8,192, or 16,384 records.
- Export instruction trace.
- Stop on reserved instruction.
- Stop on CPU exception.
- Optional software PC breakpoint with a 32-bit, 4-byte-aligned address.
- CPU diagnostic logging with a 64-event ring and export.
- Restore CPU debug defaults.

Profiler times are host nanoseconds; they are not emulated PS1 cycles. The instruction trace buffer is separate from the crash trace.

### Keyboard mapping

Default profile:

| Keyboard | PlayStation digital pad |
|---|---|
| Arrow keys | D-pad |
| Z / X / A / S | Cross / Circle / Square / Triangle |
| Enter / Shift | Start / Select |
| Q / E | L1 / R1 |
| 1 / 3 | L2 / R2 |

Alternative preset: WASD for directions and J/K/U/I for Cross/Circle/Square/Triangle. Opposite-direction neutralization can be enabled. Click the game window before playing. L3/R3, analog controls, vibration, and per-game controller profiles are not supported.

### BIOS and game library

- BIOS images must be exactly **512 KiB**. AVOPSEMU does not distribute BIOS files.
- Commercial game discs normally need a valid PlayStation BIOS boot path.
- The library imports CUE/BIN and ISO images, searches entries, displays available metadata, supports cover images, and records play sessions.
- The Qt library can sort by title, recent play, or playtime and supports per-game host overrides for speed limit and mute.
- BIOS-only execution and direct homebrew EXE runs are not commercial-game compatibility tests.

---

## Build instructions

### Windows — classic Release frontend

Requirements: a 64-bit Windows development environment, C++17 compiler, CMake, Ninja, Windows SDK, and Visual Studio build tools.

From the repository root:

~~~powershell
cmake --preset windows-release
cmake --build build/windows-release --target pslab --parallel
~~~

The resulting classic GUI executable is <code>build\windows-release\AVOPSEMU.exe</code>.

To build the CLI target as well:

~~~powershell
cmake --build build/windows-release --target ps1_lab --parallel
~~~

To build the registered test targets and run CTest:

~~~powershell
cmake --build build/windows-release --parallel
ctest --test-dir build/windows-release --output-on-failure
~~~

### Windows — optional Qt 6 frontend

Install Qt 6 with the Widgets component and a compatible Visual Studio 2026 toolchain. Set <code>QT_ROOT_DIR</code> to the Qt kit directory, then run:

~~~powershell
$env:QT_ROOT_DIR = "C:\Qt\6.x.x\msvc2026_64"
cmake --preset vs2026-qt
cmake --build --preset vs2026-qt
~~~

This builds the optional <code>AVOPSEMU_Qt.exe</code> target and invokes <code>windeployqt</code> after linking. The preset is separate from the standard Win32 Release preset.

### Linux / GitHub Codespaces — CLI

The Codespaces script builds the CLI target <code>ps1_lab</code>, not the Windows GUI:

~~~bash
tools/codespaces.sh build

# Run a bundled homebrew EXE sample.
tools/codespaces.sh run --exe examples/catch_stars.exe --steps 100000000 --stats on

# Run the bundled BIOS/disc test fixture.
tools/codespaces.sh run --bios examples/boot_test_rom.bin --disc examples/catch_stars.cue --steps 100000000 --stats on

# Run the three built-in example benchmarks.
tools/codespaces.sh bench

# Optional PGO build.
tools/codespaces.sh pgo
~~~

To run with your own legally obtained BIOS and game image:

~~~bash
tools/codespaces.sh run --bios /path/to/your-bios.bin --disc /path/to/your-game.cue --steps 100000000 --stats on
~~~

The Codespaces script automatically uses available Ninja/ccache tools where possible. It builds only <code>ps1_lab</code> for the normal fast path; build all targets separately when running the full CTest suite.

---

## CLI reference

The CLI accepts one boot route:

- <code>--exe file</code> for a PS-X EXE (up to 4 MiB; direct homebrew execution).
- <code>--disc file.cue</code> for direct disc boot.
- <code>--bios bios.bin</code> for BIOS execution, optionally with <code>--disc file.cue</code> to boot a game through the BIOS.

Useful options:

| Option | Default | Description |
|---|---|---|
| <code>--steps N</code> or <code>--steps unlimited</code> | 1,000,000 | Instruction budget; zero executes zero instructions. Unlimited runs until stopped by signal or emulator exit. |
| <code>--fast-run on\|off</code> | on | Enable/disable the CPU batched run path. |
| <code>--jit on\|off</code> | off | Request the experimental JIT path; actual code generation depends on a JIT-enabled build. |
| <code>--stats on\|off</code> | off | Print instruction count, elapsed time, MIPS, and run-path counters to stderr. |
| <code>--wav output.wav</code> | off | Write emulated audio as WAV; large captures roll over into numbered files. |
| <code>--capture prefix</code> | off | Save a verified diagnostic image/capture set. |
| <code>--capture-every-instructions N</code> | off | Save periodic captures; requires <code>--capture</code>. |
| <code>--cpu-profile-interval N</code> | off | Enable CPU profiling with a sample interval from 64 to 65,536 instructions. |

Examples:

~~~bash
# Stop cleanly after ten minutes; WAV and final capture are finalized on SIGINT.
timeout --signal=INT 600 tools/codespaces.sh run \
  --exe examples/catch_stars.exe \
  --steps unlimited --stats on --wav out.wav --capture out
~~~

Use Ctrl+C or SIGINT/SIGTERM for graceful stopping. Avoid SIGKILL when the WAV header or final capture must be finalized. A long-running Codespaces session continues consuming its allocated machine time until it exits.

---

## Tests and validation

CMake registers tests for core CPU behavior, pipeline/load-delay semantics, fast-run equivalence, idle-loop skipping, MMIO compatibility, GPU behavior, CD-ROM, DMA, timers, SIO, SPU/audio, Game Library preferences, diagnostics, JIT, and WAV writing. Recent target names include:

- <code>cpu_run_equivalence_tests</code>
- <code>cpu_fast_path_tests</code>
- <code>cpu_idle_skip</code>
- <code>jit_tests</code>
- <code>wav_writer_tests</code>

Run the suite with the CTest command in the Windows or Linux build instructions above.

The MMIO engineering note records its focused tests and the exact-state comparison used for that optimization. The WAV/JIT/idle-skip work also has dedicated test targets. **A historical 51/54 result from the old v51 README is intentionally not presented as the current test status.** A single full current Windows Release CTest result should be published only after running that suite on the current source.

Synthetic benchmarks are useful for comparing a narrow code path. They do not replace BIOS boot tests or real-game A/B runs. For performance changes, record the executable/build configuration, exact instruction count, game scene, elapsed time, FPS GDI, modeled VBlank Hz, and any state/image/audio comparisons relevant to the change.

---

## Logs and diagnostic captures

The Windows application stores session and crash diagnostics under:

<code>%LOCALAPPDATA%\AVOPSEMU\Logs</code>

Automatic captures are stored under:

<code>%LOCALAPPDATA%\AVOPSEMU\Captures</code>

The capture path can save logs, raw VRAM, a VRAM image, and framebuffer output. The application verifies written files before reporting a completed capture. Crash dumps may contain emulator memory and disc/BIOS-derived runtime data; protect them as private files.

---

## Known limitations

- This is an experimental emulator; full commercial-game compatibility is not claimed.
- Some BIOS instructions, MMIO operations, GPU behavior, GTE behavior, CD-ROM timing, and audio cases remain incomplete or approximate.
- GPU rendering is software-based; DirectX/OpenGL hardware acceleration and VSync are not implemented in the GDI path.
- The CD-ROM supports an implemented CUE/BIN and ISO subset; seek/read-speed overrides are not exposed.
- Analog input, gamepad support, vibration, and per-game controller profiles are not implemented.
- The JIT remains experimental and is not a default performance recommendation.
- The PGO and MIPS tables in the Codespaces notes are based on included sample workloads, not commercial-game frame rates.

---

## Project separation

This repository contains AVOPSEMU PS1 only. The PlayStation 2 project is maintained separately as <code>AVOPSEMU_PS2</code>; PS2 source and build steps are not part of this repository.

## Project resources

- Repository: https://github.com/nguyenthithinhbl88-code/AVOPSEMU_PS1
- Codespaces guide: [CODESPACES.md](CODESPACES.md)
- CPU fast MMIO engineering note: [CPU_RUN_FAST_MMIO.md](CPU_RUN_FAST_MMIO.md)
- Experimental JIT v6 note: [JIT_LW_SW_V6.md](JIT_LW_SW_V6.md)
- CMake presets: [CMakePresets.json](CMakePresets.json)

## License

MIT License.

---

AVOPSEMU PS1 is an independent emulator research and development project focused on PlayStation hardware behavior, reproducible optimization, and gradual compatibility improvements.
