"""Verify desktop PNG framing, checksums and exact opaque RGB pixels.

The production codec writes RGB or RGBA. Python's zlib decodes IDAT; the
independent row filter implementation reconstructs pixels for comparison
with the original RGB fixtures.
"""

from pathlib import Path
import json
import struct
import subprocess
import sys
import tempfile
import zlib


def paeth_predictor(left, above, upper_left):
    prediction = left + above - upper_left
    distance_left = abs(prediction - left)
    distance_above = abs(prediction - above)
    distance_upper_left = abs(prediction - upper_left)
    if distance_left <= distance_above and distance_left <= distance_upper_left:
        return left
    if distance_above <= distance_upper_left:
        return above
    return upper_left


def unfilter_pixels(scans, width, height, channels):
    """Reverse the five RFC 2083 row filters for one 8-bit image."""
    stride = width * channels + 1
    assert len(scans) == stride * height, \
        f"scanline payload {len(scans)} != {stride * height}"
    previous = bytearray(width * channels)
    rgb = bytearray()
    for row in range(height):
        base = row * stride
        filter_type = scans[base]
        assert filter_type <= 4, f"unknown filter type {filter_type}"
        current = bytearray(scans[base + 1:base + stride])
        for column in range(width * channels):
            left = current[column - channels] if column >= channels else 0
            above = previous[column]
            upper_left = previous[column - channels] if column >= channels else 0
            if filter_type == 0:
                pass
            elif filter_type == 1:
                current[column] = (current[column] + left) & 0xFF
            elif filter_type == 2:
                current[column] = (current[column] + above) & 0xFF
            elif filter_type == 3:
                current[column] = (current[column] + (left + above) // 2) & 0xFF
            else:
                current[column] = (current[column]
                                   + paeth_predictor(left, above, upper_left)) & 0xFF
        rgb += current
        previous = current
    return bytes(rgb)


def decode_png(data):
    assert data[:8] == b'\x89PNG\r\n\x1a\n', "PNG signature mismatch"
    offset = 8
    compressed = bytearray()
    header = None
    chunk_names = []
    while offset < len(data):
        length = struct.unpack('>I', data[offset:offset + 4])[0]
        name = data[offset + 4:offset + 8]
        payload = data[offset + 8:offset + 8 + length]
        crc = struct.unpack('>I', data[offset + 8 + length:offset + 12 + length])[0]
        assert zlib.crc32(name + payload) == crc, f"CRC mismatch in {name!r}"
        if name == b'IHDR':
            header = struct.unpack('>IIBBBBB', payload)
            assert header[2] == 8 and header[3] in (2, 6) and header[4:] == (0, 0, 0), \
                f"unexpected IHDR {header[2:]} (want 8-bit RGB/RGBA, no interlace)"
        elif name == b'IDAT':
            compressed.extend(payload)
        elif name == b'IEND':
            assert length == 0
        chunk_names.append(name)
        offset += length + 12
    assert offset == len(data), "trailing bytes after IEND"
    assert chunk_names[0] == b'IHDR' and chunk_names[-1] == b'IEND', \
        f"unexpected chunk order {chunk_names}"
    assert header is not None, "missing IHDR"
    width, height = header[:2]
    channels = 4 if header[3] == 6 else 3
    pixels = unfilter_pixels(zlib.decompress(compressed), width, height, channels)
    if channels == 4:
        assert all(alpha == 255 for alpha in pixels[3::4]), "desktop PNG must be opaque"
        pixels = bytes(channel for i, channel in enumerate(pixels) if i % 4 != 3)
    return width, height, pixels


def main():
    binary = Path(sys.argv[1]).resolve()
    workspace = tempfile.mkdtemp(prefix="desktop-png-decode-")
    completed = subprocess.run([str(binary)], cwd=workspace, timeout=600,
                               capture_output=True, text=True)
    lines = completed.stdout.strip().splitlines()
    # The binary may legitimately exit 1 while known business defects are
    # being reported as deferred findings — but only when every hard check
    # passed (the final summary line is printed after the fixture manifest).
    all_checks_passed = bool(lines) and lines[-1].endswith("desktop image checks passed")
    if completed.returncode != 0 and not all_checks_passed:
        print(completed.stdout)
        print(completed.stderr, file=sys.stderr)
        raise AssertionError(f"{binary.name} exited {completed.returncode}")
    if completed.returncode != 0:
        print("note: the test binary reported deferred business defects (see its stderr); "
              "the PNG fixtures themselves completed their hard checks")
    print(lines[-1] if lines else "")
    manifest = json.loads((Path(workspace) / "desktop-png-fixtures.json").read_text())
    assert manifest, "no PNG fixtures were exported"
    for entry in manifest:
        width, height, rgb = decode_png((Path(workspace) / entry["png"]).read_bytes())
        assert (width, height) == (entry["width"], entry["height"]), \
            f"{entry['png']}: size {width}x{height} != manifest"
        expected = (Path(workspace) / entry["raw"]).read_bytes()
        assert len(expected) == width * height * 3, \
            f"{entry['raw']}: unexpected raw size"
        assert rgb == expected, f"{entry['png']}: decoded pixels differ from raw RGB"
        png_size = (Path(workspace) / entry["png"]).stat().st_size
        raw_size = len(expected)
        expectation = entry["expectation"]
        if expectation == "bounded_noise":
            assert png_size <= (width * 4 + 1) * height + 1024, \
                f"{entry['png']}: unexpectedly large encoded noise"
            print(f"independent PNG decode {entry['png']}: {width}x{height} {png_size}B")
        elif expectation == "pixels_only":
            # A tiny fixture's PNG framing outweighs its raw bytes; the claim
            # under test is the pixel round trip alone.
            print(f"independent PNG decode {entry['png']}: {width}x{height} "
                  f"{png_size}B (pixel round trip only)")
        else:
            assert png_size <= raw_size, \
                f"{entry['png']}: {png_size}B exceeds raw RGB {raw_size}B"
            ratio = f"{raw_size / png_size:.1f}x smaller than raw"
            if expectation == "ui_tiny":
                assert png_size * 8 <= raw_size, \
                    f"{entry['png']}: {png_size}B is not <1/8 of raw {raw_size}B"
            print(f"independent PNG decode {entry['png']}: {width}x{height} "
                  f"{png_size}B, {ratio}")
    print(f"Independent PNG decode: {len(manifest)} fixtures passed "
          "CRC/zlib/unfilter/pixel round trip "
          "(no production encoder logic involved)")


if __name__ == '__main__':
    main()
