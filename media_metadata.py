"""Embedded-metadata and media-format helpers for the Other Media tab.

Pure stdlib (no new dependencies). Parsers are seek-based and bounded:
audio/video files are never read whole, tag/picture sizes are capped, and
`read_media_metadata` never raises -- unreadable or unsupported files simply
return empty metadata so a scan can continue with the next file.

Supported embedded art / text sources:
- MP3: ID3v2 (2.2/2.3/2.4) APIC pictures and TIT2/TPE1/TPE2/TALB text,
  plus ID3v1 title/artist/album trailers.
- FLAC: METADATA_BLOCK_PICTURE blocks and Vorbis comments.
- Ogg Vorbis/Opus: Vorbis comment header (incl. METADATA_BLOCK_PICTURE).
- MP4/M4A: `covr` artwork and nam/ART/aART/alb text atoms.
- WAV: RIFF `LIST` INFO chunks and embedded ID3v2 `ID3 ` chunks.

Files in DSSMM's other audio formats (.mod/.mid/.nsf/.vgm/...) and plain
video containers (.avi/.mpg/.agv/.gbv) carry no standard embedded artwork;
they rely on local-pack matching or a manually chosen image instead.
"""

from __future__ import annotations

import base64
import struct
from dataclasses import dataclass
from pathlib import Path

# DSSMM media/document formats per the DS Style User Guide, "Supported
# Files", plus the common containers requested for the Other Media tab
# (.mp3/.mp4/.avi/.mpg/.mpeg/.agv/.gbv and lossless/ogg audio).
MEDIA_AUDIO_EXTENSIONS = {
    ".wav", ".mp3", ".flac", ".ogg", ".oga", ".m4a", ".aac", ".opus", ".wma",
    ".mod", ".mid", ".midi", ".nsf", ".vgm", ".vga", ".vgl",
    ".k3m", ".sb", ".bgf", ".mda", ".cwz",
}
MEDIA_VIDEO_EXTENSIONS = {
    ".mp4", ".avi", ".mpg", ".mpeg", ".mov", ".mkv", ".webm", ".agv", ".gbv",
}
# NOTE: ".raw" is deliberately excluded too: besides being a DSSMM GBA image
# format it is the generic extension for raw ROM dumps, and game types take
# priority over media types in this app (see GAME_FILE_EXTENSIONS).
MEDIA_IMAGE_EXTENSIONS = {
    ".jpg", ".jpeg", ".bmp", ".pcx", ".lz", ".ap",
    ".png", ".gif", ".webp",
}
# NOTE: ".md" is deliberately NOT a media document extension here. On an SD
# card .md files are game files (Mega Drive/Genesis ROM dumps) in practice,
# even though DSSMM's viewer also accepts .md documents; the app's media
# scan excludes .md explicitly (see GAME_FILE_EXTENSIONS in the main app).
MEDIA_DOCUMENT_EXTENSIONS = {".txt", ".markdown"}
MEDIA_EXTENSIONS = (
    MEDIA_AUDIO_EXTENSIONS
    | MEDIA_VIDEO_EXTENSIONS
    | MEDIA_IMAGE_EXTENSIONS
    | MEDIA_DOCUMENT_EXTENSIONS
)

MAX_TAG_BYTES = 32 * 1024 * 1024
MAX_PICTURE_BYTES = 32 * 1024 * 1024
MAX_OGG_SCAN_BYTES = 8 * 1024 * 1024


@dataclass
class MediaMetadata:
    title: str = ""
    artist: str = ""
    album: str = ""
    album_artist: str = ""
    picture: bytes | None = None

    @property
    def has_text(self) -> bool:
        return bool(self.title or self.artist or self.album or self.album_artist)


def media_format_label(path: Path) -> str:
    suffix = path.suffix.casefold()
    if suffix in MEDIA_AUDIO_EXTENSIONS:
        return "Audio"
    if suffix in MEDIA_VIDEO_EXTENSIONS:
        return "Video"
    if suffix in MEDIA_IMAGE_EXTENSIONS:
        return "Image"
    if suffix in MEDIA_DOCUMENT_EXTENSIONS:
        return "Document"
    return "Media"


def is_media_path(path: Path) -> bool:
    return path.suffix.casefold() in MEDIA_EXTENSIONS


