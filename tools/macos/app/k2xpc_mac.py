#!/usr/bin/python3
# K2XPC's game build on the player's Mac, run by the K2XPC app (tools/macos/app/launcher.m; docs/MACOS.md, "The app").
# The macOS counterpart of game_build.cpp and of the scanning in launcher.cpp: it finds the player's game in a folder, converts the
# game code from their EBOOT, compiles it with Apple's Command Line Tools, links kz2 against the runtime the app carries (sdk/lib),
# collects the shaders and prepares the pipelines. Everything it writes goes to ~/Library/Application Support/K2XPC.
# Python 3.9 (the Command Line Tools' own), standard library only.
#   k2xpc_mac.py state FOLDER            JSON: what was found, whether the game is built for it
#   k2xpc_mac.py build FOLDER [--jobs N] lines: STAGE name, PROGRESS done total, ERROR text, DONE
#   k2xpc_mac.py launch FOLDER           JSON: the game app, its arguments and environment
import concurrent.futures, hashlib, json, os, re, shutil, signal, struct, subprocess, sys, threading, time

R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))          # the app's Resources
DATA = os.path.expanduser('~/Library/Application Support/K2XPC')
GAME_APP = os.path.join(DATA, 'K2XPC Game.app')
FRAMEWORKS = 'CoreFoundation CoreText CoreGraphics VideoToolbox CoreMedia CoreVideo AudioToolbox CoreAudio AppKit QuartzCore Metal ImageIO'.split() # cmake/macos.cmake
DYLIBS = ['libSDL3.0.dylib', 'libvulkan.1.dylib', 'libMoltenVK.dylib']
GAMES = {'BCES00081': 'European', 'BCUS98116': 'USA', 'BCAS20066': 'Asian'}   # game_build.h, kGameVersions

def required():   # written by make_app.sh from game_build.h: kGameRequired's segments, kShaderTranslator
    with open(os.path.join(R, 'sdk', 'required.txt')) as f: d = dict(l.strip().split('=', 1) for l in f if '=' in l)
    return d['segments_sha256'], d['shader_translator']

# ---- the player's files (launcher.cpp)
def there(p): return os.path.exists(p)
def subdirs(d):
    try: return sorted(os.path.join(d, n) for n in os.listdir(d) if not n.startswith('.') and os.path.isdir(os.path.join(d, n)))
    except OSError: return []
def read_sfo(p):
    try:
        with open(p, 'rb') as f: d = f.read()
        if d[:4] != b'\0PSF': return {}
        keys, data, n = struct.unpack_from('<III', d, 8); o = {}
        for i in range(n):
            ko, fmt, ln, mx, do = struct.unpack_from('<HHIII', d, 20 + i * 16)
            k = d[keys + ko:d.index(b'\0', keys + ko)].decode('latin-1')
            if fmt in (0x0204, 0x0004): o[k] = d[data + do:data + do + ln].split(b'\0')[0].decode('utf-8', 'replace')
        return o
    except (OSError, ValueError, struct.error): return {}
def update_has_data(u):   # game_build.h: 1.28's data
    d = os.path.join(u, 'USRDIR')
    if not there(os.path.join(d, 'added_data_ps3.psarc')): return False
    try: return any(n.endswith('.pspatch') for n in os.listdir(os.path.join(d, 'patch_data_ps3')))
    except OSError: return False
def may_be_update(f):
    u = os.path.join(f, 'USRDIR')
    return os.path.basename(f) != 'PS3_GAME' and os.path.isdir(u) and not there(os.path.join(u, 'data_ps3.psarc')) and any(there(os.path.join(u, n)) for n in ('EBOOT.elf', 'EBOOT.BIN', 'added_data_ps3.psarc', 'patch_data_ps3'))
