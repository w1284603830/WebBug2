"""In-game regression run for the Spider-Man 2 PC port: catches what a build change breaks on screen or in the logs.

    python -I regress.py run OUT [--bin DIR] [--only a,b] [--cpus 4,6,8,10] [--baseline OLD_OUT] [--prompt-icons MODE]
                             [--loader-args "--no-fast-loading ..."]   (more sm2.exe options for every scenario)
    python -I regress.py compare OLD_OUT NEW_OUT        (again, or against another baseline)
    python -I regress.py noise OLD_OUT OLD_OUT2 [...]   (once per baseline: more runs of the baseline build; writes
                                                         OLD_OUT/<scenario>/noise.json, the cells that move anyway)
    python -I regress.py list

Baseline = a known-good build run three times (run OLD_OUT, OLD_OUT2, OLD_OUT3; noise OLD_OUT OLD_OUT2 OLD_OUT3).
Then each new build: run NEW_OUT --baseline OLD_OUT. Current baseline: run\regress\r1 (noise from r2, r3), the
2026-12-02 test build; r4 was the independent check (no false alarm expected).

Each scenario runs the test build in the background (--background: no window, no focus, no sound, sm2.ini not read)
with a test data\\game.ini (--game-ini, the game's own developer switches: notes/game_ini_switches.md), scripted pad
input (--press, frame-timed), and in-game actions (--game-do: start a story mission, put the hero at its start;
notes/story_missions.md). The r1 reference uses the original camera, selected explicitly with --cam-framing original.
It writes OUT/<scenario>/: t.log, shots/*.png, text.tsv (--text-log), coverage.tsv, sheet.png.

Checks (report.md, summary.json):
  - exit: 5 = ran to its timeout (normal), 6 = hang (watchdog, no frame for 10 s), anything else = crash
  - log: unimplemented kernel/D3D calls, unhandled NV2A methods, shader compile and texture/device failures, game-do
    actions that failed, the longest gap between frames, frames presented, shaders translated
  - pictures: black shots, the longest stretch where the picture stands still, and with --baseline a comparison with
    the baseline's shots. The fast scenarios run with FRAME_LOCK=30 + RANDOM_SEED=1 and frame-timed input, so the
    game logic repeats, but the city streams and missions load on the game's own threads: a run can be a frame (city)
    or a few seconds (after a loading screen) ahead or behind, and traffic differs. So each shot is matched at 64x48
    against the baseline shots up to two intervals away (diff_shots); "exact" counts shots identical to the baseline
    shot of the same frame (a hint for small changes when the run was not shifted)
  - logic (with --baseline): the watched variables (hero position, mission state) took the same values in the same
    order (--game-watch trace), and by how many frames the run was shifted
  - text (Chinese runs): visible strings still in English (untranslated), decoded with work/zh_build/charset.json

--bin DIR: sm2.exe, sm2rt.dll and a junction lang -> pc\\run\\lang. Keep it at the depth of pc\\run\\regress\\bin (e.g.
pc\\run\\regress\\bin_new): no game path is passed, and the loader looks for game\\default.xbe at most 4 folders above
sm2.exe (pc\\game). From one level deeper the English scenarios exit 1 at once ("cannot load ...game\\default.xbe");
the Chinese ones still run, since they load the language folder's own default.xbe.
"""
import json, os, re, shutil, subprocess, sys, time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
# the run folder: <repo>\run (gitignored; the built program, game data, lang\zh-Hans, baselines) or SM2_RUN
RUN = os.environ.get('SM2_RUN') or os.path.abspath(os.path.join(HERE, '..', '..', 'run'))
DEFAULT_BIN = os.path.join(RUN, 'regress', 'bin')
CHARSET = os.path.join(RUN, 'lang', 'zh-Hans', 'charset.txt')   # the Chinese atlas order (from the language build)

