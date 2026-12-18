"""VaRest Inspector MCP server. Python 3.9+, stdio only, no network dependencies."""
import argparse
import collections
import json
import os
from pathlib import Path
import secrets
import sys
import time

VERSIONS = ('2025-11-25', '2025-06-18', '2025-03-26', '2024-11-05')
ID = {'type': 'string', 'pattern': '^[0-9]+-[0-9]+$'}
PROTOCOL = {'type': 'string', 'enum': ['HTTP', 'WebSocket', 'Socket.IO', 'WebRTC', 'TCP', 'UDP', 'GraphQL']}
LIMIT = {'type': 'integer', 'minimum': 1, 'maximum': 64}
BINDING = {'type': 'string', 'pattern': '^[1-9][0-9]{0,19}$'}
MODEL_TOOLS = {
    'varest_bindings': ('List captured opt-in model bindings and their latest delivery states.', {}, []),
    'varest_schema': ('Read the public wire fields of a captured model.', {'binding': BINDING}, ['binding']),
    'varest_model': ('Read explicitly shared numbers and flags at the last delivery.', {'binding': BINDING}, ['binding']),
    'varest_diff': ('Compare shared fields before and after the last delivery.', {'binding': BINDING}, ['binding']),
}
SPECS = {
    **MODEL_TOOLS,
    'varest_recent': ('List recent sanitized operations in arrival order, newest first.',
                      {'protocol': PROTOCOL, 'limit': LIMIT}, []),
    'varest_stats': ('Summarize timings, errors and backpressure over up to 64 recent operations.',
                     {'protocol': PROTOCOL}, []),
    'varest_diagnose': ('Inspect attempts, auth refreshes, retry delays, queueing and dropped frames.',
                        {'id': ID}, ['id']),
    'varest_replay': ('Run captured HTTP attempts on the editor fake transport. Optionally replace the last '
                      'status and latency. Never sends a request or runs game callbacks.',
                      {'id': ID, 'lastStatus': {'type': 'integer', 'minimum': 100, 'maximum': 599},
                       'latencyMs': {'type': 'integer', 'minimum': 0, 'maximum': 60000}}, ['id'])
}


def tools():
    return [{'name': key, 'description': desc, 'inputSchema': {
        'type': 'object', 'properties': fields, 'required': required, 'additionalProperties': False}}
        for key, (desc, fields, required) in SPECS.items()]


def validate(name, args):
    if not isinstance(name, str) or name not in SPECS or not isinstance(args, dict):
        raise ValueError('Unknown tool or invalid arguments')
    _, fields, required = SPECS[name]
    if set(args) - fields.keys() or not set(required).issubset(args):
        raise ValueError('Unexpected or missing argument')
    for key, value in args.items():
        field = fields[key]
        if field['type'] == 'integer':
            if type(value) is not int or not field['minimum'] <= value <= field['maximum']:
                raise ValueError('Integer outside range')
        elif not isinstance(value, str) or len(value) > 42:
            raise ValueError('Invalid text argument')
        elif key == 'binding' and not (value.isascii() and value.isdigit() and len(value) <= 20 and value[0] != '0'):
            raise ValueError('Use a binding from varest_bindings')
        elif key == 'id' and not (value.isascii() and len(value.split('-')) == 2 and
                                  all(part.isdigit() for part in value.split('-'))):
            raise ValueError('Use an ID from varest_recent')
        elif 'enum' in field and value not in field['enum']:
            raise ValueError('Invalid protocol')


def exchange(folder, name, args):
    token = secrets.token_hex(16)
    payload = {'token': token, 'replay': name == 'varest_replay', **args}
    if name in MODEL_TOOLS:
        payload['modelTool'] = name
    temp = folder / (token + '.tmp')
    request = folder / 'request.json'
    reply = folder / (token + '.json')
    try:
        # Publish only complete requests. Never overwrite another agent's pending request.
        with temp.open('x', encoding='utf-8') as stream:
            json.dump(payload, stream)
        end = time.monotonic() + 5
        while True:
            try:
                os.link(temp, request)
                break
            except FileExistsError:
                if time.monotonic() > end:
                    raise ValueError('Inspector busy. Check the editor and MCP setting.')
                time.sleep(.05)
        while time.monotonic() < end:
            if reply.is_file():
                with reply.open('rb') as stream:
                    data = json.loads(stream.read(1024 * 1024))
                if 'error' in data:
                    raise ValueError(data['error'])
                return data
            time.sleep(.05)
        raise ValueError('Start the editor and enable VaRest Inspector capture and MCP in Project Settings.')
    finally:
        temp.unlink(missing_ok=True)
        reply.unlink(missing_ok=True)


