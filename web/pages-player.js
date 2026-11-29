// SPDX-License-Identifier: GPL-3.0-or-later
// Every user's pages: Home (cards), My stats, Players, Games, Account. Songs are the games' own
// numbers; a song's name shows beside its number where the server has a names pack for the game
// (the owner's own, docs/SERVER.md "Song names"), else "song N".
import {del, enc, get, post, put} from './api.js';
import {isLocal, state} from './app.js';
import {
  ago, button, card, cardNumber, chip, clear, confirm, count, empty, errorNote, field, form, h, loading, note, pageHead, playerName, secret,
  sentence, table, toast, toggle, value, when,
} from './ui.js';

// --- Home: my cards

export async function home(view, {still}) {
  const local = isLocal();   // (a PC's own pages: every card the games here know, nothing to link)
  view.append(local ? pageHead('Cards on this PC', 'Every card the games on this PC know, and the games with a player on it.')
    : pageHead(`Hello, ${state.me.name}`, 'Your cards on this server. A card you link brings its players and scores to your account.'));
  const list = h('div', {}, loading());
  view.append(local ? card('Cards', list) : h('div', {class: 'grid-2'}, card('My cards', list), linkCard(() => draw())));
  async function draw() {
    const [cards, stats] = await Promise.all([get('/me/cards'), get('/me/stats')]);
    if (!still()) return;
    clear(list);
    if (!cards.cards.length) {
      list.append(empty(local ? 'No game on this PC has kept a card yet. Play with e\u2011AMUSEMENT on and a card, and it shows here.'
        : 'No card is linked yet. Link one with its number and PIN.'));
      return;
    }
    const ul = h('ul', {class: 'cards'});
    for (const c of cards.cards) {
      const games = stats.stats.filter((s) => s.card && s.card.toLowerCase() === c.card.toLowerCase());
      ul.append(h('li', {class: 'card-item'},
        h('div', {class: 'card-face', 'aria-hidden': 'true'}),
        h('div', {class: 'card-body'},
          h('div', {class: 'card-top'}, cardNumber(c.card), local ? h('a', {class: 'btn btn-quiet', href: '#/admin/cards?card=' + enc(c.card), text: 'PIN…',
            'aria-label': `The PIN of card ${c.card}`}) : unlink(c)),
          local ? null : h('p', {class: 'muted small'}, 'Linked ', when(c.linked)),
          games.length ? h('p', {class: 'chips', 'aria-label': 'Games with a player on this card'}, games.map((g) => chip(g.title, 'game')))
            : h('p', {class: 'muted small', text: 'No game has a player on it yet.'}))));
    }
    list.append(ul);
  }
  function unlink(c) {
    return button('Unlink', 'quiet', async () => {
          if (!await confirm('Unlink this card?', 'Unlink', true, 'Its players and scores stay on the server; they leave your account until you link it again.')) return;
          try {
            await del('/me/cards/' + enc(c.card));
            toast('Card unlinked.');
            draw();
          } catch (err) { list.prepend(errorNote(err)); }
        }, {'aria-label': `Unlink card ${c.card}`});
  }
  await draw();
}

function linkCard(done) {
  const f = form([
    field('Card number', 'card', {required: true, autocomplete: 'off', maxlength: 24, help: 'The 16 letters and digits the games show for the card. Spaces are fine.'}),
    field('PIN', 'pin', {type: 'password', required: true, inputmode: 'numeric', pattern: '[0-9]{4}', maxlength: 4, autocomplete: 'off',
      help: 'The four digits you enter at the cabinet with this card.'}),
  ], 'Link the card', async (f) => {
    try {
      await post('/me/cards', {card: value(f, 'card').replace(/[\s-]/g, ''), pin: value(f, 'pin')});
    } catch (err) {
      if (err.triesLeft === undefined) throw err;
      // (a wrong PIN: how many more before the card is locked for linking, or that it is)
      return h('div', {}, errorNote(err), err.code === 'card_locked' || err.triesLeft === 0
        ? note('warn', 'The card is locked for linking: an admin of this server unlocks it.')
        : note('warn', `${count(err.triesLeft, 'try', 'tries')} left before the card is locked for linking.`));
    }
    f.reset();
    toast('Card linked.');
    done();
    return note('ok', 'Card linked.');
  });
  return card('Link a card', h('p', {class: 'muted', text: 'A card that has played on this server, with any game’s PIN for it. Five wrong PINs lock the card for linking until an admin unlocks it.'}), f);
}

