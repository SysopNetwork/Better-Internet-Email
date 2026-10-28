<div align="center">

```
           ██████╗ ███████╗████████╗████████╗███████╗██████╗
           ██╔══██╗██╔════╝╚══██╔══╝╚══██╔══╝██╔════╝██╔══██╗
           ██████╔╝█████╗     ██║      ██║   █████╗  ██████╔╝
           ██╔══██╗██╔══╝     ██║      ██║   ██╔══╝  ██╔══██╗
           ██████╔╝███████╗   ██║      ██║   ███████╗██║  ██║
           ╚═════╝ ╚══════╝   ╚═╝      ╚═╝   ╚══════╝╚═╝  ╚═╝

    ██╗███╗   ██╗████████╗███████╗██████╗ ███╗   ██╗███████╗████████╗
    ██║████╗  ██║╚══██╔══╝██╔════╝██╔══██╗████╗  ██║██╔════╝╚══██╔══╝
    ██║██╔██╗ ██║   ██║   █████╗  ██████╔╝██╔██╗ ██║█████╗     ██║
    ██║██║╚██╗██║   ██║   ██╔══╝  ██╔══██╗██║╚██╗██║██╔══╝     ██║
    ██║██║ ╚████║   ██║   ███████╗██║  ██║██║ ╚████║███████╗   ██║
    ╚═╝╚═╝  ╚═══╝   ╚═╝   ╚══════╝╚═╝  ╚═╝╚═╝  ╚═══╝╚══════╝   ╚═╝

                 ███████╗███╗   ███╗ █████╗ ██╗██╗
                 ██╔════╝████╗ ████║██╔══██╗██║██║
                 █████╗  ██╔████╔██║███████║██║██║
                 ██╔══╝  ██║╚██╔╝██║██╔══██║██║██║
                 ███████╗██║ ╚═╝ ██║██║  ██║██║███████╗
                 ╚══════╝╚═╝     ╚═╝╚═╝  ╚═╝╚═╝╚══════╝
```

*Internet e-mail that actually arrives, in both directions, with no mail server on the BBS.*

**Modern sending and receiving of Internet e-mail for The Major BBS v10.**

