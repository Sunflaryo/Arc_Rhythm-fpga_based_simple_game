#!/usr/bin/env python3
"""Generate root-directory SD-card assets for the storage/audio VGA demo.

The Nios II FAT32 reader in this project intentionally supports only simple
8.3 filenames in the card root, so this script emits fixed names:
BG0.BGI, BGM.RAW, CHART16.BIN, optional MENU.RAW, optional SEL.BGI,
optional S1RES.BGI..S4RES.BGI, optional SONGDB.BIN, and ASSETS.TXT.
"""

from __future__ import annotations

import argparse
import binascii
import math
import shutil
import struct
from pathlib import Path


WIDTH = 320
HEIGHT = 240
RESULT_WIDTH = 640
RESULT_HEIGHT = 480
PALETTE_COUNT = 256
AUDIO_RATE_HZ = 48_828

BGI_FILE = "BG0.BGI"
BGM_FILE = "BGM.RAW"
MENU_FILE = "MENU.RAW"
CHART_FILE = "CHART16.BIN"
PREVIEW_FILE = "BG0.PPM"
SELECT_BGI_FILE = "SEL.BGI"
SELECT_PREVIEW_FILE = "SEL.PPM"
SONGDB_FILE = "SONGDB.BIN"
MANIFEST_FILE = "ASSETS.TXT"
SONGDB_MAX_SONGS = 4
SONGDB_NAME_LEN = 13
RESULT_RAW_SUFFIX = "RES.RAW"
RESULT_BGI_SUFFIX = "RES.BGI"

SINGLE_SD_FILES = (BGI_FILE, BGM_FILE, MENU_FILE, CHART_FILE, MANIFEST_FILE)


def clamp8(value: float) -> int:
    return max(0, min(255, int(round(value))))


def crc32_bytes(data: bytes) -> int:
    return binascii.crc32(data) & 0xFFFFFFFF


def build_palette() -> list[tuple[int, int, int]]:
    palette: list[tuple[int, int, int]] = []
    for i in range(PALETTE_COUNT):
        t = i / 255.0
        r = clamp8(8 + 42 * t + 22 * math.sin(t * math.pi))
        g = clamp8(14 + 78 * t + 20 * math.sin(t * math.pi * 1.7))
        b = clamp8(34 + 150 * t)
        palette.append((r, g, b))
    return palette


def background_index(x: int, y: int) -> int:
    nx = x / (WIDTH - 1)
    ny = y / (HEIGHT - 1)
    horizon = math.exp(-((ny - 0.30) / 0.16) ** 2)
    wave = 0.5 + 0.5 * math.sin(x * 0.060 + y * 0.030)
    lane_glow = 0.0

    top = 58
    bottom = 226
    if top <= y <= bottom:
        p = (y - top) / (bottom - top)
        left = 82 - 62 * p
        right = 238 + 62 * p
        if left <= x <= right:
            lane_glow = 0.22 + 0.30 * p
            for lane in range(5):
                edge = left + (right - left) * lane / 4.0
                lane_glow += max(0.0, 1.0 - abs(x - edge) / 2.0) * 0.22
            grid = abs(((y - top) % (18 + int(16 * (1.0 - p)))) - 1)
            if grid < 1.5:
                lane_glow += 0.10

    sky = 1.0 - ny
    stars = 0.0
    n = ((x * 73856093) ^ (y * 19349663) ^ 0x385) & 0xFFFFFFFF
    if y < 78 and n > 0xFFF90000:
        stars = 0.65

    value = 28 + 92 * sky + 44 * horizon + 38 * wave + 105 * lane_glow + 150 * stars
    return clamp8(value)


