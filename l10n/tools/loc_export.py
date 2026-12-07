#!/usr/bin/env python3
"""Write the repository's translation data (l10n/loc) from the translators' working files.

  python -I -X utf8 l10n/tools/loc_export.py [WORKING_LOC]     default: "private_loc" in l10n/paths.local.json

The working files hold the English originals and transcripts next to the Chinese. The repository keeps only what
the build needs and what is ours: ids, Chinese and subtitle timing. The English comes from each player's own disc at
build time (prepare_src.py). The working files are only read.

  text/zh/*.tsv              id <TAB> Chinese (copied unchanged)
  subs/cutscenes.csv         scene, type, seg, start, end, chinese
  subs/dialogue.csv          id, type, seconds, chinese
  xbe/xbe_strings.csv        group, va, zh          (strings in the XBE itself that get Chinese)
  xbe/district_names.csv     idx, zh, en_check, globaltext_id, max_chars   (en_check: hash of the XBE's English)
"""
import csv, glob, json, os, shutil, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import paths  # noqa: E402
import zh_encode  # noqa: E402

SUBS = {'cutscenes.csv': ['scene', 'type', 'seg', 'start', 'end', 'chinese'],
        'dialogue.csv': ['id', 'type', 'seconds', 'chinese']}


def rows(path):
    return list(csv.DictReader(open(path, encoding='utf-8-sig')))


def write(path, cols, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w', encoding='utf-8-sig', newline='') as f:
        w = csv.writer(f, lineterminator='\n')
        w.writerow(cols)
        for r in data:
            w.writerow([r[c] for c in cols])
    return len(data)


def main():
    src = next((a for a in sys.argv[1:] if not a.startswith('--')), None) or paths.setting('private_loc')
    if not src or not os.path.isdir(src):
        raise SystemExit('give the working loc folder (or "private_loc" in l10n/paths.local.json)')
    out = paths.LOC
    report = {}
    # UI strings: the translators' files are already id + Chinese only
    zdir = os.path.join(out, 'text', 'zh')
    os.makedirs(zdir, exist_ok=True)
    names = sorted(os.path.basename(p) for p in glob.glob(os.path.join(src, 'text', 'zh', '*.tsv')))
    for old in glob.glob(os.path.join(zdir, '*.tsv')):
        if os.path.basename(old) not in names:
            os.remove(old)
    for n in names:
        p = os.path.join(src, 'text', 'zh', n)
        for line in open(p, encoding='utf-8'):
            assert line.count('\t') <= 1, (n, line[:40])   # nothing but id and Chinese
        shutil.copyfile(p, os.path.join(zdir, n))
    report['text/zh'] = len(names)
    for name, cols in SUBS.items():
        report['subs/' + name] = write(os.path.join(out, 'subs', name), cols, rows(os.path.join(src, 'subs', name)))
    x = json.load(open(os.path.join(src, 'xbe', 'xbe_strings.json'), encoding='utf-8'))
    report['xbe/xbe_strings.csv'] = write(os.path.join(out, 'xbe', 'xbe_strings.csv'), ['group', 'va', 'zh'],
                                          [s for s in x['strings'] if s.get('zh')])
    d = rows(os.path.join(src, 'xbe', 'district_names_todo.csv'))
    for r in d:
        r['en_check'] = zh_encode.text_check(r['en'])
    report['xbe/district_names.csv'] = write(os.path.join(out, 'xbe', 'district_names.csv'),
                                             ['idx', 'zh', 'en_check', 'globaltext_id', 'max_chars'], d)
    print(json.dumps(report, indent=1))


if __name__ == '__main__':
    main()
