#!/usr/bin/env python3
"""Compare Annex B parser lookahead with a synthetic quiet stream. Not a Cinemo benchmark."""
import ctypes as c
from ctypes.util import find_library
import re
import subprocess


START = rb"\x00\x00(?:\x00)?\x01"
PAD_BYTES = 8192


def filler(size):
    return b"\x00\x00\x00\x01\x0c" + b"\xff" * (size - 6) + b"\x80"


def fixture():
    stream = subprocess.check_output([
        "ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i", "testsrc2=size=128x72:rate=25",
        "-frames:v", "2", "-c:v", "libx264", "-threads", "1", "-tune", "zerolatency",
        "-x264-params", "aud=1", "-f", "h264", "pipe:1",
    ])
    nals = list(re.finditer(START + rb"(.)", stream, re.S))
    delimiters = [i for i, nal in enumerate(nals) if nal[1][0] & 31 == 9]
    if len(delimiters) != 2 or delimiters[0] != 0:
        raise RuntimeError("expected two encoded access units with delimiters")
    second = delimiters[1]
    return (stream[nals[1].start():nals[second].start()], stream[nals[second].start():],
            stream[nals[second].start():nals[second + 1].start()])


def parser_api():
    name = find_library("avcodec")
    if not name:
        raise RuntimeError("FFmpeg libavcodec is required for the host comparison")
    lib = c.CDLL(name)
    ptr, integer = c.c_void_p, c.c_int
    for symbol, result, args in (
        ("avcodec_find_decoder_by_name", ptr, [c.c_char_p]),
        ("avcodec_alloc_context3", ptr, [ptr]),
        ("avcodec_free_context", None, [c.POINTER(ptr)]),
        ("av_parser_init", ptr, [integer]),
        ("av_parser_close", None, [ptr]),
        ("av_parser_parse2", integer, [ptr, ptr, c.POINTER(ptr), c.POINTER(integer), ptr, integer,
                                      c.c_int64, c.c_int64, c.c_int64]),
    ):
        function = getattr(lib, symbol)
        function.restype = result
        function.argtypes = args
    return lib


def first_frame(lib, chunks):
    decoder = lib.avcodec_find_decoder_by_name(b"h264")
    context = c.c_void_p(lib.avcodec_alloc_context3(decoder))
    parser = lib.av_parser_init(27)  # AV_CODEC_ID_H264
    try:
        if not context or not parser or not decoder:
            raise RuntimeError("cannot initialize FFmpeg H.264 parser")
        for elapsed_ms, data in chunks:
            buffer = c.create_string_buffer(data, len(data) + 64)  # AV_INPUT_BUFFER_PADDING_SIZE
            result, size = c.c_void_p(), c.c_int()
            used = lib.av_parser_parse2(parser, context, c.byref(result), c.byref(size), buffer,
                                        len(data), -(1 << 63), -(1 << 63), -1)
            if used < 0:
                raise RuntimeError("FFmpeg parser rejected the fixture")
            if size.value:
                return elapsed_ms
            if used != len(data):
                raise RuntimeError("FFmpeg parser did not consume the fixture")
        return None
    finally:
        if parser:
            lib.av_parser_close(parser)
        lib.avcodec_free_context(c.byref(context))


def main():
    picture, next_picture, delimiter = fixture()
    if len(picture) > PAD_BYTES - 6:
        raise RuntimeError("fixture does not fit the fork's stock padding")
    # Avoid a redundant pad: fit the delimiter into the same first chunk.
    baseline = picture + filler(PAD_BYTES - len(picture))
    with_delimiter = picture + filler(PAD_BYTES - len(picture) - len(delimiter)) + delimiter
    burst = [(time_ms, filler(PAD_BYTES)) for time_ms in (30, 60, 90)]
    keepalive = [(time_ms, filler(PAD_BYTES)) for time_ms in (1000, 2000, 3000, 4000)]
    parsers = parser_api()
    for label, quiet in (
        ("baseline padded frame", [(0, baseline)]),
        ("trailing access-unit delimiter", [(0, with_delimiter)]),
        ("post-frame filler bursts", [(0, baseline), *burst]),
        ("idle filler keepalive", [(0, baseline), *keepalive]),
    ):
        first = first_frame(parsers, [*quiet, (5000, next_picture)])
        if first is None:
            raise RuntimeError("control picture did not flush the first access unit: " + label)
        print(f"{label}: first AU at input event {first} ms, "
              f"{sum(len(data) for _, data in quiet)} bytes before the control picture", flush=True)
    print("Input-event times are synthetic. Stock-player display, buffering and idle timeouts are not measured.")


if __name__ == "__main__":
    main()