// --- song names: a game's pack (GET /games/ID/songs), asked once a game a page; none: no names

const namesOf = new Map();
const NO_NAMES = {songs: {}, charts: {}};

function songNames(game) {
  if (!namesOf.has(game)) namesOf.set(game, get('/games/' + enc(game) + '/songs').catch(() => NO_NAMES));
  return namesOf.get(game);
}

const songOf = (names, n) => (names && names.songs[String(n)]) || null;

// A song: its title with its genre and artist smaller beside it, and its number; "song N" unnamed
export function songCell(names, n) {
  const s = songOf(names, n);
  if (!s) return h('span', {class: 'song'}, h('span', {class: 'song-none', text: `song ${n}`}));
  const sub = [s.genre, s.artist].filter(Boolean).join(' · ');
  return h('span', {class: 'song'}, h('span', {class: 'song-title', text: s.title}), sub ? h('span', {class: 'song-sub', text: sub}) : null,
    h('span', {class: 'song-no', text: `#${n}`}));
}

// A chart: the pack's name for its number, with the number; unnamed, "chart N" (as "song N")
export function chartCell(names, c) {
  if (c === null || c === undefined) return null;
  const name = names && names.charts[String(c)];
  return name ? h('span', {class: 'chart'}, h('span', {text: name}), h('span', {class: 'song-no', text: `#${c}`}))
    : h('span', {class: 'song-none', text: `chart ${c}`});
}

// Does song n answer what the user typed: part of its title (or genre, artist), or its number's start
function songMatches(names, n, q) {
  if (!q) return true;
  if (/^\d+$/.test(q) && String(n).startsWith(q)) return true;
  const s = songOf(names, n);
  return !!s && `${s.title} ${s.genre || ''} ${s.artist || ''}`.toLowerCase().includes(q.toLowerCase());
}

// --- stats: a game picker, the player, the scores

function statsView(view, stats, query, base) {
  if (!stats.length) {
    view.append(card(null, empty(isLocal() ? 'No game has a player on a card of this PC yet.'
      : 'No game has a player on these cards yet. Play with a linked card and the scores show here.')));
    return;
  }
  let pick = Math.min(Math.max(parseInt(query.get('g') || '0', 10) || 0, 0), stats.length - 1);
  const label = (s) => `${s.title}${s.player ? ' · ' + s.player : ''}`;
  const sel = h('select', {id: 'game-pick'}, stats.map((s, i) => h('option', {value: String(i), text: label(s), selected: i === pick})));
  const body = h('div');
  sel.addEventListener('change', () => {
    pick = parseInt(sel.value, 10);
    history.replaceState(null, '', `#/${base}?g=${pick}`);
    draw();
  });
  view.append(h('div', {class: 'toolbar'}, h('label', {for: 'game-pick', text: 'Game'}), sel), body);
  async function draw() {
    const s = stats[pick];
    clear(body, loading());
    const names = await songNames(s.game);
    if (stats[pick] !== s) return;   // (another game picked meanwhile)
    clear(body);
    const best = s.scores.reduce((m, x) => (x.score !== null && x.score > m ? x.score : m), 0);
    const shows = showsOf(s, s.scores);
    body.append(h('div', {class: 'facts'},
      fact('Player', playerName(s) || h('span', {class: 'none', text: '–'}), 'fact-name', s.player || null),
      shows.plays ? fact('Plays', s.plays ?? '–') : null,
      fact('Songs with a score', new Set(s.scores.filter((x) => x.score != null).map((x) => x.song)).size),   // (a failed stage may keep none)
      fact('Best score', best || '–'),
      s.card ? fact('Card', cardNumber(s.card), 'fact-card') : null));
    if (!s.scores.length) {
      body.append(card(null, empty('No scores kept for this game yet.')));
      return;
    }
    const named = Object.keys(names.songs).length > 0;
    const find = h('input', {type: 'search', id: 'song-find', inputmode: named ? null : 'numeric', placeholder: named ? 'Song title or number' : 'Song number',
      'aria-label': named ? 'Find a song by its title or number' : 'Show one song number'});
    const holder = h('div');
    const fill = () => {
      const q = find.value.trim();
      const rows = q ? s.scores.filter((x) => songMatches(names, x.song, q)) : s.scores;
      clear(holder, rows.length ? scoresTable(rows, names, shows) : empty(named ? `No song matches “${q}”.` : `No song number starting ${q}.`));
    };
    find.addEventListener('input', fill);
    body.append(card('Scores', h('div', {class: 'toolbar'}, find, h('span', {class: 'muted small', text: count(s.scores.length, 'chart')})), holder));
    fill();
  }
  draw();
}

