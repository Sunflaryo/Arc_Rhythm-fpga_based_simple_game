# FPGA Rhythm Arcade

ECE 385 final project: an Arcaea-inspired rhythm game built for the Terasic
DE2-115 FPGA board.

This project turns the FPGA into a small embedded multimedia game console: the
player can move from an opening screen into song selection, play a synchronized
rhythm chart with a USB keyboard, hear PCM background music through the WM8731
audio codec, and see score, combo, accuracy, rank, and result feedback on a VGA
display.

GitHub short description:

> ECE 385 final project: a playable rhythm game on the Terasic DE2-115 FPGA
> using Nios II, SystemVerilog Avalon-MM VGA/audio IP, USB HID input, FAT32
> SD-card assets, and PCM music playback.

The full course write-up is included as
[Final_report_group20.pdf](Final_report_group20.pdf).

## Highlights

- Complete game flow: opening screen, song select, gameplay, result page.
- SD-card asset loading for backgrounds, charts, result screens, song table, and
  PCM16 music.
- Custom `piano_synth_avl` SystemVerilog IP for WM8731 codec setup, PCM FIFO
  streaming, optional note synthesis, and a hardware audio sample counter.
- Custom `vga_scene_avl` SystemVerilog IP for 640x480 VGA output, indexed
  backgrounds, rhythm lanes, sky/ground notes, hold notes, hit flashes, score,
  combo, accuracy, and result overlays.
- Nios II C gameplay controller for FAT32 loading, USB HID polling, chart
  scheduling, timing judgement, scoring, and peripheral register writes.
- Python asset pipeline that converts PC-side images/audio/charts into simple
  board-friendly binary formats.

## Gameplay

The top-level flow is:

```text
Opening screen -> KEY1 -> song select -> SW[1:0] chooses song -> KEY1
confirm -> gameplay -> result page
```

Controls:

| Input | Purpose |
| --- | --- |
| `KEY0` | Board reset |
| `KEY1` | Start / confirm |
| `SW[1:0]` | Select song 1-4 |
| `Z/X/C/V` | Four ground rhythm lanes |
| `A/S/D/F` | Four sky rhythm lanes |

During gameplay, the audio sample counter is the shared clock. Nios II converts
the hardware sample count into milliseconds and uses that timebase for note
visibility, judgement windows, combo updates, score calculation, and song end
detection. This keeps the visible chart aligned to the music without relying on
software delay loops.

## Architecture

```text
FAT32 SD card
  |-- BGI8 images, PCM RAW audio, CHART16 charts, SONGDB table
  v
Nios II C software
  |-- game state machine
  |-- FAT32 loader
  |-- USB HID keyboard polling
  |-- chart scheduler and scoring
  |-- Avalon-MM register writes
  |
  +--> piano_synth_avl -> WM8731 LINE OUT audio
  |
  +--> vga_scene_avl   -> 640x480 VGA video
```

Main modules:

| Area | Files |
| --- | --- |
| Quartus project | `storage_audio_test.qpf`, `storage_audio_test.qsf`, `storage_audio_test.qsys` |
| Top-level RTL | `storage_audio_top.sv`, `hpi_io_intf.sv`, `vga/` |
| Custom IP | `ip/piano_synth_avl/`, `ip/vga_scene_avl/`, `ip/sd_spi_avl/` |
| Generated Qsys HDL used by the Quartus project | `storage_audio_test/synthesis/` |
| Nios II application | `software/storage_audio_test/` |
| BSP settings and generated build metadata | `software/storage_audio_test_bsp/` |
| Asset tools | `tools/generate_sd_assets.py`, `tools/make_start_screen_rgb332.py` |

## SD Card Assets

Place the runtime files in the FAT32 SD-card root directory. The board-side
loader intentionally uses fixed 8.3 filenames so that Nios II does not need to
decode complex media formats during gameplay.

| File | Purpose |
| --- | --- |
| `SONGDB.BIN` | Optional four-song table. Enables multi-song mode. |
| `SEL.BGI` | Optional song-select background. |
| `S1BGM.RAW`..`S4BGM.RAW` | Per-song PCM16 mono music. |
| `S1CHT.BIN`..`S4CHT.BIN` | Per-song 16-byte chart records. |
| `S1RES.BGI`..`S4RES.BGI` | Optional per-song result backgrounds. |
| `MENU.RAW` | Optional looping opening/select music. |
| `BG0.BGI` | Fallback/gameplay background. |
| `BGM.RAW` or `SONG.RAW` | Single-song fallback music. |
| `CHART16.BIN` | Single-song fallback chart. |

