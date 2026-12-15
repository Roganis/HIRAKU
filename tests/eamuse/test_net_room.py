#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""NET TAISEN's lowest room (the setting net_room, docs/EAMUSE3.md "The rooms and the songs'
levels"): a pop'n music NET TAISEN player's class is a room 0-9, the highest song level its song
select offers. By default (net_room 0) that is the game's own ladder; a host who sets net_room R
(7: up to level 40, 9: every level) has every player play in room R or higher from the first
credit. pop'n 12 and 13 take each class's room from game get's
room_num; pop'n 14-18 from the player's record, which the server answers with the class raised (and
a new NET TAISEN player's first credit counted, so the game skips ROOM SELECT) without keeping the
change. Made-up players and numbers only.

    tests/eamuse/test_net_room.py [build/cmake/hiraku-eamuse]      exit 0 when all hold
"""
import base64, os, re, shutil, socket, struct, subprocess, sys, tempfile, time
SERVER = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'build', 'cmake', 'hiraku-eamuse')
D = tempfile.mkdtemp(prefix='hk-netroom-')
with socket.socket() as s0:
    s0.bind(('127.0.0.1', 0)); port = s0.getsockname()[1]
srv = subprocess.Popen([SERVER, '--port', str(port), '--data', D, '--quiet', '--no-relay'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
for _ in range(300):   # up to 30 s: a freshly built server read from a slow disk
    try:
        socket.create_connection(('127.0.0.1', port)).close(); break
    except OSError:
        time.sleep(0.1)


def call(model, body):
    x = f'<?xml version="1.0"?><call model="{model}" srcid="0">{body}</call>'.encode()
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


def record(answer):   # the record of a get's answer: base64 (pop'n 12-15) or hex (16-18), packed or not
    m = re.search(r'<b[^>]*>([^<]*)</b>', answer)
    if not m: return None
    b = bytes.fromhex(m.group(1)) if 'bin' in answer[:m.end()] else base64.b64decode(m.group(1))
    return unlzss(b) if 'f_compress="1"' in answer else b


def setting(name, value):   # a setting of the data folder (the server reads it at each call); None: none
    p = os.path.join(D, name)
    if value is None:
        if os.path.exists(p): os.remove(p)
    else:
        open(p, 'w').write(value + '\n')


fails = 0


def check(what, got, want):
    global fails
    ok = got == want; fails += not ok
    print(('ok  ' if ok else 'FAIL'), what, got, '' if ok else f'(want {want})', flush=True)


u16 = lambda b, a: struct.unpack_from('<H', b, a)[0]
NEW, LOW, HIGH = '48524B00000000A1', '48524B00000000A2', '48524B00000000A3'
try:
    # pop'n 12 and 13: game get's room_num, each class's room
    for model in ('E12:J:A:A:2004111700', 'E13:J:A:A:2005090500'):
        g = model[:3]
        rooms = lambda: re.search(r'room_num="([^"]*)"', call(model, f'<{g} type="game" method="get"/>')).group(1)
        check(f'{g} game get, by default (0: the game\'s ladder, a room a class)', rooms(), '0,1,2,3,4,5,6,7,8,9')
        setting(f'net_room-{g}', '7')
        check(f'{g} game get, net_room 7 (up to level 40)', rooms(), '7,7,7,7,7,7,7,7,8,9')
        setting(f'net_room-{g}', '9')
        check(f'{g} game get, net_room 9 (every level)', rooms(), '9,9,9,9,9,9,9,9,9,9')
        setting(f'net_room-{g}', '0')
        check(f'{g} game get, net_room 0 (the game\'s ladder: a room a class)', rooms(), '0,1,2,3,4,5,6,7,8,9')
        setting(f'net_room-{g}', None)

    # pop'n 12-14: game get's matching_sec (the NET TAISEN song select's countdown), 30 unless set, 10-99
    for model in ('E12:J:A:A:2004111700', 'E13:J:A:A:2005090500', 'F14:J:A:A:2006071000'):
        g = model[:3]
        secs = lambda: re.search(r'matching_sec="([^"]*)"', call(model, f'<{g} type="game" method="get"/>')).group(1)
        check(f'{g} game get matching_sec by default', secs(), '30')
        setting(f'matching_sec-{g}', '99')
        check(f'{g} game get matching_sec 99', secs(), '99')
        setting(f'matching_sec-{g}', '500')
        check(f'{g} game get matching_sec 500 (two digits on the screen: 99)', secs(), '99')
        setting(f'matching_sec-{g}', '0')
        check(f'{g} game get matching_sec 0 (10 at least: 0 would leave the lobby at once)', secs(), '10')
        setting(f'matching_sec-{g}', None)

    # pop'n 14: flags 0xbe0 (bit 4: a NET credit played), class 0xbe3, where it started 0xbe5
    M14 = 'F14:J:A:A:2006071000'
    def get14(ref): return record(call(M14, f'<F14 type="playerdata" method="get" ref_id="{ref}"/>'))
    blank = bytearray(0xdb8)
    open(os.path.join(D, f'pdata-F14-{NEW}'), 'wb').write(blank)
    low = bytearray(blank); low[0xbe0], low[0xbe3], low[0xbe4], low[0xbe5] = 0x30, 2, 40, 1
    open(os.path.join(D, f'pdata-F14-{LOW}'), 'wb').write(low)
    high = bytearray(blank); high[0xbe0], high[0xbe3], high[0xbe5] = 0x70, 8, 3
    open(os.path.join(D, f'pdata-F14-{HIGH}'), 'wb').write(high)
    r = get14(NEW)
    check('F14 by default (0), new player: ROOM SELECT ahead (no credit, room 0)', (r[0xbe0], r[0xbe3], r[0xbe5]), (0, 0, 0))
    r = get14(LOW)
    check('F14 by default (0), player in room 2: room 2', (r[0xbe3], r[0xbe5]), (2, 1))
    setting('net_room-F14', '7')
    r = get14(NEW)
    check('F14 new NET player: one credit counted, room 7, started in 7', (r[0xbe0], r[0xbe3], r[0xbe5]), (0x10, 7, 7))
    check('F14 new NET player: the game\'s reset block (skill 15, four jobs, conditions 50)',
          (r[0xbe4], u16(r, 0xd66), set(r[0xc79:0xc79 + 51])), (15, 0xf, {0x32}))
    r = get14(LOW)
    check('F14 player in room 2: room 7, skill and credits as they were', (r[0xbe0], r[0xbe3], r[0xbe4], r[0xbe5]), (0x30, 7, 40, 7))
    r = get14(HIGH)
    check('F14 player in room 8: as it is', (r[0xbe0], r[0xbe3], r[0xbe5]), (0x70, 8, 3))
    check('F14 the kept records unchanged by get', open(os.path.join(D, f'pdata-F14-{LOW}'), 'rb').read() == bytes(low), True)
    setting('net_room-F14', '9')
    check('F14 net_room 9: room 9', get14(LOW)[0xbe3], 9)
    setting('net_room-F14', '7')
    # a new card's player: new's answer is the record the game plays its first credit with
    r = record(call(M14, f'<F14 type="playerdata" method="new" ref_id="48524B00000000A4" name="NEW"/>'))
    check('F14 a new card\'s record: room 7, no ROOM SELECT', (r[0xbe0], r[0xbe3]), (0x10, 7))
    check('F14 ... kept as the game made it', open(os.path.join(D, 'pdata-F14-48524B00000000A4'), 'rb').read()[0xbe0:0xbe4], bytes(4))
    setting('net_room-F14', None)

    # pop'n 15-18: the NET credits (the server's count), the room, its skill, where it started
    PC = [('G15:J:A:A:2007091800', 0xb38, 0x948, 0x951, 0x952, 0x953),
          ('H16:J:A:A:2008052700', 0x6784, 0x6594, 0x65ad, 0x65ae, 0x65af),
          ('I17:J:A:A:2009022500', 0x74bc, 0xa40, 0xa98, 0xa99, 0xa9a),
          ('J39:J:A:A:2010040500', 0x1700, 0x1400, 0x1458, 0x1459, 0x145a)]
    for model, size, credits, room, skill, start in PC:
        g = model[:3]
        if g == 'G15':
            def get(ref): return record(call(model, f'<G15 method="playerdata_get" ref_id="{ref}"/>'))
        else:
            def get(ref): return record(call(model, f'<playerdata method="get" ref_id="{ref}"/>'))
        blank = bytearray(size)
        open(os.path.join(D, f'pdata-{g}-{NEW}'), 'wb').write(blank)
        low = bytearray(blank); low[credits:credits + 2] = struct.pack('<H', 12); low[room], low[skill], low[start] = 2, 40, 1
        open(os.path.join(D, f'pdata-{g}-{LOW}'), 'wb').write(low)
        r = get(NEW)
        check(f'{g} by default (0), new player: ROOM SELECT ahead (no credit, room 0)', (u16(r, credits), r[room], r[skill]), (0, 0, 0))
        r = get(LOW)
        check(f'{g} by default (0), player in room 2: room 2', (r[room], r[start]), (2, 1))
        setting(f'net_room-{g}', '7')
        r = get(NEW)
        check(f'{g} net_room 7, new NET player: one credit, room 7, skill 15 (the game\'s start), started in 7',
              (u16(r, credits), r[room], r[skill], r[start]), (1, 7, 15, 7))
        # the rest of the game's own start, one place a game: ojama conditions 50 (15-18)
        cond = {'G15': 0x9e7, 'H16': 0x6643, 'I17': 0xb47, 'J39': 0x1507}[g]
        check(f'{g} new NET player: the game\'s defaults (ojama conditions 50)', set(r[cond:cond + 51]), {0x32})
        r = get(LOW)
        check(f'{g} player in room 2 (12 credits): room 7, the rest as it was', (u16(r, credits), r[room], r[skill], r[start]), (12, 7, 40, 7))
        check(f'{g} the kept records unchanged by get', open(os.path.join(D, f'pdata-{g}-{LOW}'), 'rb').read() == bytes(low), True)
        fresh = '48524B00000000A5'
        if g == 'G15': ans = call(model, f'<G15 method="playerdata_new" ref_id="{fresh}" name="NEW" ea_passwd="1234"/>')
        else: ans = call(model, f'<playerdata method="new" ref_id="{fresh}" name="NEW"></playerdata>')
        r = record(ans)
        check(f'{g} a new card\'s record: one NET credit, room 7', (u16(r, credits), r[room], r[skill]), (1, 7, 15))
        k = open(os.path.join(D, f'pdata-{g}-{fresh}'), 'rb').read()
        check(f'{g} ... kept as the game made it (no credit, room 0)', (u16(k, credits), k[room]), (0, 0))
        setting(f'net_room-{g}', None)
        if g != 'G15':
            ans = call(model, '<game method="get"/>')
            check(f'{g} game get leaves net_room out', 'net_room' in ans, False)
    ans = call('G15:J:A:A:2007091800', '<G15 method="game_get"/>')
    check('G15 game_get leaves net_room out', 'net_room' in ans, False)

    # pop'n 18's NET credits counted at each NET credit's set, as 15-17's: a new player's block
    # first gets the game's defaults; a player from before the count keeps its block
    M18 = 'J39:J:A:A:2010040500'
    call(M18, f'<playerdata method="set" ref_id="{NEW}" play_mode="7"><netvs room="7" room_skill="17" exp="600"/></playerdata>')
    r = open(os.path.join(D, f'pdata-J39-{NEW}'), 'rb').read()
    check('J39 first NET credit kept: one credit, room 7, skill 17, defaults (conditions 50)',
          (u16(r, 0x1400), r[0x1458], r[0x1459], set(r[0x1507:0x1507 + 51])), (1, 7, 17, {0x32}))
    call(M18, f'<playerdata method="set" ref_id="{NEW}" play_mode="7"><netvs room="7" room_skill="19" exp="1200"/></playerdata>')
    r = open(os.path.join(D, f'pdata-J39-{NEW}'), 'rb').read()
    check('J39 second NET credit: two credits, skill 19', (u16(r, 0x1400), r[0x1459]), (2, 19))
    old = bytearray(0x1700); old[0x1458], old[0x1459], old[0x1507] = 3, 25, 9
    open(os.path.join(D, f'pdata-J39-{HIGH}'), 'wb').write(old)
    call(M18, f'<playerdata method="set" ref_id="{HIGH}" play_mode="7"><netvs room="3" room_skill="27"/></playerdata>')
    r = open(os.path.join(D, f'pdata-J39-{HIGH}'), 'rb').read()
    check('J39 player from before the count: one credit, its block kept', (u16(r, 0x1400), r[0x1459], r[0x1507]), (1, 27, 9))
finally:
    srv.terminate(); srv.wait()
    shutil.rmtree(D, ignore_errors=True)
print('all hold' if not fails else f'{fails} failed')
sys.exit(1 if fails else 0)