// A tile: a word and its value. cls: 'fact-name' (one line, cut short with its whole text as the title),
// 'fact-card' (a card number on one line)
function fact(k, v, cls, title) {
  return h('div', {class: ['fact', cls]}, h('span', {class: 'fact-k', text: k}), h('span', {class: 'fact-v', title}, v));
}

// What a game's scores carry (the server's "shows"): a play count for the player (plays), one a row
// (song_plays), a clear mark a row (clear). An older server says nothing: what the rows have
function showsOf(game, rows) {
  if (game && game.shows) return game.shows;
  return {plays: true, song_plays: rows.some((r) => r.plays !== null && r.plays !== undefined), clear: rows.some((r) => r.clear_name)};
}

// A row's clear mark: the server's word for it, coloured as failed, cleared or a full combo; none: nothing
export function clearMark(r) {
  const w = r.clear_name;
  if (!w) return null;
  const kind = /fail/i.test(w) ? 'bad' : /full|perfect/i.test(w) ? 'best' : /clear/i.test(w) ? 'ok' : null;
  return chip(w, kind);
}

function scoresTable(rows, names, shows) {
  return table([
    {key: 'song', label: 'Song', wide: true, cls: 'song-col', cell: (r) => songCell(names, r.song)},
    {key: 'chart', label: 'Chart', num: true, cell: (r) => chartCell(names, r.chart)},
    {key: 'score', label: 'Score', num: true},
    shows.clear ? {key: 'clear', label: 'Clear', num: true, cell: clearMark} : null,
    shows.song_plays ? {key: 'plays', label: 'Plays', num: true} : null,
  ].filter(Boolean), rows, {sort: 0, desc: false, caption: 'Scores'});
}

export async function myStats(view, {query, still}) {
  namesOf.clear();
  view.append(isLocal() ? pageHead('Players and scores', 'Each game with a player on a card of this PC: the player, and every score kept.')
    : pageHead('My stats', 'Each game a linked card has a player in: the player, and every score the server keeps.'));
  const j = await get('/me/stats');
  if (!still()) return;
  statsView(view, j.stats, query, 'stats');
}

// --- Players

export async function players(view, {still}) {
  view.append(pageHead('Players', 'The people on this server who show their stats.'));
  const j = await get('/players');
  if (!still()) return;
  if (!j.players.length) {
    view.append(card(null, empty('Nobody shows their stats yet.')));
    return;
  }
  const find = h('input', {type: 'search', placeholder: 'Find a name', 'aria-label': 'Find a player by name'});
  const ul = h('ul', {class: 'people'});
  const fill = () => {
    const q = find.value.trim().toLowerCase();
    clear(ul);
    const list = j.players.filter((p) => p.name.toLowerCase().includes(q));
    for (const p of list) ul.append(h('li', {}, h('a', {href: '#/players/' + enc(p.name), class: 'person'}, h('span', {class: 'avatar', 'aria-hidden': 'true', text: p.name.slice(0, 1).toUpperCase()}), h('span', {text: p.name}))));
    if (!list.length) ul.append(h('li', {class: 'muted', text: 'Nobody by that name.'}));
  };
  find.addEventListener('input', fill);
  view.append(card(null, h('div', {class: 'toolbar'}, find, h('span', {class: 'muted small', text: count(j.players.length, 'player')})), ul));
  fill();
}

export async function playerStats(view, {params, query, still}) {
  namesOf.clear();
  view.append(h('p', {class: 'crumbs'}, h('a', {href: '#/players', text: 'Players'})), pageHead(params.name, 'Their games and scores.'));
  try {
    const j = await get('/players/' + enc(params.name) + '/stats');
    if (!still()) return;
    statsView(view, j.stats, query, 'players/' + enc(params.name));
  } catch (err) {
    if (err.status === 403 || err.status === 404) view.append(note('info', sentence(err.message)));
    else throw err;
  }
}

// --- Games and their best scores

