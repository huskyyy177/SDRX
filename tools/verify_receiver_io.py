"""Exercise the installed receiver over loopback, without using the operator's profile."""
import argparse
import json
import math
from pathlib import Path
import socket
import subprocess
import sys
import time

import grpc
from grpc_tools import protoc
import numpy as np


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('exe', type=Path)
    ap.add_argument('out', type=Path)
    ap.add_argument('--usb', action='store_true')
    ap.add_argument('--large-fft', action='store_true', help='Verify two 4M-point live windows; use with --usb')
    ap.add_argument('--cpu-fft', action='store_true', help='Disable cuFFT and verify the CPU path even on CUDA hosts')
    ap.add_argument('--require-origin', action='store_true', help='Check the mapping from stream blocks to source IQ and the recorded RF timeline')
    ns = ap.parse_args()
    if ns.large_fft and not ns.usb: ap.error('--large-fft requires the 1.024 MSa/s USB profile')
    exe, out = ns.exe.resolve(), ns.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    proto = exe.parent / 'api/receiver.proto'
    if not proto.exists():
        proto = Path(__file__).resolve().parents[1] / 'api/receiver.proto'
    assert protoc.main(['protoc', '-I'+str(proto.parent), '--python_out='+str(out), '--grpc_python_out='+str(out), str(proto)]) == 0
    sys.path.insert(0, str(out))
    import receiver_pb2 as pb
    from receiver_pb2_grpc import ReceiverStub
    kind='rtl_usb' if ns.usb else 'demo'
    profile=out/'profile'; profile.mkdir()
    udp=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
    udp.bind(('127.0.0.1',0)); udp.settimeout(4)
    (profile/'config.toml').write_text(f'''schema_version=3
recording_directory='{out.as_posix()}'
[source]
type='{kind}'
soapy_profile='rtl_usb'
device_args='driver=rtlsdr'
center_frequency=94770000.0
soapy_sample_rate=1024000.0
device_gain=29.0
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
[display]
fft_size={4194304 if ns.large_fft else 4096}
gpu_fft={'false' if ns.cpu_fft else 'true'}
[recording]
sigmf=true
udp_port={udp.getsockname()[1]}
pre_seconds=5
''',encoding='utf-8')
    ports=[socket.socket() for _ in range(3)]
    for s in ports: s.bind(('127.0.0.1',0))
    rpc,rig,rtl=[s.getsockname()[1] for s in ports]
    for s in ports: s.close()
    evidence={'exe':exe.name}
    with (out/'receiver.log').open('wb') as log:
        proc=subprocess.Popen([str(exe),'--headless','--config-dir',str(profile),'--grpc-port',str(rpc),'--rigctl-port',str(rig),'--rtl-server-port',str(rtl),'--duration','16'],cwd=exe.parent,stdout=log,stderr=log,creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))
        try:
            with grpc.insecure_channel(f'127.0.0.1:{rpc}') as channel:
                grpc.channel_ready_future(channel).result(timeout=8)
                rx=ReceiverStub(channel)
                def cmd(**kw): return rx.Execute(pb.Command(**kw),timeout=4)
                for _ in range(40):
                    state=cmd(get_state=pb.Empty())
                    if state.receiving: break
                    time.sleep(.1)
                assert state.source==kind and state.receiving, state
                for name,method in [('iq',rx.StreamIQ),('audio',rx.StreamAudio)]:
                    stream=method(pb.Empty(),timeout=5)
                    blocks=[next(stream) for _ in range(8)]; stream.cancel()
                    data=np.frombuffer(b''.join(b.pairs for b in blocks),dtype='<f4').reshape(-1,2)
                    rms=float(np.sqrt(np.mean(data.astype('float64')**2)))
                    assert math.isfinite(rms) and rms>0 and all(b.sequence==a.sequence+1 for a,b in zip(blocks,blocks[1:])),name
                    evidence[name]={'rate':blocks[0].sample_rate,'frames':len(data),'rms':rms,'center':blocks[0].center_hz}
                    if ns.require_origin:
                        origins=[block.origin for block in blocks]
                        assert all(o.HasField('source_index') and o.input_count>0 and o.input_rate==state.sample_rate
                                   and o.center_hz==evidence['iq']['center'] and o.rf_revision>0 for o in origins)
                        assert all(b.source_sequence==a.source_sequence+1 and b.source_index==a.source_index+a.input_count
                                   for a,b in zip(origins,origins[1:])), name
                        if name=='iq':
                            assert all(len(b.pairs)==8*b.origin.input_count for b in blocks)
                        evidence[name]['origin']={'first':origins[0].source_index,'input_rate':origins[0].input_rate,
                                                  'input_frames':sum(o.input_count for o in origins),'revision':origins[0].rf_revision,
                                                  'index_exact':all(o.index_exact for o in origins)}
                assert evidence['audio']['rate']==48000
                with socket.create_connection(('127.0.0.1',rtl),2) as sock, sock.makefile('rb') as wire:
                    header=wire.read(12); raw=wire.read(16384)
                    assert header[:4]==b'RTL0' and len(set(raw))>4
                    evidence['rtl_tcp_bytes']=len(raw)
                packets=[]
                for _ in range(24):
                    packet,peer=udp.recvfrom(1024)
                    assert peer[0]=='127.0.0.1' and 0<len(packet)<=960 and len(packet)%2==0
                    packets.append(packet)
                pcm=np.frombuffer(b''.join(packets),dtype='<i2').astype('float64')
                assert np.any(pcm!=0)
                evidence['udp']={'format':'s16le mono 48000','packets':len(packets),'frames':len(pcm),'rms':float(np.sqrt(np.mean(pcm**2)))}
                time.sleep(1.0)  # allow the pre-trigger ring to fill with real samples
                assert cmd(set_recording=pb.Recording(kind=pb.Recording.IQ,enabled=True)).recording_iq
                for ms in (230, 25):
                    state=cmd(set_option=pb.Option(key='audio.latency_ms',number=ms))
                    assert state.running and state.recording_iq
                evidence['live_monitor_targets_ms']=[230,25]
                time.sleep(2)
                assert not cmd(set_recording=pb.Recording(kind=pb.Recording.IQ,enabled=False)).recording_iq
                meta,=out.glob('*.sigmf-meta'); info=json.loads(meta.read_text()); n=meta.with_suffix('.sigmf-data').stat().st_size
                assert n>8000 and n%8==0 and info['global']['core:datatype']=='cf32_le'
                assert info['global']['core:sample_rate']==evidence['iq']['rate']
                assert n//8 > 2.4*evidence['iq']['rate'], 'No pre-trigger frames in the saved recording'
                state=cmd(get_state=pb.Empty())
                if ns.large_fft:
                    until=time.monotonic()+9
                    while (state.spectrum_frames<2 or state.fft_fps<=0) and time.monotonic()<until:
                        time.sleep(.15); state=cmd(get_state=pb.Empty())
                    assert state.fft_size==4194304 and state.spectrum_frames>=2 and state.spectrum_queue_dropped_samples==0, state
                    assert math.isclose(state.fft_fps, state.sample_rate/state.fft_size, rel_tol=.2), state
                    evidence['spectrum']={'points':state.fft_size,'frames':state.spectrum_frames,
                        'gpu_active':state.gpu_fft,'fps':state.fft_fps,
                        'queue_dropped_samples':state.spectrum_queue_dropped_samples,'mix_dropped_frames':state.mix_dropped_frames}
                if ns.cpu_fft: assert not state.gpu_fft and state.spectrum_frames>=2, state
                if ns.require_origin:
                    first=info['annotations'][0]
                    assert first['core:sample_start']==0
                    recorded=first['sdrx:rf']
                    assert recorded['revision']==evidence['iq']['origin']['revision']==evidence['audio']['origin']['revision']
                    assert recorded['source_index']<=evidence['iq']['origin']['first']
                    evidence['recorded_origin']={'first':recorded['source_index'],'events':len(info['annotations']),
                                                 'revision':recorded['revision'],'index_exact':recorded['source_index_exact']}
                    evidence['iq_boundaries']=state.iq_boundaries
                    evidence['dsp_resets']=state.dsp_resets
                    evidence['stale_iq_samples']=state.stale_iq_samples
                if ns.usb and ns.require_origin:
                    diagnostic=json.loads(state.device_check_json)
                    assert diagnostic['state']=='receiving' and diagnostic['driver']=='rtlsdr' and diagnostic['tuner']=='FC0013', diagnostic
                    assert abs(diagnostic['readbackRate']-1024000)<.1 and abs(diagnostic['loHz']-94770000)<.5
                    assert not diagnostic['biasT'] and not diagnostic['agc'], diagnostic
                    steps = diagnostic['referenceGainDb']
                    assert len(steps)==23 and steps==sorted(set(steps)) and (steps[0],steps[-1])==(-9.9,19.7), diagnostic
                    assert math.isclose(diagnostic['gainDb'],29.0) and math.isclose(diagnostic['tunerGainDb'],19.1), diagnostic
                    assert math.isclose(state.gain_stages_db['TUNER'],diagnostic['tunerGainDb']), diagnostic
                    assert not {'serial', 'path', 'location', 'deviceArgs'}.intersection(diagnostic)
                    assert state.HasField('last_block_utc_ms') and state.last_block_age_ms<1000
                    evidence['device_check']=diagnostic
                    evidence['skipped_windows']=state.skipped_fft_windows
                    evidence['writer_dropped_frames']=state.iq_writer_dropped_frames
                    evidence['control_wait_peak_ms']=state.control_wait_peak_ms
                    evidence['iq_queue_peak_bytes']=state.iq_peak_queue_bytes
                    evidence['preroll_catchup_ms']=state.iq_catchup_ms
                evidence['source_overflows']=state.source_overflows
                evidence.update(source=state.source,frequency_hz=state.frequency_hz,dbfs=state.channel_dbfs,stereo=state.primary_stereo_locked,dropped=state.dropped_samples,sigmf_frames=n//8)
                if ns.usb: assert state.frequency_hz==95000000 and evidence['iq']['rate']==1024000
                assert not cmd(set_receiving=pb.Switch(enabled=False)).running
            assert proc.wait(timeout=20)==0
        finally:
            if proc.poll() is None: proc.terminate(); proc.wait(timeout=10)
            udp.close()
    if ns.usb:
        evidence['fc0013_driver_identified']='FC0013' in (out/'receiver.log').read_text(encoding='utf-8',errors='replace')
        assert evidence['fc0013_driver_identified']
    replay=out/'playback'; replay.mkdir()
    center=info['captures'][0]['core:frequency']; rate=info['global']['core:sample_rate']
    (replay/'config.toml').write_text(f'''schema_version=3
[source]
type='sigmf'
file_type='sigmf'
wav_path='{meta.as_posix()}'
center_frequency={float(center)}
raw_center_frequency={float(center)}
sample_rate={float(rate)}
raw_sample_rate={float(rate)}
file_loop=true
[demod]
mode='WFM'
offset_hz={float(evidence['frequency_hz']-center)}
bandwidth_hz=180000.0
[audio]
muted=true
squelch_enabled=false
''',encoding='utf-8')
    with (out/'playback.log').open('wb') as log:
        child=subprocess.Popen([str(exe),'--headless','--config-dir',str(replay),'--grpc-port',str(rpc),'--rigctl-port',str(rig),'--duration','6'],cwd=exe.parent,stdout=log,stderr=log,creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))
        try:
            with grpc.insecure_channel(f'127.0.0.1:{rpc}') as channel:
                grpc.channel_ready_future(channel).result(timeout=6); rx=ReceiverStub(channel)
                state=rx.Execute(pb.Command(get_state=pb.Empty()),timeout=3); assert state.source=='file' and state.running
                stream=rx.StreamIQ(pb.Empty(),timeout=3); block=next(stream); stream.cancel()
                assert block.sample_rate==rate and block.center_hz==center
                stored=meta.with_suffix('.sigmf-data').read_bytes()
                byte_offset=stored.find(block.pairs)
                assert byte_offset>=0 and byte_offset%8==0, 'Replayed IQ differs from saved samples'
                audio=rx.StreamAudio(pb.Empty(),timeout=3); pair=next(audio); audio.cancel()
                samples=np.frombuffer(pair.pairs,dtype='<f4'); assert np.all(np.isfinite(samples)) and np.any(samples!=0)
                evidence['sigmf_replay']={'matching_iq_frames':len(block.pairs)//8,'matched_at_sample':byte_offset//8,'audio_frames':len(samples)//2,'sample_rate':block.sample_rate}
                assert not rx.Execute(pb.Command(set_receiving=pb.Switch(enabled=False)),timeout=3).running
            assert child.wait(timeout=10)==0
        finally:
            if child.poll() is None: child.terminate(); child.wait(timeout=10)
    (out/'results.json').write_text(json.dumps(evidence,indent=2),encoding='utf-8')
    print(json.dumps(evidence,indent=2))

if __name__=='__main__': main()