def eboot_check(p):   # game_build.cpp: the SHA-256 of the entry and every loaded segment
    try:
        with open(p, 'rb') as f: d = f.read()
    except OSError: return 'missing', None
    if d[:4] == b'SCE\0': return 'encrypted', None
    if len(d) < 64 or d[:4] != b'\x7fELF' or d[4] != 2: return 'not_elf', None
    h = hashlib.sha256(d[24:32]); ph, = struct.unpack_from('>Q', d, 32); n, = struct.unpack_from('>H', d, 56)
    for i in range(n):
        p0 = ph + i * 56
        if p0 + 56 > len(d): return 'not_elf', None
        typ, = struct.unpack_from('>I', d, p0); off, = struct.unpack_from('>Q', d, p0 + 8); fsz, = struct.unpack_from('>Q', d, p0 + 32)
        if typ != 1: continue
        if off + fsz > len(d): return 'not_elf', None
        h.update(d[p0 + 16:p0 + 24] + d[p0 + 32:p0 + 48]); h.update(d[off:off + fsz])
    s = h.hexdigest(); return ('ok' if s == required()[0] else 'other_copy'), s
def pack_check(p):    # game_build.h: whole, encrypted or damaged
    try:
        with open(p, 'rb') as f: h = f.read(32)
    except OSError: return 'damaged'
    if len(h) < 32: return 'damaged'
    if h[:3] == b'NPD' or h[:3] == b'SCE': return 'encrypted'
    return 'whole' if h[:4] == b'PSAR' else 'damaged'

def scan(folder):
    discs, updates, packs, locked = [], [], {}, {}
    def walk(d, depth):
        for x in subdirs(d):
            n = os.path.basename(x)
            if n == 'PS3_GAME':
                if there(os.path.join(x, 'PARAM.SFO')) and os.path.isdir(os.path.join(x, 'USRDIR')): discs.append(d)
                continue
            if n == 'USRDIR': continue
            if may_be_update(x): updates.append(x); continue
            if depth < 4: walk(x, depth + 1)
    def find_dlc(d, depth):
        try: names = os.listdir(d)
        except OSError: return
        for n in names:
            m = re.fullmatch(r'dlc_([1-9])_data_ps3\.psarc(\..*)?', n.lower()); f = os.path.join(d, n)
            if not m or not os.path.isfile(f): continue
            k = int(m.group(1)); st = pack_check(f)
            if st == 'whole': packs.setdefault(k, f)
            elif st == 'encrypted': locked.setdefault(k, f)
        for x in subdirs(d):
            n = os.path.basename(x)
            if n == 'PS3_GAME': find_dlc(os.path.join(x, 'USRDIR'), 0)
            elif n == 'USRDIR': find_dlc(x, 0)
            elif depth > 0: find_dlc(x, depth - 1)
    folder = os.path.abspath(os.path.expanduser(folder))
    if os.path.basename(folder) == 'PS3_GAME': folder = os.path.dirname(folder)
    if may_be_update(folder): updates.append(folder)
    walk(folder, 1); find_dlc(folder, 4)
    o = {'folder': folder, 'disc': None, 'title_id': None, 'region': None, 'archive': None, 'eboot': None, 'eboot_state': 'missing', 'eboot_folder': None, 'data_folder': None, 'packs': {}, 'locked_packs': sorted(locked), 'problems': []}
    for d in discs:   # a disc K2XPC knows first
        t = read_sfo(os.path.join(d, 'PS3_GAME', 'PARAM.SFO')).get('TITLE_ID', '')
        if o['disc'] is None or (t in GAMES and o['title_id'] not in GAMES): o['disc'], o['title_id'] = d, t
    if o['disc']:
        o['region'] = GAMES.get(o['title_id']); a = os.path.join(o['disc'], 'PS3_GAME', 'USRDIR', 'data_ps3.psarc'); o['archive'] = a
        try:
            with open(a, 'rb') as f: head = f.read(4)
            if head != b'PSAR': o['problems'].append('data_ps3.psarc is still encrypted or damaged: ' + a if head else 'data_ps3.psarc is empty: ' + a)
        except OSError: o['problems'].append('data_ps3.psarc is missing: ' + a)
    else: o['problems'].append('no disc found: a folder holding PS3_GAME')
    rank = {'ok': 0, 'other_copy': 1, 'not_elf': 2, 'encrypted': 3, 'missing': 4}
    for u in updates:
        for n in ('EBOOT.elf', 'EBOOT.BIN'):
            e = os.path.join(u, 'USRDIR', n)
            if not there(e): continue
            if read_sfo(os.path.join(u, 'PARAM.SFO')).get('TITLE_ID') not in GAMES and not 15 << 20 <= os.path.getsize(e) <= 18 << 20: continue   # another game's EBOOT is not read
            st, _ = eboot_check(e)
            if rank[st] < rank[o['eboot_state']]: o['eboot'], o['eboot_state'], o['eboot_folder'] = e, st, u
        if update_has_data(u) and (o['data_folder'] is None or u == o['eboot_folder']): o['data_folder'] = u
    if o['eboot_folder'] and update_has_data(o['eboot_folder']): o['data_folder'] = o['eboot_folder']
    say = {'missing': "no update 1.29 found: a folder with USRDIR/EBOOT.elf, decrypted", 'encrypted': 'the EBOOT is still encrypted: decrypt it to USRDIR/EBOOT.elf with your own tools (K2XPC never decrypts)',
           'not_elf': 'the EBOOT is not a PS3 executable', 'other_copy': 'this EBOOT is not update 1.29 of Killzone 2 (BCES00081, BCUS98116 or BCAS20066)'}
    if o['eboot_state'] != 'ok': o['problems'].append(say[o['eboot_state']] + ('' if o['eboot_state'] == 'missing' else ': ' + o['eboot']))
    if not o['data_folder']: o['problems'].append("update 1.28's data is missing: USRDIR/added_data_ps3.psarc and USRDIR/patch_data_ps3")
    o['packs'] = {str(k): v for k, v in sorted(packs.items())}
    return o