export async function games(view, {still}) {
  view.append(pageHead('Games', 'The games this server answers. Pick one for its best scores among the players who show theirs.'));
  const j = await get('/games');
  if (!still()) return;
  const ul = h('ul', {class: 'tiles'});
  for (const g of j.games) {
    ul.append(h('li', {}, h('a', {href: '#/games/' + enc(g.id), class: ['tile', !g.scores && 'tile-quiet']},
      h('span', {class: 'tile-title', text: g.title}), h('span', {class: 'tile-sub', text: g.scores ? 'Best scores' : 'Scores not read yet'}))));
  }
  view.append(ul);
}

export async function gameTop(view, {params, query, still}) {
  namesOf.clear();
  const [list, names] = await Promise.all([get('/games'), songNames(params.id)]);
  const g = list.games.find((x) => x.id === params.id);
  if (!still()) return;
  const named = Object.keys(names.songs).length > 0;
  const chartNames = Object.entries(names.charts).sort((a, b) => a[0] - b[0]);
  view.append(h('p', {class: 'crumbs'}, h('a', {href: '#/games', text: 'Games'})), pageHead(g ? g.title : params.id, 'Best scores among the players who show theirs, best first.'));
  if (g && !g.scores) view.append(note('info', 'The server does not read this game’s scores yet.'));
  const out = h('div');
  const picks = h('div', {class: 'picks', 'aria-live': 'polite'});
  const f = form([
    named ? field('Song', 'song', {type: 'search', maxlength: 100, value: query.get('song') || '', help: 'Part of a title, or a song number. Empty: every song.'})
      : field('Song number', 'song', {type: 'number', min: 0, inputmode: 'numeric', value: query.get('song') || '', help: 'Empty: every song.'}),
    chartNames.length ? field('Chart', 'chart', {options: [['', 'Every chart'], ...chartNames.map(([n, c]) => [n, c])], value: query.get('chart') || ''})
      : field('Chart number', 'chart', {type: 'number', min: 0, inputmode: 'numeric', value: query.get('chart') || '', help: 'The game’s own number for a chart. Empty: every chart.'}),
    field('How many', 'limit', {options: [[10, '10'], [20, '20'], [50, '50'], [100, '100']], value: query.get('limit') || '20'}),
  ], 'Show', async (f) => {
    clear(picks);
    const want = value(f, 'song');
    if (want && !/^\d+$/.test(want)) {   // (a title: the song it names, or a choice among those)
      const found = Object.keys(names.songs).map(Number).filter((n) => songMatches(names, n, want)).sort((a, b) => a - b);
      if (!found.length) return note('info', `No song’s title has “${want}” in it.`);
      if (found.length > 1) {
        const shown = found.slice(0, 30);
        picks.append(h('p', {class: 'muted small', text: found.length > shown.length ? `${count(found.length, 'song matches', 'songs match')}; the first ${shown.length}:` : `${count(found.length, 'song matches', 'songs match')}:`}),
          h('ul', {class: 'pick-list'}, shown.map((n) => h('li', {}, button(songCell(names, n), 'quiet', () => {
            f.elements.namedItem('song').value = String(n);
            f.requestSubmit();
          }, {'aria-label': `Best scores of song ${n}`})))));
        return null;
      }
      f.elements.namedItem('song').value = String(found[0]);
    }
    const q = new URLSearchParams();
    for (const k of ['song', 'chart', 'limit']) if (value(f, k)) q.set(k, value(f, k));
    history.replaceState(null, '', `#/games/${enc(params.id)}?${q}`);
    await draw(q);
  }, {class: 'form-row'});
  view.append(card(null, f, picks), out);
  async function draw(q) {
    clear(out, loading());
    const j = await get(`/games/${enc(params.id)}/top?${q}`);
    clear(out);
    if (!j.scores.length) {
      out.append(card(null, empty('No scores for that yet.')));
      return;
    }
    const shows = showsOf(j.shows ? j : g, j.scores);
    out.append(card(null, table([
      {key: 'rank', label: 'Rank', num: true},
      {key: 'user', label: 'Player', wide: true, cls: 'player-col', sort: (r) => r.user || r.player || '', cell: (r) => r.user
        ? h('span', {}, h('a', {href: '#/players/' + enc(r.user), text: r.user}), r.player ? h('span', {class: 'muted small', text: ` · ${r.player}`}) : null)
        : playerName(r)},
      {key: 'song', label: 'Song', wide: true, cls: 'song-col', cell: (r) => songCell(names, r.song)},
      {key: 'chart', label: 'Chart', num: true, cell: (r) => chartCell(names, r.chart)},
      {key: 'score', label: 'Score', num: true},
      shows.clear ? {key: 'clear', label: 'Clear', num: true, cell: clearMark} : null,
    ].filter(Boolean), j.scores, {sort: 0, caption: 'Best scores'})));
  }
  const q = new URLSearchParams();
  for (const k of ['song', 'chart', 'limit']) if (query.get(k)) q.set(k, query.get(k));
  if (named && q.get('song') && !/^\d+$/.test(q.get('song'))) f.requestSubmit();   // (a title in the link: found as typed)
  else try { await draw(q); } catch (err) { clear(out, errorNote(err)); }
}

