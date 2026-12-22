# macOS: tools/bench/sands.py for the Mac. bench.py NAME SAVE_USERDATA UPDATE_FOLDER [ENV=VALUE ..]
# A windowless, muted run from the save's checkpoint: CONTINUE, the scene skipped, then 8 s still, 8 s of slow turns with the mouse,
# 8 s of fire, 8 s of walking. Prints the frame times of those 32 s, and keeps the log in build/mac/runs/NAME.
# SAVE_USERDATA: a user folder whose dev_hdd0 (the saves) is COPIED into the run's own; the original is never written.
# The disc: KZ_DISC (the folder holding PS3_GAME). H (height, 1440), FPS (limit, 240), INTRO_WAIT (s, 90), CAPTURE from the environment. Refuses to start while kz2 runs.
import os, sys, time, subprocess, shutil, re
os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
name, save, update = sys.argv[1], sys.argv[2], sys.argv[3]
if subprocess.run(['pgrep', '-x', 'kz2'], capture_output=True).returncode == 0: sys.exit('kz2 is running (perhaps a game being played): not starting')
r = 'build/mac/runs/' + name; shutil.rmtree(r, ignore_errors=True); os.makedirs(r + '/shots'); os.makedirs(r + '/userdata')
shutil.copytree(os.path.join(save, 'dev_hdd0'), r + '/userdata/dev_hdd0')
open(r + '/userdata/port_settings.txt', 'w').write('display 0\n')
env = dict(os.environ, KZ_FAST_START='1', KZ_GPU_CACHE='build/mac/gpu', KZ_PROGRAMS='gamedata/shaders/programs.bin', KZ_HEIGHT=os.environ.get('H', '1440'),
           KZ_FPS=os.environ.get('FPS', '240'), KZ_NO_WINDOW='1', KZ_MUTE='1', KZ_FRAMES=r + '/frames.ft', KZ_KBM_LIVE=r + '/kbm.txt', KZ_KBM_LOG='1',
           KZ_LOG_TIME='1', KZ_SHOT=os.environ.get('SHOT', '0'), KZ_SHOT_DIR=r + '/shots')
for a in sys.argv[4:]: k, v = a.split('=', 1); env[k] = v
cap = os.environ.get('CAPTURE')                                  # CAPTURE=FILE.gputrace: a Metal capture of one frame while turning (runtime/src/mac/gpu_capture.mm)
if cap: env.update(KZ_GPU_CAPTURE='0,' + os.path.abspath(cap), KZ_GPU_CAPTURE_GO=os.path.abspath(r + '/capture.go'))
open(r + '/kbm.txt', 'w').close(); log = open(r + '/log.txt', 'wb')
p = subprocess.Popen([os.path.abspath('build/mac/rel/kz2'), os.path.join(update, 'USRDIR', 'EBOOT.elf'), r + '/userdata'], stdout=log, stderr=log, env=env); t0 = time.time()
text = lambda: open(r + '/log.txt', errors='ignore').read()
def put(s): open(r + '/kbm.txt', 'w').write(s)
def hold(w, s): put(w); time.sleep(s); put('')
def tap(w, after): hold(w, .15); time.sleep(after)
def wait(s, limit):
    t = time.time()
    while time.time() - t < limit:
        if p.poll() is not None: print(name, 'ended early:', re.findall('FATAL.*', text())[:1]); sys.exit(1)
        if s in text(): return True
        time.sleep(.1)
    return False
def fail(w): p.kill(); print(name, 'stuck:', w); sys.exit(1)
try:
    wait('lets the film be skipped', float(os.environ.get('INTRO_WAIT', '90'))) or fail('intro'); time.sleep(.5)  # INTRO_WAIT: seconds; a GPU capture rebuilds every pipeline first
    tap('escape', .7); tap('enter', 1.5)
    loaded = lambda: text().count('thread ended: Loading Screen Thread') >= 2  # the level's loading screen, then the checkpoint's
    for _ in range(12):                                         # title, main menu, CAMPAIGN, CONTINUE: until the level loads
        tap('enter', 1.4)
        if re.search('a cut scene', text()) or loaded(): break
    t = time.time()
    while not loaded() and time.time() - t < 120: time.sleep(.2)
    loaded() or fail('loading')
    if wait('a cut scene', 10):                                 # a checkpoint that starts with a scene (the cruiser); the beach starts in play
        time.sleep(1.5)
        for _ in range(40):                                     # some scenes take a while before they can be skipped
            tap('enter', .85)
            if 'kbm: play' in text(): break
        else: fail('the scene')
    time.sleep(3); b = time.perf_counter_ns()
    time.sleep(8)
    if cap: open(r + '/capture.go', 'w').close()
    for k in range(4): hold('look/%d/0' % (400 if k % 2 == 0 else -400), 2)
    for k in range(4): hold('mouse1', 1.2); time.sleep(.8)
    hold('w', 2.2); hold('look/-500/0', 1); hold('s', 2.2); hold('look/500/0', 1); time.sleep(1.6)
    e = time.perf_counter_ns()
finally:
    put('quit')
    try: p.wait(20)
    except subprocess.TimeoutExpired: p.kill()
import struct
d = open(r + '/frames.ft', 'rb').read(); t = [x / 1e6 for x in struct.unpack('<%dQ' % (len(d) // 8), d)]
q = [x for x in t if b / 1e6 <= x <= e / 1e6]; dt = sorted(q[i + 1] - q[i] for i in range(len(q) - 1))
if not dt: sys.exit(name + ': no frames in the measured part')
mean = sum(dt) / len(dt); pc = lambda f: dt[min(len(dt) - 1, int(len(dt) * f))]
print('%-12s %6.1f fps  mean %.2f  median %.2f  95%% %.2f  99%% %.2f  longest %.1f ms  (%d frames)' % (name, 1000 / mean, mean, pc(.5), pc(.95), pc(.99), dt[-1], len(dt)))