# ---- 1.29 and 1.28 together where the game can use them (launcher.cpp, combine): links in DATA/update/<TITLE_ID>, the player's folders unchanged
def update_sfo(title_id):
    v = [('APP_VER', '01.29'), ('CATEGORY', 'GD'), ('TITLE', 'Killzone\u00ae2'), ('TITLE_ID', title_id), ('VERSION', '01.00')]; index = keys = data = b''
    for k, x in v:
        x = x.encode(); room = (len(x) + 4) & ~3
        index += struct.pack('<HHIII', len(keys), 0x0204, len(x) + 1, room, len(data)); keys += k.encode() + b'\0'; data += x + b'\0' * (room - len(x))
    while len(keys) % 4: keys += b'\0'
    return b'\0PSF\1\1\0\0' + struct.pack('<III', 20 + len(v) * 16, 20 + len(v) * 16 + len(keys), len(v)) + index + keys + data
def update_folder(s):
    u, e, data = s['eboot_folder'], s['eboot'], s['data_folder']
    sfo_id = read_sfo(os.path.join(u, 'PARAM.SFO')).get('TITLE_ID', '')
    if data == u and os.path.basename(e) == 'EBOOT.elf' and sfo_id == s['title_id']: return u   # as a PS3 leaves it: used as it is
    out = os.path.join(DATA, 'update', s['title_id'] or 'BCES00081'); shutil.rmtree(out, ignore_errors=True); files = []
    if data != u:
        top = os.path.join(data, 'USRDIR')
        for n in ('added_data_ps3.psarc', 'patch_data_ps3'):
            p = os.path.join(top, n)
            if os.path.isfile(p): files.append((p, os.path.join(out, 'USRDIR', n)))
            else:
                for root, _, fs in os.walk(p):
                    for f in fs: files.append((os.path.join(root, f), os.path.join(out, 'USRDIR', os.path.relpath(os.path.join(root, f), top))))
    for root, _, fs in os.walk(u):
        for f in fs:
            rel = os.path.relpath(os.path.join(root, f), u)
            if f.startswith('.') or f == 'EBOOT.BIN' or rel == os.path.join('USRDIR', 'EBOOT.elf') or rel == 'PARAM.SFO': continue
            files.append((os.path.join(root, f), os.path.join(out, rel)))
    files.append((e, os.path.join(out, 'USRDIR', 'EBOOT.elf')))
    for a, b in files:   # 1.29's own files win over 1.28's of the same name: they come later
        os.makedirs(os.path.dirname(b), exist_ok=True)
        if os.path.lexists(b): os.remove(b)
        os.symlink(a, b)
    with open(os.path.join(out, 'PARAM.SFO'), 'wb') as f: f.write(update_sfo(s['title_id'] or 'BCES00081'))
    return out

