"""Isolated integration: real ZTAS HTTP + OPA + SQLite, no real user data."""
import hashlib
import http.client
import json
import os
from pathlib import Path
import shutil
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time
import uuid

ROOT = Path(__file__).resolve().parent.parent
BINARY = Path(sys.argv[1]).resolve()

def call(port, method, path, body=None, headers=None):
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=10)
    c.request(method, path, body, headers or {})
    r = c.getresponse(); result = (r.status, r.read()); c.close()
    return result

def main():
    container = None; server = None
    with tempfile.TemporaryDirectory(prefix='ztas-acl-integration-') as tmp:
        work = Path(tmp); (work/'data').mkdir(); shutil.copytree(ROOT/'policies', work/'policies')
        password = 'test-only-password'; proof = 'fixture-browser-proof'
        salt = bytes.fromhex('00112233445566778899aabbccddeeff')
        digest = hashlib.pbkdf2_hmac('sha256', password.encode(), salt, 100000).hex()
        users = []
        for unit in ('a', 'b'):
            users.append({'username':'employee-'+unit, 'role':'employee', 'organization_unit':'unit-'+unit,
                'assigned_tasks':['public','internal-'+unit], 'allowed_device_ids':['test-device'],
                'password_hash':f'pbkdf2_sha256$100000${salt.hex()}${digest}'})
        users.append({'username':'admin', 'role':'admin', 'organization_unit':'unit-a',
            'allowed_device_ids':['*'], 'password_hash':f'pbkdf2_sha256$100000${salt.hex()}${digest}'})
        (work/'data/users.json').write_text(json.dumps({'users':users, 'organization_units':[
            {'id':'unit-a','name':'A'}, {'id':'unit-b','name':'B'}]}))
        (work/'data/device_credentials.json').write_text(json.dumps({'devices':{'test-device':{
            'active':True,'browser_proof_hash':hashlib.sha256(proof.encode()).hexdigest()}}}))
        devices = {'devices':{'test-device':{'registered':True,'lifecycle_status':'ACTIVE',
            'location_id':'secure-zone','trust_level':5,'allowed_ip_addresses':['127.0.0.1']}}}
        (work/'policies/devices.json').write_text(json.dumps(devices))
        legacy = work/'data/documents/internal'; legacy.mkdir(parents=True)
        (legacy/'legacy.txt').write_text('legacy-private')
        try:
            container = subprocess.check_output(['docker','run','-d','--rm','-p','127.0.0.1::8181',
                '--mount',f'type=bind,src={work}/policies,dst=/policies,readonly',
                '--entrypoint','/opa','openpolicyagent/opa:1.5.1-static','run','--server',
                '--addr=0.0.0.0:8181','/policies'], text=True).strip()
            mapped = subprocess.check_output(['docker','port',container,'8181/tcp'],text=True).strip()
            opa_port = int(mapped.splitlines()[0].rsplit(':',1)[1])
            for _ in range(60):
                try:
                    if call(opa_port,'GET','/health')[0] == 200: break
                except OSError: time.sleep(.25)
            else: raise RuntimeError('isolated OPA did not start')
            with socket.socket() as sock:
                sock.bind(('127.0.0.1',0)); port=sock.getsockname()[1]
            env=os.environ.copy(); env.update({'APP_TOKEN_SECRET':'test-only-secret-0123456789abcdef0123456789',
                'ZTAS_PORT':str(port),'ZTAS_BIND_ADDRESS':'127.0.0.1','ZTAS_LOCATOR_ENABLED':'false',
                'OPA_HOST':'127.0.0.1','OPA_PORT':str(opa_port)})
            server=subprocess.Popen([str(BINARY)],cwd=work,env=env,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
            for _ in range(100):
                try:
                    if call(port,'GET','/health')[0]==200: break
                except OSError: time.sleep(.1)
            else:
                detail = server.stderr.read().decode() if server.poll() is not None else 'process still running'
                raise RuntimeError('ZTAS did not start: ' + detail)
            def login(unit):
                status, body=call(port,'POST','/api/reader-login',json.dumps({'username':'employee-'+unit,'password':password}),
                    {'Content-Type':'application/json','Cookie':'ZTAS_DEVICE_PROOF='+proof})
                assert status==200,(status,body)
                token=json.loads(body)['access_token']
                return {'Authorization':'Bearer '+token,'X-Device-ID':'test-device','X-Location-ID':'secure-zone'}
            a,b=login('a'),login('b')
            def upload(name, recipients):
                boundary='test-'+uuid.uuid4().hex
                parts=[]
                for key,value in [('zone_id','internal'),('recipients',json.dumps(recipients))]:
                    parts.append(f'--{boundary}\r\nContent-Disposition: form-data; name="{key}"\r\n\r\n{value}\r\n')
                parts.append(f'--{boundary}\r\nContent-Disposition: form-data; name="document"; filename="{name}"\r\nContent-Type: text/plain\r\n\r\ncontent-{name}\r\n--{boundary}--\r\n')
                return call(port,'POST','/api/data-zones/upload',''.join(parts).encode(),{**a,'Content-Type':'multipart/form-data; boundary='+boundary})
            for name, recipients in [('a.txt',['unit-a']),('b.txt',['unit-b']),('both.txt',['unit-a','unit-b']),('shared.txt',['shared'])]:
                status,body=upload(name,recipients); assert status==201,(name,status,body)
            assert upload('a.txt',['unit-b'])[0]==409
            assert upload('invalid.txt',['unit-nonexistent'])[0]==400
            assert upload('mixed.txt',['shared','unit-a'])[0]==400
            with sqlite3.connect(work/'data/ztas.db') as db:
                db.execute("INSERT INTO uploaded_documents VALUES (?,?,?,?)", ('internal','corrupt.txt',b'private','{bad json'))
            for unit,headers,expected in [('a',a,{'a.txt','both.txt','shared.txt'}),('b',b,{'b.txt','both.txt','shared.txt'})]:
                status,body=call(port,'GET','/api/document-files/internal',headers=headers)
                assert status==200,(unit,status,body)
                actual={x['name'] for x in json.loads(body)['files']}; assert actual==expected,(unit,actual)
                for name in ('a.txt','b.txt','both.txt','shared.txt','legacy.txt','corrupt.txt'):
                    status,body=call(port,'GET','/documents/internal/'+name,headers=headers)
                    assert status==(200 if name in expected else 404),(unit,name,status,body)
                    if status==200: assert body==('content-'+name).encode()
                print('[PASS] Unit',unit,'list and direct read; other unit and legacy denied')
            print('[PASS] Shared, multiple recipients, invalid recipient and duplicate names')
            assert call(port,'GET','/documents/internal/a.txt')[0]==401
            print('[PASS] Unauthenticated direct read denied; corrupt ACL fails closed')
            status,body=call(port,'POST','/api/login',json.dumps({'username':'admin','password':password}),{'Content-Type':'application/json'})
            assert status==200,(status,body)
            admin={'Authorization':'Bearer '+json.loads(body)['access_token'], 'Content-Type':'application/json'}
            def change_trust(value):
                return call(port,'PUT','/api/devices/security-context',json.dumps({'device_id':'test-device','trust_level':value,'location_id':'secure-zone'}),admin)
            status,body=change_trust(1); assert status==200 and json.loads(body)['policy_synced'],(status,body)
            for _ in range(2):
                status,body=call(port,'GET','/api/document-files/internal',headers=a)
                assert status==403 and json.loads(body)['reason_code']=='DEVICE_TRUST_INSUFFICIENT',(status,body)
            assert call(port,'GET','/api/trust-reviews',headers=a)[0]==403
            status,body=call(port,'GET','/api/trust-reviews',headers=admin)
            reviews=json.loads(body)['requests']; assert status==200 and len(reviews)==1,(status,body)
            assert reviews[0]['current_trust']==1 and reviews[0]['required_trust']==2,reviews
            rid=reviews[0]['id']
            server.terminate(); server.wait(timeout=10)
            server=subprocess.Popen([str(BINARY)],cwd=work,env=env,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
            for _ in range(100):
                try:
                    if call(port,'GET','/health')[0]==200: break
                except OSError: time.sleep(.1)
            else: raise RuntimeError('ZTAS did not restart')
            status,body=call(port,'GET','/api/trust-reviews',headers=admin)
            assert status==200 and json.loads(body)['requests'][0]['id']==rid,(status,body)
            def resolve(i,status,headers=admin):
                return call(port,'POST','/api/trust-reviews/resolve',json.dumps({'id':i,'status':status}),headers)
            assert resolve(rid,'approved',a)[0]==403
            assert resolve(rid,'approved')[0]==409
            status,body=change_trust(4); assert status==200 and json.loads(body)['policy_synced'],(status,body)
            status,body=call(port,'GET','/api/document-files/internal',headers=a)
            assert status==403 and json.loads(body)['reason_code']=='DEVICE_TRUST_REVIEW_PENDING',(status,body)
            assert resolve(rid,'rejected')[0]==409
            assert resolve(rid,'approved')[0]==200
            assert resolve(rid,'approved')[0]==404
            assert call(port,'GET','/api/document-files/internal',headers=a)[0]==200
            status,body=change_trust(1); assert status==200 and json.loads(body)['policy_synced'],(status,body)
            assert call(port,'GET','/api/document-files/internal',headers=a)[0]==403
            status,body=call(port,'GET','/api/trust-reviews',headers=admin); rid=json.loads(body)['requests'][0]['id']
            assert resolve(rid,'rejected')[0]==200
            assert call(port,'GET','/api/document-files/internal',headers=a)[0]==403
            print('[PASS] Low trust denied and queued once; only admin can review; approval requires trust and OPA sync; rejection never grants access')
        finally:
            if server:
                server.terminate(); server.wait(timeout=10)
            if container:
                subprocess.run(['docker','stop',container],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)

if __name__=='__main__': main()
