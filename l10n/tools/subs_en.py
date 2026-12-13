"""Compile local English transcripts into PC captions and optionally a World language patch."""
import argparse
import csv
import json
import math
import re
import struct
import sys
import tempfile
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import amalga
import langpatch
import paths
import subs_table

# Keep references to actions intact until the renderer has resolved the user's binding.
CONTROL = re.compile(r'\b(?:attack, web, and jump buttons|(?:left|right) (?:thumb ?|analog )?stick|(?:control|c) stick|'
                     r'(?:jump|grab|attack|swing|sprint|web) (?:button|trigger))\b', re.I)


def clean(s):
    return ' '.join(s.split())


def seconds(t):
    m, s = t.split(':')
    return int(m) * 60 + float(s)


def divide(text, start, end):
    # Partition at spoken phrases before wrapping to the actual DirectWrite width at runtime.
    if len(text) <= 96:
        return [(start, end, [text])]
    n = math.ceil(len(text) / 88)
    goal = len(text) / n
    inside = {i for m in CONTROL.finditer(text) for i in range(m.start(), m.end())}
    stops = [i for i, ch in enumerate(text) if ch == ' ' and i not in inside and i <= 96]
    if not stops:
        raise ValueError('unbreakable caption')
    cut = min(stops, key=lambda i: abs(i - goal) - (14 if text[i-1] in '.?!' else 7 if text[i-1] in ',;:' else 0))
    mid = start + (end - start) * cut / len(text)
    return [(start, mid, [text[:cut]])] + divide(text[cut+1:], mid, end)


def voice(text, duration, transcript):
    # A correction can change word counts. Only borrow ASR boundaries for exact matches.
    if transcript and duration > 5:
        segments = json.loads(transcript.read_text(encoding='utf-8-sig'))['segments']
        if len(segments) > 1 and clean(' '.join(s['text'] for s in segments)) == text:
            pieces = []
            start = 0.0
            pos = 0
            for s in segments[:-1]:
                pos += len(clean(s['text'])) + 1
                end = float(s['end'])
                if end - start < 1.5 or duration - end < 1.5:
                    continue
                if any(m.start() < pos < m.end() for m in CONTROL.finditer(text)):
                    continue
                prev = pieces[-1][1] if pieces else 0
                if prev < pos < len(text):
                    pieces.append((end, pos))
                    start = end
            out = []
            start, prev = 0.0, 0
            for end, pos in pieces + [(duration, len(text))]:
                out.extend(divide(text[prev:pos].strip(), start, end))
                start, prev = end, pos
            if clean(' '.join(lines[0] for _, _, lines in out)) == text:
                return out
    return divide(text, 0, duration)


def read(path):
    with path.open(encoding='utf-8-sig', newline='') as f:
        return list(csv.DictReader(f))


def world_sounds(game):
    """Read only the name directories, never the voice recordings."""
    sounds = set()
    for bank in ('SCENE', 'VOICE', 'MISC'):
        with (game / 'data/sound/xbox/streams' / f'STREAMS_{bank}_EN.WBK').open('rb') as f:
            header = f.read(32)
            size = struct.unpack_from('<I', header, 16)[0]
            if header[:8] != b'WAVEBK11' or not 32 <= size <= 4 << 20:
                raise ValueError(f'invalid {bank} bank directory')
            sounds.update(f.read(size - 32).upper().split(b'\0'))
    return sounds


def build(source, asr=None, sounds=None):
    timings = Path(paths.LOC) / 'subs'
    files = {p.stem.upper(): p for p in asr.glob('*/*.json')} if asr else {}
    entries, stats = {}, Counter()
    for name, keys in [('cutscenes', ('scene', 'seg')), ('dialogue', ('id',))]:
        rows = read(source / (name + '.csv'))
        def key(r):
            return tuple(r[k].strip().upper() for k in keys)
        by_key = {key(r): r for r in rows}
        if len(rows) != len(by_key):
            raise ValueError(f'duplicate keys in {name}')
        for r in read(timings / (name + '.csv')):
            if not r['chinese'].strip():
                continue
            k = key(r)
            original = by_key.get(k, {})
            field = next((col for col in ('english_fixed', 'english', 'english_asr')
                          if original.get(col, '').strip()), None)
            if not field:
                raise ValueError(f'missing English for {k}')
            stats[field] += 1
            text = clean(original[field])
            sound = k[0]
            if name == 'cutscenes':
                cues = divide(text, seconds(r['start']), seconds(r['end']))
                entries.setdefault(sound, (0, []))[1].extend(cues)
            else:
                if sound in entries:
                    raise ValueError(f'duplicate sound {sound}')
                cues = voice(text, max(1.5, float(r['seconds'])), files.get(sound))
                entries[sound] = (1, cues)
            if ' '.join(lines[0] for _, _, lines in cues) != text:
                raise ValueError(f'text lost at {k}')
            stats[r['type']] += 1
    for sound, (_, cues) in entries.items():
        if sounds is not None and sound.encode('ascii') not in sounds:
            raise ValueError(f'missing World voice entry: {sound}')
        last = 0
        for start, end, lines in sorted(cues):
            if not (last <= start < end <= 86400 and len(lines[0].encode()) <= 512):
                raise ValueError(f'invalid cue in {sound} at {start}')
            last = end
    table, count = subs_table.pack(entries, lambda lines: lines[0].encode('utf-8'))
    return table, dict(stats, sounds=len(entries), cues=count, bytes=len(table))


