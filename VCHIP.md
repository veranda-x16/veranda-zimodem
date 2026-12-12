# AT+VCHIP: chip music for the Commander X16, made ready by the modem

Veranda Zimodem with VCHIP 1.0 (`dist/veranda-zimodem-4.0.3-vpic1.1-vchip1.0.bin`) adds a second command beside `AT+VPIC`:
`AT+VCHIP`. With it, the Wi-Fi card's ESP32 fetches a music file from the
web (a VGM or VGZ with a YM2151 and/or an SN76489, a ZSM, or one track of a
ZIP of them, as vgmrips.net's packs are), and sends the X16 the music as
register writes for its own chips, in time with its frames: the YM2151's
writes retimed, their pitch corrected for the X16's 3.579545 MHz chip, the
SN76489's tones and noise on VERA's PSG. Veranda Radio plays it. A song is a
few kilobytes a minute, so the serial line (5.7 KB/s at 57,600 baud) is
never the limit.

`AT+VPIC` is unchanged: every request it knows is answered byte for byte as
by 1.1, and `AT+VPIC?` still says `VPIC 1.1 GIF JPEG PNG BMP T4 T8`. Stock
Zimodem (and a Veranda Zimodem without VCHIP) answers `AT+VCHIP...` with
`ERROR`, which is how a program tells them apart.

## Asking whether it is there

    AT+VCHIP?
    VCHIP 1.0 VGM VGZ ZSM ZIP YM2151 SN76489
    OK

The same through a connection (for programs that read the modem's answers
only as connections' data: Veranda's vrnet sends `AT +VCHIP"?:0"`):

    AT+VCHIP"?:0"
    CONNECT 3
    (XON) [ 3 42 crc ] VCHIP 1.0 VGM VGZ ZSM ZIP YM2151 SN76489 CR LF
    (XON) NO CARRIER 3

## Asking for a song

    AT+VCHIP"<rate>,<loops>,<track>:<urllen>"

| field    | meaning |
|----------|---------|
| `rate`   | the X16's tick in hundredths of a hertz, 1000-24000 (Veranda Radio: 5952, VERA's frame: 25 MHz / (800 x 525) = 59.52 Hz) |
| `loops`  | 0-255: how many times a song that loops plays its loop (1: once through to its end and the loop once; 0: on until stopped) |
| `track`  | in a ZIP, its track: 1-255 (the n-th entry, in the ZIP's central directory's order, whose name ends `.vgm`, `.vgz` or `.zsm`, any case); 0 is 1; not a ZIP: ignored |
| `urllen` | the URL's length, 8-1024 bytes |

The modem answers `CONNECT <id>` (the new connection is current, as after
`ATC`), or `ERROR` (the numbers are wrong, the Wi-Fi is not connected, or
another song is being sent: one at a time). The next `urllen` bytes written
to the connection (`ATT<n>`) are the URL, `http://` or `https://` (the
modem's TLS, as `ATCS`: from Veranda Zimodem 1.1 the certificate is checked,
`TLS.md`). The modem then fetches it and
the connection's data is the reply below, made as the X16 reads it; when all
of it has been read, `NO CARRIER <id>`. `ATH<id>` at any time stops it and
frees its memory.

