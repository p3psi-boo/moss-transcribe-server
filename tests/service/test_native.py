"""Integration tests only; the deployed API, CLI, queue and worker are all C++."""
import concurrent.futures
import hashlib
import http.client
import json
import os
from pathlib import Path
import signal
import socket
import sqlite3
import subprocess
import tempfile
import time
import unittest
import wave

ROOT = Path(__file__).resolve().parents[2]
BINARY = Path(os.environ.get('MOSS_SERVICE_BINARY', ROOT / 'build-service/moss-service'))
ENGINE = Path(os.environ.get('MOSS_TEST_ENGINE', ROOT / 'build-service/moss-test-engine'))

def sha(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()

class NativeTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.audio = self.root / 'input.wav'
        with wave.open(str(self.audio), 'wb') as w:
            w.setparams((1, 2, 16000, 0, 'NONE', 'not compressed'))
            w.writeframes(b'\0\0' * 160)
        self.model = self.root / 'model'
        self.model.write_text('ok')
        self.token = 'a' * 64
        (self.root / 'token').write_text(self.token + '\n')
        with socket.socket() as s:
            s.bind(('127.0.0.1', 0))
            self.port = s.getsockname()[1]
        self.config = dict(binary=str(ENGINE), model=str(self.model),
            binary_sha256=sha(ENGINE), model_sha256=sha(self.model), library_path='',
            state_dir=str(self.root/'state'), timeout_seconds=2,
            kv_budget_mib=8192, prefill_chunk=512, max_output_tokens=32768,
            max_input_bytes=1024**2, min_free_bytes=0, max_spool_bytes=1024**2,
            max_pending=2, max_audio_seconds=3600, require_gpu=False,
            http=dict(host='127.0.0.1', port=self.port, token_file=str(self.root/'token')))
        self.path = self.root/'config.json'
        self.save()
        self.processes = []

    def save(self):
        self.path.write_text(json.dumps(self.config))

    def tearDown(self):
        for p in self.processes:
            if p.poll() is None:
                p.terminate()
                try: p.wait(10)
                except subprocess.TimeoutExpired: p.kill(); p.wait()
            if p.stdout: p.stdout.close()
        self.tmp.cleanup()

    def call(self, *args, ok=True):
        p = subprocess.run([str(BINARY),'--config',str(self.path),*map(str,args)],capture_output=True,text=True,timeout=15)
        self.assertEqual(p.returncode, 0 if ok else 1, p.stdout+p.stderr)
        return json.loads(p.stdout) if ok else json.loads(p.stderr)

    def submit(self, key='test', mode='ok'):
        self.model.write_text(mode)
        self.config['model_sha256'] = sha(self.model)
        self.save()
        return self.call('submit',self.audio,'--max-new',512,'--key',key)

    def once(self):
        p = subprocess.run([str(BINARY),'--config',str(self.path),'work','--once'],capture_output=True,text=True,timeout=15)
        self.assertEqual(p.returncode,0,p.stderr+p.stdout)

    def spawn(self, action):
        p = subprocess.Popen([str(BINARY),'--config',str(self.path),action],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        self.processes.append(p)
        return p

    def start_api(self):
        p = self.spawn('serve')
        for _ in range(100):
            try:
                if self.http('GET','/healthz',auth=False)[0] == 200: return p
            except OSError: pass
            self.assertIsNone(p.poll(), 'API startup failed')
            time.sleep(.05)
        self.fail('API did not start')

    def http(self, method, path, body=None, auth=True, extra=None):
        headers = {'Authorization':'Bearer '+self.token} if auth else {}
        if body is not None: headers['Content-Type']='audio/wav'
        headers.update(extra or {})
        c = http.client.HTTPConnection('127.0.0.1',self.port,timeout=5)
        c.request(method,path,body,headers)
        r = c.getresponse(); status=r.status; data=r.read(); c.close()
        return status, json.loads(data) if data.startswith(b'{') else data

    def test_dedup_and_conflict(self):
        self.submit()
        self.assertTrue(self.submit()['deduplicated'])
        self.assertEqual(self.call('submit',self.audio,'--max-new',513,'--key','test',ok=False)['error'],'idempotency_conflict')

    def test_input_copy_success(self):
        self.submit(); self.audio.unlink(); self.once()
        self.assertEqual(self.call('show','test')['state'],'succeeded')

    def test_no_eos(self):
        self.submit(mode='no-eos'); self.once()
        self.assertEqual(self.call('show','test')['state'],'failed')

    def test_nonzero_overrides_eos(self):
        self.submit(mode='exit'); self.once()
        self.assertEqual(self.call('show','test')['state'],'failed')

    def test_tamper(self):
        self.submit(); self.model.write_text('tampered')
        # Start verifies the deployment itself, and therefore exits before claiming.
        self.call('work','--once',ok=False)
        self.assertEqual(self.call('show','test')['state'],'queued')

    def test_input_tamper(self):
        self.submit(); job=self.call('show','test')
        (self.root/'state'/job['directory']/'input.wav').write_text('tamper')
        self.once(); self.assertEqual(self.call('show','test')['state'],'failed')

    def test_invalid_and_truncated_wav(self):
        self.audio.write_bytes(self.audio.read_bytes()[:-2])
        self.call('submit',self.audio,ok=False)
        self.assertEqual(self.call('list'),[])

    def test_queue_limit(self):
        self.submit('one'); self.submit('two')
        self.assertEqual(self.call('submit',self.audio,'--key','three',ok=False)['error'],'queue_full')

    def test_timeout_retry_bounded(self):
        self.config['timeout_seconds']=.1
        self.submit(mode='sleep'); self.once()
        self.assertEqual(self.call('show','test')['state'],'queued')
        with sqlite3.connect(self.root/'state/queue.sqlite') as db: db.execute('UPDATE jobs SET available=0')
        self.once(); self.assertEqual(self.call('show','test')['state'],'failed')
        self.call('retry','test'); self.assertEqual(self.call('show','test')['max_attempts'],4)

    def test_legacy_identity_and_recovery(self):
        spec={k:self.config[k] for k in ('binary','model','binary_sha256','model_sha256','library_path','timeout_seconds','kv_budget_mib','prefill_chunk')}
        spec['max_new']=512
        legacy_id=hashlib.sha256((sha(self.audio)+json.dumps(spec,sort_keys=True)).encode()).hexdigest()[:32]
        job=self.call('submit',self.audio,'--max-new',512)
        self.assertEqual(job['id'],legacy_id)
        with sqlite3.connect(self.root/'state/queue.sqlite') as db:
            db.execute('UPDATE jobs SET spec=?,state=?,attempts=1',(json.dumps(spec,sort_keys=True),'running'))
        self.once(); job=self.call('show',legacy_id)
        self.assertEqual((job['state'],job['attempts']),('succeeded',2))

    def test_http_auth_and_validation(self):
        self.start_api()
        self.assertEqual(self.http('GET','/v1/jobs/test',auth=False)[0],401)
        self.assertEqual(self.http('GET','/v1/jobs/absent')[0],404)
        self.assertEqual(self.http('GET','/readyz')[0],503)
        self.assertEqual(self.http('POST','/v1/jobs',b'bad')[0],422)
        self.assertEqual(self.http('POST','/v1/jobs',self.audio.read_bytes(),extra={'Content-Type':'audio/mpeg'})[0],415)
        self.assertEqual(self.http('POST','/v1/jobs?max_new=-1',self.audio.read_bytes())[0],422)
        self.assertEqual(self.http('POST','/v1/jobs',b'x'*(1024**2+1))[0],413)

    def test_http_end_to_end(self):
        self.start_api(); data=self.audio.read_bytes()
        status,job=self.http('POST','/v1/jobs?max_new=512',data,extra={'Idempotency-Key':'api'})
        self.assertEqual(status,202)
        self.assertEqual(self.http('GET','/v1/jobs/api/result')[0],409)
        self.assertEqual(self.http('POST','/v1/jobs?max_new=512',data,extra={'Idempotency-Key':'api'})[0],200)
        self.once()
        status,value=self.http('GET','/v1/jobs/api/result')
        self.assertEqual(status,200); self.assertEqual(value['segments'][0]['text'],'hello')
        self.assertNotIn('spec',value); self.assertNotIn('directory',self.http('GET','/v1/jobs/api')[1])

    def test_concurrent_idempotency(self):
        self.start_api()
        def submit(_): return self.http('POST','/v1/jobs?max_new=512',self.audio.read_bytes(),extra={'Idempotency-Key':'same'})[0]
        with concurrent.futures.ThreadPoolExecutor(2) as pool: statuses=list(pool.map(submit,range(2)))
        self.assertEqual(sorted(statuses),[200,202]); self.assertEqual(len(self.call('list')),1)

    def test_interrupted_upload_cleanup(self):
        self.start_api()
        s=socket.create_connection(('127.0.0.1',self.port))
        s.sendall(('POST /v1/jobs HTTP/1.1\r\nHost: localhost\r\nAuthorization: Bearer '+self.token+'\r\nContent-Type: audio/wav\r\nContent-Length: 100000\r\n\r\n').encode()+b'partial')
        s.close()
        time.sleep(.3)
        self.assertEqual(self.call('list'),[])
        self.assertEqual(list((self.root/'state/api-uploads').iterdir()),[])

    def test_killed_worker_orphan_exclusion_and_recovery(self):
        self.config['timeout_seconds']=60
        self.submit(mode='sleep'); p=self.spawn('work')
        pid_file=Path(str(self.model)+'.pid')
        for _ in range(100):
            if pid_file.exists() and pid_file.read_text().strip(): break
            time.sleep(.05)
        self.assertTrue(pid_file.exists())
        child=int(pid_file.read_text())
        try:
            p.kill(); p.wait(5)
            # No systemd in this test: the orphan must retain the worker lock.
            self.call('work','--once',ok=False)
            os.killpg(child,signal.SIGKILL)
            time.sleep(.2)
            self.model.write_text('ok')
            self.config['model_sha256']=sha(self.model); self.save()
            # Retain the original job snapshot: model tampering must fail its retry.
            self.once()
            job=self.call('show','test')
            self.assertEqual((job['state'],job['attempts']),('failed',2))
        finally:
            try: os.killpg(child,signal.SIGKILL)
            except ProcessLookupError: pass

    def test_http_chunked_upload(self):
        self.start_api()
        status,job=self.http('POST','/v1/jobs?max_new=512',iter([self.audio.read_bytes()]))
        self.assertEqual(status,202)
        self.assertEqual(self.call('show',job['id'])['state'],'queued')

    def test_api_restart_keeps_queue(self):
        p=self.start_api()
        status,job=self.http('POST','/v1/jobs?max_new=512',self.audio.read_bytes())
        self.assertEqual(status,202)
        p.terminate(); p.wait(10); self.start_api()
        self.assertEqual(self.http('GET','/v1/jobs/'+job['id'])[1]['state'],'queued')
        self.once()
        self.assertEqual(self.http('GET','/v1/jobs/'+job['id']+'/result')[0],200)

    def test_worker_lock_and_stop(self):
        self.submit(mode='sleep'); p=self.spawn('work')
        for _ in range(100):
            if self.call('show','test')['state']=='running': break
            time.sleep(.05)
        self.call('work','--once',ok=False)
        p.terminate(); p.wait(10)
        self.assertEqual(self.call('show','test')['state'],'queued')
        self.assertFalse(self.call('health')['worker_alive'])

if __name__=='__main__': unittest.main(verbosity=2)
