# Better Internet Email — Technical Notes

# Relay (SNBSMTPR)

How the module is put together, for anyone maintaining or extending it.

---

## Architecture

```
 user writes IN:x@y
        |
   GME exporter ---> GALSMTP smtsnd()
                         |
                         | hookHandleExp(): offers the message to export hooks
                         v
                  SNBSMTPR sbhook()            main thread, quick file work only
                  - declines (GALSMTP sends) if off / unconfigured / local / error
                  - else writes SNBSMTPR\xxxxxxxx.TXT/.ATT/.QUE, returns GMEOK
                         |
                   in-memory queue
                         |
          rtkick timer every 2 s: tick()       main thread
          - collect(): result of the finished job -> done / retry / return
          - dispatch(): next due message -> copy into an SBJOB -> worker
                         |
                  SBWORK worker thread         no SDK calls at all
                  - SMTP: sbmailBuildMime() -> sbsmtpSend() -> SBNET (Winsock+Schannel)
                  - API:  sbapiSend()  (WinHTTP, JSON)
                  - optional transcript -> SNBSMTPR.LOG
```

### Source files

| File | Thread | Purpose |
|---|---|---|
| `SNBSMTPR.C` | main | Module init and shutdown, GALSMTP export hook, queue, timer, retries, returned mail, settings record, Sysop editor |
| `SBWORK.C` | worker | Worker thread and its single job slot |
| `SBSMTP.C` | worker | SMTP submission client: EHLO, STARTTLS, AUTH, MAIL/RCPT/DATA, failure classes |
| `SBNET.C` | worker | Blocking TCP with timeouts; Schannel TLS (implicit and STARTTLS) |
| `SBAPI.C` | worker | SMTP2GO `/v3/email/send`, SendGrid `/v3/mail/send`, Mailgun `/v3/<domain>/messages` and Brevo `/v3/smtp/email` over WinHTTP |
| `SBMAIL.C` | both | CP437 to UTF-8, ANSI stripping, RFC 5322 date and Message-ID, MIME building |
| `SBUTIL.C` | both | Base64, HMAC-MD5 (CRAM-MD5), bounded string copies |
| `SBPOLICY.C` | main | Who sends each message (this module, GALSMTP, or nobody) and the Reply-To rule, (kept SDK-free so `TESTS\SBTEST` can check it) |
| `SBVER.H` | — | The single version number (C code and the `.RC`) |

Files marked *worker* include no SDK headers, so they cannot call the BBS by accident. The same files build into `TOOLS\SBSEND.EXE`.

---

## Integration with GALSMTP

GALSMTP's exporter vector `smtsnd()` (WG 3.3 SDK source `SRC\icsrc\galsmtp\SMTPSEND.C:457`) calls `hookHandleExp()` (`SMTPUTIL.C:721`) before it writes its own queue file. That runs every hook registered with `smtpHook(SMTPHOOK_EXPORT, fn, priority)`. A hook that returns TRUE with `*pRet != GMEAGAIN` stops GALSMTP, and `smtsnd()` returns that status to GME. `smtpHook` is exported by the v10 `GALSMTP_LIB.LIB` (ordinal 26).

The hook's signature must match `smtphook_export` in `SMTPEXP.H` exactly:

```c
GBOOL hook(INT *pRet, struct message *pMsg, CHAR const **pTo,
           CHAR const **pAtt, CHAR **pText, size_t TextBufSize);
```

- `*pTo` is the bare Internet address (no `IN:` prefix).
- `*pAtt` is the attachment file GME stored for the exporter. After returning GMEOK the module owns that file; it is **moved** into the queue folder.
- `*pText` is the CP437 message text, lines separated by CR.

What the hook does is decided by `sbHookAction()` / `sbQueueFailAction()` in `SBPOLICY.C`:

