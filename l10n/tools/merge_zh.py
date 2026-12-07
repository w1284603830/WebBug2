#!/usr/bin/env python3
"""Merge loc/text/zh/*.tsv translations into <work>/src/text/globaltext.json / csv and validate them.

Checks per string: ~button tags (same multiset), printf specifiers (same order),
literal \\n count. Also reports the character set needed by the Chinese font.
"""
import csv, glob, json, os, re, sys
from collections import Counter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import paths  # noqa: E402
ZH_DIR = os.path.join(paths.LOC, 'text', 'zh')     # the translations (repository)
TDIR = os.path.join(paths.SRC, 'text')             # the game's text (prepare_src.py)
TAG = re.compile(r'~[a-z_]+')
FMT = re.compile(r'%[-+ 0#]*\d*(?:\.\d+)?[dsifcxXu]')


def load_tsv():
    zh = {}
    for p in sorted(glob.glob(os.path.join(ZH_DIR, '*.tsv'))):
        for ln, line in enumerate(open(p, encoding='utf-8'), 1):
            line = line.rstrip('\n')
            if not line.strip():
                continue
            i, _, t = line.partition('\t')
            i = int(i)
            if i in zh:
                print(f'duplicate id {i} in {os.path.basename(p)}:{ln}')
            zh[i] = t
    return zh


def check(en, zh):
    errs = []
    if Counter(TAG.findall(en)) != Counter(TAG.findall(zh)):
        errs.append(f'tags {TAG.findall(en)} -> {TAG.findall(zh)}')
    if FMT.findall(en) != FMT.findall(zh):
        errs.append(f'format {FMT.findall(en)} -> {FMT.findall(zh)}')
    if en.count('\\n') != zh.count('\\n'):
        errs.append(f'\\n {en.count(chr(92) + "n")} -> {zh.count(chr(92) + "n")}')
    return errs


def main():
    zh = load_tsv()
    jpath = os.path.join(TDIR, 'globaltext.json')
    j = json.load(open(jpath, encoding='utf-8'))
    by_id = {r['id']: r for r in j['strings']}
    missing, bad, extra = [], [], []
    for i in zh:
        if i not in by_id or by_id[i]['scope'] != 'zh':
            extra.append(i)
    for r in j['strings']:
        if r['scope'] != 'zh':
            r['zh'] = ''
            continue
        t = zh.get(r['id'])
        if t is None and r['same_as'] != '':
            t = zh.get(r['same_as'])
        if t is None:
            missing.append(r['id']); r['zh'] = ''
            continue
        r['zh'] = t
        e = check(r['en'], t)
        if e:
            bad.append((r['id'], e))
    with open(jpath, 'w', encoding='utf-8', newline='\n') as f:
        json.dump(j, f, ensure_ascii=False, indent=1)

    # refresh csv views
    cols = ['id', 'category', 'scope', 'same_as', 'tokens', 'english', 'french', 'german', 'italian', 'spanish', 'chinese']
    with open(os.path.join(TDIR, 'globaltext.csv'), 'w', encoding='utf-8-sig', newline='') as f:
        w = csv.writer(f); w.writerow(cols)
        for r in j['strings']:
            w.writerow([r['id'], r['category'], r['scope'], r['same_as'], ' '.join(r['tokens']),
                        r['en'], r['fr'], r['de'], r['it'], r['es'], r['zh']])
    tpath = os.path.join(TDIR, 'globaltext_todo.csv')
    rows = list(csv.DictReader(open(tpath, encoding='utf-8-sig')))
    for row in rows:
        row['chinese'] = by_id[int(row['id'])]['zh']
    with open(tpath, 'w', encoding='utf-8-sig', newline='') as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys())); w.writeheader(); w.writerows(rows)

    # character inventory for the font
    final = [r['zh'] if r['scope'] == 'zh' else r['en'] for r in j['strings']]
    chars = Counter(c for s in final for c in s)
    cjk = sorted(c for c in chars if ord(c) > 0xFF)
    with open(os.path.join(TDIR, 'zh_charset.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(''.join(cjk))
    print(f'translations: {len(zh)}  missing: {len(missing)}  token errors: {len(bad)}  stray ids: {len(extra)}')
    print(f'non-Latin-1 characters needed: {len(cjk)}  total distinct chars: {len(chars)}')
    if missing:
        print('missing ids:', missing)
    for i, e in bad:
        print('BAD', i, e)
    if extra:
        print('ids not in zh scope:', extra)
    return 1 if (missing or bad) else 0


if __name__ == '__main__':
    sys.exit(main())
