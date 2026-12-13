# File sharing in Veranda Zimodem 1.2 (VFILE 1.0)

`AT+VFILE` shares the Commander X16's SD card with the computers on the
same network: the card's ESP32 runs a small web server, and every request
that touches the card is passed to the X16 over the serial line, where
Veranda File Share (`/VERANDA/APPS/Tools`) does the card's work. A PC
uses a web browser (the page needs nothing installed) or Veranda's
`x16share.py` (backups, a test package pushed in one command).

The mode lasts only while the X16's program runs: the program starts it
and ends it, and when the X16 stops answering for 10 s the card ends it
by itself. A PIN shown on the X16's screen is needed for every request;
the card answers only addresses of the local network.

## The command

| command | answer | |
|---------|--------|--|
| `AT+VFILE?` | `VFILE 1.0 921600`, `OK` | the version and the fastest serial rate the card takes |
| `AT+VFILE=<rate>` | `OK` | the mode, the serial line at `<rate>` (9600 to 921600), the web server on port 80 |
| `AT+VFILE=<rate>,<port>` | `OK` | the same on another port |

`OK` is sent at the old rate; then the card waits for it to leave, changes
the rate, and waits up to 3 s for the X16's hello (below). Without it, it
goes back to the old rate and to commands, so a program that changed its
own rate too and hears nothing at the new one can go back and try a slower
one. `ERROR`: the card is not on Wi-Fi, the rate is not one it takes, or
there is not enough memory (the mode needs 14 KB of its own and some
24 KB for the web server). Stock Zimodem and Veranda Zimodem 1.0 and 1.1
answer `ERROR` to `AT+VFILE?`: that is how a program tells them apart.

