"""Apply two Windows shutdown / buffer fixes to the pinned optional decoder checkout."""
from pathlib import Path
import sys
root = Path(sys.argv[1])
f = root / 'library/includes/backend/audio/faad-decoder.h'
s = f.read_text(encoding='utf8'); f.write_text(s.replace('alloca (2 * samples)', 'alloca (2 * sizeof(int16_t) * samples)'), encoding='utf8')
f = root / 'library/src/dab-processor.cpp'; s = f.read_text(encoding='utf8')
if 'threadHandle\t= std::thread' in s and 'myReader. setRunning (true);\n\tthreadHandle' not in s:
    s = s.replace('\trunning. store (true);\n\tmy_ficHandler. reset ();\n\tmyReader. setRunning (true);','\tmy_ficHandler. reset ();')
    s = s.replace('\tthreadHandle\t= std::thread','\trunning. store (true);\n\tmyReader. setRunning (true);\n\tthreadHandle\t= std::thread')
    s = s.replace('\t   sleep (1);\n\t   threadHandle. join ();','\t   if (threadHandle.joinable()) threadHandle.join();')
    f.write_text(s,encoding='utf8')