def write_bgi(
    output_dir: Path,
    palette: list[tuple[int, int, int]],
    pixels: bytes,
    preview_rgb: bytes,
    bgi_name: str = BGI_FILE,
    preview_name: str | None = PREVIEW_FILE,
    width: int = WIDTH,
    height: int = HEIGHT,
) -> None:
    if len(palette) > PALETTE_COUNT:
        raise ValueError(f"palette has {len(palette)} entries, maximum is {PALETTE_COUNT}")
    expected_pixels = width * height
    if len(pixels) != expected_pixels:
        raise ValueError(f"pixel payload must be {expected_pixels} bytes, got {len(pixels)}")

    palette = palette + [(0, 0, 0)] * (PALETTE_COUNT - len(palette))
    header_size = 32
    palette_offset = header_size
    pixel_offset = palette_offset + PALETTE_COUNT * 3
    pixel_size = len(pixels)
    palette_bytes = bytes(channel for rgb in palette for channel in rgb)
    crc = crc32_bytes(palette_bytes + pixels)
    header = struct.pack(
        "<4sHHHHIIIII",
        b"BGI8",
        1,
        width,
        height,
        PALETTE_COUNT,
        palette_offset,
        pixel_offset,
        pixel_size,
        crc,
        0,
    )
    (output_dir / bgi_name).write_bytes(header + palette_bytes + pixels)
    if preview_name is not None:
        (output_dir / preview_name).write_bytes(
            f"P6\n{width} {height}\n255\n".encode("ascii") + preview_rgb
        )


def write_synthetic_background(
    output_dir: Path,
    bgi_name: str = BGI_FILE,
    preview_name: str = PREVIEW_FILE,
) -> None:
    palette = build_palette()
    pixels = bytearray()
    preview_rgb = bytearray()

    for y in range(HEIGHT):
        for x in range(WIDTH):
            idx = background_index(x, y)
            pixels.append(idx)
            preview_rgb.extend(bytes(palette[idx]))

    write_bgi(output_dir, palette, bytes(pixels), bytes(preview_rgb), bgi_name, preview_name)


def center_crop_resize(image, width: int = WIDTH, height: int = HEIGHT):
    from PIL import Image

    image = image.convert("RGB")
    src_w, src_h = image.size
    target_ratio = width / height
    src_ratio = src_w / src_h

    if src_ratio > target_ratio:
        crop_w = int(round(src_h * target_ratio))
        left = (src_w - crop_w) // 2
        box = (left, 0, left + crop_w, src_h)
    else:
        crop_h = int(round(src_w / target_ratio))
        top = (src_h - crop_h) // 2
        box = (0, top, src_w, top + crop_h)

    try:
        resample = Image.Resampling.LANCZOS
    except AttributeError:
        resample = Image.LANCZOS
    return image.crop(box).resize((width, height), resample)


def write_image_background(
    output_dir: Path,
    source: Path,
    bgi_name: str = BGI_FILE,
    preview_name: str = PREVIEW_FILE,
    width: int = WIDTH,
    height: int = HEIGHT,
) -> None:
    from PIL import Image

    image = center_crop_resize(Image.open(source), width, height)
    try:
        quantize_method = Image.Quantize.MEDIANCUT
    except AttributeError:
        quantize_method = Image.MEDIANCUT
    indexed = image.quantize(colors=PALETTE_COUNT, method=quantize_method)

    flat_palette = indexed.getpalette()[: PALETTE_COUNT * 3]
    flat_palette += [0] * (PALETTE_COUNT * 3 - len(flat_palette))
    palette = [
        (flat_palette[i], flat_palette[i + 1], flat_palette[i + 2])
        for i in range(0, PALETTE_COUNT * 3, 3)
    ]
    write_bgi(output_dir, palette, indexed.tobytes(), indexed.convert("RGB").tobytes(),
              bgi_name, preview_name, width, height)


def write_background(
    output_dir: Path,
    image_source: Path | None = None,
    bgi_name: str = BGI_FILE,
    preview_name: str = PREVIEW_FILE,
) -> None:
    if image_source is None:
        write_synthetic_background(output_dir, bgi_name, preview_name)
    else:
        write_image_background(output_dir, image_source, bgi_name, preview_name)


def write_pcm16(path: Path, samples: list[int]) -> None:
    data = bytearray()
    for sample in samples:
        data.extend(struct.pack("<h", max(-32768, min(32767, int(sample)))))
    path.write_bytes(data)


def sine(freq_hz: float, t: float) -> float:
    return math.sin(2.0 * math.pi * freq_hz * t)


