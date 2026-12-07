"""Create the 2-second MPEG-TS/EPG desktop test fixture with FFmpeg."""
import argparse
from pathlib import Path
import subprocess


def crc32_mpeg(data):
    crc=0xffffffff
    for b in data:
        crc ^= b<<24
        for _ in range(8):
            crc=((crc<<1)^(0x04c11db7 if crc>>31 else 0))&0xffffffff
    return crc.to_bytes(4,'big')


def with_crc(table_id, body):
    length=len(body)+4
    table=bytes((table_id,0xb0 | (length>>8), length&255))+body
    return table+crc32_mpeg(table)


def desktop_app():
    def descriptor(tag, data):
        return bytes((tag,len(data)))+data
    base=b'https://example.org/broadcast/'
    name=b'SDRX guide'
    descriptors=(descriptor(0,bytes.fromhex('05 00 00 01 01 01 60 01 07'))+
                 descriptor(1,b'eng'+bytes([len(name)])+name)+
                 descriptor(2,b'\x00\x03\x07'+bytes([len(base)])+base+b'\0')+
                 descriptor(0x15,b'guide/index.html'))
    app=bytes.fromhex('00 00 00 01 00 01 02')+bytes((0xf0,len(descriptors)))+descriptors
    return with_crc(0x74,bytes.fromhex('00 10 c1 00 00 f0 00')+bytes((0xf0,len(app)))+app)


def generate(ffmpeg, output):
    ts=subprocess.check_output([ffmpeg,'-v','error','-f','lavfi','-i','testsrc2=s=160x96:r=10','-t','2.8',
        '-c:v','mpeg2video','-b:v','140k','-metadata','service_name=SDRX TV','-metadata','service_provider=SDRX',
        '-mpegts_service_id','1','-f','mpegts','-'])
    title=b'Bench pattern'; summary=b'SDRX colour bars'
    desc=b'eng'+bytes([len(title)])+title+bytes([len(summary)])+summary
    descriptors=bytes([0x4d,len(desc)])+desc
    event=bytes.fromhex('00 01 ee 70 12 00 00 00 30 00')+bytes([0x80,len(descriptors)])+descriptors
    section=bytes.fromhex('00 01 c1 00 00 00 01 00 01 00 4e')+event
    table=bytes([0x4e,0xb0,len(section)+4])+section
    payload=b'\0'+table+crc32_mpeg(table)
    with output.open('wb') as out:
        repeat=0
        for pos in range(0,len(ts),188):
            pkt=ts[pos:pos+188]
            pid=((pkt[1]&31)<<8) | pkt[2]
            if pid==0x1000 and pkt[1]&64 and pkt[3]&0x30==0x10 and pkt[4:6]==b'\0\x02':
                # Add an application-signalling ES to FFmpeg's single-packet PMT.
                end=5+3+(((pkt[6]&15)<<8)|pkt[7])-4
                body=pkt[8:end]+bytes.fromhex('05 e1 11 f0 05 6f 03 00 10 e0')
                pkt=(pkt[:5]+with_crc(2,body)).ljust(188,b'\xff')
            out.write(pkt)
            if pos//188%128==0 or pid==0x1000:
                for table_pid,psi in [(0x12,payload),(0x111,b'\0'+desktop_app())]:
                    hdr=bytes((0x47,0x40 | (table_pid>>8),table_pid&255,0x10 | (repeat&15)))
                    out.write((hdr+psi).ljust(188,b'\xff'))
                repeat+=1


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--ffmpeg', default='ffmpeg')
    parser.add_argument('--output', type=Path, default=Path(__file__).resolve().parents[1]/'demo/television.ts')
    args=parser.parse_args()
    generate(args.ffmpeg,args.output)
