#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""hiraku-server local (docs/SERVER.md, "On your own PC"): the web pages and the API over a data folder
for the one person at a PC, as the launcher starts it. Over a data folder made here with made-up cards:

  - one line with a one-time address on 127.0.0.1, flushed; another on a line "url" on stdin;
  - nothing served without the address's session (pages, API, health), a wrong or used token refused,
    the address once only; it signs in with a cookie of its own (HttpOnly, SameSite=Strict);
  - a Host that isn't this PC's name for the port refused (DNS rebinding), a request from another site
    refused (Sec-Fetch-Site, Origin), a change without the CSRF value refused, no bearer token taken;
  - GET /me and /server say local; what has no meaning there answers 404 (log-in, sign-up, users,
    arcades, machines, tokens, a card's link);
  - a game's setting and a server's setting changed: the data folder's file the games' server reads
    holds the value; the folder's cards are the owner's (their players and scores shown);
  - a card's PIN refused while the launcher says a game runs, changed once it doesn't; no PIN in any answer;
  - the pages' own file beside the data folder, never in it; an address other than 127.0.0.1 or ::1
    refused at start, as is --accounts in the data folder; stdin's end stops it.

Made-up cards and PINs.

    tests/eamuse/test_local.py HIRAKU-SERVER WEB-FOLDER [HIRAKU-EAMUSE]      exit 0 when all hold
    (HIRAKU-EAMUSE: the settings changed read back by the games' own server code, --settings)
"""
import http.client, json, os, re, shutil, subprocess, sys, tempfile, time

SERVER = sys.argv[1]
WEB = os.path.abspath(sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'web'))
EAMUSE = sys.argv[3] if len(sys.argv) > 3 else None
T = tempfile.mkdtemp(prefix='hk-local-')
DATA = os.path.join(T, 'saves', 'eamuse')
CARD_A, CARD_B = 'E004010000000A01', 'E004010000000B02'
PIN_A, PIN_B, PIN_NEW = '7351', '8462', '5937'
failed = 0
answers = []   # every body the server sent: no PIN in any


def check(ok, what):
    global failed
    print(('ok    ' if ok else 'FAIL  ') + what, flush=True)
    failed += not ok


def ask(port, method, path, headers=None, body=None, host=None):
    """(status, headers lower-cased, body bytes)"""
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=20)
    h = {'Host': host or f'127.0.0.1:{port}'}
    h.update(headers or {})
    data = None if body is None else json.dumps(body).encode()
    if data is not None:
        h['Content-Type'], h['Content-Length'] = 'application/json', str(len(data))
    c.putrequest(method, path, skip_host=True, skip_accept_encoding=True)
    for k, v in h.items():
        c.putheader(k, v)
    c.endheaders(data)
    r = c.getresponse()
    b = r.read()
    hd = {k.lower(): v for k, v in r.getheaders()}
    c.close()
    answers.append(b)
    return r.status, hd, b


def js(b):
    try:
        return json.loads(b)
    except ValueError:
        return None


def files(folder):
    return {f: open(os.path.join(folder, f), 'rb').read() for f in sorted(os.listdir(folder)) if os.path.isfile(os.path.join(folder, f))}


def started(*extra, stdin=subprocess.PIPE):
    return subprocess.Popen([SERVER, 'local', '--data', DATA, '--web', WEB, *extra], stdin=stdin, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE)


def line_of(p, seconds=15):
    """the next line the program prints (the address's)"""
    end = time.time() + seconds
    while time.time() < end:
        line = p.stdout.readline().decode(errors='replace')
        if line:
            return line.strip()
        if p.poll() is not None:
            return ''
    return ''


p = None
try:
    # --- a data folder, as the games' server would have left it: two cards, a player and scores
    os.makedirs(DATA)
    with open(os.path.join(DATA, 'cards'), 'w') as f:
        f.write(f'cardid={CARD_A}\trefid=AAAA000000000001\tpass={PIN_A}\ncardid={CARD_B}\trefid=BBBB000000000002\tpass={PIN_B}\n')
    with open(os.path.join(DATA, 'iidx-FDD-players'), 'w') as f:
        f.write(f'card={CARD_A}\trid=AAAA000000000001\tid=10000001\tname=ALEX\tpass={PIN_A}\n')
    with open(os.path.join(DATA, 'iidx-FDD-scores'), 'w') as f:
        f.write('id=10000001\tmid=1001\tcl=1\tex=1500\tplays=2\tclear=4\n')
    before = files(DATA)

    # --- refused at start: an address other than this PC's, the pages' file in the data folder
    for bad in ('0.0.0.0:0', '192.168.1.10:0', 'example.org:8081'):
        r = subprocess.run([SERVER, 'local', '--data', DATA, '--api', bad], capture_output=True, timeout=20)
        check(r.returncode == 2 and b'this PC' in r.stderr, f'--api {bad}: refused, this PC only')
    r = subprocess.run([SERVER, 'local', '--data', DATA, '--accounts', os.path.join(DATA, 'pages.db')], capture_output=True, timeout=20)
    check(r.returncode == 2 and not os.path.exists(os.path.join(DATA, 'pages.db')), '--accounts in the data folder itself: refused')
    r = subprocess.run([SERVER, 'local'], capture_output=True, timeout=20)
    check(r.returncode == 2 and b'--data' in r.stderr, 'no --data: said')

    # --- started as the launcher starts it
    p = started('--parent')
    first = line_of(p)
    m = re.search(r'(http://127\.0\.0\.1:(\d+)/signin\?t=([0-9a-f]{64}))$', first)
    check(bool(m), 'one line with a one-time address on 127.0.0.1: ' + re.sub(r't=\w+', 't=…', first))
    url, port, token = m.group(1), int(m.group(2)), m.group(3)
    p.stdin.write(b'url\n')
    p.stdin.flush()
    second = line_of(p)
    m2 = re.search(r'/signin\?t=([0-9a-f]{64})$', second)
    check(bool(m2) and m2.group(1) != token and f':{port}/' in second, 'a line "url": another address, the same port')
    token2 = m2.group(1) if m2 else ''

    # --- nothing without the session
    for path in ('/', '/index.html', '/app.js', '/api/v1/server', '/api/v1/health', '/api/v1/me', '/api/v1/settings'):
        s, h, b = ask(port, 'GET', path)
        check(s == 401, f'GET {path} with no session: 401 ({s})')
    s, _, b = ask(port, 'GET', '/signin?t=' + '0' * 64)
    check(s == 403, f'a token never given: 403 ({s})')
    s, _, _ = ask(port, 'GET', '/signin')
    check(s == 403, 'no token: 403')

    # --- the Host and the other site's requests, refused before the token is looked at
    for host in ('evil.example', f'evil.example:{port}', f'127.0.0.1:{port + 1}', f'192.168.1.10:{port}'):
        s, _, _ = ask(port, 'GET', f'/signin?t={token}', host=host)
        check(s == 421, f'Host {host}: refused ({s})')
    s, _, _ = ask(port, 'GET', f'/signin?t={token}', headers={'Sec-Fetch-Site': 'cross-site'})
    check(s == 403, f'a link from another site: refused ({s})')
    s, _, _ = ask(port, 'GET', f'/signin?t={token}', headers={'Sec-Fetch-Site': 'same-site'})
    check(s == 403, f'from another port of this PC (same-site): refused ({s})')

    # --- the address signs in, once
    s, h, _ = ask(port, 'GET', f'/signin?t={token}', headers={'Sec-Fetch-Site': 'none'})
    cookie_line = h.get('set-cookie', '')
    cm = re.match(r'(hk_local=[^;]+);', cookie_line)
    check(s == 303 and h.get('location') == '/', f'the address: 303 to the pages, the address\'s own #... kept ({s}, {h.get("location")})')
    check(bool(cm) and 'HttpOnly' in cookie_line and 'SameSite=Strict' in cookie_line and 'Secure' not in cookie_line,
          'its cookie: hk_local, HttpOnly, SameSite=Strict (plain HTTP on this PC: not Secure)')
    cookie = cm.group(1) if cm else ''
    s, _, _ = ask(port, 'GET', f'/signin?t={token}')
    check(s == 403, f'the same address again: 403 ({s})')
    C = {'Cookie': cookie}

    # --- signed in
    s, h, b = ask(port, 'GET', '/', headers=C)
    check(s == 200 and b'<html' in b and 'content-security-policy' in h, 'the pages with the session')
    s, _, b = ask(port, 'GET', '/api/v1/me', headers=C)
    me = js(b) or {}
    check(s == 200 and me.get('local') is True and me.get('role') == 'admin' and me.get('game_running') is False and
          me.get('must_change_password') is False and len(me.get('csrf', '')) == 64, 'GET /me: the PC\'s owner, local, no game running')
    csrf = me.get('csrf', '')
    CC = {'Cookie': cookie, 'X-HK-CSRF': csrf}
    s, _, b = ask(port, 'GET', '/api/v1/server', headers=C)
    check(s == 200 and (js(b) or {}).get('local') is True, 'GET /server: local')
    s, _, _ = ask(port, 'GET', '/api/v1/me', headers=C, host=f'localhost:{port}')
    check(s == 200, 'Host localhost:PORT: taken')
    s, _, _ = ask(port, 'GET', '/api/v1/me', headers=C, host=f'evil.example:{port}')
    check(s == 421, f'the session with another Host: refused ({s})')
    s, _, _ = ask(port, 'GET', '/api/v1/me', headers={'Cookie': cookie, 'Authorization': 'Bearer hkt_' + '0' * 40})
    check(s == 401, f'a bearer token: not taken ({s})')

    # --- not on these pages
    for method, path in (('POST', '/api/v1/login'), ('POST', '/api/v1/signup'), ('GET', '/api/v1/users'), ('GET', '/api/v1/arcades'),
                         ('GET', '/api/v1/machines'), ('GET', '/api/v1/me/tokens'), ('POST', '/api/v1/me/cards'),
                         ('POST', '/api/v1/me/password'), ('GET', '/api/v1/players'), ('POST', '/api/v1/config/invites'),
                         ('DELETE', f'/api/v1/cards/{CARD_A}'), ('POST', f'/api/v1/cards/{CARD_A}/unlock')):
        s, _, b = ask(port, method, path, headers=CC, body={} if method != 'GET' else None)
        check(s == 404, f'{method} {path}: 404 on these pages ({s})')

    # --- the cards are the owner's: their players and scores
    s, _, b = ask(port, 'GET', '/api/v1/me/cards', headers=C)
    got = sorted(c['card'] for c in (js(b) or {}).get('cards', []))
    check(s == 200 and got == sorted([CARD_A, CARD_B]), f'GET /me/cards: every card of the folder ({got})')
    s, _, b = ask(port, 'GET', '/api/v1/me/stats', headers=C)
    stats = (js(b) or {}).get('stats', [])
    check(s == 200 and any(st.get('player') == 'ALEX' and st.get('scores') for st in stats), 'GET /me/stats: the player and the scores')

    # --- settings: what the settings page lists, then one game's and one of the server's changed
    s, _, b = ask(port, 'GET', '/api/v1/settings', headers=C)
    st = js(b) or {}
    games, own = st.get('games', []), st.get('server', [])
    check(s == 200 and games and own, f'GET /settings: {len(own)} of the server\'s own, {len(games)} games with settings, '
          f'{sum(len(g["settings"]) for g in games)} settings in all')
    print('      the server\'s own: ' + ', '.join(x['name'] for x in own))
    print('      games: ' + ', '.join(g['id'] for g in games))

    def pick(settings):
        for x in settings:
            if x.get('kind') == 'number' and x.get('value') is None and not x['name'].startswith('limit-'):
                lo, hi = x['min'], x['max']
                d = int(x['default']) if str(x['default']).lstrip('-').isdigit() else lo
                return x, (hi if d != hi else lo)
        return None, None
    game = next((g for g in games if pick(g['settings'])[0]), None)
    s_game, v_game = pick(game['settings']) if game else (None, None)
    s_own = next((x for x in own if x['name'] == 'message'), None)   # (the server's notice: a text)
    v_own = 'A made-up notice'

    check(s_game is not None and s_own is not None, 'a number setting of a game and of the server to change')
    body = {'settings': [{'game': game['id'], 'name': s_game['name'], 'value': v_game}, {'game': 'server', 'name': s_own['name'], 'value': v_own}]}
    s, _, b = ask(port, 'PUT', '/api/v1/settings', headers=C, body=body)
    check(s == 403 and (js(b) or {}).get('error') == 'csrf', f'a change without the CSRF value: 403 csrf ({s})')
    s, _, b = ask(port, 'PUT', '/api/v1/settings', headers={**CC, 'Origin': 'http://evil.example'}, body=body)
    check(s == 403, f'a change with another Origin: 403 ({s})')
    s, _, b = ask(port, 'PUT', '/api/v1/settings', headers={**CC, 'Origin': f'http://127.0.0.1:{port}'}, body=body)
    check(s == 200, f'the two settings changed ({s} {b[:200]!r})')
    now = files(DATA)
    changed = {f: v for f, v in now.items() if before.get(f) != v and f not in ('format', '.lock')}
    check(len(changed) == 2 and sorted(v.strip() for v in changed.values()) == sorted([str(v_game).encode(), v_own.encode()]),
          f'the data folder\'s files the games\' server reads hold them: {sorted(changed)}')
    s, _, b = ask(port, 'GET', '/api/v1/settings', headers=C)
    again = js(b) or {}
    g2 = next(g for g in again['games'] if g['id'] == game['id'])
    check(next(x for x in g2['settings'] if x['name'] == s_game['name'])['value'] == str(v_game) and
          next(x for x in again['server'] if x['name'] == s_own['name'])['value'] == str(v_own), 'read back as set')
    if EAMUSE:   # (the server inside HIRAKU's own code reading the folder: hiraku-eamuse --settings)
        out = subprocess.run([EAMUSE, '--data', DATA, '--settings', game['id']], capture_output=True, timeout=20).stdout.decode(errors='replace')
        row = next((l.split('\t') for l in out.splitlines() if l.split('\t')[1:2] == [s_game['name']]), [])
        out2 = subprocess.run([EAMUSE, '--data', DATA, '--settings', 'server'], capture_output=True, timeout=20).stdout.decode(errors='replace')
        row2 = next((l.split('\t') for l in out2.splitlines() if l.split('\t')[1:2] == ['message']), [])
        check(len(row) > 2 and row[2] == str(v_game) and len(row2) > 2 and row2[2] == v_own,
              f'the games\' server code reads them from the folder (hiraku-eamuse --settings): {row[:3]}, {row2[:3]}')

    # --- a card's PIN: not while a game runs, then changed
    p.stdin.write(b'game on\n')
    p.stdin.flush()
    for _ in range(50):
        if (js(ask(port, 'GET', '/api/v1/me', headers=C)[2]) or {}).get('game_running'):
            break
        time.sleep(0.1)
    s, _, b = ask(port, 'PUT', f'/api/v1/cards/{CARD_A}/pin', headers=CC, body={'pin': PIN_NEW})
    check(s == 409 and PIN_A in open(os.path.join(DATA, 'cards')).read(), f'a PIN while a game runs: 409, nothing changed ({s})')
    p.stdin.write(b'game off\n')
    p.stdin.flush()
    for _ in range(50):
        if (js(ask(port, 'GET', '/api/v1/me', headers=C)[2]) or {}).get('game_running') is False:
            break
        time.sleep(0.1)
    s, _, b = ask(port, 'PUT', f'/api/v1/cards/{CARD_A}/pin', headers=CC, body={'pin': PIN_NEW})
    cards_now = open(os.path.join(DATA, 'cards')).read()
    check(s == 200 and f'pass={PIN_NEW}' in cards_now and f'pass={PIN_B}' in cards_now, f'the PIN changed once no game runs ({s})')
    # (the song names' folder isn't there yet: not set, so the pages say where packs go; once made, set)
    s, _, b = ask(port, 'GET', '/api/v1/names', headers=C)
    unset = s == 200 and (js(b) or {}).get('set') is False
    os.makedirs(os.path.join(T, 'saves', 'eamuse-pages', 'names'))
    s, _, b = ask(port, 'GET', '/api/v1/names', headers=C)
    check(unset and s == 200 and (js(b) or {}).get('set') is True, 'GET /names: set only once eamuse-pages/names is there')
    s, _, b = ask(port, 'GET', f'/api/v1/cards/{CARD_A}', headers=C)
    check(s == 200 and (js(b) or {}).get('known') is True, 'GET /cards/CARD: known')
    # (the ee'MALL station's part of a card's page: a made-up visit's points, put in and taken out again)
    visit = os.path.join(DATA, f'player-C33-{CARD_A}')
    with open(visit, 'w') as f:
        f.write('point=700\tpending=200\tticket=3\tdate=2026-11-28\tseq=4\n')
    s, _, b = ask(port, 'GET', f'/api/v1/cards/{CARD_A.lower()}/eemall', headers=C)
    e = js(b) or {}
    os.remove(visit)
    check(s == 200 and e.get('station_mode') is False and e.get('shop', {}).get('why_none') == 'not_made' and
          (e.get('card') or {}).get('points') == 700 and e['card'].get('points_waiting') == 200 and CARD_A.encode() not in b,
          "GET /cards/CARD/eemall: the station's state and the card's points, never its number")
    s, _, b = ask(port, 'GET', '/api/v1/cards/not.a.card/eemall', headers=C)
    check(s == 404, f'GET /cards/WORD/eemall, not a card number: 404 ({s})')
    # (as whole numbers: an answer's random value or a time may hold a PIN's four digits by chance)
    leaks = [a for a in answers for pin in (PIN_A, PIN_B, PIN_NEW)
             if re.search(rb'(?<![0-9A-Za-z])' + pin.encode() + rb'(?![0-9A-Za-z])', a)]
    check(not leaks, f'no PIN in any of the {len(answers)} answers')

    # --- the second address still works (once), in another "browser"
    s, h, _ = ask(port, 'GET', f'/signin?t={token2}')
    check(s == 303 and 'hk_local=' in h.get('set-cookie', ''), 'the second address signs in too')

    # --- where the pages' own file is: beside the data folder, not in it
    pages_dir = os.path.join(T, 'saves', 'eamuse-pages')
    check(os.path.isfile(os.path.join(pages_dir, 'local.db')), 'the pages\' own file: eamuse-pages/local.db beside the data folder')
    strays = [f for f in os.listdir(DATA) if f not in before and f not in changed and f not in ('format', '.lock')]
    check(not strays, f'nothing else in the data folder ({strays})')

    # --- stdin's end: it stops
    p.stdin.close()
    try:
        code = p.wait(10)
    except subprocess.TimeoutExpired:
        code = None
    rest = p.stdout.read().decode(errors='replace')
    check(code == 0 and 'stopped' in rest, f'stdin closed: stopped, exit {code}')
    p = None

    # --- without --parent, stdin is the person's: it runs until stopped (SIGTERM here)
    q = started(stdin=subprocess.DEVNULL)
    line = line_of(q)
    time.sleep(0.5)
    alive = q.poll() is None
    q.terminate()
    try:
        q.wait(10)
    except subprocess.TimeoutExpired:
        q.kill()
        q.wait()
    check('/signin?t=' in line and alive, 'without --parent: runs with stdin closed, until stopped')
finally:
    if p and p.poll() is None:
        p.kill()
        p.wait()
    shutil.rmtree(T, ignore_errors=True)

print('FAILED' if failed else 'all hold')
sys.exit(1 if failed else 0)