While the mode lasts nothing else is written to the X16 (no `RING`, no
`NO CARRIER`): every byte it reads is an answer to one of its frames.
Connections opened before stay open; their news comes after the mode.
When the mode ends (the X16's goodbye, or 10 s without a frame) the card
goes back to the old rate and to commands.

## The serial line: frames

    'V' (0x56)  type  seq  length (2, low byte first)  payload  CRC-32 (4, low byte first)

The CRC is zlib's CRC-32 of type, seq, length and payload. A payload is
1024 bytes at most; the X16 says in its hello how many it takes (it asks
for 256 or 512 at slow rates and smaller frames still after a frame came
damaged). A frame with a wrong CRC is dropped; one not complete 200 ms
after its first byte is dropped; a length over 1024 makes the card look
for the next `V`.

**The X16 begins every exchange, and the card answers each frame with one
frame.** The card never sends on its own, so the X16 reads the line only
while it waits for an answer, with interrupts off (in slices of some
25 ms, letting them in between), and a fast rate does not overrun its
UART while it is busy elsewhere. Answer at once: an answer that comes
more than 25 ms late may be lost and asked for again. The X16 numbers its
frames (seq); an answer carries the seq of the frame it answers. If an
answer does not come, the X16 sends the same frame again with the same
seq; the card, seeing the same seq and type again, sends its last answer
again instead of doing the work twice.

Frames from the X16:

| type | payload | |
|------|---------|--|
| `H` | version (1), payload max (2), PIN (text) | hello: the session begins |
| `P` | | poll: anything for me? |
| `S` | id, size (4), offset (4) | the size of a file asked for, and where its data starts (a resumed download) |
| `D` | id, data | a piece of a file read on the card |
| `G` | id [, max (2)] | the next piece of a file sent to the card, at most max bytes |
| `W` | id | still working (a slow card operation) |
| `R` | id, status, DOS code, [size (4), CRC-32 (4)], message | an operation's result |
| `B` | | goodbye: the session ends |

Answers from the card:

| type | payload | |
|------|---------|--|
| `h` | version, payload max (2), port (2), the card's IP address (text) | hello |
| `k` | | nothing to do |
| `n` | text | news for the X16's log ("Wrong PIN from 192.168.1.20") |
| `q` | id, kind, its arguments | an operation for the X16 |
| `d` | id, `D` data / `W` (wait: the PC has not sent more yet) / `E` CRC-32 (4), total (4) | a piece of a file sent to the card; `E` its end |
| `x` | id | the PC went away: abandon the operation |
| `b` | | goodbye |

Operations (`q`): `l` path (a listing), `g` offset (4), path (a file
read), `p` size (4), CRC-32 (4), flags (bit 0 replace, bit 1 a CRC was
given), path (a file written), `m` path (a new folder), `r` path (remove a
file or an empty folder), `s` path (size and CRC-32 of a file),
`n` path, 0, new name, 0 (rename in its folder). A listing comes back as
`D` frames of CMDR-DOS's long listing records, which the card reads into
JSON; a file read as `S` then `D` frames; a file written as `G` frames
the card answers with its data. Every operation ends with `R`.

Status codes (`R`) and what the PC gets:

| | status | HTTP |
|--|--------|------|
| 0 | done | 200 |
| 1 | not found | 404 |
| 2 | already there | 409 |
| 3 | a path or name the card cannot take | 400 |
| 4 | protected (in use by Veranda) | 403 |
| 5 | the card failed | 500 |
| 6 | the data came damaged (CRC) | 422 |
| 7 | abandoned | 500 |
| 8 | the folder is not empty | 409 |
| 9 | the card is full | 507 |
| 10 | too long | 414 |
| 11 | busy | 503 |
| 12 | not a folder | 400 |
| 13 | a folder | 400 |

## The web server

`http://<the card's address>/` is a page that lists the card's folders,
downloads, uploads (with drag and drop, a progress bar and a CRC the X16
checks), makes folders, renames and deletes (after a question). The page
is in the firmware (`zimodem/src/vfile/page.html`).

Every `/api/` call needs the PIN: the header `X-PIN: 123456` or
`?pin=123456`. Five wrong PINs lock the API for 30 s (429), then 60 s,
up to 5 minutes; the X16's log says so. A connection from an address that
is not on the local network (10/8, 172.16/12, 192.168/16, 169.254/16,
127/8, IPv6 link-local and unique local) is refused (403), so a router's
port forwarding does not put the card on the internet. Four connections
at once; the card works on one operation at a time, the others wait their
turn (60 s at most).

| call | | answer |
|------|--|--------|
| `GET /api/info` | | `{"ok":true,"firmware":"VFILE 1.0","proto":1,"baud":460800,"maxpay":1024}` |
| `GET /api/ls?path=/DOCUMENTS` | a folder | `{"path":...,"entries":[{"name":...,"dir":false,"size":...,"exact":true,"date":"2026-11-16 10:42:07"}...],"ok":true}` |
| `GET /api/get?path=...[&offset=n]` | a file, from offset n | its bytes; `Content-Length` and `X-Veranda-Size` (the whole file's size) |
| `PUT` or `POST /api/put?path=...[&crc=8 hex digits][&replace=0]` | a file (`Content-Length` needed) | `{"ok":true,"size":...,"crc":"..."}`: the size and CRC the X16 wrote |
| `POST /api/mkdir?path=...` | a new folder | `{"ok":true}` |
| `POST /api/rm?path=...` | a file or an empty folder | `{"ok":true}` |
| `POST /api/mv?path=...&to=New name` | a new name in the same folder | `{"ok":true}` |
| `GET /api/sum?path=...` | | `{"ok":true,"size":...,"crc":"..."}`, read on the card |

An error is `{"ok":false,"error":"..."}` with the HTTP code above. Paths
are UTF-8; the card's names are Veranda's character set, ISO-8859-16
(Polish, Romanian and Western European letters), the bytes Veranda's own
programs give a name. CMDR-DOS stores a long name's bytes on the card as
UCS-2 through its own ISO-8859-15 table and gives the same bytes back,
so the X16 and the page agree on every name (a PC reading the card
itself sees `z³y.txt` for Veranda's `zły.txt`; through `AT+VFILE` it is
`zły.txt`). A name with a letter outside the set (Czech ř, for example),
a no-break space, `"*,:<=>?\|`, a control character, a leading `$`, `@`,
`#` or space, a trailing space or dot, more than 63 bytes in a name or
200 in a path is refused (400).

## The X16's side

Veranda File Share writes a file sent to it into `~SHARE.TMP` in the
same folder and gives it its name only when the whole file is in and its
CRC-32 is the one the PC sent (else the file is not there, and the old
one, if any, is unchanged). It refuses paths outside the card's root,
Veranda's task files, and the saved state of programs set aside with
Alt+Tab. It tries 460800, 230400, 115200 and 57600 in turn: a rate
whose hello does not come back is left (the card goes back by itself
after 3 s), and the program says which rate it uses.

## Speed

The line carries a tenth of its rate in bytes a second: 46 KB/s at
460800, 23 KB/s at 230400, 11.5 KB/s at 115200 (Veranda's usual serial
programs use 57600, 5.7 KB/s). A file moves in 1 KB frames, each answered
before the next, so the X16's own work (the CRC, the card) and the frame
turns come out of that; at 460800 a file goes at roughly half the line's
speed. The card's UART takes 921600 (its 14.7456 MHz crystal); the X16
does not ask for it, because a 6502 at 8 MHz has 87 cycles a byte at that
rate, too few for its read loop.

## Not changed

Nothing of Zimodem changes unless `AT+VFILE=` is given; the mode's web
server and its memory exist only while it lasts. Without Wi-Fi the
command answers `ERROR`.

## Files

| file | |
|------|--|
| `zimodem/src/vfile/vfile.c`, `vfile.h` | the core, portable C99: frames, the session, HTTP, the PIN, names, the listing's parsing |
| `zimodem/src/vfile/page.html` | the page (`host/vfpage.py` makes `vf_page.h` from it) |
| `zimodem/zvfile.ino`, `zvfile.h` | `AT+VFILE`, the mode, the serial rate, `WiFiServer` |
| `host/vfile.c` | `vfile unit` (the pieces checked) and `vfile card` (the core with a real web server and a TCP socket for the serial line, for a PC) |
| `host/vfilex16.py`, `host/test_vfile.py` | the X16's side in Python on a folder, and the tests (`make -C host test-vfile`) |