| Situation | Hold mail = NO (default) | Hold mail = YES |
|---|---|---|
| Recipient is one of the BBS's own hosts (`ourHost()`) | GALSMTP (local delivery) | GALSMTP (local delivery) |
| Relay off, not configured, or module not running | GALSMTP sends directly | Queued; waits for the relay |
| Address the relay cannot take (no `@`, too long) | GALSMTP | Refused (`*pRet=GMEERR`) |
| Normal Internet address, relay ready | Queued | Queued |
| Queueing fails (folder not writable, out of memory) | GALSMTP sends directly | Refused (`*pRet=GMEERR`) |

"GALSMTP" means the hook returns FALSE and GALSMTP queues and sends the message itself. A refused message is sent by no one: the hook returns TRUE with `GMEERR`, GME reports the failure, and the attachment GME handed over is deleted (as GALSMTP does on its own errors).

`TESTS\SBTEST.C` checks every combination, plus the two invariants directly: with hold on, Internet mail is never handed to GALSMTP; with hold off, nothing is ever refused.

GALSMTP only registers its `IN:` exporter when its outbound sender is on (`SMTPONL`, `SMTPSEND.C:223-265`). With `SMTPONL=NO` there is no `IN:` prefix and the hook is never called, so the module cannot work; setting 22 is the way to stop direct sending.

The hook is registered at init regardless of module load order. On the first timer tick, when every module has loaded, the module reports in the Audit Trail if GALSMTP's outbound sender is off (`smtponl`) or MG/I is in use (`usemgi`).

### Sender address

The user's Internet address is worked out exactly as GALSMTP's own `cvtFrom()` does (`SMTPSEND.C:725`): `xltGME2Int()` first, otherwise `alsofusr(userid)` + `@` + `smtpHost()`.

