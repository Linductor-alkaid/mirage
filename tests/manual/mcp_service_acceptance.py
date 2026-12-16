"""Exercise signed MCP grants over the real Linux service IPC in a private home."""
import base64
import json
import re
import subprocess
import sys
import tempfile
import time
from http.server import HTTPServer
from pathlib import Path

from unified_conversation_acceptance import Model, chat, latest, service, social_tools

fixtures = Path(__file__).resolve().parents[2] / 'third_party/mira/tests/m40'
sys.path.insert(0, str(fixtures))
import mcp_http_process_test as mcp


class Handler(mcp.Handler):
    def respond(self, status, data=b'', media='application/json', **headers):
        if self.path in ('/drift', '/alias', '/alias-workflow') and mcp.requests[self.path][-1] == 'tools/list':
            # Even a tool excluded from read_tools belongs to the signed listing.
            page = json.loads(data)
            tool = page['result']['tools'][0]
            if tool['name'] == 'hidden':
                if self.path == '/drift':
                    tool['description'] = 'Changed after approval'
                else:
                    tool['name'] = 'remote.read'
                data = json.dumps(page).encode()
        if self.path in ('/blocked', '/crash') and mcp.requests[self.path][-1] == 'tools/call':
            self.server.marker.touch()
            self.connection.settimeout(4)
            assert self.connection.recv(1) == b''
            if self.path == '/crash':
                # The fixture validates discovery order per connection. Keep both transcripts.
                mcp.requests['interrupted'] = mcp.requests.pop(self.path)
            return
        super().respond(status, data, media, **headers)


def sign_reviewed_listing(root, digest_tool, openssl, first='hidden'):
    tools = [dict(name=name, description='Read status', annotations=dict(readOnlyHint=True),
                  inputSchema=dict(type='object', additionalProperties=False))
             for name in (first, 'remote_read')]
    source = root / 'tools.json'
    # An ungranted member on the first page must also be safe to deploy.
    for name in ('wait', 'decide.follow-up', 'run_workflow', 'memory.start'):
        source.write_text(json.dumps([dict(tools[0], name=name), tools[1]]))
        rejected = subprocess.run([digest_tool, 'fixture.mcp', 'fixture', '1', '4096', source],
                                  capture_output=True, timeout=5)
        assert rejected.returncode == 1 and not rejected.stdout, rejected
    source.write_text(json.dumps(tools))
    digest = root / 'digest.bin'
    value = subprocess.check_output([digest_tool, 'fixture.mcp', 'fixture', '1', '4096', source],
                                    timeout=5, text=True)
    digest.write_bytes(bytes.fromhex(value))
    assert digest.stat().st_size == 32
    # The throwaway private key only travels over pipes, never in argv or on disk.
    key = subprocess.check_output([openssl, 'genpkey', '-algorithm', 'ED25519'], timeout=5)
    public = subprocess.check_output([openssl, 'pkey', '-pubout', '-outform', 'DER'],
                                     input=key, timeout=5)
    signature = subprocess.check_output([openssl, 'pkeyutl', '-sign', '-rawin', '-inkey',
                                         '/dev/stdin', '-in', digest], input=key, timeout=5)
    return base64.b64encode(public[-32:]).decode(), base64.b64encode(signature).decode()


def reviewed_deployment(root, endpoint, *signing_tools):
    if signing_tools:
        key, signature = sign_reviewed_listing(root, *signing_tools)
    else:
        key, signature = re.findall(r'"([A-Za-z0-9+/]+=+)"', (fixtures / 'signed_listing.hpp').read_text())
    return dict(schema=1, module='fixture.mcp', signer='fixture', public_key=key,
                  signature=signature, max_concurrent=1, max_result_bytes=4096,
                  sessions=['*'], read_tools=['remote_read'], endpoint=endpoint)


