# AT+VMP3: internet radio for the Commander X16, made by the modem

Veranda Zimodem with VMP3 1.0 adds `AT+VMP3`. With it the Wi-Fi card's
ESP32 fetches an internet radio station's MP3 stream (Icecast or
SHOUTcast, over http or https, or a PLS or M3U playlist naming one),
decodes it, and sends the X16 sound it can play as it comes: mono, at
VERA's PCM rate, as 4-bit IMA ADPCM (or 8-bit PCM), with the station's
titles. Veranda Radio plays it on VERA's PCM FIFO.

`AT+VPIC`, `AT+VCHIP` and `AT+VTLS` are unchanged. Stock Zimodem (and a
Veranda Zimodem without VMP3) answers `AT+VMP3...` with `ERROR`, which is
how a program tells them apart.

## Asking whether it is there

    AT+VMP3?
    VMP3 1.0 MP3 ICY PLS M3U IMA4 PCM8
    OK

Through a connection, as vrnet asks: `AT+VMP3"?:0"`, `CONNECT <id>`, the
same line as the connection's data, then `NO CARRIER <id>`.

## The request

    AT+VMP3"<vrate>,<fmt>:<n>"
    CONNECT <id>

then the station's address, `n` bytes (8 to 1,024), written to the
connection (`ATT<n>` in packet mode). `vrate` is VERA's `AUDIO_RATE` value
the X16 will play at (16-64: 390,625 x vrate / 1,024 Hz, so 21 is 8,010.9
Hz, 42 is 16,021.7 Hz); `fmt` 1 is IMA ADPCM, 2 is 8-bit signed PCM. Only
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
| 18 | 2 | samples a block (504 IMA, 256 PCM) |
| 20 | 4 | ICY metaint (0: no titles) |
| 24 | 2 | the server's HTTP status |
| 26 | 1 | detail (status 4: 1 AAC, 2 Ogg, 3 HLS, 4 no MP3 frames, 5 a playlist without an address) |

Status: 0 playing; 1 the server answered other than 200; 2 the network; 4
not MP3; 6 damaged; 7 the modem's memory; 9 the arguments; 11 the server
silent 20 s; 13 stopped. A status other than 0 is followed by the end.

Records (numbers little-endian):

- `A` (0x41) and 256 bytes: a block. IMA: the predictor (2 bytes, signed),
  the step index, 0, then 252 bytes of codes, the low nibble first: 504
  samples; the header's predictor is not itself a sample. PCM: 256 signed
  samples.
- `T` (0x54), n, n bytes: the title now playing (ICY `StreamTitle`), in
  Veranda's character set (ISO-8859-16; UTF-8 and Latin-1 converted, other
  letters by their base letter or `?`).
- `N` (0x4E), n, n bytes: the station's name (`icy-name`), the same set.
- `R` (0x52), n: the stream broke and is asked for again (try n).
- `E` (0x45), status: the end.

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
packets, so Veranda Radio asks for vrate 21, IMA4. Rate 42 needs 115,200
baud, which Veranda's polled 16C550 driver does not keep up with.

AAC is not decoded: no decoder under a permissive licence was found (Helix
is RPSL, FAAD2 GPL, FDK AAC's licence restricts it); AAC, Ogg and HLS
stations are refused with status 4 and the reason in the detail byte.

## On a PC

`host/vmp3` (make -C host vmp3) runs the same code: `vmp3 fetch URL 21,1`
writes the reply a station would get; `vmp3 play REPLY OUT.wav` decodes a
reply as the X16 does (16-bit WAV at the output rate); `vmp3 convert FILE
21,1` treats a file as a station's body. `host/test_vmp3.py` checks the
pipeline (and, given MP3_VECTORS, the ISO layer III conformance streams);
`host/vmp3serve.py` is a small station (titles, playlists, a stream that
drops, AAC and HLS refusals) for tests; `host/vmp3files.py` makes original
test MP3s (lame or ffmpeg).

## Licences

`zvmp3.ino`, `zvmp3.h`: Apache License 2.0. `src/vmp3` (but minimp3),
`tools/gen_vmp3_proto.py`, `host/vmp3*`: MIT (LICENSE.vpic). minimp3
(`src/vmp3/minimp3`, unchanged): CC0 1.0.
