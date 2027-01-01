#!/usr/bin/env python3
"""Guards the fixed interface between the plugin and its tracking core (src/x70-brain.hpp).

A running plugin switches to a newer tracking core only when both were built with the same X70_BRAIN_ABI. So any change
to what they exchange must raise X70_BRAIN_ABI; otherwise "Update tracking now" would load a core that does not fit.
This prints a fingerprint of the declarations in the interface headers (comments and spacing left out) and compares it
with the one recorded in src/x70-brain-abi.txt for the current X70_BRAIN_ABI.

    python3 tools/brain_abi.py           check (CI)
    python3 tools/brain_abi.py --record  record the fingerprint after a deliberate change

When the check fails: if what the plugin and the core exchange changed (a struct, a method, its order or signature),
raise X70_BRAIN_ABI in src/x70-brain.hpp and record. If only something on one side changed (for example status_in,
which only the core uses), record without raising it.
"""
import hashlib
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FILES = ['src/x70-brain.hpp', 'src/pt-det.hpp', 'src/x70-v2-types.hpp', 'src/x70-status.hpp', 'src/ptz-backend.hpp']
RECORD = os.path.join(ROOT, 'src', 'x70-brain-abi.txt')


def declarations(text):
    text = re.sub(r'/\*.*?\*/', ' ', text, flags=re.S)
    text = re.sub(r'//[^\n]*', ' ', text)
    return ' '.join(text.split())


def fingerprint():
    h = hashlib.sha256()
    for f in FILES:
        with open(os.path.join(ROOT, f), encoding='utf-8') as fp:
            h.update(f.encode() + b'\0' + declarations(fp.read()).encode() + b'\0')
    return h.hexdigest()


def abi():
    with open(os.path.join(ROOT, 'src', 'x70-brain.hpp'), encoding='utf-8') as fp:
        m = re.search(r'#define X70_BRAIN_ABI (\d+)', fp.read())
    return int(m.group(1))


def main():
    now = 'abi %d %s\n' % (abi(), fingerprint())
    if '--record' in sys.argv:
        with open(RECORD, 'w') as fp:
            fp.write(now)
        print('recorded:', now.strip())
        return 0
    recorded = open(RECORD).read() if os.path.exists(RECORD) else ''
    if recorded == now:
        print('the interface to the tracking core is unchanged:', now.strip())
        return 0
    print('The interface to the tracking core changed (%s).' % ', '.join(FILES))
    print('  recorded: %s' % recorded.strip())
    print('  now:      %s' % now.strip())
    print(__doc__.split('When the check fails:')[1].strip())
    return 1


if __name__ == '__main__':
    sys.exit(main())
