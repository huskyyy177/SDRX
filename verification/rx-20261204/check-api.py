import hashlib, json, os, socket, subprocess, sys, time
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
out=Path(__file__).resolve().parent; root=out.parents[1]; sys.path.insert(0,str(out.parent/'rx-upgrade-20261203/python'))
import grpc
from grpc_tools import protoc
from websockets.sync.client import connect
from google.protobuf.json_format import MessageToDict
stubs=out/'stubs'; stubs.mkdir(exist_ok=True)
assert protoc.main(['grpc_tools.protoc','-I'+str(root/'api'),'--python_out='+str(stubs),'--grpc_python_out='+str(stubs),str(root/'api/receiver.proto')])==0
sys.path.insert(0,str(stubs)); import receiver_pb2 as pb, receiver_pb2_grpc as rpc
staged = '--stage' in sys.argv
profile = out/('staged-usb' if staged else 'api-usb'); profile.mkdir(exist_ok=True)
(profile/'config.toml').write_text("""schema_version=3
[source]
type='rtl_usb'
soapy_profile='rtl_usb'
device_args='driver=rtlsdr'
center_frequency=94770000.0
soapy_sample_rate=2048000.0
device_gain=19.1
hardware_agc=false
rtl_agc=false
bias_tee=false
[demod]
mode='WFM'
offset_hz=230000.0
bandwidth_hz=180000.0
[audio]
muted=true
squelch_enabled=false
deemphasis_us=50.0
""",encoding='utf-8')
reservations=[]
for i in range(3):
 s=socket.socket();s.bind(('127.0.0.1',0));reservations.append(s)
wsport,rpcport,rigport=[s.getsockname()[1] for s in reservations]; [s.close() for s in reservations]
endpoint='ws://127.0.0.1:'+str(wsport); target='127.0.0.1:'+str(rpcport)
app = (out/'stage' if staged else root/'build/bin/Release')/'sdrx.exe'
evidence = {'executable':str(app), 'sha256':hashlib.sha256(app.read_bytes()).hexdigest()}
with (out/('staged-api-usb.log' if staged else 'api-usb.log')).open('wb') as log:
 p=subprocess.Popen([str(app),'--headless','--config-dir',str(profile),'--rigctl-port',str(rigport),'--ws-port',str(wsport),'--grpc-port',str(rpcport),'--duration','15'],cwd=app.parent,stdout=log,stderr=log,creationflags=subprocess.CREATE_NO_WINDOW)
 try:
    with grpc.insecure_channel(target) as channel:
      grpc.channel_ready_future(channel).result(timeout=8); stub=rpc.ReceiverStub(channel)
      def state(): return stub.Execute(pb.Command(get_state=pb.Empty()),timeout=2)
      for _ in range(40):
        s=state()
        if s.receiving and s.channel_dbfs>-140:break
        time.sleep(.1)
      assert s.source=='rtl_usb' and s.receiving and s.frequency_hz==95000000 and s.dsp_backend=='avx2',s
      evidence['hardware']=MessageToDict(s,always_print_fields_with_no_presence=True)
      with connect(endpoint,open_timeout=3) as ws:
        def request(data): ws.send(json.dumps(data)); return json.loads(ws.recv(timeout=2))
        assert request({'id':'status','getState':{}})['id']=='status'
        assert s.calibration_available and not s.calibration_measuring and s.calibration_points==0
        assert 'error' in request({'measurePowerReference':{}})
        assert 'error' in request({'measurePowerReference':{'dbm':21}})
        started=stub.Execute(pb.Command(measure_power_reference=pb.PowerReference(dbm=-60)),timeout=2)
        assert started.calibration_measuring and 'error' in request({'measurePowerReference':{'dbm':-60}})
        # An antenna-only reception has unknown input level. Interrupt before saving any point.
        changed=request({'id':'set','tune':{'frequencyHz':'95100000'}}); assert changed['frequencyHz']=='95100000' and state().frequency_hz==95100000,changed
        interrupted=state(); assert not interrupted.calibration_measuring and interrupted.calibration_points==0
        evidence['calibration']={'available':s.calibration_available,'started':started.calibration_measuring,'cancelled_by_tune':not interrupted.calibration_measuring,'stored_points':interrupted.calibration_points}
        mode=stub.Execute(pb.Command(set_mode=pb.Mode(name='NFM',bandwidth_hz=12500)),timeout=2); assert mode.mode=='NFM' and request({'getState':{}})['bandwidthHz']==12500
        error=request({'id':'bad','selectVfo':{'index':15}}); assert error['id']=='bad' and 'error' in error,error
        ws.send('{'); malformed=json.loads(ws.recv(timeout=2)); assert 'error' in malformed
        assert 'error' in request({'tune':{'frequencyHz':0}})
        codes=[]
        for cmd,expected in [(pb.Command(),grpc.StatusCode.INVALID_ARGUMENT),(pb.Command(tune=pb.Tune(frequency_hz=-1)),grpc.StatusCode.INVALID_ARGUMENT),(pb.Command(set_mode=pb.Mode(name='garbage')),grpc.StatusCode.INVALID_ARGUMENT),(pb.Command(select_vfo=pb.Vfo(index=15)),grpc.StatusCode.FAILED_PRECONDITION)]:
          try: stub.Execute(cmd,timeout=2); raise AssertionError('unexpected success')
          except grpc.RpcError as e: assert e.code()==expected; codes.append(e.code().name)
        restored=stub.Execute(pb.Command(tune=pb.Tune(frequency_hz=95000000)),timeout=2); request({'setMode':{'name':'WFM','bandwidthHz':180000}})
        evidence.update(ws_tune=changed['frequencyHz'],grpc_mode=mode.mode,websocket_error=error,malformed=malformed,grpc_errors=codes)
      with ThreadPoolExecutor(max_workers=4) as pool:
        assert all(s.frequency_hz==95000000 for s in pool.map(lambda _:state(),range(20)))
      with connect(endpoint) as ws:
        ws.send('{"getState":{}}'); assert json.loads(ws.recv(timeout=2))['mode']=='WFM'; evidence['reconnected']=True
        with socket.create_connection(('127.0.0.1',rigport),timeout=2) as ham:
          ham.sendall(b'f\n'); assert ham.makefile('rb').readline().strip()==b'95000000'
        with connect(endpoint,origin='https://invalid.example') as foreign:
          from websockets.exceptions import ConnectionClosed
          try: foreign.recv(timeout=2); raise AssertionError('origin was accepted')
          except ConnectionClosed as e: assert e.code==1008; evidence['origin_close']=e.code
        assert p.wait(timeout=20)==0
        try: ws.recv(timeout=2); raise AssertionError('shutdown connection still open')
        except ConnectionClosed: pass
    evidence['parallel_reads']=20; evidence['exit_code']=p.returncode
 finally:
    if p.poll() is None: p.terminate();p.wait(timeout=8)
(out/('staged-api-results.json' if staged else 'api-results.json')).write_text(json.dumps(evidence,indent=2));print(json.dumps(evidence,indent=2))