**Flow control**: the modem makes the stream only as fast as the X16 takes
it (each XON one packet; the modem's ring of 4 KB waits while full). The X16
keeps a few seconds of music ahead and reads more as it plays: nothing on
the modem needs to know the X16's time.

The requests the modem sends:

    GET <path> HTTP/1.1
    Host: <host>
    User-Agent: VerandaRadio/1.0 (Commander X16; chip music by the modem)
    Accept-Encoding: identity
    Connection: close
    (Range: bytes=<a>-<b>     for a ZIP's parts)

Redirects (301, 302, 303, 307, 308) are followed, 6 at most.

**A ZIP** (vgmrips.net's packs): first `Range: bytes=-8192` (its end: the
end of central directory record and, usually, the central directory); the
central directory itself if it begins earlier; then one entry's local
header and data (`Range: bytes=<offset>-<offset + 30 + name + extra + size + 63>`,
the name's and extra's lengths the central directory's). A server that
answers 200 instead of 206 to the first is asked again without `Range` and
read from its start, the entries walked by their local headers, and the
connection closed after the track's; the ZIP's tracks are then not known
(offset 26: 0). A server that answers the first with the file's start
(vgmrips.net's: `bytes 0-8192/<size>`) is asked for the end again by its
numbers. One track is fetched at a time, as asked; the pack is never
downloaded whole (a server that sends from the range's start to the file's
end, as vgmrips.net's does, is read only as far as asked, then the
connection is closed). Entries stored (method 0) or deflated (8). Any other
URL (a `.vgm`, `.vgz`, `.zsm`) is fetched whole; a ZIP that comes so is read
in memory.

**The next song of the same pack** (each song is an `AT+VCHIP` of its own):
the modem keeps the last ZIP's size, how its server answers a suffix Range
(`bytes=-n`), and its central directory, so another track of the same URL is
one request: its entry. When the next track's local header follows this
track's data (within 4 KB: a pack's tracks usually lie in order), the
entry's range runs on to the end of the next track's entry, and that is
kept; the next track then plays with no request at all (in order: one
request every second song). A track out of order costs one request. The
size in each answer's `Content-Range` must be the kept one, and a kept
entry's local header must match the central directory (method, name's
length, CRC, sizes); else the pack is asked again from its end, once. The
cache is let go for another URL (any `AT+VCHIP` of another song), for an
`AT+VPIC`, and when the heap is short. A server without Range: the ZIP is
walked each time, without first asking with `Range`.

**Memory** (an ESP32 without PSRAM, about 150 KB free with Wi-Fi up): the
file (or the ZIP's entry) is held whole, at most 112 KB and at most what the
heap's largest block leaves after a 24 KB reserve and 44 KB for inflating; a
gzip (VGZ) is inflated as the stream is made (miniz's tinfl, a 32 KB window
and 11 KB of state), from its start again for its tags and for each loop;
a deflated ZIP entry is inflated whole first. A file of more than that:
status 3 (vgmrips's VGZ files are 1-60 KB). The pack's cache kept between
songs: at most half of that file's room and at most 40 KB (the central
directory, then the next track's entry); the next entry is kept only when
this track's entry, its inflated file, the next entry and the central
directory together fit the file's room, so the song being made has the
memory one largest file has. With the cache held and less than 32 KB left
for a file, the cache is let go first.

## The reply

All numbers low byte first.

| offset | bytes | |
|--------|-------|--|
| 0  | 2 | `VC` |
| 2  | 1 | version, 1 |
| 3  | 1 | status (below) |
| 4  | 1 | kind: 1 VGM, 2 VGZ (gzipped VGM), 3 ZSM; + `$40` when it came from a ZIP (0: not known) |
| 5  | 1 | chips: 1 YM2151, 2 SN76489 played; `$10` other chips in it dropped (YM2612, PCM, ...); `$20` a second YM2151 or SN76489 dropped; `$40` a ZSM's PCM dropped |
| 6  | 4 | the YM2151's clock in the file (Hz; 0 none) |
| 10 | 4 | the SN76489's clock (Hz; 0 none) |
| 14 | 2 | the rate, as asked |
| 16 | 4 | the song's ticks, with its loops as asked (loops 0: once through and the loop once); status not 0: a detail (3: the most the modem holds, KB; 7: the memory wanted, KB) |
| 20 | 4 | the loop's ticks, `(loop samples x rate + 2,205,000) / 4,410,000` (0: the song does not loop) |
| 24 | 1 | loops, as asked |
| 25 | 1 | the track (0: not a ZIP) |
| 26 | 1 | the ZIP's tracks, at most 255 (0: not a ZIP, or not known: a server without Range) |
| 27 | 1 | PSG voices used: the highest written + 1 (an SN76489: 4) |
| 28 | 2 | the HTTP status |
| 30 | 2 | n: the tags' bytes |
| 32 | n | the tags: six strings, each ended by a 0: the title, the game, the system, the composer, the date, the file's name (the ZIP's entry or the URL's last part); each at most 63 bytes before its 0, in ISO-8859-16 (Veranda's characters; others `?`) |
| 32 + n | | the stream: ZSM's commands (below) to a `$80`, then one byte: 0, or the status of what stopped it (2 network, 6 damaged, 13 stopped) |

Status: 0 the song; 1 HTTP (the server's status at 28); 2 network; 3 too
large; 4 not a music file it knows (VGM, VGZ, ZSM, ZIP); 5 nothing it can
play (neither a YM2151 nor an SN76489; a ZIP entry compressed some other
way); 6 damaged; 7 no memory; 8 no such track (the ZIP has fewer); 9 the
request's numbers; 11 the server silent 20 s; 13 stopped. Not 0: the header
(n = 0), then `$80` and the status.

### The stream: ZSM version 1's commands

| byte | then | |
|------|------|--|
| `$00-$3F` | value | VERA PSG register (`$1F9C0` + the byte) = value |
| `$40` | `cc nnnnnn`, n bytes | EXTCMD: channel 3 `L`: the loop begins again (`$40 $C1 'L'`); nothing else is sent |
| `$41-$7F` | n = byte & `$3F` pairs: register, value | YM2151 writes, in order |
| `$80` | status | the end |
| `$81-$FF` | | wait byte & `$7F` ticks |

The writes before a wait are made in one tick, in order; a wait of n puts
the next writes n ticks later (ZSMKit's way). Consecutive YM2151 writes of a
tick go in one command (63 at most); a PSG write, a loop mark or a wait
ends it. A song's first writes come before any wait (its tick 0).

The stream counts on the chips being cleared when it starts: every YM2151
register and every PSG register 0, as the X16's player leaves them (a VGM's
first write of a 0 is dropped as a value the register holds).

### The conversion

- **Time**: a VGM's event at sample s (44,100 a second, counted through the
  loops) is made at tick `(s x rate + 2,205,000) / 4,410,000` (to the
  nearest); a ZSM's event at its tick T (its own rate Z Hz) at
  `(T x rate + Z x 50) / (Z x 100)`. Waits longer than 127 are several.
- **YM2151** (VGM `$54`): in order, except the timers' `$10-$14` dropped,
  `$1B` sent as `& $03` (the CT outputs never driven), and a write of the
  value the register already holds dropped (but `$01`, `$08`, `$19`, which
  act each time, always sent). **The pitch**: when the clock is not the
  X16's 3,579,545 Hz each channel's KC (`$28-$2F`) and KF (`$30-$37`) are
  recomputed: the note as a number of 64ths of a semitone
  (`(octave x 12 + code - code / 4) x 64 + KF / 4`) plus
  `d = round(768 x log2(clock / 3,579,545))` (integers only; a 4 MHz chip:
  +123), kept within 0-6143, written back as KC and KF; a KC or KF write
  sends whichever of the two changed. LFO and noise rates are not
  corrected (a 4 MHz song's LFO is 12 % slower). A second YM2151 (`$A4`):
  dropped.
- **SN76489** (VGM `$50`) on VERA's PSG voices 0-3: tones 0-2 a pulse of
  width 63 (a square) at `round(clock x 32,768 / (N x 390,625))` (VERA's
  frequency word for clock / (32 N); N 0 is 1024; at most 65,535), its
  volume `63 - 4 x attenuation` (0 at 15), both sides; the noise on voice
  3: white, VERA's noise (`$C0`) at the word of a tone of N = 16, 32, 64
  or tone 2's (its rate bits); periodic, a pulse of width 7 at a sixteenth
  of that word. A write to a voice (or to tone 2 while the noise follows it)
  sends that voice's four registers (frequency low, high, `$C0` + volume,
  wave), each only when it changes. A second SN76489 (`$30`),
  Game Gear stereo (`$4F`): dropped.
- **Everything else** in a VGM is passed over (other chips' writes, data
  blocks, PCM streams): chips `$10`.
- **ZSM**: its commands as they are (it was made for the X16; no write
  dropped), its waits retimed to the rate; PCM (EXTCMD channel 0) dropped
  (chips `$40`), other EXTCMDs dropped. Its header's YM2151 clock: 3,579,545
  when it writes the YM2151.
- **Loops**: at a VGM's end (`$66`) or a ZSM's (`$80`), when it loops (a
  VGM's loop offset, a ZSM's loop point) and loops remain, `$40 $C1 'L'`
  and on from the loop's start; loops 0: for ever.
- **Tags**: a VGM's GD3 (English names; the Japanese when the English is
  empty), the file's name; a ZSM has none but its name.

## On a PC

`host/vchip` is the same conversion (`zimodem/src/vchip`, portable C99,
integers only) built for a PC (`make -C host vchip`):

    vchip info                                  the identify line
    vchip convert FILE rate,loops,track [-m BYTES] [-s HTTP] [-u NAME]
                                                the reply for a file (a ZIP's track in memory)
    vchip fetch URL rate,loops,track [-m BYTES] [-c BYTES] [-l LOG]
                                                fetched as the modem does (plain HTTP; https as
                                                plain TCP, as the emulator's ATCS), then the reply
    vchip stats FILE rate,loops,track           the stream's numbers: KB a second, writes in a tick
    vchip session [-m BYTES] [-c BYTES] [-l LOG]
                                                one fetch after another in one process (stdin's
                                                lines "URL rate,loops,track"; each reply on stdout
                                                after its length, 4 bytes), the pack's cache kept
                                                between them as in the modem; -c: the cache's most

On a PC the reply of loops 0 (for ever) stops after 16 MB. Veranda's gate
radio uses it through the emulator's modem stand-in (`vchip=`);
`host/vchipmodel.py` is the same steps in Python (`convert`, and `parse`,
which reads a reply back into its header, tags and writes),
`host/test_vchip.py` checks the two give the same bytes,
`host/vchipfiles.py` makes small songs for the tests, and
`host/vchipserve.py` serves a folder with Range and logs every request.

## The songs' sources

The firmware fetches only what it is asked for, one track at a time. For
vgmrips.net's packs a station names the pack's ZIP (`/files/...zip`, which
the site's robots.txt allows; its `.vgm` and `.vgz` paths it does not); the
modem asks for the ZIP's end and the one track by ranges (with, when it
follows in the file, the next track's entry, kept for the next song).
