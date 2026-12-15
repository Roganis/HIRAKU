#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A FeliCa card at HIRAKU's server: the card readers give its number to the older games as an
E00401... one made from its first ten digits, and to the games that take FeliCa cards as it was
read. The server keeps the card by the made number, so both find the same player, and a player kept
before the number came as read is still found. Made-up calls and numbers.

    tests/eamuse/test_felica.py [build/cmake/hiraku-eamuse]      exit 0 when all hold
"""
import os, re, shutil, socket, subprocess, sys, tempfile, time
SERVER = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'build', 'cmake', 'hiraku-eamuse')
T = tempfile.mkdtemp(prefix='hk-felica-')
fails = 0


def check(ok, what):
    global fails
    fails += not ok
    print(('ok    ' if ok else 'FAIL  ') + what, flush=True)


class Server:
    def __init__(self, data):
        with socket.socket() as s0:
            s0.bind(('127.0.0.1', 0)); self.port = s0.getsockname()[1]
        self.p = subprocess.Popen([SERVER, '--port', str(self.port), '--data', data, '--quiet', '--no-relay'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(300):
            try:
                socket.create_connection(('127.0.0.1', self.port)).close(); break
            except OSError:
                time.sleep(0.1)

    def call(self, model, body):
        x = f'<?xml version="1.0"?><call model="{model}" srcid="0"><{body}</call>'.encode()
        s = socket.create_connection(('127.0.0.1', self.port))
        s.sendall(b'POST / HTTP/1.0\r\nContent-Length: %d\r\n\r\n' % len(x) + x)
        out = b''
        while (d := s.recv(65536)): out += d
        return out.split(b'\r\n\r\n', 1)[-1].decode('cp932', 'replace')

    def stop(self):
        self.p.terminate(); self.p.wait(5)


def ref(answer):
    m = re.search(r'refid="([0-9A-F]+)"', answer)
    return m.group(1) if m else ''


FELICA = '0123456789ABCDEF'        # as a reader reads it
MADE = 'E004010123456789'          # what the older games are given for it
PASS = 'E004010000001234'          # an e-AMUSEMENT pass
OTHER = '0123456780ABCDEF'         # another FeliCa card (its tenth digit differs)

try:
    D = os.path.join(T, 'data')
    s = Server(D)
    # an older game makes the card's player, by the made number
    a = s.call('E13:J:A:A', f'cardmng method="getrefid" cardtype="1" cardid="{MADE}" newflag="1" passwd="1234"></cardmng>')
    made = ref(a)
    check(len(made) == 16, 'the made number makes a player')
    # a game that takes FeliCa cards asks with the number as read: the same player
    b = s.call('E13:J:A:A', f'cardmng method="inquire" cardtype="2" cardid="{FELICA}" update="0"></cardmng>')
    check('status="0"' in b and ref(b) == made, 'the number as read finds the made number\'s player')
    c = s.call('E13:J:A:A', f'cardmng method="getrefid" cardtype="2" cardid="{FELICA}" newflag="0" passwd="1234"></cardmng>')
    check(ref(c) == made, 'getrefid with the number as read gives that player too')
    with open(os.path.join(D, 'cards')) as f:
        kept = f.read()
    check(kept.count('cardid=') == 1 and MADE in kept and FELICA not in kept, 'one card kept, by the made number')
    # an e-AMUSEMENT pass is kept as it is, and another FeliCa card is another player
    p = ref(s.call('E13:J:A:A', f'cardmng method="getrefid" cardtype="1" cardid="{PASS}" newflag="1" passwd="1234"></cardmng>'))
    o = ref(s.call('E13:J:A:A', f'cardmng method="getrefid" cardtype="2" cardid="{OTHER}" newflag="1" passwd="1234"></cardmng>'))
    check(len(p) == 16 and len(o) == 16 and len({made, p, o}) == 3, 'a pass and another FeliCa card are players of their own')
    check(ref(s.call('E13:J:A:A', f'cardmng method="inquire" cardtype="1" cardid="{PASS}" update="0"></cardmng>')) == p, 'the pass is found by its own number')
    s.stop()
finally:
    shutil.rmtree(T, ignore_errors=True)
print('FAILED' if fails else 'all hold')
sys.exit(1 if fails else 0)
