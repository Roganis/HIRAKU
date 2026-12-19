#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""hiraku-eamuse --eemall-status (runtime/eamuse/eemall.h, docs/EAMUSE3.md "ee'MALL"): the ee'MALL
station's state for the launcher, read from a data folder with no server running. On made-up folders
(a made-up card, a shop from tools/eemall_catalogue.py's made-up table and key):

  - one JSON object; a folder not made yet reads as empty (and isn't made);
  - station mode and why (the setting, a station booted, the shop), songs_open, the settings;
  - the shop: made, served, its songs, games, price and date from its shop.txt, or counted from
    catalogue.txt for a shop made before shop.txt; none: why (no station, no pop'n 12 or 13 with
    --root, the tool's last failure, not made);
  - a card: known, KONAMI ID, points, points waiting, tickets, the 60 days, songs bought by family
    with their titles from the shop, what each game is given now (songs_open: 87);
  - the card's number never printed, a word that isn't one refused (exit 2, not echoed);
  - nothing in the data folder changed by any of it.

    tests/eamuse/test_eemall_status.py [build/cmake/hiraku-eamuse]      exit 0 when all hold
"""
import json, os, re, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SERVER = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, '..', '..', 'build', 'cmake', 'hiraku-eamuse')
TOOL = os.path.join(HERE, '..', '..', 'tools', 'eemall_catalogue.py')
KEY = bytes(range(1, 33)).hex()   # made up: the station's own is read from its SSRNet.dll
CARD = 'E0040A1B2C3D4E5F'         # made up
T = tempfile.mkdtemp(prefix='hk-eemall-status-')
fails = 0


def check(ok, what):
    global fails
    fails += not ok
    print(('ok    ' if ok else 'FAIL  ') + what, flush=True)


def status(data, *extra):
    r = subprocess.run([SERVER, '--data', data, '--eemall-status', *extra], capture_output=True, text=True)
    try:
        return r.returncode, json.loads(r.stdout), r.stdout + r.stderr
    except ValueError:
        return r.returncode, None, r.stdout + r.stderr


def files(folder):
    out = {}
    for d, _, names in os.walk(folder):
        for n in names:
            p = os.path.join(d, n)
            out[os.path.relpath(p, folder)] = (open(p, 'rb').read(), os.path.getmtime(p))
    return out


def write(data, name, text):
    with open(os.path.join(data, name), 'w', encoding='utf-8') as f:
        f.write(text)


try:
    # 1. no folder yet
    nowhere = os.path.join(T, 'nowhere')
    rc, j, said = status(nowhere, CARD)
    check(rc == 0 and j is not None and not os.path.exists(nowhere), 'a folder not made yet: one JSON object, and the folder not made')
    check(j and j['station_mode'] is False and j['station_mode_why'] == 'none' and j['shop']['made'] is False and j['shop']['why_none'] == 'not_made'
          and j['installed'] is None, '... no station mode, no shop (not made), installed not asked')
    check(j and j['settings'] == {'station': -1, 'songs_open': 0, 'credit_points': 100, 'song_price': 300, 'restaurant_gift': 1,
                                  'restaurant_specials': 3}, "... the station's settings at their defaults, songs_open among them")
    check(j and j['card']['valid'] and not j['card']['known'] and j['card']['points'] == 0, '... the card unknown')

    # 2. a station has booted, a shop made, a card that bought two songs
    data = os.path.join(T, 'eamuse')
    os.makedirs(data)
    table = os.path.join(T, 'table.txt')
    with open(table, 'w', encoding='utf-8') as f:
        f.write('D11\t1\tMADE UP ONE\tpopn12,popn13\nD11\t2\tMADE UP TWO\tpopn12\n')
    done = subprocess.run([sys.executable, TOOL, '--data', data, '--table', table, '--test-key', KEY, '--price', '250', '--quiet'],
                          capture_output=True, text=True)
    check(done.returncode == 0, 'the tool writes a shop')
    shop_txt = open(os.path.join(data, 'eemall-shop', 'shop.txt'), encoding='utf-8').read()
    check(re.fullmatch(r'songs=2\ngames=popn12,popn13\nprice=250\nmade=\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ\nsetting=250\n', shop_txt) is not None,
          "the shop's own summary, shop.txt: songs, games, price, when, the price setting it was made with")
    write(data, 'eemall-station', 'model=C33:J:A:E\n')
    write(data, 'users', f'user=madeup\tpass=1234\tcards={CARD}\tactive=1\n')
    write(data, f'player-C33-{CARD}', 'point=700\tpending=200\tticket=3\tdate=2026-11-28\tseq=4\tmodel=C00:J:A:A\n')
    write(data, f'eemall-owned-{CARD}', 'family=D11\tnum=1\tstation=11001\nfamily=D11\tnum=9\tstation=11009\nfamily=C20\tnum=2\tstation=20002\n')
    before = files(data)
    rc, j, said = status(data, CARD.lower())
    check(rc == 0 and j is not None, 'a station and a shop: one JSON object')
    check(CARD not in said.upper(), "the card's number isn't printed")
    check(j['station_mode'] and j['station_mode_why'] == 'station_booted' and j['station_booted'] and not j['songs_open'],
          'station mode: a station booted')
    s = j['shop']
    check(s['made'] and s['served'] and s['songs'] == 2 and s['games'] == ['popn12', 'popn13'] and s['price'] == 250 and s['summary'] == 'shop.txt'
          and re.fullmatch(r'\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ', s['made_at'] or '') and s['why_none'] is None, 'the shop: made, served, from its shop.txt')
    c = j['card']
    check(c['known'] and c['konami_id'] and c['visited'] and c['points'] == 700 and c['points_waiting'] == 200 and c['tickets'] == 3,
          'the card (asked in lower case): known, a KONAMI ID, its points, points waiting, tickets')
    check(c['last_visit'] == '2026-11-28' and c['kept_until'] == '2027-01-27', '... its last visit and the 60 days after it')
    check(c['bought'] == {'D11': 2, 'C20': 1} and c['songs'] == {'popn10': 1, 'popn12': 2, 'popn13': 2},
          '... the songs bought by family, and what each game is given')
    check([(o['item'], o['title']) for o in c['owned']] == [(1, 'MADE UP ONE'), (9, None), (2, None)],
          "... each song bought, with its title from the player's own shop where it has one")
    check(files(data) == before, '... and the data folder as it was')

    # 3. songs_open set (as the owner sets it), then put back
    r = subprocess.run([SERVER, '--data', data, '--set', 'eemall', 'songs_open', '1'], capture_output=True, text=True)
    check(r.returncode == 0 and open(os.path.join(data, 'songs_open-C33')).read() == '1\n', '--set eemall songs_open 1: its file')
    rc, j, _ = status(data, CARD)
    check(j['songs_open'] and j['settings']['songs_open'] == 1 and j['card']['songs'] == {'popn10': 1, 'popn12': 87, 'popn13': 87},
          'songs_open 1: pop\'n 12 and 13 are given all 87, pop\'n 10 as before')
    r = subprocess.run([SERVER, '--data', data, '--set', 'eemall', 'songs_open', '2'], capture_output=True, text=True)
    check(r.returncode == 2, 'songs_open 2: refused (0 or 1)')
    subprocess.run([SERVER, '--data', data, '--set', 'eemall', 'songs_open', ''], capture_output=True)
    rc, j, _ = status(data, CARD)
    check(not j['songs_open'] and j['settings']['songs_open'] == 0, '"": back to 0')

    # 4. station 0: no station mode, the shop not served
    write(data, 'station-C33', '0\n')
    rc, j, _ = status(data, CARD)
    check(not j['station_mode'] and j['station_mode_why'] == 'off_by_setting' and j['shop']['made'] and not j['shop']['served']
          and j['card']['songs']['popn12'] == 0, 'station 0: off by the setting, the shop made but not served, the hand list (none)')
    os.remove(os.path.join(data, 'station-C33'))
    before = files(data)

    # 5. a shop made before shop.txt: counted from its catalogue
    old = os.path.join(T, 'old')
    shutil.copytree(data, old)
    os.remove(os.path.join(old, 'eemall-shop', 'shop.txt'))
    os.remove(os.path.join(old, 'eemall-station'))
    rc, j, _ = status(old)
    s = j['shop']
    check(s['made'] and s['songs'] == 2 and s['games'] == ['popn12', 'popn13'] and s['price'] == 250 and s['summary'] == 'catalogue.txt'
          and s['made_at'], 'a shop made before shop.txt: counted from catalogue.txt, its date the file\'s')
    check(j['station_mode'] and j['station_mode_why'] == 'shop' and 'card' not in j, '... station mode by the shop alone; no card asked, none said')

    # 6. no shop: why, with HIRAKU's folder (--root) and the tool's last word
    bare = os.path.join(T, 'bare')
    os.makedirs(bare)
    root = os.path.join(T, 'root')
    rc, j, _ = status(bare, '--root', root)
    check(j['installed'] == {'eemall': False, 'popn12': False, 'popn13': False} and j['shop']['why_none'] == 'no_station',
          '--root without the station: no_station')
    os.makedirs(os.path.join(root, 'dumps', 'eemall'))
    write(os.path.join(root, 'dumps', 'eemall'), 'machine.txt', 'program=JAE\n')
    os.makedirs(os.path.join(root, 'dumps', 'popn13'))
    write(os.path.join(root, 'dumps', 'popn13'), 'machine.txt', 'phase=1\n')   # (no disk named: not one the shop reads)
    rc, j, _ = status(bare, '--root', root)
    check(j['installed'] == {'eemall': True, 'popn12': False, 'popn13': False} and j['shop']['why_none'] == 'no_popn12_13',
          '... the station, no pop\'n 12 or 13 with a disk: no_popn12_13')
    write(os.path.join(root, 'dumps', 'popn13'), 'machine.txt', 'hdd=popn13.chd\n')
    rc, j, _ = status(bare, '--root', root)
    check(j['installed']['popn13'] and j['shop']['why_none'] == 'not_made', '... and pop\'n 13: not_made')
    write(bare, 'eemall-shop.tried', 'no songs read\n')
    rc, j, _ = status(bare, '--root', root)
    check(j['shop']['why_none'] == 'no_songs_read', "the tool's last run read no songs: no_songs_read")
    write(bare, 'eemall-shop.tried', 'a made-up failure\n')
    rc, j, _ = status(bare)
    check(j['shop']['why_none'] == 'failed' and j['shop']['detail'] == 'a made-up failure', '... another failure: failed, its words')
    write(bare, 'eemall-shop.tried', 'a made-up failure\nprice=25\n')
    rc, j, _ = status(bare)
    check(j['shop']['why_none'] == 'failed' and j['shop']['detail'] == 'a made-up failure',
          "... the tool's marker with the price that run had after its first line: its first line only")

    # 7. a word that isn't a card number; --root alone
    rc, j, said = status(data, 'E004/../users')
    check(rc == 2 and j is None and 'users' not in said, 'not a card number: refused, not echoed')
    r = subprocess.run([SERVER, '--data', data, '--players', '--root', root], capture_output=True, text=True)
    check(r.returncode == 2, '--root without --eemall-status: refused')

    # 8. nothing changed
    check(files(data) == before, 'the data folder: no file added, changed or touched by the status')
finally:
    shutil.rmtree(T, ignore_errors=True)

print('all hold' if not fails else f'{fails} failed')
sys.exit(1 if fails else 0)
