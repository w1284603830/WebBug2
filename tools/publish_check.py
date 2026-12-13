#!/usr/bin/env python3
"""Checks what git would publish: no game files, nothing made from them, no machine paths or personal details.

  python tools/publish_check.py            the files git tracks or would add (git ls-files -co --exclude-standard)
  python tools/publish_check.py --staged   only the staged files (the pre-commit hook: git config core.hooksPath .githooks)

Extra words to refuse (your user name, e-mail, local folders) go one per line in tools/publish_check.local.txt
(gitignored) or in the environment variable SM2_PUBLISH_DENY, separated by ';'. Exit code 1 lists every problem.
"""
import os, re, subprocess, sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LOCAL = os.path.join(REPO, 'tools', 'publish_check.local.txt')

# The game, its parts and analysis databases of it
BANNED_EXT = {'.xbe', '.iso', '.xiso', '.pak', '.xmv', '.xpr', '.xwb', '.xsb', '.wma', '.i64', '.idb', '.id0', '.id1',
              '.id2', '.nam', '.til', '.gzf', '.dmp', '.mdmp'}
MAX_BYTES = 5 << 20
BIG_OK = ('l10n/patches/',)            # the language patches: new bytes only, about 0.8 MB each
TEXT_EXT = {'.c', '.h', '.cpp', '.hpp', '.inc', '.py', '.ps1', '.bat', '.cmd', '.cmake', '.txt', '.md', '.json',
            '.yml', '.yaml', '.ini', '.rc', '.csv', '.tsv', '.hlsl', '.fx', '.asm', '.java', '.gitignore',
            '.gitattributes', ''}
GENERIC = [
    (re.compile(r'[A-Za-z]:[\\/]+Users[\\/]+(?!Public\b)[^\\/\s"\'<>]+', re.I), 'a user folder path'),
    (re.compile(r'/home/[a-z_][\w.-]*/|/Users/(?!Shared/)[\w.-]+/'), 'a home folder path'),
    (re.compile(r'[\w.+-]+@(?!example\.|users\.noreply\.github\.com|anthropic\.com)[\w-]+\.[\w.-]+'), 'an e-mail address'),
]
EMAIL_OK = re.compile(r'noreply@|git@github\.com|@v\d|@\d|^slouken@libsdl\.org$')   # attribution lines, ssh remotes, action@v4, pkg@1.2, SDL's licence


def files(staged):
    cmd = ['git', 'diff', '--cached', '--name-only', '--diff-filter=ACMR', '-z'] if staged else \
          ['git', 'ls-files', '-co', '--exclude-standard', '-z']
    out = subprocess.run(cmd, cwd=REPO, capture_output=True, check=True).stdout
    return [p for p in out.decode('utf-8').split('\0') if p]


def deny_words():
    words = [w for w in os.environ.get('SM2_PUBLISH_DENY', '').split(';')]
    if os.path.exists(LOCAL):
        words += open(LOCAL, encoding='utf-8').read().splitlines()
    words = [w.strip() for w in words if w.strip() and not w.strip().startswith('#')]
    # either slash matches either slash: a folder written as F:\x or F:/x is the same folder
    sep = r'[\\/]+'
    return [(re.compile(sep.join(re.escape(p) for p in re.split(sep, w)), re.I), 'a local word') for w in words]


def main():
    staged = '--staged' in sys.argv
    pats = GENERIC + deny_words()
    problems = []
    for rel in files(staged):
        path = os.path.join(REPO, rel)
        if not os.path.isfile(path):
            continue
        low = rel.lower()
        ext = os.path.splitext(low)[1]
        if rel.replace('\\', '/') == 'tools/publish_check.local.txt':
            problems.append(f'{rel}: the local word list must stay out of git'); continue
        if ext in BANNED_EXT:
            problems.append(f'{rel}: {ext} files are game files or made from them'); continue
        size = os.path.getsize(path)
        if size > MAX_BYTES and not low.startswith(BIG_OK):
            problems.append(f'{rel}: {size:,} bytes (limit {MAX_BYTES:,})')
        with open(path, 'rb') as f:
            head = f.read(1 << 16)
        if head[:4] == b'XBEH':
            problems.append(f'{rel}: an Xbox executable'); continue
        if head[:4] == b'ZSB1':
            problems.append(f'{rel}: local subtitle table, publish only the build tools and translation data'); continue
        if ext not in TEXT_EXT or b'\0' in head[:4096]:
            continue
        text = open(path, 'rb').read().decode('utf-8', 'replace')
        for n, line in enumerate(text.splitlines(), 1):
            for rx, what in pats:
                m = rx.search(line)
                if m and not (what == 'an e-mail address' and EMAIL_OK.search(m.group(0))):
                    problems.append(f'{rel}:{n}: {what}: {m.group(0)[:60]}')
    for p in problems:
        print(p)
    print(f'publish_check: {len(problems)} problem(s)' if problems else 'publish_check: ok')
    sys.exit(1 if problems else 0)


if __name__ == '__main__':
    main()