- **From address blank:** envelope sender and `From:` are the user's address.
- **From address set:** envelope sender and `From:` are the fixed address and the display name is the From name template (`{USER}`, `{BBS}`). This is what relays that require verified senders need.
- **Reply-To** (`sbReplyTo()` in `SBPOLICY.C`, tested in `TESTS\SBTEST.C`): setting blank = automatic (the user's address when a fixed From address is in use, otherwise none); `NONE` = no header; an address = always that address. The API sends it as an SMTP2GO `custom_headers` entry, or as SendGrid's `reply_to`.

---

## Queue folder

`<BBS>\SNBSMTPR\`, one message per 8-hex-digit id (based on the time, made unique):

| File | Written by | Content |
|---|---|---|
| `xxxxxxxx.TXT` | hook | Message text: ANSI removed, CRLF line endings, still CP437 |
| `xxxxxxxx.ATT` | hook (move) | The attachment, if any |
| `xxxxxxxx.QUE` | hook, then timer | `name=value` lines (see below) |

`.QUE` keys: `version`, `queued`, `nexttry` (Unix time), `tries`, `bbsfrom` (BBS sender, for returned mail), `topic` (original CP437 subject), `envfrom`, `fromname`, `fromadr`, `replyto`, `to`, `subject` (UTF-8), `date`, `msgid`, `attname`, `hasatt`, `lasterr`. It is rewritten through a temporary `.QTM` file and an atomic rename, so a crash never leaves half an entry. At startup every `.QUE` is loaded; an entry without `to` or `envfrom` is skipped and left on disk for the Sysop.

The text stays CP437 on disk so returned-mail notices can quote it in the BBS's own character set. It is converted to UTF-8 only when sent (`sbmailReadBody()`).

Only the main thread writes or deletes queue files. The worker only reads `.TXT` and `.ATT`, and only for the message it is delivering.

---

## The worker

`SBWORK.C` holds one job slot guarded by a critical section: `EMPTY -> QUEUED -> ACTIVE -> DONE -> EMPTY`. The main thread copies everything the delivery needs into an `SBJOB` (settings strings, password, key, the whole `SBMAIL`), so the worker never reads module globals. The worker copies the job, delivers it, and copies the outcome back. The main thread picks it up on its next tick with `sbworkCollect()`. Passwords and keys are wiped from job copies with `SecureZeroMemory` once used.

At shutdown, `sbworkStop()` sets a stop flag, `shutdown()`s the active socket so a blocked `recv()` returns at once, and waits up to 5 seconds. A message that was being sent stays in the queue and is tried again after the restart.

---

## Delivery outcomes

`SBRESULT.status`:

| Status | Meaning | Module action |
|---|---|---|
| `SBR_OK` | Relay accepted the message (SMTP 250 after DATA; SMTP2GO API 200 with `succeeded >= 1`; SendGrid API any 2xx, normally 202; Mailgun API any 2xx, normally 200; Brevo API any 2xx, normally 201) | Delete queue files |
| `SBR_TEMP` | Try again later | `tries++`, `nexttry = now + retry interval`; returned to sender once older than the give-up time |
| `SBR_PERM` | Rejected for good | Returned to sender at once |

Classification rules:

- Connection, DNS, TLS, timeout, greeting, EHLO, STARTTLS and AUTH failures are always **temporary**: they are problems with the relay or our settings, never with the message.
- SMTP 5xx replies to `MAIL FROM`, `RCPT TO`, `DATA` or end-of-data are **permanent**; 4xx are temporary.
- For the API, any non-200 reply is **temporary**. SMTP2GO reports settings problems (bad key, key without endpoint permission) as HTTP 400, the same as real request errors, so a 400 must not bounce mail. Only an SMTP2GO 200 reply listing the message as failed is permanent. SendGrid accepts or refuses a request as a whole and reports a bad key (401), an unverified sender (403) and request errors (400) the same way, so every SendGrid failure is temporary. Mailgun is the same: a wrong key, a sending key for another domain and a domain in the other region are all a bare `Forbidden` (401), so every Mailgun failure is temporary too. Brevo failures are temporary except a 400 "Unsupported file format", which is permanent because waiting cannot fix it; normally such files are zipped before sending, so it only fires if Brevo's list changes. An "unrecognised IP address" 401 (the account's Authorized IPs) is temporary.

---

## SMTP details (`SBSMTP.C`)

- Multi-line replies (`250-...`) are read to the last line. EHLO capabilities read: `STARTTLS`, `SIZE`, `AUTH` (also the old `AUTH=` form).
- Servers that reject EHLO get HELO (no extensions).
- STARTTLS: refused if the server does not offer it. Any unread plaintext still buffered when TLS starts is treated as an injection attempt and fails the delivery.
- AUTH order: CRAM-MD5 when the connection is not encrypted, otherwise PLAIN, then LOGIN. Transcript lines carrying credentials are logged as `********`.
- `MAIL FROM` carries `SIZE=` when the server supports it.
- DATA is dot-stuffed (RFC 5321 4.5.2) as it streams and always ends with CRLF `.` CRLF.

## TLS details (`SBNET.C`)

- `SCHANNEL_CRED` with `SCH_USE_STRONG_CRYPTO`; protocol versions are left to the Windows defaults.
- Certificate checking: `SCH_CRED_AUTO_CRED_VALIDATION` (chain plus host name via SNI). With verification off: `SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_SERVERNAME_CHECK`.
- Handshake handles `SEC_E_INCOMPLETE_MESSAGE`, `SECBUFFER_EXTRA`, `SEC_I_INCOMPLETE_CREDENTIALS` (continues without a client certificate) and post-handshake `SEC_I_RENEGOTIATE`.
- Close sends a TLS `close_notify` before closing the socket.
- Connect is non-blocking with `select()` for the timeout, then blocking with `SO_RCVTIMEO`/`SO_SNDTIMEO`. Every address from `getaddrinfo()` (IPv4 and IPv6) is tried.

## Message format (`SBMAIL.C`)

- Headers: `From` (quoted display name, or RFC 2047 `=?UTF-8?B?...?=` when not ASCII), `To`, optional `Reply-To`, `Subject` (RFC 2047 when needed, split without breaking UTF-8 characters), `Date` (local time with numeric UTC offset), `Message-ID`, `MIME-Version`.
- Body: `text/plain; charset=US-ASCII`, 7bit, when the text is pure ASCII with lines up to 998 characters; otherwise `charset=UTF-8`, quoted-printable.
- Attachment: `multipart/mixed`, Base64 in 76-character lines, content type from the file extension.
- Size limits: 25 MB attachment for SMTP, 15 MB for the API.

## HTTP API (`SBAPI.C`)

`POST https://<API host>/v3/email/send`, header `X-Smtp2go-Api-Key`, JSON body: `sender` (`Name <address>`), `to[]`, `subject`, `text_body`, `custom_headers[]` (`Reply-To`), `attachments[]` (`filename`, `mimetype`, `fileblob`), `fastaccept: false`. The reply's `succeeded`, `failed`, `failures`, `email_id`, `error` and `error_code` fields are read.

SendGrid: `POST https://<API host>/v3/mail/send`, header `Authorization: Bearer <key>`, JSON body: `personalizations[0].to[0].email`, `from` (`email`, `name`), `reply_to`, `subject`, `content[0]` (`text/plain`), `attachments[]` (`content`, `filename`, `type`, `disposition`). Success is 202 with an empty body and the id in the `X-Message-Id` header; errors are `{"errors":[{"message","field","help"}]}` and the first `message` and `field` are reported. SendGrid refuses an empty `content` value (HTTP 400, checked live), so an empty message is sent as one blank line. `SBSEND.INI [sendgrid] sandbox=1` adds `mail_settings.sandbox_mode`, which validates a request without sending it (it does not check sender verification).

Mailgun: `POST https://<API host>/v3/<domain>/messages`, header `Authorization: Basic base64("api:" key)`, `multipart/form-data` body: `from` (`"Name" <address>`; the name is always quoted because Mailgun reads an unquoted comma as a second address, checked live), `to`, `subject`, `text`, `h:Reply-To`, `attachment` (a file part with its file name and type), and `o:testmode=yes` when `SBSEND.INI [mailgun] testmode=1`. The boundary is generated from the data's lengths and re-chosen until it occurs nowhere in the text or attachment. Success is 200 `{"id":"<...>","message":"Queued. Thank you."}`; errors are `{"message":"..."}`, except a 401 whose body is plain `Forbidden`, which is reported with a hint to check the key, domain and region. Mailgun refuses an empty `text` (400), so an empty message is sent as a blank line. The domain must contain only letters, digits, dots and hyphens; it goes into the URL path.

Brevo: `POST https://<API host>/v3/smtp/email`, header `api-key: <key>` (`SBSEND.INI [brevo] sandbox=1` adds `"headers":{"X-Sib-Sandbox":"drop"}` to the body; as an HTTP request header Brevo ignores it and really sends), JSON body: `sender` (`email`, `name`), `to[0].email`, `replyTo`, `subject`, `textContent`, `attachment[]` (`name`, `content`). Success is 201 `{"messageId":"<...>"}`; errors are `{"code","message"}` and both are reported. Brevo refuses blank or whitespace-only `textContent`, so a blank message is sent as "(This message has no text.)". Brevo accepts 52 attachment extensions (measured one by one in sandbox; `sbapiBrevoType()`), and anything else is wrapped by `sbZipStore()` (`SBUTIL.C`: one file, stored, CP437 name, CRC-32) and sent as `<name>.ZIP`, with a transcript line saying so. Brevo returns 201 for a sender it has not verified and deals with it after accepting, so the module cannot see that failure.

The provider is `struct sbcfg.apiprov` (a byte taken from `spare[]`; zero = SMTP2GO, so existing settings files keep their behaviour), and the Mailgun domain is `apidomain[64]`, also from `spare[]`. The sysop picks the provider through the Delivery method setting (`SMTP2GO`, `SENDGRID`, `MAILGUN` or `BREVO`), and `setprov()` moves the API host to the new provider's usual host when it was blank or still any provider's usual host. The Mailgun domain is setting 11, right after the API key. A setting's number is its position in `fields[]` (page 1 is 1-11 and page 2 is 12-22); the stored record is addressed by field offsets, so renumbering never touches `SNBSMTPR.DAT`.

## Settings editor

- **Choice settings** (`FT_YN`, `FT_METHOD`, `FT_SEC`) go to state `ST_CHOICE`: `showchoices()` prints `CHOICES` (the current value), one `CHROW` per choice (`SNBR_CHNUM`, `SNBR_CHNAME`, `SNBR_CHDESC`) and the `CHOICEP` prompt. A number picks that choice (`choicekey()`), a typed name goes through `setfield()`, ENTER keeps the value, `?` shows the help. (A plain numbered list is used rather than a full-screen form or a stepping picker because it is clearer on every terminal.)
- **Help:** each `FIELD` names its help message (`HENABLE` ... `HHOLD`, appended after `HELPMENU` at the end of the `.MSG`); `?` at a value or choice prompt shows it, `H` at the menu shows `HELPMENU`.
- **Not used:** `unused()` marks settings that do not apply to the chosen method (SMTP-only fields under an API, API fields under SMTP, the Mailgun domain under other providers); `missing()` names the first setting delivery still needs, for the status line and `configured()`.

---

## Settings record

`SNBSMTPR.DAT`: one fixed-length 1024-byte record, key 0 = `recid[16]` (`"SNBSMTPR"`), created on first run with `dfaCreateSpec()` (page size 2048, matching the `.MDF`). The struct is `#pragma pack(1)` and a compile-time check fails the build if its size drifts. New settings must be carved out of `spare[]`, with zero bytes meaning "old behaviour", and `CFGVER` handling extended; a record with an unknown version is ignored and defaults are used (the record on disk is not deleted).

The lookup key is always built in a stack buffer (DFA keys must be in writable memory). Saves use `dfaAcqEQ()` immediately followed by `dfaUpdateDup()` (or `dfaInsertDup()` on first save), which report errors instead of halting the board.

The password and API key are stored in the record as plain text, protected by the BBS directory's file permissions. They are never displayed in the editor or written to any log.

---

## Screen text and text variables

Every screen is sized for a 24-line, 80-column terminal. The settings are split over two pages (`pages[]` in `SNBSMTPR.C`, about 20 lines each); setting numbers stay the same on both. Values on the menu are cut to 42 characters so no row comes near the host's automatic wrap at the right edge, and the queue list shows at most 12 messages.

All screen text is in `SNBSMTPR.MSG` (LEVEL6 text blocks; no CNF options). Dynamic values use named text variables, all prefixed `SNBR_`:

| Variable | Used in |
|---|---|
| `SNBR_VERSION` | settings header, test message |
| `SNBR_STATUS` | settings header, queue header, retry confirmation, "more" line |
| `SNBR_PAGE` | settings header ("1 of 2: Relay connection") |
| `SNBR_ROWNUM`, `SNBR_ROWNAME`, `SNBR_ROWVAL` | settings rows, value prompt, "saved" |
| `SNBR_HINT` | value prompt, rejected value, test failure |
| `SNBR_TESTTO`, `SNBR_TESTBY` | test message confirmation and body |
| `SNBR_QTO`, `SNBR_QAGE`, `SNBR_QTRIES`, `SNBR_QERR` | queue rows |
| `SNBR_BNCTO`, `SNBR_BNCWHY`, `SNBR_BNCSUBJ` | returned-mail notice |

## Audit Trail entries

All detail text is formatted first and passed as `"%s"`, and kept under 120 characters.

| Title | When |
|---|---|
| `Better SMTP Relay` | Startup: version, relay on/off, queued count |
| `SMTP RELAY INACTIVE` | GALSMTP outbound off, or MG/I in use |
| `SMTP RELAY NOT HOOKED` / `NOT STARTED` | Hook registration or worker start failed |
| `SMTP RELAY SENT` | Delivered (if audit successes is on) |
| `SMTP RELAY RETRY` | Temporary failure (if audit failures is on) |
| `SMTP RELAY REJECTED` | Permanent failure (if audit failures is on) |
| `SMTP RELAY SETTINGS` | A Sysop changed a setting (who and which) |
| `SMTP RELAY QUEUE ERROR` | The queue folder could not be written (with hold on: the message was refused) |
| `SMTP RELAY REFUSED` | Hold on, and the address is not one the relay can take |

---

# Receiver (SNBIEMLR)

The receiving half of Better Internet Email. Its sources are in `SRC\SNBIEMLR\`; it shares `SBNET` (TLS) and `SBUTIL` with the relay and builds into its own DLL, `SNBIEMLR.DLL`.

## Architecture

```
 mail to anyone@domain ---> mail host ---> one catch-all mailbox
                                                 |
                          POP3 over TLS (995)    |
                                                 v
                  IEWORK worker thread           no SDK calls at all
                  - iepop3Open/List (IEPOP3, on SBNET)
                  - DELE the IDs in the job's "done" list
                  - RETR new messages (TOP n 0 if over the size limit)
                  - iemailParse (IEMSG/IETEXT): route, MIME, CP437
                  - iespoolWrite (IESPOOL): .TXT .HDR .ATT, then .RDY
                  - QUIT (deletions happen only now)
                                                 |
                                         SNBIEMLR\ spool folder
                                                 |
          rtkick timer every 1 s: tick()          main thread
          - collect(): note the result, prune DONE.LST, queue new .RDY files
          - dispatch(): next check due (or C pressed) -> IEJOB -> worker
          - importsome(): a few impmsg() steps per tick
              resolve(): xltInt2GME() per recipient (GALSMTP's own rules)
              impmsg() into BBS e-mail, attachment via ulname()
              no user found: delete, notices per setting 9
              done: add the ID to DONE.LST, delete the spool files
```

### Source files

| File | Thread | Purpose |
|---|---|---|
| `SNBIEMLR.C` | main | Module init and shutdown, timer, import into GME, unknown-user policy, settings record, Sysop editor |
| `IEWORK.C` | worker | Worker thread and its job slot; one mailbox check (`iewRun`) |
| `IEPOP3.C` | worker | POP3 client: CAPA, STLS, USER/PASS or AUTH PLAIN, UIDL/LIST, RETR/TOP, DELE, QUIT |
| `IEMSG.C` | worker | Header parsing, recipient routing, address lists, MIME walk, attachments |
| `IETEXT.C` | worker | Charsets to CP437, quoted-printable, Base64, RFC 2047 words, HTML to text, word wrap, 8.3 names |
| `IESPOOL.C` | both | Spool files and ID lists shared by the two threads |
| `IEVER.H` | — | The receiver's version number |

The worker-side files include no SDK headers; the same files build into `TOOLS\IEFETCH.EXE` and `TESTS\IETEST.EXE`.

## Who a message is for

The catch-all mailbox stamps every message `Delivered-To: <the catch-all>`, so that header says nothing. The mail host files one copy per recipient and names that recipient in the `for <address>` clause of the **topmost** `Received:` header (the one it added itself). That is the address used. Lower `Received:` headers were added by the sending side and are ignored, as is a `for` inside a `(comment)`.

`To:` and `Cc:` are a last resort, after `X-Original-To` / `Envelope-To` / `X-Envelope-To`: a message to two users of the board arrives as two copies that both list both users, so routing by `To:` would give each user the message twice. When `To:`/`Cc:` must be used, only addresses at the mailbox's own domain or one of the BBS's host names count, and a recent-delivery list (Message-ID and User-ID) stops a user getting a second copy.

Each address is turned into a User-ID by GALSMTP's exported `xltInt2GME()`, so User-IDs, aliases and postmaster/root/MAILER-DAEMON work exactly as they do for GALSMTP's own SMTP server. With setting 10 ("Match user names only") on, only the part before the `@` is passed, so any domain that delivers to the mailbox works. Mail to the catch-all address itself goes to the Sysop (`smtdpuid`).

## What the user reads

- `multipart/alternative`: the `text/plain` part, else `text/html` converted to text.
- `multipart/related`: the first part; pictures it embeds are skipped unless marked as attachments.
- `multipart/signed`: the signed part; the signature is skipped.
- Every other part with `Content-Disposition: attachment`, or that is not text, is an attachment. `message/rfc822` (a forwarded message) is kept as a file.
- Text is converted to Unicode with Windows' own converters (charset labels mapped to code pages; ISO-8859-1 read as Windows-1252; unlabelled or mislabelled 8-bit text taken as UTF-8 when it is valid UTF-8), typographic characters replaced, control characters removed (no ESC, so no ANSI from mail), word-wrapped, and converted to CP437 with closest-match characters.
- A BBS message carries one file: one attachment keeps its own (8.3) name; several go into `ATTACHED.ZIP` (stored, unique names inside).
- Text longer than one BBS message (`TXTLEN`) is split at line ends into "part N of M" messages, at most 50; the file goes with part 1.

## Spool folder and DONE.LST

```
SNBIEMLR\xxxxxxxx.TXT   text (CP437, LF lines)
SNBIEMLR\xxxxxxxx.HDR   original header block
SNBIEMLR\xxxxxxxx.ATT   attachment or ATTACHED.ZIP
SNBIEMLR\xxxxxxxx.RDY   key=value record, written LAST via rename
SNBIEMLR\DONE.LST       POP3 unique IDs imported, still to delete
```

The rules that keep mail from being lost or duplicated:

1. The worker spools a message and leaves it on the server.
2. The main thread imports it, appends its unique ID to `DONE.LST` (written to a temporary file and swapped in), and only then deletes the spool files.
3. The next check sends `DELE` for the IDs in its copy of `DONE.LST`; the server deletes them only when it confirms `QUIT`.
4. An ID leaves `DONE.LST` when the server confirmed its deletion, or when a complete mailbox listing no longer has it. IDs added while a check was running are kept for the next one.

At startup, `.RDY` files whose ID is already in `DONE.LST` are removed; the rest are imported.

## Unknown users

Mail for which no recipient resolves is always deleted. Setting 9 adds a notice to the Sysop, a "no such user" reply to the sender, both, or neither. A reply never goes to mail that is automatic (`Auto-Submitted`, `Precedence: bulk/junk/list`, `List-Id`, `List-Unsubscribe`, an empty `Return-Path`, MAILER-DAEMON or postmaster senders) or to the BBS's own domain; it goes to the envelope sender (`Return-Path`). All notices together are limited to 20 an hour.

## Settings record

`struct iecfg` in `SNBIEMLR.DAT`, one record keyed `SNBIEMLR`, packed and exactly 1024 bytes (checked at compile time). New settings come out of `spare[]`, and a zero byte must always mean the old behaviour. Text variables use the `SNIE_` prefix.

## Audit Trail entries

| Title | When |
|---|---|
| `BETTER INTERNET EMAIL` | Startup: version, receiving on/off, messages waiting |
| `INTERNET MAIL CHECK FAILED` | A check failed (setting 20; once, then at most hourly) |
| `INTERNET MAIL CHECK OK` | The mailbox can be reached again |
| `INTERNET MAIL NOT TAKEN` | Messages could not be downloaded or stored; retried next check |
| `INTERNET MAIL RECEIVED` | A message was imported (setting 18) |
| `INTERNET MAIL UNKNOWN USER` | Mail for no user here (setting 19) |
| `INTERNET MAIL IMPORT ERROR` | GME refused a message for one user |
| `INTERNET MAIL SETTINGS` | A Sysop changed a setting (who and which) |
| `INTERNET MAIL FILE ERROR` | `DONE.LST` could not be written |
