#!/usr/bin/env python3
"""Apply the translation-scope decisions (what becomes Chinese, what stays English).

Run by prepare_src.py after it read the game's text. Writes (all under <work>/src):
  text/globaltext.json / .csv   + category, scope, same_as columns
  text/globaltext_todo.csv      only rows that need Chinese, duplicates collapsed (with the English, for translators)
  scope_summary.json            counts per category / scope

scope = "zh" -> translate; "en" -> ship the English original unchanged.
"""
import csv, json, os
from collections import Counter, OrderedDict

import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import paths  # noqa: E402
LOC = paths.SRC


def rng(a, b):
    return set(range(a, b + 1))


# --- decisions (2026-12-01) -------------------------------------------------
# category -> (ids, scope, reason)
CATEGORIES = OrderedDict([
    ('debug',          ({0, 149, 202, 421, 422, 627, 1152, 1175} | rng(675, 686), 'en',
                        'debug/placeholder text, format fragments, never meant for players')),
    ('other_platform', ({21, 26, 52, 56, 57, 1111}, 'en',
                        'PS2/GameCube memory-card and button strings, unused on Xbox')),
    ('xbox_hw',        ({28, 112, 130, 131, 132, 133, 134, 135, 136, 141, 142, 145, 147, 148}, 'en',
                        'Xbox hardware messages (console power, HDD blocks, disc error, controller port) - decided: keep English')),
    ('brand_names',    ({121, 122, 124, 125, 898, 899, 900, 901}, 'en',
                        'company/product/actor names')),
    ('units',          (rng(88, 92) | {173}, 'en',
                        'MPH/KPH/FT/M/MI units and PROLOGIC')),
    ('hints',          (rng(204, 416), 'zh',
                        'hint-marker texts incl. trivia and jokes - decided: translate all')),
    ('places',         (rng(625, 652) - {627}, 'zh',
                        'Manhattan district names on the map - decided: translate')),
])
DEFAULT = ('core', 'zh', 'menus, HUD, missions, tutorials, store, stats, awards, generic save/load')

XBE_SCOPE = {
    'disc_error': ('en', 'Xbox disc-read error, cannot occur on Android'),
    'storage_device': ('en', 'Xbox hard disk name'),
    'misc': ('en', 'debug placeholder'),
    'quentin_minigame_labels': ('zh', 'scoreboard names in the Quentin Beck mini-game; fits in place as 2-byte CJK'),
    'district_names': ('zh?', 'translate only if runtime shows these are displayed; globaltext #625-652 is the main copy'),
}

OTHER_ASSETS = {
    'credits': ('en', 'names; keep English'),
    'legal': ('en', 'legal notice; keep English'),
    'world_textures': ('en', '314 signage/billboard/poster/newspaper textures - decided: keep English'),
    'ui_textures': ('en', 'icons only; logos stay'),
    'movies': ('en', 'only burned-in text is the Quentin Beck sign in mnc_pal'),
}


def classify(i):
    for name, (ids, scope, _) in CATEGORIES.items():
        if i in ids:
            return name, scope
    return DEFAULT[0], DEFAULT[1]


def main():
    tdir = os.path.join(LOC, 'text')
    jpath = os.path.join(tdir, 'globaltext.json')
    j = json.load(open(jpath, encoding='utf-8'))
    first_by_en = {}
    for r in j['strings']:
        r['category'], r['scope'] = classify(r['id'])
        key = r['en']
        r['same_as'] = first_by_en.get(key, '') if r['scope'] == 'zh' else ''
        if r['scope'] == 'zh':
            first_by_en.setdefault(key, r['id'])
    j['scope_rules'] = {k: dict(scope=v[1], reason=v[2], ids=sorted(v[0])) for k, v in CATEGORIES.items()}
    j['scope_rules'][DEFAULT[0]] = dict(scope=DEFAULT[1], reason=DEFAULT[2], ids='everything else')
    j['note'] += ' scope=en rows ship the English original; same_as = id of an identical English line already translated.'
    with open(jpath, 'w', encoding='utf-8', newline='\n') as f:
        json.dump(j, f, ensure_ascii=False, indent=1)

    cols = ['id', 'category', 'scope', 'same_as', 'tokens', 'english', 'french', 'german', 'italian', 'spanish', 'chinese']
    with open(os.path.join(tdir, 'globaltext.csv'), 'w', encoding='utf-8-sig', newline='') as f:
        w = csv.writer(f); w.writerow(cols)
        for r in j['strings']:
            w.writerow([r['id'], r['category'], r['scope'], r['same_as'], ' '.join(r['tokens']),
                        r['en'], r['fr'], r['de'], r['it'], r['es'], r.get('zh', '')])
    todo = [r for r in j['strings'] if r['scope'] == 'zh' and r['same_as'] == '']
    with open(os.path.join(tdir, 'globaltext_todo.csv'), 'w', encoding='utf-8-sig', newline='') as f:
        w = csv.writer(f)
        w.writerow(['id', 'category', 'tokens', 'english', 'also_used_by', 'chinese'])
        dup_of = Counter()
        users = {}
        for r in j['strings']:
            if r['scope'] == 'zh' and r['same_as'] != '':
                users.setdefault(r['same_as'], []).append(r['id'])
        for r in todo:
            w.writerow([r['id'], r['category'], ' '.join(r['tokens']), r['en'],
                        ' '.join(map(str, users.get(r['id'], []))), r.get('zh', '')])


    summ = OrderedDict()
    for r in j['strings']:
        c = summ.setdefault(r['category'], dict(scope=r['scope'], strings=0, words=0))
        c['strings'] += 1; c['words'] += len(r['en'].split())
    total_zh = [r for r in j['strings'] if r['scope'] == 'zh']
    out = dict(globaltext=summ,
               to_translate=dict(strings=len(total_zh), unique=len(todo),
                                 words=sum(len(r['en'].split()) for r in todo),
                                 chars=sum(len(r['en']) for r in todo)),
               kept_english=sum(1 for r in j['strings'] if r['scope'] == 'en'),
               xbe={g: v[0] for g, v in XBE_SCOPE.items()}, other_assets={k: v[0] for k, v in OTHER_ASSETS.items()})
    with open(os.path.join(LOC, 'scope_summary.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(out, f, ensure_ascii=False, indent=1)
    print('scope:', out['to_translate'], 'kept English:', out['kept_english'])


if __name__ == '__main__':
    main()
