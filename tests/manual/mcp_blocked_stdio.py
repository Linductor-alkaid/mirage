#!/usr/bin/python3
"""Serve Mira's signed fixture but withhold the tool response until stdin closes."""
import json
import os
import runpy
import signal
import sys
from pathlib import Path

root = Path(__file__).parent


def requests(stream):
    for line in stream:
        if json.loads(line)['method'] != 'tools/call':
            yield line
            continue
        # Bound the fixture even when the host under test exits unexpectedly.
        signal.alarm(10)
        with (root / 'calls').open('a') as transcript:
            print(os.getpid(), file=transcript)
        (root / 'blocked').touch()
        assert stream.readline() == ''
        return


sys.stdin = requests(sys.stdin)
runpy.run_path(str(root / 'mcp_stdio_server.py'))