def exercise(binary, root, endpoint, marker, *signing_tools):
    path = root / 'mcp.json'
    config = reviewed_deployment(root, endpoint + '/managed', *signing_tools)
    key, signature = config['public_key'], config['signature']

    def write(**changes):
        path.write_text(json.dumps(dict(config, **changes)))
        path.chmod(0o600)

    def reject(reason, **changes):
        write(**changes)
        result = subprocess.run([binary, '--mcp-config', path, '--socket', root / 'invalid.sock',
                                 '--no-recovery'], env={'HOME': str(root), 'PATH': '/usr/bin:/bin'},
                                cwd=root, capture_output=True, timeout=10, text=True)
        assert result.returncode == 1 and reason in result.stderr, result
        assert changes.get('signature', signature) not in result.stderr
        assert changes.get('public_key', key) not in result.stderr

    reject('invalid MCP deployment', unexpected='forbidden')
    reject('invalid MCP deployment', sessions=[])
    reject('invalid MCP deployment', workflow_read_tools=[])
    reject('invalid MCP deployment', workflow_read_tools=['remote_read', 'remote_read'])
    reject('invalid MCP read grant', workflow_read_tools=['missing'], endpoint=endpoint + '/missing-workflow')
    reject('invalid MCP deployment', sessions=['*', 'ignored'])
    reject('invalid MCP deployment', endpoint='http://example.invalid/')
    reject('invalid MCP deployment', endpoint=endpoint + '/managed?token=private')
    reject('invalid MCP deployment', endpoint='https://user@example.invalid/')
    tampered = ('B' if signature[0] == 'A' else 'A') + signature[1:]
    reject('MCP manifest admission failed', signature=tampered, endpoint=endpoint + '/tamper')
    reject('MCP manifest admission failed', max_result_bytes=4097, endpoint=endpoint + '/budget')
    reject('MCP manifest admission failed', endpoint=endpoint + '/drift')
    reject('invalid MCP read grant', read_tools=['missing'], endpoint=endpoint + '/missing')
    with HTTPServer(('127.0.0.1', 0), Model) as model:
        model.timeout = .025
        if signing_tools:
            public, signed = sign_reviewed_listing(root, *signing_tools, first='remote.read')
            aliases = ['remote.read', 'remote_read']
            reject('invalid MCP read grant', public_key=public, signature=signed,
                   read_tools=aliases, endpoint=endpoint + '/alias')
            write(public_key=public, signature=signed, workflow_read_tools=aliases,
                  endpoint=endpoint + '/alias-workflow')
            with service(binary, root, model, 128000, '--mcp-config', path) as wire:
                atoms = {t['wire_name'] for t in wire.call('workflow.atom.catalog')['tools']}
                assert set(aliases) <= atoms, atoms
        with service(binary, root, model, 128000) as wire:
            owner = wire.call('session.open')['session_id']
            chat(model, wire, owner, 'Remember my session')
        write(sessions=[owner], workflow_read_tools=['hidden'])
        with service(binary, root, model, 128000, '--mcp-config', path) as wire:
            other = wire.call('session.open')['session_id']
            atoms = {t['wire_name'] for t in wire.call('workflow.atom.catalog')['tools']}
            assert 'hidden' in atoms and 'remote_read' not in atoms, atoms
            for session, access in [(other, 'default'), (owner, 'chat_only'), (owner, 'default'),
                                    (owner, 'read_only')]:
                if access == 'read_only':
                    model.tool_sequence = [('remote_read', {})]
                message_id = {'default': '1', 'chat_only': '2', 'read_only': '3'}[access] * 32
                calls = chat(model, wire, session, 'Read status', access=access, message_id=message_id)
                original = latest(wire, session)
                replay = wire.call('session.chat', session_id=session, text='Read status',
                                   access=access, message_id=message_id)
                assert replay['turn_id'] == original['turn_id'] and latest(wire, session) == original
                if session == other:
                    other_turn = original['turn_id']
                elif access == 'default':
                    assert original['turn_id'] != other_turn
                for call in calls:
                    names = {tool['function']['name'] for tool in call.get('tools', [])}
                    assert ('remote_read' in names) == (session == owner and access != 'chat_only'), names
                    assert 'hidden' not in names and signature not in json.dumps(call)
                if access == 'read_only':
                    record = wire.call('workflow.learning.experience', turn_id=original['turn_id'])['agent_experience']
                    assert record['turn_id'] == record['task_id'] == original['turn_id'] != message_id, record
                    assert record['outcome'] == 'completed' and record['tool_calls'] == 1, record
                    assert journal_source(root, owner, original['turn_id']) == record['settlement_event_id']
                    results = [m for m in calls[-1]['messages'] if m.get('tool_call_id') == 'call_remote_read']
                    assert len(calls) == 2 and len(results) == 1, results
                    assert json.loads(results[0]['content']) == {'status': 'ok', 'result': {'remote': True}}, results

        with service(binary, root, model, 128000) as wire:
            for sid in (owner, other):
                call, = chat(model, wire, sid, 'Read status', access='chat_only')
                note = 'Recorded tool calls: 1. Loop outcome: Answered.'
                messages = json.dumps(call['messages'])
                assert messages.count(note) == int(sid == owner), messages
                assert social_tools(call) and 'call_remote_read' not in messages
                assert record['settlement_event_id'] not in messages

        for crash, route in [(False, '/blocked'), (True, '/crash')]:
            write(endpoint=endpoint + route)
            check_inflight(binary, root, model, marker, ('--mcp-config', path), crash)
            marker.unlink()


def journal_source(root, session, turn):
    path = root / 'STATE_HOME' / 'mirage' / 'sessions' / (session + '.json')
    entries = json.loads(path.read_text())['sessions'][0]['chat_turns']
    record, = [entry for entry in entries if entry['turn_id'] == turn]
    settlement = record.get('settlement_event_id')
    if settlement:
        speaker = record['speaker_source']
        assert len(speaker['input_event_id']) == 32 and speaker['input_event_id'] != settlement
        assert len(speaker['binding']) == 64
    else:
        # An in-flight submission or an interrupted process cannot prove settlement.
        assert 'speaker_source' not in record
    return settlement