def media_match_candidates(path: Path, metadata: MediaMetadata) -> list[str]:
    """Local-pack lookup names for a media file, best first, de-duplicated."""
    candidates: list[str] = []

    def add(value: str) -> None:
        value = (value or "").strip()
        if value and value.casefold() not in {c.casefold() for c in candidates}:
            candidates.append(value)

    add(path.stem)
    artist = metadata.artist
    album_artist = metadata.album_artist or artist
    if artist and metadata.title:
        add(f"{artist} - {metadata.title}")
    add(metadata.title)
    add(metadata.album)
    if album_artist and metadata.album:
        add(f"{album_artist} - {metadata.album}")
    if artist and metadata.album and artist != album_artist:
        add(f"{artist} - {metadata.album}")
    add(path.parent.name)
    return candidates


# -- ID3v2 ---------------------------------------------------------------------

def _decode_id3_text(raw: bytes) -> str:
    if not raw:
        return ""
    encoding = raw[0]
    payload = raw[1:]
    try:
        if encoding == 0:
            text = payload.decode("latin-1")
        elif encoding == 1:
            text = payload.decode("utf-16")
        elif encoding == 2:
            text = payload.decode("utf-16-be")
        elif encoding == 3:
            text = payload.decode("utf-8")
        else:
            text = payload.decode("utf-8", errors="replace")
    except (UnicodeDecodeError, ValueError):
        text = payload.decode("utf-8", errors="replace")
    # Multi-value separators are NULs; the display/lookup name is the first.
    return text.split("\x00")[0].strip()


def _id3_apic_picture(frame: bytes, major: int) -> tuple[int, bytes] | None:
    if not frame:
        return None
    encoding = frame[0]
    rest = frame[1:]
    if major == 2:
        # v2.2 PIC: 3-byte image format (e.g. "PNG"), 1-byte picture type,
        # then description, then data.
        if len(rest) < 5:
            return None
        picture_type = rest[3]
        terminator = b"\x00" if encoding in (0, 3) else b"\x00\x00"
        end = rest.find(terminator, 4)
        if end < 0:
            return None
        data = rest[end + len(terminator):]
    else:
        nul = rest.find(b"\x00")
        if nul < 0 or nul + 1 >= len(rest):
            return None
        picture_type = rest[nul + 1]
        desc_start = nul + 2
        if encoding in (1, 2):
            end = rest.find(b"\x00\x00", desc_start)
            if end < 0:
                return None
            data = rest[end + 2:]
        else:
            end = rest.find(b"\x00", desc_start)
            if end < 0:
                return None
            data = rest[end + 1:]
    if not data or len(data) > MAX_PICTURE_BYTES:
        return None
    return picture_type, data


def _parse_id3(stream, metadata: MediaMetadata | None = None) -> MediaMetadata | None:
    """Parse an ID3v2 tag at the stream's current position (must be at 0)."""
    header = stream.read(10)
    if len(header) < 10 or header[:3] != b"ID3":
        return None
    major = header[3]
    flags = header[5]
    size_bytes = header[6:10]
    if any(b & 0x80 for b in size_bytes):
        return None
    tag_size = (size_bytes[0] << 21) | (size_bytes[1] << 14) | (size_bytes[2] << 7) | size_bytes[3]
    tag = stream.read(min(tag_size, MAX_TAG_BYTES))
    result = metadata or MediaMetadata()
    pictures: list[tuple[int, bytes]] = []
    offset = 0
    # Extended header (flag 0x40): v2.3 uses a plain u32 size that excludes
    # its own 4 bytes; v2.4 uses a syncsafe size covering itself. Best effort:
    # on any inconsistency the frame scan below simply finds nothing sane.
    if flags & 0x40 and len(tag) >= 4:
        if major == 4:
            ext = tag[:4]
            if not any(b & 0x80 for b in ext):
                offset = ((ext[0] << 21) | (ext[1] << 14) | (ext[2] << 7) | ext[3])
        elif major == 3:
            offset = struct.unpack(">I", tag[:4])[0] + 4
        offset = max(0, min(offset, len(tag)))
    text_frames = {
        2: {"TT2": "title", "TP1": "artist", "TP2": "album_artist", "TAL": "album"},
        3: {"TIT2": "title", "TPE1": "artist", "TPE2": "album_artist", "TALB": "album"},
        4: {"TIT2": "title", "TPE1": "artist", "TPE2": "album_artist", "TALB": "album"},
    }.get(major)
    if not text_frames:
        return result
    while offset < len(tag):
        if major == 2:
            if offset + 4 > len(tag):
                break
            frame_id = tag[offset:offset + 3].decode("latin-1", errors="ignore")
            frame_size = int.from_bytes(tag[offset + 3:offset + 6], "big")
            frame_header = 6
        else:
            if offset + 10 > len(tag):
                break
            frame_id = tag[offset:offset + 4].decode("latin-1", errors="ignore")
            raw_size = tag[offset + 4:offset + 8]
            if major == 4:
                if any(b & 0x80 for b in raw_size):
                    break
                frame_size = (raw_size[0] << 21) | (raw_size[1] << 14) | (raw_size[2] << 7) | raw_size[3]
            else:
                frame_size = struct.unpack(">I", raw_size)[0]
            frame_header = 10
        if frame_size < 0 or offset + frame_header + frame_size > len(tag):
            break
        frame = tag[offset + frame_header:offset + frame_header + frame_size]
        if frame_id in ("APIC", "PIC"):
            parsed = _id3_apic_picture(frame, major)
            if parsed:
                pictures.append(parsed)
        elif frame_id in text_frames:
            field = text_frames[frame_id]
            if not getattr(result, field):
                setattr(result, field, _decode_id3_text(frame))
        if frame_size == 0:
            break
        offset += frame_header + frame_size
    if pictures and result.picture is None:
        front = [data for ptype, data in pictures if ptype == 3]
        result.picture = front[0] if front else pictures[0][1]
    return result