# ------------------------------------------------------------------ scenarios
FAST = {'NO_INTRO': 1, 'NO_MOVIES': 1, 'NO_LOAD_SCREEN': 1}
DET = {'FRAME_LOCK': 30, 'RANDOM_SEED': 1}
NEWGAME = ('13s:start,15s:start,17s:start,19s:start,21s:start,23s:a,25s:y,27s:a,29s:a,35s:a,37s:a,39s:a,41s:a,'
           '44s:ly+100*1000,47s:rx+80*800,50s:a')
# walk, jump, punches, turn the camera, web, swing (frames; each press holds 10 frames)
CITY_MOVES = ','.join(['%d:ly+100' % f for f in range(30, 150, 10)] + ['160:a', '200:x', '215:x', '230:x']
                      + ['%d:rx+80' % f for f in range(250, 310, 10)] + ['320:y', '340:rt', '350:rt', '360:rt'])
PAUSE_PAGES = '200:start,260:lt,320:rt,380:rt,440:down,500:down'
STORY = '300:set story_checkpoint 0;300:set g_mission_status 8'  # what the city script's goto trigger does
CLOTHES = STORY + ';610:warpto change_clothes_switch 0 0 0'       # missions that start at a change-clothes switch
CLOTHES_PRESS = '700:x,760:x,820:x'
WATCH = 'pos,g_mission_status,story_checkpoint,g_game_over'


def fast(ll, seconds, press='', do='', lang='en', every=60, det=True):
    ints = dict(DET) if det else {}
    ints.update({'LAUNDRY_LIST': ll, 'GOD_MODE': 1})
    return dict(kind='fast', ints=ints, flags=dict(FAST), press=press, do=do, lang=lang, seconds=seconds, every=every,
                deterministic=det)


SCENARIOS = {
    # the whole front end in Chinese: logos, title, menus, new game, intro movie with subtitles (real time)
    'boot_zh': dict(kind='boot', ints={}, flags={}, press=NEWGAME, do='', lang='zh-Hans', seconds=100, every=60,
                    deterministic=False),
    # the camera never stops and after the jump the hero's path drifts in the last float bit, so edges differ in a new
    # place each run (8 and 11 cell blocks in two runs of one build): a looser block limit here
    'city_ll3': dict(fast(3, 40, press=CITY_MOVES, every=30), persist_cells=16),
    'pause_zh': fast(3, 30, press=PAUSE_PAGES, lang='zh-Hans', every=30),
    # LL0: the opening flight over the city. Not repeatable even with FRAME_LOCK (two runs of one build part in the
    # last bit of a float after ~1000 frames and a third of the shots differ): pictures are reported, not judged
    'story00_intro': dict(fast(0, 90), deterministic=False),
    'story05_bugle': fast(3, 90, do=STORY),                        # Peter indoors (washroom, Flatiron), still camera
    'story06_octavius': fast(4, 100, do=CLOTHES, press=CLOTHES_PRESS),  # cutscene, Octavius' lab
    'story09': fast(5, 90, do=STORY),                              # cutscene, then a street with traffic and people
    'story10_bugle': fast(6, 90, do=STORY),                        # Bugle office cutscene, Peter walks the office
    'story11_lab': fast(7, 90, do=CLOTHES, press=CLOTHES_PRESS),   # Octavius' fusion lab cutscene
    'story14': fast(8, 90, do=STORY),                              # Bugle cutscene with Jameson, TALK prompt
    'story17_sense': fast(9, 90, do=CLOTHES, press=CLOTHES_PRESS),  # interior gameplay, electric arcs, tutorial box
    'story22_bank': fast(10, 90, do=CLOTHES, press=CLOTHES_PRESS),  # bank cutscenes, Doc Ock
    # Peter's apartment cutscene: the camera stays still for a minute (port or script? notes/story_missions.md); A skips
    'story27_apt': fast(11, 90, do=STORY + ';610:warpto ST_27_NULLO 0 0 0', press='1500:a,1560:a'),
    'story29': fast(12, 90, do=STORY),                             # Bugle cutscene, Peter's desk
}

# ------------------------------------------------------------------ running


