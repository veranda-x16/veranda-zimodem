# TLS in Veranda Zimodem 1.1

Zimodem's TLS connections (`ATCS`, `ATDS`, https and gophers fetches) were
encrypted but did not check who was at the other end: the card accepted
any certificate, so someone between the card and the server (a hostile
Wi-Fi network, for example) could pose as the server and read the
passwords and keys sent through it. Veranda Zimodem 1.1 checks the
server's certificate on every TLS connection the card makes, and adds
STARTTLS, which secures a plain connection in place (mail on ports 587
and 143).

Checking is on by default. Nothing changes for the X16 program: it dials
`ATCS"host:port"` as before. A connection to a server whose certificate
is not right now fails instead of connecting.

## The commands

| command | answer | |
|---------|--------|--|
| `AT+VTLS?` | `VTLS 1.1 VERIFY=1 CLOCK=1 ROOTS=113 2026-12-03 STARTTLS`<br>`LAST 0 api.anthropic.com OK`<br>`OK` | the version, the setting, whether the clock is set, the roots and their date, then the last TLS connection's result |
| `AT+VTLS=1` | `OK` | check certificates (the default) |
| `AT+VTLS=0` | `OK` | do not check them (see below) |
| `AT+VTLS=NEXT0` | `OK` | the next `ATCS`/`ATDS` (or `AT+VTLS=STARTTLS`) alone is not checked; every other connection is checked as set |
| `AT+VTLS=NEXT1` | `OK` | that cancelled |
| `AT+VTLS=STARTTLS` | `OK`, or `TLS ERROR <code> <text>` and `ERROR` | make the current connection TLS |
| `AT+VTLS=STARTTLS,<id>` | as above | make connection `<id>` TLS |

`AT+VTLS` alone is `AT+VTLS?`. While an `AT+VTLS=NEXT0` is waiting
for its connection, the first line ends with ` NEXT0`
(`... 2026-12-03 STARTTLS NEXT0`). Stock Zimodem and Veranda Zimodem 1.0
answer `ERROR` to `AT+VTLS?`: that is how a program tells them apart.

The setting is saved like Zimodem's own: `AT+VTLS=0` lasts until the card
restarts or `ATZ`; `AT+VTLS=0` then `AT&W` keeps it (in the file
`/zveranda.txt` of the card's flash, beside Zimodem's own settings, whose
format is unchanged); `AT&F` puts checking back on.

The `LAST` line: `LAST <code> <host> <text>`, the codes below. After a
connection that was made: `LAST 0 <host> OK`, or `OK, dates not checked`
(the clock was not set yet), or `OK, not checked` (`AT+VTLS=0`), or
`OK, not checked (one connection)` (`AT+VTLS=NEXT0`). Before
any: `LAST 0 - no TLS connection yet`.

## What is checked

- **The chain**: the server's certificate must lead, through the
  intermediate certificates the server sends, to one of the roots the
  card has (below). Every signature on the way is checked. A chain is
  accepted when a root signed any certificate of it; servers that also
  send an old cross-signed copy of their root (Google Trust Services'
  "GTS Root R4" signed by the retired "GlobalSign Root CA", used by
  api.anthropic.com and api.openai.com) are accepted as a browser accepts
  them.
- **The name**: the certificate must be for the name the program dialled
  (`ATCS"api.anthropic.com:443"`: api.anthropic.com), and that name is
  sent to the server (SNI) so that it picks the right certificate. It is
  the name as dialled, not the address it resolves to. Dialling an IP
  address checks the certificate against that address, which public
  servers' certificates do not name: dial the name.
- **The dates**: every certificate of the chain, up to the one a root
  signed, must be valid now. This needs the card's clock (below).
- **The protocol**: TLS 1.2 only (the card's mbedtls 2.28 has no TLS
  1.3); TLS 1.0 and 1.1 are refused.

Not checked: revocation (no OCSP or CRL lists: a revoked certificate is
accepted until it expires), and the roots' own expiry dates (the card
keeps only each root's name and key). The card has no client
certificates.

## The clock

A certificate's dates can only be checked against the right time, and
the ESP32 starts at 1970 on every boot. Veranda Zimodem sets the ESP32's
own clock (UTC) by SNTP as soon as the card is on Wi-Fi, from the NTP
server of Zimodem's clock (`time.nist.gov` unless changed) and
`pool.ntp.org`. This is separate from Zimodem's `ATI7` clock, which keeps
local time and may be switched off; switching that off does not stop
this one.

If the first TLS connection comes before the clock is set (right after
boot), the card waits up to 4 seconds for it. If it is still not set
(no NTP reachable), the connection goes ahead with the chain and the
name checked but not the dates: it does not fail because of the clock.
`AT+VTLS?` says `CLOCK=0` then, and `LAST` says `OK, dates not checked`.

## Where the roots come from