def _parse_id3v1(stream, metadata: MediaMetadata) -> MediaMetadata:
    try:
        stream.seek(0, 2)
        end = stream.tell()
        if end < 128:
            return metadata
        stream.seek(end - 128)
        trailer = stream.read(128)
    except (OSError, ValueError):
        return metadata
    if len(trailer) < 128 or trailer[:3] != b"TAG":
        return metadata

    def field(raw: bytes) -> str:
        return raw.decode("latin-1", errors="replace").strip(" \x00")

    if not metadata.title:
        metadata.title = field(trailer[3:33])
    if not metadata.artist:
        metadata.artist = field(trailer[33:63])
    if not metadata.album:
        metadata.album = field(trailer[63:93])
    return metadata


# -- FLAC / Vorbis comments ------------------------------------------------------

def _read_flac_picture(stream) -> bytes | None:
    def u32() -> int:
        raw = stream.read(4)
        if len(raw) < 4:
            raise ValueError("truncated FLAC picture")
        return struct.unpack(">I", raw)[0]

    def take(count: int) -> bytes:
        if count < 0 or count > MAX_PICTURE_BYTES:
            raise ValueError("oversized FLAC picture field")
        data = stream.read(count)
        if len(data) < count:
            raise ValueError("truncated FLAC picture")
        return data

    u32()  # picture type
    take(u32())  # mime type
    take(u32())  # description
    for _ in range(4):
        u32()  # width, height, depth, colours
    return take(u32())


def _apply_vorbis_comments(entries, metadata: MediaMetadata) -> None:
    for key, value in entries:
        upper = key.upper()
        if upper == "TITLE" and not metadata.title:
            metadata.title = value
        elif upper == "ARTIST" and not metadata.artist:
            metadata.artist = value
        elif upper == "ALBUMARTIST" and not metadata.album_artist:
            metadata.album_artist = value
        elif upper == "ALBUM" and not metadata.album:
            metadata.album = value
        elif upper == "METADATA_BLOCK_PICTURE" and metadata.picture is None:
            try:
                decoded = base64.b64decode(value, validate=False)
                metadata.picture = _read_flac_picture(_BytesReader(decoded))
            except Exception:
                pass


class _BytesReader:
    """Minimal seekable reader over a bytes buffer (FLAC picture blocks)."""

    def __init__(self, data: bytes):
        self._data = data
        self._pos = 0

    def read(self, count=-1):
        if count is None or count < 0:
            count = len(self._data) - self._pos
        chunk = self._data[self._pos:self._pos + count]
        self._pos += len(chunk)
        return chunk


def _parse_vorbis_comment_packet(packet: bytes, metadata: MediaMetadata) -> bool:
    if not packet.startswith(b"\x03vorbis"):
        return False
    pos = 7

    def u32le() -> int:
        nonlocal pos
        if pos + 4 > len(packet):
            raise ValueError("truncated vorbis comment")
        value = struct.unpack_from("<I", packet, pos)[0]
        pos += 4
        return value

    def take(count: int) -> bytes:
        nonlocal pos
        if count < 0 or pos + count > len(packet):
            raise ValueError("truncated vorbis comment")
        chunk = packet[pos:pos + count]
        pos += count
        return chunk

    take(u32le())  # vendor
    count = u32le()
    entries = []
    for _ in range(min(count, 512)):
        raw = take(u32le()).decode("utf-8", errors="replace")
        if "=" in raw:
            key, value = raw.split("=", 1)
            entries.append((key.strip(), value.strip()))
    _apply_vorbis_comments(entries, metadata)
    return True