If `SONGDB.BIN` is missing or invalid, the game falls back to the single-song
path using `BGM.RAW` or `SONG.RAW`, `CHART16.BIN`, and optional `BG0.BGI`.

## Asset Generator

Use the Python generator to create SD-card files from PC-side assets:

```powershell
python .\tools\generate_sd_assets.py `
  --image-source .\path\to\gameplay_background.png `
  --select-image-source .\path\to\song_select.png `
  --menu-audio-source .\path\to\menu_music.mp3 `
  --menu-audio-seconds 16 `
  --song .\path\to\song1.raw .\path\to\song1_chart.bin `
  --song .\path\to\song2.raw .\path\to\song2_chart.bin `
  --copy-to E:\
```

Generated SD-card mirrors under `tools/sd_assets*` are ignored by Git because
they are build/runtime artifacts and may contain large or copyrighted media.

Supported board formats:

| Format | Description |
| --- | --- |
| `BGI8` | Indexed image with 256 RGB888 palette entries. Gameplay/select images use 320x240 with 2x scaling; result pages may use native 640x480. |
| `PCM RAW` | Signed 16-bit little-endian mono audio at 48828 Hz. |
| `CHART16` | Fixed 16-byte chart records with timing, lane, type, hold, sky-note, and optional synth metadata. |
| `SONGDB` | Small little-endian table that maps up to four songs to fixed music/chart filenames. |

## Build

The project targets Intel Quartus Prime Lite 18.1 and the Terasic DE2-115
Cyclone IV E board (`EP4CE115F29C7`). On Windows, set the Quartus installation
root first:

```powershell
$Quartus = "D:\intelFPGA_lite\18.1"
```

Regenerate the Platform Designer system after Qsys/IP changes:

```powershell
& "$Quartus\quartus\sopc_builder\bin\qsys-generate.exe" .\storage_audio_test.qsys --synthesis=VERILOG
```

Regenerate the Nios II BSP if the hardware system changes:

```powershell
& "$Quartus\nios2eds\sdk2\bin\nios2-bsp-generate-files.exe" `
  --bsp-dir .\software\storage_audio_test_bsp `
  --settings .\software\storage_audio_test_bsp\settings.bsp
```

Build the Nios II application:

```powershell
$env:PATH = "$Quartus\quartus\bin64\cygwin\bin;$Quartus\nios2eds\sdk2\bin;$Quartus\nios2eds\bin;$Quartus\nios2eds\bin\gnu\H-x86_64-mingw32\bin;" + $env:PATH
& "$Quartus\nios2eds\bin\gnu\H-x86_64-mingw32\bin\make.exe" `
  -C .\software\storage_audio_test `
  STACKREPORT=disabled
```

Compile the FPGA bitstream:

```powershell
& "$Quartus\quartus\bin64\quartus_sh.exe" --flow compile storage_audio_test
```

`STACKREPORT=disabled` only skips the optional post-link stack report. It does
not skip compilation, linking, ELF patching, or objdump generation.

## Repository Hygiene

This repository is prepared for portfolio upload. The `.gitignore` keeps source
and project files while filtering common generated content:

- Quartus databases, reports, workspaces, logs, and bitstreams.
- Nios II object files, ELF/map/objdump outputs, and BSP object archives.
- Eclipse metadata and temporary remote-system files.
- Python caches.
- Generated SD-card asset folders.

The generated Qsys synthesis HDL under `storage_audio_test/synthesis/` is kept
because the Quartus project references `storage_audio_test/synthesis/storage_audio_test.qip`.

## Source and Asset Note

The project was inspired by rhythm-game structure and Arcaea-style lane
presentation, but no official Arcaea songs, charts, art, or UI assets are
stored in this repository. Runtime media should be generated separately through
the asset pipeline.

## Known Limitations

- Multi-song mode is limited to four `SONGDB.BIN` entries.
- Runtime loading uses fixed root-directory filenames rather than directory
  scanning.
- Music is loaded as uncompressed PCM16; compressed formats are converted
  offline.
- The full BGM file is loaded before playback.
- The current UI is a functional FPGA rhythm-game renderer, not a full
  commercial rhythm-game frontend.
