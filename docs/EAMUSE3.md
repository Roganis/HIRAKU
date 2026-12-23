# e-AMUSEMENT: the protocol and the full notes

This is the complete reference: the protocol, each game's calls, the records the server keeps,
and how each was checked. The player's guide is [EAMUSE.md](EAMUSE.md).

pop'n music 9 (2003, `C00:J:A:A`, Konami Python 1) was the first pop'n on e-AMUSEMENT. Konami's
servers for it closed in August 2003. HIRAKU plays the cabinet's card reader/writer, its 10-key,
its network, and the server, so the game's e-AMUSEMENT works again: cards, player data, KONAMI ID
and rankings.

This page is for two kinds of readers:
- **HIRAKU players:** how to run the server, offline or online (first section).
- **Server owners:** how to add pop'n 9 to an e-AMUSEMENT server, such as bemaniutils or one of
  your own. Everything the game asks and accepts is below, found from the game's own code (the
  EE program's addresses are given) and checked in HIRAKU where marked.

`tools/eamuse/check.py` checks a server against all of it. For bemaniutils there is a ready
patch, `tools/eamuse/bemaniutils/popn9-python.patch`, checked against the game (its README says
how it maps the game onto bemaniutils). It was written with an AI model, so it is for server
owners' own installs only: bemaniutils accepts no AI-written contributions.

## Running it

**In the game:** test mode > e-AMUSEMENT OPTIONS > e-AMUSEMENT **ON**, SAVE AND EXIT, then restart.
It is OFF by default, and the game plays the same without it.

**Controls:**
- **Insert:** puts the card in the slot, or takes it back when the reader has given it out.
- **The numeric keypad:** the 10-key (0–9, Enter, `.`; Backspace is Clear).

**The card** is `card.bin` in the save folder (`~/.local/share/hiraku/popn9`): 128 bytes, a fresh
pop'n 9 card until the game writes it. With a card number (`-card0`, below) it is
`cards/NUMBER.bin` instead, one file per number.

**Three ways to run the server:**

| | How | What for |
|---|---|---|
| **Offline** (default) | nothing to do: `hiraku-popn9 --window` | one cabinet; data in the save folder's `eamuse/`; runs are reproducible |
| **Online, HIRAKU's server** | on the server machine, `hiraku-eamuse --port 8080 --data DIR`; on each cabinet, `hiraku-popn9 --window -url server:8080` | several cabinets sharing cards, players and rankings |
| **Online, another server** | `hiraku-popn9 --window -url host[:port][/path]` | a server that implements this page |

**spice2x's options:** the e-AMUSEMENT options have spice2x's names and meanings
(`runtime/shell/eaoptions.h`), so a setup made for spice2x carries over. Each takes one dash or two,
and the launcher's Settings > e-AMUSEMENT writes them, laid out like spicecfg's Network page.