def _parse_flac(stream, metadata: MediaMetadata) -> MediaMetadata:
    if stream.read(4) != b"fLaC":
        return metadata
    while True:
        header = stream.read(4)
        if len(header) < 4:
            break
        last = header[0] & 0x80
        block_type = header[0] & 0x7F
        length = int.from_bytes(header[1:4], "big")
        if length > MAX_TAG_BYTES:
            break
        if block_type == 6:
            try:
                if metadata.picture is None:
                    metadata.picture = _read_flac_picture(stream)
                else:
                    stream.seek(length, 1)
            except ValueError:
                break
        elif block_type == 4:
            _parse_vorbis_comment_packet(stream.read(length), metadata)
        else:
            stream.seek(length, 1)
        if last:
            break
    return metadata


def _parse_ogg(stream, metadata: MediaMetadata) -> MediaMetadata:
    packet = bytearray()
    scanned = 0
    pages = 0
    while scanned < MAX_OGG_SCAN_BYTES and pages < 512:
        header = stream.read(27)
        if len(header) < 27 or header[:4] != b"OggS":
            break
        pages += 1
        segment_count = header[26]
        segments = stream.read(segment_count)
        if len(segments) < segment_count:
            break
        body_size = sum(segments)
        scanned += 27 + segment_count + body_size
        body = stream.read(body_size)
        if len(body) < body_size:
            break
        pos = 0
        for segment_len in segments:
            packet.extend(body[pos:pos + segment_len])
            pos += segment_len
            if len(packet) > MAX_OGG_SCAN_BYTES:
                return metadata
            if segment_len < 255:
                if _parse_vorbis_comment_packet(bytes(packet), metadata):
                    return metadata
                packet.clear()
    return metadata


# -- MP4 / M4A -------------------------------------------------------------------

def _iter_atoms(stream, start: int, end: int):
    pos = start
    while pos + 8 <= end:
        stream.seek(pos)
        header = stream.read(8)
        if len(header) < 8:
            break
        size = struct.unpack(">I", header[:4])[0]
        atom_type = header[4:8]
        header_len = 8
        if size == 1:
            wide = stream.read(8)
            if len(wide) < 8:
                break
            size = struct.unpack(">Q", wide)[0]
            header_len = 16
        elif size == 0:
            size = end - pos
        if size < header_len or pos + size > end + header_len:
            break
        yield atom_type, pos + header_len, pos + size
        pos += size


def _find_atom(stream, start: int, end: int, wanted: bytes):
    for atom_type, payload_start, payload_end in _iter_atoms(stream, start, end):
        if atom_type == wanted:
            return payload_start, payload_end
    return None


def _parse_mp4(stream, metadata: MediaMetadata) -> MediaMetadata:
    stream.seek(0, 2)
    file_end = stream.tell()
    stream.seek(0)
    moov = _find_atom(stream, 0, file_end, b"moov")
    if not moov:
        return metadata
    udta = _find_atom(stream, moov[0], moov[1], b"udta")
    if not udta:
        return metadata
    meta = _find_atom(stream, udta[0], udta[1], b"meta")
    if not meta:
        return metadata
    ilst_start = meta[0] + 4  # meta carries 4 version/flag bytes first
    ilst = _find_atom(stream, ilst_start, meta[1], b"ilst")
    if not ilst:
        return metadata
    text_fields = {
        b"\xa9nam": "title", b"\xa9ART": "artist",
        b"aART": "album_artist", b"\xa9alb": "album",
    }
    for item_type, item_start, item_end in _iter_atoms(stream, ilst[0], ilst[1]):
        data_atom = _find_atom(stream, item_start, item_end, b"data")
        if not data_atom:
            continue
        payload_start, payload_end = data_atom
        if payload_end - payload_start < 8:
            continue
        stream.seek(payload_start)
        stream.read(8)  # data type flags + locale
        length = payload_end - payload_start - 8
        if item_type == b"covr":
            if metadata.picture is None and 0 < length <= MAX_PICTURE_BYTES:
                metadata.picture = stream.read(length) or None
        elif item_type in text_fields:
            field = text_fields[item_type]
            if not getattr(metadata, field) and 0 < length <= 65536:
                raw = stream.read(length)
                setattr(metadata, field, raw.decode("utf-8", errors="replace").strip(" \x00"))
    return metadata


