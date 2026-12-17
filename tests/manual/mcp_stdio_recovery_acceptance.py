"""Check the default inbox across Linux shutdown and a forced exit during stdio RPC."""
import ctypes
import json
import os
import shutil
import sys
import tempfile
import time
from http.server import HTTPServer
from pathlib import Path

from mcp_service_acceptance import check_inflight, fixtures, reviewed_deployment
from unified_conversation_acceptance import Model


def exercise(binary, root, model):
    # PR_SET_CHILD_SUBREAPER lets the test reap the orphan after SIGKILL of the host.
    assert ctypes.CDLL(None).prctl(36, 1, 0, 0, 0) == 0
    executable = root / 'blocked MCP server'
    shutil.copyfile(Path(__file__).with_name('mcp_blocked_stdio.py'), executable)
    executable.chmod(0o700)
    shutil.copyfile(fixtures / 'mcp_stdio_server.py', root / 'mcp_stdio_server.py')
    config = root / 'deployment.json'
    config.write_text(json.dumps(reviewed_deployment(root, 'stdio')))
    config.chmod(0o600)
    options = ('--mcp-config', config, '--mcp-executable', executable)
    marker = root / 'blocked'
    for crash in (False, True):
        check_inflight(binary, root, model, marker, options, crash, default_history=True)
        marker.unlink()
        calls = (root / 'calls').read_text().splitlines()
        assert len(calls) == (2 if crash else 1), calls
        pid = int(calls[-1])
        if not crash:
            try:
                os.waitpid(pid, os.WNOHANG)
            except ChildProcessError:
                continue  # The original owner reaped the process before exiting.
            raise AssertionError('normal shutdown did not reap the server')
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            child, status = os.waitpid(pid, os.WNOHANG)
            if child:
                assert os.waitstatus_to_exitcode(status) == 0, status
                break
            time.sleep(.01)
        else:
            raise TimeoutError('stdio fixture did not exit on EOF')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp, HTTPServer(('127.0.0.1', 0), Model) as model:
        model.timeout = .025
        exercise(Path(sys.argv[1]).resolve(strict=True), Path(tmp), model)
    print('Default inbox stdio recovery passed')
