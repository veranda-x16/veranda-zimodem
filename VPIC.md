# AT+VPIC: pictures made ready for the Commander X16

Veranda Zimodem is [Zimodem](https://github.com/bozimmerman/Zimodem) with one
command added, `AT+VPIC`. Every other command behaves exactly as Zimodem's
own. With it, the Wi-Fi card's ESP32 fetches a picture from the web, decodes
it, makes it the size the X16 will show, gives it at most 15 colours and sends
the X16 its 4 bpp tiles, ready for VERA's tile mode. Veranda Web uses it when
it is there; without it Veranda Web decodes pictures on the X16 as before.

The name has a `V` for Veranda and nothing like it is in Zimodem's `AT+`
commands (`CONFIG`, `SHELL`, `HOSTCM`, `COMET64`, `1650`, `1660`, `1670`,
`IRC`, `SLIP`, `PPP`, `PING`, `PRINT`). Stock Zimodem answers `AT+VPIC...`
with `ERROR`, which is how a program tells the two apart.

## Asking whether it is there

    AT+VPIC?
    VPIC 1.0 GIF JPEG PNG BMP T4
    OK

The same through a connection, for programs that read the modem's answers
only as connections' data (Veranda's vrnet):

    AT+VPIC"?:0"
    CONNECT 3
    (XON) [ 3 30 crc ] VPIC 1.0 GIF JPEG PNG BMP T4 CR LF
    (XON) NO CARRIER 3

Stock Zimodem answers both with `ERROR`. As everywhere in Zimodem, spaces
between commands are skipped: Veranda's vrnet sends `AT +VPIC"?:0"`.

## Asking for a picture

    AT+VPIC"<maxw>,<maxh>,<maxtiles>,<colours>,T4,<bg>,<fit>:<urllen>"

