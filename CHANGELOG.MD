# Changelog

All notable changes to Better Internet Email are recorded here: the sending module, Better SMTP Relay (`SNBSMTPR`), and the receiving module (`SNBIEMLR`).

## [1.0.0] - 2026-10-27

First release.

### Sending: Better SMTP Relay (`SNBSMTPR`)

- Outgoing Internet mail is delivered through an authenticated relay. The module plugs into GALSMTP's export hook. GALSMTP keeps the `IN:` prefix, local delivery and incoming mail, and if relay delivery is off or a message cannot be queued, GALSMTP sends it as before.
- SMTP relay delivery on any port, using STARTTLS, TLS from the first byte ("SSL") or plain text. It logs in with CRAM-MD5, PLAIN or LOGIN and encrypts with Windows Schannel, checking the relay's certificate.
- HTTP API delivery through SMTP2GO (`/v3/email/send`), SendGrid (`/v3/mail/send`), Mailgun (`/v3/<domain>/messages`) or Brevo (`/v3/smtp/email`). Brevo accepts only certain attachment types, so any other file (ARJ, LZH, RAR, QWK and so on) is sent inside a ZIP, for example `GAME.ARJ.ZIP`.
- A fixed From address and display name for relays that require verified senders.
- Reply-To can be automatic (the user's own address when a fixed From address is used), a fixed address, or none.
- "Hold mail when relay off": with this on, GALSMTP never sends Internet mail directly. Mail waits in the queue while the relay is off, and a message that cannot be queued is refused with an error.
- Messages are converted for modern mail readers: CP437 to UTF-8, ANSI codes removed, RFC 2047 headers, quoted-printable bodies and MIME attachments.
- Queued mail is kept in a folder (`SNBSMTPR\`) and survives restarts. Failed sends are retried on a set interval, and undeliverable mail comes back to the sender as a BBS message.
- Connection, encryption and login problems are always "try again later", so a settings mistake only delays mail and never bounces it.
- Settings are changed online in the Sysop editor, on two 24-line pages. Choice settings list their numbered choices, `?` and `H` give help, and the editor also has commands to send a test message, list the queue and retry now.
- Audit Trail entries, plus an optional transcript log (`SNBSMTPR.LOG`) with passwords and keys masked.

### Receiving: Better Internet Email (`SNBIEMLR`)

- Checks a catch-all mailbox over POP3 (TLS, STARTTLS or plain) on an interval you choose and puts each message into the matching user's BBS e-mail. Users are matched by GALSMTP's own rules (User-IDs, aliases, postmaster), so GALSMTP's SMTP server can stay off.
- Each message is routed by the mail host's `Received: ... for <address>` clause, so mail sent to several users of the board reaches each of them once.
- A message is deleted from the mailbox only on the check after it was imported, and message IDs are tracked, so nothing is lost or imported twice if the board stops part-way.
- Mail for unknown users is deleted. Optionally a notice goes to the Sysop, a reply goes to the sender, or both. Automatic mail never gets a reply, and at most 20 notices go out an hour.
- HTML-only mail is converted to text, every character set is converted to CP437, and terminal control codes are removed. A single attachment arrives as a file with a DOS 8.3 name, several arrive together as `ATTACHED.ZIP`, and long mail arrives in parts.
- Settings are changed online in the Sysop editor, which includes a check-now command and online help. An optional transcript log (`SNBIEMLR.LOG`) never contains the password.

### Tools

- `SBSEND` runs the relay's delivery code from the command line without a BBS. `IEFETCH` does the same for the receiver's mailbox code. `TESTS\SBTEST` and `TESTS\IETEST` test the delivery and import rules.
