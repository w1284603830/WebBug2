# -*- coding: utf-8 -*-
"""Regression step 0: probe what the game's own data/game.ini developer keys do on the PC port.
Each probe gets a test game.ini through --game-override, an empty save folder and its own CPU core; all runs are
background (--background), 30 fps, 4:3, English. Results: notes/game_ini_switches.md.
usage: python -I probe_gameini.py <out root> name[,name...]   (up to 4 names run in parallel; see PROBES)"""
import os, subprocess, sys, time, shutil
from concurrent.futures import ThreadPoolExecutor

RUN = os.environ.get('SM2_RUN') or os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..', 'run'))
EXE = os.path.join(RUN, 'sm2.exe')
NEWGAME = ('13s:start,15s:start,17s:start,19s:start,21s:start,23s:a,25s:y,27s:a,29s:a,35s:a,37s:a,39s:a,41s:a,'
           '44s:ly+100*1000,47s:rx+80*800,50s:a')
PROBES = {
    'base': dict(ini={}, press=NEWGAME, seconds=100),
    'fast': dict(ini={'Flags': {'NO_INTRO': 1, 'NO_MOVIES': 1, 'NO_LOAD_SCREEN': 1}}, press=NEWGAME, seconds=100),
    'story10': dict(ini={'Ints': {'STORY_MISSION': 10}}, press=NEWGAME, seconds=110),
    'smoke': dict(ini={'Flags': {'SMOKE_TEST': 1}, 'Ints': {'SOAK_SMOKE': 25}}, press='', seconds=100),
}
FAST = {'NO_INTRO': 1, 'NO_MOVIES': 1, 'NO_LOAD_SCREEN': 1}
def fast(ints=None, flags=None, press=NEWGAME, seconds=90):
    f = dict(FAST); f.update(flags or {})
    return dict(ini={'Flags': f, 'Ints': dict(ints or {})}, press=press, seconds=seconds)
PROBES.update({
    'sm1': fast({'STORY_MISSION': 1}),
    'sm2': fast({'STORY_MISSION': 2}),
    'sm10f': fast({'STORY_MISSION': 10}),
    'll3': fast({'LAUNDRY_LIST': 3}),
})
PAUSE = '18s:start'
for n in (1, 2, 3, 4, 5, 6, 8, 10, 12, 15, 20, 40):
    PROBES['ll%dp' % n] = fast({'LAUNDRY_LIST': n}, press=PAUSE, seconds=24)
DETP = ','.join(['%d:ly+100' % f for f in range(30, 150, 10)] + ['160:a', '200:x', '215:x', '230:x']
                + ['%d:rx+80' % f for f in range(250, 310, 10)] + ['320:y', '340:rt', '350:rt', '360:rt'])
for k in ('detA', 'detB'):
    PROBES[k] = fast({'LAUNDRY_LIST': 3, 'FRAME_LOCK': 30, 'RANDOM_SEED': 1}, press=DETP, seconds=34); PROBES[k]['every'] = 30
for k in ('detC', 'detD'):
    PROBES[k] = fast({'LAUNDRY_LIST': 3}, press=DETP, seconds=34); PROBES[k]['every'] = 30
for n in range(1, 41):
    PROBES['ll%ds' % n] = fast({'LAUNDRY_LIST': n}, press='18s:start,20s:lt', seconds=24)


def ini_text(extra):
    secs = {'Strings': {'SKU': 'Xbox-E'}, 'Ints': {}, 'Flags': {}}
    for s, kv in extra.items():
        secs[s].update(kv)
    out = ''
    for s in ('Strings', 'Ints', 'Flags'):
        out += '[%s]\r\n' % s
        for k, v in secs[s].items():
            out += '%s=%s\r\n' % (k, v)
        out += '\r\n'
    return out


def run(name, root, cpu):
    p = PROBES[name]
    d = os.path.join(root, name)
    if os.path.isdir(d):
        shutil.rmtree(d)
    ov = os.path.join(d, 'override', 'data')
    os.makedirs(ov)
    os.makedirs(os.path.join(d, 'hdd'))
    os.makedirs(os.path.join(d, 'shots'))
    open(os.path.join(ov, 'game.ini'), 'w', newline='').write(ini_text(p['ini']))
    args = [EXE, '--background', '--timeout', str(p['seconds']), '--lang', 'en', '--game-override', os.path.join(d, 'override'),
            '--hdd', os.path.join(d, 'hdd'), '--log', os.path.join(d, 't.log'), '--screenshot', os.path.join(d, 'shots'),
            '--shot-every', str(p.get('every', 60)), '--game-cpu', str(cpu), '--30fps', '--no-widescreen', '--no-startup-menu']
    if p['press']:
        args += ['--press', p['press']]
    t0 = time.time()
    try:
        r = subprocess.run(args, cwd=RUN, timeout=p['seconds'] + 90, capture_output=True)
        code = r.returncode
    except subprocess.TimeoutExpired:
        code = 'killed'
    open(os.path.join(d, 'exit.txt'), 'w').write('%s %.1f\n' % (code, time.time() - t0))
    return name, code, round(time.time() - t0)


root = sys.argv[1]
names = sys.argv[2].split(',')
cpus = [4, 6, 8, 10]
with ThreadPoolExecutor(len(names)) as ex:
    for r in ex.map(lambda nc: run(nc[0], root, nc[1]), zip(names, cpus)):
        print(*r, flush=True)
