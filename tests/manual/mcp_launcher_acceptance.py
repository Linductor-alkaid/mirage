"""Linux launcher acceptance. Pass --tray to also run on private X11 and D-Bus."""
import contextlib
import ctypes
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
from http.client import HTTPConnection
from http.server import HTTPServer

from mcp_service_acceptance import fixtures, mcp, reviewed_deployment
from native_desktop_launch import AdoptedProcess, start_watcher
from unified_conversation_acceptance import Model, Wire, chat, stop, social_tools
from unified_desktop_acceptance import NAVIGATION_REPLY, result as tool_result


class Handler(mcp.Handler):
    def do_GET(self):
        if self.path != '/revoke':
            return super().do_GET()
        # Return only once the service has reacted, without a timing guess.
        with mcp.streams.pop('/watch') as listener:
            listener.sendall(b'data: {"jsonrpc":"2.0","method":"notifications/tools/list_changed"}\n\n')
            listener.settimeout(3)
            assert listener.recv(1) == b''
        self.respond(204)


def scenario(mode):
    return '/resume-eof' if mode == 'headless' else '/watch'


def workflow_catalog(wire):
    return {t['wire_name'] for t in wire.call('workflow.atom.catalog')['tools']}


def run_read_workflow(wire):
    names = workflow_catalog(wire)
    assert 'remote_read' in names and 'hidden' not in names, names
    definition = dict(schema_version=dict(major=1, minor=0), workflow_id='a' * 32,
                      name='Read signed status', summary='Read only', parameters=[],
                      steps=[dict(step_id='b' * 32, kind='tool_call', max_attempts=1,
                                  arguments=dict(tool='remote_read'))],
                      default_policy='strict', allowed_policies=['strict', 'dry_run'])
    published = wire.call('workflow.publish', definition=definition)
    started = wire.call('workflow.run', workflow_id=definition['workflow_id'],
                        digest=published['digest'], policy='strict')
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        for run in wire.call('workflow.runs')['runs']:
            if run['run_id'] == started['run_id'] and run['state'] in (
                    'completed', 'failed', 'waiting_agent', 'cancelled'):
                assert run['state'] == 'completed', run
                return
        time.sleep(.02)
    raise TimeoutError('MCP workflow did not settle')


def exercise(cli, root, endpoint, mode):
    # Own the daemon even after the CLI detaches, including failure paths.
    assert ctypes.CDLL(None).prctl(36, 1, 0, 0, 0) == 0
    children = []
    socket = str(root / 'runtime.sock')
    env = dict(os.environ, FIXTURE_TOKEN='synthetic')
    path = root / 'reviewed tools.json'
    local = endpoint == 'stdio'
    deployment = reviewed_deployment(root, 'stdio' if local else endpoint + scenario(mode))
    if mode != 'headless':
        deployment['workflow_read_tools'] = ['remote_read']
    executable = root / 'local MCP server'
    options = ['--mcp-config', path]
    if local:
        shutil.copyfile(fixtures / 'mcp_stdio_server.py', executable)
        executable.chmod(0o700)
        options.extend(['--mcp-executable', executable])
    key, signature = deployment['public_key'], deployment['signature']
    path.write_text(json.dumps(deployment))
    path.chmod(0o600)
    commands = {'service': ['service', 'start'], 'headless': ['start', '--no-shell', '--no-tray'],
                'tray': ['start', '--no-shell', '--shell', '/bin/false', '--tray',
                         cli.parent / 'tray/mirage-tray']}

    def launch(*options, code=0):
        result = subprocess.run([cli, *commands[mode], '--socket', socket, *options],
                                env=env, cwd=root, capture_output=True, timeout=15, text=True)
        assert result.returncode == code, result
        assert key not in result.stderr and signature not in result.stderr
        return result

    try:
        if mode == 'tray':
            start_watcher(env, children, root)
        launch('--mcp-config=', code=2)
        launch('--mcp-config', path, '--mcp-config', path, code=2)
        launch('--mcp-config', root / 'absent', code=1)
        if local:
            launch('--mcp-executable', executable, code=2)
            launch('--mcp-config', path, '--mcp-executable', 'relative', code=2)
            launch(*options, '--mcp-executable', executable, code=2)
            launch('--mcp-config', path, code=1)
            for change in [dict(endpoint='https://example.invalid'), dict(max_concurrent=2),
                           dict(signature='invalid'), dict(executable=str(executable))]:
                path.write_text(json.dumps(dict(deployment, **change)))
                launch(*options, code=1)
            path.write_text(json.dumps(deployment))
        with HTTPServer(('127.0.0.1', 0), Model) as model:
            model.timeout = .025
            settings = root / 'mirage' / 'service.json'
            settings.parent.mkdir(mode=0o700, exist_ok=True)
            settings.write_text(json.dumps(dict(schema=1, socket=socket, model=dict(enabled=True,
                credential_env='FIXTURE_TOKEN', dialect='openai.chat-completions.v1',
                display_name='fixture', endpoint=f'http://127.0.0.1:{model.server_port}',
                api_prefix='/v1', model='fixture', context_window_tokens=128000))))
            settings.chmod(0o600)
            started = launch(*options)
            child = AdoptedProcess(int(re.search(r'\(pid (\d+)\)', started.stdout)[1]))
            children.append(child)
            assert 'restarting' in launch(*options, code=1).stderr
            if mode != 'service':
                launch()
            wire = Wire(socket)
            with contextlib.closing(wire.sock):
                owner = None if mode == 'tray' else wire.call('session.open')['session_id']
                model.tool_sequence = [('remote_read', {})]
                if mode == 'tray':
                    model.tool_sequence += [('desktop_vision_content', {'action': 'navigation'}),
                                            ('desktop_window_list', {})]
                calls = chat(model, wire, owner, 'Read status', access='read_only',
                             expected_reply=NAVIGATION_REPLY if mode == 'tray' else 'answer')
                assert len(calls) == (4 if mode == 'tray' else 2)
                names = {tool['function']['name'] for tool in calls[0]['tools']}
                assert 'remote_read' in names and 'hidden' not in names
                if mode == 'tray':
                    assert 'desktop_window_list' in names, names
                    listing = tool_result(calls[-1], 'desktop_window_list')
                    assert listing['observation_scope'] and listing['environment_epoch'] > 0
                assert tool_result(calls[1], 'remote_read') == {'remote': True}
                if mode == 'headless':
                    assert 'remote_read' not in workflow_catalog(wire)
                else:
                    run_read_workflow(wire)
                if not local and scenario(mode) == '/watch':
                    with contextlib.closing(HTTPConnection(endpoint.removeprefix('http://'), timeout=5)) as control:
                        control.request('GET', '/revoke')
                        assert control.getresponse().status == 204
                    assert 'remote_read' not in workflow_catalog(wire)
                    after = chat(model, wire, owner, 'Check again', access='read_only')
                    names = {tool['function']['name'] for tool in after[0].get('tools', [])}
                    assert 'remote_read' not in names, names
                    if mode == 'tray':
                        assert 'desktop_window_list' in names, names
                chat_calls = chat(model, wire, owner, 'Hello', access='chat_only')
                assert chat_calls and all(social_tools(call, primary=owner is None) for call in chat_calls)
            assert str(executable) not in settings.read_text()
            assert 'mcp-config' not in settings.read_text() and signature not in settings.read_text()
    finally:
        stop(children)
    assert child.returncode == 0
    print(mode, 'MCP deployment passed')


