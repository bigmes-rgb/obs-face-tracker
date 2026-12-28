#!/usr/bin/env python3
"""Every help text must be able to wrap. Qt keeps a plain text tooltip on one line, as wide as the screen; so tooltips go
through wrapped_tip() (ui/tip-text.hpp) and a filter's help texts through set_help() (src/help-tip.hpp). This looks at
every place in src/ and ui/ that sets one, and fails when one does neither. Also: a filter setting's own name of more
than 70 characters (it makes the whole window wide).

    python3 tools/check_tips.py
"""
import glob
import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')


def argument(s, i):
    """the text from s[i] to the bracket that closes the call"""
    d, j = 1, i
    while d:
        if s[j] == '"':
            j += 1
            while s[j] != '"':
                j += 2 if s[j] == '\\' else 1
        elif s[j] == '(':
            d += 1
        elif s[j] == ')':
            d -= 1
        j += 1
    return s[i:j - 1]


bad = seen = 0
for path in sorted(p for e in ('cpp', 'hpp', 'h') for d in ('src', 'ui') for p in glob.glob(os.path.join(ROOT, d, '*.' + e))):
    name = os.path.relpath(path, ROOT)
    s = open(path, encoding='utf-8').read()

    def say(at, what):
        global bad
        bad += 1
        print('%s:%d: %s' % (name, s.count('\n', 0, at) + 1, what))

    for m in re.finditer(r'setToolTip\(', s):
        seen += 1
        a = argument(s, m.end()).strip()
        # a plain name is fine when what is in it was wrapped
        if 'wrapped_tip(' in a or (re.fullmatch(r'\w+', a) and (re.search(r'\b%s = wrapped_tip\(' % a, s) or
                                                              name == 'ui/x70-dock-tools.hpp' and a == 'tip')):
            continue
        say(m.start(), 'a tooltip that cannot wrap: use wrapped_tip() (ui/tip-text.hpp)')
    if name != 'src/help-tip.hpp':
        for m in re.finditer(r'obs_property_set_long_description\(', s):
            say(m.start(), 'a help text that cannot wrap: use set_help() (src/help-tip.hpp)')
    seen += len(re.findall(r'\bset_help\(', s))
    for m in re.finditer(r'obs_(properties_add_(?!text)\w+|property_list_add_\w+)\(', s):
        for t in re.findall(r'(?:"(?:[^"\\]|\\.)*"\s*)+', argument(s, m.end())):
            t = ''.join(re.findall(r'"((?:[^"\\]|\\.)*)"', t))
            if len(t) > 70:
                say(m.start(), 'a name of %d characters: "%s..."; put the rest into its help text' % (len(t), t[:40]))
# the one plain name let through above: the dock hands it over wrapped
dock = open(os.path.join(ROOT, 'ui/face-tracker-dock.cpp'), encoding='utf-8').read()
for m in re.finditer(r'set_update_line\(', dock):
    if 'wrapped_tip(' not in argument(dock, m.end()):
        bad += 1
        print('ui/face-tracker-dock.cpp: set_update_line() without wrapped_tip()')
print('%d help texts looked at, %d wrong' % (seen, bad))
sys.exit(1 if bad else 0)