// --- Account: password, hidden stats, personal tokens

export async function account(view, {still}) {
  view.append(pageHead('Account', `Signed in as ${state.me.name} (${state.me.role}).`));
  const pw = form([
    field('Password now', 'old', {type: 'password', required: true, autocomplete: 'current-password'}),
    field('New password', 'password', {type: 'password', required: true, autocomplete: 'new-password', help: '8 characters at least.'}),
    field('New password again', 'again', {type: 'password', required: true, autocomplete: 'new-password'}),
  ], 'Change the password', async (f) => {
    const password = f.elements.namedItem('password').value;
    if (password !== f.elements.namedItem('again').value) return note('error', 'The two new passwords are not the same.');
    await post('/me/password', {old_password: f.elements.namedItem('old').value, password});
    f.reset();
    return note('ok', 'Password changed.');
  });

  const hide = toggle('Hide my stats from other players', state.me.hide_stats, 'When on, others don’t see you in Players or among a game’s best scores. You still see your own.');
  const hideOut = h('div', {'aria-live': 'polite'});
  hide.input.addEventListener('change', async () => {
    clear(hideOut);
    hide.input.disabled = true;
    try {
      const j = await put('/me/hide_stats', {hide_stats: hide.input.checked});
      state.me.hide_stats = j.hide_stats;
      toast(j.hide_stats ? 'Your stats are hidden.' : 'Your stats show.');
    } catch (err) {
      hide.input.checked = !hide.input.checked;
      hideOut.append(errorNote(err));
    } finally { hide.input.disabled = false; }
  });

  const tokens = h('div', {}, loading());
  const made = h('div');
  const mk = form([
    field('Label', 'label', {required: true, maxlength: 64, help: 'What it is for: “phone app”, “score script”.'}),
    field('It may', 'scope', {options: [['read', 'Read only'], ['write', 'Read and change']], value: 'read'}),
  ], 'Make a token', async (f) => {
    const j = await post('/me/tokens', {label: value(f, 'label'), scope: value(f, 'scope')});
    f.reset();
    clear(made, secret(`Token “${j.label}”`, j.token, 'An app or a script sends it as “Authorization: Bearer” and the token. Keep it like a password.'));
    drawTokens();
  });

  view.append(h('div', {class: 'grid-2'}, card('Password', pw), card('Privacy', hide, hideOut)),
    card('Personal tokens', h('p', {class: 'muted', text: 'For an app or a script that reads your stats. A token works until you revoke it; a read-only one can change nothing.'}),
      made, tokens, h('h3', {text: 'A new token'}), mk));

  async function drawTokens() {
    const j = await get('/me/tokens');
    if (!still()) return;
    clear(tokens);
    if (!j.tokens.length) {
      tokens.append(empty('No tokens.'));
      return;
    }
    tokens.append(table([
      {key: 'label', label: 'Label'},
      {key: 'scope', label: 'May', cell: (t) => chip(t.scope === 'write' ? 'read and change' : 'read only', t.scope === 'write' ? 'warn' : '')},
      {key: 'created', label: 'Made', wide: true, cell: (t) => when(t.created)},
      {key: 'last_used', label: 'Last used', wide: true, cell: (t) => ago(t.last_used)},
      {key: 'id', label: '', sortable: false, cell: (t) => button('Revoke', 'quiet', async () => {
        if (!await confirm(`Revoke “${t.label}”?`, 'Revoke', true, 'Whatever uses it stops working at once.')) return;
        try {
          await del('/me/tokens/' + t.id);
          toast('Token revoked.');
          drawTokens();
        } catch (err) { tokens.prepend(errorNote(err)); }
      }, {'aria-label': `Revoke ${t.label}`})},
    ], j.tokens, {caption: 'Personal tokens'}));
  }
  await drawTokens();
}