| field      | meaning |
|------------|---------|
| `maxw`     | the widest the picture may be shown, 1-2040 pixels |
| `maxh`     | the tallest, 0-2040 (0: no limit) |
| `maxtiles` | the most 8x8 tiles it may take, 0-65535 (0: no limit) |
| `colours`  | 1-15 |
| `T4`       | the reply's form: 4 bpp 8x8 tiles (the only one so far) |
| `bg`       | three hex digits, `RGB` (VERA's 12 bits): what transparent pixels show |
| `fit`      | `S`: more tiles than `maxtiles`: made smaller (by 15/16 at a time) until it fits; `R`: refused (status 8) |
| `urllen`   | the URL's length, 8-1024 bytes |

The modem answers `CONNECT <id>` (the new connection is the current one, as
after `ATC`), or `ERROR` (the numbers are wrong, the Wi-Fi is not connected,
or another picture is being made: one at a time). The next `urllen` bytes
written to the connection (`ATT<n>`, any number of them) are the picture's
URL, `http://` or `https://` (Zimodem's own TLS, `WiFiClientSecure`, which
does not check certificates, as `ATCS`). The modem then fetches it, converts
it, and the connection's data is the reply; when all of it has been read the
connection reports `NO CARRIER <id>`. `ATH<id>` at any time stops the work
and frees its memory. While the modem works, the X16 goes on as usual: an
XON is answered `[ id 0 0 ]` until the reply comes.

The request the modem sends is

    GET <path> HTTP/1.1
    Host: <host>
    User-Agent: VerandaWeb/1.0 (Commander X16; pictures by the modem)
    Accept: image/gif, image/jpeg, image/png, image/bmp
    Accept-Encoding: identity
    Connection: close

Redirects (301, 302, 303, 307, 308) are followed, 6 at most. A
`Content-Length` or chunked body, or one ending at the connection's close.

Veranda Web asks `368,0,912,15,T4,FFF,R` for a picture in a page (the
reader's column; more than 912 tiles: the placeholder, "click to show it")
and `624,408,912,15,T4,FFF,S` for the full view.

## The reply

All numbers low byte first.

| offset | bytes | |
|--------|-------|--|
| 0  | 2  | `VP` |
| 2  | 1  | version, 1 |
| 3  | 1  | status (below) |
| 4  | 1  | kind: 1 GIF, 2 JPEG, 3 PNG, 4 BMP (0: not known) |
| 5  | 1  | flags: 1 progressive or interlaced, 2 its own colours (no diffusion), 4 it had transparency |
| 6  | 2  | the picture's width |
| 8  | 2  | its height |
| 10 | 2  | the width shown |
| 12 | 2  | the height shown |
| 14 | 1  | tiles across, `(width shown + 7) / 8` |
| 15 | 1  | tiles down |
| 16 | 1  | colours used, 1-15 |
| 17 | 1  | 0 |
| 18 | 2  | the HTTP status |
| 20 | 4  | the file's bytes |
| 24 | 4  | the tiles' bytes, `tiles across x tiles down x 32` (0 unless status 0) |
| 28 | 2  | a detail: status 3, the most the modem holds (KB); status 7, the memory wanted (KB) |
| 30 | 2  | 0 |
| 32 | 30 | the palette: 15 colours, each VERA's 2 bytes (`G << 4 \| B`, then `R`): the X16's palette entries 1-15 of the picture's palette row (entry 0 is left to the program: the page's paper) |
| 62 | n  | the tiles, tile row by tile row from the top; in a tile row its tiles left to right; a tile 32 bytes, its 8 pixel rows of 4 bytes, the first pixel in the high nibble. A pixel is 1-15, its palette entry; 0 only outside the picture (the right and bottom edges of the last tiles) |
| 62 + n | 4 | CRC-32 (zlib's) of every byte before it |

The X16 can put a tile row's `tiles across x 32` bytes straight into VRAM at
its first tile (VERA's address increment 1), and the palette's 30 bytes
straight at `$1FA00 + 32 x row + 2`.

| status | |
|--------|--|
| 0  | the picture follows |
| 1  | the server's status was not 200 (offset 18) |
| 2  | no connection, a name not found, or the connection was lost |
| 3  | the file is larger than the modem can hold |
| 4  | not a picture the modem knows |
| 5  | a kind it can't decode: arithmetic-coded, lossless or 12-bit JPEG, CMYK JPEG, RLE BMP |
| 6  | the file is damaged or cut short |
| 7  | not enough memory for this picture |
| 8  | more tiles than `maxtiles` (fit `R`); the sizes are given |
| 9  | larger than 16,384 pixels across or down |
| 10 | (not sent: a request with wrong numbers is `ERROR`) |
| 11 | the server stopped sending (20 s) |
| 12 | (not sent: busy is `ERROR`) |
| 13 | stopped |

A reply that stops short (the connection closes before its CRC) means the
conversion failed after its header was sent; the X16 should treat it as a
failure.

## What it does to a picture

The conversion is `zimodem/src/vpic`, portable C99 with no Arduino in it, so
the same code is built for the PC (`host/vpic`): the tests compare it with
Pillow, and Veranda's gates use it as the modem's stand-in, so what they
check is what the ESP32 sends.

1. **Decoded** a row at a time. GIF: the first frame on its logical screen,
   the transparent colour as `bg`, interlaced frames' rows as they come.
   JPEG: baseline, extended and progressive, Huffman coded, greyscale or
   YCbCr (or Adobe RGB), any sampling, restart markers; decoded at 1/2, 1/4
   or 1/8 size when the picture is shown at less than half its size (the
   inverse DCT of the block's lowest frequencies); a progressive picture
   keeps those coefficients a block, and a 64-bit mask of which are not zero,
   until its last scan, and has fewer of them (a smaller decode) when the
   memory is short. PNG: every colour type and depth, palettes and tRNS,
   Adam7, alpha over `bg`; zlib by miniz's tinfl. BMP: 1, 2, 4, 8, 16, 24 and
   32 bits, BI_RGB and BI_BITFIELDS. Interlaced pictures (Adam7, interlaced
   GIF) are decoded in bands of rows that fit the memory, once per band.
2. **Made smaller** to the size `vp_fit` gives (Veranda Web's own rule:
   `maxw` first, then `maxh`, then the tiles), never larger: each output
   pixel the mean of the source pixels it covers, parts of pixels weighted
   by how much of them it covers (integer arithmetic, rounded).
3. **Its colours**: the picture is decoded a second time. In the first pass
   its colours are counted, rounded to VERA's 4 bits a channel (a histogram
   of 4,096 cells). With `colours` or fewer, those are its palette, in the
   order they came, and each pixel is its own (a logo, a drawing). Otherwise
   median cut to `colours` boxes (the box with the most pixels cut on its
   longest side at its median), each box's colour the mean of its pixels,
   and in the second pass Floyd-Steinberg diffusion, left to right, the
   nearest colour by a weighted distance (3 R, 4 G, 2 B).
4. **Tiles**: every 8 rows, the tile row's tiles to the reply.

Only rows are ever held, never the whole picture, so it works on an ESP32
with no PSRAM. Memory: the file itself (96 KB at most, and less when the heap
is short), and for the conversion what is left of a 168 KB pool (and of what
the heap has free, less 24 KB). A picture shown 368 pixels wide needs about
30-50 KB besides its file; a progressive JPEG needs its coefficients: about
10 bytes a block at 1/8, 16 at 1/4, 40 at 1/2 (a 400 x 300 one about 46 KB).
One that does not fit is refused with status 7 and the X16 decodes it itself.

The reply goes through an 8 KB ring as it is made, so the first tile rows
are on their way while the rest are diffused. The work runs in a FreeRTOS
task of its own (12 KB of stack, on core 0), so the modem's loop goes on
serving the serial line and the other connections.