# ---- the build
def tools_ok():
    try: return subprocess.run(['/usr/bin/xcrun', '--find', 'clang++'], capture_output=True, timeout=60).returncode == 0
    except (OSError, subprocess.TimeoutExpired): return False
def stamp(segments):   # what the game was built from: the EBOOT's segments, everything this app builds with, the compiler
    h = hashlib.sha256(segments.encode())
    for top in ('sdk', 'tools'):
        for root, dirs, fs in sorted(os.walk(os.path.join(R, top))):
            dirs.sort()
            for f in sorted(fs):
                if f.endswith('.pyc'): continue
                p = os.path.join(root, f); h.update(os.path.relpath(p, R).encode())
                with open(p, 'rb') as x: h.update(x.read())
    h.update(subprocess.run(['/usr/bin/xcrun', 'clang++', '--version'], capture_output=True).stdout)
    return h.hexdigest()
def shaders_ready(s):
    gpu = os.path.join(DATA, 'gpu')
    try:
        with open(os.path.join(gpu, 'translator.txt')) as f: tr = f.read().strip()
    except OSError: return False
    return tr == required()[1] and there(os.path.join(DATA, 'shaders', 'programs.bin')) and there(os.path.join(gpu, 'pipelines.bin')) and packs_prepared(s)
def packs_prepared(s):
    want = [k + ':' + str(os.path.getsize(f)) for k, f in s['packs'].items()]
    try:
        with open(os.path.join(DATA, 'shaders', 'packs.txt')) as f: have = f.read().split()
    except OSError: have = []
    return all(w in have or w + '!' in have for w in want)
def built(s):
    if s['eboot_state'] != 'ok' or not there(os.path.join(GAME_APP, 'Contents', 'MacOS', 'kz2')): return False
    try:
        with open(os.path.join(DATA, 'game.stamp')) as f: old = f.read().strip()
    except OSError: return False
    return old == stamp(eboot_check(s['eboot'])[1]) and shaders_ready(s)