def write_synthetic_bgm(output_dir: Path) -> None:
    duration_s = 9.0
    bpm = 132.0
    beat_s = 60.0 / bpm
    melody = (440.0, 554.37, 659.25, 739.99, 659.25, 587.33, 493.88, 554.37)
    bass = (110.0, 146.83, 98.0, 130.81)
    samples: list[int] = []

    for n in range(int(AUDIO_RATE_HZ * duration_s)):
        t = n / AUDIO_RATE_HZ
        beat = int(t / beat_s)
        phase = (t % beat_s) / beat_s
        env = math.exp(-phase * 4.8)
        kick_env = math.exp(-phase * 14.0)
        note = melody[beat % len(melody)]
        arp = melody[(beat * 3 + int(phase * 4)) % len(melody)]
        low = bass[(beat // 2) % len(bass)]

        value = 0.34 * env * sine(note, t)
        value += 0.22 * env * sine(arp, t)
        value += 0.32 * math.exp(-phase * 2.4) * sine(low, t)
        value += 0.48 * kick_env * sine(58.0 + 48.0 * kick_env, t)
        if beat % 4 in (1, 3):
            value += 0.15 * math.exp(-phase * 21.0) * sine(2600.0, t)

        fade_in = min(1.0, t / 0.05)
        fade_out = min(1.0, (duration_s - t) / 0.18)
        samples.append(int(value * 11200 * fade_in * fade_out))

    write_pcm16(output_dir / BGM_FILE, samples)


def write_audio_source_to_path(destination: Path, source: Path, max_seconds: float | None = None) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)

    if source.suffix.lower() == ".raw":
        if max_seconds is not None:
            if max_seconds <= 0.0:
                raise ValueError("audio max seconds must be positive")
            max_bytes = int(AUDIO_RATE_HZ * max_seconds) * 2
            max_bytes &= ~1
            with source.open("rb") as src, destination.open("wb") as dst:
                remaining = max_bytes
                while remaining > 0:
                    chunk = src.read(min(1024 * 1024, remaining))
                    if not chunk:
                        break
                    dst.write(chunk)
                    remaining -= len(chunk)
        elif source.resolve() != destination.resolve():
            shutil.copy2(source, destination)
        return

    try:
        import av
    except ImportError as exc:
        raise RuntimeError(
            "PyAV is required to convert compressed audio. Install av or pass a PCM16 .RAW file."
        ) from exc

    container = av.open(str(source))
    bytes_written = 0
    max_samples = None
    samples_written = 0
    if max_seconds is not None:
        if max_seconds <= 0.0:
            raise ValueError("--audio-max-seconds must be positive")
        max_samples = int(AUDIO_RATE_HZ * max_seconds)

    try:
        if not container.streams.audio:
            raise RuntimeError(f"{source} does not contain an audio stream")
        stream = container.streams.audio[0]
        resampler = av.audio.resampler.AudioResampler(
            format="s16", layout="mono", rate=AUDIO_RATE_HZ
        )
        with destination.open("wb") as handle:
            for frame in container.decode(stream):
                frames = resampler.resample(frame)
                if not isinstance(frames, list):
                    frames = [frames]
                for out_frame in frames:
                    arr = out_frame.to_ndarray().reshape(-1)
                    if max_samples is not None:
                        remaining_samples = max_samples - samples_written
                        if remaining_samples <= 0:
                            break
                        if arr.size > remaining_samples:
                            arr = arr[:remaining_samples]
                    payload = arr.astype("<i2", copy=False).tobytes()
                    handle.write(payload)
                    bytes_written += len(payload)
                    samples_written += arr.size
                if max_samples is not None and samples_written >= max_samples:
                    break

            if max_samples is None or samples_written < max_samples:
                try:
                    frames = resampler.resample(None)
                except Exception:
                    frames = []
                if not isinstance(frames, list):
                    frames = [frames]
                for out_frame in frames:
                    arr = out_frame.to_ndarray().reshape(-1)
                    if max_samples is not None:
                        remaining_samples = max_samples - samples_written
                        if remaining_samples <= 0:
                            break
                        if arr.size > remaining_samples:
                            arr = arr[:remaining_samples]
                    payload = arr.astype("<i2", copy=False).tobytes()
                    handle.write(payload)
                    bytes_written += len(payload)
                    samples_written += arr.size
    finally:
        container.close()

    if bytes_written == 0:
        raise RuntimeError(f"decoded no PCM samples from {source}")


def write_audio_source(output_dir: Path, source: Path, max_seconds: float | None = None) -> None:
    write_audio_source_to_path(output_dir / BGM_FILE, source, max_seconds)


def write_bgm(
    output_dir: Path,
    audio_source: Path | None = None,
    audio_max_seconds: float | None = None,
) -> None:
    if audio_source is None:
        write_synthetic_bgm(output_dir)
    else:
        write_audio_source(output_dir, audio_source, audio_max_seconds)


def write_menu_audio(
    output_dir: Path,
    menu_audio_source: Path | None = None,
    menu_audio_seconds: float = 16.0,
) -> None:
    menu_path = output_dir / MENU_FILE
    if menu_audio_source is None:
        if menu_path.exists():
            menu_path.unlink()
        return
    write_audio_source_to_path(menu_path, menu_audio_source, menu_audio_seconds)


def write_chart(output_dir: Path, chart_source: Path | None = None) -> None:
    if chart_source is not None:
        destination = output_dir / CHART_FILE
        if chart_source.resolve() != destination.resolve():
            shutil.copy2(chart_source, destination)
        return

    # uint32 time_ms; uint16 duration_ms; uint8 lane; uint8 type;
    # int16 x0; int16 x1; uint8 midi_note; uint8 velocity;
    # uint8 instrument; uint8 flags;
    notes = [
        (620, 0, 0, 0, 0, 0, 60, 96, 1, 0),
        (980, 0, 1, 0, 0, 0, 64, 96, 1, 0),
        (1360, 420, 2, 1, 0, 0, 67, 84, 1, 0),
        (1880, 0, 3, 0, 0, 0, 72, 96, 1, 0),
        (2280, 0, 0, 2, 120, 120, 76, 112, 1, 0),
        (2680, 0, 2, 0, 0, 0, 67, 96, 1, 0),
        (3060, 520, 1, 1, 0, 0, 64, 80, 1, 0),
        (3660, 0, 3, 2, 222, 222, 84, 112, 1, 0),
        (4040, 0, 0, 0, 0, 0, 60, 96, 1, 0),
        (4420, 0, 1, 0, 0, 0, 64, 96, 1, 0),
        (4800, 0, 2, 0, 0, 0, 67, 96, 1, 0),
        (5180, 700, 3, 1, 0, 0, 72, 84, 1, 0),
        (6060, 0, 1, 2, 156, 156, 79, 112, 1, 0),
        (6440, 0, 1, 0, 0, 0, 64, 96, 1, 0),
        (6820, 0, 0, 0, 0, 0, 60, 96, 1, 0),
        (7200, 0, 3, 0, 0, 0, 72, 96, 1, 0),
    ]
    data = bytearray()
    for note in notes:
        data.extend(struct.pack("<IHBBhhBBBB", *note))
    (output_dir / CHART_FILE).write_bytes(data)


def song_bgm_name(index: int) -> str:
    return f"S{index + 1}BGM.RAW"


def song_chart_name(index: int) -> str:
    return f"S{index + 1}CHT.BIN"


def song_result_raw_name(index: int) -> str:
    return f"S{index + 1}{RESULT_RAW_SUFFIX}"


def song_result_bgi_name(index: int) -> str:
    return f"S{index + 1}{RESULT_BGI_SUFFIX}"


def songdb_name_bytes(name: str) -> bytes:
    encoded = name.encode("ascii")
    if len(encoded) > SONGDB_NAME_LEN - 1:
        raise ValueError(f"{name} is longer than the SONGDB 8.3 name field")
    return encoded + b"\0" * (SONGDB_NAME_LEN - len(encoded))


def copy_multi_song_assets(output_dir: Path, songs: list[tuple[Path, Path]]) -> list[tuple[str, str]]:
    if len(songs) > SONGDB_MAX_SONGS:
        raise ValueError(f"at most {SONGDB_MAX_SONGS} songs are supported")
    if not songs:
        return []

    source_paths = {path.resolve() for pair in songs for path in pair}
    for index in range(SONGDB_MAX_SONGS):
        for name in (song_bgm_name(index), song_chart_name(index)):
            path = output_dir / name
            if path.exists() and path.resolve() not in source_paths:
                path.unlink()
    songdb_path = output_dir / SONGDB_FILE
    if songdb_path.exists():
        songdb_path.unlink()

    entries: list[tuple[str, str]] = []
    for index, (audio_source, chart_source) in enumerate(songs):
        bgm_name = song_bgm_name(index)
        chart_name = song_chart_name(index)
        bgm_dest = output_dir / bgm_name
        chart_dest = output_dir / chart_name

        if audio_source.stat().st_size % 2 != 0:
            raise ValueError(f"{audio_source} must be PCM16 raw with an even byte count")
        if chart_source.stat().st_size == 0 or chart_source.stat().st_size % 16 != 0:
            raise ValueError(f"{chart_source} must be non-empty CHART16 data")

        if audio_source.resolve() != bgm_dest.resolve():
            shutil.copy2(audio_source, bgm_dest)
        if chart_source.resolve() != chart_dest.resolve():
            shutil.copy2(chart_source, chart_dest)
        entries.append((bgm_name, chart_name))

    return entries


def write_songdb(output_dir: Path, entries: list[tuple[str, str]]) -> None:
    if not entries:
        return

    payload = bytearray()
    payload.extend(struct.pack("<4sHH", b"SDB1", 1, len(entries)))
    for index in range(SONGDB_MAX_SONGS):
        if index < len(entries):
            bgm_name, chart_name = entries[index]
            payload.extend(songdb_name_bytes(bgm_name))
            payload.extend(songdb_name_bytes(chart_name))
        else:
            payload.extend(b"\0" * SONGDB_NAME_LEN)
            payload.extend(b"\0" * SONGDB_NAME_LEN)
    (output_dir / SONGDB_FILE).write_bytes(payload)


def write_select_background(output_dir: Path, select_image_source: Path | None) -> None:
    if select_image_source is not None:
        write_background(output_dir, select_image_source, SELECT_BGI_FILE, SELECT_PREVIEW_FILE)


def rgb332_to_rgb888(value: int) -> tuple[int, int, int]:
    r3 = (value >> 5) & 0x07
    g3 = (value >> 2) & 0x07
    b2 = value & 0x03
    return ((r3 * 255) // 7, (g3 * 255) // 7, (b2 * 255) // 3)


def rgb332_palette() -> list[tuple[int, int, int]]:
    return [rgb332_to_rgb888(i) for i in range(PALETTE_COUNT)]


def write_result_backgrounds(
    output_dir: Path,
    result_raw_sources: list[Path],
) -> list[str]:
    if len(result_raw_sources) > SONGDB_MAX_SONGS:
        raise ValueError(f"at most {SONGDB_MAX_SONGS} result backgrounds are supported")

    result_names: list[str] = []
    palette = rgb332_palette()
    for index, source in enumerate(result_raw_sources):
        pixels = source.read_bytes()
        if len(pixels) != WIDTH * HEIGHT:
            raise ValueError(
                f"{source} must be {WIDTH * HEIGHT} bytes of 320x240 RGB332 pixels"
            )

        preview_rgb = bytearray()
        for pixel in pixels:
            preview_rgb.extend(rgb332_to_rgb888(pixel))

        bgi_name = song_result_bgi_name(index)
        write_bgi(output_dir, palette, pixels, bytes(preview_rgb), bgi_name, None)
        result_names.append(bgi_name)

    return result_names


def write_result_image_backgrounds(
    output_dir: Path,
    result_image_sources: list[Path],
) -> list[str]:
    if len(result_image_sources) > SONGDB_MAX_SONGS:
        raise ValueError(f"at most {SONGDB_MAX_SONGS} result backgrounds are supported")

    result_names: list[str] = []
    for index, source in enumerate(result_image_sources):
        bgi_name = song_result_bgi_name(index)
        preview_name = f"S{index + 1}RES.PPM"
        write_image_background(output_dir, source, bgi_name, preview_name,
                               RESULT_WIDTH, RESULT_HEIGHT)
        result_names.append(bgi_name)

    return result_names


def existing_result_backgrounds(output_dir: Path) -> list[str]:
    names: list[str] = []
    for index in range(SONGDB_MAX_SONGS):
        name = song_result_bgi_name(index)
        if (output_dir / name).exists():
            names.append(name)
    return names


def remove_result_raw_files(paths: list[Path]) -> None:
    for path in paths:
        if path.exists() and path.is_file():
            path.unlink()


def write_manifest(
    output_dir: Path,
    image_source: Path | None = None,
    audio_source: Path | None = None,
    chart_source: Path | None = None,
    audio_max_seconds: float | None = None,
    menu_audio_source: Path | None = None,
    menu_audio_seconds: float = 16.0,
    select_image_source: Path | None = None,
    song_entries: list[tuple[str, str]] | None = None,
    result_entries: list[str] | None = None,
) -> None:
    lines = [
        "storage_audio_advanced SD assets",
        "Copy these 8.3 files to the FAT32 SD card root.",
        "",
        f"{BGI_FILE}: 320x240 BGI8 indexed background",
        f"{BGM_FILE}: PCM16 mono little-endian, {AUDIO_RATE_HZ} Hz",
        f"{MENU_FILE}: optional looping menu PCM16 mono little-endian, {AUDIO_RATE_HZ} Hz",
        f"{CHART_FILE}: 16-byte chart records",
        f"{SELECT_BGI_FILE}: optional 320x240 song-select BGI8 background",
        "S1RES.BGI..S4RES.BGI: optional score/result BGI8 backgrounds; 640x480 images are supported",
        f"{SONGDB_FILE}: optional multi-song index for S1-S4 assets",
        "",
        f"image_source: {image_source if image_source else 'synthetic'}",
        f"audio_source: {audio_source if audio_source else 'synthetic'}",
        f"audio_max_seconds: {audio_max_seconds if audio_max_seconds else 'full'}",
        f"menu_audio_source: {menu_audio_source if menu_audio_source else 'not generated'}",
        f"menu_audio_seconds: {menu_audio_seconds if menu_audio_source else 'not generated'}",
        f"chart_source: {chart_source if chart_source else 'synthetic demo'}",
        f"select_image_source: {select_image_source if select_image_source else 'not generated'}",
        "",
    ]
    if song_entries:
        lines.append(f"song_count: {len(song_entries)}")
        for index, (bgm_name, chart_name) in enumerate(song_entries, start=1):
            result_name = "not generated"
            if result_entries and index <= len(result_entries):
                result_name = result_entries[index - 1]
            lines.append(f"song{index}: bgm={bgm_name} chart={chart_name} result={result_name}")
        lines.append("")

    generated = [BGI_FILE, BGM_FILE, CHART_FILE]
    if (output_dir / MENU_FILE).exists():
        generated.append(MENU_FILE)
    if (output_dir / SELECT_BGI_FILE).exists():
        generated.append(SELECT_BGI_FILE)
    if (output_dir / SONGDB_FILE).exists():
        generated.append(SONGDB_FILE)
    if song_entries:
        for bgm_name, chart_name in song_entries:
            generated.extend([bgm_name, chart_name])
    if result_entries:
        generated.extend(result_entries)

    for name in generated:
        path = output_dir / name
        data = path.read_bytes()
        lines.append(f"{name:11s} size={len(data):8d} crc32={crc32_bytes(data):08X}")
    (output_dir / MANIFEST_FILE).write_text("\r\n".join(lines) + "\r\n", encoding="utf-8")


def copy_to_root(output_dir: Path, destination: Path, names: list[str]) -> None:
    destination.mkdir(parents=True, exist_ok=True)
    for name in names:
        shutil.copy2(output_dir / name, destination / name)


def main() -> int:
    parser = argparse.ArgumentParser()
    repo_root = Path(__file__).resolve().parents[2]
    default_output = repo_root / "image and audio files generate for sd card"
    parser.add_argument("--output-dir", type=Path, default=default_output)
    parser.add_argument("--image-source", type=Path)
    parser.add_argument("--select-image-source", type=Path)
    parser.add_argument("--audio-source", type=Path)
    parser.add_argument("--audio-max-seconds", type=float)
    parser.add_argument("--menu-audio-source", type=Path)
    parser.add_argument("--menu-audio-seconds", type=float, default=16.0)
    parser.add_argument("--chart-source", type=Path)
    parser.add_argument("--result-raw", type=Path, action="append", default=[],
                        metavar="SCORE_BG_RGB332_RAW",
                        help="add one 320x240 RGB332 result background; repeat up to four times")
    parser.add_argument("--result-image", type=Path, action="append", default=[],
                        metavar="SCORE_BG_IMAGE",
                        help="add one result background image, cropped/resized to 640x480; repeat up to four times")
    parser.add_argument("--song", type=Path, nargs=2, action="append",
                        metavar=("BGM_RAW", "CHART16_BIN"),
                        help="add one multi-song entry; repeat up to four times")
    parser.add_argument("--copy-to", type=Path, action="append", default=[])
    args = parser.parse_args()

    output_dir = args.output_dir.resolve()
    output_dir.mkdir(parents=True, exist_ok=True)
    image_source = args.image_source.resolve() if args.image_source else None
    select_image_source = args.select_image_source.resolve() if args.select_image_source else None
    audio_source = args.audio_source.resolve() if args.audio_source else None
    menu_audio_source = args.menu_audio_source.resolve() if args.menu_audio_source else None
    chart_source = args.chart_source.resolve() if args.chart_source else None
    result_raw_sources = [path.resolve() for path in args.result_raw]
    result_image_sources = [path.resolve() for path in args.result_image]
    song_sources = [
        (pair[0].resolve(), pair[1].resolve())
        for pair in (args.song or [])
    ]

    for source in (image_source, select_image_source, audio_source, menu_audio_source, chart_source):
        if source is not None and not source.exists():
            raise FileNotFoundError(source)
    for result_path in result_raw_sources:
        if not result_path.exists():
            raise FileNotFoundError(result_path)
    for result_path in result_image_sources:
        if not result_path.exists():
            raise FileNotFoundError(result_path)
    if result_raw_sources and result_image_sources:
        raise ValueError("use either --result-raw or --result-image, not both")
    for audio_path, chart_path in song_sources:
        if not audio_path.exists():
            raise FileNotFoundError(audio_path)
        if not chart_path.exists():
            raise FileNotFoundError(chart_path)

    write_background(output_dir, image_source)
    write_select_background(output_dir, select_image_source)

    song_entries = copy_multi_song_assets(output_dir, song_sources)
    write_songdb(output_dir, song_entries)
    if result_image_sources:
        result_entries = write_result_image_backgrounds(output_dir, result_image_sources)
    elif result_raw_sources:
        result_entries = write_result_backgrounds(output_dir, result_raw_sources)
    else:
        result_entries = existing_result_backgrounds(output_dir)

    fallback_audio = audio_source
    fallback_chart = chart_source
    if song_sources:
        fallback_audio = fallback_audio or song_sources[0][0]
        fallback_chart = fallback_chart or song_sources[0][1]
    write_bgm(output_dir, fallback_audio, args.audio_max_seconds)
    write_menu_audio(output_dir, menu_audio_source, args.menu_audio_seconds)
    write_chart(output_dir, fallback_chart)
    write_manifest(output_dir, image_source, fallback_audio, fallback_chart,
                   args.audio_max_seconds, menu_audio_source, args.menu_audio_seconds,
                   select_image_source, song_entries, result_entries)
    remove_result_raw_files([output_dir / song_result_raw_name(i) for i in range(SONGDB_MAX_SONGS)])

    print(f"Generated assets in {output_dir}")
    generated_names = [BGI_FILE, BGM_FILE, CHART_FILE, MANIFEST_FILE]
    preview_names = [PREVIEW_FILE]
    if select_image_source is not None:
        generated_names.append(SELECT_BGI_FILE)
        preview_names.append(SELECT_PREVIEW_FILE)
    if (output_dir / MENU_FILE).exists():
        generated_names.append(MENU_FILE)
    if song_entries:
        generated_names.append(SONGDB_FILE)
        for bgm_name, chart_name in song_entries:
            generated_names.extend([bgm_name, chart_name])
    generated_names.extend(result_entries)
    for name in generated_names + preview_names:
        path = output_dir / name
        print(f"  {name:11s} {path.stat().st_size:8d} bytes")
    for destination in args.copy_to:
        resolved_destination = destination.resolve()
        copy_to_root(output_dir, resolved_destination, generated_names)
        remove_result_raw_files([resolved_destination / song_result_raw_name(i) for i in range(SONGDB_MAX_SONGS)])
        print(f"Copied SD files to {resolved_destination}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
