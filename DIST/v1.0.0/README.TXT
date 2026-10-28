BETTER INTERNET EMAIL - Version 1.0.0
Internet e-mail for The Major BBS v10
Copyright (C) 2026 Sysop Network.  Released under the MIT License.
========================================================================

This package has two modules.  Install either one, or both.

  SENDING    Better SMTP Relay (SNBSMTPR)
             Sends your users' outgoing Internet mail through a modern
             relay service (SMTP2GO, SendGrid, Mailgun, Brevo, or any
             SMTP relay with a login), by SMTP with TLS or by web API.
             Files: SNBSMTPR.DLL  SNBSMTPR.MDF  SNBSMTPR.MSG  SNBSMTPR.RLN

  RECEIVING  Better Internet Email (SNBIEMLR)
             Checks a "catch-all" mailbox at your mail host over POP3
             and puts each message into the matching user's BBS e-mail.
             No mail server runs on the BBS; GALSMTP's own SMTP server
             can stay off.
             Files: SNBIEMLR.DLL  SNBIEMLR.MDF  SNBIEMLR.MSG  SNBIEMLR.RLN

REQUIREMENTS

  - The Major BBS v10 with GALSMTP installed.
  - Sending: an account with a relay service, with your sender address
    or domain verified there, and GALSMTP's outbound SMTP turned on.
  - Receiving: a domain whose mail host can deliver every address to one
    catch-all mailbox, with POP3 access to it.

INSTALLING

  1. Copy the four files of each module you want into the BBS directory.
  2. Add "Better SMTP Relay" and/or "Better Internet Email" to a
     Sysop-only menu with the Menu Tree Editor.
  3. Restart the BBS.

  Both modules start switched OFF.  Open each from the menu (SYSOP key
  needed); H shows a quick start and ? explains any setting.

FULL DETAILS

  SNBSMTPR.RLN (sending) and SNBIEMLR.RLN (receiving), and
  https://github.com/SysopNetwork/Better-Internet-Email

SUPPORT

  Please report problems at
  https://github.com/SysopNetwork/Better-Internet-Email/issues
  with the Audit Trail lines around them.  For mailbox or relay
  problems, turn on each module's "Transcript log file" setting
  (SNBSMTPR.LOG / SNBIEMLR.LOG; passwords are never written).

Better Internet Email is developed and maintained by Mark Laudenbach at
Sysop Network.
