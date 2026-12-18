"""Contract checks for the shipped stdio server. No editor or network access required."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
import unittest

SERVER = Path(__file__).resolve().parents[1] / 'Content/Python/varest_mcp.py'


class Mcp(unittest.TestCase):
    def test_stdio(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            seen = []

            def editor():
                source = path / 'request.json'
                until = time.monotonic() + 10
                while time.monotonic() < until and len(seen) < 14:
                    if not source.exists():
                        time.sleep(.01)
                        continue
                    req = json.loads(source.read_text())
                    source.unlink()
                    seen.append(req)
                    reply = {'records': [{'protocol': 'HTTP', 'id': '9-2', 'dispatches': 2, 'status': 200,
                                          'durationMs': 103, 'method': 'POST',
                                          'attempts': [{'status': 401, 'gap': 'none'}, {'status': 200, 'gap': 'refresh'}]}]}
                    if req.get('protocol') == 'GraphQL' or req.get('id') == '0-42':
                        reply = {'records': [{'protocol': 'GraphQL', 'id': '0-42', 'operation': 'Pilot',
                                              'errors': 1, 'state': 'Partial', 'errorPaths': 'pilot.inventory'}]}
                    if req.get('protocol') in ('TCP', 'UDP') or req.get('id') == '8-1':
                        reply = {'records': [{'protocol': req.get('protocol') or 'TCP', 'id': '8-1',
                                              'framing': 'Raw', 'attemptCount': 2, 'queuedBytes': 123,
                                              'dropped': 1, 'ready': True}]}
                    if 'modelTool' in req:
                        reply = {'tool': req['modelTool'], 'binding': req.get('binding')}
                    if req['replay']:
                        reply = {'localOnly': True, 'result': 'Local HTTP statuses  401  503'}
                    tmp = path / 'reply.tmp'
                    tmp.write_text(json.dumps(reply))
                    tmp.rename(path / (req['token'] + '.json'))

            worker = threading.Thread(target=editor, daemon=True)
            worker.start()
            messages = [
                {'id': 0, 'method': 'tools/list'},
                {'id': 1, 'method': 'initialize', 'params': {'protocolVersion': '2025-11-25'}},
                {'method': 'notifications/initialized'},
                {'id': 2, 'method': 'tools/list'}]
            for name, args in [('recent', {'limit': 65}), ('replay', {'id': '../0'}),
                               ('replay', {'id': '9-2', 'url': 'https://invalid.invalid'}),
                               ('replay', {'id': '9-2', 'lastStatus': True}), ('recent', {'limit': 1}),
                               ('stats', {}), ('diagnose', {'id': '9-2'}),
                               ('replay', {'id': '9-2', 'lastStatus': 503, 'latencyMs': 250}),
                               ('recent', {'protocol': 'GraphQL'}), ('diagnose', {'id': '0-42'}),
                               ('stats', {'protocol': 'GraphQL'}), ('bindings', {}),
                               ('schema', {'binding': '23'}), ('model', {'binding': '23'}),
                               ('diff', {'binding': '23'}), ('model', {'binding': '../foo'}),
                               ('schema', {'binding': '0'}), ('diff', {}), ('bindings', {'raw': True}),
                               ('recent', {'protocol': 'TCP'}), ('stats', {'protocol': 'UDP'}),
                               ('diagnose', {'id': '8-1'})]:
                messages.append({'method': 'tools/call', 'id': len(messages) - 1,
                                 'params': {'name': 'varest_' + name, 'arguments': args}})
            lines = ''.join(json.dumps({'jsonrpc': '2.0', **msg}) + '\n' for msg in messages)
            proc = subprocess.run([sys.executable, '-IBu', SERVER, '--dir', temp], input=lines,
                                  capture_output=True, text=True, timeout=12, check=True)
            worker.join(1)
            replies = [json.loads(line) for line in proc.stdout.splitlines()]
            self.assertEqual([msg['id'] for msg in replies], list(range(25)))
            self.assertIn('error', replies[0])
            self.assertEqual(len(replies[2]['result']['tools']), 8)
            self.assertTrue(all(entry['result']['isError'] for entry in replies[3:7]))
            self.assertEqual(len(seen), 14)
            self.assertEqual(seen[3]['latencyMs'], 250)
            parsed = [json.loads(entry['result']['content'][0]['text']) for entry in replies[7:18]]
            self.assertEqual(parsed[1]['httpRetries'], 1)
            self.assertEqual(parsed[1]['p95Ms'], 103)
            self.assertEqual(len(parsed[2]['checks']), 3)
            self.assertTrue(parsed[3]['localOnly'])
            self.assertEqual(parsed[4]['records'][0]['operation'], 'Pilot')
            self.assertIn('partial data', parsed[5]['checks'][0])
            self.assertEqual(parsed[6]['outcomes'], {'Partial': 1})
            self.assertEqual(parsed[6]['fieldOrRequestErrors'], 1)
            self.assertEqual([x['tool'] for x in parsed[7:]], ['varest_bindings', 'varest_schema',
                                                               'varest_model', 'varest_diff'])
            self.assertEqual(parsed[10]['binding'], '23')
            self.assertTrue(all(entry['result']['isError'] for entry in replies[18:22]))
            tcp, udp, diag = [json.loads(entry['result']['content'][0]['text']) for entry in replies[22:]]
            self.assertEqual(tcp['records'][0]['protocol'], 'TCP')
            self.assertEqual(udp['queuedBytes'], 123)
            self.assertEqual(udp['dropped'], 1)
            self.assertIn('framing', diag['checks'][0])
            self.assertIn('acknowledgements', diag['checks'][1])
            self.assertEqual(list(path.iterdir()), [])


if __name__ == '__main__':
    unittest.main()
