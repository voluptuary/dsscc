"""Fallback artwork for media files without embedded pictures.

Two strategies, in order:
1. Video frame extraction -- via an external `ffmpeg`/`ffmpeg.exe` when one
   is available (PATH, $DSSCC_FFMPEG, or beside the app; never bundled), or
   a pure-Python AVI parser for MJPEG/uncompressed AVI frames.
2. Generated artwork -- a deterministic title card rendered with Pillow
   from the file's metadata (artist/title/album) or filename, so audio,
   video and document files without any artwork source still get a usable,
   identifiable thumbnail instead of requiring a manual image.

All functions are defensive: failures return None / a generated image
rather than raising, so scans continue with the next file.
"""

from __future__ import annotations

import hashlib
import os
import re
import shutil
import struct
import subprocess
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

from media_metadata import MediaMetadata, media_format_label

_FRAME_TIMEOUT_SECONDS = 20
_MAX_AVI_SCAN_BYTES = 256 * 1024 * 1024


# -- ffmpeg discovery / frame extraction -----------------------------------------

def find_ffmpeg(explicit: str | Path | None = None, extra_candidates=()) -> str | None:
    """Locate an ffmpeg executable: explicit path, $DSSCC_FFMPEG, extra
    candidates (e.g. beside the app), then PATH. None when unavailable."""
    candidates = [explicit, os.environ.get("DSSCC_FFMPEG"), *extra_candidates]
    for candidate in candidates:
        if candidate:
            path = Path(candidate)
            if path.is_file():
                return str(path)
    return shutil.which("ffmpeg") or shutil.which("ffmpeg.exe")


_DURATION_RE = re.compile(r"Duration:\s*(\d+):(\d+):([\d.]+)")


def _ffmpeg_duration_seconds(ffmpeg: str, path: Path) -> float | None:
    try:
        proc = subprocess.run(
            [ffmpeg, "-hide_banner", "-i", str(path)],
            capture_output=True, text=True, timeout=15,
        )
    except Exception:
        return None
    match = _DURATION_RE.search(proc.stderr or "")
    if not match:
        return None
    hours, minutes, seconds = match.groups()
    return int(hours) * 3600 + int(minutes) * 60 + float(seconds)


def _extract_frame_with_ffmpeg(ffmpeg: str, path: Path) -> bytes | None:
    duration = _ffmpeg_duration_seconds(ffmpeg, path)
    seek = min(1.0, duration * 0.1) if duration else 0.0
    command = [
        ffmpeg, "-hide_banner", "-loglevel", "error",
        "-ss", f"{seek:.2f}", "-i", str(path),
        "-frames:v", "1", "-f", "image2pipe", "-vcodec", "png", "-",
    ]
    try:
        proc = subprocess.run(
            command, capture_output=True, timeout=_FRAME_TIMEOUT_SECONDS
        )
    except Exception:
        return None
    if proc.returncode != 0 or not proc.stdout:
        return None
    return proc.stdout


# -- Pure-Python AVI frame extraction (MJPEG / uncompressed) ----------------------

def _iter_avi_chunks(stream, start: int, end: int):
    pos = start
    while pos + 8 <= end:
        stream.seek(pos)
        header = stream.read(8)
        if len(header) < 8:
            break
        chunk_id = header[:4]
        chunk_size = struct.unpack("<I", header[4:8])[0]
        yield chunk_id, pos + 8, min(pos + 8 + chunk_size, end)
        pos += 8 + chunk_size + (chunk_size & 1)


def _find_avi_chunk(stream, start: int, end: int, wanted: bytes):
    for chunk_id, data_start, data_end in _iter_avi_chunks(stream, start, end):
        if chunk_id == wanted:
            return data_start, data_end
    return None