if __name__ == '__main__':
    if sys.argv[1] == '--client':
        exercise(Path(sys.argv[2]), Path.home(), sys.argv[3], sys.argv[4])
    else:
        modes = ('tray',) if '--tray' in sys.argv else ('service', 'headless')
        with mcp.Server(('127.0.0.1', 0), Handler) as server:
            server.timeout = .05
            endpoint = 'stdio' if '--stdio' in sys.argv else f'http://127.0.0.1:{server.server_port}'
            for mode in modes:
                with tempfile.TemporaryDirectory() as tmp:
                    env = dict(PATH='/usr/bin:/bin', HOME=tmp, LANG='C.UTF-8', XDG_RUNTIME_DIR=tmp,
                               XDG_CONFIG_HOME=tmp, XDG_STATE_HOME=tmp, XDG_DATA_HOME=tmp,
                               XDG_CACHE_HOME=tmp, TMPDIR=tmp, XDG_DATA_DIRS=tmp)
                    command = [sys.executable, '-B', __file__, '--client',
                               Path(sys.argv[1]).resolve(strict=True), endpoint, mode]
                    if mode == 'tray':
                        env['XDG_SESSION_TYPE'] = 'x11'
                        env['GSETTINGS_SCHEMA_DIR'] = '/usr/share/glib-2.0/schemas'
                        env['GSETTINGS_BACKEND'] = 'memory'
                        command = ['dbus-run-session', '--', 'xvfb-run', '-a', *command]
                    with subprocess.Popen(command, env=env) as driver:
                        deadline = time.monotonic() + 45
                        while driver.poll() is None and time.monotonic() < deadline:
                            server.handle_request()
                        if driver.poll() is None:
                            driver.kill()
                        assert driver.wait() == 0 and not mcp.failures, mcp.requests
                    if endpoint == 'stdio':
                        assert not mcp.requests
                        continue
                    expected = ['initialize', 'notifications/initialized', 'tools/list', 'tools/list', 'tools/call']
                    if scenario(mode) == '/watch':
                        assert mcp.watches['/watch'] == 1 and not mcp.streams
                        expected.append('tools/call')  # One chat and one strict workflow.
                    else:
                        expected.append('resume')
                    assert mcp.requests[scenario(mode)] == expected + ['delete'], mcp.requests
