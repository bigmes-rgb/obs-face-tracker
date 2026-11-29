#!/usr/bin/env python3
"""Check that the head's phone pages say exactly what the plugin says, for every tracker status.

    python3 tools/check_status_words.py <x70-head>/x70_head/pages.h

Builds tests/print-status-words.cpp (the plugin's words, src/x70-status.cpp), runs the pages' trkWords() in node for
the same inputs (both pages carry a copy), and compares every headline, detail and calibration line.
"""
import json, os, re, subprocess, sys, tempfile

def main(pages):
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    tmp = tempfile.mkdtemp()
    exe = os.path.join(tmp, 'words')
    subprocess.check_call(['g++', '-std=c++17', '-O1', os.path.join(root, 'tests/print-status-words.cpp'),
                           os.path.join(root, 'src/x70-status.cpp'), '-o', exe])
    want = [json.loads(l) for l in subprocess.check_output([exe]).decode().splitlines()]
    src = open(pages, encoding='utf-8').read()
    bad = 0
    for name in ('PAGE', 'TUNE'):
        html = re.search(r'\b%s\[\] PROGMEM = R"HTML\((.*?)\)HTML"' % name, src, re.S).group(1)
        js = re.search(r'(function trkWords\(t\)\{.*?\n)function esc', html, re.S).group(1)
        prog = js + '''
const rows = %s;
const out = rows.map(r => { const t = [r.id, 1, r.dir < 0 ? 1 : 2, r.cd < 0 ? 255 : r.cd, r.id == 5 ? 42 : 255, r.flags, 1, 131, 120, 30, 100];
  const w = trkWords(t); return w ? [w.h, w.d, w.c] : null; });
console.log(JSON.stringify(out));''' % json.dumps(want)
        f = os.path.join(tmp, name + '.js')
        open(f, 'w', encoding='utf-8').write(prog)
        got = json.loads(subprocess.check_output(['node', f]).decode())
        for w, g in zip(want, got):
            exp = [w['h'], w['d'], w['c']]
            if g != exp:
                bad += 1
                if bad <= 10:
                    print('%s: status %d (dir %d, countdown %d, flags %d) differs:\n  plugin: %s\n  page:   %s' %
                          (name, w['id'], w['dir'], w['cd'], w['flags'], exp, g))
    print('%d statuses x 2 pages compared: %s' % (len(want), 'all the same' if not bad else '%d differ' % bad))
    return 1 if bad else 0

if __name__ == '__main__':
    sys.exit(main(sys.argv[1]))
