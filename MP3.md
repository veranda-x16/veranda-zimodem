# AT+VMP3: internet radio for the Commander X16, made by the modem

Veranda Zimodem with VMP3 1.0 adds `AT+VMP3`. With it the Wi-Fi card's
ESP32 fetches an internet radio station's MP3 stream (Icecast or
SHOUTcast, over http or https, or a PLS or M3U playlist naming one),
decodes it, and sends the X16 sound it can play as it comes: mono, at
VERA's PCM rate, as 4-bit IMA ADPCM (or 8-bit PCM), with the station's
titles. Veranda Radio plays it on VERA's PCM FIFO.

VMP3 1.1 adds the fast link (`AT+VMP3=<rate>`, below): the same reply at a
serial rate that carries 16 kHz sound. Everything of 1.0 is unchanged.

VMP3 1.2 adds 16-bit PCM (format 3) and VERA's rates up to 128 (48,828
Hz) for every format, on the fast link and on a connection alike, so the
X16 can choose the best sound its serial line carries. It is in Veranda
Zimodem 1.2, and Veranda Radio uses it. Everything else of 1.1 is
unchanged; the header's version byte is still 1.

`AT+VPIC`, `AT+VCHIP` and `AT+VTLS` are unchanged. Stock Zimodem (and a
Veranda Zimodem without VMP3) answers `AT+VMP3...` with `ERROR`, which is
how a program tells them apart.

## Asking whether it is there

    AT+VMP3?
    VMP3 1.2 MP3 ICY PLS M3U IMA4 PCM8 PCM16 RATE128 LINK 921600
    OK

`LINK` and the fastest rate `AT+VMP3=` takes are 1.1's: a program that does
not find the word uses the connection form (VMP3 1.0). `PCM16` (format 3)
and `RATE128` (vrate up to 128) are 1.2's: without them, ask for format 1
or 2 and vrate 16-64. `LINK 921600` stays at the line's end.

Through a connection, as vrnet asks: `AT+VMP3"?:0"`, `CONNECT <id>`, the
same line as the connection's data, then `NO CARRIER <id>`.

## The request

    AT+VMP3"<vrate>,<fmt>:<n>"
    CONNECT <id>

then the station's address, `n` bytes (8 to 1,024), written to the
connection (`ATT<n>` in packet mode). `vrate` is VERA's `AUDIO_RATE` value
the X16 will play at (16-128, 1.1 16-64: 390,625 x vrate / 1,024 Hz, so 21
is 8,010.9 Hz, 42 is 16,021.7 Hz, 128 48,828.1 Hz); `fmt` 1 is IMA ADPCM, 2
is 8-bit signed PCM, 3 (1.2) 16-bit signed PCM. Only
one station at a time; a second request, a bad argument, no Wi-Fi or too
little memory is `ERROR`. The connection's end (`ATH<id>`) stops the
stream.

## The reply

A 32-byte header, then records, on the connection:

