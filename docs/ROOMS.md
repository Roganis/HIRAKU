# NET TAISEN rooms, step by step

pop'n music's NET TAISEN between friends on different PCs: one player **hosts** a room in HIRAKU's
launcher, the others **join** it with the room's code. This page is the whole path, with what
Windows and the router need, and what to look at when it doesn't work. The reference is
[EAMUSE.md](EAMUSE.md#rooms-net-taisen-with-friends).

## The short version

1. Everyone has HIRAKU 0.17.0 or later and the **same game** (pop'n music 12 to 18), with
   e-AMUSEMENT turned on in that game's test mode.
2. The host: **File > NET TAISEN room… > Host a room… > Open the room**, then **Copy the code** and
   send it to the others.
3. The host, when Windows asks whether **HIRAKU** may use the network: **allow it**. Over the
   internet, the host's router also forwards **TCP 5739 and 5740** to the host's PC.
4. The others: **File > NET TAISEN room… > Join a room…**, paste the code, **Join**.
5. Everyone starts the game **from the launcher, after** hosting or joining, puts a card in and
   chooses NET TAISEN (NET対戦) **at about the same time**.

Only the host sets anything up in Windows or on a router. The guests need nothing opened, nothing
installed, nothing turned off.

## Before the evening: each player, once

- **HIRAKU 0.17.0 or later** on every PC (the launcher's title bar says which). A code
  from a newer HIRAKU is refused by an older one, and says so.
- **The same game on every PC.** Each game has its own lobby: pop'n music 14 only meets pop'n
  music 14. Use the same version of the game's program too; different ones were not tried.
- **e-AMUSEMENT on in the game's test mode** (F2 in the game), then save and restart the game:
  - pop'n music 12, 13, 14: test mode > NETWORK OPTIONS > e-AMUSEMENT OPTIONS (in 13 and 14 the
    menus' cursors start on EXIT).
  - pop'n music 15 to 18: test mode > NETWORK OPTIONS. The title screen then says NETWORK OK.
- **pop'n music 12 only:** NET TAISEN is released at event phase 2. On each PC: right-click the
  game > **Unlocks**, phase 2 or later.
- **A card.** NET TAISEN needs a card in. **Settings > e-AMUSEMENT > Player 1 Card** holds yours;
  in the game, the card key (Insert unless you changed it) puts it in and the numeric keypad is the
  10-key for the PIN.

Try the game alone first: with e-AMUSEMENT on and a card in, NET対戦 is on the mode wheel (pop'n 13
and 14: one left of ENJOY). If it isn't there, a room won't change that: go back over this list.

## The host

1. **File > NET TAISEN room…**, then **Host a room…**.
2. **Address for the code**: the address your friends will reach your PC at.
   - Friends **in the same home or at a party** (one network): choose the listed address,
     "192.168.x.y (this PC on its network)". Nothing else to set up, apart from Windows' question
     below.
   - Friends **over the internet**: choose **Another address or host name** and type your public
     address (your router's status page shows it). See "Over the internet" below: your router has
     work to do.
3. Leave the two TCP ports as they are (5739 and 5740) unless another program uses them.
4. **Open the room.** The page changes to "The room is open" and shows the code.
5. **Copy the code** and send it to your friends, as it is (groups of four letters and digits).
   The code stays the same from one evening to the next; **New code** makes a new one and shuts
   the old one out.
6. Keep the launcher open: closing it closes the room. **Hide** puts the window away; the status
   bar's "Hosting a NET TAISEN room" brings it back.

The host's page is the best place to see what is going on: it says how many cabinets are in the
room, whether a match is forming ("1 waiting for opponents in NET TAISEN"), and the last connection
it refused.

### Windows on the host's PC

**Nothing to install.** The room's server is `bin\hiraku-eamuse.exe`, in HIRAKU's folder.

**One thing to allow:** the first time a room opens, Windows shows "Windows Security: do you want
to allow public and private networks to access this app?" (older Windows: "Windows Defender
Firewall has blocked some features of this app"). Windows calls the room's server **HIRAKU**
there. Choose **Allow**, with both kinds of network ticked if it asks. Without it your friends' games never reach the room, though the
room looks open on your side.

If the question was closed or refused, Windows remembers "no" and doesn't ask again:

1. Start menu > **Windows Security** > **Firewall & network protection** > **Allow an app through
   firewall**.
2. **Change settings**, find **HIRAKU** in the list (after a "no" it is there, not ticked), tick
   it and tick both **Private** and **Public**. If it isn't listed: **Allow another app… > Browse**, and choose
   `bin\hiraku-eamuse.exe` in HIRAKU's folder.
3. Close the room and open it again.

Windows remembers the answer for the program where it is: after moving HIRAKU's folder, or
unpacking a new copy elsewhere, it asks again.

**Nothing to turn off.** Don't switch the firewall or the antivirus off: the one permission above
is all a room needs. If you have another security program with its own firewall (an antivirus
suite), it has its own list of allowed programs: allow `hiraku-eamuse.exe` there to take
connections on TCP 5739 and 5740.

If **Open the room** says `hiraku-eamuse` was **not found**, your antivirus may have removed it
from HIRAKU's `bin` folder: restore it from the antivirus's quarantine, or unpack HIRAKU's zip
again.

### Over the internet: the host's router

Your friends' games connect to your public address; your router must hand those connections to
your PC. In the router's pages ("port forwarding", "NAT", "virtual server"):

- forward **TCP 5739** to your PC's address on your network, port 5739;
- forward **TCP 5740** to the same address, port 5740.

Your PC's address on your network is the one the Host page lists ("192.168.x.y (this PC on its
network)"). If your router lets you, reserve that address for your PC, or it may change one day
and the forwarding point at nothing.

Three things that stop this, whatever is done on the PC:

- **Your provider shares one public address between customers** (CGNAT; common on mobile lines
  and with some fibre and satellite providers). Sign: the "WAN" or "internet" address on your
  router's page is not the address a "what is my IP" web page shows; it often starts with 100.64
  to 100.127, or is a private one (10.x, 172.16 to 172.31, 192.168.x). Then no forwarding on your
  router can work. Let a friend host instead, ask your provider for a public
  IPv4 address, or see "Without touching the router" below.
- **Two routers in a row** (your provider's box, then your own): the first must forward the two
  ports to the second, and the second to your PC.
- **An IPv6-only line**: rooms use IPv4 only for now.

You can't test your own room from your own home with your public address: most routers don't
turn such a connection round. A friend's **Join** is the test: it tries both ports and says which
one doesn't answer.

A friend **in your home** while others are far away: the code holds one address, the public one.
That friend joins by hand instead: on the Join page, the address as `192.168.x.y:5739` (your PC's
address on your network) and the **key** shown under the code on your page.

### Without touching the router

A virtual network program (Tailscale, ZeroTier, Radmin VPN and the like) puts everyone's PCs on one
private network over the internet. Everyone installs the same one and joins the same network
there; the host's Host page then lists one more address, the one that program gave the PC: choose
it, and the room works as on one network, with no forwarding and whatever the provider does. The
Windows question about HIRAKU still has to be allowed. HIRAKU has not been tried with
these programs: tell us how it goes.

## The guests

1. **File > NET TAISEN room…**, then **Join a room…**.
2. Paste the code and press **Join**. The launcher checks that the room answers on its two ports.
   - "You are in the room at …": done.
   - "… doesn't answer": the message names the address and port that failed. That is on the
     host's side (the room closed, Windows' permission, the router's forwarding, the public
     address): send the host the exact message.
   - A message about the code itself (a wrong letter, too short): copy it again, whole.
3. Nothing to allow in Windows and nothing on your router: your PC only calls out.
4. **Leave the room** when the evening is over (or close the launcher): your games go back to the
   server in Settings. Nothing in Settings was changed.

In the room your player is kept on the host's PC. The first time, your card is new there: the game
makes a new player (name, PIN). Your players at home stay as they are.

## Playing

1. **Start the game from the launcher, after hosting or joining.** The status bar says "Running …
   in the NET TAISEN room". A game that was already running before is not in the room: close it
   and start it again.
2. The host's page now counts you: "2 cabinets in the room".
3. Put your card in, and choose NET TAISEN (NET対戦).
4. **Choose it together.** The game looks for opponents for a short time only: about 30 seconds
   during song select in pop'n music 12 to 14, about two minutes while you set up your battle in
   pop'n music 15. Agree on "now" by voice. If nobody is found in that time the game says so and
   plays the credit alone (CHALLENGE mode in pop'n 12 to 15; pop'n 16 to 18 wait at CUSTOMIZE):
   that is not an error, just a missed meeting. Start another credit and try again.
5. Three players to a match; with two, a CPU takes the third seat. A fourth cabinet waits for a
   match of its own.
6. **Song levels:** the games start a new NET TAISEN player in the bottom room, songs up to level
   17 (pop'n 12: 15), and winning moves you up, as in the arcade. The host can open the levels from
   everyone's first credit, a game at a time, before the room starts: `hiraku-eamuse --data
   <saves>/eamuse --set popn15 net_room 7` (songs up to level 40; `9` every level, `0` the ladder
   again), or the same setting in **File > Open the e-AMUSEMENT pages**. It is the host's server's.
   (In 0.17.0, pop'n 12 and 13 held every room at the bottom one's level, whatever was chosen at
   ROOM SELECT, and `net_room` isn't there yet: it needs the host on a later HIRAKU.)
7. **More time to choose (pop'n 12 to 14):** NET TAISEN's song select counts down 30 seconds, and
   that is also how long the game looks for opponents. The host can make it up to 99 seconds, a
   game at a time: `hiraku-eamuse --data <saves>/eamuse --set popn13 matching_sec 99` (`popn12`,
   `popn14`; `""` back to 30). Every cabinet of a match counts down together on the first cabinet's
   time. It can't be stopped altogether: at zero the battle starts (or CHALLENGE mode, alone).

**pop'n music 13 and 15** also offer the in-shop battle in a room: after NET TAISEN, choose 店内対戦
(in-shop, the blue banner in pop'n 13) instead of 全国対戦 (nationwide, orange) on both PCs; the
first waits, the second joins. Both PCs need a HIRAKU newer than 0.17.0 for pop'n 13: in 0.17.0
the blue one never meets; choose the orange one there.

Your scores, class and records from a room's credits are kept on the host's PC, with your player
there (the guest's own saves don't change): play in the same host's room to see them again.

## When it doesn't work

Go down this list; each line says who looks and where.

- **Join says "… doesn't answer".** The host's side. In order: is the room open (the host's page
  shows the code)? Did Windows get its permission for HIRAKU ("Windows on the host's PC")?
  Is the address in the code the public one, and are both ports forwarded ("Over the internet")?
  If port 5739 answers and 5740 doesn't, the second forwarding is missing.
- **Joined, but the host's count doesn't go up when the guest's game starts.** The game isn't in
  the room: it was started before joining, or outside the launcher, or it isn't one of pop'n music
  12 to 18. Close it and start it from the launcher; the launcher's log then says "NET TAISEN
  room: the game uses the room's server".
- **The game is counted, but shows no network.** e-AMUSEMENT is off in its test mode (pop'n 15 to
  18: the title must say NETWORK OK).
- **The count is right, but nobody meets.** Not the same game on both PCs, or NET TAISEN was not
  chosen at the same time (the host's page says "A match is forming: 1 waiting" while one player
  waits: the other chooses NET TAISEN then).
- **NET対戦 isn't on the mode wheel.** e-AMUSEMENT is off, no card is in, or pop'n music 12 is
  below event phase 2.
- **The host's page says "Last refused: …".** A connection came without the room's key: a guest
  with an old code (after **New code**), or with the address typed by hand and the wrong key.
- **The game says it can't reach its server** in the middle of an evening: the host's room closed
  (the launcher was closed, or the PC went to sleep). The host opens the room again; the code is
  the same.

Still stuck? Send us, from both PCs: the message on the Join page or the lines on the host's page,
and the game's report (**Help > Report a problem…** after the run). Rooms are new in 0.17.0: they
were checked between two launchers on one PC, and hosting was checked on Windows 11 (the room
opens and closes, Windows asks its question); a whole match between two PCs over the internet has
not been run by us yet, so your report may well show a fault of ours.