def ini_text(sc):
    out = '[Strings]\r\nSKU=Xbox-E\r\n\r\n[Ints]\r\n'
    out += ''.join('%s=%s\r\n' % kv for kv in sc['ints'].items())
    out += '\r\n[Flags]\r\n' + ''.join('%s=%s\r\n' % kv for kv in sc['flags'].items()) + '\r\n'
    return out


def run_one(name, sc, out, bindir, cpu, prompt_icons=None, loader_args=()):
    d = os.path.join(out, name)
    if os.path.isdir(d):
        shutil.rmtree(d)
    os.makedirs(os.path.join(d, 'shots'))
    os.makedirs(os.path.join(d, 'hdd'))
    args = [os.path.join(bindir, 'sm2.exe'), '--background', '--timeout', str(sc['seconds']), '--lang', sc['lang'],
            '--hdd', os.path.join(d, 'hdd'), '--log', os.path.join(d, 't.log'), '--screenshot', os.path.join(d, 'shots'),
            '--shot-every', str(sc['every']), '--game-cpu', str(cpu), '--30fps', '--no-widescreen', '--no-startup-menu',
            '--cam-framing', 'original',
            '--hang-exit', '--text-log', os.path.join(d, 'text.tsv'), '--coverage', os.path.join(d, 'coverage.tsv'),
            '--game-watch', WATCH]
    if prompt_icons is not None:
        args += ['--prompt-icons', prompt_icons]
    args += list(loader_args)
    if sc['kind'] == 'fast':
        ini = os.path.join(d, 'game.ini')
        open(ini, 'w', newline='').write(ini_text(sc))
        args += ['--game-ini', ini]
    if sc['press']:
        args += ['--press', sc['press']]
    if sc['do']:
        args += ['--game-do', sc['do']]
    t0 = time.time()
    try:
        r = subprocess.run(args, cwd=bindir, timeout=sc['seconds'] + 120, capture_output=True, creationflags=0x08000000)
        code = r.returncode
    except subprocess.TimeoutExpired:
        code = -1
    json.dump({'exit': code, 'seconds': round(time.time() - t0, 1), 'args': args}, open(os.path.join(d, 'run.json'), 'w'),
              indent=1)
    sheet(os.path.join(d, 'shots'), os.path.join(d, 'sheet.png'))
    return name, code