The 113 roots are Mozilla's root store (the roots Firefox trusts for
web sites), as curl publishes it: <https://curl.se/ca/cacert.pem>,
"Certificate data from Mozilla as of: Thu Dec 3 04:12:02 2026 GMT"
(SHA-256 `e356a5219f234da64b8589947e3a6f1ed9fc0906358c8d354d804bf3c0ff2f12`).
The file is in `tools/cacert.pem`; `tools/gen_crt_bundle.py` makes
`zimodem/src/vtls/vt_roots.c` from it (each root's subject and public
key, in ESP-IDF's certificate bundle form: 51,582 bytes of the
firmware). To update the roots: download a newer `cacert.pem` into
`tools/`, run `python3 tools/gen_crt_bundle.py`, and build. `AT+VTLS?`
shows the date of the roots a card has.

## Turning checking off

For a server with a private or self-signed certificate (your own mail
server or BBS at home):

    AT+VTLS=0
    ATCS"myserver.lan:993"

and `AT+VTLS=1` afterwards. `AT&W` after `AT+VTLS=0` makes it last over a
restart.

For one connection only, `AT+VTLS=NEXT0` is better: it leaves checking on
for everything else, including a picture or a song the card fetches in
the background meanwhile (`AT+VPIC`, `AT+VCHIP`):

    AT+VTLS=NEXT0
    ATCS"capsule.example:1965"

The next `ATCS` or `ATDS` (or `AT+VTLS=STARTTLS`) is made without the
certificate check, whether it connects or not, and the one after it is
checked again. A plain `ATC` or an SSH connection (`ATCS` with a user
name) leaves it waiting. It is never saved (`AT&W`), and `ATZ`, `AT&F` and
a restart drop it; `AT+VTLS=NEXT1` cancels it. This is what a program for
servers that usually have self-signed certificates (Gemini capsules)
does before each connection. With checking off the connection is encrypted but, as in
Zimodem itself, anyone in between can pose as the server: use it only
for servers you run, on networks you trust.

## When a check fails

| code | `<text>` | |
|------|----------|--|
| 1 | no connection | no TCP connection (the name not found, refused, no answer) |
| 2 | TLS handshake failed | no common cipher, an old TLS version only, the server closed |
| 3 | certificate not trusted | not signed by a known root, or self-signed |
| 4 | certificate is for another name | not for the name dialled |
| 5 | certificate expired | |
| 6 | certificate not valid yet | (or the clock is wrong) |
| 7 | TLS handshake timed out | 20 seconds |
| 8 | not enough memory for TLS | (each TLS connection needs some 40 KB) |
| 9 | no plain connection to secure | STARTTLS: no such connection, or not a plain outgoing one |
| 10 | connection closed | |

`ATCS`/`ATDS`: a connection refused by the check prints
`TLS ERROR <code> <text>` and then Zimodem's usual `NO ANSWER`, so a
program that only looks for `CONNECT` sees a failed connection as before.
(With `ATQ1` or numeric responses, `ATV0`, the line is not printed.)
`AT+VPIC` and `AT+VCHIP` give their usual network error; `AT+VTLS?`
then shows why in its `LAST` line.

## STARTTLS

Mail servers on port 587 (SMTP submission) and 143 (IMAP) start plain;
the client asks for TLS with the protocol's own STARTTLS command, the
server says it is ready, and TLS starts on the same connection. The X16
program speaks the protocol; `AT+VTLS=STARTTLS` does the TLS part when
the server has said it is ready. The same checks apply, against the name
the connection was dialled with.

SMTP, in Zimodem's command mode (`>` the X16, `<` the card; the server's
lines arrive in the connection's packets):

    > ATC"smtp.example.com:587"
    < CONNECT 1
    <   220 smtp.example.com ESMTP
    > ATT"EHLO x16"
    < OK
    <   250-smtp.example.com
    <   250-STARTTLS
    <   250 8BITMIME
    > ATT"STARTTLS"
    < OK
    <   220 2.0.0 Ready to start TLS
    > AT+VTLS=STARTTLS
    < OK
    > ATT"EHLO x16"
    < OK
    <   250-smtp.example.com
    <   250 AUTH PLAIN LOGIN
    > ATT"AUTH PLAIN AHVzZXIAcGFzc3dvcmQ="
    ...

From `AT+VTLS=STARTTLS`'s `OK` on, everything on connection 1 is
encrypted, the password included. If the check fails, the card answers
`TLS ERROR <code> <text>` and `ERROR` and closes the connection (`NO
CARRIER`): nothing more is sent to that server. Send `AT+VTLS=STARTTLS`
only after the server's "ready" reply (`220` for SMTP, `a1 OK` for IMAP's
`a1 STARTTLS`) has been read: anything the card has received and not yet
passed on is taken as the start of the server's TLS.

IMAP is the same with `ATC"imap.example.com:143"`, `ATT"a1 STARTTLS"`,
its `a1 OK`, then `AT+VTLS=STARTTLS`. Ports 465 (SMTPS) and 993 (IMAPS)
are TLS from the start: dial them with `ATCS`.

## On a PC

`host/vtls_test` is `zimodem/src/vtls` built against a PC's mbedtls 3
(held to TLS 1.2): `make -C host test-vtls` runs its tests without a
network; with `VTLS_NET=1` it also connects to real servers (good
certificates, badssl.com's bad ones, a clock moved, STARTTLS on SMTP and
IMAP). The card's mbedtls is 2.28 and its connections go through
Zimodem's WiFiClient, which the PC build does not have.