def check_retry(wire, receipt, submission, turn):
    assert wire.call('session.chat.receipt', **receipt)['turn_id'] == turn
    for change in (dict(text=submission['text'] + '!'), dict(access='default'),
                   dict(replace_turn_id=turn)):
        wire.call('session.chat', **dict(submission, **change), expected_error='invalid_argument')
    assert wire.call('session.chat', **submission)['turn_id'] == turn


def check_inflight(binary, root, model, marker, options, crash, *, default_history=False):
    model.requests = []
    model.tool_sequence = [('remote_read', {})]
    with service(binary, root, model, 128000, *options, crash=crash) as wire:
        sid = None if default_history else wire.call('session.open')['session_id']
        receipt = dict(message_id=('4' if crash else '5') * 32)
        if sid:
            receipt['session_id'] = sid
        submission = dict(**receipt, text='Interrupted status check', access='read_only')
        turn = wire.call('session.chat', **submission)['turn_id']
        deadline = time.monotonic() + 5
        while not marker.exists() and time.monotonic() < deadline:
            model.handle_request()
        pending = latest(wire, sid)
        assert marker.exists() and pending['status'] == 'pending' and pending['turn_id'] == turn
        history = sid or wire.call('session.chat.history', limit=1)['session_id']
        assert journal_source(root, history, turn) is None
        check_retry(wire, receipt, submission, turn)
        assert latest(wire, sid)['sequence'] == pending['sequence']
        # Leave while the fixture holds the call. Normal shutdown must cancel it.
    restart_options = options if crash or default_history else ()
    with service(binary, root, model, 128000, *restart_options) as wire:
        interrupted = latest(wire, sid)
        assert interrupted['turn_id'] == turn and interrupted['status'] == 'failed', interrupted
        assert interrupted['user_text'] == submission['text']
        source = journal_source(root, history, turn)
        if crash:
            assert source is None
            assert 'verify' in interrupted['error'] and not interrupted.get('parts'), interrupted
        else:
            record = wire.call('workflow.learning.experience', turn_id=turn)['agent_experience']
            assert record['outcome'] == 'cancelled', record
            assert source == record['settlement_event_id']
            assert record['turn_id'] == record['task_id'] == turn != receipt['message_id'], record
        check_retry(wire, receipt, submission, turn)
        assert latest(wire, sid) == interrupted and interrupted['sequence'] == pending['sequence']
        calls = chat(model, wire, sid, submission['text'], access='read_only')
        assert len(calls) == 1 and latest(wire, sid)['sequence'] > interrupted['sequence']
        history_messages = calls[0]['messages'][:-1]
        assert any(m['role'] == 'user' and submission['text'] in m['content'] and
                   'Verify external effects before retrying' in m['content']
                   for m in history_messages)
        assert not any(m.get('tool_call_id') == 'call_remote_read' for m in history_messages)
        evidence = json.dumps(history_messages)
        if crash or not record['tool_calls']:
            assert 'Recorded tool calls:' not in evidence
        else:
            assert f"Recorded tool calls: {record['tool_calls']}. Loop outcome: Cancelled." in evidence


if __name__ == '__main__':
    if sys.argv[1] == '--client':
        with tempfile.TemporaryDirectory() as tmp:
            exercise(Path(sys.argv[2]).resolve(strict=True), Path(tmp), sys.argv[3],
                     Path(sys.argv[4]), *sys.argv[5:])
    else:
        with mcp.Server(('127.0.0.1', 0), Handler) as server, tempfile.TemporaryDirectory() as tmp:
            server.marker = Path(tmp) / 'blocked'
            server.timeout = .05
            endpoint = f'http://127.0.0.1:{server.server_port}'
            command = [sys.executable, '-B', __file__, '--client', sys.argv[1], endpoint,
                       server.marker, *sys.argv[2:]]
            with subprocess.Popen(command) as child:
                deadline = time.monotonic() + 45
                while child.poll() is None and time.monotonic() < deadline:
                    server.handle_request()
                if child.poll() is None:
                    child.kill()
                assert child.wait() == 0 and not mcp.failures, mcp.requests
        discovery = ['initialize', 'notifications/initialized', 'tools/list', 'tools/list']
        extra = {path: discovery + ['delete'] for path in ('/alias', '/alias-workflow')} if sys.argv[2:] else {}
        assert mcp.requests == {**extra, '/managed': discovery + ['tools/call', 'delete'],
                                '/blocked': discovery + ['tools/call', 'delete'],
                                'interrupted': discovery + ['tools/call'], '/crash': discovery + ['delete'],
                                '/tamper': discovery + ['delete'], '/budget': discovery + ['delete'],
                                '/drift': discovery + ['delete'], '/missing': discovery + ['delete'],
                                '/missing-workflow': discovery + ['delete']}, mcp.requests
        print('Signed MCP service acceptance passed')
