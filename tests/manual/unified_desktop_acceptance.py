"""Run with a Linux mirage-tray binary, Openbox, Xvfb, xprop, xmessage and D-Bus.

The outer driver creates a private X server and bus before starting the real
tray, a synthetic window and a loopback model. No user desktop is inherited.
"""
import json
import os
import re
import subprocess
import sys
import tempfile
import time
from http.server import HTTPServer
from pathlib import Path

from native_desktop_launch import start_watcher
from unified_conversation_acceptance import SOCIAL_TOOLS, Model, chat, service, stop


TITLE = 'm40-proof-window'
NAVIGATION_REPLY = '已按仅导航/交互范围收口；这不证明观看或理解内容。模型说明：\n\nanswer'


def wait_window(property_name, children, previous=None):
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        assert all(child.poll() is None for child in children), 'desktop fixture exited'
        output = subprocess.check_output(['xprop', '-root', property_name], text=True, timeout=2)
        match = re.search(r'window id # (0x[0-9a-fA-F]+)', output)
        if match:
            window = str(int(match[1], 16))
            if window != '0' and window != previous:
                return window
        time.sleep(.05)
    raise TimeoutError(property_name)


def result(request, name):
    message = next(m for m in reversed(request['messages']) if m.get('tool_call_id') == 'call_' + name)
    payload = json.loads(message['content'])
    assert payload['status'] == 'ok'
    return payload['result']


def check_access(server, wire, window_id):
    session = wire.call('session.open')['session_id']
    scopes = set()
    observations = {'desktop_vision_content', 'desktop_window_list', 'desktop_window_front'}
    for access in ('default', 'read_only', 'chat_only'):
        expected = 'answer'
        if access != 'chat_only':
            server.tool_sequence = [('desktop_vision_content', {'action': 'navigation'}),
                                    ('desktop_window_list', {}), ('desktop_window_front', {})]
            expected = NAVIGATION_REPLY
        calls = chat(server, wire, session, 'List the windows', access=access, expected_reply=expected)
        assert len(calls) == (1 if access == 'chat_only' else 4)
        for request in calls:
            names = {tool['function']['name'] for tool in request.get('tools', [])}
            assert SOCIAL_TOOLS <= names and 'decide_follow_up' not in names, names
            names -= SOCIAL_TOOLS
            if access == 'chat_only':
                assert not names, names
                continue
            assert observations <= names
            if access == 'read_only':
                assert names <= observations | {'desktop_application_list', 'desktop_input_state',
                                                'desktop_accessibility_semantic_snapshot'}
            else:
                assert {'desktop_window_activate', 'desktop_input_click'} <= names
        if access != 'chat_only':
            listing = result(calls[2], 'desktop_window_list')
            front = result(calls[3], 'desktop_window_front')
            assert listing['windows'] == [dict(id=window_id, title=TITLE, focused=True)]
            assert front['found'] and front['id'] == window_id and front['title'] == TITLE
            assert listing['environment_epoch'] == front['environment_epoch'] > 0
            for observation in (listing, front):
                scope = observation['observation_scope']
                assert scope and scope not in scopes
                scopes.add(scope)
        print(access, 'desktop tool access passed')

    return session


def check_activation(server, wire, session, children, window_id):
    # Move focus away so a no-op activation cannot satisfy the postcondition.
    children.append(subprocess.Popen(['xmessage', '-title', 'control', '-timeout', '90', 'other']))
    wait_window('_NET_ACTIVE_WINDOW', children, previous=window_id)

    def activate(request):
        listing = result(request, 'desktop_window_list')
        target = next(w for w in listing['windows'] if w['title'] == TITLE)
        assert not target['focused'] and target['id'] == window_id
        return dict(window_id=target['id'], observation_scope=listing['observation_scope'],
                    environment_epoch=listing['environment_epoch'], verify_kind='window_focused')

    def verify(request):
        return dict(action_id=result(request, 'desktop_window_activate')['action_id'])

    server.tool_sequence = [('desktop_vision_content', {'action': 'navigation'}),
                            ('desktop_window_list', {}), ('desktop_window_activate', activate),
                            ('desktop_action_verify', verify), ('desktop_window_front', {})]
    calls = chat(server, wire, session, 'Activate the proof window', access='default',
                 expected_reply=NAVIGATION_REPLY)
    assert len(calls) == 6
    action = result(calls[3], 'desktop_window_activate')
    evidence = result(calls[4], 'desktop_action_verify')
    front = result(calls[5], 'desktop_window_front')
    assert action['action_id'] == evidence['action_id'] and evidence['verified']
    assert evidence['verify_kind'] == 'window_focused' and evidence['evidence_id']
    assert action['window_id'] == evidence['window_id'] == front['id'] == window_id
    assert front['found'] and front['title'] == TITLE
    assert wait_window('_NET_ACTIVE_WINDOW', children) == window_id
    print('Desktop activation passed')


def run():
    root = Path.home()
    children = []
    desktop = {k: os.environ[k] for k in ('DISPLAY', 'XAUTHORITY', 'DBUS_SESSION_BUS_ADDRESS',
                                          'XDG_SESSION_TYPE')}
    try:
        children.append(subprocess.Popen(['openbox'], env=dict(os.environ, XDG_DATA_DIRS='/usr/share')))
        wait_window('_NET_SUPPORTING_WM_CHECK', children)
        start_watcher(os.environ.copy(), children, root)
        children.append(subprocess.Popen(['xmessage', '-title', TITLE, '-timeout', '90', 'fixture']))
        window_id = wait_window('_NET_ACTIVE_WINDOW', children)
        with HTTPServer(('127.0.0.1', 0), Model) as server:
            server.timeout = .025
            with service(Path(sys.argv[1]), root, server, 128000, '--no-shell',
                         '--perception-period-ms', '0', desktop_env=desktop) as wire:
                session = check_access(server, wire, window_id)
                check_activation(server, wire, session, children, window_id)
    finally:
        stop(children)


if __name__ == '__main__':
    binary = Path(sys.argv[1]).resolve(strict=True)
    with tempfile.TemporaryDirectory() as tmp:
        env = dict(PATH=os.environ['PATH'], HOME=tmp, LANG='C.UTF-8', XDG_SESSION_TYPE='x11',
                   XDG_RUNTIME_DIR=tmp, XDG_DATA_DIRS=tmp, TMPDIR=tmp)
        subprocess.run(['dbus-run-session', '--', 'xvfb-run', '-a', sys.executable, '-B', '-c',
                        'import unified_desktop_acceptance as test\ntest.run()', binary],
                       cwd=Path(__file__).parent, env=env, check=True)