def auto_jobs():   # game_build.cpp: about 1.5 GB for each compiler of the largest files
    cpus = os.cpu_count() or 1
    try: mem = int(subprocess.run(['/usr/sbin/sysctl', '-n', 'hw.memsize'], capture_output=True, text=True).stdout) >> 20
    except ValueError: mem = 8192
    return max(1, min(cpus, (mem - 4096) // 1536))

def say(*a): print(*a, flush=True)
class Failed(Exception): pass
def run(cmd, log, progress=None):
    with open(log, 'w') as out:
        p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace')
        for line in p.stdout:
            out.write(line)
            if progress: progress(line)
        p.wait()
    if p.returncode:
        with open(log) as f: t = f.read()[-1500:]
        raise Failed('%s failed (%d):\n%s' % (os.path.basename(cmd[0] if cmd[0] != '/usr/bin/python3' else cmd[3]), p.returncode, t))

def build(folder, jobs):
    s = scan(folder)
    if s['problems']: raise Failed('\n'.join(s['problems']))
    if not tools_ok(): raise Failed("Apple's Command Line Tools are needed: install them (xcode-select --install), then build again")
    workers = jobs or os.cpu_count() or 1; jobs = jobs or auto_jobs()
    os.makedirs(DATA, exist_ok=True); work = os.path.join(DATA, 'build'); shutil.rmtree(work, ignore_errors=True)
    ppu, spu, obj = (os.path.join(work, n) for n in ('ppu', 'spu', 'obj'))
    for d in (ppu, spu, obj): os.makedirs(d)
    upd = update_folder(s); eboot = os.path.join(upd, 'USRDIR', 'EBOOT.elf') if upd != s['eboot_folder'] else s['eboot']
    py = ['/usr/bin/python3', '-E', '-s']
    say('STAGE converting the game code'); run([os.path.join(R, 'tools', 'ppurecomp'), eboot, ppu, os.path.join(R, 'tools', 'hooks.txt'), '--jobs', str(workers)], os.path.join(work, 'ppurecomp.log'))
    say('STAGE converting the SPU programs'); run(py + [os.path.join(R, 'tools', 'spurecomp', 'spurecomp.py'), eboot, spu, '--jobs', str(workers)], os.path.join(work, 'spurecomp.log'))

    # compile: the flags of cmake/macos.cmake (Release); clang's own headers and the SDK's, nothing of Homebrew
    common = ['/usr/bin/xcrun', 'clang++', '-std=c++20', '-O2', '-DNDEBUG', '-march=x86-64-v3', '-ffp-contract=off', '-fno-strict-aliasing', '-fno-math-errno', '-fno-exceptions', '-fno-rtti',
              '-DKZ_GAME_DLL', '-I' + os.path.join(R, 'sdk', 'include'), '-mmacosx-version-min=14.4', '-Wno-duplicate-decl-specifier', '-Wno-unused-label', '-Wno-unused-variable',
              '-Xclang', '-fno-split-cold-code']   # Apple's clang splits cold code into .cold functions by default, and a [[clang::musttail]] moved there cannot be one (docs/MACOS.md)
    ppu_flags = common + ['-fno-slp-vectorize', '-I' + ppu]
    spu_flags = common + ['-frounding-math', '-fdenormal-fp-math=preserve-sign']
    say('STAGE compiling')
    pch = os.path.join(work, 'ppu_funcs.pch')
    run(ppu_flags + ['-x', 'c++-header', os.path.join(ppu, 'ppu_funcs.h'), '-o', pch], os.path.join(work, 'pch.log'))
    units = [(os.path.join(ppu, f), ppu_flags + ['-include-pch', pch], os.path.join(obj, 'ppu_' + f[:-4] + '.o')) for f in os.listdir(ppu) if f.endswith('.cpp')]
    units += [(os.path.join(spu, f), spu_flags, os.path.join(obj, 'spu_' + f[:-4] + '.o')) for f in os.listdir(spu) if f.endswith('.cpp')]
    units.append((os.path.join(R, 'sdk', 'game', 'game_module.cpp'), ppu_flags, os.path.join(obj, 'game_module.o')))
    if len(units) < 100: raise Failed('the converters wrote too little (%d files)' % len(units))
    units.sort(key=lambda u: -os.path.getsize(u[0]))   # the largest first, so that none is left alone at the end
    done = [0]; lock = threading.Lock(); bad = []
    def one(u):
        if bad: return
        src, flags, o = u
        r = subprocess.run(flags + ['-c', src, '-o', o], capture_output=True, text=True, errors='replace')
        with lock:
            if r.returncode: bad.append('compiling %s failed:\n%s' % (os.path.basename(src), r.stderr[-1500:])); return
            done[0] += 1; say('PROGRESS %d %d' % (done[0], len(units)))
    say('PROGRESS 0 %d' % len(units))
    with concurrent.futures.ThreadPoolExecutor(jobs) as ex: list(ex.map(one, units))
    if bad: raise Failed(bad[0])

    say('STAGE linking')
    lib = os.path.join(R, 'sdk', 'lib'); rsp = os.path.join(work, 'link.rsp')
    with open(rsp, 'w') as f: f.write('\n'.join('"%s"' % u[2] for u in units))
    exe = os.path.join(work, 'kz2')
    fw = [x for n in FRAMEWORKS for x in ('-framework', n)]
    run(['/usr/bin/xcrun', 'clang++', '-o', exe, '@' + rsp, '-Wl,-force_load,' + os.path.join(lib, 'libkz_rt.a'), os.path.join(lib, 'libkz_gpu.a'),
         os.path.join(lib, 'libSDL3.0.dylib'), os.path.join(lib, 'libvulkan.1.dylib')] + fw + ['-Wl,-stack_size,0x1000000', '-Wl,-rpath,@executable_path', '-mmacosx-version-min=14.4'], os.path.join(work, 'link.log'))
    new = GAME_APP + '.new'; shutil.rmtree(new, ignore_errors=True)
    shutil.copytree(os.path.join(R, 'game'), new, symlinks=True)   # Info.plist and icon
    mac = os.path.join(new, 'Contents', 'MacOS'); os.makedirs(mac, exist_ok=True); shutil.copy2(exe, os.path.join(mac, 'kz2'))
    for n in DYLIBS + ['MoltenVK_icd.json']: shutil.copy2(os.path.join(lib, n), os.path.join(mac, n))
    subprocess.run(['/usr/bin/codesign', '--force', '--deep', '-s', '-', new], capture_output=True)
    shutil.rmtree(GAME_APP, ignore_errors=True); os.rename(new, GAME_APP)
    shutil.rmtree(ppu, ignore_errors=True); shutil.rmtree(spu, ignore_errors=True); shutil.rmtree(obj, ignore_errors=True)   # some 300 MB

    say('STAGE collecting the shaders')
    programs, gpu = os.path.join(DATA, 'shaders', 'programs.bin'), os.path.join(DATA, 'gpu')
    os.makedirs(os.path.dirname(programs), exist_ok=True); os.makedirs(gpu, exist_ok=True)
    patches = os.path.join(upd, 'USRDIR', 'patch_data_ps3'); packs = [x for k, f in s['packs'].items() for x in ('--pack', k, f)]
    run(py + [os.path.join(R, 'tools', 'shaders', 'prepare.py'), s['archive'], eboot, os.path.join(R, 'sdk', 'shaders', 'pipelines.k2x'), programs, gpu, '--jobs', str(max(1, workers - 1))]
        + (['--patches', patches] if os.path.isdir(patches) else []) + packs, os.path.join(work, 'shaders.log'))
    say('STAGE preparing the shaders for this Mac')
    try:
        with open(os.path.join(gpu, 'translator.txt')) as f: tr = f.read().strip()
    except OSError: tr = ''
    if tr != required()[1]:
        for n in ('driver_cache.bin', 'translator.txt'):
            if there(os.path.join(gpu, n)): os.remove(os.path.join(gpu, n))
    def counted(line):
        m = re.match(r'prepared (\d+) of (\d+)', line)
        if m: say('PROGRESS %s %s' % m.groups())
    run([os.path.join(GAME_APP, 'Contents', 'MacOS', 'kz2'), '--prepare-shaders', gpu, programs, str(workers)], os.path.join(work, 'pipelines.log'), counted)
    with open(os.path.join(gpu, 'translator.txt'), 'w') as f: f.write(required()[1] + '\n')
    with open(os.path.join(DATA, 'game.stamp'), 'w') as f: f.write(stamp(eboot_check(eboot)[1]) + '\n')
    shutil.rmtree(work, ignore_errors=True)
    say('DONE')

def launch(folder):
    s = scan(folder); upd = update_folder(s) if not s['problems'] else None
    eboot = os.path.join(upd, 'USRDIR', 'EBOOT.elf') if upd and upd != s['eboot_folder'] else s['eboot']
    user = os.path.join(DATA, 'userdata'); os.makedirs(user, exist_ok=True)
    env = {'KZ_DISC': s['disc'] or '', 'KZ_PROGRAMS': os.path.join(DATA, 'shaders', 'programs.bin'), 'KZ_GPU_CACHE': os.path.join(DATA, 'gpu'),
           'KZ_BUGS': os.path.join(user, 'bug_reports'), 'KZ_LOG': os.path.join(user, 'last_run.log')}
    for k, f in s['packs'].items(): env['KZ_DLC_' + k] = f
    return {'app': GAME_APP, 'args': [eboot or '', user], 'env': env, 'problems': s['problems']}

def main():
    if len(sys.argv) < 3: print(__doc__ or open(__file__).read().split('import', 1)[0]); return 2
    cmd, folder = sys.argv[1], sys.argv[2]
    if cmd == 'state':
        s = scan(folder); s['tools'] = tools_ok(); s['built'] = not s['problems'] and built(s); s['data'] = DATA; print(json.dumps(s)); return 0
    if cmd == 'launch': print(json.dumps(launch(folder))); return 0
    if cmd == 'build':
        jobs = int(sys.argv[sys.argv.index('--jobs') + 1]) if '--jobs' in sys.argv else 0; t0 = time.time()
        os.setpgrp(); signal.signal(signal.SIGTERM, lambda *a: os.killpg(0, signal.SIGKILL))   # CANCEL in the app: the compilers stop too
        try: build(folder, jobs)
        except Failed as e: say('ERROR ' + str(e).replace('\n', '\\n')); return 1
        except Exception as e: say('ERROR %s: %s' % (type(e).__name__, e)); return 1
        say('TIME %.0f' % (time.time() - t0)); return 0
    return 2

if __name__ == '__main__': sys.exit(main())