# -- WAV ---------------------------------------------------------------------------

def _parse_wav(stream, metadata: MediaMetadata) -> MediaMetadata:
    riff = stream.read(12)
    if len(riff) < 12 or riff[:4] != b"RIFF" or riff[8:12] != b"WAVE":
        return metadata
    stream.seek(0, 2)
    file_end = stream.tell()
    pos = 12
    while pos + 8 <= file_end:
        stream.seek(pos)
        header = stream.read(8)
        if len(header) < 8:
            break
        chunk_id = header[:4]
        chunk_size = struct.unpack("<I", header[4:8])[0]
        data_start = pos + 8
        data_end = min(data_start + chunk_size, file_end)
        if chunk_id == b"LIST" and data_end - data_start >= 4:
            stream.seek(data_start)
            list_type = stream.read(4)
            if list_type == b"INFO":
                sub = data_start + 4
                fields = {b"INAM": "title", b"IART": "artist", b"IPRD": "album", b"ICRD": None}
                while sub + 8 <= data_end:
                    stream.seek(sub)
                    sub_header = stream.read(8)
                    if len(sub_header) < 8:
                        break
                    sub_id = sub_header[:4]
                    sub_size = struct.unpack("<I", sub_header[4:8])[0]
                    sub_start = sub + 8
                    field = fields.get(sub_id)
                    if field and not getattr(metadata, field):
                        stream.seek(sub_start)
                        raw = stream.read(min(sub_size, 65536))
                        setattr(metadata, field, raw.decode("utf-8", errors="replace").strip(" \x00"))
                    sub = sub_start + sub_size + (sub_size & 1)
        elif chunk_id == b"ID3 " and metadata.picture is None and 0 < data_end - data_start <= MAX_TAG_BYTES:
            stream.seek(data_start)
            _parse_id3(stream, metadata)
        pos = data_end + (chunk_size & 1)
    return metadata


# -- Dispatch ----------------------------------------------------------------------

def read_media_metadata(path: Path) -> MediaMetadata:
    """Read embedded text/artwork metadata from a media file. Never raises."""
    metadata = MediaMetadata()
    try:
        with open(path, "rb") as stream:
            magic = stream.read(12)
            stream.seek(0)
            if magic.startswith(b"ID3"):
                parsed = _parse_id3(stream, metadata)
                if parsed is not None:
                    metadata = parsed
            elif magic.startswith(b"fLaC"):
                metadata = _parse_flac(stream, metadata)
            elif magic.startswith(b"OggS"):
                metadata = _parse_ogg(stream, metadata)
            elif len(magic) >= 12 and magic[:4] == b"RIFF" and magic[8:12] == b"WAVE":
                metadata = _parse_wav(stream, metadata)
            elif len(magic) >= 8 and magic[4:8] == b"ftyp":
                metadata = _parse_mp4(stream, metadata)
            if path.suffix.casefold() == ".mp3":
                metadata = _parse_id3v1(stream, metadata)
            elif magic.startswith(b"NESM"):
                # NSF header: name/artist are fixed 32-byte fields.
                stream.seek(0x0E)
                raw_name = stream.read(32)
                raw_artist = stream.read(32)
                metadata.title = raw_name.decode("latin-1", errors="replace").strip(" \x00")
                metadata.artist = raw_artist.decode("latin-1", errors="replace").strip(" \x00")
            elif path.suffix.casefold() == ".mod":
                # ProTracker MOD: 20-byte title, format signature at 1080.
                stream.seek(0)
                raw_title = stream.read(20)
                stream.seek(1080)
                signature = stream.read(4)
                if signature in (b"M.K.", b"M!K!", b"FLT4", b"4CHN", b"6CHN", b"8CHN"):
                    metadata.title = raw_title.decode("latin-1", errors="replace").strip(" \x00")
    except (OSError, ValueError, struct.error):
        return MediaMetadata()
    if metadata.picture is not None and len(metadata.picture) < 8:
        metadata.picture = None
    return metadata


def extract_embedded_picture(path: Path) -> bytes | None:
    """Return the first embedded cover picture's bytes, or None."""
    return read_media_metadata(path).picture