def extract_avi_frame(path: Path) -> bytes | None:
    """Extract the first video frame from an AVI file as PNG/JPEG bytes.

    Handles MJPEG ('MJPG'/'mjpg'/'MJLS') chunks directly and uncompressed
    24/32-bit BI_RGB frames (converted via Pillow). Other codecs return None
    (they need ffmpeg). Bounded scan; never raises.
    """
    try:
        with open(path, "rb") as stream:
            stream.seek(0, 2)
            file_end = min(stream.tell(), _MAX_AVI_SCAN_BYTES)
            stream.seek(0)
            riff = stream.read(12)
            if len(riff) < 12 or riff[:4] != b"RIFF" or riff[8:12] != b"AVI ":
                return None
            hdrl = None
            movis = []
            for chunk_id, data_start, data_end in _iter_avi_chunks(stream, 12, file_end):
                if chunk_id == b"LIST":
                    stream.seek(data_start)
                    list_type = stream.read(4)
                    if list_type == b"hdrl":
                        hdrl = (data_start + 4, data_end)
                    elif list_type == b"movi":
                        movis.append((data_start + 4, data_end))
            if not hdrl or not movis:
                return None
            # Locate the first video stream and its format.
            video_index = None
            video_format = None
            streams = [
                (s, e) for cid, s, e in _iter_avi_chunks(stream, hdrl[0], hdrl[1]) if cid == b"LIST"
            ]
            for index, (strl_start, strl_end) in enumerate(streams):
                stream.seek(strl_start)
                if stream.read(4) != b"strl":
                    continue
                strh = _find_avi_chunk(stream, strl_start + 4, strl_end, b"strh")
                if not strh:
                    continue
                stream.seek(strh[0])
                strh_data = stream.read(min(12, strh[1] - strh[0]))
                if len(strh_data) < 12 or strh_data[:4] != b"vids":
                    continue
                video_index = index
                strf = _find_avi_chunk(stream, strl_start + 4, strl_end, b"strf")
                if strf and strf[1] - strf[0] >= 20:
                    stream.seek(strf[0])
                    fmt = stream.read(20)
                    width, height = struct.unpack_from("<ii", fmt, 4)
                    bitcount = struct.unpack_from("<H", fmt, 14)[0]
                    compression = fmt[16:20]
                    video_format = (width, height, bitcount, compression)
                break
            if video_index is None:
                return None
            wanted_prefix = f"{video_index:02d}".encode()
            for movi_start, movi_end in movis:
                for chunk_id, data_start, data_end in _iter_avi_chunks(stream, movi_start, movi_end):
                    if chunk_id == b"LIST":
                        continue
                    if len(chunk_id) == 4 and chunk_id[:2] == wanted_prefix and chunk_id[2:] in (b"db", b"dc"):
                        length = data_end - data_start
                        if length <= 0:
                            continue
                        compression = video_format[3] if video_format else b""
                        if compression in (b"MJPG", b"mjpg", b"MJLS", b"JPG "):
                            stream.seek(data_start)
                            frame = stream.read(length)
                            return frame if frame[:2] == b"\xff\xd8" else None
                        if compression in (b"\x00\x00\x00\x00", b"RGB ") and video_format:
                            width, height, bitcount, _c = video_format
                            stream.seek(data_start)
                            raw = stream.read(length)
                            return _avi_raw_frame_png(raw, width, height, bitcount)
                        return None
    except (OSError, ValueError, struct.error):
        return None
    return None