def caption_ops(table, pool, base):
    """Match each cue against the disc's English string pool. The transcript supplies
    the order and timing. Keep table structure, IDs and unmatched punctuation as DATA."""
    _, _, _, cue_off, pool_off = struct.unpack_from('<4sIIII', table)
    sources = ((langpatch.COPY, pool), (langpatch.COPY_LOWER, pool.lower()))
    ops = []
    pending = 0
    for i in range(cue_off + 8, pool_off, 12):
        pos = pool_off + struct.unpack_from('<I', table, i)[0]
        end = table.index(0, pos)
        while pos < end:
            length = 0
            for kind, source in sources:
                while pos + length < end:
                    at = source.find(table[pos:pos + length + 1])
                    if at < 0:
                        break
                    length += 1
                    match = (kind, base + at, length)
            if not length:
                if table[pos:pos + 1].isalpha():
                    raise ValueError('missing letter in the English string pool')
                pos += 1
                continue
            if pending < pos:
                ops.append((langpatch.DATA, pending, pos - pending))
            ops.append(match)
            pos += length
            pending = pos
    if pending < len(table):
        ops.append((langpatch.DATA, pending, len(table) - pending))
    return ops


def world_diff(src, table, block):
    _, packs = amalga.read_outer(src)
    pack = next(p for p in packs if p['name'] == 'GLOBALTEXT_ENGLISH')
    off = pack['offset']
    _, _, resources = amalga.parse_pack(src[off:off + pack['size']])
    text = next(r for r in resources if r['type'] == 0x27)
    start = off + text['abs']
    base = start + struct.unpack_from('<I', src, start + 8)[0]
    return caption_ops(table, src[base:start + text['size']], base)


def make_patch(path, output):
    meta = dict(format=1, language='en', version='1', game='Spider-Man 2 (World)',
                base_xbe_sha256=paths.WORLD_XBE_SHA256)
    files = [('SUBS_EN.bin', 'data/packs/amalga_xb.pak')]
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=path.parent) as tmp:
        candidate = Path(tmp) / 'en.sm2p'
        blob, report = langpatch.make(candidate, output.parent, paths.GAME, meta, files, differ=world_diff)
        langpatch.apply(candidate, paths.GAME, tmp)
        if (Path(tmp) / output.name).read_bytes() != output.read_bytes():
            raise ValueError('caption patch round trip failed')
        candidate.replace(path)
    return dict(bytes=len(blob), files=report)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    loc = paths.setting('private_loc')
    parser.add_argument('--source', type=Path, default=Path(loc) / 'subs' if loc else None,
                        help='local folder with cutscenes.csv and dialogue.csv')
    parser.add_argument('--asr', type=Path, help='optional local folder of bank/name.json segment timestamps')
    parser.add_argument('--output', type=Path, default=Path(paths.WORK) / 'pc_lang/en/SUBS_EN.bin')
    parser.add_argument('--patch', type=Path, help='also build and verify patches/en.sm2p against the World disc')
    args = parser.parse_args()
    if not args.source or not args.source.is_dir():
        parser.error('provide --source or set private_loc in paths.local.json')
    if args.asr and not args.asr.is_dir():
        parser.error('ASR directory not found')
    sounds = None
    if args.patch:
        if args.output.name != 'SUBS_EN.bin' or args.patch.suffix != '.sm2p':
            parser.error('use SUBS_EN.bin as the output and a .sm2p patch name')
        paths.check_game()
        sounds = world_sounds(Path(paths.GAME))
    table, stats = build(args.source, args.asr, sounds)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(table)
    if args.patch:
        stats['patch'] = make_patch(args.patch, args.output)
    print(json.dumps(stats, sort_keys=True))


if __name__ == '__main__':
    main()
