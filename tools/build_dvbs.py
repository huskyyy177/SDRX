"""Build the two optional DVB-S transport stream helpers with MinGW-w64."""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
REV = 'e6416aa323fdfa553b7cb1420c3291acaeb7b65a'
SHA = '45c34656873497ffd7b325f0277d768d8c6ffd6c4760db8da40149a1902508c3'


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--archive-cache', type=Path)
    ap.add_argument('--compiler',default='g++')
    ap.add_argument('--s2', action='store_true', help='build the DVB-S2 helpers using the internal LDPC decoder')
    args = ap.parse_args()
    rev, sha, suffix = REV, SHA, 'dvbs'
    if args.s2:
        rev, sha, suffix = ('84c59e1c7a1a79338d5722d63f28640cc9d350f3',
                            '47377b0b2b28c949477245af3a3f087009ac64a9e110602bbcf8f1a10a6a86db','dvbs2')
    output = ROOT/'build/dvb-modem'
    output.mkdir(parents=True,exist_ok=True)
    cache = args.archive_cache or output
    cache.mkdir(parents=True,exist_ok=True)
    archive = cache/('leansdr-s2.tar.gz' if args.s2 else 'leansdr.tar.gz')
    if not archive.exists():
        urllib.request.urlretrieve(f'https://codeload.github.com/pabr/leansdr/tar.gz/{rev}',archive)
    with archive.open('rb') as f:
        if hashlib.file_digest(f,'sha256').hexdigest()!=sha:
            raise ValueError('Unexpected LeanSDR source hash')
    with tarfile.open(archive) as t:
        t.extractall(output,filter='data')
    src=output/('leansdr-'+rev)/'src'
    # Piped stdin is blocking; the optional nonblocking fill mode is unused on Windows.
    generic=src/'leansdr/generic.h'
    text=generic.read_text('utf8'); start=text.index('    int flags = fcntl'); end=text.index('    filler = new T(_filler);',start)
    generic.write_text(text[:start]+'    fail("Nonblocking input unavailable");\n'+text[end:],'utf8')
    # A Windows pipe read may return any number of bytes. Feed the scheduler in
    # whole, fixed-size chunks so symbol acquisition does not depend on OS timing.
    text=generic.read_text('utf8')
    old='ssize_t nr = read(fdin, out.wr(), size);'
    new='''const size_t want = size < 4096*sizeof(T) ? size : 4096*sizeof(T);
    ssize_t nr = 0;
    while (size_t(nr) < want) {
        ssize_t n = read(fdin, (char*)out.wr()+nr, want-nr);
        if (n <= 0) { if (nr==0) nr=n; break; } nr+=n;
    }'''
    generic.write_text(text.replace(old,new),'utf8')
    framework=src/'leansdr/framework.h'
    framework.write_text(framework.read_text('utf8').replace('buf(new T[size])','buf(new T[size]{})'),'utf8')
    if args.s2:
        sdr = src/'leansdr/sdr.h'
        sdr.write_text(sdr.read_text('utf8').replace('exp10f(-mer/20)', 'powf(10.f,-mer/20)'), 'utf8')
        # This private helper uses only stdin/stdout and its built-in FEC decoder.
        header = src/'leansdr/dvbs2.h'
        body = header.read_text('utf8')
        first = body.index('{',body.index('void spawn_helper('))+1
        last = body.index('\n    }',first)
        header.write_text(body[:first]+' fail("External LDPC helper unavailable");'+body[last:],'utf8')
        app = src/'apps/leandvb.cc'
        body = app.read_text('utf8').replace('#include "leansdr/network.h"','')
        body = body.replace('new udp_output<tspacket>(sch, *p_tspackets, cfg.udp_dst, 7);','fail("Only TS file output is enabled");')
        first = body.index('    if ( cfg.input_pipe ) {')
        last = body.index('\n    }',first)+6
        app.write_text(body[:first]+'    if (cfg.input_pipe) fail("Pipe resizing unavailable");'+body[last:],'utf8')
    for file,helper in [('leandvb',f'sdrx_{suffix}_rx'),('leandvbtx',f'sdrx_{suffix}_tx')]:
        app=src/f'apps/{file}.cc'
        text='#include <io.h>\n#include <fcntl.h>\n#include <cstdlib>\nstatic double drand48() {return double(std::rand())/(double(RAND_MAX)+1);}\n'+app.read_text('utf8')
        i=text.index('{',text.index('int main('))+1
        text=text[:i]+'\n  _setmode(0,_O_BINARY); _setmode(1,_O_BINARY);'+text[i:]
        if file=='leandvbtx':
            text=text.replace('file_reader<tspacket> r_stdin(&sch, 0, p_tspackets);','file_reader<tspacket> r_stdin(&sch, 0, p_tspackets);\n  r_stdin.loop = true;')
        app.write_text(text,'utf8')
        subprocess.run([args.compiler,*(['-DLEANSDR_EXTENSIONS'] if args.s2 else []),'-std=gnu++17','-O2','-ftrivial-auto-var-init=zero','-static',f'-DVERSION="{rev[:12]}"','-I'+str(src),str(app),'-o',str(output/(helper+'.exe'))],check=True)
        print(helper)

if __name__=='__main__':
    main()
