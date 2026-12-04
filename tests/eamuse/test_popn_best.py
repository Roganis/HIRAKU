#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""pop'n music 12-14's BEST folder (docs/EAMUSE3.md): the record's 20 most played songs, 16-bit
song numbers after the song words, 0xffff past the last. The game never writes them and its set
sends no plays: the server counts a play per <music> of a set and answers the list, the most played
first. A player kept before the count (no pplays file) gets the songs that have a score. Made-up
players and songs only.

    tests/eamuse/test_popn_best.py [build/cmake/hiraku-eamuse]      exit 0 when all hold
"""
import base64, os, re, shutil, socket, struct, subprocess, sys, tempfile, time
SERVER = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'build', 'cmake', 'hiraku-eamuse')
D = tempfile.mkdtemp(prefix='hk-best-')
with socket.socket() as s0:
    s0.bind(('127.0.0.1', 0)); port = s0.getsockname()[1]
srv = subprocess.Popen([SERVER, '--port', str(port), '--data', D, '--quiet', '--no-relay'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
for _ in range(300):
    try:
        socket.create_connection(('127.0.0.1', port)).close(); break
    except OSError:
        time.sleep(0.1)


def call(model, body):
    x = f'<?xml version="1.0"?><call model="{model}" srcid="0"><{body}</call>'.encode()
    s = socket.create_connection(('127.0.0.1', port))
    s.sendall(b'POST / HTTP/1.0\r\nContent-Length: %d\r\n\r\n' % len(x) + x)
    out = b''
    while (d := s.recv(65536)): out += d
    return out.split(b'\r\n\r\n', 1)[1].decode('cp932', 'replace')


def unlzss(b):
    n = struct.unpack_from('<I', b)[0]; i = 4; out = bytearray(); win = bytearray(4096); r = 0xfee
    while len(out) < n:
        flags = b[i]; i += 1
        for bit in range(8):
            if len(out) >= n: break
            if flags >> bit & 1:
                c = b[i]; i += 1; out.append(c); win[r] = c; r = (r + 1) & 0xfff
            else:
                at = b[i] | (b[i + 1] & 0xf0) << 4; ln = (b[i + 1] & 15) + 3; i += 2
                for k in range(ln):
                    c = win[(at + k) & 0xfff]; out.append(c); win[r] = c; r = (r + 1) & 0xfff
    return bytes(out)


def record(answer):
    m = re.search(r'<b>([^<]*)</b>', answer)
    if not m: return None
    b = base64.b64decode(m.group(1))
    return unlzss(b) if 'f_compress="1"' in answer else b


def best(rec, at): return list(struct.unpack_from('<20H', rec, at)) if rec else None


fails = 0


def check(what, got, want):
    global fails
    ok = got == want; fails += not ok
    print(('ok  ' if ok else 'FAIL'), what, got, '' if ok else f'(want {want})', flush=True)


NONE = 0xffff
# each game: model, the player's key attribute and value, the record's size, BEST's place
CARD, REF, OLD = 'E004010000000031', '48524B0000000031', '48524B0000000032'
GAMES = [('E12:J:A:A', 'card_id', CARD, 0x708, 0x4ec), ('E13:J:A:A', 'ref_id', REF, 0xd6c, 0xa4c), ('F14:J:A:A', 'ref_id', REF, 0xdb8, 0xb14)]
try:
    for model, key, who, size, at in GAMES:
        g = model[:3]
        def pd(method, inner=''):
            return call(model, f'{g} type="playerdata" method="{method}" {key}="{who}" card_id="{CARD}" name="TEST" password="1234">{inner}</{g}>')
        rec = record(pd('new'))
        check(f'{g}: a new player, an empty BEST', best(rec, at), [NONE] * 20)
        # credit 1: songs 7 and 30; credit 2: song 30 twice (two charts), song 120; credit 3: song 7, 30
        for songs in ([(7, 0), (30, 1)], [(30, 0), (30, 1), (120, 3)], [(7, 1), (30, 2)]):
            pd('set', ''.join(f'<music num="{n}" sheet="{s}" data="1" score="50000"/>' for n, s in songs))
        rec = record(pd('get'))
        check(f'{g}: get is the record', len(rec), size)
        check(f'{g}: the most played first, then 0xffff', best(rec, at), [30, 7, 120] + [NONE] * 17)
        kept = open(os.path.join(D, f'pplays-{g}-{who}')).read()
        check(f'{g}: plays kept per song', sorted(kept.split()), sorted(['num=7', 'count=2', 'num=30', 'count=4', 'num=120', 'count=1']))
        # more than 20 songs: the 20 most played; a tie in the order first played
        pd('set', ''.join(f'<music num="{200 + n}" sheet="0" data="1" score="1"/>' for n in range(25)))
        check(f'{g}: twenty at most', best(record(pd('get')), at), [30, 7, 120] + [200 + n for n in range(17)])

    # a pop'n 13 player kept before the count: no pplays file, three scored charts on two songs
    rec = bytearray(0xd6c); rec[:4] = b'OLD!'
    open(os.path.join(D, f'pdata-E13-{OLD}'), 'wb').write(rec)
    open(os.path.join(D, f'pscore-E13-{OLD}'), 'w').write('num=55\tsheet=0\tscore=1000\nnum=12\tsheet=0\tscore=900\nnum=12\tsheet=1\tscore=800\n')
    def old(method, inner=''):
        return call('E13:J:A:A', f'E13 type="playerdata" method="{method}" ref_id="{OLD}" name="OLD!" password="1234">{inner}</E13>')
    check('E13 old player: BEST from the scored songs', best(record(old('get')), 0xa4c), [12, 55] + [NONE] * 18)
    check('E13 old player: nothing written by a get', os.path.exists(os.path.join(D, f'pplays-E13-{OLD}')), False)
    # its first credit after: counts start from the scored songs, this credit's added
    old('set', '<music num="55" sheet="1" data="1" score="2000"/><music num="55" sheet="2" data="1" score="2000"/><music num="99" sheet="0" data="1" score="10"/>')
    check('E13 old player: counted on from its scores', best(record(old('get')), 0xa4c), [55, 12, 99] + [NONE] * 17)

    # HK_POPN_BEST=0: the record as stored (here zeros where the list goes), on the same folder
    srv.terminate(); srv.wait()
    srv = subprocess.Popen([SERVER, '--port', str(port), '--data', D, '--quiet', '--no-relay'], stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, env=dict(os.environ, HK_POPN_BEST='0'))
    for _ in range(300):
        try:
            socket.create_connection(('127.0.0.1', port)).close(); break
        except OSError:
            time.sleep(0.1)
    check('E13 HK_POPN_BEST=0: the stored bytes sent', best(record(old('get')), 0xa4c), [0] * 20)
finally:
    srv.terminate(); srv.wait()
    shutil.rmtree(D, ignore_errors=True)
print('all hold' if not fails else f'{fails} failed')
sys.exit(1 if fails else 0)