def _avi_raw_frame_png(raw: bytes, width: int, height: int, bitcount: int) -> bytes | None:
    if width <= 0 or height == 0 or bitcount not in (24, 32):
        return None
    top_down = height < 0
    rows = abs(height)
    bytes_per_pixel = bitcount // 8
    row_bytes = ((width * bitcount + 31) // 32) * 4
    if len(raw) < row_bytes * rows:
        return None
    mode = "RGBX" if bitcount == 32 else "RGB"
    image = Image.frombytes(mode, (width, rows), raw, "raw", mode, row_bytes)
    # AVI BI_RGB stores BGR(A) byte order; PIL's RGB raw decoder does not swap.
    blue, green, red = image.split()[:3]
    image = Image.merge("RGB", (red, green, blue))
    if not top_down:
        image = image.transpose(Image.Transpose.FLIP_TOP_BOTTOM)
    import io

    buffer = io.BytesIO()
    image.save(buffer, "PNG")
    return buffer.getvalue()


def extract_video_frame(path: Path, ffmpeg: str | None = None) -> bytes | None:
    """Best-effort representative frame for a video file, or None."""
    if ffmpeg:
        frame = _extract_frame_with_ffmpeg(ffmpeg, Path(path))
        if frame:
            return frame
    return extract_avi_frame(Path(path))


# -- Generated artwork ------------------------------------------------------------

_FONT_CANDIDATES_BOLD = (
    r"C:\Windows\Fonts\segoeui.ttf",
    r"C:\Windows\Fonts\arialbd.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
)
_FONT_CANDIDATES_REGULAR = (
    r"C:\Windows\Fonts\segoeuil.ttf",
    r"C:\Windows\Fonts\segoeui.ttf",
    r"C:\Windows\Fonts\arial.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
)


def _load_font(candidates, size: int):
    for candidate in candidates:
        try:
            return ImageFont.truetype(candidate, size=size)
        except (OSError, ValueError):
            continue
    try:
        return ImageFont.load_default(size=size)
    except TypeError:
        return ImageFont.load_default()


def _palette(seed_text: str):
    digest = hashlib.sha256(seed_text.encode("utf-8")).digest()
    hue = digest[0] / 255.0
    import colorsys

    top = colorsys.hsv_to_rgb(hue, 0.55, 0.42)
    bottom = colorsys.hsv_to_rgb((hue + 0.08) % 1.0, 0.65, 0.22)
    return tuple(int(c * 255) for c in top), tuple(int(c * 255) for c in bottom)


def _wrap(draw, text: str, font, max_width: int, max_lines: int = 4) -> list[str]:
    lines: list[str] = []
    for paragraph in text.splitlines() or [text]:
        words = paragraph.split()
        if not words:
            continue
        current = words[0]
        for word in words[1:]:
            trial = f"{current} {word}"
            if draw.textlength(trial, font=font) <= max_width:
                current = trial
            else:
                lines.append(current)
                current = word
                if len(lines) >= max_lines:
                    break
        if len(lines) < max_lines:
            lines.append(current)
        if len(lines) >= max_lines:
            break
    return lines[:max_lines]


def generate_media_artwork(
    path: Path, metadata: MediaMetadata | None = None, size: tuple[int, int] = (480, 480)
) -> bytes:
    """Render a deterministic labelled title card as PNG bytes. Never raises
    for ordinary inputs; callers still guard with their image validation."""
    import io

    path = Path(path)
    metadata = metadata or MediaMetadata()
    seed = "|".join([
        metadata.artist, metadata.album, metadata.title, path.stem.casefold(),
    ])
    top, bottom = _palette(seed)
    width, height = size
    # Draw the gradient tiny and upscale: a smooth result at a fraction of
    # the per-pixel Python loop cost (matters when generating many files).
    gradient_height = 48
    small = Image.new("RGB", (width, gradient_height), top)
    small_draw = ImageDraw.Draw(small)
    for y in range(gradient_height):
        ratio = y / max(1, gradient_height - 1)
        colour = tuple(int(top[i] + (bottom[i] - top[i]) * ratio) for i in range(3))
        small_draw.line([(0, y), (width, y)], fill=colour)
    image = small.resize(size, Image.Resampling.BICUBIC)
    draw = ImageDraw.Draw(image, "RGBA")
    # Decorative translucent circles derived from the same seed.
    digest = hashlib.sha256(seed.encode("utf-8")).digest()
    for i in range(5):
        cx = int(digest[i * 4] / 255 * width)
        cy = int(digest[i * 4 + 1] / 255 * height)
        radius = 40 + digest[i * 4 + 2] % 110
        draw.ellipse(
            [cx - radius, cy - radius, cx + radius, cy + radius],
            fill=(255, 255, 255, 14),
        )

    label = media_format_label(path).upper()
    kind = "VIDEO FRAME" if label == "VIDEO" else label
    title_text = metadata.title or path.stem.replace("_", " ").replace("-", " ").strip()
    artist_text = metadata.artist
    album_text = metadata.album

    margin = 44
    max_width = width - margin * 2
    draw.text((margin, height - 86), f"{kind}  •  {path.suffix.upper().lstrip('.')}",
              font=_load_font(_FONT_CANDIDATES_REGULAR, 22), fill=(255, 255, 255, 200))
    y = height - 150
    if album_text:
        draw.text((margin, y), album_text.upper(),
                  font=_load_font(_FONT_CANDIDATES_REGULAR, 24), fill=(255, 255, 255, 210))
        y -= 38
    title_font = _load_font(_FONT_CANDIDATES_BOLD, 52)
    title_lines = _wrap(draw, title_text, title_font, max_width, max_lines=3)
    title_height = 62 * len(title_lines)
    y -= title_height
    for line in title_lines:
        draw.text((margin, y), line, font=title_font, fill=(255, 255, 255, 255))
        y += 62
    if artist_text:
        draw.text((margin, y + 6), artist_text,
                  font=_load_font(_FONT_CANDIDATES_BOLD, 30), fill=(255, 255, 255, 225))

    buffer = io.BytesIO()
    image.save(buffer, "PNG")
    return buffer.getvalue()
