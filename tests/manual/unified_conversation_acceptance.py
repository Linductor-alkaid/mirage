"""Run with a Linux mirage-service binary. Uses private state and a loopback model."""
import contextlib
import json
import subprocess
import sys
import tempfile
import time
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

from native_conversation_acceptance import Wire, stop


class Model(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_POST(self):
        assert self.path == '/v1/chat/completions'
        body = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        self.server.requests.append(body)
        base = dict(id='fixture', model='fixture', created=123)
        reading = 'Next excerpt\n' in str(body['messages'][-1]['content'])
        message = dict(role='assistant', content='private notes' if reading else getattr(self.server, 'answer', 'answer'))
        finish = 'stop'
        if getattr(self.server, 'tool_sequence', None):
            name, arguments = self.server.tool_sequence.pop(0)
            if callable(arguments):
                arguments = arguments(body)
            call = dict(id='call_' + name, type='function', function=dict(
                name=name, arguments=json.dumps(arguments)))
            if body.get('stream'):
                call['index'] = 0
            message = dict(role='assistant', tool_calls=[call])
            finish = 'tool_calls'
        if body.get('stream'):
            def chunk(delta, reason):
                choice = dict(index=0, delta=delta, finish_reason=reason)
                event = dict(base, object='chat.completion.chunk', choices=[choice])
                return 'data: ' + json.dumps(event) + '\n\n'
            data = (chunk(message, None) + chunk({}, finish) + 'data: [DONE]\n\n').encode()
            media = 'text/event-stream'
        else:
            choice = dict(index=0, message=message, finish_reason=finish)
            data = json.dumps(dict(base, object='chat.completion', choices=[choice])).encode()
            media = 'application/json'
        if getattr(self.server, 'before_reply', None):
            self.server.before_reply(body)
        self.send_response(200)
        self.send_header('Content-Type', media)
        self.send_header('Content-Length', str(len(data)))
        self.end_headers()
        self.wfile.write(data)


@contextlib.contextmanager
def service(binary, root, server, window, *options, desktop_env=None, crash=False,
            startup_error=None, allow_exec=False):
    env = dict(HOME=str(root), PATH='/usr/bin:/bin', LANG='C.UTF-8', FIXTURE_TOKEN='synthetic')
    if desktop_env:
        env.update(desktop_env)
    for name in ('CONFIG_HOME', 'DATA_HOME', 'CACHE_HOME', 'STATE_HOME', 'RUNTIME_DIR'):
        path = root / name
        path.mkdir(mode=0o700, exist_ok=True)
        env['XDG_' + name] = str(path)
    endpoint = str(root / 'RUNTIME_DIR/service.sock')
    model = dict(enabled=True, credential_env='FIXTURE_TOKEN', dialect='openai.chat-completions.v1',
                 display_name='fixture', endpoint=f'http://127.0.0.1:{server.server_port}',
                 api_prefix='/v1', model='fixture', context_window_tokens=window)
    config = root / 'CONFIG_HOME/service.json'
    config.write_text(json.dumps(dict(schema=1, socket=endpoint, model=model)))
    config.chmod(0o600)
    process = subprocess.Popen([binary, '--config', config, '--socket', endpoint, '--state-dir',
                                root / 'STATE_HOME', '--no-recovery', '--confirm', 'deny',
                                '--perm', 'process.execute=allow' if allow_exec else 'process.execute=deny',
                                *options], cwd=root, env=env,
                               stderr=subprocess.PIPE if startup_error else None)
    if startup_error:
        with process:
            try:
                _, errors = process.communicate(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
                raise
            assert process.returncode == 1 and startup_error in errors.decode(), errors
        yield None
        return
    try:
        for _ in range(250):
            assert process.poll() is None
            try:
                wire = Wire(endpoint)
                break
            except OSError:
                time.sleep(.02)
        else:
            raise TimeoutError('service startup')
        with contextlib.closing(wire.sock):
            yield wire
            if crash:
                process.kill()
                assert process.wait(timeout=5) == -9
    finally:
        stop([process])
        if not crash:
            assert process.returncode == 0


def latest(wire, session):
    return wire.call('session.chat.history', limit=1, **(dict(session_id=session) if session else {}))['turns'][-1]


def chat(server, wire, session, text, *, expected_reply='answer', **fields):
    server.requests = []
    if session:
        fields['session_id'] = session
    turn = wire.call('session.chat', text=text, **fields)['turn_id']
    deadline = time.monotonic() + 30
    while time.monotonic() < deadline:
        server.handle_request()
        entry = latest(wire, session)
        if entry['turn_id'] == turn and entry['status'] != 'pending':
            assert entry['status'] == 'ok', entry.get('error')
            assert entry['user_text'] == text and entry['reply_text'] == expected_reply
            assert 'private notes' not in json.dumps(entry.get('parts', []))
            return server.requests
    raise TimeoutError('chat settlement')


def check_presented_tools(request):
    marker = 'Available tools for THIS turn (closed set):'
    names = {tool['function']['name'] for tool in request.get('tools', [])}
    prompt = json.dumps(request['messages'], ensure_ascii=False)
    if not names:
        assert marker not in prompt
        return
    assert marker in prompt
    shown, end, _ = prompt.split(marker, 1)[1].partition('. Never call a name absent')
    assert end and sorted(shown.split()) == sorted(names), (shown[:512], names)


def social_tools(request, primary=False):
    names = {tool['function']['name'] for tool in request.get('tools', [])}
    if primary:
        assert 'decide_follow_up' in names, names
        names.remove('decide_follow_up')
    return names == {'retain_social_preference', 'retain_social_relationship',
                     'recall_social_preference', 'recall_social_relationship',
                     'recall_social_neighbors', 'recall_shared_mentors'}


def check_follow_up(binary, root, server):
    import sqlite3
    state = root / 'STATE_HOME' / 'mirage'
    quote = 'I will remind you in two seconds.'
    args = dict(choice='accept', quote=quote, after_seconds=2, interval_seconds=0)
    submission = dict(message_id='f' * 32, text='Remind me', access='chat_only')

    # The running service holds an exclusive SQLite lease. Inspect only after close.
    def decisions():
        db, = state.glob('follow-ups-*/goals.db')
        with contextlib.closing(sqlite3.connect(db.as_uri() + '?mode=ro', uri=True)) as conn:
            return conn.execute('SELECT count(*) FROM delegation_decisions').fetchone()[0]

    with service(binary, root, server, 128000) as wire:
        assert not wire.call('session.chat.history')['turns']
    assert not list(state.glob('follow-ups-*'))
    with service(binary, root, server, 128000) as wire:
        def break_save(request):
            check_presented_tools(request)
            assert social_tools(request, primary=True), request.get('tools')
            (state / 'sessions').rename(state / 'held')
            (state / 'sessions').touch()
            return args
        server.answer = quote
        server.requests = []
        server.tool_sequence = [('decide_follow_up', break_save)]
        failed = wire.call('session.chat', text='Fail saving reply', access='chat_only')['turn_id']
        deadline = time.monotonic() + 10
        while latest(wire, None)['status'] == 'pending' and time.monotonic() < deadline:
            server.handle_request()
        entry = latest(wire, None)
        assert entry['turn_id'] == failed and entry['status'] == 'failed' and len(server.requests) == 2, entry
        (state / 'sessions').unlink()
        (state / 'held').rename(state / 'sessions')
    assert decisions() == 0
    with service(binary, root, server, 128000) as wire:
        server.tool_sequence = [('decide_follow_up', args)]
        calls = chat(server, wire, None, expected_reply=quote, **submission)
        assert len(calls) == 2
        recorded = latest(wire, None)
        initial = recorded['turn_id']
        assert recorded['parts'][0]['status'] == 'complete', recorded
    assert decisions() == 1
    with service(binary, root, server, 128000) as wire:
        assert wire.call('session.chat', **submission)['turn_id'] == initial
        server.requests = []
        server.answer = 'Time to rest'
        server.tool_sequence = [('deliver_follow_up', dict(message=server.answer))]
        # Admit another user turn before releasing the due task's final response.
        # Hold its model HTTP request until the assistant-only entry is visible.
        active = []
        def overlap(request):
            if len(server.requests) == 2:
                active.append(wire.call('session.chat', text='Still here?', access='chat_only')['turn_id'])
        server.before_reply = overlap
        deadline = time.monotonic() + 12
        while len(server.requests) < 2 and time.monotonic() < deadline:
            server.handle_request()
        server.before_reply = None
        assert len(server.requests) == 2 and len(active) == 1
        for request in server.requests:
            assert [tool['function']['name'] for tool in request['tools']] == ['deliver_follow_up']
        while latest(wire, None)['turn_id'] == active[0] and time.monotonic() < deadline:
            time.sleep(.025)
        delivered = latest(wire, None)
        assert delivered['turn_id'] != initial and delivered['user_text'] == ''
        assert delivered['reply_text'] == server.answer, delivered
        server.answer = 'I am here'
        while time.monotonic() < deadline:
            server.handle_request()
            foreground, last = wire.call('session.chat.history', limit=2)['turns']
            if foreground['status'] != 'pending':
                break
        assert foreground['turn_id'] == active[0] and foreground['status'] == 'ok', foreground
        assert foreground['reply_text'] == server.answer and last == delivered
        assert foreground['sequence'] + 1 == last['sequence'] and len(server.requests) == 3
    assert decisions() == 1
    with service(binary, root, server, 128000) as wire:
        restored = wire.call('session.chat.history', limit=2)
        assert restored['context_usage'] == foreground.pop('context_usage')
        assert restored['context_usage_sequence'] == foreground['sequence']
        assert restored['turns'] == [foreground, delivered], restored
        server.answer = 'answer'
        calls = chat(server, wire, None, 'What did you deliver?', access='chat_only')
        assert 'fulfilled' in json.dumps(calls[0]['messages'])
        other = wire.call('session.open')['session_id']
        calls = chat(server, wire, other, 'What did you deliver?', access='chat_only')
        assert quote not in json.dumps(calls) and social_tools(calls[0])
    print('Follow-up failed save, restart, replay, fulfillment and history isolation passed')


def check_social_memory(binary, root, server):
    quote = '请用中文回复'
    field = dict(field='preferred_reply_style')
    with service(binary, root, server, 128000) as wire:
        def retain(body):
            assert social_tools(body, primary=True)
            wire.call('memory.social.disable', confirm=True, expected_error='invalid_state')
            return dict(**field, quote=quote)
        server.tool_sequence = [('retain_social_preference', retain)]
        calls = chat(server, wire, None, quote, access='chat_only')
        assert len(calls) == 2 and 'selected_for_settlement' in json.dumps(calls[-1]['messages'])
    state = root / 'STATE_HOME' / 'mirage'
    path, = (state / 'sessions').glob('*.json')
    prior, = json.loads(path.read_text())['sessions'][0]['chat_turns']
    assert quote not in json.dumps(prior['event_trace'], ensure_ascii=False)
    assert prior['speaker_source']['input_event_id']
    profile = state / 'local-profile.v1'
    original = profile.read_text()

    def recall(wire, present):
        server.tool_sequence = [('recall_social_preference', field)]
        sid = wire.call('session.open')['session_id']
        calls = chat(server, wire, sid, '我的交流偏好是什么？', access='chat_only')
        assert len(calls) == 2 and quote not in json.dumps(calls[0], ensure_ascii=False)
        messages = json.dumps(calls[-1]['messages'], ensure_ascii=False)
        assert ('social-preference' in messages) == present, messages[-500:]
        assert ('中文' in messages) == present

    profile.write_text('2' * 32)
    with service(binary, root, server, 128000) as wire:
        server.tool_sequence = [('retain_social_preference', dict(**field, quote=quote))]
        chat(server, wire, wire.call('session.open')['session_id'], 'Hello', access='chat_only')
        recall(wire, False)
    profile.write_text(original)
    with service(binary, root, server, 128000) as wire:
        wire.call('memory.user.forget', operation_id='d' * 32, confirm=True)
        recall(wire, True)
        assert wire.call('memory.social.disable', confirm=True)['social_memory_disabled']
    with service(binary, root, server, 128000) as wire:
        assert wire.call('memory.social.disable', confirm=True)['social_memory_disabled']
        calls = chat(server, wire, wire.call('session.open')['session_id'], 'Hello', access='chat_only')
        check_presented_tools(calls[0])
        assert not calls[0].get('tools') and quote not in json.dumps(calls, ensure_ascii=False)
        assert latest(wire, None)['user_text'] == quote
    print('Social memory attribution, restart, isolation and erasure passed')


def check_output_scope(binary, root, server):
    workspace = root / 'workspace'
    workspace.mkdir()
    with service(binary, root, server, 128000, '--enable-exec', '--workspace', workspace,
                 '--read-root', workspace, '--perm', 'filesystem.read=allow', allow_exec=True) as wire:
        def invoke(session, name, arguments):
            server.tool_sequence = [(name, arguments)]
            calls = chat(server, wire, session, 'Check command output',
                         access='read_only' if name == 'read' else 'default')
            results = [m['content'] for m in calls[1]['messages'] if m.get('tool_call_id') == 'call_' + name]
            assert len(results) == 1, results
            return results[0]

        proof = 'M40-private-output'
        result = invoke(None, 'exec', dict(command='printf ' + proof))
        assert proof in result, result
        ref = json.loads(result)['result']['stdout_ref']
        other = wire.call('session.open')['session_id']
        foreign = invoke(other, 'read', dict(output_ref=ref))
        assert proof not in foreign and 'output_expired' in foreign, foreign
        assert proof in invoke(None, 'read', dict(output_ref=ref))
    print('Retained output history isolation passed')


def check_saved_tool_reply(binary, root, server, fixture=None):
    approved, pending = 'approved-juniper-801', 'unconfirmed-willow-802'
    forget = dict(operation_id='f' * 32, confirm=True)
    if fixture:
        with service(binary, root, server, 128000):
            pass
        state = root / 'STATE_HOME' / 'mirage'
        profile_id = (state / 'local-profile.v1').read_text()
        subprocess.run([fixture, '--seed', state, profile_id], check=True)
    workspace = root / 'workspace'
    workspace.mkdir()
    proof = 'read-before-crash'
    (workspace / 'note.txt').write_text(proof)
    marker = 'cedar-M40-784'
    filler = '附件内容' * 550
    text = f'Read the note. {filler} 星河计划的编号是 {marker}。{filler}'
    submission = dict(text=text, access='read_only', message_id='6' * 32)
    with service(binary, root, server, 128000, '--enable-basic-tools', '--workspace', workspace,
                 '--read-root', workspace, '--perm', 'filesystem.read=allow', crash=True) as wire:
        def read_while_active(body):
            if fixture:
                assert approved in json.dumps(body)
                wire.call('memory.user.forget', expected_error='invalid_state', **forget)
            return dict(path='note.txt')
        server.tool_sequence = [('read', read_while_active)]
        calls = chat(server, wire, None, **submission)
        assert len(calls) == 2 and proof in json.dumps(calls[-1]['messages'])
        if fixture:
            assert all(approved in json.dumps(call['messages']) for call in calls)
            assert pending not in json.dumps(calls)
    # The service has already been killed. Check durable evidence, then age
    # the record in the private fixture to exercise production time rendering.
    path, = (root / 'STATE_HOME' / 'mirage' / 'sessions').glob('*.json')
    saved = json.loads(path.read_text())
    prior, = saved['sessions'][0]['chat_turns']
    assert approved not in json.dumps(saved) and pending not in json.dumps(saved)
    source = prior['settlement_event_id']
    assert source and source == prior['event_trace']['settlement_event_id']
    speaker = prior['speaker_source']
    assert set(speaker) == {'input_event_id', 'binding'}
    assert len(speaker['input_event_id']) == 32 and speaker['input_event_id'] != source
    assert len(speaker['binding']) == 64
    assert all(value not in json.dumps(prior['event_trace']) for value in speaker.values())
    assert prior['recorded_at_ms'] > 0
    prior['recorded_at_ms'] = 1700000000000
    path.write_text(json.dumps(saved))
    with service(binary, root, server, 128000) as wire:
        entry = latest(wire, None)
        assert entry['status'] == 'ok' and entry['reply_text'] == 'answer', entry
        receipt = wire.call('session.chat.receipt', message_id=submission['message_id'])
        assert wire.call('session.chat', **submission)['turn_id'] == receipt['turn_id'] == entry['turn_id']
        assert latest(wire, None) == entry
        for session in (None, wire.call('session.open')['session_id']):
            calls = chat(server, wire, session, '星河计划的编号是什么？')
            assert len(calls) == 1 and social_tools(calls[0], primary=session is None)
            messages = json.dumps(calls[0]['messages'], ensure_ascii=False)
            if fixture:
                assert approved in messages and pending not in messages
            assert (marker in messages) == (session is None)
            assert messages.count('Recorded tool calls: 1. Loop outcome: Answered.') == int(session is None)
            assert messages.count('[2023-11-14 22:10]') == int(session is None)
            assert proof not in messages and filler not in messages and source not in messages
    restored = json.loads(path.read_text())['sessions'][0]['chat_turns'][0]
    assert restored['settlement_event_id'] == source and restored['recorded_at_ms'] == 1700000000000
    assert restored['speaker_source'] == speaker
    assert all(value not in json.dumps(server.requests) for value in speaker.values())
    if not fixture:
        # Keep the learning record, settlement, original text and profile identical.
        # Substituting only the input ID must suppress the tool projection.
        valid = path.read_text()
        changed = json.loads(valid)
        changed['sessions'][0]['chat_turns'][0]['speaker_source']['input_event_id'] = '2' * 32
        path.write_text(json.dumps(changed))
        with service(binary, root, server, 128000) as wire:
            messages = json.dumps(chat(server, wire, None, '星河计划的编号是什么？')[-1]['messages'])
            assert marker in messages and 'Recorded tool calls:' not in messages
        path.write_text(valid)
    profile = path.parents[1] / 'local-profile.v1'
    original = profile.read_text()
    assert len(original) == 32 and original not in json.dumps(server.requests)
    # Keep the same learning DB and authorized history, change only the profile.
    profile.write_text('1' * 32)
    with service(binary, root, server, 128000) as wire:
        wire.call('workflow.learning.experience', turn_id=prior['turn_id'], expected_error='not_found')
        messages = json.dumps(chat(server, wire, None, '星河计划的编号是什么？')[-1]['messages'])
        assert marker in messages and 'Recorded tool calls:' not in messages
        assert approved not in messages and pending not in messages
    profile.write_text('bad')
    with service(binary, root, server, 128000, startup_error='local profile unavailable'):
        pass
    assert profile.read_text() == 'bad'
    profile.write_text(original)
    with service(binary, root, server, 128000) as wire:
        record = wire.call('workflow.learning.experience', turn_id=prior['turn_id'])['agent_experience']
        assert record['tool_calls'] == 1 and original not in json.dumps(record)
        if fixture:
            calls = chat(server, wire, None, '星河计划的编号是什么？')
            assert len(calls) == 1 and social_tools(calls[0], primary=True)
            assert approved in json.dumps(calls) and pending not in json.dumps(calls)
    if fixture:
        subprocess.run([fixture, '--verify', state, profile_id], check=True)
        with service(binary, root, server, 128000, crash=True) as wire:
            receipt = wire.call('memory.user.forget', **forget)
            assert receipt['forgotten_user_memory'] == forget['operation_id'] and not receipt['replayed']
            assert approved not in json.dumps(receipt) and original not in json.dumps(receipt)
        with service(binary, root, server, 128000) as wire:
            messages = json.dumps(chat(server, wire, None, '星河计划的编号是什么？')[-1]['messages'])
            assert approved not in messages and pending not in messages
            assert marker in messages
            record = wire.call('workflow.learning.experience', turn_id=prior['turn_id'])['agent_experience']
            assert record['tool_calls'] == 1
            assert wire.call('memory.user.forget', **forget)['replayed']
        with service(binary, root, server, 128000, '--enable-basic-tools', '--workspace', workspace,
                     '--read-root', workspace, '--perm', 'filesystem.read=allow') as wire:
            server.tool_sequence = [('read', dict(path='note.txt'))]
            calls = chat(server, wire, None, 'Read the note again', access='read_only')
            assert len(calls) == 2 and proof in json.dumps(calls[-1]['messages'])
            assert approved not in json.dumps(calls) and pending not in json.dumps(calls)
        # Both rows must now be physically absent. Seed the same IDs as a new generation.
        subprocess.run([fixture, '--seed', state, profile_id], check=True)
        profile.write_text('1' * 32)
        with service(binary, root, server, 128000) as wire:
            wire.call('memory.user.forget', expected_error='unavailable', **forget)
        profile.write_text(original)
        with service(binary, root, server, 128000) as wire:
            assert wire.call('memory.user.forget', **forget)['replayed']
            calls = chat(server, wire, None, 'Check new memory')
            assert approved in json.dumps(calls) and pending not in json.dumps(calls)
    print('Tool reply survived abrupt exit, retry, scoped recall and local profile isolation')


def check_default_history(binary, root, server):
    with service(binary, root, server, 128000) as wire:
        chat(server, wire, None, 'Private legacy message')
        first = wire.call('session.chat.history')['session_id']
    # A previous release stored private histories without a default marker.
    path = root / 'STATE_HOME' / 'mirage' / 'sessions' / (first + '.json')
    saved = json.loads(path.read_text())
    assert saved['sessions'][0].pop('default_history') is True
    prior = saved['sessions'][0]['chat_turns'][0]
    prior['turn_id'] = 'ab' * 16  # Prior versions assigned an independent turn ID.
    path.write_text(json.dumps(saved))
    with service(binary, root, server, 128000) as wire:
        previous = dict(session_id=first, message_id=prior['submission']['message_id'])
        assert wire.call('session.chat.receipt', **previous)['turn_id'] == prior['turn_id']
        assert wire.call('session.chat', text=prior['user_text'], **previous)['turn_id'] == prior['turn_id']
        history = wire.call('session.chat.history')
        assert history['session_id'] != first and not history['turns']
        assert latest(wire, first)['user_text'] == 'Private legacy message'
        # Hold the model response until cancellation has actually settled.
        turn = wire.call('session.chat', text='Cancel this input')['turn_id']
        server.socket.settimeout(5)
        try:
            connection, _ = server.get_request()
        finally:
            server.socket.settimeout(None)
        with connection:
            assert wire.call('session.chat.cancel')['turn_id'] == turn
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                entry = latest(wire, None)
                if entry['status'] != 'pending':
                    break
                time.sleep(.025)
            assert entry['turn_id'] == turn and entry['status'] == 'failed', entry
        assert latest(wire, first)['status'] == 'ok'
    saved['sessions'][0]['default_history'] = True
    path.write_text(json.dumps(saved))
    with service(binary, root, server, 128000,
                 startup_error='start failed (unavailable): multiple default histories'):
        pass
    print('Legacy history isolation, in-flight cancellation and conflicting defaults passed')


def check_receipt_retention(binary, root, server, *, use_default=False):
    # Use the product retention policy and real persistence, without editing state files.
    turns = {}

    def receipt(wire, number, error=None):
        address = {} if use_default else {'session_id': sid}
        result = wire.call('session.chat.receipt', message_id=f'{number:032x}',
                           expected_error=error, **address)
        if error is None:
            assert result['turn_id'] == turns[number]

    with service(binary, root, server, 128000) as wire:
        sid = None if use_default else wire.call('session.open')['session_id']
        for number in range(1, 202):
            text = {1: '火星任务记录 evicted-marker', 4: '火星任务记录 retained-marker',
                    5: '木星观测计划 unrelated-marker'}.get(number, 'Query')
            calls = chat(server, wire, sid, text, message_id=f'{number:032x}')
            assert len(calls) == 1
            if number in (1, 2, 201):
                turns[number] = latest(wire, sid)['turn_id']
            if number == 4:
                history_id = sid or wire.call('session.chat.history', limit=1)['session_id']
                path = root / 'STATE_HOME' / 'mirage' / 'sessions' / (history_id + '.json')
                prior = json.loads(path.read_text())['sessions'][0]['chat_turns'][-1]
                source = prior['settlement_event_id']
                assert source and source == prior['event_trace']['settlement_event_id']
            if number == 200:
                receipt(wire, 1)
        receipt(wire, 1, 'not_found')
        receipt(wire, 2)
        receipt(wire, 201)
    def check_trimmed():
        records = json.loads(path.read_text())['sessions'][0]['chat_turns']
        record, = [r for r in records if r['turn_id'] == prior['turn_id']]
        assert 'event_trace' not in record and record['settlement_event_id'] == source
        assert record['recorded_at_ms'] == prior['recorded_at_ms'] > 0
        assert record['speaker_source'] == prior['speaker_source']

    check_trimmed()
    with service(binary, root, server, 128000) as wire:
        receipt(wire, 1, 'not_found')
        receipt(wire, 2)
        receipt(wire, 201)
        history = chat(server, wire, sid, '再查火星任务')[-1]['messages']
        rendered = json.dumps(history, ensure_ascii=False)
        check_trimmed()
        assert 'retained-marker' in rendered and source not in rendered
        assert 'evicted-marker' not in rendered and 'unrelated-marker' not in rendered
        history_id = sid or wire.call('session.chat.history', limit=1)['session_id']
        assert wire.call('session.delete', session_id=history_id)['deleted']
        receipt(wire, 201, 'not_found')
    assert not path.exists() or 'speaker_source' not in path.read_text()
    print('Default' if use_default else 'Explicit',
          'history eviction, Chinese recall after restart and deletion passed')


def check_tool_history(binary, server):
    for check in (check_output_scope, check_saved_tool_reply):
        with tempfile.TemporaryDirectory() as temporary:
            check(binary, Path(temporary), server)


def run(binary, root, server):
    marker = 'cedar-M37-529'
    modes = ('chat_only', 'read_only', 'default')
    tools = {}
    with service(binary, root, server, 128000) as wire:
        session = None
        message = 'd' * 32
        text = 'Remember my project code ' + marker
        initial = chat(server, wire, session, text, message_id=message)
        default_id = wire.call('session.chat.history')['session_id']
        original_turn = latest(wire, session)['turn_id']
        assert wire.call('session.chat.receipt', message_id=message)['turn_id'] == original_turn
        wire.call('session.chat.cancel', expected_error='invalid_state')
        assert social_tools(initial[-1], primary=True)
        follow = chat(server, wire, session, 'What was my project code?', access='read_only')
        assert marker in json.dumps(follow[-1]['messages'])
        for access in modes:
            text = 'x' * 70000 + '末尾'
            calls = chat(server, wire, wire.call('session.open')['session_id'], text, access=access)
            assert len(calls) == 1 and text in json.dumps(calls[0]['messages'], ensure_ascii=False)
            check_presented_tools(calls[0])
            tools[access] = calls[0].get('tools', [])
        assert social_tools({'tools': tools['chat_only']})
    with service(binary, root, server, 32000) as wire:
        assert wire.call('session.chat.history')['session_id'] == default_id
        assert wire.call('session.chat.receipt', message_id=message)['turn_id'] == original_turn
        assert wire.call('session.chat', message_id=message,
                         text='Remember my project code ' + marker)['turn_id'] == original_turn
        query = 'After restart, what was my project code?'
        for sid in (session, wire.call('session.open')['session_id']):
            calls = chat(server, wire, sid, query)
            assert (marker in json.dumps(calls[-1]['messages'])) == (sid == session)
        original = '开头：' + '甲乙丙丁' * 25000 + '末尾'
        for access in modes:
            sid = wire.call('session.open')['session_id']
            calls = chat(server, wire, sid, original, access=access)
            assert len(calls) > 1 and all(not page.get('tools') for page in calls[:-1])
            pages = [r['messages'][-1]['content'].split('Next excerpt\n', 1)[1] for r in calls[:-1]]
            assert ''.join(pages) == original
            assert 'private notes' in json.dumps(calls[-1]['messages'])
            check_presented_tools(calls[-1])
            assert calls[-1].get('tools', []) == tools[access]
            print(access, len(pages), 'pages, intact')
    with service(binary, root, server, 128000) as wire:
        assert latest(wire, sid)['user_text'] == original
    workspace = root / 'workspace'
    workspace.mkdir()
    proof = 'M40-read-from-workspace'
    (workspace / 'notes.txt').write_text(proof)
    with service(binary, root, server, 128000, '--enable-basic-tools', '--workspace', workspace,
                 '--read-root', workspace, '--write-root', workspace,
                 '--perm', 'filesystem.read=allow', '--perm', 'filesystem.write=deny') as wire:
        sid = wire.call('session.open')['session_id']
        basic = {'read', 'write', 'edit', 'exec'}
        for access, expected in [('default', {'read', 'write', 'edit'}),
                                 ('read_only', {'read'}), ('chat_only', set())]:
            if access == 'default':
                server.tool_sequence = [('write', dict(path='denied.txt', content='denied'))]
            elif access == 'read_only':
                server.tool_sequence = [('read', dict(path='notes.txt'))]
            calls = chat(server, wire, sid, 'Check workspace access', access=access)
            for request in calls:
                names = {tool['function']['name'] for tool in request.get('tools', [])}
                check_presented_tools(request)
                assert names & basic == expected, (access, names)
            if access == 'default':
                assert len(calls) == 2 and not (workspace / 'denied.txt').exists()
                results = [m for m in calls[1]['messages'] if m.get('tool_call_id') == 'call_write']
                assert len(results) == 1 and 'permission denied' in results[0]['content'], results
            if access == 'read_only':
                assert len(calls) == 2 and proof not in json.dumps(calls[0]['messages'])
                results = [m for m in calls[1]['messages'] if m.get('tool_call_id') == 'call_read']
                assert len(results) == 1 and proof in results[0]['content'], results
    check_tool_history(binary, server)
    with tempfile.TemporaryDirectory() as temporary:
        check_default_history(binary, Path(temporary), server)
    check_receipt_retention(binary, root, server)
    with tempfile.TemporaryDirectory() as temporary:
        check_receipt_retention(binary, Path(temporary), server, use_default=True)
    print('Unified conversation acceptance passed')


if __name__ == '__main__':
    with HTTPServer(('127.0.0.1', 0), Model) as server, tempfile.TemporaryDirectory() as tmp:
        server.timeout = .025
        binary = Path(sys.argv[1]).resolve(strict=True)
        if len(sys.argv) == 4 and sys.argv[2] == '--tool-preferences':
            check_saved_tool_reply(binary, Path(tmp), server, Path(sys.argv[3]).resolve(strict=True))
            with tempfile.TemporaryDirectory() as social:
                check_social_memory(binary, Path(social), server)
        elif sys.argv[2:] == ['--follow-up']:
            check_follow_up(binary, Path(tmp), server)
        elif sys.argv[2:] == ['--tool-history']:
            check_tool_history(binary, server)
        else:
            run(binary, Path(tmp), server)
