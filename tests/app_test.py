#!/usr/bin/env python3
"""Verify the signed bundle, bundled engine, and the native app's quota model."""
import json
import os
from pathlib import Path
import http.server
import plistlib
import subprocess
import sys
import tempfile
import threading
import unittest

APP = Path(sys.argv.pop(1)).resolve()
MOCK = Path(__file__).resolve().parent / 'mock'


class AppTest(unittest.TestCase):
    def test_bundle(self):
        self.assertTrue(APP.is_dir(), f'Missing application bundle: {APP}')
        with (APP / 'Contents/Info.plist').open('rb') as manifest:
            info = plistlib.load(manifest)
        self.assertEqual(info['CFBundlePackageType'], 'APPL')
        self.assertTrue((APP / 'Contents/Resources' / info['CFBundleIconFile']).is_file())
        for binary in (info['CFBundleExecutable'], 'aiquota-engine'):
            self.assertTrue(os.access(APP / 'Contents/MacOS' / binary, os.X_OK))
        self.assertFalse(os.path.samefile(APP / 'Contents/MacOS' / info['CFBundleExecutable'],
                                          APP / 'Contents/MacOS/aiquota-engine'))
        subprocess.run(['/usr/bin/codesign', '--verify', '--deep', '--strict', APP], check=True)

    def test_bundle_contains_project_config(self):
        packaged = APP / 'Contents/Resources/aiquota.conf'
        self.assertTrue(packaged.is_file(), 'Missing aiquota.conf in app resources')
        self.assertTrue(packaged.read_bytes() == (MOCK.parent.parent / 'aiquota.conf').read_bytes(),
                        'Bundled config differs from project config')

    def test_reads_bundled_config_without_an_override(self):
        with tempfile.TemporaryDirectory() as temp:
            app = Path(temp) / 'AIQuota.app'
            subprocess.run(['/usr/bin/ditto', APP, app], check=True)
            config = app / 'Contents/Resources/aiquota.conf'
            self.assertTrue(config.is_file(), 'Missing aiquota.conf in app resources')
            config.write_text(f'[claude]\ncommand={MOCK / "claude"}\n')
            subprocess.run(['/usr/bin/codesign', '--force', '--sign', '-', app],
                           check=True, capture_output=True)
            run = subprocess.run([app / 'Contents/MacOS/AIQuota', '--check'],
                                 timeout=20, check=True, capture_output=True)
        report = json.loads(run.stdout)
        self.assertEqual(report['exitCode'], 0)
        self.assertEqual([service['name'] for service in report['services']], ['Claude'])
        self.assertEqual(report['services'][0]['plan'], 'pro')

    def check(self, config):
        with tempfile.TemporaryDirectory() as temp:
            config_path = Path(temp) / 'test config.conf'
            config_path.write_text(config)
            run = subprocess.run([APP / 'Contents/MacOS/AIQuota', '--check', config_path],
                                 env={**os.environ, 'PATH': '/usr/bin:/bin'}, timeout=20,
                                 check=True, capture_output=True)
        return json.loads(run.stdout)

    def test_success_displays_real_mock_cli_values(self):
        result = self.check(f'[claude]\ncommand={MOCK / "claude"}\n'
                            f'[chatgpt]\ncommand={MOCK / "codex"}\n')
        self.assertEqual(result['exitCode'], 0)
        self.assertEqual([service['name'] for service in result['services']], ['Claude', 'ChatGPT (Codex)'])
        claude, codex = result['services']
        self.assertEqual(claude['plan'], 'pro')
        self.assertTrue(any(row.get('usedPercent') == 49.0 and row.get('reset')
                            for row in claude['rows']))
        self.assertTrue(any(row.get('usedPercent') == 100 and 'wieder frei' in row.get('reset', '')
                            for row in claude['rows']))
        self.assertTrue(any('Credits' in row['detail'] and '40.00' in row['detail']
                            for row in codex['rows']))

    def test_one_failed_provider_does_not_hide_other_providers(self):
        result = self.check(f'[claude]\ncommand={MOCK / "nologin"}\n'
                            f'[chatgpt]\ncommand={MOCK / "codex"}\n')
        self.assertEqual(result['exitCode'], 1)
        self.assertTrue(any('Not logged in' in row['detail'] for row in result['services'][0]['rows']))
        self.assertTrue(any(row.get('usedPercent') == 37.0 for row in result['services'][1]['rows']))

    def test_exhausted_limits_are_critical(self):
        result = self.check(f'[claude]\ncommand={MOCK / "claude"}\n'
                            f'[chatgpt]\ncommand={MOCK / "codex"}\n')
        claude, codex = result['services']
        exhausted = [row for row in claude['rows'] + codex['rows'] if row.get('usedPercent') == 100]
        normal = next(row for row in codex['rows'] if row.get('usedPercent') == 37)
        self.assertTrue(all(row.get('tone') == 'critical' for row in exhausted))
        self.assertEqual(normal.get('tone'), 'normal')

    def test_provider_errors_are_critical(self):
        result = self.check(f'[claude]\ncommand={MOCK / "nologin"}\n')
        error = next(row for row in result['services'][0]['rows'] if row['detail'].startswith('Fehler:'))
        self.assertEqual(error.get('tone'), 'critical')

    def test_hermes_windows_use_german_labels_and_tones(self):
        payload = json.dumps({
            'subscription': {'plan': 'Hermes Plus'},
            'usage_window': {'gauges': [
                {'id': 'day', 'scope': 'all', 'label': 'Today', 'used_bp': 10000, 'resets_at_ms': 1798300000000},
                {'id': 'week', 'scope': 'all', 'label': 'This week', 'used_bp': 0, 'resets_at_ms': 1798900000000},
                {'id': 'month', 'scope': 'all', 'label': 'This month', 'used_bp': 10000, 'resets_at_ms': 1799900000000},
                {'id': 'top_tier', 'scope': 'top_tier', 'label': 'Large models (monthly)', 'used_bp': 2500, 'resets_at_ms': 1799900000000},
            ]},
        }).encode()
        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args): pass
            def do_GET(self):
                self.send_response(200)
                self.end_headers()
                self.wfile.write(payload)
        server = http.server.HTTPServer(('127.0.0.1', 0), Handler)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            result = self.check(f'[hermes]\nurl=http://127.0.0.1:{server.server_port}\nauth_file={MOCK / "ok.json"}\n')
        finally:
            server.shutdown()
            server.server_close()
        rows = {row['label']: row for row in result['services'][0]['rows']}
        self.assertEqual(rows['Heute']['tone'], 'critical')
        self.assertEqual(rows['Woche']['tone'], 'normal')
        self.assertEqual(rows['Monat']['tone'], 'critical')
        self.assertEqual(rows['Große Modelle (Monat)']['tone'], 'normal')

    def test_config_errors_are_visible(self):
        result = self.check('[foo]\n')
        self.assertEqual(result['exitCode'], 2)
        self.assertEqual(result['services'], [])
        self.assertIn('unbekannter Abschnitt', result['message'])


if __name__ == '__main__':
    unittest.main()
