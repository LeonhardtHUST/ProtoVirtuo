"""PNG structure and content checks for the repo-owned GUI interaction suite.

Standard library only. A screenshot is accepted as evidence when it is a
structurally complete PNG at the expected size *and* the decoded pixels are a
non-trivial frame (many distinct colours, not a mostly-black or blank image).
The decode is a normal PNG un-filter pass over the real pixels, not a file-size
heuristic: a truncated or all-one-colour output fails here.
"""

import hashlib
import struct
import zlib
from pathlib import Path

SIGNATURE = b"\x89PNG\r\n\x1a\n"


class PngError(RuntimeError):
    """The PNG is missing, malformed, or not a non-trivial rendered frame."""


def _iter_chunks(data):
    if not data.startswith(SIGNATURE):
        raise PngError("bad PNG signature")
    pos = len(SIGNATURE)
    while pos < len(data):
        if pos + 8 > len(data):
            raise PngError("truncated chunk header")
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        start = pos + 8
        end = start + length
        if end + 4 > len(data):
            raise PngError(f"truncated {kind!r} chunk")
        payload = data[start:end]
        crc = struct.unpack(">I", data[end:end + 4])[0]
        if zlib.crc32(kind + payload) & 0xFFFFFFFF != crc:
            raise PngError(f"bad CRC in {kind!r} chunk")
        yield kind, payload
        pos = end + 4


def _paeth(a, b, c):
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def _unfilter(raw, width, height, bytes_per_pixel):
    """Reverse the PNG scanline filters; returns width*height*bpp bytes."""
    stride = width * bytes_per_pixel
    if len(raw) != height * (stride + 1):
        raise PngError(
            f"decompressed size {len(raw)} does not match {height} rows of {stride} bytes")
    out = bytearray(stride * height)
    previous = bytearray(stride)
    pos = 0
    for row in range(height):
        filter_type = raw[pos]
        pos += 1
        line = bytearray(raw[pos:pos + stride])
        pos += stride
        if filter_type == 0:
            pass
        elif filter_type == 1:
            for i in range(bytes_per_pixel, stride):
                line[i] = (line[i] + line[i - bytes_per_pixel]) & 0xFF
        elif filter_type == 2:
            for i in range(stride):
                line[i] = (line[i] + previous[i]) & 0xFF
        elif filter_type == 3:
            for i in range(stride):
                left = line[i - bytes_per_pixel] if i >= bytes_per_pixel else 0
                line[i] = (line[i] + ((left + previous[i]) >> 1)) & 0xFF
        elif filter_type == 4:
            for i in range(stride):
                left = line[i - bytes_per_pixel] if i >= bytes_per_pixel else 0
                up = previous[i]
                up_left = previous[i - bytes_per_pixel] if i >= bytes_per_pixel else 0
                line[i] = (line[i] + _paeth(left, up, up_left)) & 0xFF
        else:
            raise PngError(f"unsupported scanline filter {filter_type}")
        out[row * stride:(row + 1) * stride] = line
        previous = line
    return out


def inspect(path, expected_width, expected_height, *,
            min_bytes=10000, min_colours=64, max_dark_fraction=0.95):
    """Validate structure/size and pixel variety. Returns a stats dict.

    Raises PngError with a precise reason on any failure.
    """
    path = Path(path)
    try:
        data = path.read_bytes()
    except FileNotFoundError:
        raise PngError(f"screenshot was not written: {path}")
    if len(data) < min_bytes:
        raise PngError(f"screenshot is only {len(data)} bytes (min {min_bytes})")

    header = None
    idat = []
    saw_end = False
    for kind, payload in _iter_chunks(data):
        if kind == b"IHDR":
            if header is not None:
                raise PngError("duplicate IHDR")
            header = payload
        elif kind == b"IDAT":
            idat.append(payload)
        elif kind == b"IEND":
            saw_end = True
        elif kind in (b"PLTE", b"tRNS", b"gAMA", b"pHYs", b"sRGB", b"iCCP", b"tEXt", b"zTXt", b"iTXt"):
            continue
    if header is None:
        raise PngError("missing IHDR")
    if not idat:
        raise PngError("missing IDAT")
    if not saw_end:
        raise PngError("missing IEND")

    width, height, depth, colour_type, compression, filtering, interlace = struct.unpack(
        ">IIBBBBB", header)
    if (width, height) != (expected_width, expected_height):
        raise PngError(f"unexpected size {width}x{height}, expected {expected_width}x{expected_height}")
    if depth != 8:
        raise PngError(f"unexpected bit depth {depth}")
    if colour_type not in (2, 6):
        raise PngError(f"unexpected colour type {colour_type} (expected RGB/RGBA)")
    if compression != 0 or filtering != 0:
        raise PngError("unsupported PNG compression/filter method")
    if interlace != 0:
        raise PngError("interlaced PNG is not expected from this capture path")

    bytes_per_pixel = 4 if colour_type == 6 else 3
    try:
        raw = zlib.decompress(b"".join(idat))
    except zlib.error as error:
        raise PngError(f"IDAT does not decompress: {error}")
    pixels = _unfilter(raw, width, height, bytes_per_pixel)

    # Sample the decoded frame on a fixed grid: distinct colours catch a blank
    # or debug-fallback frame, the dark fraction catches an unpainted window.
    total_pixels = width * height
    step = max(1, total_pixels // 20000)
    colours = set()
    dark = 0
    samples = 0
    for index in range(0, total_pixels, step):
        offset = index * bytes_per_pixel
        triad = pixels[offset], pixels[offset + 1], pixels[offset + 2]
        colours.add(triad)
        if triad[0] + triad[1] + triad[2] < 30:
            dark += 1
        samples += 1
    dark_fraction = dark / max(1, samples)
    if len(colours) < min_colours:
        raise PngError(f"only {len(colours)} distinct sampled colours (min {min_colours})")
    if dark_fraction >= max_dark_fraction:
        raise PngError(f"frame is {dark_fraction:.1%} dark (max {max_dark_fraction:.0%})")

    return {
        "path": str(path),
        "width": width,
        "height": height,
        "bytes": len(data),
        "colour_type": colour_type,
        "sampled_colours": len(colours),
        "dark_fraction": round(dark_fraction, 4),
        "sha256": hashlib.sha256(data).hexdigest(),
    }
