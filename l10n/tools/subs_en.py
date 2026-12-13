"""Build optional PC captions from local English transcripts. No disc text is exported to git."""
import argparse
import csv
import json
import math
import re
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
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


def build(source, asr=None):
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
        last = 0
        for start, end, lines in sorted(cues):
            if not (last <= start < end <= 86400 and len(lines[0].encode()) <= 512):
                raise ValueError(f'invalid cue in {sound} at {start}')
            last = end
    table, count = subs_table.pack(entries, lambda lines: lines[0].encode('utf-8'))
    return table, dict(stats, sounds=len(entries), cues=count, bytes=len(table))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    loc = paths.setting('private_loc')
    parser.add_argument('--source', type=Path, default=Path(loc) / 'subs' if loc else None,
                        help='local folder with cutscenes.csv and dialogue.csv')
    parser.add_argument('--asr', type=Path, help='optional local folder of bank/name.json segment timestamps')
    parser.add_argument('--output', type=Path, default=Path(paths.WORK) / 'pc_lang/en/SUBS_EN.bin')
    args = parser.parse_args()
    if not args.source or not args.source.is_dir():
        parser.error('provide --source or set private_loc in paths.local.json')
    if args.asr and not args.asr.is_dir():
        parser.error('ASR directory not found')
    table, stats = build(args.source, args.asr)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(table)
    print(json.dumps(stats, sort_keys=True))


if __name__ == '__main__':
    main()
