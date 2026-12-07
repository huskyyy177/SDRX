from pathlib import Path
import ctypes as C
from ctypes import wintypes as W
import json,os,socket,subprocess,sys,time
from contextlib import ExitStack
out=Path(__file__).resolve().parent
sys.path[:0]=[str(out.parent/'rx-upgrade-20261203/python'),str(out/'stubs')]
import grpc
from websockets.sync.client import connect
import receiver_pb2 as pb, receiver_pb2_grpc as rpc
profile=out/'desktop-usb'; profile.mkdir(exist_ok=True)
(profile/'config.toml').write_bytes((out/'api-usb/config.toml').read_bytes())
with ExitStack() as ports:
    socks=[ports.enter_context(socket.socket()) for _ in range(2)]
    for s in socks:s.bind(('127.0.0.1',0))
    wsport,rpcport=[s.getsockname()[1] for s in socks]
exe=out/'stage/sdrx.exe'
startup=subprocess.STARTUPINFO(); startup.dwFlags|=subprocess.STARTF_USESHOWWINDOW; startup.wShowWindow=0
evidence={}
with (out/'desktop-client-process.log').open('wb') as log:
    p=subprocess.Popen([str(exe),'--config-dir',str(profile),'--ws-port',str(wsport),'--grpc-port',str(rpcport)],cwd=exe.parent,env=dict(os.environ,QT_QUICK_BACKEND='software'),stdout=log,stderr=log,startupinfo=startup)
    try:
        with grpc.insecure_channel('127.0.0.1:'+str(rpcport)) as channel:
            grpc.channel_ready_future(channel).result(timeout=8); stub=rpc.ReceiverStub(channel)
            def state():return stub.Execute(pb.Command(get_state=pb.Empty()),timeout=2)
            for i in range(60):
                s=state()
                if s.source=='rtl_usb' and s.receiving and s.channel_dbfs>-140:break
                time.sleep(.1)
            assert s.source=='rtl_usb' and s.receiving and s.frequency_hz==95000000 and s.dsp_backend=='avx2',s
            evidence.update(source=s.source,mode=s.mode,receiving=s.receiving,channel_dbfs=s.channel_dbfs,device_gain_db=s.device_gain_db)
            with connect('ws://127.0.0.1:'+str(wsport),open_timeout=3) as ws:
                ws.send(json.dumps({'tune':{'frequencyHz':'95100000'}}));changed=json.loads(ws.recv(timeout=2)); assert changed['frequencyHz']=='95100000' and state().frequency_hz==95100000
                stub.Execute(pb.Command(tune=pb.Tune(frequency_hz=95000000)),timeout=2)
                ws.send('{"getState":{}}'); assert json.loads(ws.recv(timeout=2))['frequencyHz']=='95000000'
                evidence['cross_transport_roundtrip_hz']=[95100000,95000000]
        # Close only this test subprocess's Qt main window, using the native close event.
        win=C.windll.user32; cbtype=C.WINFUNCTYPE(W.BOOL,W.HWND,W.LPARAM); handles=[]
        @cbtype
        def enum(handle,param):
            owner=W.DWORD(); win.GetWindowThreadProcessId(handle,C.byref(owner)); name=C.create_unicode_buffer(256)
            if owner.value==p.pid and win.GetWindowTextW(handle,name,len(name)) and name.value.startswith('SDRX'):handles.append(handle)
            return True
        win.EnumWindows(enum,0); assert handles, 'No Qt receiver window for test PID'
        win.PostMessageW.argtypes=(W.HWND,W.UINT,W.WPARAM,W.LPARAM);assert win.PostMessageW(handles[0],0x0010,0,0)
        evidence['closed']=p.wait(timeout=10); assert evidence['closed']==0
    finally:
        if p.poll() is None:p.terminate();p.wait(timeout=8)
(out/'desktop-api.json').write_text(json.dumps(evidence,indent=2));print(json.dumps(evidence,indent=2))