| Option | spice2x's name | In HIRAKU |
|---|---|---|
| `-ea` | Basic Local EA Emulation | the server inside HIRAKU. It is also what runs without `-url`, and it is ignored with `-url`, as in spice2x. Unlike spice2x's, it is the whole server: cards and data are kept |
| `-url URL` | EA Service URL | the cabinet's server: `host:port[/path]` (spice2x's form) or `http://host[:port][/path]`. In every game the path is put in front of the path of each call to that server, and the Host header is the URL's host: the PC games' calls go through a port hiraku-pc opens on its own computer for it (with a key, the Host header stays the game's, so that the services a HIRAKU server names lead back through the key). `--eamuse URL` is the older name |
| `-smartea` | Smart EA | with `-url`: if that server doesn't take a connection at start (3 s), the server inside HIRAKU |
| `-p PCBID` | PCBID | 20 hex digits, sent in place of the game's own (pop'n 9's is `01401401000100045FEF`) as `srcid` and `gpcb_id`, for a server that only takes the machines it knows (`hiraku-eamuse` with a `cabinets.txt`: `--new-cabinet` makes one). Also on System 573 GuitarFreaks and DrumMania (`srcid`) and the PC games |
| `-eakey KEY` (HIRAKU's) | Server key | with `-url`: the key of a `hiraku-eamuse` that has one (below, "A key"), or this machine's own of a `hiraku-server` (`hk2.PCBID....`, below, "A key per machine"; it is `-p` too): everything this cabinet and the server say then goes over the network sealed. Without the option, `HK_EA_KEY`'s value, which is how the launcher gives it (on no command line, in no log). On System 573 GuitarFreaks and DrumMania and the PC games too |
| `-card0 NUMBER` | Player 1 Card | the card's number, 16 hex digits (`E004...`). Without it, `card0.txt` (the working directory's, then the save folder's), as spice2x reads it. `-card1` and `card1.txt` are player 2's; pop'n has one reader |
| `-autocard off\|p1\|p2\|both` | Auto Card Insert | the card goes in by itself: it is in the slot from the start, and back in it 8 s after the reader gives it out, so the game takes it whenever it opens the slot |
| `-autopin` (HIRAKU's) | Type the card's PIN | a card HIRAKU's own server knows and holds a PIN for: its PIN typed on the 10-key when the game asks for it, a fixed time after the server reads the card (pop'n 14: 3 s; 15-18: 4 s, then Enter). Not with `-url` (the PIN is the other server's) |

- **A card with a number:** these games number their cards themselves: a new card asks the server
  (`numbering.assign`), and the game writes the number into the card. With `-card0`, HIRAKU gives
  the game the card's number itself, without asking the server, so the card carries the number
  set. Then every call about the card (`userdata`, `rank`, `playerdata`, ...) uses it. A server
  that knows the number from other games (the player's e-AMUSEMENT PASS in spice2x) can then link
  the pop'n card to the same player. The bemaniutils patch does: a number already on an account
  (as an e-AMUSEMENT PASS played in spice2x) saves to that account.
- **In online mode** the game's requests go out as the game sends them: encrypted as the game
  encrypts them, with the URL's path in front of the request path and the Host header set to the
  server. `-p` and `-card0` change the calls' contents, as above. Your network sees plain HTTP.
  HIRAKU does no DNS for the game except for its own lookups (below).
- **`HK_PY_NET_LOG=FILE`** logs every socket command, and every call and answer decrypted.
- **`hiraku-eamuse` options:**
  - `--bind ADDR` (default 0.0.0.0);
  - `--clock "2003-06-01 12:00:00"`: the time `ntp.get` gives, running from there (default: the
    host's clock);
  - `--tz 9`: with the host's clock, the cabinet's time zone in hours from UTC (default 9, Japan);
  - `--quiet`: don't print the calls.
- **Who can reach `hiraku-eamuse`:** e-AMUSE3 has no log-in of its own (a cabinet is whoever sends
  its calls), so left as it is, whoever can reach the port can read and change the players the
  server keeps (it says so when it starts). A key and two lists say whom it takes; each can be
  used alone, and what they ask adds up:
  - **A key** (`key.txt` in the data folder, or `--key-file FILE`): `hiraku-eamuse --data DIR
    --new-key` makes one nobody can guess, writes it there and prints it. From then on the server
    takes calls, and NET TAISEN's relay takes cabinets, only behind that key: nothing goes over
    the network in clear (no PCBID, card number, PIN or score to read on the way), nothing can be
    changed or said again on the way, and who hasn't the key gets no answer and puts no datagram
    into a match. The one to use for cabinets that come over the internet. Each cabinet is given
    the same key: the launcher's Settings > e-AMUSEMENT > **Server key**, or `-eakey KEY`. A key
    on both sides or on neither: a cabinet with a key is told when the server has none, or
    another. To change it, remove the file, make a new one and give it to every cabinet. The
    file's first line that isn't a `#` note is the key (12 characters at least; your own words
    will do, as long as nobody would guess them). How it is made: `runtime/shell/keyed.h`
    (ChaCha20-Poly1305 records under keys made from the text and both sides' random numbers).
    What it doesn't do: hide that a cabinet talks to the server, or protect what was recorded
    from someone who later gets the key. The PC games make their own connections in their own
    process, so hiraku-pc opens two ports on its own computer that pass them on behind the key.
  - **A key per machine** (`hiraku-server` only, the server on a database): `hiraku-server machine
    add ARCADE NAME --db FILE` prints the new machine's key, `hk2.PCBID.SECRET`, once; it is never
    shown or logged again (the database keeps only what the connection's keys are made from).
    Give that one text to the cabinet where a key goes (Server key, `-eakey`, `HK_EA_KEY`): it is
    its PCBID too, so no `-p` is needed (a `-p` that differs is said at start, and refused). Once
    the database has machines, `serve` takes only cabinets behind an enabled machine's own key,
    and from each only calls as that machine; a key for all (`key.txt`), no key, a disabled
    machine's or another machine's PCBID get nothing (the calls' port and the relay alike). The
    cabinet is told which: a machine's key whose PCBID is no enabled machine with a key gets four
    bytes, `HKKU`, and the cabinet says the server doesn't take this machine (unknown or switched
    off); an enabled machine's PCBID with a key that isn't its own (an old one, say) gets the
    server's hello and the cabinet finds the keys differ.
    `machine key PCBID` makes a new key at once, the old one no longer taken; `machine list` says
    which machines have one. `serve --no-keys` answers the enabled machines by the PCBID a call
    says instead, for a private network or a VPN where the cabinets can't be given keys.
    `hiraku-eamuse` has one key for all (or none) and turns a machine's key away, saying so.
  - **Addresses** (`--allow 192.168.1.0/24,10.0.0.5`): connections from other addresses are closed
    unanswered, on the calls' port and on NET TAISEN's relay. This computer itself is always taken.
    Nothing to set on any cabinet: the right list for a home network or a party.
  - **Cabinets** (`cabinets.txt` in the data folder, or `--cabinets FILE`): a PCBID a line, 20 hex
    digits, with a name after it if you like, `#` for notes. Once the file is there, only calls
    from those cabinets are answered (the others get an empty 403), from whatever address: the
    list for cabinets that come over the internet. `hiraku-eamuse --data DIR --new-cabinet "NAME"`
    makes a PCBID nobody else has, adds it to the file and prints it; the file is read again
    whenever it changes, with no restart. The relay carries no PCBID, so it needs `--allow` or a key.
  - **The cabinet's side:** start it with `-p PCBID` (the launcher: Options > Settings >
    e-AMUSEMENT, PCBID). Without it a game sends the PCBID its dump carries, which every copy of
    that game has: listing that one lets every such copy in. `-p` takes effect on every game with
    e-AMUSEMENT: the Konami Python games, System 573 GuitarFreaks and DrumMania, and the PC games
    (pop'n 15-18 take their PCBID from the board's e-AMUSEMENT plug, `usbGetKEYID` after
    `usbCheckSecurityNew(3, 5, 7, 9)`: HIRAKU's board gives `-p`'s there; without `-p` they send
    `00000000000000000000`, as before).
  - The server says what it refused, once a minute at most for each: `refused: a call from
    ADDRESS as cabinet PCBID` (add that line to let it in), `refused: a connection from ADDRESS`,
    or, with a key, `... without the key` / `... with another key`.
  - Neither list hides the traffic (e-AMUSE3 is plain HTTP with a cipher whose key is known): on a
    network where others can listen, a PCBID can be read and reused. The key does hide it; so does
    a VPN under the server.

  A call it can't read is refused, a connection that says nothing is let go after 15 s, and nothing
  a call holds names a file outside the data folder (`tests/eamuse/test_malformed.py`,
  `test_access.py`, `test_key.py`, `test_machine_keys.py`).

**What the HIRAKU server keeps** (the save folder's `eamuse/`, or `--data`), plain text, one record
a line, tab-separated `key=value` fields:
- `numbering`: the next card number;
- `userdata-CARD`: a card's player data, as the game wrote it;
- `users`: KONAMI IDs (user, pass, cards, active);
- `rank-score`, `rank-hitasura`, `rank-gamblerz`: each entrant's best;
- `eemall-CARD`: optional, ee'MALL item numbers for a card, one a line (the server owner writes these;
  pop'n 9 itself never asks, see `eemall.i_get`); with an ee'MALL station, the songs bought there
  instead (`eemall-owned-CARD`, the shop `eemall-shop/`: "ee'MALL" below);
- `message`: optional, written by the server owner: one line (up to 255 bytes, ASCII or
  Shift-JIS) that every cabinet downloads at start-up and scrolls across its title screen (see
  `package`). Delete it to stop.

## What the cabinet does on the network

1. **The board:** the interface board (not the PS2) has the Ethernet port. It gets its address by
   DHCP, and the game reads it from the board along with the gateway, the DNS server and a
   **local domain** (in HIRAKU, `PYTHON1-00000001`).
2. **The first lookup:** the game resolves `services.<local domain>` and POSTs `services.get` to
   it, on port 80 (`http://services` plus the domain: `0x18cd38`).
3. **The service list:** the answer lists the other services' URLs. The game uses them as given
   (`http://host[:port]/path`), with its own DNS lookups for the names.
4. **The rest:** `pcbtracker.alive`, then the sales report (`posevent`), then `ntp.get`. After
   that e-AMUSEMENT counts as up: the title says "e-AMUSEMENT 接続中!" and "カードが使用できます!!".
5. **Afterwards:** a ping (ICMP echo, raw socket) goes to the gateway from time to time. Three
   failed rounds give ROUTER COMMUNICATION ERROR. In HIRAKU the virtual network answers it.

## Transport

- **HTTP/1.0, one request per connection:**

  ```
  POST / HTTP/1.0
  Host: services.PYTHON1-00000001
  User-Agent:EAMUSE.Httpac/1.0
  Content-length: 84
  X-Eamuse-Info: 1-3eda6962-4e60          (encrypted calls only)

  <body>
  ```

- **The answer:** `HTTP/1.0 200 ...`, a `Content-Length`, and `X-Eamuse-Info` on encrypted
  answers only. Then the body, then **close the connection**: the game reads until the end of
  the stream. Any status but 200 fails the call.
- **No compression and no binary XML:** the body is XML text. Unlike later games, there is no
  `X-Compress` and no KBinXML. (pop'n 13 compresses one thing inside the XML: its player records.)

## Encryption

**Which calls are encrypted** depends on the call. **Answer in kind:**

| Encrypted (with `X-Eamuse-Info`) | In the clear (no `X-Eamuse-Info`) |
|---|---|
| services, pcbtracker, posevent, userid | ntp, numbering, package, userdata, rank, p_friend (eemall: never sent, below) |

- **The cipher:** RC4, with key = MD5(the 6 bytes of `X-Eamuse-Info: 1-xxxxxxxx-xxxx`, as hex,
  then the 26-byte shared secret `69d74627d985ee2187161570d08d93b12455035b6df0d8205df5`). This
  is the same scheme as later e-AMUSEMENT games; bemaniutils' protocol code has it.
- **Encrypted calls:** answer encrypted, with your own `X-Eamuse-Info` (any 1-xxxxxxxx-xxxx value).
- **Calls that come in the clear:** answer in the clear, **without** `X-Eamuse-Info`. The game
  compares the header's crypto version with the call's packet type, and drops an answer that
  differs before reading any XML (`0x190290`). This is the easiest thing to get wrong.

## The envelope

**A call:**

```xml
<call srcid="01401401000100045FEF" model="C00:J:A:A"><MODULE method="..." .../></call>
```

- **srcid:** the cabinet's PCB id. The same value comes as `gpcb_id` in some calls.
- **model:** the game; pop'n music 9 is `C00:J:A:A`.
- **Several calls in one:** a packet can carry more than one module element (the start-up's
  `posevent` sends income, sales and sale together).

**The answer:**

```xml
<response><MODULE status="0" ...>...</MODULE>...</response>
```

- **One module element per call, in order.**
- **Failure:** `status` other than 0, or a `fault` attribute, fails that call; `fault` on
  `<response>` fails them all. Each module's own status codes are listed below.
- **XML details:** no XML declaration is needed, and **one with an `encoding` is refused**: with
  `<?xml version="1.0" encoding="shift-jis"?>` (or `SHIFT_JIS`) in front, the game asks for
  `services.get` again and again; `<?xml version="1.0"?>` or none is fine [game]. Double quotes,
  elements written out or empty (`<x/>`) both parse, attributes in any order, and extra ones
  (`dstid` on `<response>`, `__type` on `<b>`) are ignored [game]. A text payload goes in a child
  element (`userdata`'s `<b>`).
- **The game's parser** (`0x1910e0`) calls a start handler per element, a text handler, and an
  end handler. A call is done when its module element closes.

## The modules

**Legend:**
- **[game]:** sent by the game and answered in HIRAKU, the answer accepted;
- **[code]:** from the game's request format and response parser, not seen in play yet.

Each module's parser is listed as `parse 0x…`.

**services.get** [game] (parse `0x18a808`): the other modules' URLs.

```xml
<call ...><services method="get"/></call>
<response><services expire="600" status="0">
  <item name="posevent" url="http://host[:port]/"/>
  ... pcbtracker, numbering, package, userdata, userid, local ...
</services></response>
```

**Every name above is needed.** The rank, p_friend, eemall and ntp methods look up **`local`**,
not their own names (each method's entry names the item it uses; `0x1e81e8`…). A missing item
means that method is never sent. `expire` is seconds.

**pcbtracker.alive** [game] (`0x18b588`): `<pcbtracker status="0" expire="600"/>`; `expire` optional.

**posevent** [game] (`0x18abb0`, `0x18af68`, `0x18b308`): the coin and sales reports.
- **income** (`slot1="00000002"`, coins as 8 hex digits): answer `<posevent status="0"/>`.
- **sale** (`article1=... payment1=...`) and **sales** (`play= coin= service= article=`): the
  answer **needs `approve`** (hex), e.g. `<posevent status="0" approve="1" margin="0"/>`.
  `margin` is optional, capped at 1000.

**ntp.get** [game] (`0x19b740`):

```xml
<ntp status="0"><time year="2003" month="6" day="1" hour="12" min="0" sec="19"/></ntp>
```

- **The game won't start e-AMUSEMENT** until `ntp.get` answers or 40 s pass.
- **The clock:** the game sets its own clock to this time as given (`0x18a138` → `0x1a9598`) and
  stamps its times "+9". So send the cabinet's local time, Japan time for a Japanese cabinet,
  not UTC.

**package.list / package.intend** [game] (`0x197960`; the flow `0x184410`): downloads. pop'n 9
takes one package, **`message`**: a line of text it scrolls across the top of its title screen
(`0x1237c0`). At start-up, from the title:
1. `<package method="list" pkgtype="all" model=/>`. An empty answer `<package status="0"/>` means
   nothing to download. An offer is an item:
   `<item url="http://host/message" name="message" desc="" size="N" pkgtype="all" sumtype="" sum="" from="" till=""/>`
   (the game keeps url, name, desc, size, pkgtype, sumtype and sum; it looks only for the name
   `message`).
2. `<package method="intend" url="(the item's url)" model=/>`, answered `<package status="0"/>`.
3. A plain HTTP/1.0 `GET` of the url (no e-AMUSE envelope, no encryption); the game keeps at most
   `size` - 1 bytes of the body. ASCII and Shift-JIS (kana and kanji) both show.

Checked in HIRAKU, offline and online through hiraku-eamuse: "HELLO FROM THE SERVER" and
"ひらくへようこそ！ HIRAKU e-AMUSEMENT 稼動中" scrolled across the title. A server should give a url
the cabinet reaches like its services (hiraku-eamuse uses the Host the call came with).

**numbering.assign** [game] (`0x197530`): a new card's number.

```xml
<numbering method="assign" label="cardv1" model="C00:J:A:A" format="card16m10"/>
<numbering status="0" number="2003010000000010"/>
```

- **The number:** 16 hex digits, written into the card as 8 bytes. The HIRAKU server gives
  decimal numbers with a Luhn check digit (its reading of `card16m10`). The game doesn't check
  the digit, but numbers must be unique.

**userdata.read** [game] (`0x197d80`; statuses `0x184ca0`):

```xml
<userdata method="read" card="2003010000000010" model="C00:J:A:A" label=""/>
<userdata status="0" time="2003-06-02 06:42:41+9"><b>BASE64...</b></userdata>
```

- **109:** not registered, so the game registers the player (name, then PIN).
- **110:** expired.
- **Otherwise:** send back exactly the `time` and the `<b>` elements from the last write.

**userdata.write** [game] (`0x197fc0`; answer `0x1981c0`): at the end of a credit.

```xml
<userdata method="write" card="..." time="2003-06-02 06:42:41+9" model="C00:J:A:A" label=""><b>BASE64...</b>...</userdata>
<userdata status="0"/>
```

- **The data:** base64, in `<b>` chunks of up to 0x200 bytes each.
- **The player data:** name, character, options, and the player's **PIN**. The game checks the
  PIN itself; the server only stores the blob.

**userid** (KONAMI ID: a user and password with cards; `0x198858`, `0x198650`; statuses `0x1863e8`, `0x186620`, `0x186818`):

| Call | Answer | Statuses |
|---|---|---|
| `ctou card=` [game] | `<userid status="0" user="NAME" active="1"/>` | 112: no KONAMI ID for the card; active 0 = provisional |
| `adduser model= user= pass= card=` [game] | `<userid status="0" alter=""/>` | 113: the user exists; 114: the card is someone's |
| `addcard user= pass= card= model=` [game] | `<userid status="0"/>` | 115: no such user; 116: wrong password; 114: the card is someone's |

- **`user`** is what the player typed: 8 to 32 characters from `a-z 0-9 . - _` (the screen adds
  "@konami"). **`pass`** is 4 digits from the 10-key.
- **`aflag="%d"`** is in the request builder (`0x1984f8`) but only sent when nonzero; the cabinet's
  flows never set it. **`alter`** (up to 40 characters) is read from a status-0 answer and kept;
  nothing seen shows it. Answering `alter=""` is enough.
- **What the game does with the status:** `adduser` 0: "「KONAMI ID」と「PASSWORD」が登録されました";
  113: back to the menu to try another ID; anything else: an error page, and the credit ends.
  `addcard` 0: "ポップンミュージックカードの登録が完了しました！"; 115 or 116: try again (three times
  in all); anything else: an error page. A failed call is retried three times first.

**rank** (all six: `local`, in the clear):

**`get` / `get_h` / `get_gz`** [game] (parse `0x19a080`, `0x19a5c8`, `0x19aaf0`): the
boards shown in attract mode and after play. The request carries `course_offset course_num
rank_offset rank_num`; `get_gz` has no courses.

```xml
<rank status="0">
  <item course="0" entry="2"/>                                                   (a header per course)
  <item rank="1" name="82A082A082A0" score="98765" cool="321" area="13" id="..."/>
  ...
</rank>
```

- **`get`:** score and cool.
- **`get_h`** (HITASURA): music and combo.
- **`get_gz`** (Gambler Z, by shop): `<item entry="N"/>`, then items with rank, prog, parts (hex),
  shop_name, area and id.
- **Fields:**
  - `name` and `shop_name` are uppercase hex of the Shift-JIS bytes (a plain-text `shop_name`
    shows blank) [game];
  - `id` is at most 36 characters;
  - `area` is the prefecture: 0–46 in JIS order from 0 (0 北海道, 12 東京都, 13 神奈川県, 46 沖縄県),
    255 none [game];
  - up to 20 courses, 100 entries each.
- **Where they show** [game] (only while the cabinet's network check passed, `0x2571f8`):
  - attract mode, after each demo song: "popper's ranking", one page per course (course name,
    entries as "N poppers", then 順位, なまえ, 県名, SCORE, COOL数);
  - attract mode in event phases 1 and 2, after the labyrinth: "たたかえ！ギャンブラーZ お店対抗
    RANKING" (順位, お店のなまえ, 県名, and `parts` drawn as one picture per item);
  - after a course played with a card: INTERNET RANKING, from the `register` answer.

**`register`**, **`register_h`** and **`register_gz`** [game] (parse `0x1992e8`, `0x1997f0`, `0x199c60`; statuses `0x184f68`): a result.

```xml
<rank method="register" card_id= konami_id= gpcb_id= name= course= option= score= cool= great= good= bad= combo= shop_name= area_num=/>
<rank status="0"><item entry="12" rank="3" update="1" name=.. score=.. cool=.. area=.. id=../></rank>
```

- **The answer:** the player's place in the course, the number of entries, and whether the
  result is a new best.
- **`register_h`** sends `music combo`: the songs cleared in the HITASURA run and its combo, e.g.
  `course="0" music="3" combo="365"` for the first course (3 songs) cleared. A run that clears no
  song sends none.
- **`register_gz`** sends `gpcb_id prog parts shop_name area_num`, at the end of a credit in
  event phases 1 and 2 [game], after that credit's labyrinth (its walk and any boss fight), while the
  item list shows:
  - `parts` is the labyrinth's items word (below) in 8 hex digits, `prog` the number of its bits set
    (0–25; `0x188248`). A save with two songs and the first boss sent `prog="4" parts="00084003"`;
    a credit that beat the first boss sent `prog="2" parts="00084000"` at its end.
  - Rank shops by `prog` (then `parts`): hiraku-eamuse does.
  - **Gambler Z progress is the shop's, per cabinet.** The labyrinth itself lives in the cabinet's
    own settings; the server only ranks the shops (see below).
- **`get_h`** and **`get_gz`** come at start-up in phases MAX and 1–3.
- **Phase 3** (GAMBLER Z DATA RELEASE) ends the event [game]: no labyrinth after a credit and no
  `register_gz`, but `get_gz` still comes at start-up, and attract mode shows the shop ranking
  (the final standings) after its demos, in place of the course pages.
- **Other statuses:** 700 and 701 make the game show "not ranked"-style results (meaning
  unconfirmed).
- **When it's sent:** a course result is registered when a card is in use (`0x1359e8`, from the
  result flow `0x129c68`), even for a failed course.
- **With a KONAMI ID** [game]: once `ctou` gives the card an ID, the game sends it as `konami_id`,
  and the INTERNET RANKING screen after a course shows "? 位 ? 人中" instead of the place the
  answer gives. The same with HIRAKU's server and with bemaniutils, whatever `id` and attribute
  order the answer has; without an ID the place shows. The rule wasn't found (the screen's tasks
  around `0x133900`).
- **Seen from the game:**

  ```xml
  <rank method="register" card_id="2003010000000010" konami_id="" gpcb_id="01401401000100045FEF"
        name="82A082A082A0" course="0" option="0" score="918" cool="1" great="1" good="3" bad="36"
        combo="0" shop_name="" area_num="255"/>
  ```

  The name is hex of its Shift-JIS bytes ("あああ"); `area_num` 255 is no prefecture set.

**The Gambler Z labyrinth** [game] ("ギャンブラーZ", pop'n music internet event), for reference: it
is the cabinet's, not the server's. In event phases 1 and 2 (`0x143c98`), after a credit's results
(and its staff roll when all stages were cleared), the game runs the labyrinth (`0x19e188`):
- **Steps:** one per cleared stage, two for a stage whose song counts double (`0x1088c8`, "Walk %d").
  Three cleared stages walked "1階 Aフロア" three cells.
- **The walk** follows direction bits in the map's cells. At a junction the player chooses (buttons
  4 and 6, red to confirm, a 180-frame timer); a treasure cell gives an item; stairs change floor.
- **Bosses:** from floor index 10, a door cell starts a fight: a song from the floor's table (`0x19e628`),
  whose score deals 1–5 damage (70,000 / 80,000 / 90,000 / 95,000, `0x19e720`) to the boss's 25 HP
  (50 on floor index 15). Then the walk goes on. A fight under way (HP saved, nonzero) resumes at
  the next credit's labyrinth. Seen with --autoplay, from saves set to floor index 10 ("5階 Kフロア")
  with HP 25, then 5: the boss's challenge, an EX STAGE (テクノポップ "321 STARS" EX), 100,000 and 5
  damage; at 25 HP the boss stays ("まだまだ…", 20 saved); at 5 it falls ("やーらーれーたー！"),
  INFORMATION "隠しコース 出現！ すわコース" (selectable in EXPERT from the next play), the bits
  0x84000 set, and the hero back on "1階 Aフロア" (floor 0, position 0, 0).
- **Saved** in the settings record (battery RAM, mirrored like the rest of it; the file at +0x10):

  | Offset | Field |
  |---|---|
  | `0x18` | items (low 24 bits; 0xffffff = all) and 0x1000000 = cleared, u32 |
  | `0x1c`, `0x1e` | position, s16 pair (cells; three steps took `0x1c` from -1 to -4) |
  | `0x20` | floor, u8 |
  | `0x22` | the boss's HP left, u16 (0 = no fight under way) |

  - **The bits:** 0–13 a song each, the treasures of floors 1–14 (ジャジー, ポジティブ (CS3);
    モーター5, ボッサ, プログレ (CS4); オイパンク (CS6); メランコリー, テラピー, スムース, モダン80,
    インダストリアル (CS7); ポップス・アンコール, ロックギター, ソフトロック from IIDX (REMIX)); bits
    14+k and 19+k the five bosses (an EX chart and an EXPERT course each: テクノポップ and すわ,
    ターバン and サナ, ピラミッド and パーキッツ, スカ and Des-ROW, オイパンク0 and クラシック);
    bit 24 the last boss, cleared. Read from the item list a save with every bit shows;
    `tools/unlock.py popn9` decodes a save.

  The same record holds the cabinet's shop: `area_num` (`0x35`, u8, 255 = not set) and the shop
  name (`0x37`, Shift-JIS, up to 12 characters), set in test mode > e-AMUSEMENT OPTIONS >
  e-AMUSEMENT SETTINGS (SHOP NAME SETTING, PREFECTURE). Every call that carries `shop_name` sends
  it as hex: "ひらく" and 東京都 went out as `shop_name="82D082E782AD" area_num="12"` [game].

**p_friend.get / ask / state** [game] (`0x19b070`…; the card flow `0x16da30`): pop'n friends.
`p_friend` is the player's character's place in the game's character table (`0x19ecf8`, 0–181).
The answers are status only, `<p_friend status="0"/>`.

| Call | When | Statuses |
|---|---|---|
| `get card_id gpcb_id p_friend shop_name area_num` | after the PIN, while the player data's friend flag (`+0x414`) is 0 | 0 sets the flag; 600: no, without retrying |
| `ask card_id p_friend` | after the PIN, once the flag is set | 0 keeps it; 601: no, without retrying, and the flag is cleared (the next credit sends `get` again) |
| `state card_id p_friend status` | at the end of the credit, before `userdata.write` | `status` is the game's own result (1 after a `get` or `ask` that passed, 0 otherwise) |

Anything else is retried, three times in all. The flag travels in the player data, so it is the
server's `userdata` that decides which of `get` and `ask` a card's next credit sends.

**eemall.i_get** [code] (`0x19b558`): the card's ee'MALL items (bought on Konami's ee'MALL site,
delivered to the game): `<eemall status="0"><item num="N"/>...</eemall>`, up to 99.
**pop'n 9 never sends it:** its only caller (`0x186ef8`) is called from nowhere, neither directly
nor through a pointer. A server may leave it out.

## A card's life (as checked in HIRAKU)

**A new card:**
1. **The title:** with e-AMUSEMENT up, the title says cards can be used.
2. **Start:** coins, then Start; the INFORMATION screen asks for the pop'n card. The reader reads
   it: a fresh pop'n 9 card, "C00 NEW CARD".
3. **The calls:**

   ```
   name entry -> PIN twice on the 10-key ->
   numbering.assign -> (the game formats, writes and reads back the card) ->
   "カードセーブ完了" -> userid.ctou -> play ->
   p_friend.state, userdata.write at the end of the credit
   ```

**The card again:**

```
userdata.read (status 0) -> the PIN -> "name, character, options" ->
p_friend.get (or .ask, once a get passed), userid.ctou -> play -> ... p_friend.state, userdata.write
```

**A wrong PIN:** "パスワードが違います", and play without the card.

**A KONAMI ID, on the cabinet:** at the end of a credit played with a card that has none
(`ctou` 112), the game shows INFORMATION, "KONAMI IDのご案内" (`0x1a8678`), for two minutes:

| Item | Does |
|---|---|
| KONAMI IDとは？ | explains it |
| 新規発行 | a new ID: the ID on a character wheel (buttons 4/6 turn it, red picks; its last items are cursor left and right, delete, 決定 and back), the password twice on the 10-key -> `userid.adduser` |
| カードへ登録 | this card to an existing ID: the ID, the password once -> `userid.addcard` |
| 登録を中止する | (selected at first) leave |

Checked: a new ID `hiraku09` with the first card; then a second card, registered as new, added
to it. The server's `users` then lists both cards, and `ctou` gives the ID for either.

Scripts: `oracle/scripts/popn9-eamuse-on.his`, `popn9-card-new.his`, `popn9-card-again.his`,
`popn9-konamiid-new.his`, `popn9-konamiid-addcard.his`.

## The card

The card holds no player data, only an identity.
- **Layout:** 128 bytes; 0x41 used.
  - bytes 0–3, a header, and byte 4 its CRC-8 (reflected 0x31, initial 0xff, inverted; `0x1a3050`);
  - bytes 6–13, the number from `numbering`, in reverse byte order;
  - bytes 5–0x3e, data; 0x3f–0x40, its CRC-16 (reflected 0x1021, initial 0xffff, inverted;
    `0x1a30c0`).
- **Header types** (`0x1a2728`):

  | Header | Type |
  |---|---|
  | `28 23 41 01` | a new pop'n 9 card |
  | `28 23 49 01` / `28 24 45 11` | a new pop'n 10 / 11 card (their programs; "Later games") |
  | `68 23 41 01` | registered |
  | `6c 23 41 01` | "death" (dead) |
  | `18 23 41 01` / `58 23 41 01` | location test |
  | `08 1f 7d f1` | Konami common |
  | `08 20 82 01` | e-AMUSEMENT common |

## Later games: pop'n music 10–14

Each later pop'n speaks the same transport, cipher and envelope, with its own `model` (`C20:J:A:A`
pop'n 10, `D11:J:A:A` 11, `E12:J:A:B` 12, `E13:J:A:E` 13, `F14:J:A:B` 14). HIRAKU's server picks
the game by the model's first three characters, its row in the server's table of games
(`runtime/eamuse/games.cpp`: each game's answers in the order they are tried; how to add a game is
said there); pop'n 9's answers are unchanged. Player data is
kept per game (`userdata-C20-CARD`, ...). Turning e-AMUSEMENT on: test mode > NETWORK OPTIONS >
e-AMUSEMENT OPTIONS, as in pop'n 9 (pop'n 13 and 14 start their menus' cursors on EXIT).

**pop'n music 10** (checked in HIRAKU: a new card registered, a whole credit saved, the card read
back with its PIN; `oracle/scripts/popn10-eamuse-on.his`, `popn10-card-new.his`,
`popn10-card-again.his`). The EE program's addresses are pop'n 10's.
- **As pop'n 9:** services (plus `eemall` and `shopinf`, looked up by those names), pcbtracker,
  posevent, numbering, package, userdata, userid, p_friend `state`/`ask`.
- **The card:** a new pop'n 10 card is `28 23 49 01` ("C20 NEW CARD", `0x1ad3c8` type 7; used
  `68 23 49 01`). A pop'n 9 card is offered for carrying over (name and clears; it then no longer
  works on pop'n 9): a pop'n 10 `userdata.read` of a card with no pop'n 10 data gets its pop'n 9
  data. When the player refuses, the game hands the card back with a card-unit **reset**.
- **p_friend.get** sends `card_num card_id name shop_name area_num` and reads `<p_friend
  chara_num rare_f/>` (`0x19e7e8`); no `chara_num` means none.
- **rank.exp** (pop'n 9's `rank.register`, the same fields): answer `<rank status="0" update entry
  rank hi_score hi_cool/>` on the element itself (`0x19dda8`).
- **rank.get** (no attributes): the rankings, base64 in `<b>` (`0x19e300`; the game appends one
  `<b>` after another, into a 16 KiB buffer it clears first), copied into a 0x1f30-byte table
  (`0x187be4`, at `0x18287c8`). Little-endian:
  - 15 EXPERT courses of 0x1e4 bytes each: a count (up to 20), then 20 entries of 0x18 bytes:
    0x00 the name (Shift-JIS, 13 bytes), 0x0d the place, 0x0e the prefecture (JIS code, from 1),
    0x10 the score (shown with the game's score display on), 0x14 the COOL count (`0x12b218`).
    The attract mode's INTERNET RANKING screens show them (event phase 1 and on).
  - Then (at 0x1c5c) HOSHI NI NEGAIO's shop board: a count (up to 20), then 20 entries of 0x24
    bytes: 0x00 the shop's name (25 bytes), 0x19 the place, 0x1a the prefecture, 0x1c the shop's
    granted wishes (64-bit; each a bucket icon, all 37 a special one) (`0x13afa0`). Shown as
    "お星様にお願い！ お店対抗 RANKING" in phases 2 and 3.
  - **Size:** the whole table in one `<b>` (10.7 KB) is refused (the game asks again, three
    times); HIRAKU sends it in `<b>` pieces of 768 bytes and leaves out the trailing zeros.
  HIRAKU builds it from `rank.exp` (the best per player and course, by score then COOL) and
  `rank.shop` (the latest per shop, ranked by wishes).
- **rank.course:** the server's ranking course, `<rank status="0" course_num music="a,b,c,d"
  area_num course_name user_name comment type/>` (`0x19e420`); status **117** means none.
- **rank.shop** sends `praystar_lo praystar_hi shop_name area_num`: the shop's HOSHI NI NEGAIO
  wishes (the items word of its settings, low and high 32 bits, signed decimal), its name and
  prefecture (`0x187a98`). Sent after a credit's HOSHI NI NEGAIO screen with e-AMUSEMENT on
  (`0x1a6f78`); answer `<rank status="0"/>` (121 is also taken). HIRAKU keeps the latest per shop
  (`C20-rank-shop`: `shop_name area_num mask mask_hi when`) for `rank.get`'s shop board.
- **message.get:** `<message status="0" phase="N" text="..."/>` (`0x19f4e0`). `phase` >= 0 sets the
  cabinet's event phase when it differs (`0x18dee0`, "PHASE ONLINE UPDATE"); a missing phase reads
  as 0, so answer `-1` unless you mean it. HIRAKU's server takes it from the file `phase-C20`.
- **eemall.get** (`card_id`): `<eemall status="0" now_point add_point>`, then `<item num/>` (up to
  99) and `<kisekae path pri/>` (up to 15) (`0x19eda8`).
- **shopinf.getsservip** (`srcip`): up to five `<sservip ipaddr/>`; none is fine.
- **ntp.get:** one attribute, `<ntp status="0" time="2003-06-01 12:00:00+9"/>` (`0x19da48`: six
  numbers, then an optional zone in hours).

**pop'n music 11** (`D11`; checked in HIRAKU: a new card registered, a credit saved with its
mileage, the card read back with its PIN; `oracle/scripts/popn11-eamuse-on.his`, `popn11-card-new.his`,
`popn11-card-again.his`). Game features move into a module named after the game, with a `type`;
answers are that element again (pop'n 11's parsers `0x18c858`-`0x18ddf8`), and its calls go to
the `local` service.
- **The card:** a new pop'n 11 card is `28 24 45 11` ("D11 NEW CARD"). After the card, red, the
  name (a kana grid: blue moves, red enters, the white buttons switch kana/letters; 決定 is one
  blue-left from あ), the PIN twice.
- **`D11 rank exp`:** pop'n 10's `rank.exp` (plus `chara_num`), answered on `<D11 update entry rank
  hi_score hi_cool/>`. **`pf ask`**, **`game select`** (play counts: `<music num play
  cnt/>` children), **`renewc reg`/`ask`** (a card's renewal: `old_card_id`, `new_card_id`): `<D11/>`.
- **`D11 rank get`:** the rankings in `<b>` pieces, as pop'n 10's `rank.get`, into a 0x1f80-byte
  table (`0x1932a8`): the 15 EXPERT courses as pop'n 10's, except that each entry has the
  prefecture at 0x0d and the place at 0x0e. Then (at 0x1c5c) POPN TOURIST's shop board, "ポップン・
  ツーリスト 獲得アイテム一覧": a count (up to 20), then 20 entries of 0x28 bytes: 0x00 the shop's
  name (24 bytes), 0x18 the place, 0x19 the prefecture, 0x1a-0x1d the month, day, hour and minute
  its finds were last added to, 0x20 the finds word (one bit per find; the STAGE column counts them), 0x24
  `extra` (`0x129240`). The attract mode shows the courses at phase 1 and on, and the shop board
  at phases 2 and 3. HIRAKU ranks the shops by finds, then by the earlier date.
- **`D11 rank shop`** sends `item extra shop_name area_num`: the shop's POPN TOURIST finds word and
  a second word, signed decimal. Answer `<D11/>`. HIRAKU keeps the latest per shop
  (`D11-rank-shop`), dated by the server's clock when the finds grew. (Checked with records written by
  hand; no HIRAKU run has sent one yet.)
- **`D11 pf get`:** `<D11 pf_num mobile/>`. **`D11 game get`:** `<D11 phase message expire_days/>`;
  `phase` as pop'n 10's `message.get` (-1 leaves the cabinet's own; HIRAKU's file `phase-D11`).
- **`D11 player set`** sends `card_id mileage ticket="t0,...,t8,"`; **`player get`** reads them back,
  with `course="c0,c1,c2,c3"`: `<D11 mileage ticket course/>`. HIRAKU keeps `player-D11-CARD`.
- **`eemall.check`:** `<eemall/>`. **`portfw.get`** (`privateip`): `<portfw globalip port/>`; none is fine (pop'n 12–14's NET TAISEN needs them, below).

**pop'n music 12** (`E12`; checked in HIRAKU: a new card registered, a credit saved, the card read
back with its PIN; `oracle/scripts/popn12-eamuse-on.his`, `popn12-card-new.his`, `popn12-card-again.his`).
The game-named calls as pop'n 11's, but **no `userdata`**: the player lives in `E12 playerdata`.
- **The card:** a new pop'n 12 card is `28 25 45 21` (type 0xf, `0x1ad4e4`), and pop'n 12 reads a card
  only with both CRCs right, the data's too (`0x1acbb0`): a fresh card needs the CRC-16 of its blank
  bytes 5-0x3e at 0x3f. Test mode > CARD R/W CHECK > CARD CHECK says NEW CARD for it. After the card,
  OK and red, the name (a kana/letter grid; the 99 s timer registers what is entered), the PIN twice.
- **New cards need the network up:** the game takes them only while its pings come back
  (`0x19803c`). It pings 10.2.1.10, or what the `keepalive` service names: `<item name="keepalive"
  url="ping://ADDRESS?t1=interval&amp;t2=wait&amp;rt=retries&amp;pa=router&amp;ga=center"/>`
  (`0x1981b8`; pop'n 10–14 all look `keepalive` up). It sends each ping on a socket it closes at
  once and reads the replies on another.
- **The interface board's own address:** after a new card's OK the game announces itself on the shop
  LAN (a 28-byte UDP broadcast to port 5700, `0x19fdc0`), first asking the board its address and
  netmask: board network commands **0x08** and **0x09** (RPCs 7 and 8 of the board library; board
  command = RPC number + 1), answered with 4 bytes in the reply's second word. Reliquary doesn't have
  them; without an answer the game waits there for good.
- **`playerdata new`** (`card_id card_num name password shop_name pref`) and **`get`** (`card_id`)
  answer the player's binary record, base64 in `<b>`: `<E12 status="0"><b>...</b></E12>` (`0x1917f8`;
  decoded at `0x18f860` into `0x1867e68`); `get` of an unknown card: status 109. The record, 0x708 bytes:
  0x00 the name (Shift-JIS, 13 bytes), 0x1b the puzzle position, 0x1c-0x33 six puzzle pieces
  (32-bit), 0x34 the password (four digits, a byte each), 0x38 the option and 0x3a the character
  (16-bit), from 0x3c a 16-bit word per song (2-bit clear marks per chart in bits 0-7, flags
  0x100-0x800; `0x1b3958`), 0x4ec the music select's BEST folder: the 20 most played songs, 16-bit
  song numbers, 0xffff past the last (`0x13e5d0`, read after the song table is built; never
  written by the game), from about 0x5f0 the network battle's (`0x19ef40`).
- **`playerdata set`** sends a credit's changes (`0x1919e8`): `card_id name password card_num option
  chara_num mode_num matching room_num puzzle_now puzzle_piece`, then `<music num sheet data score/>`
  per song played (`data` is the song's word in the record), `<expert course_num score_0..3/>`,
  `<netvs .../>`. HIRAKU merges them into the record (`pdata-E12-CARD`) and keeps the best score per
  chart (`pscore-E12-CARD`) and the plays per song (`pplays-E12-CARD`, a `<music>` one play), from
  which every record it answers gets its BEST list, the most played first (pop'n 13 and 14 the
  same). No set sends plays, so a player kept before HIRAKU counted them starts from one play for
  each chart with a score (a record of zeros showed song 0 alone in BEST). `HK_POPN_BEST=0` (the
  server's environment, read once) sends the record as before, the list's bytes as stored; the
  plays are still counted.
- **`playerdata score`** (`card_id music_num sheet_num`, asked before a song): `<E12 status="0"
  score="N"/>` (`0x192a00`).
- **`game active`** (`shop_name pref phase active card_use name`, at a credit's start and end):
  `<E12/>`. **`game get`** reads `phase message` and net battle's `play_enable local_matching_enable
  matching_sec room_num ojama_msec ojama_gauge cpu_level`.
- **`E12 rank get`:** the rankings in `<b>` pieces, as pop'n 10's `rank.get`, into a 0x1f30-byte
  table (`0x1974a8`, at `0x181c360`): pop'n 10's sizes, but the prefecture before the place, in the
  courses (0x0d, 0x0e) and in the shops (0x19, 0x1a). Then (at 0x1c5c) NINPOUCHO's shop board,
  "ポップン秘伝忍法帖": a count, then 20 entries of 0x24 bytes: 0x00 the shop's name, 0x19 the
  prefecture, 0x1a the place, 0x20 the shop's NINPOUCHO word (its 26 bits drawn as scrolls, all of
  them as 免許皆伝; `0x1a5778` copies the board). The attract mode shows the courses at phase 1 and
  on, the shop board at phase 3. HIRAKU ranks the shops by scrolls, then by the earlier date.
- **`E12 rank shop`** sends `item shop_name pref`: the shop's NINPOUCHO word (`0x197380`). Answer
  `<E12/>`; HIRAKU keeps the latest per shop (`E12-rank-shop`).
- **Not done yet:** `tmp`, `renew` (`playerdata conv`: below, "One card for all"); `cardreis.altercard`; a card left at the OK screen until
  the timer runs out stays on "カードをお取り下さい" (the card status's 0x40, card at the slot mouth,
  isn't played).

**pop'n music 13** (`E13`; checked in HIRAKU: a new card registered, a credit saved, the card read
back with its PIN, also with `-card0`; `oracle/scripts/popn13-eamuse-on.his`, `popn13-card-new.his`,
`popn13-card-again.his`). Its game program exists only in RAM (a second stage loads it at
0x1730000-0x1820000, data to about 0x1940000; the addresses below are there). The game-named calls as
pop'n 12's, keyed by a **ref id** from a new module, `cardmng`.
- **The services list needs `message`, `cardmng` and `cardreis`:** the library looks a call's URL up
  by its module's name in the services list (`0x17d94c0`) and fails the call at once, without
  sending it, when the name is missing (-10). Without `message` the start-up fails right after
  `services.get` with "センターサーバーと通信できません" (5-2007-0000: the status check `0x17e6798`
  sees `message.get` failed), and without `cardmng` a new card is given back after the PIN.
- **The card:** a new pop'n 13 card is `28 25 45 31` (type 0x13 of the header builder `0x180b498`;
  a used one `68 25 45 31`). Both CRCs are checked, as in pop'n 12. The game confirms the card by
  itself (no OK to press), then the name and the PIN twice, as in pop'n 12.
- **`cardmng`** (`0x17f66fc`...; answers parsed into the call's fields at `0x1497c8`...):

  | Call | Answer | When |
  |---|---|---|
  | `getnewid cardtype newflag` | `<cardmng status="0" cardid="16 digits" refid="..."/>` | a new card: its id (written on the card, as `numbering`'s number was) and its player's ref id |
  | `inquire cardtype cardid update` | `<cardmng status="0" refid="..." newflag="0\|1"/>` | a card read back |
  | `gettmpid cardtype oldid` | `<cardmng status="0" newid="..."/>` | an older card's player on a new id (not seen yet) |
  | `rebind cardtype newid` | `<cardmng status="0"/>` | (not seen yet) |

  `cardtype` is 0 for the magnetic card. HIRAKU keeps the cards in `cards` (cardid, refid) and gives
  ref ids `48524B` and 10 hex digits; `inquire` registers a card it doesn't know (newflag 1).
  `userid.ctou` gets the ref id as its `card`.
- **`playerdata`** as pop'n 12's, with `ref_id` in every call (`new` and `get` also send `card_id`);
  HIRAKU keys the player by it (`pdata-E13-REFID`, `pscore-E13-REFID`).
- **The record is compressed:** `new` and `get` answer `<E13 status="0" f_compress="1"><b>...</b></E13>`
  (`0x17f83c0`, `0x17f74d0`). With `f_compress` not 0 the game decompresses the `<b>` data
  (`0x1810240`): 4 bytes, the record's length (little-endian), then LZSS: a flag byte per 8 items, bit
  set = a literal byte, clear = a match of 2 bytes, `p0 | (p1 & 0xf0) << 4` a position in a 4 KiB
  window (starting at 0xfee, zero-filled) and `(p1 & 15) + 3` bytes. Uncompressed, the record (0xd6c
  bytes, about 4.6 KB in base64) makes the answer too big for the game's HTTP reader, and the call
  fails. With `f_compress` 0, `get` answers for an older card take a pop'n 12 record (0x708 bytes,
  `0x17e9dd8`), converted by the game (`conv`).
- **The record** (0xd6c bytes, at `0x166daa8`): 0x00 the name (Shift-JIS), 0x1c the password (four
  digits, a byte each), 0x20 the option and 0x22 the character (16-bit), from 0x28 a 32-bit word per
  song (the clear marks; `set`'s `data`, `0x1810e60`), 0xa4c the BEST folder's 20 most played
  songs as pop'n 12's (`0x17a0b48`; `pplays-E13-REFID`). The rest is not known yet.
- **`playerdata set`** (`ref_id name password card_num option chara_num mode_num music_num sheet_num
  category_num rare_ojama event_chara matching room_num`, then `<music num sheet data score/>` per
  song, `<netvs .../>`) and **`score`** (`ref_id music_num sheet_num s_challenge`) as pop'n 12's.
- **The network:** answers reach the game in pieces of at most 1460 bytes, as TCP over Ethernet
  delivers them; HIRAKU's virtual network hands them over that way (pop'n 13's reader fails on a
  2.5 KB answer handed over in one piece, `0x17ddb28`).
- **`E13 rank get`:** the rankings in `<b>` pieces into a 0x22a4-byte table (`0x17eaed8`, at
  `0x160fb20`; `f_compress` may be left out): the 15 courses as pop'n 12's, then two shop boards,
  POP'N LAND's (shown at phase 1, "ポップランド") and POP'N WORLD's (phase 2), each a count and 20
  entries of 0x28 bytes (`0x17eb010`): 0x00 the shop's name (24 bytes), 0x18 the place, 0x19 the
  prefecture, 0x1a the stage, 0x20 and 0x24 the area's words, low and high (the attractions built,
  drawn per bit, COMPLETE!! for all). pop'n 13's attract mode shows no course boards.
- **`E13 rank shop`** sends `stage item_hi item_lo shop_name pref` after a credit (`0x17ead80`): the
  area of the cabinet's phase. Answer `<E13/>`. HIRAKU puts it on that area's board, from the phase
  the shop's last `game active` sent (`E13-shop-phase`), and keeps the latest per shop and board.
- **Not done yet:** `tmp_set`, `tmp_ref`, `cardreis.altercard`, `gettmpid`, `rebind`
  (`playerdata conv`: below, "One card for all").

**pop'n music 14** (`F14`; checked in HIRAKU: a new e-AMUSEMENT PASS registered, a credit saved, the
card read back with its PIN; `oracle/scripts/popn14-eamuse-on.his`, `popn14-card-new.his`,
`popn14-card-again.his`). Its program is RAM-only too (0x1730000-0x1820000, as pop'n 13's). The
e-AMUSEMENT PASS replaces the magnetic card: an IC card that holds only its id, read by a slotted
reader with its own 10-key; the PIN is checked by the server.
- **The IC card reader** (Konami's slotted "ICCA", on the interface board's serial port at 19200
  baud; the driver is the game's own, `0x17f7f30`; HIRAKU's is `runtime/python/icca.cpp`):
  - The game sends `aa` and wants `aa` back; then packets `aa 00 HI LO 00 LEN payload SUM` (SUM: the
    8-bit sum of HI..payload), answered `aa 81 HI LO 00 LEN payload SUM` (the sum of all after the
    `aa`). Full duplex: no echo. **ACIO escaping:** after the `aa`, a byte `aa` or `ff` goes as `ff`
    and the byte inverted; the game undoes it, so an answer whose card id holds `ff` must be sent so,
    or it comes up short and the reads time out.
  - Commands: `00 03`, `01 00`, `01 30` (start-up, each answered with one byte 00); `01 34` the state;
    `01 35` the slot, payload `18 MODE` (11 open: take a card in; 12 eject; 00 close); `01 39` read
    the card; `01 10` the 10-key.
  - The state, 0x18 bytes: 0 the status (2 ready; the game requires 2 at start-up; 4 after a read
    with no card), 1 the sensors (0x10 front: a card at the slot; 0x20 rear: a card in), 2-9 the
    card's id. The game takes a card when it has seen both sensors on for more than 4 polls
    (`0x173bbd0`), reads it, and ejects it when the credit ends.
  - The 10-key answer is 4 bytes: 0, 0, then the keys held, bits 0-3 of the third byte blank 3 6 9,
    the fourth byte 0 1 4 7 00 2 5 8 (the game makes digit d its bit d, `0x17f93d8`).
  - Without the reader: "IC CARD R/W UNIT ERROR" 5-1508-000 at start-up; a reader that stops
    answering mid-game: 5-1500-000.
- **`facility.get`** at start-up, after `posevent`; without a `facility` service, 5-2009-0000. The
  answer is groups of text elements (`0x17d6860`): `<facility status="0" expire="600"><location><id/>
  <country/><region/><line/></location><portfw><globalip/><globalport/><privateport/></portfw>
  <public><name/><flag/></public></facility>`.
- **A card's life:** `cardmng.inquire cardtype="1" cardid="E004..."` (the card's id is the
  e-AMUSEMENT card number, as on later games and in spice2x). The answer needs all of `refid`,
  `binded`, `expired` and `newflag` (`0x17d51b0`). Then the PIN on the reader's 10-key (four equal
  digits are refused by the game) and `cardmng.authpass refid pass`: status 0, or **116 for a wrong
  PIN** (`0x17ac2c8`). A new player: `bindmodel refid newflag`, a choice between "はじめてあそぶ"
  and carrying data over from pop'n 13 ("カーニバルからデータを引きつぐ", `playerdata conv`), the
  name, then `F14 playerdata new ref_id card_id name ea_passwd`. HIRAKU keeps a card's PIN from its
  first `authpass` (or `getrefid cardtype cardid newflag passwd`, which answers a `refid`). Also
  seen in the program: `bindcard cardtype newid refid`, `playerdata expire`.
- **The record:** compressed as pop'n 13's (`f_compress="1"`, the same LZSS, `0x17fd3d8`). `get`
  answers 0xdb8 bytes (at `0x16506b8`); `new` is read as 0xd6c, and a pop'n 13 player's record
  (0xd6c, `conv`) too. 0x00 the name, 0x1c the option and 0x1e the character (16-bit), from 0x24 a
  32-bit word per song (`0x17fdfa0`), 0xb14 the BEST folder's 20 most played songs as pop'n
  12's (`0x1792298`, `pplays-F14-REFID`; a player carried over from pop'n 13 starts with none); no password.
- **`F14 game get`** also reads `net_event`, `ir_ranking` and `shop_event_ranking` (`0x17e9308`).
  `net_event` 1 means the internet ranking runs (`0x17fdc78`): the attract mode then shows the course
  boards, and courses' results and high scores go online; 2 means NET TAISEN runs instead (below,
  "NET TAISEN"). HIRAKU answers 2, or what the data folder's `net_event-F14` says.
- **`F14 rank get`:** 13 EXPERT courses of 0x1e4 bytes as pop'n 12's (the prefecture before the
  place), a 0x1894-byte table (`0x17db420`, at `0x15f28f8`), and no shop board.
- **`F14 rank exp`** sends `ref_id course_num chara_num option stage_score cool great good bad combo
  shop_name pref`: no name and no score. HIRAKU ranks the player by ref id, scores the course as the
  four stages' scores added up, and takes the name from the player's record (`pdata-F14-REF`).
- **`F14 rank shop`** sends `stage item robo shop_name pref` after a credit (the SHOP EVENT's story,
  its counter, FEVER ROBO's gauge): `<F14/>`; HIRAKU keeps the latest per shop.
- **Not done yet:** `expire`, `bindcard`, `cardreis.altercard` (`playerdata conv`: below, "One
  card for all").

**pop'n music 15 ADVENTURE** (`G15:J:A:A:2007091800`, a Windows PC: `popn15.exe` through hiraku-pc,
PLAN.md §30; checked in HIRAKU under Wine: a new player registered and a credit saved, the card
read back, a pop'n 14 player carried over, an expert course ranked, two cabinets in NET TAISEN). Addresses are `popn15.exe`'s. Its network library is
`libavs-win32` (ea3), which names every field it misses on its debug output (`W:psmap`, `apply:
cannot get url`).
- **Start-up:** services must also list `pcbevent` and a `keepalive` (router, center and server it
  pings); `facility.get` must give every field the library imports, with types (`<portfw><globalip
  __type="ip4">`, `<globalport __type="u16">`, `<public><flag __type="u8">`, `<share>...`), or
  5-2009. Then `pcbevent put`, `package list`, `G15 game_get`. hiraku-pc gives the game a network
  card of its own and answers its pings (runtime/pc/net.c).
- **The module** is the game's model, its methods `type_method` (a table at `0x568700`: builder and
  parser each): `game_get`, `game_active`, `playerdata_get/new/set/score/conv/expire`,
  `rank_exp-entry`, `rank_exp-get`. Every `<b>` answer has `f_compress="1"` (the LZSS of pop'n 13,
  `0x4b7a10`), required by the parser even for small data.
- **`G15 game_get`** (`0x49dcb0`, into `0xc4d3a8`): `phase` (0-2, the cabinet's own unless the
  server's is higher, `0x427130`), `net_event` (0-3, NET TAISEN), `ir_ranking` (`0x427110`: 1
  INTERNET RANKING, the expert courses' boards and the stage scores to beat; 2 the ADVENTURE map,
  "kojin_map", playerdata's `private`; 4 and 5 other ranking periods), `shop_event_ranking`,
  `message`, and NET TAISEN's `local_matching_enable matching_sec ojama_gauge_rate cpu_level`
  (10) `downlimit_win downlimit_class job_exp_rate cpu_higher_release job_sp_rate` (26), the rates
  in percent (below, "NET TAISEN"). HIRAKU answers `ir_ranking` 2 and `net_event` 1, or the data
  folder's `ir_ranking-G15`, `net_event-G15`, `phase-G15`.
- **A card's life** (the card flow `0x485e80`-`0x488d60`): `cardmng.inquire` (`binded`: the card
  has a pop'n 15 player) and `authpass`, `playerdata_expire`; a card with no player then gets
  `inquire model="F14:J:A:A"` and, if `binded` 1 and `expired` 0 there, `playerdata_get
  model="F14"`: pop'n 14's record (0xdb8). The game shows it ("このデータを引き継ぎますか?", the
  medals counted from both records' song words by the same index, `0x482d70`) and on YES sends
  `playerdata_conv ref_id card_id name`, whose answer is the new pop'n 15 record; else the name
  entry and `playerdata_new ref_id card_id name ea_passwd`. `bindmodel`, then `inquire update="1"`
  and `game_active`. Status 109 to a get: no player.
- **The record**, 0xb38 bytes (get, new and conv answers; decoded at `0x49e6c0`, loaded and
  bounded at `0x4819f0` into `0x238bc08`): 0x00 the name (Shift-JIS, 13), 0x1a the mode, 0x1b the
  buttons (-1 none), 0x1c the option (32 bits), 0x20 the character (0xffff none), 0x22 the last song
  chosen, 0x24 its chart, 0x25 its category (0xffff/0xff none), 0x27 `skin_flag`, 0x28 `skin_count`
  (7), 0x30 the 20 most played songs (a music select folder; 0xffff none), 0x58 a 16-bit word per
  song (763): pop'n 12's two-bit marks per chart in the low byte, played flags 0x100-0x4000;
  0x650 and 0x790 per expert course (20) its four stages' scores, the player's best and the scores
  to beat (`0x4266ce`); 0x8d0 a word per expert course (`expert_data`); 0x8f8 the ADVENTURE map
  (`count record_time record_count`, `mapinfo` 8, `event` 32 bytes at 0x924, `point` 0x944,
  `element` 0x946, `position` 0x947, as `0x476940` loads it); 0x948 the NET TAISEN credits played
  (not sent: the server counts them; the first ones explain more, `0x459e2f`); 0x94a-0xb37 NET
  TAISEN (as pop'n 14's fields, other places: below).
- **`G15 playerdata_set`** sends what the credit changed (`0x49ef10`, from the block `0x5dab20` the
  game fills from the record and the credit): `option chara_num mode_num music_num sheet_num
  category_num botton_num skin_flag skin_count expert_course_num expert_data`, a `<music music_num
  sheet_num data score/>` per song played (`data` the song's new word), `<private .../>` (the map)
  and `<netvs .../>`. HIRAKU writes each into the record where the loader reads it, keeps each
  chart's best score (`pscore-G15-REF`) and the plays per song (`pplays-G15-REF`, for 0x30).
- **`G15 playerdata_score`** `music_num sheet_num s_challenge`: `<G15 score/>`, the chart's best
  (shared with pop'n 12-14 as theirs are).
- **`G15 rank_exp-entry`** `ref_id course_num chara_num option stage_score cool great good bad combo
  shop_name pref`: `update entry rank hi_score hi_cool`, as pop'n 14's. **`rank_exp-get`** (no
  attributes): the boards, 22 courses of 0x1e4 bytes as pop'n 14's (`0x427e40`, 0x2998 bytes at
  `0xc4ead8`), no shop board, LZSS'd whole.

**pop'n music 16 PARTY♪, 17 THE MOVIE, 18 せんごく列伝** (`H16`, `I17`, `J39`, Windows PCs through
hiraku-pc, PLAN.md §30 PC-6; checked in HIRAKU under Wine). Addresses are the newest programs'
(16: 2008052700, 17: 2009022500, 18: 2010040500). Start-up as pop'n 15's; 17 and 18's libavs
sends binary XML (kbin) and wants it back (`runtime/eamuse/kbin.h`); `ea3_query` is in
`libavs-win32-ea3.dll` from 17 on.
- **The modules** are `game` (`get`, `active`) and `playerdata` (`get`, `new`, `set`, `expire`,
  `friend`, `conversion`; 16 and 17 also `score`, 17's a stub; a table of name, builder and
  parser: 16 `0x6af030`, 17 `0x659f48`, 18 `0x6a6858`). 16 and 17 pack `<b>` (`f_compress="1"`,
  pop'n 13's LZSS) and 17 crashes on `<b>` as text: it must be `__type="bin"`. 18's `<b>` is
  plain, with `<hiscore __type="bin">` beside it.
- **`game get`**: 16 as pop'n 15's NET TAISEN set (`netvs_phase`, `matching_sec`, `cpu_level`...)
  and phases; 17 `game_phase e_amuse_phase local_matching_enable matching_sec`; 18 also `ir_phase
  event_phase netvs_phase license_phase psp_phase psp_sale_month psp_sale_day boss_diff
  boss_battle_point`. HIRAKU's values are guesses, each the data folder's `NAME-GAME` if there is
  one. What each game takes (outside these, the phase counts as 0), from its accessors:

  | Game | Phase: range (HIRAKU's), what is known |
  |---|---|
  | 16 (`0xcf47ac`, `0x44531c`-`0x445490`) | `phase` 0-2 (the cabinet's), `netvs_phase` 0-7 (1; NET TAISEN from 1), `ir_phase` 0-3 (0), `private_phase` 0-3 (1), `normal_secret_phase` 0-5 (1), `all_hiscore_phase` 0-3 (1). Some are tested for one value (`private_phase` 1 and 2 each turn something on), so the highest isn't simply the most |
  | 17 | `game_phase` (2), `e_amuse_phase` 0-15 (14; NET TAISEN from 4; its tables run to 14) |
  | 18 (`0xfcb508`, `0x45f190`-`0x45f360`) | `game_phase` 0-2 (2; the higher of it and the cabinet's), `ir_phase` 0-13 (0; the INTERNET RANKING runs in 1-5 and 7-12), `event_phase` 0-6 (1; the event runs in 1-5), `netvs_phase` 0-13 (1; NET TAISEN from 1, something more in 3, 6, 8, 10, 12), `license_phase` 0-3 (1), `psp_phase` 0-6 (0) |
- **A card's life**: `cardmng inquire` (`binded`: the card has this game's player), `authpass`,
  `playerdata expire`; with none, `inquire model="<the game before>"` (16: G15, 17: H16, 18: I17)
  and `playerdata get model=...`: that game's record (16 reads pop'n 15's 0xb38 whole, 17 the first
  0x6b0 bytes of 16's packed, 18 the first 0x72c of 17's, unpacked: `0x45490a`), then
  `conversion ref_id card_id name` (the answer is this game's new player, as `get`'s) or the name
  entry and `new`. Status 109: no player.
- **The record** (16: 0x6784 bytes, 17: 0x74bc, 18: 0x1700) is copied to a global and bounded field
  by field (16: `0x447dc0` into `0xf313b8`, 17: `0x440f30` into `0x1228988`, 18: `0x460320` into
  `0x10fc930`), pop'n 15's layout grown: the name (13) and two more names, the mode and buttons
  (0x1a, 0x1b), the option (32 bits; 16: 0x1c, 17: 0x20, 18: 0x34), then the character (16 bits),
  the last song chosen (16), its chart and category; the 20 most played songs (16: 0x28, 17: 0x2c,
  18: 0x40; 0xffff none); a 16-bit word per song, clear marks low and played flags 0x800 << chart
  (16: 0x50, 839 songs; 17: 0x54, 907; 18: 0x68, 976); expert courses' stage scores and clears;
  NET TAISEN's fields. 16 and 17 keep each chart's best score in the record, 32 bits, chart-major
  (16: 0x8dc, 7 charts × 846; 17: 0xcd4, 7 × 950: `0x443c92`); 18 in `<hiscore>`, 17 bits per song
  and chart (index song × 7 + chart, least significant bit first: `0x456570`). 18's last 0x128
  bytes (0x15d8) are its story map (`private`), copied to `0x10af5a8`. The game does not change
  its copy during a credit: what it played comes back only through `set`.
- **`playerdata set`** (16 `0x435f30`, 17 `0x436180`, 18 `0x454bf0`, from a block the game fills
  through the credit: 17's `0x658800`, 18's `0x6a4f50`): `option chara_num music_num sheet_num
  category_num` (16 also `mode_num botton_num`, 17 and 18 `play_mode`), a `<music music_num
  sheet_num data score/>` per song played (`data` the song's new word; 17 adds `play_count`, 18
  `select_count`), `<private>`, `<netvs>`, 18's `<license>` and `<boss>`. A credit played without a
  card sends `set` with no `ref_id`. HIRAKU keeps the fields above in the record, each chart's best
  score (16, 17 in the record; 18 `pscore-J39-REF`, the `<hiscore>` bits), and the plays per song
  (`pplays-GAME-REF`, for the most played), `<netvs>` (NET TAISEN, below), and, where each
  game's loader reads them:

  | Field | Where (and what the game sends) |
  |---|---|
  | `play_mode` (17, 18) | the mode and how it went (17 `0x442bba`, 18 `0x461691`): the record's 0x1a keeps the mode, where the mode select starts (17 `0x49ad1e`, 18 `0x4c383f`). 17's modes 0-5 are `play_mode` 0-1, 2-3 and 11, 5, 6 (the expert courses), 7-10 and 13 (NET TAISEN), 4 and 12; 18's 0-4 are 0-1, 2-3 and 10, 5, 6-9 and 12 (NET TAISEN), 4 and 11 |
  | `last_play_flag` (17, 18) | 0x1c (17 bits 0-1, 18 bits 0-6), the record's own with the credit's bits |
  | `extra_ticket` (16, 17) | 16 0x26, 17 0x2a (at most 2; 17 `0x4716b0`) |
  | `expert_course_num expert_data` (16, 17) | the course's clear (0-4), 16-bit words: 16 11 courses from 0x83c, 17 19 from 0x990; the game sends the better of the record's and the credit's (17 `0x442a20`) |
  | `expert_random_course_num _clear _combo` (16, 17) | a random course by its level (4-42): how many times cleared and full-comboed (at most 99), bytes: 16 0x852 and 0x87d, 17 0x9b6 and 0x9e1 |
  | 16's `<private>` (PARTY) | `guest_count_0..4`: bytes 0x6564..0x6568 (the game sends the record's when more); `secret`: 32 bits at 0x656c (the record's OR'd in), `0x448ef0`. `zoom`, `seed`, the invite types and `ticket_point` are the credit's only |
  | 17's `<private>` | the record's 0xc00-0xcd4, which the game keeps at `0x1209aec` through the credit (`0x451d20`) and sends from (`0x452dc9`): `secret` 0xc00 (32 bits), `main_chara` 0xc04 (3 words), `sub_chara` 0xc0a (10), `latest_main_0..4` 0xc1e + 6k (3 each), `latest_sub_0..4` 0xc3c + 0x14k (10 each), `point` 0xcba, `ticket_point` 0xcbb (5 bytes), `target` 0xcc0, `latest_target` 0xcc1 (5 bytes) |
  | 18's `<private>` | its story map, the record's last 0x128 bytes (0x15d8), copied to `0x10af5a8`: two character lists newest first, which the server moves along as the game does (`0x473cb0`) |
  | 18's `<license license_num sub_license_num clear data1..4>` | 13 licenses of 11 parts, each a clear word and four data words (0x14 bytes; a license 0xdc), from 0x89c up to NET TAISEN's block; the game copies them to its table `0x105b244` (`0x470640`) and sends the parts the credit changed (`0x461862`) |
  | 18's `norma_point` | 0x3e (`0x4963c0`) |

  Not kept: `room_num`, `matching`, `medal_and_friend` (the credit's own counts, as pop'n 15's
  statistics), 18's `<boss boss_num win/>` (a NET TAISEN battle against the event's boss, with
  `game get boss_diff boss_battle_point`: a shop or server tally, not the player's).
- **16's `playerdata score`** `music_num sheet_num s_challenge`: `score nr_active_friend
  friend_score_N` (`0x435d70`): the card's best (below, "Shared scores").
- **The rankings** (module `ranking`): 16 and 17 send the expert courses' results as pop'n 15's
  `rank_exp`: `ranking entry ref_id course_num`, the four stages' scores (16 `stage_score
  "a,b,c,d"`, 17 `stage_score_1..4`), `cool great good bad combo pref` (16 also each stage's
  `chara_num` and `option`), answered `update entry rank hi_score hi_cool`; `ranking get` takes the
  boards, 11 of pop'n 15's 0x1e4 bytes (0x14cc, packed: `f_compress` and `<b>`; 16 `0x4374c0`, 17
  `0x437ad0`). No name is sent: the server's board takes the record's. 18 sends its INTERNET
  RANKING's results (`ranking entry ref_id ir_num sheet_num chara_num option score cool norma_1
  norma_2 pref`) and gets no boards. HIRAKU keeps a board per course (`H16-rank-exp`,
  `I17-rank-exp`) and per `ir_num` (`J39-rank-ir`). Not filled yet: the records' stage scores
  (16: 11 courses' own from 0x6ec and 10 best players' from 0x79c; 17: 19 from 0x7c0 and 10 from
  0x8f0), which courses they follow not being seen (pop'n 15 fills its own from the boards).

## One card for all (pop'n music 9–18)

Each pop'n carries a player over from the one before: it reads the older game's card, asks the
server for that player, offers to carry the name and clears over ("引き継ぎ"), and then wants a
card of its own (pop'n 14: an e-AMUSEMENT PASS and pop'n 13's transfer number). In HIRAKU one card
number (`-card0`, `card0.txt`, the launcher's Player 1 Card) is used in every game, and the player
follows it from game to game: 9 → 10 → 11 → 12 → 13 → 14, each step checked in HIRAKU with the
same number, and on to the PC games, 14 → 15 → 16 → 17 → 18 (their own sections below).

- **One server folder:** with the saves in their default places (the game window's,
  `~/.local/share/hiraku/<game>`, or a portable install's `user/data/<game>`), the pop'n games share
  one e-AMUSEMENT folder beside them, `eamuse/`. A game's own `eamuse/` from before is merged into
  it once and kept renamed (`eamuse.moved`). With `--nvram` elsewhere a game keeps its own folder,
  as before (and regress runs are unchanged).
  - **Each card keeps its own players in the merge.** pop'n 13 and 14 keep a player by the card's
    ref id, a count that began at 1 in each game's folder, so two folders' players have the same
    numbers without being the same players. A folder's ref ids are made the shared folder's before
    its files move (`runtime/eamuse/merge.h`): a card the shared folder knows keeps its ref id
    there, and the folder's files for that card take it; a card it doesn't know, whose ref id
    another card has there, gets a new one. The folder's player files (`pdata-F14-REF`,
    `pscore-F14-REF`) and its rankings' entries follow. The old folder keeps its own card list.
- **The older card:** a numbered card a game has never seen (no `cards/NUMBER.bin` in its save) is
  shown as the game before's card, as that game left it in its save (`popn9`'s for pop'n 10, ...).
  pop'n 10 rewrites it as its own. pop'n 11-13 read it, then give it back and ask for an unused
  card of their own: once the player has agreed (the game asked the server about the player and
  the old PIN was typed), the card given back is followed by a fresh one of this game with the
  same number, which the game then formats. Refused, the older card stays for another try. pop'n
  14's card is only its number.
- **What each game asks, and what the server answers:**

  | Game | Asks | Answer |
  |---|---|---|
  | 10 | `userdata.read card="NUMBER:C00"` | pop'n 9's `userdata`, as saved (the game converts it) |
  | 11 | `D11 renewc ask`, `userdata.read card="NUMBER:C20"` | pop'n 10's `userdata` |
  | 12 | `E12 playerdata get model="D11"` | pop'n 11's `userdata` `<b>` pieces (the game appends them, `0x191910`) |
  | 13 | `E13 playerdata get model="E12"` | pop'n 12's record, `f_compress="0"` (converted by the game, `0x17e9dd8`) |
  | 14 | `F14 playerdata get ref_id="POP'N ID" model="E13"` | pop'n 13's record, compressed |

  pop'n 14 asks by the transfer number the player typed; the core adds the card's number, and the
  server answers that card's pop'n 13 player whatever was typed (it issues no transfer numbers).
- **`playerdata conv`** follows the player's yes. The games convert the older record in memory
  and their credit's `set` sends only the songs played, so the server builds each new record as
  the game does (checked against the game's own result in RAM):
  - **12** (`conv name new_card_id old_card_id`): from pop'n 11's 0xa28 bytes, the 600 song words
    at 0x410 into the record's words from 0x3c, the song numbers alike, bits 4-5 and 6-7 swapped and
    the high byte dropped (`0x1a0a38`); the PIN from 0x9f3 (a digit a byte; the name follows at
    0x9f7); the name as sent.
  - **13** (`conv name ref_id old_card_id new_card_id`): pop'n 12's song words' low byte (the four
    charts' clear marks, two bits each, the same in both: `0x1812f98`, `0x1812c4c`) as pop'n 13's
    32-bit words from 0x28; pop'n 12's flags above it are left out. The PIN and the name.
  - **14** (`conv name ref_id card_id popn_id ea_passwd`): the game takes the answer's record as
    its own, byte for byte. pop'n 13's record as it is would put song n at pop'n 14's n+1 (14's song
    words start at 0x24, `0x17fdfa0`; 13's at 0x28) and 13's PIN where 14 keeps its option and
    character, though both games number their songs alike (below). So the answer is the record in
    pop'n 14's layout: the name, 13's option and character (0x20, 0x22) at 0x1c, 0x1e, and each
    song's word at 0x24 + 4n; the server keeps the same.
- **Clear marks and scores are shared** (below); each game keeps its own player otherwise: options
  and a name changed in one game stay there. Characters and options: pop'n 14 takes pop'n 13's,
  the others start from the game's defaults. ee'MALL tickets don't carry over (the games say so).

### Shared clear marks

- **One song numbering:** each game's song table (entries with pointers to a genre name and a
  comment) has the same song at the same index in all six games (pop'n 9 and 10: 325 and 390
  entries; 11: 450; 12: 595; 13: 649; 14: 700), the differences being spelling only (kana or
  kanji, "(PS)"-style tags) and "-" entries left where a song was taken out (9's 252 and 257;
  12-14's 244-246, 252, 254, 257, 260, 262-263, 328-329, 337-338, 392; 11-14's 428). An
  entry's words at 8 and 0xc are the song's ids, the same in 11, 12 and 13; pop'n 14 gave 18
  songs new ones (450-492; ten of them rated anew, so charted anew presumably) and rewrote the
  genres and comments of the songs from other games (13's "SURGE LINE" is 14's ギターポップ).
  The songs sent in play agree (pop'n 14's 393 is アンパンマン, on screen and in its table;
  pop'n 12's 542 ドラゴンボールＺ).
- **The marks:** two bits a chart, 1 a clear and 2-3 the better medals, in the low byte of a song's
  word: pop'n 12, 13, 14 in one order (bits 0-1, 2-3, 4-5, 6-7), pop'n 10 and 11 with the last
  two charts the other way round. pop'n 9 keeps a cleared bit a chart, byte 0x416 + song, bits 0-3
  in pop'n 12's order. Found from the games' own conversions, with patterned players:
  - pop'n 9 -> 10: 9's byte 0x416 + n bits 0-3 become 10's flags 0x100, 0x200, 0x800, 0x400 of
    word n (10's song words: 600 at 0x3fc); 9's bits 4-7 and its 0x8-0x404 (scores, presumably)
    aren't carried;
  - pop'n 10 -> 11: the low byte as it is (11's words: 600 at 0x410), 10's flags 0x100-0x800
    become marks of 1 at bits 0, 2, 4, 6; songs past 10's table (390) left out;
  - 11 -> 12, 12 -> 13, 13 -> 14: above.
- **The server** gives each game, when it reads its own player (pop'n 9-11 `userdata.read`, 12-14
  `playerdata get`), every chart's best mark over all the games the card has played (their saved
  players: `userdata-*`, `pdata-*`, pop'n 13's and 14's by the card's ref id), in that game's
  format, for the songs that game has; a game's own better mark and its other bits stay. The game
  then saves them with its own at the end of a credit (pop'n 9-11 save the whole player). Checked:
  marks put in pop'n 9, 10, 11 and 13 reached all six games (in RAM for 12-14), and pop'n 9, 10 and
  11 played a credit with them and saved them.
- **pop'n 15-18** keep a 16-bit word a song with the marks in its low byte as pop'n 12-14 (16 and
  18 set a chart's mark from the same table of values, 1-3 shifted by two bits a chart: 16
  `0x448cf5`, 18 `0x4613fa`), and number their songs as 14. Their song tables (in the program:
  15 `0x5084f0`, 0x28 bytes an entry, 763 songs; 16 `0x523ab8`, 0x28, 839; 17 `0x52d028`, 0x34,
  907; 18 `0x55adc0`, 0x48, 976, in each one's last program) have the same song at the same index,
  differing in spelling only, and flag a song taken out with 0x80000000 (15 had already taken out
  some songs 14 has, its entries' text left in place; 16-18 blank theirs). The server gives 15-18
  the card's marks in their `playerdata get` as it does 12-14. Checked: pop'n 18 holding pop'n 15's
  gold medal on song 0 in its copy of the player.
- **Not shared:** pop'n 13's and 14's other flags in a song's word (0x100-0x4000), and 15-18's.

### Shared scores

- **Where scores are:** pop'n 12-14 send each song played (`<music num sheet data score/>` in
  `playerdata set`) and ask a chart's best before playing it (`playerdata score music_num
  sheet_num`); the server keeps them (`pscore-GAME-PLAYER`). pop'n 9-11 keep no scores: their
  players (1.6-2.6 KB) hold the marks, and no call of theirs carries a song's score.
- **The sheet is the chart,** alike in the three (the same code: `0x1b3958`, `0x1810e60`,
  `0x17fdfa0`), and its levels' place in the song table: 0 Normal, 1 Hyper, 2 5 buttons,
  3 EX, 4-5 battle; 5 one mode's (the game's mode 2 with an option's 0x2000). Charts 0-3 are the
  marks' two-bit places. pop'n 13 and 14 play their own 5-button charts as 6 (marked by flag
  0x200 alone; 7 the same with 0x100), not pop'n 12's 2. Played: GRADIUS (418) on 5 buttons is
  313 notes in pop'n 12 (sheet 2) and 167 in both 13 and 14 (sheet 6); 9 buttons' Normal is
  sheet 0 (pop'n 12; pop'n 13 in NET TAISEN).
- **The server** answers `score` with the best of the card's pop'n 12-18 scores (pop'n 12 by card,
  the others by the card's ref id) for that song and sheet; another game's only for songs both
  have, and pop'n 14's (and 15-18's) own for the 18 songs 14 gave new ids. Checked: pop'n 12 asking
  GRADIUS's sheet 0 got pop'n 13's 77777.
- **pop'n 15-18** number their charts alike, seven a song (each one's song table keeps the
  levels by sheet at the same place: 15 `0x4759ef`, 18 `0x470f08`, the entry's level bytes in the
  same order). pop'n 15 asks a chart's best as 12-14 do (`playerdata_score`), and 16 too
  (`playerdata score`); 16-18 also take all of a player's bests in `playerdata get`: 16 and 17 in
  their records (32 bits a chart, chart-major: 16 at 0x8dc, 846 songs a chart; 17 at 0xcd4, 950),
  18 in `<hiscore>` (17 bits a chart, seven a song).
  The server puts the card's best from its other games into those, for that answer only: the
  record kept is the game's own. Many charts' levels changed from one game to the next (Konami
  re-rated them; the charts the same) and aren't taken as new charts. Checked: pop'n 18 holding
  pop'n 15's 88888 as song 0's Normal best.

## NET TAISEN (pop'n music 12–14)

Battles between cabinets, three players to a match (the battle's three score slots), CPUs in the
empty seats. pop'n 12, 13 and 14 carry
the same library (the strings `globby://`, `LobbyEntry()`, `>>NETVS MASTER/SLAVE/LOCALVS`); the
addresses here are pop'n 12's. In HIRAKU the mode is offered and played: alone, when nobody
comes, the game says so and starts the credit in CHALLENGE mode (`oracle/scripts/popn12-nettaisen.his`);
two HIRAKU cabinets on one LAN cable (`--lan-host`/`--lan-join`, `runtime/python/lancable.h`)
meet through the first one's lobby and battle, a CPU in the third seat
(`oracle/scripts/popn12-nettaisen-a.his`/`-b.his`, regress `popn12-nettaisen-a`/`-b`); cabinets on
different PCs meet online through `hiraku-eamuse`'s relay (below, "Online").

- **When the mode is offered** (`0x19a300`, the mode wheel's NET対戦 and the title's `ICON_NET`):
  the event phase 2 or later (NET TAISEN MODE RELEASE), a card in, and on the network all of:
  - `E12 game get` answered with `play_enable` 1 (`0x191160`, read into `0x2d4748`: `phase`,
    `message`, `renew_f`, `xmas_f`, `play_enable`, `local_matching_enable`, `matching_sec`,
    `room_num` (up to ten, comma-separated), `ojama_msec`, `ojama_gauge`, `cpu_level`);
  - the services list's `globby` item, a URL `globby://HOST:PORT/` (`0x199400`: a dotted address or
    a name for DNS);
  - **`portfw get`** (`privateip`) answered `<portfw globalip="A.B.C.D" port="N"/>`
    (`0x190520`): where the world reaches the cabinet's battle socket. The services list must name
    `portfw`, as any module a call uses (else the library fails the call at once, -10, `0x184ed0`).
    Status 122 or 123: the mode stays off.
  HIRAKU answers `play_enable` 1, `local_matching_enable` 1, `matching_sec` 30 (the setting
  `matching_sec`, 10-99, `hiraku-eamuse --set popn13 matching_sec 99`: below), the rooms (below), and
  leaves out the rest (the game's own: an ojama lasts 1000 ms at least, `0x126f38`); `globalip` is
  the board's own address, `port` 5700, the lobby at the server's host, UDP 5740 (HIRAKU's choice).
- **The credit:** NET対戦, an explainer (red skips), ROOM SELECT (the player's level rooms; a room
  is `1 << room_num[i]` in the lobby), then song select with `matching_sec` to find opponents
  ("受付中"), then the battle, or CHALLENGE mode if nobody came.
- **The countdowns** (pop'n 13, seen in HIRAKU; 14 read in code, 12 not looked at): the mode
  wheel, the 全国/店内 choice (about 20 s, then 全国) and ROOM SELECT (30 s, then the room under the
  cursor) count as in any credit, the game's own lengths. Song select and the NET menu around it
  (楽曲選択, オジャマカスタマイズ, 戦績, 決定) share one countdown of `matching_sec` seconds (13
  `0x17a6728`/`0x17a5c60` into the scene's timer, 14 `0x1796190`); it is also how long a cabinet
  looks for others (the lobby keeps its entry `matching_sec` × 3 + 5 s). A cabinet that joins
  another takes the other's `matching_sec` from its answer (13 `0x17efd60`, 14 `0x17dff1c`), so a
  match counts down together on its first cabinet's. Seen with 99: both cabinets showed TIME 98 and
  down in step, met, and the battle began when it ran out. The KONAMI ID page at the end counts 120 s
  (a constant). Every countdown stops in the test mode's EVENT MODE (the flag at `0x1669a8a`, read by
  the timer routine `0x18159b8`), but that mode also changes the card entry (`0x17bcdc4`): not a way
  to play NET TAISEN without a timer (not tried).
- **The lobby** (UDP, from the cabinet's port 3200, one answer awaited per datagram, three tries,
  `0x199860`): a 12-byte header, `lob0`, the length (big-endian, all of it), a CRC-16/X-25 of the
  whole datagram taken with the field at 0 (`0x1adfd0`), a sequence number, the kind, a 0. The
  answer repeats the sequence number and has kind 0 (else "Replay type mismatched", `0x199d98`).
  - **list** (kind 1, 0x10 bytes): the room mask. Answered with the cabinets in its rooms, 0x1c
    bytes each from offset 0xc: the room mask, the address, the port (big-endian), the cabinet's 16
    bytes (below), two zeros; a zero entry ends it (`0x19d380`; at most 0x1bf0 bytes). The cabinet
    itself in the list is skipped; one other there and the cabinet joins it (`SLAVE`).
  - **entry** (kind 0, 0x28 bytes, `0x199ed8`): the room mask, `globalip`, `port`, how many seconds
    to keep it (`matching_sec` × 3 + 5), 16 bytes of the cabinet's own (its address on the LAN
    first). After an entry the cabinet waits for others to call (`MASTER`).
  - **leave** (kind 2, 0x14 bytes): the address and port, when the time runs out.
- **Between cabinets** (`0x19a628`, `0x19a948`): UDP from port 30000 to the other's port 5700
  (`globalip`'s; on one LAN, the 16 bytes' address), a 3-byte tag, `0`, the length, a CRC as the
  lobby's, a byte that turns a 16-byte XOR key (`0x2ef8c0`) over the rest (`0x19ab20`). Six kinds,
  0x18 to 0x1cc bytes (`0x19adc8`); the game's log names the players, standby, the countdown,
  ojama and dialogs among them.
- **On one shop's LAN** (`LOCALVS`, `0x19fdc0`, `0x19f9e0`): after a new card's OK the cabinet
  broadcasts a 0x1c-byte datagram to port 5700 (its own address and netmask: board commands 7 and
  8); a cabinet that has heard one shows a screen of its own first (`0x1644c8`, not read yet)
  and, for a local battle, calls those directly, no lobby.
- **Two cabinets, as seen in HIRAKU** (`popn12-nettaisen-a`/`-b`): each hears the other's
  broadcast at its card's OK, and from then on they exchange datagrams port 30000 to 5700 a few
  times a second. In NET対戦, A (in song select first) finds the lobby empty, enters and waits; B
  lists, finds A and calls it (SLAVE). Both leave song select together; the opponents' screen
  (対戦者紹介) shows both players and a CPU, the song starts on both at the same frame, "通信中…"
  while the scores go round, and each RESULT has all three scores. Each cabinet shows the others'
  scores as they arrive, so they can differ a little between the screens (the CPU's 2885 and 2818
  at one moment).
- **Three and four cabinets, as seen in HIRAKU:** three meet as two do (B and C each list, find A
  and call it) and play with no CPU; the three RESULTs agree. A full match takes its master out of
  the lobby, so a fourth cabinet finds the lobby empty, enters it and waits for a match of its own:
  with nobody else, CHALLENGE mode.
- **Receive timeouts:** the battle's sockets set one (`setsockopt` level ffff, option 0x200,
  seconds and microseconds): the lobby's 1 s a try and 1 ms to empty its queue, another 50 ms. A
  recv waits for a datagram that long; answered at once instead, a lobby request from another
  cabinet (one frame away) went out again before its answer came.
- **pop'n 13 and 14** (checked in HIRAKU: one cabinet, and two on a LAN cable, regress
  `popn13-nettaisen-a`/`-b`, `popn14-nettaisen-a`/`-b`):
  - **When the mode is offered:** no event phase; `game get`'s `net_event` must be 2 (13's
    `0x17edd48`, 14's `0x17ddef8`), with the lobby's URL parsed and `game get` answered. `net_event`
    is the network event running, one at a time: 1 the INTERNET RANKING (every use asks for exactly
    1: the IR icon, the attract mode's course boards, course results online), 2 NET TAISEN. HIRAKU
    answers 2 unless the data folder's `net_event-E13` or `net_event-F14` holds another number.
  - **`game get`'s fields:** 13 (`0x17f8bf0`, read into `0x190bc70`): `phase extra_event net_event
    renew_f id_announce_f message local_matching_enable matching_sec room_num ojama_msec ojama_gauge
    cpu_level`. 14 (`0x17e9308`, at `0x19033a0`): `phase net_event ir_ranking shop_event_ranking
    message local_matching_enable matching_sec ojama_gauge_rate cpu_level` (up to ten)
    `downlimit_win downlimit_class job_exp_rate cpu_higher_release job_sp_rate` (up to 18).
  - **Where the cabinet is reached:** 13 asks `portfw get` as 12 does; 14 reads it from `facility
    get`'s `<portfw><globalip/><globalport/>`. The core puts the cabinet's own address there (on a
    LAN cable, 192.168.50.2 + its number; online, the relay's), whatever the server said.
  - **The credit:** 13: NET対戦 one left of ENJOY on the mode wheel ("リアルタイム3人対戦"), a
    six-page explainer, ROOM SELECT, song select while the lobby looks, the opponents (対戦者紹介),
    the battle, RESULT. 14: one left of ENJOY too, an eight-page explainer, ROOM SELECT, a shop
    explainer, JOB SELECT, song select, MATCHING (the opponents, their jobs), the battle, RESULT.
    Alone, both say nobody came and start CHALLENGE mode.
  - **全国対戦 or 店内対戦:** a pop'n 13 cabinet that has heard another's broadcast asks first,
    nationwide (the lobby; the orange banner) or in-shop (the LAN, no lobby; the blue one,
    "みんなでワイワイ!"); left to its timer it takes nationwide. The broadcast (pop'n 13 `0x17f3c80`,
    to 255.255.255.255 port 5700, at a card's OK) carries the board's own address; a cabinet that
    hears one keeps that address in its list of the shop's cabinets (`0x17ef7e8`, `0x17f3ee0`; its own
    broadcast empties the list first) and answers there; in-shop, the cabinet calls the
    cabinets of that list at those addresses (`LOCALVS`, `0x17f3778`). Seen in HIRAKU (two cabinets
    online on a room's server, 2026-12-07): both asked, both 店内対戦, matched without a lobby call,
    three stages with a CPU in the third seat; the song select there isn't held to the room's levels.
- **Online** (`runtime/eamuse/netrelay.h`): `hiraku-eamuse` keeps the lobby and a relay on TCP
  port 5740, the port its `globby` URL names. Each cabinet with `-url` pointing at it connects
  there at start (`hiraku-eamuse --relay-port N` puts the relay's TCP port elsewhere, and the cabinets
  are told with `-earelay N`; the `globby` URL still names 5740, the lobby's address inside the relay;
  so do the launcher's rooms when the host picks another port, docs/EAMUSE.md "Rooms"), and the relay gives it an address of its own, 10.57.0.N. The cabinet puts that
  address in its `portfw` answer (port 5700), as a shop router's address would be, so the other
  games send there. The game's datagrams go over the connection with the address and port the
  game used (the core gives the board that address as its own too, so what the games write into
  their datagrams, pop'n 12-14's in-shop calls, is reachable; before 2026-12-07 the board said
  192.168.50.2 on every cabinet online, and the in-shop battle never met):
  to the lobby's port at an address that isn't a cabinet's, the relay's lobby answers;
  to a cabinet's, the relay passes it on, from the sender's address; broadcasts go nowhere (with
  `--shop-lan`, to the other cabinets of the sender's key: the in-shop battles, pop'n 13's above and
  pop'n 15's below). The
  cabinets connect out, so no port forwarding is needed at the cabinets; only the server's 5740
  must be reachable. Not in lockstep: datagrams arrive when the network brings them, and the
  cabinets run free, as real ones did. Checked with two headless cabinets on one PC paced at real
  time ×4 (`HK_PY_PACE=4`): A waits in the lobby, B finds it and joins, a CPU takes the third
  seat, both RESULTs agree, stage 2 together. Against a server without the relay, the cabinet
  says so at start and NET TAISEN finds nobody.
- **After the credit:** `playerdata set` carries `<netvs music_num sheet_num caption fruit class
  class_skill badge get_ojama set_ojama rank stage_record member_name member_pref map_hi map_lo/>`
  (pop'n 13 and 14: their own fields). **The server puts them back into the player's record**, each
  where the game's own loader takes it from (it copies the record, then each field: pop'n 12
  `0x19ef40`, 13 `0x17f28d0`, 14 `0x17e29e8`; the set builders `0x191d28`, `0x17f7b04`, `0x17e84b4`
  send them in the same order), so the next credit's player has their class, badge, last battle and
  the rest. A list is that many values in a row; names are 13 bytes each, in the game's own text.

| game | field: record offset (× count, bytes each) |
|---|---|
| pop'n 12 (0x708) | map_hi 0x5f0 (4), map_lo 0x5f4 (4), stage_record 0x5fe (×3, 2), rank 0x604, member_name 0x60e (×3, 13), member_pref 0x683 (×3), class 0x68c, class_skill 0x68d, music_num 0x68e (2), sheet_num 0x690, set_ojama 0x691 (×3), get_ojama 0x694 (4), badge 0x698, caption 0x699, fruit 0x69a |
| pop'n 13 (0xd6c) | music_num 0xb4c (2), sheet_num 0xb4e, category_num 0xb4f, badge 0xb50, caption 0xb51, type 0xb52, class 0xb53, class_skill 0xb54, class_start 0xb55, record 0xb56, member_name 0xb6a (×3, 13), member_pref 0xbdf (×3), set_ojama 0xc01 (×3), get_ojama_hi 0xc04 (4), get_ojama_lo 0xc08 (4), trump_list 0xc4e (×52, 2), ojama_condition 0xcb6 (×48), ojama_cnt 0xce6 (×10) |
| pop'n 14 (0xdb8) | music_num 0xbdc (2), sheet_num 0xbde, category_num 0xbdf, badge 0xbe0, caption 0xbe1, job_num 0xbe2, class 0xbe3, class_skill 0xbe4, class_start 0xbe5, class_upgrade 0xbe6, record 0xbe7, member_name 0xbfb (×3, 13), member_pref 0xc70 (×3), ojama_condition 0xc79 (×51), job_var 0xd66 (2), job_exp 0xd68 (×9, 4), set_ojama 0xda5 (×3), get_ojama_hi 0xda8 (4), get_ojama_lo 0xdac (4), item_hi 0xdb0 (4), item_lo 0xdb4 (4) |

  pop'n 13 and 14 also send `reset`, which isn't in the record (the loaders don't read it back).

### pop'n music 15 (a PC game)

pop'n 15's NET TAISEN is the same design on Windows: `globbyc.dll` (the lobby) and `libcomm.dll`
(the cabinets' messages), both on `libsocket.dll`, a thin layer over Winsock (32 sockets by number,
four-byte addresses and a port, blocking or not with a timeout, no select). Checked in HIRAKU with
two cabinets (hiraku-pc, Wine) on one hiraku-eamuse: the second finds the first in the lobby, both
show MATCHING with each other and a CPU, and they battle.

- **The mode:** `G15 game_get net_event` 1-3 offers NET対戦 on the mode wheel with a card in
  (`0x448d23`); the number goes into the lobby entry. HIRAKU's server answers 1 (the data folder's
  `net_event-G15` to change it, 0 for none). Then ROOM SELECT, JOB SELECT, music select, and
  MATCHING.
- **The lobby** (globbyc): `globby://host:port/` from services, as pop'n 12-14; the same packets
  (`lob0`, the length, a CRC-16/X-25 with its own field 0, the sequence number, the kind), but an
  answer's header byte 11 counts its entries, which follow with no zero entry. Kinds: 0 register
  (an entry's body as pop'n 12's: rooms, address, port, seconds, the cabinet's own address and
  port), 1 read (a room mask: the entries), 2 erase (address, port), and 3 **participate**: the
  entry, answered with the others already in its rooms. With none, the game stays entered as the
  host for `matching_sec` seconds; with some, it asks one to join (`0x4a3440`). HIRAKU's lobby keeps
  pop'n 15's apart from pop'n 12-14's (port 5741, `Lobby::PC_PORT`).
- **The cabinets' messages** (libcomm, `CommInit("G15")`): UDP, from port 30000 to the other's 5700,
  each `"G15"`, a type, the length, a CRC, the sender's address and ports, a sequence number, the
  data: type 6 asks to join, 7 acknowledges, 5 the players' data, 4 every frame or so in the battle;
  type 1 a broadcast at start-up for cabinets of the same shop (port 2096). The game's own address
  is `avs_net_ctrl(0)` (the network card), its address for the world `ea3_query(8)` (facility's
  portfw `globalip`), and `matching_sec` must be more than 0 or a cabinet leaves the lobby at once.
- **店内対戦 (in-shop)**, as seen in HIRAKU with `hiraku-eamuse --shop-lan` (the launcher's rooms):
  each cabinet broadcasts type 1 to its network's broadcast address (10.57.255.255, port 2096) at
  start-up, and each that hears it answers type 7 to the sender; a cabinet that has heard another
  asks, on entering NET対戦, 全国対戦 (the lobby, as above) or 店内対戦. In-shop, no lobby call at
  all: the first cabinet at music select broadcasts type 2 (recruiting) every few seconds, the
  second answers it with type 6 (join) to the first's address, then 7 and 5 as a lobby match,
  MATCHING with a CPU in the third seat, and the battle. The relay passes a broadcast (255.255.255.255,
  or an address in 10.57 ending in .255; no cabinet is given one) to the other cabinets that came
  behind the same key: one shop a key (a machine's own key, hiraku-server's, a shop of its own;
  cabinets in clear one shop on a server without a key). Without `--shop-lan` broadcasts go nowhere.
- **game_get's battle settings:** `local_matching_enable`, `matching_sec` (seconds a cabinet waits
  in the lobby for others; 0 leaves at once), `ojama_gauge_rate` and `cpu_level` (×10, the CPUs'
  strength) in percent of the game's own, `downlimit_win` and `downlimit_class` (the wins that keep
  a class once reached, and how far below it a player may then fall: `0x48e5a2`, `0x48e633`), and
  `job_sp_rate` (×26, the 13 jobs' specials: the even ones each job's chance in percent at its top
  level, `0x42d0a0`, the game's own table `0x4ff058` lowering it at lower levels, 80-100 %; the odd
  ones amounts in percent, `0x42d200`, `0x48e7f1`). Konami's values went with its server. HIRAKU's
  follow what the game does with them and what players described of the mode
  ([pmdream's NET対戦 page](http://pmdream.net/popn/ac15/net.html): the specials fire "sometimes",
  the magician's ojama lasts longer, the warrior's shorter, the fighter's gauge fills faster; a
  player in a "降格のピンチ" who comes 3rd is demoted): `matching_sec` 120 (pop'n 19's, as
  bemaniutils records its server's answer), the rates 100, `downlimit_win` 0 and `downlimit_class`
  10 (no floor: players are demoted), and `job_sp_rate`
  `30,150,30,50,30,150,30,100,0,0,30,0,30,100,100,0,30,0,30,0,30,0,30,0,30,0` (chances 30 %; the
  magician ×1.5, the warrior ×0.5, the fighter ×1.5; the ninja's always on, as described). Each
  can be set in the data folder (`NAME-G15`, the attribute's text). `job_exp_rate`,
  `cpu_higher_release` and `shop_event_ranking` are read but never used.
- **In HIRAKU** (`runtime/pc/vsock.c`): libsocket's calls are served by the DLL over HIRAKU's relay
  (as for pop'n 12-14 online): one TCP connection, an address 10.57.x.y for the cabinet (given to
  the game as its card's and its portfw address); datagrams to the lobby go as they are, to another
  cabinet with a one-byte kind, and TCP connections as open/opened/data/closed messages (the
  library's `CommTcpHost`/`CommTcpClient`, which the game uses only in its developer test scenes
  "TCP HOST TEST"/"TCP CLIENT TEST", `0x420480`/`0x4206a0`: their scene factories, `0x41e7b0` and
  the next, are referred to nowhere in the program, so nothing a player does reaches them). `tests/pc/test_vsock.sh` checks all of it between two
  processes on one relay under Wine: the lobby, datagrams, a TCP connection both ways, a refused
  one, timeouts. Alone (no `-url`), hiraku-pc runs a
  relay and lobby of its own: the game waits `matching_sec` at CUSTOMIZE, says nobody came and
  starts the credit in CHALLENGE mode (checked).
- **After the credit:** `<netvs>` as pop'n 14's fields, the record's places from `0x4a4dc0`; and
  on `playerdata_set` itself `matching` (how many players the match had, `0x4a43b0`) and
  `room_num`, statistics the record doesn't keep. Checked: two cabinets' credits saved, each with
  the match's three members (the CPU's name too), class skill, job experience and record:

| game | field: record offset (× count, bytes each) |
|---|---|
| pop'n 15 (0xb38) | music_num 0x94a (2), sheet_num 0x94c, category_num 0x94d, badge 0x94e, caption 0x94f, job_num 0x950, class 0x951, class_skill 0x952, class_start 0x953, class_upgrade 0x954, record 0x955, member_name 0x969 (×3, 13), member_pref 0x9de (×3), ojama_condition 0x9e7 (×51), job_var 0xad6 (2), job_exp 0xad8 (×13, 4), set_ojama 0xb25 (×3), get_ojama_hi 0xb28 (4), get_ojama_lo 0xb2c (4), item_hi 0xb30 (4), item_lo 0xb34 (4) |
| pop'n 16 (0x6784) | the NET credits 0x6594 (2, the server's count; 0: the game starts the block with its defaults, `0x43c180`, and so does HIRAKU's server), music_num 0x6596 (2), sheet_num 0x6598, category_num 0x6599, badge 0x659a, title_select 0x659b, title_0..3 0x659c (×4, 4), job_num 0x65ac, class 0x65ad, class_skill 0x65ae, class_start 0x65af, class_upgrade 0x65b0, record 0x65b1, member_name 0x65c5 (×3, 13), member_pref 0x663a (×3), ojama_condition 0x6643 (×51), set_ojama 0x66ed (×3), job_var 0x6732 (2), job_exp 0x6734 (×9, 4), recommend 0x6771, get_ojama_hi 0x677c (4), get_ojama_lo 0x6780 (4) (as `0x43bf30` copies them to set's block) |
| pop'n 17 (0x74bc) | the NET credits 0xa40 (2, the server's count; 0: the game starts the block with its defaults, `0x43c7f0`, and so does HIRAKU's server), get_ojama_0/1 0xa0c, 0xa10 (4 each), get_item_0/1 0xa14, 0xa18, used_ojama_0/1 0xa1c, 0xa20, used_item_0/1 0xa24, 0xa28, get_title_0..3 0xa2c (×4, 4), exp 0xa3c (4), music_num 0xa42 (2), sheet_num 0xa94, category_num 0xa95, title_select 0xa96, room 0xa98, room_skill 0xa99, room_start 0xa9a, room_upgrade 0xa9b, record 0xa9c, member_name 0xab0 (×3, 13), member_pref 0xb25 (×3), ojama_condition 0xb47 (×51), set_ojama 0xbf1 (×3), recommend_ojama 0xbf4 (×3), set_item 0xbf7 (×2), parameter 0xbf9 (×4): pop'n 18's block 0x9bc lower, 0x9c0 after its titles (four won, not five), as its loader `0x4411c0` checks them and the battle's results fill set's block (`0x476c95`, from the NET state holding the block 0x7fc lower) |
| pop'n 18 (0x1700) | get_ojama_0/1 0x13c8, 0x13cc (4 each), get_item_0/1 0x13d0, 0x13d4, used_ojama_0/1 0x13d8, 0x13dc, used_item_0/1 0x13e0, 0x13e4, get_title_0..4 0x13e8 (×5, 4), exp 0x13fc (4), music_num 0x1402 (2), sheet_num 0x1454, category_num 0x1455, set_title 0x1456, room 0x1458 (0-9; set's room_num is it), room_skill 0x1459 (15 to start), room_start 0x145a, room_upgrade 0x145b, record 0x145c, member_name 0x1470 (×3, 13; the loader keeps three battles' worth, the game sends and reads back the first), member_pref 0x14e5 (×3), ojama_condition 0x1507 (×51), set_ojama 0x15b1 (×3), recommend_ojama 0x15b4 (×3), set_item 0x15b7 (×2), parameter 0x15b9 (×4), event_point 0x15bd (the battle's results fill set's block, `0x49f4d5`, from the NET state, which holds the record's block 0x1198 lower) |

### pop'n music 16, 17, 18 (PC games)

The same design again, built into the programs: libsocket's calls are static functions over
Winsock (imported by ordinal), libcomm and libkernel are exported by the program, the lobby client
is inside it. HIRAKU finds each libsocket call as the one function that calls its Winsock function
(setsockopt twice: SO_BROADCAST, SO_RCVTIMEO) and makes it jump to vsock.c's, so the relay serves
these games as it serves pop'n 15. The lobby dialect is pop'n 15's; each game has its own (services'
globby URL: 16 port 5742, 17 5743, 18 5744). The messages are tagged with the model (`"J39"`).
Checked under Wine: pop'n 18, two cabinets on one hiraku-eamuse match (MATCHING shows the other
player and a CPU), battle, save `<netvs>`, and the next battle starts from what was saved
(pop'n 18: experience 601 → 1202, skill 17 → 19; 17: 600 → 1200; 16: job experience 600 → 1200),
for each of 16, 17 and 18.

- **The mode:** 18 adds NET対戦 to its mode select (the fifth mode, `0x4c3817`) when online and
  `game get netvs_phase` ≥ 1 (0-13, more NET content at higher phases); 17 when online and
  `e_amuse_phase` ≥ 4 (`0x49adab`; its phases 0-15 open content by stages, HIRAKU answers 14);
  16 when `netvs_phase` ≥ 1 (0-2) and the card's entry went online (`0x491c41`). The mode
  select starts at the record's last mode (18: byte 0x1a).
- **A lone cabinet** waits at CUSTOMIZE, recruiting, for `matching_sec` (what follows not looked at yet).

### The rooms and the songs' levels (pop'n music 12–18)

A NET TAISEN player's class is a **room**, 0 to 9, and the room is the highest level NET TAISEN's
song select offers. Each game has a table of them (a function taking the room; above 9, 99):

| game | where the room comes from | the table (room 0 … 9) | the function |
|---|---|---|---|
| 12 | `room_num[class]` of `game get` (`0x199310`; the record's class `0x68c`) | 15 16 20 24 28 32 36 40 42 44 (room 0: 15; `0x34b588`, each room's lowest level of a pair) | `0x19edc8` |
| 13 | `room_num[class]` (`0x17ece50`; class `0xb53`) | 17 20 24 28 31 34 37 40 42 99 (`0x199be18`) | `0x17f2830`, `0x17f9cf0` |
| 14 | the class `0xbe3` | as 13's (`0x19a34a8`) | `0x17ffd50`, `0x17ea9d0` |
| 15 | the class `0x951` | as 13's (`0x5084c8`) | `0x463f60`, `0x475b90` |
| 16 | the class `0x65ad` | as 13's (`0x523a90`) | `0x4b1ba0`, `0x455b80` |
| 17 | the room `0xa98` | as 13's (`0x52d000`) | `0x4be120`, `0x451080` |
| 18 | the room `0x1458` | as 13's (`0x55abc8`) | `0x4e9c40`, `0x4717d0` |

(16–18 count levels to 50: room 8 stops at 42, room 9 opens every level.) The lobby entry's room
mask is `1 << room` too (12 and 13: `room_num[class]`; 15 `0x4a37d7`), so cabinets meet only
players of their own room. A second table (15 `0x508478`, 18 `0x55ab78`: ten ranges, 15's 0-19,
20-23 … 43-99) turns a level into a room: ROOM SELECT's lowest room from the player's cleared
charts (15 `0x45d520`: fewer than 10 plays, every room; else the average of the 7 highest cleared
levels, one room below it, and only the top room after a level 43 cleared).

- **ROOM SELECT** ("あなたの腕前に合った部屋を選んでください"): a NET TAISEN player's first credit
  chooses the room, the cursor on the bottom one (17; pop'n 12: 15), the top one a press of Up
  away (the list wraps). The choice sets the class and where it started (`class_start`; 12: the
  class and `class_skill` 5). It comes:
  - pop'n 12 while bit 2 of the record's `badge` byte (`0x698`) is clear and three words at
    `0x5f8` add to 0 (`0x151890`; ROOM SELECT `0x15e5f8`);
  - pop'n 13 while bit 3 of `0xb50` is clear (`0x1795ac8`); 14 while bit 4 of `0xbe0` is clear
    (`0x1788604`). Those bytes count the first three NET credits played, a bit each (13: bits
    3-5, `0x1785260`; 14: bits 4-6, `0x17769e8`); within them a record reset (戦績リセット) brings
    ROOM SELECT back (`0x1788710`: the class and where it started from it);
  - pop'n 15–18 while the record's NET TAISEN credits are 0 (15 `0x948`, `0x45f2ec`; 16 `0x6594`,
    `0x4ab7fa`; 17 `0xa40`, `0x4b7ece`; 18 `0x1400`, `0x4e2c0d`): the server counts them (the
    game never sends them), and the game then starts the player's block with its defaults (15
    `0x4a5020`, 16 `0x43c180`, 17 `0x43c7f0`, 18 `0x45b560`: room 0, the skill 15). Players' pages describe a room change within
    the first 5 credits (15–18; 13 and 14: 3), which these early credits' screens (15 `0x45f18a`:
    fewer than 5) go with; not looked at further.
- **Up and down:** `class_skill` (15: `0x952`; 17, 18 `room_skill`) is a meter. At 55 and more
  below the top room the next battle is a promotion match (昇格のチャンス: first place moves up a
  room), at 5 and less above room 0 a demotion match (降格のピンチ: third place moves down; 15
  `0x48a4e0`, `0x48a510`). Alone (pop'n 12–15) there is no battle, CHALLENGE mode instead, so
  a player alone never moves.
- **Before 2026-12-05 HIRAKU** answered pop'n 12 and 13's `room_num` with ten 0s, which held every
  player at room 0's level whatever the class (15 and 17), and never counted pop'n 18's NET
  credits, so 18 showed ROOM SELECT at every NET credit. Both are fixed whatever `net_room` says.
- **HIRAKU's setting `net_room`** (0–9, default 0; the data folder's `net_room-E12` …
  `net_room-J39`): the lowest room. pop'n 12 and 13: `room_num[c]` = the higher of c and it (0: each
  class its own room). pop'n 14–18: the record each answer carries (get, new, conversion; never
  the kept one) has the room raised to it when lower (and where it started), and a player who
  hasn't played NET TAISEN yet gets one NET credit counted (14: bit 4 of `0xbe0`, with the block
  as the game's record reset makes it, `0x17e2c28`: the flag alone, four jobs not opened, and JOB
  SELECT hangs; 15–18: the credits, with the game's own defaults in the block), so the first
  credit skips ROOM SELECT and plays in that room. (pop'n 14, seen in HIRAKU: the first NET credit then asks instead whether
  to change the room, "現在の部屋を変更しますか？", NO chosen when left alone; YES is its record
  reset and ROOM SELECT.) What the credit's `<netvs>` sends is kept as the game sent it. The ladder
  still runs above it: promotions move a player up; a demotion below it is undone at the next
  credit. Players below it meet in its room (more players in one room than the ladder gives), and
  a CPU filling a match is that room's (`cpu_level` has ten values, likely one a room: not
  checked). 0, the default, is the game's own ladder; a server's owner opts in a game at a time
  (`hiraku-eamuse --set popn15 net_room 7`: songs up to level 40; 9: every level).

## GuitarFreaks and DrumMania V (Konami Python 2)

DrumMania V (`E02:J:A:A:2005050201`) seen in HIRAKU's core (PLAN.md §23, PY-6), the same protocol
(the envelope, RC4, the plain calls) over the cabinet's own network adapter. The game's network
library, from the RAM of a running game (no symbols; the addresses are where it loads):

- **Before anything:** e-AMUSEMENT ON in test mode's NETWORK OPTIONS (hold Start and press Left or
  Right to change a value; saved on the hard disk; the game asks for a reboot). The cabinet's own
  address must not be 192.168.x.x: the library takes that as no router ("ルーターと通信できません",
  5-2000-0000; eamusement, `0x947a64`).
- **The library's start-up:** AVS services (`avs-services.c`): `download.eamuse...:42197` by name,
  else a UDP broadcast to port 42197, `SgetRQ` + the MAC + the two XORed, answered with 12 bytes
  (6 skipped, the server's IPv4 address, its port, big-endian); then `GET <MAC>\r\n` over TCP there,
  answered with a line, the length of what follows, and lines `name://a.b.c.d:port` (HIRAKU: none).
- **services get** must list `keepalive` and `ntp` besides the modules: `keepalive`'s URL gives the
  router, center and server the library pings (`?pa=&ia=&ga=&ma=&t1=&t2=`: ga/ma the router, pa/ia
  the center, the URL's host the server, t1/t2 the short and long intervals in seconds; the host an
  IPv4 address); `ntp://host/` its clock (SNTP).
- **Start-up calls:** pcbtracker alive, message get, posevent (income, sales, sale), shopinfo regist
  (`<shop name pref/>`), demodata get (`<favorite nr/><shoprank nr pref pnr/>`). `status="0"`
  answers do.
- **A card:** the cabinet's card unit (the 573 GuitarFreaks/DrumMania magnetic one) reads the card;
  a blank one gets a number (numbering assign, label `cardv1`, format `card16m10`, as pop'n 9's).
  - **cardutil check** `<card no= id=/>` per player: `<cardutil status="0"><card no state pass gdid
    skill/></cardutil>`; `no` must be there. `state` 0 unknown (the card can't be used), 1 not
    registered (the game registers it, keeping the `gdid` given), 2 registered (`pass` its 4 digits,
    `gdid` the player's 10 characters, `skill`), 3 expired (`0x1c483e4`).
  - **Registration:** the name (up to 8 of `A-Z 0-9 . - _ ^ [`; Left/Right and Start, END) and a
    4-digit password twice on the 10-key; **cardutil regist** `<card cardid gdid kingid name pass type
    update/>`, answered with `<cardutil status="0"/>` and nothing in it (a child element fails it:
    "登録に失敗しました", `0x94adbc`). The card is written (the name in it).
  - **The card again:** cardutil check, registered: the name from the card, the password on the
    10-key (checked by the game against `pass`).
  - **information get** and **gametop get** `<player gdid/>`. gametop's answer: `<player gdid styles
    pticket ticket>` (`0x94c990`), in it `musicdata` (base64: the game's own record of the player's
    songs, decoded into the player's 0xc30 bytes, `0x94c890`), `towerdata`, `kingdata`. HIRAKU
    answers the player without them so far.
- **After a credit:** **gameend regist** `<stage mode nr><stagedata no netid newmusic extra king
  clear/>..</stage><shoprank point/><player session king tower><playerdata card gdid styles perfect
  great good poor miss time point><stage seqmode flags score spoint skill combo perc bscore/>..
  </playerdata></player>`, the stages in the order of stagedata; posevent sale; userid ctou;
  **roulette regist** `<player gdid cmplst no exflg tiflg pticket ticket/>`. HIRAKU keeps each
  player's totals and each song and seqmode's best score, combo and percentage, and its plays
  (`gfdmv-GDID`); the players in `gfdmv-cards`.

## GuitarFreaks V2's later revisions and V3

GuitarFreaks V2 (`F03:J:A:A:2005112800`), DrumMania V3 (`F32:J:A:A:2006072600`) and GuitarFreaks V3
(`F33:J:A:A:2006072600`), seen in HIRAKU's core with e-AMUSEMENT ON. They share DrumMania V's
transport (above: the keepalive, `ntp`, the cabinet's address) but not its calls. **Answered so
far: the start-up, and V3's first card call. The players are not** (the list at the end).

- **facility get** (all three): the library imports nine fields, each of its type (the table at
  `0x1ae1e0` in DrumMania V3: `location/id`, `location/country`, `location/region`, `line/id`,
  `public/name` text; `portfw/globalip` ip4; `portfw/globalport`, `portfw/privateport` u16;
  `public/flag` u8, as `__type`); pop'n music 14's untyped form stops the start-up at 5-2009.
- **shopinfo regist.** GuitarFreaks V2 sends `<shop eashopcode hardwareid name oprtime playtime pref
  softwareid systemid/>` and reads a `<code cabid eashopcode facilitycode/>` back (`0xb0f3dc`;
  without it "データを取得できませんでした" four times, then attract). V3 sends the same as typed
  elements under `<shop>` and reads `<data><cabid __type="u32"/><locationid __type="str"/></data>`
  (`0x18d9cc0`).
- **demodata get.** GuitarFreaks V2: `<shop cabid eashopcode/>`; an answer with nothing in it
  does. V3: `<shop><locationid/></shop><hitchart_nr/><shopranking_nr/>` (40 each); an answer
  with nothing in it is refused once ("データを取得できませんでした") and the game goes on to
  attract with the e-AMUSEMENT logo. What its reader takes (`0x18da534`): `mode`, `hitchart`
  (`nr@`, `start`, `end`, `data`: `musicid`, `last1`), `shopranking`, `gitadoking` (`round`,
  `state`, `preli_start`, `preli_end`, `final_start`, `final_end`), `kakushi/music`, `free_music`,
  `bossdata/division`, `bossdata/border`, `charabattle` (`division`, `state`, `start`, `end`),
  `info/message`.
- **gameinfo get** (V3, twice as a credit starts): `<shop><locationid/><cabid/></shop>`; reads
  `mode`, `free_music`, `bossdata`, `battle_music_level`, `gitadoking`, `charabattle`,
  `shopranking`, `kakushi`. Answered with nothing in it; a credit without a card plays.
- **The card units.** GuitarFreaks V2: DrumMania V's magnetic units, two on the bus (nodes 1 and
  2, each asked its 10-key). V3: e-AMUSEMENT PASS readers, the reader of pop'n music 14 behind
  the bus's start-up (`runtime/python/acioicca.h`): the game checks them at start-up ("IC
  カードユニットのチェックが完了しました"; without them "IC カードユニットが見つかりません"), asks each
  its state, and takes a card with 01 31.
- **A card, GuitarFreaks V2:** a blank card gets `cardmng getnewid` (`cardtype="0" newflag="0"`),
  then **cardutil check** `<card refid/>`: the player by its ref id, not DrumMania V's card id and
  gdid. HIRAKU's answer (DrumMania V's) isn't what it reads: "このエントリーカードは使用できません".
  Its other calls: cardutil regist, gametop get (`musicdata` with a version), gameend regist
  (`playerdata card refid styles ...`), chanko get and regist (the battle event).
- **A card, V3:** `cardmng inquire` (`cardtype="1"`), answered as pop'n music's: a new card is
  confirmed and the game asks for its PIN on the reader's 10-key. The game never asks the 10-key
  with pop'n music 14's command (01 10): it reads the keys from the state, at a place not found
  yet, so the PIN can't be typed. After it: cardmng authpass, getrefid, bindmodel (the server has
  them), then the game's own calls as typed elements: cardutil check and regist (`refid`, `name`,
  `chara`, `uid`, `kind`, `skill`, `syogo`), information get, gametop get (the player: `bossdata`,
  `syogo_list`, `battledata`, `kingdata`, `charabattle`, `musicdata`, `coursedata`), gameend
  regist (`hitchart`, `modedata`, `playerinfo/...`, `playdata`, the battle's blocks), syogo regist,
  and lobby request (the session's and the battle's matching: `address/ip`, `requirement/kind`,
  `shop/cabid`, `soft/version`).

**What is left**, in the order a credit needs it: the 10-key's place in V3's reader state; each
game's cardutil check and regist answers; gametop get (the largest: the player's record, whose
blocks the game sizes itself); gameend regist's reader and what the server keeps of it;
GuitarFreaks V2's chanko calls and V3's syogo; then the lobby, which belongs to the session
between cabinets (PLAN.md §23). Each reader is in the game's `eamservice` module in RAM, with the
field names beside it, as DrumMania V's was read.

## beatmania IIDX 9th style (a PC game)

IIDX 9th style (`C02:J:A:H`, PLAN.md §33) talks e-AMUSE3 through its own network DLLs (sonet,
sosys, eam3lib): pop'n 9's envelope and common calls (services, pcbtracker, posevent, ntp,
numbering, userid ctou, userdata read/write, package), its magnetic cards pop'n 9's format.
Its own calls are one module, `C02`, with a method and a command line:
`<C02 method="music" command="reg 2003010000000077 1 908 12 5 7 0"/>` (sonet.dll prints each
request kind's fields in turn, numbers in decimal, names in EUC-JP). The answer:

- `<C02 status="SOK" method="musicreg" .../>`: **method** the method and the command's first word
  run together (sonet.dll `0x10004600` reads nothing of an answer without it: the game then shows
  a network error), **status** a word (SOK; ENOTFOUND, ENOCARDID, EPARAM, EDENIED... errors).
- Values as attributes of `<C02>`; lists as child elements (any name), each read into the game's
  array in turn without a bound: never more than the game asked for. Their parsers: sonet.dll's
  method tables (`0x100136a0` music, `0x100137c0` ranking, `0x10013920` weekly, `0x100135f8` grade;
  per command its name, its field count and a handler per element depth).

The calls, what the game does with the answers (bm2dx JAH), and HIRAKU's answers
(`runtime/eamuse/server_iidx.cpp`, files in the server's folder):

- **music reg** `CARD chart song pgreat great djlevel cleared` after each stage (`0x4364d0`): chart
  0-2 SP normal, hyper, another, 3-5 DP; the song's number (style × 100 + n, 908); the DJ level 0
  AAA to 7 F (`0x425800`: 8 − 9·EX/(2·notes), EX = 2·pgreat + great). Answer `mid`, `clid`,
  `bestScore` (1: a new best, the only part the game uses). HIRAKU keeps each card's best by song
  and chart (EX, the best DJ level, cleared ever, plays: `iidx9-scores`).
- **music getrank** `CARD 120` when a card is read: the player's marks for music select
  (`0x415e70`: per song, each chart's DJ level and a cleared bit). Answer the week's song (`mid`,
  `wid`) and a child per chart, `cl="chart"`, its text 4 hex digits a song: `song << 5 | DJ
  level << 2 | cleared << 1`. At most 1050 songs (the game's buffer, 0x189c bytes a player).
- **music getranking** `20`: the most played songs, a child each with `mid` (HIRAKU: by plays on
  this server).
- **weekly getmid**: the week's song `mid` and the week `wid`. **weekly entry** `CARD wid chart
  pgreat great NAME SHOP PREFECTURE opt` after playing the week's song: answer `bstscr`. getinfo,
  getme and getranker exist but the game doesn't ask. The week's song was Konami's choice: HIRAKU
  takes `iidx9-weekly-song` (a song number) or else one of the songs played on the server, another
  each week (none before any play).
- **ranking**: EXPERT mode's courses. The program's course table (`0x482dd0`, 0x7c bytes a
  course: its number, then five songs) holds 12 courses a class; STYLISH is class 0, course 0. The
  ALL JAPAN RANKING courses (PLATINUM, GOLD, SILVER, BRONZE: songs 1-5, 6-10, 11-15, 16-20 of
  `music getranking`, played from the 5th up) aren't these: a song missing there is the shop's own
  (LOCAL RANKING) song in its place (`0x40a84c`).
  - **getinfo**: the ranking `rid` and the six courses attract's internet ranking shows, `c0`-`c5`
    (0-11). HIRAKU: `iidx9-courses` (`rid c0 c1 c2 c3 c4 c5`) or ranking 1 with courses 0-5.
  - **getme** `CARD 120` when EXPERT is chosen: a child per course played, `clid`, `coid`, `gnum`,
    `pgnum`, `tcnt` (tries), `cflg`, read into the game's 120 places (`0x10005510`: clid × 12 +
    coid). Course select shows it as the player's 前回のスコア (FAILED / NO PLAY / the score).
    HIRAKU: the card's last try on each course, its tries, `cflg` 1 when it went through five
    stages.
  - **entry** after a course, when the player says はい to "今回のスコアを登録しますか？" on the
    PASSWORD FOR INTERNET RANKING screen (`0x436960`, `0x10004d50`): `CARD clid coid pgreat great
    NAME PIN opt SHOP n PREFECTURE stages [CARD2 NAME2]` (a course for two: both cards and names, the
    counts added up; empty names drop out of the line). The game then shows "今回のスコアが登録
    されました" and the password. Answer `rentry` (entries on the course), `bstscr` (the card's
    best EX), `bstranking` (its place), `topranker` (the top EX). HIRAKU keeps every entry but the
    PIN (`iidx9-ranking`).
  - **getranker** `RID CLID 20 COID`: the course's top 20, a card's best each: `pid` (the
    prefecture), `gnum`, `pgnum`, `opt`, `name`, `opname` (the shop), `name2`, `udate`
    (HIRAKU: the date, YYYYMMDD).
- **grade raised**: SOK.

## beatmania IIDX 10th style, RED, HAPPY SKY and DistorteD (PC games)

10th style (`D01`), RED (`E11`), HAPPY SKY (`ECO`) and DistorteD (`FDD`) carry their network library (libjnet) in
`bm2dx.exe`; services, posevent, pcbtracker and numbering are pop'n 9's. 10th style, RED and HAPPY SKY speak 9th
style's dialect, the module named after the model: `<E11 method="pc" command="get CARD 0"/>`, the
answer `<E11 status="SOK" method="pcget" .../>` (method the method and the command's first word).
libjnet's method tables (RED JAD 0x4ea288 shop, 0x4ea318 grade, 0x4ea368 weekly, 0x4ea3b8 ranking,
0x4ea528 music, 0x4ea698 pc): per command its name, its field count and its answer's handlers by
element depth. Attribute readers: 0x476230 a number, 0x476370 the status, 0x4765c0 a string
(EUC-JP to Shift-JIS), 0x476590 a float.

- **pc reg** `CARD NAME PIN x PREFECTURE y` (HAPPY SKY one field fewer) after NAME ENTRY: answer `id`,
  the IIDX ID (8 digits, shown as 1000-0001 at once).
- **pc get** `CARD 0` when a card is read: children `<pc id idstr name pass cpass spnum dpnum sach dach
  sflg gno pid/>`, `<grade>`, `<ex>`, `<skin>`, `<rlist>` (`<rival>`), `<ocrs>` (`<my>`, `<ord>`,
  `<rnd>`), `<weekly wid mid/>` (RED JAD 0x47a120, 0x47a4a0). sach and dach (the DJ points) are floats.
  A magnetic card asks no PIN on a returning player.
- **pc save** `ID x SP-POINTS DP-POINTS SP-PLAYS DP-PLAYS ...` at the credit's end.
- **pc common**, **pc getinfomsg**, **music crate**, **ranking getranker**, **shop sentinfo PREFECTURE
  NAME -1**: at start-up and in attract (HIRAKU: answered empty). `pc common`'s children: `<wschudule wid
  since till mid0...>`, `<ir beat>`, `<crs coid ...>`, `<mr>`/`<wr>` ranking lists.
- **music reg** `ID chart song pgreat great djlevel clear PREFECTURE SHOP` after a stage (by IIDX ID;
  BEGINNER sends none). **music getrank** `ID 0`: a child per chart, `cl="chart"`, its text 5 letters a
  song from "0123456789:;", a-z, A-Z (six bits each, the first highest): song << 19 | DJ level << 16 |
  clear << 13 | EX score (RED JAD 0x479720, 1200 at most). The clear as music select shows it: 0 NO
  PLAY, 2 EASY CLEAR, 5 FULL COMBO.
- **grade raised** `ID ... SHOP PREFECTURE` after a dan course.

HAPPY SKY's scores differ from RED's in two ways (ECO JAD, its music table at 0x4fdc18): **music reg**
names the song before the chart, `ID song chart pgreat great djlevel clear PREFECTURE`, with the
stage's ghost as the element's text (not kept); and **music getrank**'s answer is the later games'
shape (GOLD's, below): a child per version, `v="song / 100"`, its text 5 letters a chart: song in
the version << 23 | chart << 19 | EX << 6 | DJ level << 3 | clear (0x47dc30 reads `v`, 0x47dc60 the
text; 1200 entries at most). The order of the last two fields is taken from GOLD's, not yet seen on
HAPPY SKY's music select.

10th style the same, with these differences (JAE's tables from 0x4cc374): its calls are by card
number, not IIDX ID (`music reg CARD chart song pgreat great djlevel clear`, `music getrank CARD 120`);
`pc reg CARD NAME PIN x y z SP-POINTS DP-POINTS`; no `pc save` (pc has get, reg, takeover, inquiry,
ifinish, locaend; music getrank, reg, getranking, play). Its getrank letters pack the clear in two bits
and the EX score in 14: song << 19 | DJ level << 16 | clear << 14 | EX (JAE 0x46ac50); the clear is 0
none, 1 EASY CLEAR, 2 CLEAR, 3 FULL COMBO, which music reg sends as it is (JAE 0x434940: 3 when the
max combo is the notes' count, 1 when an easier option was on). userid ctou (KONAMI ID) is asked of a
returning card (112: none).

**The release's phase.** RED reads `pc common`'s `<ir beat>` (JAD 0x47a9bc, the `ir` element's
`beat`) and takes it at the title (0x40d920, kept 0 to 2 by 0x434c30); without e-AMUSEMENT the
title sets 1. Read in its program: the dan select lists up to the 8th dan at 0, the 9th and 10th
from 1 (0x42cbf0, 0x42d230; RED has no KAIDEN); four songs' ANOTHER charts are shut at 0
(0x434b20); the EXPERT courses named BEAT3 IR are made at 2 (0x430b60); not studied: other uses
(0x417630, 0x410c20 at 0, the attract mode's demo songs at 0x40d920, 0x41f710, 0x431b70,
0x431e30, 0x435ac0). HIRAKU answers the setting `beat` (`beat-E11`, 2 by default; RED's Unlocks
page, games/iidx11/unlocks.toml); before it was a setting the answer had no `ir`, which RED
took as -1, kept as 0. Seen on the test rig (a watch on its phase word, 0x15c3c10, through the
title): no `ir` wrote -1 then 0; beat 2 wrote 2, beat 0 wrote 0. Not seen: RED's dan select,
charts or courses at any phase.
HAPPY SKY parses a beat too, but its newest program (JAD) sets its phase to 1 in both branches of
its title (0x43f4d0, through 0x449f70): no setting. 10th style has no `beat` in its program (its
pc common reads `wschudule`); 9th style none.

DistorteD's libjnet sends each kind of call as a module of its own with attributes: `<pc method="get"
ver="1" rid="REFID"/>`, `<music method="crate" ver="1" cltype="0"/>`, `<shop method="sentinfo" lid
pid opname bnum bflg/>`; answers are named after the model, `<FDD status="0" method="pcget" ...>`
(status a number; method the module's and the call's names). The game adds its modules to its
library (`eam3lib.dll`'s xrpc) as one, `FDD`, which takes an answer by that name only: an answer
named `pc` is dropped and the call fails (a returning pass then plays as a guest). Its tables at JAG 0x5e2a68 (shop) ... 0x5e2c34 (pc); its tasks (JAG
0x4d24e0, a request builder each): 9 pc get (rid), 10 getname, 11 common, 12 lcommon, 13 pc reg (cid
rid name pid), 14 save (iidxid cltype achi pnum opt opt2 gno sflg0-2 sdhd ncomb mcomb mode), 15
takeover (from HAPPY SKY: name pid oiidxid_str cid rid), 16 ifinish, 17 locaend, 18 playstart (side),
19 playend (mode), 20 test. Its IC cards are cardmng's, as pop'n 13's: inquire (112 for a pass the
server doesn't know: the game asks its new PIN twice, then getrefid), authpass, bindmodel; facility at
start-up. `pc get`'s answer carries `name`, `pass` and `pid` itself (JAG 0x4ce7c0) and the record as a
`<pc>` child (0x4ce840), read element by element (none required), then grade, ex, skin, rlist, ocrs,
weekly. Scores as GOLD's (below): `music reg` after a STANDARD stage (iidxid clid mid pgnum gnum rid
cflg pid wid oppid opname opt opt2 pside sh: JAG 0x4d0c30), `music breg` after a BEGINNER one (mid
pgnum gnum rid cflg, no chart), `music getrank iidxid cltype` answered with GOLD's `<r v>` letters (JAG
0x4cd600); `pc save` at the credit's end (iidxid cltype achi pnum gno sflg0-2 sdhd ncomb mcomb mode opt).

## beatmania IIDX GOLD, DJ TROOPERS and EMPRESS (PC games, libavs)

GOLD (`GLD`) and DJ TROOPERS (`HDD`) keep DistorteD's modules (pc, music, grade, ranking, shop) and
its cards (cardmng), but send them through libavs's e-AMUSE3 as pop'n 15 does (`<pc method="get"
lid="HIRAKU" rid="REFID"/>`; services must list them and `pcbevent`, keepalive and facility as pop'n
15's). Each method's reply has a parser of the game's own (GOLD's method definitions at 0x5495f4:
builder, parser, name, the service `local`, the model; DJ TROOPERS' at 0x55c7xx: name, then three
routines, the parser last). A field or element a parser reads and doesn't find fails the call: the
network library's status -10 (`HK_PC_JNET_LOG`), retried three times, the pass then played as a guest.
The answer's own attributes are text, read with `strtol`. What each needs (GOLD; DJ TROOPERS the same
unless said):

- **pc get** (GOLD 0x495e70): `<pcdata id idstr name pid spnum dpnum sach dach sflg0 sflg1 sflg2 gno
  sdhd sp_opt dp_opt dp_opt2 mcomb ncomb mode pmode/>`, `<grade sgid dgid/>` (-1 none), `<ex/>`,
  `<skin/>`, `<rlist/>` (text lists, 8 characters an entry, empty for none), and in GOLD `<gold now_g
  all_g use_g/>`; optional: rival, rcourse, ocrs, my, ord, rnd, weekly (DJ TROOPERS also visitor,
  attack, team, tranker, mdata).
- **pc reg** (0x497b80): `id`, `id_str`. **pc getname**: `name idstr pid`. **pc takeover**: `id`.
  **pc lcommon**: `ls`. **pc common**: GOLD `<gshop vipg/>` (needed), optional ir, wschedule, ajr,
  wajr, cm, item. **pc visit** (DJ TROOPERS, after pc get): `anum snum pnum aflg sflg pflg`.
- **music reg/play/lplay**: `mid clid crate`. **grade raised**: `pnum`. **ranking entry**: `anum jun`.
  **shop getname**: `opname pid cls_opt hr mi`. save, playstart, playend, sentinfo, keepalive, breg:
  nothing read.
- **music reg** sends `iidxid mid clid pgnum gnum rid` (the DJ level, 0 AAA ... 7 F) `cflg` (the clear)
  and more; **music breg** (BEGINNER) `iidxid mid pgnum gnum rid cflg`. **music getrank** `iidxid
  cltype`: `<r v="VERSION">` elements (GOLD 0x4947a0; v the song's mid / 100), their text 5 letters a
  chart from "0123456789:;", a-z, A-Z (six bits each, the first highest): the song within the version
  << 23 | chart << 19 | EX << 6 | DJ level << 3 | clear (3 letters a song when v is -1). An r's text
  is read into 1024 bytes: 200 entries an element at most (a version in several). The clear is
  music reg's cflg as the game sends it: GOLD and DJ TROOPERS 0 NO PLAY, 1 FAILED, 2 ASSIST CLEAR
  ... 6 FULL COMBO; DistorteD 1 FAILED, 2 EASY CLEAR, 3 CLEAR, 4 HARD CLEAR, 5 FULL COMBO (checked
  on each game's music select; GOLD's and DJ TROOPERS' 3-5 not seen). DistorteD and GOLD show the DJ
  level sent; DJ TROOPERS works it out from the EX score.
- **pc save** at the credit's end: `iidxid cltype achi pnum opt opt2 gno sflg0-2 sdhd ncomb mcomb mode
  pmode lid` and GOLD's `now_g all_g use_g`. `achi` (the DJ points) and `pnum` (the plays) are the side's
  the credit was played on (cltype 0 SP, 1 DP): kept as `sach`/`spnum` or `dach`/`dpnum`, which pc
  get gives back.
- **grade raised** after a dan course: `iidxid gtype gid cflg achi` (EMPRESS adds `opname oppid
  pside`): SP 0 or DP 1; the course (SP: 0 7th kyu ... 7 1st dan ... 14 8th dan, 15 9th, 16 10th,
  17 KAIDEN; DP the same less 2, its list starting at 5th kyu); the stages cleared (a counter the
  game adds one to per stage); the percentage averaged over the course's stages. An SP course is
  four stages, a DP course three: after the answer the game itself takes cflg 4 (SP) or 3 (DP) as
  passed and raises its grade in memory (EMPRESS 0x457870, `0x432310` for the stage counts; the
  same in DistorteD 0x44c9c0, GOLD 0x44a730, DJ TROOPERS 0x451590, read in their code). Each
  grade's best is kept (`grT_G = STAGES,ACHI`); the highest passed is `sgid`/`dgid`, worked out from
  the kept bests too when pc get is answered (records kept before DP passes counted three stages).
  sgid/dgid only place the dan select's cursor. EMPRESS's pc get also lists the bests in `<grade>`:
  a `<g __type="u8" __count="4">GTYPE GID STAGES ACHI</g>` each (I00 0x4b2da7); the select marks a
  course passed or played from them (0x40e1a0). DistorteD, GOLD and DJ TROOPERS read such rows as
  text (3 letters a row, six bits each), not sent yet.
- **Which dan courses the select lists** doesn't follow the player's grade: it follows the
  release's phase, `pc common`'s `<ir beat>` (EMPRESS: parsed at 0x4b4790, taken at the title
  0x47c3f0 and kept 0 to 3 by 0x479ab0; the title screen's corner shows "BEAT #1"-"#3", 3 "BEAT
  FREE" (0x470fa0); DJ TROOPERS: 0x4a3833, taken at 0x46e9f0, kept 0 to 2 by 0x46b740, "BEAT #1"-"#3"
  (0x462910)). Without a beat in the answer the phase is 0; with the network off the title sets 0
  (as read: its flag, 0x475c90, isn't checked further). What each phase changes, read in each
  game's program (EMPRESS's routines; DJ TROOPERS has the same ones, its addresses in brackets):
  - the dan select: up to 8TH DAN at 0, the 9TH and 10TH DAN from 1, KAIDEN from 2 once the
    player's 10th dan is passed (0x430280, 0x42fdb0, 0x430a60 [0x42c7a0, 0x42c260, 0x42c900]);
  - the new songs' level-12 ANOTHER charts (songs from 1600 [1500] on) shut at 0 but for a few
    listed (0x479be0 [0x46b860]);
  - the EXPERT select's INTERNET RANKING courses: BEAT1's always, BEAT2's from 1, BEAT3's from 2
    (0x43a220 [0x437040]); the select opens on the phase's set (0x43eb20);
  - not studied, only seen to depend on it: the attract mode's demo songs (a list of five a phase,
    0x47bac0 [0x46ec30]), the attract mode's high-score pages (0x4404c0, 0x440ce0), the QUALIFIED
    screen (0x458070), the extra stages' rules (0x480760 at 0 only, 0x4809c0 and 0x480a30 below
    2, 0x480e80 at 2 only), and a song offered on the music select with keys held as it opens
    from 3 [from 2] (0x44bd60 [0x44a120]).
  HIRAKU's answer is the setting `beat` (`beat-I00`, `beat-HDD` in the data folder), each game's
  last phase by default (3 and 2, what HIRAKU always answered before it was a setting); the
  launcher's Unlocks page sets it (games/iidx16, iidx15/unlocks.toml, kind "setting"; their
  `applies` replaces the page's usual "counts from the next card read"), or `hiraku-eamuse --set
  iidx16 beat 1`. The game asks once, at start-up, so a change counts from its next start. Seen on
  the test rig: EMPRESS, a player with the 8th dan passed, beat 0 lists nothing above the 8th dan,
  beat 1 the 9th and 10th, beat 3 (no file: the default) the 9th and 10th and nothing above (the
  10th not passed); the title's corner reads BEAT #1, BEAT #2, BEAT FREE. DJ TROOPERS, nothing set:
  the title's corner reads BEAT #3, and its phase word (0x27db2d8) is written 2. Not seen: KAIDEN
  listed, the ANOTHER charts, the EXPERT courses, DJ TROOPERS' dan select. DistorteD's and GOLD's
  phase is a constant in their code (the routines their dan select asks: DistorteD 0x461f10 returns
  2, GOLD 0x462380 returns 3; GOLD reads a beat from the answer, but its dan select asks that
  constant): no setting.
- **ranking entry** after an EXPERT course: `iidxid coid clid pgnum gnum opt opt2 opname oppid clr
  cstage pside` (answer `anum jun`, the entries and the place); **ranking getranker** `coid clid`:
  `<ranker gnum pgnum name opname pid udate/>` elements, read in that order by each of DistorteD (JAG
  0x4ccf70), GOLD (0x4938a2), DJ TROOPERS (0x49e6e0) and EMPRESS (I00 0x4b0903). Each player's best
  is kept by course and chart and given back best first (not yet seen on a course's ranking screen).

EMPRESS (`I00`, its e-AMUSE3 in `libavs-win32-ea3.dll`; method definitions at 0x57decc...: three
routines a method, the parser last) the same, and: `pc reg` sends `did`; `pc get`'s pcdata adds
`lift_len`, and `jnum` (s64) and `bjnum` (18 s32) are needed; `skin` is optional but, if given, 12
u16 (an empty one fails the call); `ex` holds `e` children; music reg/play add `frate` and send no `rid`; getrank
(0x4b1a40) is another form: an `<m __type="s16" __count="8">` a song, `ROW MID C0 C1 C2 E0 E1 E2`
(ROW -1 the player's own, 0-4 a rival's; the NORMAL, HYPER and ANOTHER charts' clears, then their
EX scores; cltype 1 asks the DP charts), and `<best rno>` (20 u16), `<b>`, `<t>` (2 u16 each), not
needed. Its clears: 1 FAILED, 3 EASY CLEAR, 4 CLEAR (checked on music select); it works the DJ level
out itself. libavs logs a parser's
failure as "res: receiver returns failure" (`HK_PC_AVS_LOG`). A new pass is asked to accept terms
(a page of its own) before NAME ENTRY.

## A later PC beatmania IIDX (model LDJ)

Its library registers modules named after its version (games.cpp's `module_prefix` + pc, music,
shop, grade, lobby, streaming, gameSystem); services.get lists them, and the server answers them by
their suffix (server_ldj.cpp), never by the versioned name. Each method has a parser of the game's
own (a method table per module: the name, then three routines, the parser last); a field it reads
and doesn't find fails the call (its log: "receiver returns failure"). Typed nodes (`<x __type="s64"
__count="3">`) are read by type and count; attributes are text.

The answer's status is read too: the game turns it into a result its card flow branches on (0 fine,
other values other results). pc oldget answered 1 makes the game say "this card can't be used" and
play the credit as a guest; answered 0, the game asks pc getname.

A card's life:
- cardmng inquire: a card the server doesn't know is 112 (as for GOLD to EMPRESS): the game's card
  result then marks it a new pass (status 112 is the one that sets its "new pass" flags; a status 0
  with binded 0 makes it a registered pass with no player, which ends in "this card can't be used").
  It asks whether to register the pass (yes/no), then the new PIN twice and getrefid. A known card:
  binded 1 when it has this game's player. The PIN: authpass (a wrong one is 116). Its card library
  (avs2-ea3) reads inquire's refid, binded and expired (dataid, pcode, ecflag, useridflag, extidflag,
  quickec, lastupdate may be left out; newflag isn't read).
- A card the server knows with no player of this game (inquire status 0, binded 0; a card made on
  another game sharing the folder): the PIN (authpass), pc delete, cardmng bindmodel, pc oldget (0),
  pc getname. With an older PC IIDX game's player there (getname's name, idstr, pid), the game shows
  the terms (yes/no), then "DATA SUCCESSION" (START to go on), then NAME ENTRY's page "transferring
  data": the older player's DJ NAME and area, the older version's logo and this one's (the game's own
  pictures: the version just before it, whichever older game the player came from), and "Do you
  change DJ NAME and your area?" (yes is the default; the turntable chooses, a key decides). No:
  pc takeover rid cid did name oiidxid_str pid lid (the older player's name, IIDX ID as written and
  prefecture), whose answer's id the game shows as "your IIDX ID"; then "Entry Complete", pc get and
  the credit as that player. The server makes this game's player with the older one's IIDX ID (a new
  one if a player of this game has it already), its name and prefecture.
- pc reg rid name pid (after NAME ENTRY): `id` and `id_str` (the IIDX ID, 8 digits, and as written,
  "1000-0001"), both needed. pc takeover rid name oiidxid_str pid: `id`.
- pc getname rid: `name idstr pid`, all needed.
- pc get rid: `<pcdata>` with every one of its 75 attributes (the IIDX ID id/idstr, name, pid, the
  play counts spnum/dpnum, DJ points sach/dach, and the options pc save sends under the same names:
  sp_opt dp_opt dp_opt2 (u64), gpos, the s_/d_ pairs, s_hispeed/d_hispeed and s_notes/d_notes as
  floats), `<grade sgid dgid>` (attributes needed; its `<g>` list may be empty), `<rlist>` and
  `<rlist_sub>` (may be empty). Every other part may be left out: secret, leggendaria, qpro_secret,
  the lightning settings, skins, events, arena, activity... (when one is given, its children are
  needed: secret's flg1-flg5 s64 x3, qpro_secret's parts s64 x9...).
- pc visit: `anum snum pnum aflg sflg pflg`, all needed.
- pc save iidxid cltype ... at the credit's end: the options as root attributes, kept and given back by
  pc get under the same names (s_achi/d_achi are the DJ points, sach/dach; s_lift/d_lift are read back
  as s_liflen/d_liflen). The play options live in them: sp_opt/dp_opt/dp_opt2 are bit sets (the
  beginner panel's groove gauge assist is one of sp_opt's bits: 34360786945 with it, 1048577 without),
  s_hispeed/s_notes floats, s_gno/s_gtype the gauge, s_sdlen/s_sdtype SUDDEN+, s_lift the LIFT.
  Its children: those pc get reads in the same shape are given back as sent: lightning_setting (the
  lightning cabinet's headphone volume, sliders s32 x7, lights bool x10, concentration, keyboard...),
  notes_radar (one a style, radar_score s32 x6), language_setting; vskin_setting entry_bg_brightness
  is read back as vskin_customize_setting; deller (deller@: 400 after each credit seen so far; whether
  it is a total or a credit's gain isn't settled). Not kept yet: the skins (pskin_equip / vskin_equip
  skin_id skin_no, read back as pskin s32 x22 / vskin arrays), Qpro parts (qpro_equip, qprodata),
  music_memo / music_filter folders, achievements (pc get needs pack@ and rival_crush@ that save
  doesn't send), orbs and tickets (deltas: add_*/use_*), the logs (play_log, music_history,
  pay_money_data, coin_option: the cabinet's, not the player's). Nothing of the answer is read.
- music reg iidxid mid clid mlevel pgnum gnum mnum cflg dj_level opt opt2 ... after each stage of a
  card's credit, with <ghost> (bin, 64 bytes), <ghost_gauge> (bin, 768), <music_play_log> (the same
  numbers again, with play_style and note_id: the chart), <best_result> (the game's own idea of the
  best so far: best_clear best_score best_misscount, from getrank) and logs. Every part of the answer
  is optional (clear rates, the shop's and the weekly rankings, events' results).
  The server keeps the best per player, song and chart (iidx-LDJ-scores, a line a chart, as the older
  PC IIDX games: id mid cl, readers.cpp reads them): the best EX score (2 x pgnum + gnum) with its
  ghost, gauge ghost and options, the best clear (cflg: 0 NO PLAY, 1 FAILED, 2 ASSIST, 3 EASY,
  4 CLEAR, 5 HARD, 6 EX HARD, 7 FULL COMBO), the fewest misses, the best DJ level (0 AAA ... 7 F),
  plays and clears. The chart cl: 0-4 SP BEGINNER NORMAL HYPER ANOTHER LEGGENDARIA, 5-9 DP's, from
  music_play_log's play_style and note_id (clid when it isn't there: on the rig clid = note_id on SP;
  DP's clid not seen yet).
- music getrank iidxid cltype (0 SP, 1 DP), twice as a card is read: `<style type="cltype"/>` and an
  `<m __type="s32" __count="17">` a song: -1 (the player's own row; 0-5 a rival's), the music id,
  the five charts' clears, EX scores and miss counts (-1: none). The DJ level isn't sent: the game
  works it out from the EX score. <top>, <best>, arena_point and upday are left out.
- music appoint mid clid ctype iidxid ... (a ghost or target asked for a song): the player's best's
  ghost as `<mydata __type="bin" my_option my_option2>` (64 bytes) and `<my_gauge_data __type="bin">`
  (768); nothing when there is no best. Every part is optional (sdata, sdata_rotate: a rival's;
  shop_ranking, pre_my_data, top_qpro, ranking, tsujigiri_*: when given, each needs its fields).
- music crate (clear rates: <c mid> with 20 s32 each), play / lplay / nosave / breg (a guest's or a
  light credit's stage): status only, nothing kept (stand-ins).
- shop getclosingtime: `<exist __type="bool">` needed (0: none).
- grade raised iidxid gtype gid cstage achi opname location_id oppid pside is_ex is_mirror is_save
  <lightning_play_data> after a dan course (gtype 0 SP / 1 DP; gid the grade, 0 the lowest course,
  7th kyu; cstage the stages cleared, 4 passed; achi the achievement in %): pnum needed (the server
  answers the players who passed that grade here). The server keeps each player's best of each grade
  (the most stages, then achi). pc get's <grade sgid dgid> are the highest passed (-1 none), and a
  `<g __type="u8" __count="4">style grade stages achievement</g>` a grade played. The courses are the
  game's own: the class select shows them with no list from the server (systemInfo answered empty).
  The course's stages are sent as music reg too (is_grade="1"), kept as scores.

What the server keeps: the players as the older PC IIDX games' (a line a player in
iidx-LDJ-players, by the card's ref id, with the IIDX ID). A card with a player of an older PC IIDX
game (EMPRESS back to 10th style, the newest first) and none of this one is offered it: its name,
IIDX ID and prefecture carry over (the game asks nothing else of it). A new player's IIDX ID is the
next after every IIDX player's on the server, so an older player taken over later keeps its own.
The scores: a line a player, song and chart in iidx-LDJ-scores (music reg, above); scores don't carry
over from the older games (their song numbers and charts differ; the game doesn't ask).

Rivals. The game has no rival search of its own (no such method in its list): a player's
rivals are chosen in the launcher (Unlocks…, "Rivals": a player of this server's, then a tick box
for each other player in SP and in DP, up to six a style, as the game's list holds), or by
tools/unlock.py iidx33 rivals=ID:SP:DP. They are kept in iidx-LDJ-rivals, a line a player: id (the
IIDX ID), sp and dp (the rivals' IIDX IDs, comma-separated, in the game's order). The answers:
- pc get's <rlist>: a <rival> each, spdp 1 SP / 2 DP (the parser files a rival under DP when spdp is
  2, else under SP, six each: more are dropped), id, id_str, djname, pid, sg / dg (the rival's
  highest dan grade passed, -1 none), sa / da (DJ points), <is_robo __type="bool"> (needed). Its
  <qprodata> and <challenge> parts are optional: left out. <rlist_sub> (up to ten a style, another
  list the game reads in the same shape) stays empty: what fills it isn't known.
- music getrank: the game sends the rivals pc get gave back as iidxid0.. (is_robo0..), and the
  answer's <m> rows 0-5 are those rivals' scores, in the same 17 numbers as the player's own (-1).
- music appoint: a rival's ghost when the request's ctype is 100 and subtype the rival's IIDX ID
  (bemaniutils' target kinds; not yet seen asked on the rig): <sdata score pid name riidxid option
  option2> with the ghost (bin, 64) and <gauge_data> (bin, 768).
Seen on the rig: a player with another as SP rival: pc get's rlist read without error, getrank
asked with iidxid0 = the rival, and the music select's RIVAL category ("songs your rival played")
lists ALL RIVAL PLAY, RIVAL 1 (the rival's DJ NAME), RIVAL 1 SCORE LOSE and CLEAR LOSE, with the
two songs the rival had played (song count 2); the same in the next runs (restarts), and the
rival's scores compared: RIVAL 1 CLEAR LOSE holds 1 song (the one where the rival's CLEAR beats the
player's FAILED; on the other both FAILED), SCORE LOSE 2 (the rival's EX score higher on one, equal
on the other: the game counts a draw there). The launcher's Apply (Unlocks…, Rivals, a DP box
ticked) wrote the player's line (sp and dp) and the page read it back. Not seen: the rival's ghost
(music appoint ctype 100: the game didn't ask in these runs), a DP rival on the DP music select.

Unlocks. pc get's <secret> (flg1-flg5) and <leggendaria> (flg1, flg2), each flag an s64 x3,
are the player's own as the game sends them in pc save (kept and given back; the game sends them
only when they change). Two settings (files in the data folder, read at each call): unlock_songs-LDJ
and unlock_charts-LDJ, 0 by default (the game as it ships), 1 = every flag set for every player;
while one is on the save's flags of that kind are not kept, so turning it off gives each player's
own back. The launcher shows them on the game's Unlocks page (games/iidx33/unlocks.toml, kind
"setting": tools/unlock.py writes the file); hiraku-eamuse --set iidx-pc-later unlock_songs 1 on a
server elsewhere. Not offered: systemInfo's music_open / leggendaria_open lists (song numbers only
Konami's server had) and its event phases: systemInfo's psmap reads, each a `val` attribute
(required when its element is given), Event1Phase, ExtraBossEvent, isNewSongAnother12OpenFlg,
isKiwamiOpenFlg, WorldTourismOpenList, BPLBattleOpenPhase, VocaloidEvent, KrankAppendSeason,
the4thEvent and beat. Their meanings aren't known: the names are the game's, nothing was read of
the code that uses each value. Establishing one takes the routine that reads it back (the psmap
at 0x180ae0f40 fills a structure; each field's readers in the program), what it gates there, and a
rig run with the value set and not set on the screen it gates (a menu, a folder, an event's page);
isNewSongAnother12OpenFlg and beat look like the older games' release phase by their names, which
is not shown. None is answered (systemInfo's sections are all optional and left out).
Seen on the rig: the music select's version category, the newest version's folder: 34 songs with both
settings 0, 79 with both 1 (the same card, script and screen; pc get then carried the flags all set,
pc save sent none back). Not seen apart: what unlock_charts alone opens (a LEGGENDARIA chart on the
music select). A guest gets no pc get: the settings don't reach guests (the game's own locks then).

PASELI. The cabinet's own eacoin is on as it ships (prop/defaults/eacoin.xml and the
cabinet's dev/nvram/eacoin.xml: <enable>1</enable>, control_ref /opt/eacoin/enable); in coin play it
never calls eacoin because the server says nothing of PASELI. Setting paseli-LDJ (0 by default) 1:
pcbtracker alive's answer gets ecenable="1" eclimit="0" limit="0" time (bemaniutils' values) (avs2-ea3's pcbtracker
parser: time@ limit@ ecenable@ eclimit@), cardmng inquire's ecflag="1" for a known card; then
the card's PIN step sends eacoin checkin (cardtype cardid passwd ectype) and the library reads
sequence acstatus balance acid acname sessid (its log names each); consume (sessid sequence payment
service itemtype detail) is answered acstatus 0, autocharge 0, balance; getbalance acstatus and
balance; checkout, opcheckin, opcheckout status 0. The balance is always 99999 and every payment is
written to paseli-log-LDJ (a line each). Nothing on the cabinet needs changing. With it off the
answers are as before (pcbtracker status only, no ecflag, eacoin status only).
Seen on the rig with it on, no coin in: the entry screen with EXTRA PASELI: 0 at the bottom, the
mode select with PASELI: 99999 and a PREMIUM FREE card besides STANDARD (its price 1 credit or
100-130 yen), and, STANDARD chosen, "choose the payment": PASELI premium start 130 yen, PASELI
standard start 100 yen, or 0/1 CREDIT, and "cancel the entry".
The window opens with no row lit, and a key decides nothing until the turntable has moved: turned
one way (in a script, "P1 Turntable" set lower and lower) it lights Premium Start, the other way the
credit row, then cancel (seen on the rig 2026-12-07: the earlier runs only ever turned it the second
way). Premium Start taken with a key: "PASELI used 130", eacoin consume detail=/eacoin/sp_start_1p
payment=130 in paseli-log-LDJ, then the DJ VIP PASS screen (don't use, GOLD 30, PLATINUM 40; BLACK
only for a player with 100 V-discs or more). Left alone, the window times out and the entry is
cancelled (eacoin checkout and pc logout). PREMIUM FREE asks for its time (6, 8 or 10 minutes),
then shows a window with its PASELI row only.

V-discs and the BLACK pass (test settings, 2026-12-07). `vdiscs-LDJ` (0 by default: pc get as
before, no `<orb_data>`, and pc save's orb_data not kept): N gives every player N V-discs in pc
get's `<orb_data rest_orb present_orb="0"/>`, then the count the player's last pc save sent
(rest_orb: the game's own count after the play, the ones earned added; kept in iidx-LDJ-players as
orb.rest with the N it began from, orb.from); a new N starts every player at N again. Each save
with orb_data writes a line to the server's log (with the setting at 0 too, nothing kept then):
`e-AMUSEMENT: LDJ pc save: IIDX ID ...: V-discs 250 -> 150 (earned 0 + 0), DJ VIP PASS used: 1`
(use_vip_pass is a bool child of orb_data). With 100 or more the game offers the BLACK pass itself.
`vip_pass_black-LDJ` (0 by default): 1 answers pc common with `<vip_pass_black/>`, 0 leaves pc
common as before. The flag turns on the game's own V-disc accounting: seen on the rig (2026-12-07,
a BLACK pass used, three stages failed): with it, rest_orb 250 -> 150 (the pass's 100 taken off by
the game, never below 0); without it, 250 -> 250 (nothing taken off, nothing earned). Transcript:
tests/eamuse/transcripts/iidx-pc-later-vdiscs.txt.

Not known yet: a card the server knows with no IIDX player at all
(oldget 0, getname with an empty name): meant to lead to NAME ENTRY and pc reg, not seen through
(an early run, its screens black, showed "this card can't be used"; that message also flashes on
player 2's side as any card is read, so it may not belong to this path). The clear rates (crate's 20
numbers a song), DP's clid in music reg, and whether music appoint's answer is taken (the game
didn't ask for it in the runs, the ghost target left at its default). Whether a dan course's stages
should count as scores (they are kept now).

Seen through on the rig (2026-11-29): a card with an older PC IIDX game's player, carried over as
above (answering no to the change: the yes path, NAME ENTRY with the name to change, not tried); a
song played by a card kept by music reg and shown on the next start's music select (the chart's
clear lamp in the song list; with the cursor on it, the panel's score, miss count, clear and DJ
level; played again, the result screen's best score column against this play); an option changed on
the music select's option panel (the beginner panel's groove gauge assist) saved and shown changed on
the next start; the mode played last (pc save's mode: 3 the dan mode) is where the next start's mode
select begins; a dan course (7th kyu) failed, its grade raised kept and the class select showing it
on the next start (failed, 5 %, where it had said not tried, 0 %). A new pass: inquire 112, the terms (はい with the turntable
turned down, a key to decide), a new PIN twice (four digits not all the same; the pad's digit order
changes between the two), getrefid, a page about the card number, NAME ENTRY (turntable to choose a
letter, a key to enter it; END to finish, or the timer), the area (prefecture), then pc reg and
pc get: no delete, bindmodel, oldget or getname for a new pass. A credit then plays as that player:
music reg after the stage, pc visit and pc save at the credit's end. The same card in a later run:
inquire binded 1, the PIN once, pc get (the profile page shows the DJ NAME, IIDX ID, area and the
plays), music getrank twice, the credit. A new player starts in STANDARD with two credits.

## ee'MALL (the station and the pop'n games' songs)

Konami's ee'MALL 1st Avenue station (`C33:J:A:E`, game id `eemall`, hiraku-pc) speaks pop'n 9's
e-AMUSE3 (`runtime/eamuse/server_eemall.cpp`). It sold songs for the pop'n games with points; a
song bought opened in the games through `eemall.get`.

**Item numbers are per game family** (each game's `eemall.get` parser): pop'n 10 turns item N into
its music N + 389 (its own ee'MALL songs, downloaded onto the disk in the arcade: lost); pop'n 11,
12 and 13 into music N + 449. pop'n 12 and 13 hold 87 such songs on their disks (items 1-87): a
song is in the music select's ee'MALL folder (CHALLENGE mode) only when the card's list holds it,
and the game asks only for a card with a KONAMI ID (`userid.ctou` 0). pop'n 14 never asks: its 47
ee'MALL songs open by its event phase. pop'n 9 never asks (`eemall.i_get`, above).

**Locked until bought** (the station's setting `station`, file `station-C33`): 1 on, 0 off, -1 (the
default) on once a station has booted against this server (`eemall-station`) or the shop's
catalogue is in the data folder (`eemall-shop`, below). On:
- `eemall.get` answers the songs the card bought for the asking game's family (`model=` when the
  call has one: pop'n 12 carrying a pop'n 11 card over asks for `D11`; else pop'n 10 its own, 11-13
  pop'n 11's), `now_point` the card's points as the station last wrote them, `add_point` the
  points its credits earned since. The owner's `eemall-CARD` lists open nothing.
- a credit played with a card on pop'n 9-14 (pop'n 9-11's `userdata.write`, 12-14's `playerdata
  set`) earns `credit_points` (default 100) points, kept in the card's `player-C33-CARD` (`pending`);
  the station's `personaldata.playnum` for that card hands them over once.
- the station's `i_set` (its whole inventory, sent with every `personaldata.write`) is the card's
  songs: `eemall-owned-CARD`, a line a song (`family`, `num`, the station's `station` number). A
  song sold back or thrown away at the station is gone from the games too.
Off: as before, the owner's `eemall-CARD` lists (pop'n 9's items the station keeps are added to them).
`userid.ctou` also finds a card named by its player's ref id (pop'n 13 sends that).

**Songs open without buying** (the station's setting `songs_open`, file `songs_open-C33`): 1 gives
pop'n 12's and 13's `eemall.get` items 1-87, every ee'MALL song their disks hold, with station mode
or without; `now_point` and `add_point` as station mode gives them (0 and 0 without it). Nothing
else changes: the station's points, purchases and shop, pop'n 10's answer, `userid.ctou` (the
games still ask only for a card with a KONAMI ID). 0 (the default): as above.
`tests/eamuse/transcripts/eemall-songs-open.txt` holds both values, with a station and without.

**The station's status** (`hiraku-eamuse --data DIR --eemall-status [CARD] [--root HIRAKU]`, and
hiraku-server's `GET /api/v1/cards/CARD/eemall`, `runtime/eamuse/eemall.h`): one JSON object read
from the data folder, with no server running and nothing written; the card's number is never in it.
- `station_mode` (bool) and `station_mode_why`: `setting` (station 1), `off_by_setting` (station 0),
  `station_booted` (`eemall-station`), `shop` (the shop's folder alone), `none`; `station_booted`;
  `songs_open` (bool).
- `installed`: with `--root`, `{eemall, popn12, popn13}` from that folder's `dumps/ID/machine.txt`
  (pop'n 12 and 13 only when it names their disk, `hdd=`, as the catalogue needs); else null.
- `shop`: `made` (`eemall-shop/sum/file.xml` there), `served` (made and station mode on), `songs`,
  `games` (the games its songs come from), `price`, `made_at` (UTC, `YYYY-MM-DDTHH:MM:SSZ`) and
  `summary`: `shop.txt` (the tool's own summary) or `catalogue.txt` (a shop made before it: counted,
  its file's time); `why_none` when not made: `no_station` or `no_popn12_13` (with `--root`),
  `no_songs_read` or `failed` (the tool's last run, `eemall-shop.tried`, its words in `detail`),
  `not_made`.
- `settings`: the station's settings as the answers read them (`station`, `songs_open`,
  `credit_points`, `song_price`, `restaurant_gift`, `restaurant_specials`).
- `card` (with CARD; `{valid: false}` for a word that isn't a card number, which the command
  refuses): `known` (a game or the station has it), `konami_id`, `visited` (the station has read
  it), `points` (as the station last wrote them), `points_waiting` (from pop'n credits, handed over
  at the next visit), `tickets`, `last_visit` and `kept_until` (60 days after it), `bought` (by
  family: `D11` read by pop'n 11-13, `C20` by pop'n 10), `owner_list` (the owner's `eemall-CARD`
  list), `songs` (what `eemall.get` gives `popn10`, `popn12`, `popn13` now: 87 with songs_open),
  `owned` (`family`, `item`, `station`, `title` from the shop's `catalogue.txt`, null without).

**The shop.** The station downloads its catalogue from a shop server in the arcade
(`shopinf.getsservip`, then plain `GET`s). HIRAKU's server is that shop server: it serves the data
folder's `eemall-shop/`, which `tools/eemall_catalogue.py` writes from the player's own games (the
installed pop'n 12 and 13: their ee'MALL songs' titles; never kept in the repo), and only when a
station is installed (`dumps/eemall`). Without that folder the station is told there is no
catalogue and keeps RECORDS, GOODS and POLICE BOX shut, as before. What the station reads (SSRNet.dll,
eemall.exe of revision JAE):
- three lists, plain XML: `/sum/file.xml` names `/file.xml`, which names `/C33/file.xml`, which
  names the station's files: `<datasync><list url path size sum/>...</datasync>`; the station GETs
  `"/" + path`, and checks `size` and `sum` (the MD5 of the file as served, lower-case hex). The
  answer needs a `Content-Length` and its header's end as CR LF.
- `C33/date.dat` (the data's version, 19 characters), `C33/records/sound.xml` (the songs:
  `<eamuse-download><sound target title artist genre point bpm_start level_ee level_eh num url
  vol_bt vol_ele vol_2mix anime/>...`, Shift-JIS; `point` the price, a song with 0 isn't listed;
  `num` the station's number, 1-65535), each record's five files `C33/records/URL.001`-`.005` (`url`
  four characters: the DJ mini-game's backing track, key sounds, their index and chart; `.005` the
  RECORDS preview), and `C33/mychara/mychara.xml` (GOODS: characters, goods, clothes).
  All but the lists are in the station's own cipher: `%eNc`, the plain length (32-bit
  little-endian), then 8-byte blocks of a two-round block cipher in CBC mode (zero IV), whose
  constants the tool reads from the player's SSRNet.dll.
- The preview (`.005`) is streamed by the station itself (DXAudio.dll) once RECORDS' cursor rests
  half a second on a record: the cipher, then PlayStation SPU ADPCM, stereo at 44.1 kHz, the left
  and right channels' 16-byte blocks taking turns (a WAV is refused: silence). That is the format
  of pop'n music 12's and 13's own music-select previews (10 s; each song slot's "pre" part), so the
  tool takes each song's from the player's disk (a song's slot = its song table entry's number + 8;
  the slots' scrambling differs between 12 and 13) and gives a short silence where it finds none.
  The artist, which isn't text on the disks, is the first game's name (the SELL list shows
  "title/artist").
- The station stamps every record it sells as pop'n 9's (`C00:J:A:A`), so the station's number
  says which song: a family's base + item (D11: 11000 + N, C20: 20000 + N).
- A record whose `.001`-`.004` are missing is dropped (with none listed, RECORDS' BUY ends at
  SYSTEM ERROR (NO FILE); so with no songs the tool writes no shop at all), and the station offers the DJ mini-game as soon as one record exists,
  playing any of them. Their real files are lost: the tool gives every record one shared set, a
  short silent song with no notes, and HIRAKU's cabinet DLL leaves the DJ game out of AMUSEMENT's
  list (`runtime/pc/ezusb_c33.c`; `HK_PC_C33_DJ=1` offers it).
- GOODS: an empty `mychara.xml` (Konami's goods are lost). The station opens GOODS with the shop
  and its BUY then says "load error, restart", so the cabinet DLL keeps GOODS closed on the map
  (`HK_PC_C33_GOODS=1` opens it). POLICE BOX: the lost-and-found list (`lostdata.read`), empty.
- Titles are drawn full-width only (ASCII shows as blank): the tool writes ASCII in its full-width
  forms. `target`'s bits are the SUPPORT box's machine icons (1 pop'n music, 2 GuitarFreaks, 4
  drummania, 8 beatmania IIDX: 1 seen alone, the others by their order): the tool writes 1.
- Prices and rates are HIRAKU's guesses (Konami's are lost): `song_price` (default 300 points)
  and `credit_points` (100), the station's settings (`hiraku-eamuse --settings eemall`, `--set
  eemall song_price 500`, the launcher's Station settings, the web pages). The server doesn't put
  `song_price` into the shop as it serves it: the tool writes the price into each song, so a new
  price is a shop made again. `--if-stale` sees it (the setting's price, the data folder's
  `song_price-C33`, against `shop.txt`'s `price`, also when a setting put back to its default
  removed its file), and the launcher runs it whenever the station's status shows the two
  differing: after its own settings dialog, when its window comes back to the front or the station
  is chosen (a price set in the web pages or by `--set`), and before the station starts (it waits
  for the shop, a minute at most, then starts anyway). A run that can't make the shop leaves
  `eemall-shop.tried` (why, then the price it had) and isn't tried again for that price. `--price
  N` by hand also keeps N as the setting (300: the setting back to its default), so the shop isn't
  made again at another price later. The RESTAURANT's dishes pay 200-500 points (eemall.exe
  0x442227).
- A hosted `hiraku-server serve` (its SQLite database) serves no shop: the server it runs is made
  without a shop folder, so its stations are told there is no catalogue (RECORDS and POLICE BOX
  shut) and its `song_price` setting changes nothing. Serving one would need an option naming a
  shop folder for `serve` (as `local` has its data folder's `eemall-shop`), and the shop made for
  it by the tool on a PC with the station and pop'n 12 or 13 (`tools/eemall_catalogue.py --data
  DIR --price N`, then `DIR/eemall-shop` copied to that folder): the tool can't read a database's
  settings, so after a price change its operator would run it again with `--price N`.
- RESTAURANT (`restrant.get`, no attributes: its `sub_code` is the visit's event, eemall.exe
  0x445236..0x4454b2). 0-99: the free service, one dish served with no menu (0: the dish paying
  500 points, 1-3: one paying 300, 4-99: one paying 200). 100 and up: the menu, the dishes' prices
  a table in the program (negative = SOLD OUT; an order the points don't cover is refused); a
  dish's price is taken when it is served and it pays back by the tasting's score. Two specials:
  100 or 9999 put the free dish on the menu at 1000000 points, orderable without the points, and
  after it comes the dish-washing job (and a reminder to have the points next time); 101 or 9999
  put another dish on at 5 points, and ordering it is the eating contest. 102 = neither (the
  station's own code when the call fails), 103 = closed. Two dishes are never on sale (free
  service only). Konami's rule for the codes is lost; the settings: `restaurant_gift` 1 (default)
  the free dish (code 0) once a day per card (the station's last card read), 0 never, 2 every
  visit; `restaurant_specials` for the other visits: 3 (default) both specials (9999), 1 the job
  only (100), 2 the contest only (101), 0 neither (102).
- `tools/eemall_catalogue.py --items GAME IMAGE` prints what each item number opens in a pop'n
  game's disk (popn9-popn14; the tables are for the revisions games/*/game.toml's `ee_sha1` names).

**2nd avenue** (`D33:J:A:A`, game id `eemall2`, the same cabinet; `answer_eemall2`, `eemall2_visit`).
Its own library (eenet.dll over eam3lib.dll): `services`, `pcbtracker`, `posevent` and `userid`
encrypted; `shopinf`, `package` and its game's module `D33` in clear, the answer element named `D33`,
text in EUC-JP. The card is read as 1st Avenue reads it (`D33.login` sends the same `card_header` and
`card_data`), so **one player a card for both stations**: points and tickets are 1st Avenue's
`player-C33-CARD` (`point`, `ticket`, `date`: the same 60 days), the KONAMI ID the `users` table's;
2nd avenue's own things are kept apart: `player-D33-CARD` (the avatar: `name`, `eyes_type`,
`hair_type`, `mouth_type`, `area_code`, `sex`, `birth_month`, `birth_day`, `comments`, `dressed`;
`items`, `number/wear` pairs) and `player-D33-CARD-abook` (the address book). Card text in its
answers (`card_id`) is written as eenet.dll writes it: a byte's halves as `'0'` + nibble, so hex
`A`-`F` are `:;<=>?` (its `userid` calls' `card` too, which the server reads back into hex).
- `D33.login`: 112 with `card_id card_model softidcode` = a card with no KONAMI ID (the station's
  KONAMI ID page: `D33.checkid`, then `userid.adduser` or `addcard`); status 0 with `userid_seq
  konami_id passwd card_id card_model played` = a KONAMI ID new to 2nd avenue (`played` 1: new to
  ee'MALL; 2: a 1st Avenue player, the station says its data moved over), which the station takes
  to the avatar's set-up and `D33.first`; status 0 with `konami_id passwd card_id card_model eid
  point ticket mail` and `<malls .../>` (and `<i n wear/>` items) = a player of 2nd avenue. `eid`,
  which the later calls name the player by, is the card's number. `passwd`: the MD5 of the 4
  characters, lower-case hex: the station compares it with what is typed.
- `D33.first`: the avatar, kept. `D33.write` (sent several times in a visit): `inc_point` and
  `inc_ticket` are changes, added to the shared totals (never below 0); `<malls>` the avatar
  (`update="true"`: all of it, else the face's three parts); `<item num type wear>` the items.
  `D33.logout`: status only.
- The places' calls, with what this server keeps: `infomsg` an empty `message`; `restaurant`
  `event_code` by 1st Avenue's rule and settings (the free dish once a day a card over both
  stations); `getibook` the card's items; `getabook`/`setabook` the address book;
  `recvbox`/`sendbox` none and `write`'s `<sendmail>`/`<readmail>` not kept (no mail between
  players); `getpb` none, `setpb` accepted; `checkid` 113 for a KONAMI ID taken, else 0.
  `geturl` (the addresses of its web pages) is answered without a `url`.
- Its catalogue (`/D33/list.xml`: `<info date ver_major ver_minor>` of `<list path size sum size0
  sum0/>`, MD5 sums, the files fetched as `/` + path; `D33/downdata.xml` in 1st Avenue's cipher)
  was Konami's and is lost: the server lists none. Without one the program fails before its title
  (the player record takes the catalogue's first pop'n music character as its default without
  looking): hiraku-pc's cabinet DLL makes that one reader give "none" when the list is empty
  (`runtime/pc/ezusb_c33.c`), so the station starts with nothing for sale. The avatars' item
  pictures (`items\malls_a`, `malls_b`, `icon`, each a `system.idx` archive) came with the
  catalogue's files too, and the program stops at SYSTEM ERROR (FILE) without them (a card's
  avatar set-up loads them after its password): the same DLL writes an empty archive (no
  members, no frames) in each of those folders that has none, never over one that is there. The
  avatar's parts (hair, eyes, mouth, clothes) are the catalogue's rows too: the list of them the
  parts menu draws is ended only when a row is added, and the same DLL ends it at its start, so
  with no catalogue the menu has nothing to choose but still goes on. With those, a station on
  the rig (made-up card, this server) has been seen to: register a new resident (`D33.first`
  with no face parts, `-1`), show its points, sell tickets for coins (`D33.write` with
  `inc_ticket`, then `geturl service="C00"`), open the map and INFORMATION, RECORDS (an empty
  list), RESTAURANT (`restaurant`, its menu), POLICE BOX (`getpb`), POST OFFICE (`getabook`,
  `recvbox`, `sendbox`), MALLS SHOP (an empty dress room) and AMUSEMENT's mini-games, leave by EXIT
  (`write` naming the place, `logout`, the card given back), and take the same card back to its
  map after the password (`write`'s tickets kept). Nothing for sale and no goods to show: the
  catalogue's part, not this server's.

## The players' files

What the server does so that a call, a cut file or another HIRAKU never costs a player
(`tests/eamuse/test_players_kept.py`, with made-up calls):

- **A new player is never made of an old one.** A game asks for a new player (`new`,
  `playerdata_new`), or one carried over from the game before (`conv`, `conversion`), only after it
  was told the card has none. Asked for a card that has its player, the server keeps the player as
  it is, answers it, and says so (`a new player was asked for where there is one`). pop'n 12–18 and
  the two later PC pop'n games.
- **A file that isn't a player's is kept.** A record of another size than the game's (cut short,
  damaged, or another layout's) reads as "no player" (`get`: 109), and nothing is changed by that.
  When a new player or a credit's end then takes its name, the file is first kept beside it as
  `NAME.unread-DATE`, and the server says so. For the games that keep a player as lines, a file no
  field of which reads (zeros) is treated the same.
- **Every file is written whole or not at all** (beside it, flushed, checked, then renamed): a full
  disk or a kill keeps the file from before.
- **One call at a time on a data folder.** A call reads, changes and writes back the folder's files
  (a new card's line and the count of ref ids, a ranking's entry). Servers that share a folder, as
  each cabinet's own does on one PC, or `hiraku-eamuse` run more than once, hold the folder (its
  file `.lock`) from a call to its answer, so no server's write undoes another's
  (`tests/eamuse/test_shared_folder.py`: 300 new cards read at two servers at once).
- **What a server keeps is bounded**, for one that others can reach: 65536 cards, 200000 files in
  the folder, 128 KiB of `userdata` a card. Past them a new card or file is refused (`status="1"`)
  and the server says so; what is already kept goes on being read and written. A number in the
  folder's `limit-cards` or `limit-files` sets another. NET TAISEN's lobby keeps an entry an hour
  at most, whatever it asks, and 1024 entries.

## Not known yet

- What `alter` and `aflag` are for; what the pop'n friends statuses 600 and 601
  mean to a player.
- What 700/701 mean exactly.
- Why INTERNET RANKING shows no place for a card with a KONAMI ID (above).