| Offset | Bytes | |
|---|---|---|
| 0 | 2 | `VM` |
| 2 | 1 | version (1) |
| 3 | 1 | status (below) |
| 4 | 1 | fmt |
| 5 | 1 | vrate |
| 6 | 4 | the output rate in hundredths of a hertz |
| 10 | 4 | the stream's own rate (Hz) |
| 14 | 1 | its channels |
| 15 | 1 | MPEG layer |
| 16 | 2 | kbps (the first frame's) |
| 18 | 2 | samples a block (504 IMA, 256 PCM8, 128 PCM16) |
| 20 | 4 | ICY metaint (0: no titles) |
| 24 | 2 | the server's HTTP status |
| 26 | 1 | detail (status 4: 1 AAC, 2 Ogg, 3 HLS, 4 no MP3 frames, 5 a playlist without an address) |

Status: 0 playing; 1 the server answered other than 200; 2 the network; 4
not MP3; 6 damaged; 7 the modem's memory; 9 the arguments; 11 the server
silent 20 s; 13 stopped. A status other than 0 is followed by the end.

Records (numbers little-endian):

- `A` (0x41) and 256 bytes: a block. IMA: the predictor (2 bytes, signed),
  the step index, 0, then 252 bytes of codes, the low nibble first: 504
  samples; the header's predictor is not itself a sample. PCM8: 256 signed
  samples. PCM16 (1.2): 128 signed 16-bit samples, each the low byte
  first (VERA's 16-bit order: the bytes go to the FIFO as they come). The
  record is 257 bytes in every format.
- `T` (0x54), n, n bytes: the title now playing (ICY `StreamTitle`), in
  Veranda's character set (ISO-8859-16; UTF-8 and Latin-1 converted, other
  letters by their base letter or `?`).
- `N` (0x4E), n, n bytes: the station's name (`icy-name`), the same set.
- `R` (0x52), n: the stream broke and is asked for again (try n).
- `E` (0x45), status: the end.

## The fast link (1.1)

    AT+VMP3=<rate>
    OK

`OK` comes at the old rate; some 20 ms after its last byte the serial line
is at `<rate>` (9,600 to 921,600 baud; 8N1) and carries frames only.
`ERROR`: no Wi-Fi, a rate it cannot take, not enough memory, or a stream
still being sent or ending (the one before: ask again a moment later).

The X16 begins every exchange: it sends one frame, the modem answers it at
once with one frame, and sends nothing on its own (no `RING`, no `NO
CARRIER`). So the X16 needs to read the line only while it waits for an
answer, and can read it in a tight loop with its interrupts off at rates
an interrupt does not keep up with. The frames are `AT+VFILE`'s
(FILES.md):

| Bytes | |
|---|---|
| 1 | `V` (0x56) |
| 1 | type |
| 1 | seq: one more for each new question |
| 2 | the payload's length, low byte first |
| n | the payload (1,024 at most) |
| 4 | CRC-32 (zlib's, low byte first) of type, seq, length and payload |

A frame with a wrong CRC, a length no question has, or not complete 200 ms
after its first byte is dropped. A question that gets no answer, or a
damaged one, is sent again with the same type and seq: the modem gives the
same answer again, so no byte of the reply is lost or comes twice. (An
answer that was only late may then come twice: one whose seq is not the
question's is passed over.)

The X16's questions:

| Type | Payload | |
|---|---|---|
| `H` | version (1), the most payload an answer may have (2 bytes, 64-1,024), vrate (16-128), fmt (1-3), the station's address (8 to 1,024 bytes) | the first frame: the station begins |
| `G` | the most payload the answer may have (2 bytes; not above `H`'s) | the reply's next bytes |
| `B` | none | goodbye |

The modem's answers:

| Type | Payload | |
|---|---|---|
| `h` | version (1), status (0, or the reply's status numbers: nothing begun), the payload agreed (2 bytes) | to `H` |
| `d` | one byte, what is left ready in the modem after this (in units of 128 bytes, 255 at most), then the reply's next bytes | to `G` |
| `k` | one byte, what is ready | to `G`: nothing ready now (or a most of 0 or 1 asked: only "still here") |
| `e` | none | to `G`: the reply is over and every byte of it was sent |
| `b` | none | to `B` |

The bytes of the `d` answers one after another are the reply described
above (the header, then the records), cut anywhere.

The session ends, the station is let go and the line goes back to the old
rate and to commands:

- 20 ms after the answer to `B` has left;
- by itself when no `H` comes within 3 s of the new rate;
- by itself when no good frame has come for 5 s (the X16 was turned off,
  or the rate does not hold).

So an X16 that loses the modem waits a little over 5 s after its last
frame, goes back to its old rate and finds it taking commands.

An answer of 512 bytes takes 11.3 ms at 460,800 baud; IMA ADPCM at vrate 42
(8,170 bytes a second with the records' bytes) needs 16 of them a second.

### What fits the line (1.2)

The reply's bytes a second: the output rate x 257 / 504 (IMA4), x 257 /
256 (PCM8), x 257 / 128 (PCM16). What the link carries with answers of
1,024 bytes (host/test_vmlink.py, the firmware's own frames, 10 bits a
byte): 45,150 bytes a second at 460,800 baud and 90,300 at 921,600 if the
X16 and the modem took no time to turn round; 41,500 and 76,800 if each
takes 1 ms (a guess). With 5% to spare at 1 ms:

| vrate | Hz | IMA4 | PCM8 | PCM16 |
|---|---|---|---|---|
| 42 | 16,021.7 | 8,170: 230,400 | 16,084: 230,400 | 32,169: 460,800 |
| 58 | 22,125.2 | 11,282: 230,400 | 22,212: 460,800 | 44,423: 921,600 |
| 64 | 24,414.1 | 12,449: 230,400 | 24,509: 460,800 | 49,019: 921,600 |
| 87 | 33,187.9 | 16,923: 230,400 | 33,318: 460,800 | 66,635: 921,600 |
| 116 | 44,250.5 | 22,564: 460,800 | 44,423: 921,600 | 88,847: none |
| 128 | 48,828.1 | 24,898: 460,800 | 49,019: 921,600 | 98,038: none |

PCM16 above vrate 87 is more than 921,600 baud carries. The modem refuses
none of them: the X16 chooses (and must read the line and feed VERA that
fast, which only the X16 shows).

## What the modem does

- HTTP/1.0 with `Icy-MetaData: 1`, redirects (5 at most), chunked bodies,
  `ICY 200 OK` (SHOUTcast 1); a PLS or M3U (by its type or its first
  bytes) gives the first address in it; HLS (`.m3u8`, `#EXTM3U` with
  `#EXT-X-`) is refused; https through the card's TLS (TLS.md: the
  certificate checked).
- The ICY metadata taken out of the body, the titles sent as `T`.
- minimp3 (CC0) decodes MPEG-1/2/2.5 layers I-III; stereo is mixed to mono
  ((l + r) / 2).
- A polyphase windowed-sinc resampler (Kaiser, beta 8, 8 zero crossings,
  64 phases interpolated, integer arithmetic) brings the stream's rate to
  VERA's, with its low-pass at 0.9 of the lower Nyquist rate (no aliasing
  from a 44.1 kHz stream into an 8 kHz output).
- PCM16 (1.2): the resampler's samples themselves; PCM8 their high bytes.
- IMA ADPCM as Microsoft's and Apple's, a block a record; differences held
  to 32,767 so a 16-bit add on the X16 clamps through its overflow flag.
- A 16 KB ring between the decoding (a FreeRTOS task on core 0, 26 KB of
  stack: minimp3's 16 KB of scratch) and the X16's packets: when the X16
  reads no more, the ring fills, the task stops reading, and the station's
  TCP waits. The chip-music cache (`AT+VCHIP`) is dropped first, and the
  request needs the decoder's memory plus 4 KB free.
- The stream lost once playing (the network, a server that closes, 20 s of
  silence, a damaged stream, an HTTP error on asking again): asked for
  again after 1, 2, 4, 8 and 8 s (an `R` each time), the count starting
  over after 64 KB played; then the end with the status.

## Choosing the rate (Veranda Radio)

Measured on a PC with the firmware's own code (host/test_vmp3.py
`--quality`, an original test tune encoded at 128 kbps): the X16's output
against the decoder's samples resampled alone, IMA4 at 16,021.7 Hz (vrate
42, 8,170 bytes a second) 35.3 dB; IMA4 at 8,010.9 Hz (vrate 21, 4,085
bytes a second) about 29.5 dB; 8-bit PCM about 30 dB at twice the bytes;
IMA's predictor written to VERA as 8 bits 28.9 dB, so the X16 writes 16-bit
samples. At 57,600 baud the line carries some 5,400 bytes a second in
packets, so without the fast link Veranda Radio asks for vrate 21, IMA4;
with it, for vrate 42 at 460,800 baud, then at 230,400 if that does not
hold. The session's own memory is 2.2 KB, less than the packets' of a
connection; the decoder and resampler need 28 KB at vrate 42 (35 KB at
21; 1.2: 26 KB at 58, 25 KB at 64, 24 KB at 87, 23 KB at 116 and 128: the
higher the rate, the fewer the resampler's taps), the task's stack 26 KB,
the ring 16 KB, TLS some 40 KB. The resampler's work is about the same at
every rate (more outputs, fewer taps each); the MP3 decoder's does not
depend on it.

AAC is not decoded: no decoder under a permissive licence was found (Helix
is RPSL, FAAD2 GPL, FDK AAC's licence restricts it); AAC, Ogg and HLS
stations are refused with status 4 and the reason in the detail byte.

## On a PC

`host/vmp3` (make -C host vmp3) runs the same code: `vmp3 fetch URL 21,1`
writes the reply a station would get; `vmp3 play REPLY OUT.wav` decodes a
reply as the X16 does (16-bit WAV at the output rate); `vmp3 convert FILE
21,1` treats a file as a station's body. `host/test_vmp3.py` checks the
pipeline (and, given MP3_VECTORS, the ISO layer III conformance streams);
`host/test_vmlink.py` the fast link (the firmware's `src/vmp3/vmlink.c`
built as a library, `host/vmlink.so`) over a line that loses, cuts and
damages frames;
`host/vmp3serve.py` is a small station (titles, playlists, a stream that
drops, AAC and HLS refusals) for tests; `host/vmp3files.py` makes original
test MP3s (lame or ffmpeg).

## Licences

`zvmp3.ino`, `zvmp3.h`: Apache License 2.0. `src/vmp3` (but minimp3),
`tools/gen_vmp3_proto.py`, `host/vmp3*`, `host/vmlink.c`, `host/test_vmlink.py`: MIT (LICENSE.vpic). minimp3
(`src/vmp3/minimp3`, unchanged): CC0 1.0.