By **[Sysop Network](https://github.com/SysopNetwork)** — https://github.com/SysopNetwork/Better-Internet-Email

[![The Major BBS](https://img.shields.io/badge/The%20Major%20BBS-v10-blue)](https://github.com/SysopNetwork/Better-Internet-Email)
[![Language](https://img.shields.io/badge/language-C-555555?logo=c&logoColor=white)]()
[![Platform](https://img.shields.io/badge/platform-Windows%20x86%20(Win32)-lightgrey?logo=windows&logoColor=white)]()
[![License](https://img.shields.io/badge/license-MIT-blue?logo=opensourceinitiative&logoColor=white)](LICENSE)
[![Release](https://img.shields.io/github/v/release/SysopNetwork/Better-Internet-Email)](https://github.com/SysopNetwork/Better-Internet-Email/releases)

📋 **[See what's new in v1.0.0 →](CHANGELOG.MD)** · 🛠️ **[Technical reference →](TECHNICAL.MD)**

</div>

---

Direct delivery from a BBS is increasingly refused or sent to spam. Most home and hosting IP addresses are blocklisted, receiving servers expect SPF, DKIM and authenticated submission, and running your own inbound mail server means an open port 25, spam filtering and a lot of upkeep. Better Internet Email hands both jobs to a mail service that already does them well, without changing how your users write or read mail.

The package has two modules. Install either one, or both:

| Module | Name | What it does |
|---|---|---|
| **Sending** | Better SMTP Relay (`SNBSMTPR`) | Delivers your users' outgoing `IN:` mail through a relay service such as **SMTP2GO**, **SendGrid**, **Mailgun** or **Brevo**, by authenticated SMTP over TLS or by the service's HTTP API. |
| **Receiving** | Better Internet Email (`SNBIEMLR`) | Checks a catch-all mailbox at your mail host over POP3 and puts each message into the matching user's BBS e-mail. No mail server runs on the BBS. |

---

## ✨ Features

### 📤 Sending (SNBSMTPR)

| | Feature | Description |
|---|---|---|
| 🔌 | **Fits the BBS as it is** | Users keep writing to `IN:someone@example.com`. GALSMTP keeps the `IN:` prefix and local mail; this module takes over outgoing delivery only, through GALSMTP's own export hook. |
| 🛟 | **Never loses mail** | If the relay is off, not configured, or a message cannot be queued, the message goes back to GALSMTP and is sent the way it always was. |
| ⏸️ | **Relay only, if you want** | With **Hold mail when relay off**, GALSMTP never sends Internet mail directly. Mail waits in the queue while the relay is off. |
| 🔒 | **Authenticated SMTP** | STARTTLS, TLS from the first byte ("SSL") or plain text, on any port. CRAM-MD5, PLAIN or LOGIN. Never falls back to plain text silently. |
| 🌐 | **HTTP APIs** | SMTP2GO, SendGrid, Mailgun and Brevo over HTTPS with an API key. Works even where an ISP blocks mail ports. |
| ✅ | **Verified senders** | A fixed From address and name such as `{USER} via My BBS`, with the user's own address as Reply-To so answers still reach them. |
| ✉️ | **Proper Internet mail** | CP437 becomes UTF-8, ANSI codes are removed, international subjects are encoded, and attachments go out as MIME. |
| 🔁 | **Queue and retries** | The queue survives restarts, and temporary failures are retried on your schedule. Undeliverable mail comes back to the sender with the reason. |
| 🧯 | **Settings mistakes never bounce mail** | Connection, encryption and login problems always mean "try again later". |

### 📥 Receiving (SNBIEMLR)

| | Feature | Description |
|---|---|---|
| 📬 | **Catch-all mailbox** | Your mail host delivers every address at your domain to one mailbox. The module checks it over POP3 (normally TLS on port 995) as often as you choose. |
| 👤 | **GALSMTP's own user matching** | Matches by User-ID or alias, and postmaster/root/MAILER-DAEMON reach the Sysop. GALSMTP's SMTP server can stay off. |
| 🎯 | **Exactly once per user** | Routes by the mail host's `Received: ... for <address>` clause, so a message sent to two users of the board reaches each of them once. |
| 🛡️ | **Never loses mail** | A message is deleted from the mailbox only on the check after it was imported, and imported messages are tracked so nothing arrives twice. |
| ❓ | **Unknown users** | Delete silently, notify the Sysop, reply to the sender, or both. Automatic mail never gets a reply, and notices are rate-limited. |
| 📝 | **Readable on any terminal** | HTML-only mail becomes text, every character set becomes CP437, and terminal control codes are removed. Long mail arrives in parts. |
| 📎 | **Attachments** | A single attachment arrives as a file with a DOS 8.3 name. Several arrive together as `ATTACHED.ZIP`. |

### ⚙️ Both modules

| | Feature | Description |
|---|---|---|
| 🧵 | **Never slows the board** | All network work runs on a worker thread. The BBS itself only reads and writes small spool files. |
| 🔐 | **Built-in TLS** | Windows Schannel with certificate checking. There are no extra DLLs to install or keep updated. |
| 🖥️ | **Live configuration** | Every setting is changed online from the module's Sysop menu, takes effect at once, and is recorded in the Audit Trail. There are no CNF options to edit. |
| ❔ | **Online help** | `?` at any setting explains it, and `H` shows a quick start. |
| 📜 | **Transcript logs** | Optional full conversation logs for troubleshooting, with passwords and API keys masked. |

---

## 🚀 Installation

### Requirements

- The Major BBS v10, with **GALSMTP** (the stock SMTP module) installed
- **Sending:** an account with a relay service (tested with SMTP2GO, SendGrid, Mailgun and Brevo), with your sender address or domain verified there, and GALSMTP's outbound SMTP turned on (`SMTPONL=YES`)
- **Receiving:** a domain whose mail host can deliver every address to one catch-all mailbox, with POP3 access to it
- A Windows version with TLS 1.2 enabled (every currently supported version of Windows)

Both modules are 32-bit DLLs, like every Major BBS v10 module, and run normally on 64-bit Windows.

### Install

1. Download `Better-Internet-Email-v1.0.0.zip` from the [latest release](https://github.com/SysopNetwork/Better-Internet-Email/releases/latest).
2. Copy the files of each module you want into the BBS directory:
   - Sending: `SNBSMTPR.DLL`, `SNBSMTPR.MDF`, `SNBSMTPR.MSG`, `SNBSMTPR.RLN`
   - Receiving: `SNBIEMLR.DLL`, `SNBIEMLR.MDF`, `SNBIEMLR.MSG`, `SNBIEMLR.RLN`
3. In the **Menu Tree Editor**, add **Better SMTP Relay** and/or **Better Internet Email** to a menu that only Sysops can reach (each module also checks for the `SYSOP` key).
4. Restart the BBS. The Audit Trail shows each module with its version, for example `v1.0.0 loaded`.

Both modules start **switched off**, so nothing changes until you configure them and turn them on. On first run each creates its settings file (`SNBSMTPR.DAT`, `SNBIEMLR.DAT`) and spool folder (`SNBSMTPR\`, `SNBIEMLR\`).

GALSMTP's outbound SMTP must stay **on** (`SMTPONL=YES`) for the relay: GALSMTP only offers outgoing mail to the module while its own sender is enabled. To stop GALSMTP from ever sending directly, use the relay's setting 22 instead.

---

## ⚙️ Configuration

Enter a module from its menu. Settings are on two pages so each screen fits a 24-line terminal; press `N` to switch. Type any setting's number, from either page, to change it. Blank input keeps the current value, and `-` clears a text setting. Settings with a fixed set of values list their choices, numbered, each with a short description.

### 📤 Sending: Better SMTP Relay

| # | Setting | Default | Notes |
|---|---|---|---|
| 1 | Relay delivery enabled | NO | Turn on once the rest is set up. While off, GALSMTP sends mail itself. |
| 2 | Delivery method | SMTP | `SMTP`, or one of the HTTP APIs: `SMTP2GO`, `SENDGRID`, `MAILGUN` or `BREVO`. `API` also selects SMTP2GO. |
| 3 | SMTP relay host | (blank) | e.g. `mail.smtp2go.com` |
| 4 | SMTP relay port | 587 | Whatever your relay documents for the security mode below. |
| 5 | SMTP security | STARTTLS | `NONE`, `STARTTLS`, or `TLS` (also accepted as `SSL`). |
| 6 | Verify TLS certificate | YES | Leave on. Turn off only to diagnose certificate problems. |
| 7 | SMTP user name | (blank) | Relay login. Blank means no login. |
| 8 | SMTP password | (not set) | Never displayed. |
| 9 | API host | `api.smtp2go.com` | Follows the provider chosen in setting 2 unless you have typed in your own. Regional hosts also work: SMTP2GO's `us-api`, `eu-api` and `au-api`, SendGrid's `api.eu.sendgrid.com`, and Mailgun's `api.eu.mailgun.net`. |
| 10 | API key | (not set) | Never displayed. |
| 11 | Mailgun domain | (blank) | Mailgun only: your sending domain as set up in Mailgun (e.g. `mg.yourbbs.example`). |
| 12 | From address | (blank) | A sender address your relay has verified. Blank sends each message from the user's own BBS address (your BBS's domain must then be verified with the relay). |
| 13 | From name | `{USER}` | Display name. `{USER}` is the sender's User-ID, `{BBS}` is the BBS name. |
| 14 | Reply-To address | (automatic) | Automatic: the user's own address when a fixed From address is used, none otherwise. Enter an address to send every reply there, or `NONE` for no Reply-To header. |
| 15 | EHLO name | (blank) | The name the module introduces itself with. Blank uses the BBS's mail host name. |
| 16 | Retry interval (minutes) | 15 | Time between attempts after a temporary failure. |
| 17 | Give up after (hours) | 72 | After this long, undelivered mail is returned to the sender. |
| 18 | Timeout (seconds) | 30 | How long to wait for each step of a delivery. |
| 19 | Audit successful sends | NO | One Audit Trail line per delivered message. |
| 20 | Audit delivery failures | YES | One line per failed attempt and per returned message. |
| 21 | Transcript log file | NO | Writes `SNBSMTPR.LOG` in the BBS directory. |
| 22 | Hold mail when relay off | NO | NO: whenever the relay cannot take a message, GALSMTP sends it directly. YES: GALSMTP never sends Internet mail; it waits in the queue while the relay is off, and a message that cannot be queued is refused with an error. |

Menu commands: `N` other page, `T` send a test message through the whole delivery path, `Q` show queued mail with the last result for each, `R` retry all queued mail now, `H` quick start (`H 12` explains setting 12), `X` exit.

### 📥 Receiving: Better Internet Email

| # | Setting | Default | Notes |
|---|---|---|---|
| 1 | Receiving enabled | NO | Turn on once the mailbox is set up and `C` has checked it. |
| 2 | POP3 server | (blank) | e.g. `pop.example.com` |
| 3 | POP3 port | 995 | Usually 995 with TLS, or 110 with STARTTLS. |
| 4 | Security | TLS | `TLS`, `STARTTLS` or `NONE`. |
| 5 | Verify TLS certificate | YES | Leave on. |
| 6 | Mailbox user name | (blank) | The catch-all mailbox's login. |
| 7 | Mailbox password | (not set) | Never displayed. |
| 8 | Check every (minutes) | 5 | How often the mailbox is checked. |
| 9 | Mail for unknown users | SYSOP | `DELETE` (silently), `SYSOP` (notice to the Sysop), `SENDER` (reply to the sender) or `BOTH`. |
| 10 | Match user names only | YES | YES: only the name before the `@` counts, whatever the domain. |
| 11 | Largest message (KB) | 10240 | Larger mail is not downloaded; the user gets a short note instead. |
| 12 | Messages per check | 50 | The most messages imported on one check. |
| 13 | Sender lines at top | YES | From and Date lines above the message text. |
| 14 | Keep Internet headers | NO | Keeps the original headers for the "Internet Headers" view. |
| 15 | Key needed to receive | (everyone) | Only users with this key receive Internet mail. `-` means everyone. |
| 16 | Wrap column | 79 | Long lines are wrapped here. 0 turns wrapping off. |
| 17 | Timeout (seconds) | 60 | How long to wait for each step of a mailbox check. |
| 18 | Audit received mail | NO | One Audit Trail line per imported message. |
| 19 | Audit unknown-user mail | NO | One line per message for an unknown user. |
| 20 | Audit mailbox errors | YES | One line per failed mailbox check. |
| 21 | Transcript log file | NO | Writes `SNBIEMLR.LOG` in the BBS directory. |

Menu commands: `N` other page, `C` check the mailbox now (even with receiving off), `H` quick start, `X` exit.

---

## 📤 Relay Examples

### SMTP2GO

| Setting | Value |
|---|---|
| SMTP relay host | `mail.smtp2go.com` |
| SMTP relay port / security | `587` or `2525` with `STARTTLS`, or `465` with `TLS` |
| SMTP user name / password | your SMTP2GO SMTP user |
| From address | an address on a domain verified in SMTP2GO |

For API delivery, set **Delivery method** to `SMTP2GO` and enter an API key that is allowed to use the **email/send** endpoint. SMTP2GO's documented ports all work: plain text or STARTTLS on 2525, 8025, 587, 80 and 25, and TLS on 465, 8465 and 443.

### SendGrid

| Setting | Value |
|---|---|
| Delivery method | `SENDGRID` |
| API host | `api.sendgrid.com` (set automatically) |
| API key | a SendGrid API key with **Mail Send** permission |
| From address | an address on a domain authenticated in SendGrid, or a verified Single Sender |

SendGrid's SMTP relay works with the `SMTP` method too: host `smtp.sendgrid.net`, port `587` or `2525` with `STARTTLS` or `465` with `TLS`, user name `apikey`, and the API key as the password.

### Mailgun

| Setting | Value |
|---|---|
| Delivery method | `MAILGUN` |
| API host | `api.mailgun.net` (set automatically), or `api.eu.mailgun.net` if the domain is in Mailgun's EU region |
| API key | a Mailgun API key, or a **domain sending key** for the domain below |
| Mailgun domain (11) | the sending domain as set up in Mailgun, e.g. `mg.yourbbs.example` |
| From address | an address on that domain or its parent, e.g. `no-reply@yourbbs.example` |

### Brevo

| Setting | Value |
|---|---|
| Delivery method | `BREVO` |
| API host | `api.brevo.com` (set automatically) |
| API key | a Brevo API key (`xkeysib-...`) |
| From address | an address on a domain authenticated in Brevo, or a verified sender |

If **Authorized IPs** is on in your Brevo account, add your BBS's public IP addresses (IPv4 and IPv6) or Brevo refuses every message. Brevo only accepts certain attachment types, so any other file (ARJ, LZH, RAR, 7Z, QWK, EXE and so on) is sent inside a ZIP: `GAME.ARJ` arrives as `GAME.ARJ.ZIP`.

---

## 📥 Setting Up Receiving

1. At your domain's mail host, create one mailbox (for example `catchall@yourbbs.example`) and set it as the **catch-all** for the domain, so mail to any address that has no mailbox of its own lands there.
2. Point the domain's MX record at that mail host, if it is not already.
3. Enter the host's POP3 server, port, security, and the mailbox's user name and password (settings 2-7).
4. Press `C` to check the mailbox once and watch the result. Then set setting 1 to YES.

Mail to `<User-ID>@yourbbs.example` now reaches that user's BBS e-mail, and mail for anyone without an account is handled by setting 9. Users reply as usual with `IN:`, and the relay sends it.

---

## 🩺 Troubleshooting

- **"SMTP RELAY INACTIVE" in the Audit Trail**: GALSMTP's outbound SMTP is switched off (`SMTPONL`), or MG/I handles Internet mail on this system.
- **"server did not answer in TLS (wrong port or security mode?)"**: the port and the security mode do not match. Ports like 465 and 995 expect `TLS`; ports like 587 and 110 expect `STARTTLS`.
- **"535 Incorrect authentication data"**: wrong relay user name or password. The mail stays queued; fix the setting and use `R` to retry.
- **Mailgun "HTTP status 401: Forbidden"**: Mailgun gives the same answer for a wrong key, a sending key for a different domain, and a domain in the other region. Check settings 9, 10 and 11.
- **Brevo "unrecognised IP address"**: add the BBS's IP address under Security, Authorized IPs in Brevo, then use `R`.
- **SendGrid "The from address does not match a verified Sender Identity"**: the From address (setting 12) is not authenticated in SendGrid.
- **Received mail goes to the wrong place or nowhere**: turn on the receiver's transcript log (setting 21), press `C`, and read `SNBIEMLR.LOG`. Check that the mail host really is delivering to the catch-all mailbox.

For any problem, turn on the module's transcript log. Passwords and API keys are never written to it.

---

## 🔨 Building from Source

See [BUILDING.MD](BUILDING.MD). In short, with Visual Studio 2022 and the [MBBS v10 Module SDK](https://github.com/TheMajorBBS/MBBS-v10-module-SDK):

```
msbuild SRC\SNBSMTPR.vcxproj /p:Configuration=Release /p:Platform=Win32
msbuild SRC\SNBIEMLR\SNBIEMLR.vcxproj /p:Configuration=Release /p:Platform=Win32
TESTS\RUNTESTS.CMD
TESTS\RUNIETESTS.CMD
```

The `SBSEND` and `IEFETCH` command-line tools run each module's network code without a BBS, so you can test a relay or a mailbox from the command line.

---

## 📁 Architecture

```
Better-Internet-Email/
├── SRC/
│   ├── SNBSMTPR.C        Relay: GALSMTP hook, queue, Sysop editor (main thread)
│   ├── SBWORK.C          Relay worker thread
│   ├── SBSMTP.C          SMTP client (STARTTLS / TLS, CRAM-MD5 / PLAIN / LOGIN)
│   ├── SBAPI.C           SMTP2GO, SendGrid, Mailgun and Brevo HTTP APIs
│   ├── SBMAIL.C          MIME builder (CP437 to UTF-8, attachments)
│   ├── SBNET.C           Sockets and Schannel TLS (shared by both modules)
│   ├── SBPOLICY.C        Who sends a message: GALSMTP, the queue, or refused
│   ├── SBUTIL.C          Shared helpers (ZIP, CRC-32, Base64, strings)
│   ├── SNBSMTPR.MSG/MDF/RLN/RC
│   └── SNBIEMLR/
│       ├── SNBIEMLR.C    Receiver: timer, GME import, unknown users, Sysop editor
│       ├── IEWORK.C      Receiver worker thread
│       ├── IEPOP3.C      POP3 client (TLS / STARTTLS)
│       ├── IEMSG.C       Message parsing, routing, MIME decoding
│       ├── IETEXT.C      HTML to text, character sets to CP437
│       ├── IESPOOL.C     Spool folder between the worker and the BBS
│       └── SNBIEMLR.MSG/MDF/RLN/RC
├── TESTS/                SBTEST and IETEST unit tests
├── TOOLS/                SBSEND and IEFETCH command-line tools
├── DIST/                 Release deployables
├── BUILDING.MD           Build instructions
├── TECHNICAL.MD          How the modules work
└── CHANGELOG.MD
```

Each module runs two threads with a strict split: the module's main file is the only code that touches the BBS, and a single worker thread does all network I/O. The worker files include no SDK headers, which is also what lets them build into the stand-alone tools.

---

## 🏆 Credits

Better Internet Email is developed and maintained by [Mark Laudenbach](https://github.com/laudenbachm) at [Sysop Network](https://github.com/SysopNetwork).

Please report problems and suggestions through [GitHub Issues](https://github.com/SysopNetwork/Better-Internet-Email/issues). Include the module version from the Audit Trail and, if you can, the relevant part of the transcript log.

---

## 💖 Tips / Donations

- **Cash App:** [$laudenbachm](https://cash.app/$laudenbachm)
- **Ko-fi:** [ko-fi.com/laudenbachm](https://ko-fi.com/laudenbachm)

---

## 📄 License

MIT — Copyright (c) 2026 Sysop Network