def call(folder, name, args):
    validate(name, args)
    data = exchange(folder, name, args)
    if name == 'varest_replay' or name in MODEL_TOOLS:
        return data
    rows = data['records']
    if name == 'varest_recent':
        return {'records': rows}
    if name == 'varest_stats':
        times = sorted(r['durationMs'] for r in rows if 'durationMs' in r)
        if args.get('protocol') in ('TCP', 'UDP'):
            return {'count': len(rows), 'ready': sum(bool(r.get('ready')) for r in rows),
                    'queuedMessages': sum(r.get('queuedMessages', 0) for r in rows),
                    'receivedMessages': sum(r.get('receivedMessages', 0) for r in rows),
                    'dropped': sum(r.get('dropped', 0) for r in rows),
                    'queuedBytes': sum(r.get('queuedBytes', 0) for r in rows),
                    'receivedBytes': sum(r.get('receivedBytes', 0) for r in rows)}
        if args.get('protocol') == 'GraphQL':
            return {'count': len(rows), 'outcomes': dict(collections.Counter(r['state'] for r in rows)),
                    'fieldOrRequestErrors': sum(r.get('errors', 0) for r in rows),
                    'events': sum(r.get('events', 0) for r in rows),
                    'reconnects': sum(r.get('reconnects', 0) for r in rows),
                    'p95Ms': times[(95 * len(times) - 1) // 100] if times else None}
        return {'count': len(rows), 'protocols': dict(collections.Counter(r['protocol'] for r in rows)),
                'httpStatuses': dict(collections.Counter(r['status'] for r in rows if 'status' in r)),
                'httpRetries': sum(max(0, r.get('dispatches', 0) - 1) for r in rows),
                'backpressured': sum(bool(r.get('backpressure')) for r in rows),
                'droppedFrames': sum(r.get('dropped', 0) for r in rows),
                'p95Ms': times[(95 * len(times) - 1) // 100] if times else None}
    if not rows:
        raise ValueError('Record expired or not found')
    row = rows[0]
    hints = []
    attempts = row.get('attempts', [])
    if row.get('protocol') == 'TCP':
        if row.get('framing') == 'Raw':
            hints.append('A TCP read can split or combine writes. Check the framing agreed with the peer.')
        if row.get('attemptCount', 0) > 1:
            hints.append('Reconnects abandon pending writes. Check application acknowledgements before retrying.')
    if row.get('protocol') == 'UDP' and row.get('dropped'):
        hints.append('Compare datagram size and receive queue limits. The drop count only covers local observations.')
    if row.get('protocol') == 'GraphQL':
        if row.get('errors'):
            hints.append('Inspect GraphQL error paths and preserve usable partial data even on HTTP 200.')
        if row.get('kind') == 'Mutation':
            hints.append('Verify server deduplication before repeating this mutation.')
        if row.get('reconnects'):
            hints.append('Check event continuity after re-subscribing.')
    if row.get('partial'):
        hints.append('Partial capture. Reproduce with capture already enabled.')
    if any(step['status'] == 401 or step['gap'] == 'refresh' for step in attempts):
        hints.append('Check token lifetime and whether simultaneous requests share one refresh.')
    if len(attempts) > 1:
        hints.append('Check backoff and the total deadline.')
        if row.get('method') in ('POST', 'PATCH') or row.get('queueWhenOffline'):
            hints.append('Check server deduplication before repeating writes.')
    if any(step.get('queuedMs', 0) > 100 for step in attempts):
        hints.append('Time was spent waiting for admission. Check client concurrency.')
    if row.get('backpressure') or row.get('dropped'):
        hints.append('Inspect the consumer rate and pending frame budget.')
    return {'operation': row, 'checks': hints}


def dispatch(message, folder, ready):
    def error(code, text):
        return {'error': {'code': code, 'message': text}}
    method = message.get('method')
    params = message.get('params', {})
    if not isinstance(params, dict):
        return error(-32602, 'Invalid params')
    if method == 'initialize':
        requested = params.get('protocolVersion')
        ready.clear()
        ready.add('started')
        return {'result': {'protocolVersion': requested if requested in VERSIONS else VERSIONS[0],
                           'capabilities': {'tools': {}},
                           'serverInfo': {'name': 'varest-inspector', 'version': '2.2.0-dev'}}}
    if method == 'ping':
        return {'result': {}}
    if method == 'notifications/initialized' and 'started' in ready:
        ready.add('ready')
        return None
    if 'ready' not in ready:
        return error(-32600, 'Initialize first')
    if method == 'tools/list':
        return {'result': {'tools': tools()}}
    if method != 'tools/call':
        return error(-32601, 'Method not found')
    try:
        data = call(folder, params.get('name'), params.get('arguments', {}))
        return {'result': {'content': [{'type': 'text', 'text': json.dumps(data)}]}}
    except (ValueError, OSError, TypeError, KeyError) as exc:
        text = str(exc) if type(exc) == ValueError else 'Inspector unavailable. Check project path and MCP setting.'
        return {'result': {'isError': True, 'content': [{'type': 'text', 'text': text}]}}


def serve(folder):
    ready = set()
    for raw in sys.stdin.buffer:
        identity = None
        try:
            if len(raw) > 65536:
                raise ValueError()
            message = json.loads(raw)
            if not isinstance(message, dict) or message.get('jsonrpc') != '2.0' or not isinstance(message.get('method'), str):
                result = {'error': {'code': -32600, 'message': 'Invalid request'}}
            else:
                if 'id' not in message and not message['method'].startswith('notifications/'):
                    continue
                identity = message.get('id')
                result = dispatch(message, folder, ready)
                if 'id' not in message or result is None:
                    continue
        except (ValueError, RecursionError):
            result = {'error': {'code': -32700, 'message': 'Invalid JSON'}}
        print(json.dumps({'jsonrpc': '2.0', 'id': identity, **result}), flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dir', type=Path, required=True)
    serve(parser.parse_args().dir)
