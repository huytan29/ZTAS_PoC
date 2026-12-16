"""Run the thesis policy scenarios with disposable OPA data, or check a remote server."""
import argparse
import datetime
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
import uuid

ROOT = Path(__file__).resolve().parent.parent

def get(url):
    with urllib.request.urlopen(url, timeout=3) as response:
        return response.status, response.read()

def client_check(url):
    url = url.rstrip('/')
    failed = 0
    for name, path in [('Tinh trang ZTAS', '/health'), ('Trang dang nhap', '/login')]:
        try:
            status, body = get(url + path)
            if path == '/health' and json.loads(body).get('status') != 'UP':
                raise ValueError('ZTAS khong bao trang thai UP')
            print('[PASS]', name, '- HTTP', status)
        except (OSError, ValueError, urllib.error.URLError) as error:
            failed += 1
            print('[FAIL]', name, '-', error)
    print('Kiem tra ket noi chi xac nhan HTTP; khong thay the 5 kich ban policy.')
    return bool(failed)

def command(args):
    return subprocess.run(args, check=True, text=True, capture_output=True).stdout.strip()

def run(binary):
    if not binary.is_file():
        raise RuntimeError('Khong tim thay chuong trinh kiem thu: ' + str(binary))
    try:
        command(['docker', 'info', '--format', '{{.ServerVersion}}'])
    except (OSError, subprocess.CalledProcessError):
        raise RuntimeError('Docker Engine chua san sang. Hay mo Docker Desktop va thu lai.')
    container = None
    with tempfile.TemporaryDirectory(prefix='ztas-automation-') as directory:
        fixtures = Path(directory) / 'policies'
        shutil.copytree(ROOT / 'policies', fixtures)
        # Fixed disposable fixture: never reuse or change the real inventory.
        fixture = {'devices': {'admin-console': {'registered': True, 'lifecycle_status': 'ACTIVE',
                   'trust_level': 5, 'location_id': 'secure-zone', 'allowed_ip_addresses': []}}}
        (fixtures / 'devices.json').write_text(json.dumps(fixture), encoding='utf-8')
        try:
            container = command(['docker', 'run', '-d', '--rm', '-p', '127.0.0.1::8181',
                '--mount', 'type=bind,src=' + str(fixtures) + ',dst=/policies,readonly',
                '--entrypoint', '/opa', 'openpolicyagent/opa:1.5.1-static',
                'run', '--server', '--addr=0.0.0.0:8181', '/policies'])
            mapping = command(['docker', 'port', container, '8181/tcp'])
            port = int(mapping.splitlines()[0].rsplit(':', 1)[1])
            for _ in range(40):
                try:
                    if get('http://127.0.0.1:' + str(port) + '/health')[0] == 200:
                        break
                except (OSError, urllib.error.URLError):
                    time.sleep(.25)
            else:
                logs = subprocess.run(['docker', 'logs', container], text=True, capture_output=True)
                raise RuntimeError('OPA kiem thu khong san sang: ' + logs.stderr[-3000:])
            stamp = datetime.datetime.now().strftime('%Y%m%d-%H%M%S')
            report = ROOT / 'runtime' / 'test-reports' / ('auto-' + stamp + '-' + uuid.uuid4().hex[:8] + '.json')
            report.parent.mkdir(parents=True, exist_ok=True)
            print('Du lieu kiem thu duoc cach ly; khong thay doi OPA va thiet bi dang su dung.', flush=True)
            completed = subprocess.run([str(binary), '127.0.0.1', str(report), str(port)])
            if not report.is_file():
                raise RuntimeError('Khong tao duoc bao cao kiem thu.')
            print('Bao cao:', report, flush=True)
            print('TC-04 gia lap da hoan tat MFA; chua kiem thu quy trinh cap va nhap ma.', flush=True)
            return completed.returncode
        finally:
            if container:
                subprocess.run(['docker', 'stop', container], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

def main():
    parser = argparse.ArgumentParser()
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument('--binary', type=Path)
    group.add_argument('--client', help='Vi du http://192.168.2.10:8020')
    args = parser.parse_args()
    try:
        return int(client_check(args.client)) if args.client else run(args.binary.resolve())
    except (RuntimeError, OSError, subprocess.CalledProcessError, ValueError) as error:
        print('[ERROR]', error, file=sys.stderr)
        if isinstance(error, subprocess.CalledProcessError) and error.stderr:
            print(error.stderr, file=sys.stderr)
        return 1

if __name__ == '__main__':
    sys.exit(main())