def sheet(shots, out, cols=6, w=256, h=192, limit=36):
    from PIL import Image, ImageDraw
    fs = sorted(f for f in os.listdir(shots) if f.endswith('.png'))
    if not fs:
        return
    step = max(1, (len(fs) + limit - 1) // limit)
    fs = fs[::step]
    rows = (len(fs) + cols - 1) // cols
    im = Image.new('RGB', (cols * w, rows * h))
    for i, f in enumerate(fs):
        try:
            t = Image.open(os.path.join(shots, f)).convert('RGB').resize((w, h))
        except Exception:
            continue
        ImageDraw.Draw(t).text((3, 2), f[6:-4], fill=(255, 255, 0))
        im.paste(t, ((i % cols) * w, (i // cols) * h))
    im.save(out)


# ------------------------------------------------------------------ checks

LOG_CHECKS = [  # (key, regex, severity)
    ('unimplemented', r'UNIMPLEMENTED', 'error'),
    ('crash', r'exiting with code 1 \(unhandled', 'error'),
    ('hang', r'watchdog: HANG', 'error'),
    ('nv2a_unhandled', r'\[pb\] unhandled NV2A method', 'warn'),
    ('shader_fail', r'\[(psh|vsh)\] (compile failed|Create\w+ failed)', 'error'),
    ('texture_fail', r'\[tex\] CreateTexture.* failed', 'error'),
    ('draw_fail', r'\[d3d\] \S+ failed 0x', 'error'),
    ('device_fail', r'host: (CreateDevice|Reset|Direct3DCreate9) failed', 'error'),
    ('file_fail', r'\[k\] Nt\w+File.*failed 0x', 'warn'),
    ('not_implemented', r'not implemented', 'warn'),
    ('game_do_fail', r'\[game-do\].*(FAULT|not found|no such function|cannot)', 'warn'),
]


def read_log(path):
    res = {k: [] for k, _, _ in LOG_CHECKS}
    frames = gap = psh = vsh = 0
    try:
        lines = open(path, encoding='latin-1').read().splitlines()
    except OSError:
        lines = []
    for l in lines:
        for k, rx, _ in LOG_CHECKS:
            if re.search(rx, l):
                res[k].append(l.strip()[:200])
        m = re.search(r'\[d3d\] frame (\d+) presented', l)
        if m: frames = max(frames, int(m.group(1)))
        m = re.search(r'longest time without a frame ([\d.]+) s', l)
        if m: gap = float(m.group(1))
        m = re.search(r'\[psh\] pixel shader #(\d+) translated', l)
        if m: psh = max(psh, int(m.group(1)))
        if re.search(r'\[vsh\] (direct shader|shader \w+ translated)', l):
            vsh += 1
    return res, dict(frames=frames, longest_gap_s=gap, pixel_shaders=psh, vertex_shaders=vsh)


def shot_stats(shots, first_frame=150):
    """black shots (mean < 3/255) after first_frame, and the longest still stretch (consecutive shots that hardly
    change, not black) as (seconds, first shot): a frozen picture while frames are still presented"""
    from PIL import Image, ImageChops, ImageStat
    black, prev, run, still = [], None, None, (0, '')
    try:
        names = sorted(os.listdir(shots))
    except OSError:
        return black, still
    for f in names:
        m = re.match(r'frame_(\d+)\.png$', f)
        if not m or int(m.group(1)) < first_frame:
            continue
        frame = int(m.group(1))
        try:
            im = Image.open(os.path.join(shots, f)).convert('L').resize((160, 120))
        except Exception:
            continue
        dark = ImageStat.Stat(im).mean[0] < 3
        if dark:
            black.append(f)
        same = prev is not None and not dark and ImageStat.Stat(ImageChops.difference(im, prev[1])).mean[0] < 1.0
        if same:
            run = run or prev[0]
            secs = (frame - run[0]) / 30.0
            if secs > still[0]:
                still = (secs, run[1])
        else:
            run = None
        prev = ((frame, f), im)
    return black, still


def zh_decoder():
    try:
        chars = open(CHARSET, encoding='utf-8').read()
    except OSError:
        return None

    def dec(s):
        b = re.sub(r'\\x([0-9A-F]{2})', lambda m: chr(int(m.group(1), 16)), s).encode('latin-1')
        out, i = [], 0
        while i < len(b):
            x = b[i]
            if x >= 0xE0 and i + 1 < len(b):
                k = (x - 0xE0) * 128 + (b[i + 1] - 0x80)
                out.append(chars[k] if 0 <= k < len(chars) else '?')
                i += 2
            elif x == 0x1F:
                i += 1
            else:
                out.append(chr(x))
                i += 1
        return ''.join(out)
    return dec


ALLOWED_LATIN = re.compile(r'^[\s\dA-Z:/%.,!?\-+()#"\'&$]*$')  # button glyph letters, numbers, keyboard keys


def text_check(path, lang):
    """visible strings (alpha > 0); for zh runs, those with an English word of 3+ letters"""
    seen, english = set(), []
    dec = zh_decoder() if lang != 'en' else None
    try:
        lines = open(path, encoding='latin-1').read().splitlines()
    except OSError:
        return 0, []
    for l in lines:
        if l.startswith('#'):
            continue
        r = l.split('\t')
        if len(r) < 9 or r[1] != '+':
            continue
        if int(r[6][:2], 16) == 0:  # alpha 0: not visible
            continue
        t = dec(r[8]) if dec else r[8]
        if t in seen:
            continue
        seen.add(t)
        if dec and re.search(r'[A-Za-z]{3,}', t) and not re.search(r'[\u4e00-\u9fff]', t):
            english.append('%s @%s,%s frame %s' % (t, r[2], r[3], r[0]))
    return len(seen), english


# A shot is "off" when more than DIFF_LIMIT % of its 64x48 cells differ by over 24/255 from every baseline shot near
# it; a scenario fails when more than max(2, 15 %) of its shots are off. Calibrated on two runs of one build
# (pc\run\regress\r1, r2): traffic, pedestrians and loading-time shifts leave at most 1 shot over 12 % per scenario.
DIFF_LIMIT = 12.0
PERSIST_CELLS = 8    # cells of 64x48 (one is 20x20 pixels at 1280x960) off in half of the shots or more
TINT_LIMIT = 0.04    # median brightness ratio of a colour channel, new / baseline


def pct_over(a, b, level=24):
    """% of pixels whose largest channel difference is over level"""
    from PIL import ImageChops
    r, g, bl = ImageChops.difference(a, b).split()
    hist = ImageChops.lighter(ImageChops.lighter(r, g), bl).histogram()
    return 100.0 * sum(hist[level + 1:]) / (a.size[0] * a.size[1])


def shot_frames(d):
    out = {}
    try:
        for f in os.listdir(d):
            m = re.match(r'frame_(\d+)\.png$', f)
            if m:
                out[int(m.group(1))] = os.path.join(d, f)
    except OSError:
        pass
    return out


def load_noise(scenario_dir):
    """cells that differ between two runs of the baseline build (regress.py noise), grown by one cell"""
    import numpy as np
    try:
        cells = json.load(open(os.path.join(scenario_dir, 'noise.json')))['cells']
    except (OSError, ValueError, KeyError):
        return None
    m = np.zeros((48, 64), bool)
    for x, y in cells:
        m[max(0, y - 1):y + 2, max(0, x - 1):x + 2] = True
    return m


def largest_block(mask):
    """largest group of touching cells (8 neighbours) in a bool mask, as (cells, [x0, y0, x1, y1]): a missing object
    or a broken HUD element is one block; a camera a frame off leaves scattered cells along edges"""
    h, w = mask.shape
    seen, best = set(), (0, None)
    for y0 in range(h):
        for x0 in range(w):
            if not mask[y0, x0] or (y0, x0) in seen:
                continue
            stack, cells = [(y0, x0)], []
            seen.add((y0, x0))
            while stack:
                y, x = stack.pop()
                cells.append((y, x))
                for dy in (-1, 0, 1):
                    for dx in (-1, 0, 1):
                        ny, nx = y + dy, x + dx
                        if 0 <= ny < h and 0 <= nx < w and mask[ny, nx] and (ny, nx) not in seen:
                            seen.add((ny, nx))
                            stack.append((ny, nx))
            if len(cells) > best[0]:
                ys, xs = [c[0] for c in cells], [c[1] for c in cells]
                best = (len(cells), [min(xs), min(ys), max(xs), max(ys)])
    return best


def diff_shots(old, new, small=(64, 48), level=24, noise=None, persist_share=0.5):
    """Shift-tolerant picture comparison. The game streams the city and loads missions on its own threads, so the
    same build can run a frame (in the city) or a few seconds (after a loading screen) earlier or later. Each new shot
    is compared at 64x48 (a camera a frame off vanishes there; a wrong shader, missing objects or a black area do not)
    with the baseline shots up to two intervals away, and the best match is kept.
    Returns (rows, extra): rows = (shot, best % of coarse cells off by more than level, matched baseline frame,
    full-size % vs the same frame); extra = the two checks for faults too small for the per-shot limit:
      persistent: cells that are off in at least half of the shots, as (count, bounding box in 64x48 cells): a missing
        object in a still scene, a broken HUD element or font (traffic and camera shifts move around, they do not stay)
      tint: median ratio new/baseline of the mean R, G, B over the matched shots: lighting, gamma or texture format
        faults move it for every shot, noise does not"""
    import numpy as np
    from PIL import Image
    a_all, b_all = shot_frames(old), shot_frames(new)
    if not a_all or not b_all:
        return [], {}
    fr = sorted(b_all)
    step = min([y - x for x, y in zip(fr, fr[1:])] or [60])
    cache = {}

    def load(path, size=None):
        key = (path, size)
        if key not in cache:
            try:
                im = Image.open(path).convert('RGB')
                cache[key] = np.asarray(im.resize(size, Image.BOX) if size else im, dtype=np.int16)
            except Exception:
                cache[key] = None
        return cache[key]
    out, masks, ratios = [], [], []
    for n in fr:
        if n < 150:  # the first seconds are logos or black in every scenario
            continue
        b = load(b_all[n], small)
        if b is None:
            continue
        best = (101.0, None, None, None)
        for m in sorted(a_all, key=lambda m: abs(m - n)):
            if abs(m - n) > 2 * step:
                break
            a = load(a_all[m], small)
            if a is None or a.shape != b.shape:
                continue
            off = np.abs(a - b).max(axis=2) > level
            p = 100.0 * off.mean()
            if p < best[0]:
                best = (p, m, off, a)
        strict = None
        if n in a_all:
            a, bb = load(a_all[n]), load(b_all[n])
            if a is not None and bb is not None:
                strict = 100.0 if a.shape != bb.shape else round(100.0 * (np.abs(a - bb).max(axis=2) > level).mean(), 3)
        out.append(('frame_%05d.png' % n, round(best[0], 2), best[1], strict))
        if best[2] is not None:
            masks.append(best[2])
            ma, mb = best[3].reshape(-1, 3).mean(axis=0), b.reshape(-1, 3).mean(axis=0)
            if ma.min() > 8:  # skip dark shots: ratios of near-black are noise
                ratios.append(mb / ma)
    extra = {}
    if len(masks) >= 8:
        cnt = np.sum(masks, axis=0)
        if noise is not None and noise.shape == cnt.shape:
            cnt[noise] = 0
        pers = cnt >= len(masks) * persist_share
        extra['persistent'] = largest_block(pers)
        extra['_mask'] = pers
    if len(ratios) >= 8:
        extra['tint'] = [round(float(x), 3) for x in np.median(np.array(ratios), axis=0)]
    return out, extra


WATCH_RX = re.compile(r'\[game-watch\] frame (\d+): (\S+) = (.*)$')


def watch_trace(path):
    out = []
    try:
        for l in open(path, encoding='latin-1'):
            m = WATCH_RX.search(l)
            if m:
                out.append((int(m.group(1)), m.group(2), re.findall(r'\(([0-9a-f]{8})\)', m.group(3))))
    except OSError:
        pass
    return out


def compare_traces(old, new):
    """the watched variables (hero position, mission state) as the sequence of values they took: the same sequence
    means the game logic ran the same; the frame numbers only tell how far it was shifted"""
    a, b = watch_trace(old), watch_trace(new)
    if not a or not b:
        return None
    names = sorted({x[1] for x in a} | {x[1] for x in b})
    shifts, diverged = [], []
    for nm in names:
        sa = [(f, v) for f, n, v in a if n == nm]
        sb = [(f, v) for f, n, v in b if n == nm]
        for i in range(min(len(sa), len(sb))):
            if sa[i][1] != sb[i][1]:
                diverged.append('%s: change #%d, baseline %s at frame %d, now %s at frame %d' % (
                    nm, i, ' '.join(sa[i][1]), sa[i][0], ' '.join(sb[i][1]), sb[i][0]))
                break
            shifts.append(sb[i][0] - sa[i][0])
        else:
            if len(sa) != len(sb):
                diverged.append('%s: %d changes in the baseline, %d now' % (nm, len(sa), len(sb)))
    return dict(same=not diverged, diverged=diverged, shift=(min(shifts or [0]), max(shifts or [0])))


def check(out, baseline=None):
    summary = {}
    for name in sorted(os.listdir(out)):
        d = os.path.join(out, name)
        if not os.path.isfile(os.path.join(d, 'run.json')):
            continue
        run = json.load(open(os.path.join(d, 'run.json')))
        sc = SCENARIOS.get(name, {})
        logres, stats = read_log(os.path.join(d, 't.log'))
        n_text, english = text_check(os.path.join(d, 'text.tsv'), sc.get('lang', 'en'))
        black, still = shot_stats(os.path.join(d, 'shots'))
        problems = []
        code = run['exit']
        if code == 6:
            problems.append('HANG (watchdog)')
        elif code != 5:
            problems.append('exit code %s (crash?)' % code)
        for k, _, sev in LOG_CHECKS:
            if logres[k] and sev == 'error':
                problems.append('%s x%d: %s' % (k, len(logres[k]), logres[k][0]))
        s = dict(exit=code, problems=problems, stats=stats, strings=n_text, english=english[:40], black=len(black),
                 still_s=still[0], still_from=still[1],
                 warnings={k: len(v) for k, v in logres.items() if v and k not in [p.split()[0] for p in problems]})
        if baseline and os.path.isdir(os.path.join(baseline, name)):
            diffs, extra = diff_shots(os.path.join(baseline, name, 'shots'), os.path.join(d, 'shots'),
                                      noise=load_noise(os.path.join(baseline, name)))
            extra.pop('_mask', None)
            flagged = [x for x in diffs if x[1] > DIFF_LIMIT]
            s['diff'] = dict(compared=len(diffs), flagged=flagged[:30], worst=max([x[1] for x in diffs] or [0]),
                             exact=sum(1 for x in diffs if x[3] == 0), **extra)
            judged = sc.get('deterministic')
            if judged and len(flagged) > max(2, 0.15 * len(diffs)):
                problems.append('%d of %d shots match nothing near them in the baseline (worst %.1f%%)' % (
                    len(flagged), len(diffs), s['diff']['worst']))
            pers = extra.get('persistent')
            if judged and pers and pers[0] >= sc.get('persist_cells', PERSIST_CELLS):
                problems.append('the same area differs in most shots: a block of %d cells of 64x48 at %s (x0,y0,x1,y1)'
                                % pers)
            tint = extra.get('tint')
            if judged and tint and max(abs(x - 1) for x in tint) > TINT_LIMIT:
                problems.append('colours shifted in most shots: R G B x %s' % tint)
            s['trace'] = compare_traces(os.path.join(baseline, name, 't.log'), os.path.join(d, 't.log'))
            old_stats = read_log(os.path.join(baseline, name, 't.log'))[1]
            s['baseline_stats'] = old_stats
        summary[name] = s
    json.dump(summary, open(os.path.join(out, 'summary.json'), 'w', encoding='utf-8'), indent=1, ensure_ascii=False)
    write_report(out, summary, baseline)
    return summary


def write_report(out, summary, baseline):
    L = ['# Regression report: %s' % out, '']
    if baseline:
        L.append('Baseline: %s' % baseline)
        L.append('')
    L.append('| scenario | result | frames | longest gap | shaders ps/vs | strings | black shots | still | pictures | logic |')
    L.append('|---|---|---|---|---|---|---|---|---|---|')
    for name, s in summary.items():
        st = s['stats']
        res = 'OK' if not s['problems'] else 'FAIL'
        diff = logic = ''
        if 'diff' in s:
            diff = '%d/%d off (worst %.1f%%), %d exact' % (len(s['diff']['flagged']), s['diff']['compared'],
                                                         s['diff']['worst'], s['diff']['exact'])
        t = s.get('trace')
        if t:
            logic = ('same, shift %+d..%+d frames' % t['shift']) if t['same'] else 'different'
        L.append('| %s | %s | %d | %.1f s | %d/%d | %d | %d | %.0f s | %s | %s |' % (
            name, res, st['frames'], st['longest_gap_s'], st['pixel_shaders'], st['vertex_shaders'], s['strings'],
            s['black'], s['still_s'], diff, logic))
    L.append('')
    L.append('pictures: shots that match no baseline shot within two intervals at 64x48 (more than %.0f%% of cells off '
             'by over 24/255); exact = identical to the baseline shot of the same frame. logic: the watched variables '
             'took the same values in the same order.' % DIFF_LIMIT)
    L.append('')
    for name, s in summary.items():
        long_still = s['still_s'] >= 20
        t = s.get('trace')
        if not (s['problems'] or s['english'] or s['warnings'] or s.get('diff', {}).get('flagged') or long_still
                or (t and not t['same'])):
            continue
        L.append('## %s' % name)
        for p in s['problems']:
            L.append('- **%s**' % p)
        if long_still:
            L.append('- picture still for %.0f s from %s (frozen scene? check the sheet)' % (s['still_s'], s['still_from']))
        if 'baseline_stats' in s and s['baseline_stats'] != s['stats']:
            L.append('- baseline: %s' % s['baseline_stats'])
        if s['warnings']:
            L.append('- warnings: ' + ', '.join('%s x%d' % kv for kv in s['warnings'].items()))
        if s['english']:
            L.append('- English text on screen (%d):' % len(s['english']))
            L += ['  - `%s`' % e for e in s['english'][:20]]
        if t and not t['same']:
            L += ['- logic differs: %s' % x for x in t['diverged'][:6]]
        for f, pct, m, strict in s.get('diff', {}).get('flagged', [])[:12]:
            L.append('- picture off: %s, %.1f%% of cells (closest baseline shot frame %s)' % (f, pct, m))
        L.append('')
    open(os.path.join(out, 'report.md'), 'w', encoding='utf-8').write('\n'.join(L) + '\n')


# ------------------------------------------------------------------ main

def main():
    a = sys.argv[1:]
    if not a or a[0] not in ('run', 'compare', 'noise', 'list'):
        print(__doc__)
        return 2
    sys.stdout.reconfigure(encoding='utf-8')
    if a[0] == 'list':
        for k, v in SCENARIOS.items():
            print('%-18s %-5s %-8s %3ds %s' % (k, v['kind'], v['lang'], v['seconds'], v['do'] or v['press'][:40]))
        return 0
    if a[0] == 'noise':  # noise BASE OTHER [OTHER...]: union of what differs between BASE and each other run
        for name in sorted(os.listdir(a[1])):
            sa = os.path.join(a[1], name, 'shots')
            if not os.path.isdir(sa):
                continue
            cells = set()
            for other in a[2:]:
                sb = os.path.join(other, name, 'shots')
                if os.path.isdir(sb):
                    m = diff_shots(sa, sb, persist_share=0.25)[1].get('_mask')
                    if m is not None:
                        cells |= {(int(x), int(y)) for y, x in zip(*m.nonzero())}
            json.dump({'cells': sorted(cells), 'from': [os.path.abspath(o) for o in a[2:]]},
                      open(os.path.join(a[1], name, 'noise.json'), 'w'))
            print('%-18s %d noisy cells' % (name, len(cells)))
        return 0
    if a[0] == 'compare':
        s = check(a[2], a[1])
        print(open(os.path.join(a[2], 'report.md'), encoding='utf-8').read())
        return 1 if any(x['problems'] for x in s.values()) else 0
    out = os.path.abspath(a[1])
    opt = {a[i]: a[i + 1] for i in range(2, len(a) - 1, 2)}
    bindir = opt.get('--bin', DEFAULT_BIN)
    names = opt['--only'].split(',') if '--only' in opt else list(SCENARIOS)
    cpus = [int(c) for c in opt.get('--cpus', '4,6,8,10').split(',')]
    os.makedirs(out, exist_ok=True)
    t0 = time.time()
    with ThreadPoolExecutor(len(cpus)) as ex:
        futs = [ex.submit(run_one, n, SCENARIOS[n], out, bindir, cpus[i % len(cpus)], opt.get('--prompt-icons'),
                          opt.get('--loader-args', '').split())
                for i, n in enumerate(names)]
        for f in futs:
            n, code = f.result()
            print('%-18s exit %s' % (n, code), flush=True)
    s = check(out, opt.get('--baseline'))
    print('%d scenarios in %.0f s; report: %s' % (len(names), time.time() - t0, os.path.join(out, 'report.md')))
    for n, x in s.items():
        print('%-18s %s' % (n, 'OK' if not x['problems'] else 'FAIL: ' + '; '.join(x['problems'])[:200]))
    return 1 if any(x['problems'] for x in s.values()) else 0


if __name__ == '__main__':
    sys.exit(main())
