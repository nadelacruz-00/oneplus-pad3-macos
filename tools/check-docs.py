#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check the Markdown documentation before a push.

For every X.md with an X.en.md, both must have the same heading levels, link targets, images and table row
counts. Every relative link and image in every Markdown file must exist inside the repository, and every
anchor must match a heading of the target file (GitHub's slug rules). Markdown inside a tree imported from upstream,
with an ORIGIN.toml at its root, is left as upstream wrote it. CONTRIBUTING.md and CONTRIBUTING.en.md must
number the same count of questions and hard rules.

Review markers (comments that start with "核对" or "Check:", or hold only an identifier) and image files that
are still missing are listed as pending; with --release they fail the check as well.
"""
import argparse
from collections import Counter
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
FENCE = re.compile(r'^\s*(```|~~~)')
HEADING = re.compile(r'^(#{1,6})\s+(.*?)\s*#*\s*$')
INLINE_CODE = re.compile(r'(`+)(.+?)\1')
LINK = re.compile(r'(!?)\[((?:[^\[\]]|\[[^\]]*\])*)\]\(\s*<?([^)\s>]*)>?(?:\s+"[^"]*")?\s*\)')
HTML_ATTR = re.compile(r'<(img|a)\b[^>]*?\b(src|href)\s*=\s*"([^"]*)"', re.I)
HTML_ID = re.compile(r'<a\b[^>]*?\b(?:id|name)\s*=\s*"([^"]*)"', re.I)
COMMENT = re.compile(r'<!--(.*?)-->', re.S)
MARKER = re.compile(r'^\s*(?:核对|Check:)|^\s*/?[A-Za-z]+-?\d+\s*$')
RULES = {'CONTRIBUTING.en.md': ('Purpose and method', 'Before writing code', 'Design rules',
                                 'Self-review before opening a pull request', 'Hard rules', 'Sources, data and storage'),
         'CONTRIBUTING.md': ('目的与方法', '动手之前', '设计规则', '提交前自审', '硬性规则', '来源、数据与存储')}
TABLE_RULE = re.compile(r'^\s*\|?\s*:?-{3,}:?\s*(\|\s*:?-{3,}:?\s*)*\|?\s*$')


def slug(text):
    text = COMMENT.sub('', text)
    text = re.sub(r'!?\[([^\]]*)\]\([^)]*\)', r'\1', text)
    text = text.replace('`', '').replace('*', '')
    text = re.sub(r'<[^>]+>', '', text).strip().lower()
    return re.sub(r'[^\w\- ]', '', text).replace(' ', '-')


class Doc:
    def __init__(self, path):
        self.path = path
        self.rel = path.relative_to(ROOT).as_posix()
        self.headings = []      # (line, level, text)
        self.links = []         # (line, is_image, target)
        self.tables = []        # row count of each table, header and rule excluded
        self.markers = []       # (line, text)
        self.anchors = set()
        text = path.read_text(encoding='utf-8')
        for match in COMMENT.finditer(text):
            if MARKER.search(match[1]):
                self.markers.append((text.count('\n', 0, match.start()) + 1, ' '.join(match[1].split())[:80]))
        fenced = False
        rows = None
        seen = Counter()
        for number, line in enumerate(text.splitlines(), 1):
            if FENCE.match(line):
                fenced = not fenced
                continue
            if fenced:
                continue
            if line.lstrip().startswith('|'):
                if rows is None:
                    rows = 0
                elif not TABLE_RULE.match(line):
                    rows += 1
            elif rows is not None:
                self.tables.append(rows)
                rows = None
            plain = INLINE_CODE.sub('', COMMENT.sub('', line))
            heading = HEADING.match(line)
            if heading:
                self.headings.append((number, len(heading[1]), heading[2]))
                base = slug(heading[2])
                anchor = base if not seen[base] else f'{base}-{seen[base]}'
                seen[base] += 1
                self.anchors.add(anchor)
            self.anchors.update(HTML_ID.findall(plain))
            for match in LINK.finditer(plain):
                self.links.append((number, bool(match[1]), match[3]))
            for match in HTML_ATTR.finditer(plain):
                self.links.append((number, match[1].lower() == 'img', match[3]))
        if rows is not None:
            self.tables.append(rows)


def markdown_files():
    listed = subprocess.run(['git', '-C', ROOT, 'ls-files', '-co', '--exclude-standard', '*.md'],
                            capture_output=True, text=True, check=True).stdout.split()
    # A tree imported from upstream (ORIGIN.toml at its root) keeps its Markdown as upstream wrote it.
    imported = {path.parent for path in ROOT.glob('drivers/**/ORIGIN.toml')}
    return sorted(ROOT / name for name in set(listed)
                  if (ROOT / name).is_file() and imported.isdisjoint((ROOT / name).parents))


def resolve(doc, target):
    """Repository-relative (path, anchor) of a link, or None for a link that leaves the repository."""
    if re.match(r'^[a-z][a-z0-9+.-]*:', target, re.I) or target.startswith('//'):
        return None
    path, _, anchor = target.partition('#')
    resolved = (doc.path.parent / path).resolve() if path else doc.path
    if not resolved.is_relative_to(ROOT):
        return None     # GitHub-relative pages such as ../../issues
    return resolved.relative_to(ROOT).as_posix(), anchor


def normal(doc, target):
    """A link target in a form shared by both languages: no anchor, X.en.md written as X.md."""
    place = resolve(doc, target)
    if place is None:
        return target
    return re.sub(r'\.en\.md$', '.md', place[0])


def numbered(path, title):
    """The top-level numbered items under the "##" or "###" heading title, or None when the file has no such heading."""
    lines = path.read_text(encoding='utf-8').splitlines() if path.is_file() else []
    start = next((i for i, line in enumerate(lines) if re.fullmatch(r'#{2,3} ' + re.escape(title), line)), None)
    if start is None:
        return None
    level = len(lines[start].split(' ', 1)[0])
    items = []
    for line in lines[start + 1:]:
        if re.match(r'#{1,%d}\s' % level, line):
            break
        if re.match(r'\d+\.\s', line):
            items.append(line)
    return items


def rule_errors():
    """CONTRIBUTING.md and CONTRIBUTING.en.md must agree on the number of items in each numbered list of RULES."""
    found = {name: [numbered(ROOT / name, title) for title in titles] for name, titles in RULES.items()}
    if any(None in lists for lists in found.values()):
        return []
    errors = []
    for index, kind in enumerate(RULES['CONTRIBUTING.en.md']):
        counts = {name: len(lists[index]) for name, lists in found.items()}
        if len(set(counts.values())) > 1:
            errors.append(f'numbered items under "{kind}" differ: '
                          + ', '.join(f'{n} has {c}' for n, c in counts.items()))
    return errors


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--release', action='store_true', help='fail on pending review markers and missing images')
    args = parser.parse_args()
    docs = {ROOT / f: Doc(f) for f in markdown_files()}
    errors, pending = [], []
    for doc in docs.values():
        for line, image, target in doc.links:
            place = resolve(doc, target)
            if place is None:
                continue
            path, anchor = place
            where = f'{doc.rel}:{line}'
            if not (ROOT / path).exists():
                (pending if image else errors).append(f'{where}: missing {"image" if image else "link target"} {target}')
                continue
            if anchor and path.endswith('.md'):
                linked = docs.get(ROOT / path) or Doc(ROOT / path)
                if anchor not in linked.anchors:
                    errors.append(f'{where}: no heading for #{anchor} in {path}')
        for line, text in doc.markers:
            pending.append(f'{doc.rel}:{line}: review marker: {text}')
    pairs = 0
    for path, doc in docs.items():
        if not path.name.endswith('.md') or path.name.endswith('.en.md'):
            continue
        english = docs.get(path.with_name(path.name[:-3] + '.en.md'))
        if english is None:
            continue
        pairs += 1
        name = f'{doc.rel} / {english.rel}'
        levels = [h[1] for h in doc.headings], [h[1] for h in english.headings]
        if levels[0] != levels[1]:
            for (a, b) in zip(doc.headings + [None] * len(english.headings), english.headings + [None] * len(doc.headings)):
                if a is None or b is None or a[1] != b[1]:
                    errors.append(f'{name}: heading levels differ from '
                                  + (f'{doc.rel}:{a[0]} "{a[2]}"' if a else 'end') + ' vs '
                                  + (f'{english.rel}:{b[0]} "{b[2]}"' if b else 'end'))
                    break
        for image in (False, True):
            kind = 'images' if image else 'link targets'
            ours = Counter(normal(doc, t) for _, i, t in doc.links if i == image)
            theirs = Counter(normal(english, t) for _, i, t in english.links if i == image)
            if ours != theirs:
                only = ', '.join(sorted((ours - theirs).elements())) or '-'
                other = ', '.join(sorted((theirs - ours).elements())) or '-'
                errors.append(f'{name}: {kind} differ; only Chinese: {only}; only English: {other}')
        if doc.tables != english.tables:
            errors.append(f'{name}: table rows differ: {doc.tables} vs {english.tables}')
    errors += rule_errors()
    for line in errors:
        print('ERROR ' + line)
    for line in pending:
        print(('ERROR ' if args.release else 'PENDING ') + line)
    print(f'{len(docs)} Markdown files, {pairs} language pairs, {len(errors)} errors, {len(pending)} pending')
    sys.exit(1 if errors or (args.release and pending) else 0)


if __name__ == '__main__':
    main()
