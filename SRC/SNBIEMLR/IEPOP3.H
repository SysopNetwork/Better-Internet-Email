/***************************************************************************
 *                                                                         *
 *   IEPOP3.H                                                              *
 *                                                                         *
 *   Better Internet Email - mail receiver (SNBIEMLR) for The Major BBS v10*
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   POP3 client (RFC 1939, RFC 2595 STLS, RFC 5034 AUTH PLAIN) used to   *
 *   collect mail from the board's catch-all mailbox.                      *
 *                                                                         *
 *   Worker-thread only: no BBS SDK calls are made from this code.         *
 *                                                                         *
 ***************************************************************************/

#ifndef IEPOP3_H
#define IEPOP3_H

#include "SBNET.H"

#ifdef __cplusplus
extern "C" {
#endif

                                   /* connection security modes            */
#define IESEC_NONE      0          /*   plain text (no encryption)         */
#define IESEC_STARTTLS  1          /*   plain connect, then STLS to TLS    */
#define IESEC_TLS       2          /*   TLS from the first byte (port 995) */

#define IEPOP3_LINESZ   1024       /* longest status line we keep          */
#define IEPOP3_UIDSZ    72         /* unique-ID room (RFC 1939: max 70)    */

typedef VOID                       /* transcript callback: one line of the */
(*IELOGFN)(                        /* conversation, already made safe      */
VOID *ctx,                         /*   (the password is masked)           */
const CHAR *line);

typedef BOOL                       /*   FALSE to give up (e.g. disk full)  */
(*IEWRITEFN)(                      /* receives message bytes as they come  */
VOID *ctx,                         /*   (CRLF lines, dot-stuffing removed) */
const CHAR *data,
INT len);

typedef struct iepop3cfg {         /* how to reach and log in to a mailbox */
     const CHAR *host;             /*   POP3 server host name              */
     INT port;                     /*   TCP port                           */
     INT security;                 /*   IESEC_xxx                          */
     BOOL verify;                  /*   verify the server's certificate?   */
     const CHAR *user;             /*   mailbox login name                 */
     const CHAR *pass;             /*   mailbox password                   */
     INT timeout;                  /*   seconds to wait for each step      */
     IELOGFN log;                  /*   transcript callback (may be NULL)  */
     VOID *logctx;                 /*   context for the transcript callback*/
} IEPOP3CFG;

typedef struct iepop3msg {         /* one message waiting in the mailbox   */
     LONG num;                     /*   message number for this session    */
     LONG size;                    /*   size in octets, as the server says */
     CHAR uid[IEPOP3_UIDSZ];       /*   unique ID, stable across sessions  */
} IEPOP3MSG;

typedef struct iepop3 {            /* one POP3 session                     */
     const IEPOP3CFG *cfg;         /*   settings it was opened with        */
     SBNET *n;                     /*   connection (caller-owned so another*/
                                   /*   thread can sbnetAbort() it)        */
     BOOL capstls;                 /*   server offers STLS                 */
     BOOL capuidl;                 /*   server offers UIDL                 */
     BOOL capplain;                /*   server offers SASL PLAIN           */
     BOOL broken;                  /*   the connection failed: give up     */
     CHAR line[IEPOP3_LINESZ];     /*   last status line received          */
     CHAR stage[16];               /*   step that failed                   */
     CHAR err[SBNET_ERRSZ];        /*   why it failed, in plain English    */
} IEPOP3;

BOOL                               /*   TRUE if logged in                  */
iepop3Open(                        /* connect, secure and log in           */
IEPOP3 *p,                         /*   session to fill in                 */
const IEPOP3CFG *cfg,              /*   mailbox settings                   */
SBNET *n);                         /*   connection (initialized)           */

INT                                /*   messages listed, -1 on failure     */
iepop3List(                        /* list waiting messages with unique IDs*/
IEPOP3 *p,                         /*   open session                       */
IEPOP3MSG **list);                 /*   receives a malloc'd array (free it)*/

BOOL                               /*   TRUE if the message was received   */
iepop3Retr(                        /* download one message (RETR or TOP)   */
IEPOP3 *p,                         /*   open session                       */
LONG num,                          /*   message number                     */
LONG toplines,                     /*   -1 = whole message (RETR), else    */
                                   /*   headers + this many body lines(TOP)*/
IEWRITEFN wr,                      /*   receives the message bytes         */
VOID *wrctx);                      /*   context for wr                     */

BOOL                               /*   TRUE if marked for deletion        */
iepop3Dele(                        /* mark one message for deletion        */
IEPOP3 *p,                         /*   open session                       */
LONG num);                         /*   message number                     */

BOOL                               /*   TRUE if the server confirmed       */
iepop3Quit(                        /* end the session; deletions take      */
IEPOP3 *p);                        /*   effect only when this succeeds     */

#ifdef __cplusplus
}
#endif

#endif /* IEPOP3_H */
