/***************************************************************************
 *                                                                         *
 *   SBSMTP.H                                                              *
 *                                                                         *
 *   Better SMTP Relay (SNBSMTPR) for The Major BBS v10                    *
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   SMTP submission client: delivers one message to one recipient        *
 *   through an authenticated relay (SMTP2GO, SendGrid, and so on).        *
 *                                                                         *
 *   Worker-thread only: no BBS SDK calls are made from this code.         *
 *                                                                         *
 ***************************************************************************/

#ifndef SBSMTP_H
#define SBSMTP_H

#include "SBNET.H"

#ifdef __cplusplus
extern "C" {
#endif

                                   /* connection security modes            */
#define SBSEC_NONE      0          /*   plain text (no encryption)         */
#define SBSEC_STARTTLS  1          /*   plain connect, then upgrade to TLS */
#define SBSEC_TLS       2          /*   TLS from the first byte ("SSL")    */

                                   /* delivery outcome                     */
#define SBR_OK          0          /*   accepted by the relay              */
#define SBR_TEMP        1          /*   failed for now; try again later    */
#define SBR_PERM        2          /*   rejected for good; return to sender*/

#define SBR_TEXTSZ      256        /* room for the server's reply text     */

typedef VOID                       /* transcript callback: one line of the */
(*SBLOGFN)(                        /* conversation, already made safe      */
VOID *ctx,                         /*   (passwords are masked)             */
const CHAR *line);

typedef INT                        /*   bytes read, 0 at end, -1 on error  */
(*SBREADFN)(                       /* message source callback              */
VOID *ctx,
CHAR *buf,
INT max);

typedef struct sbsmtpcfg {         /* how to reach and log in to the relay */
     const CHAR *host;             /*   relay host name                    */
     INT port;                     /*   relay TCP port                     */
     INT security;                 /*   SBSEC_xxx                          */
     BOOL verify;                  /*   verify the relay's certificate?    */
     const CHAR *user;             /*   login name ("" = no login)         */
     const CHAR *pass;             /*   password                           */
     const CHAR *helo;             /*   our name, sent in EHLO             */
     INT timeout;                  /*   seconds to wait for each step      */
     SBLOGFN log;                  /*   transcript callback (may be NULL)  */
     VOID *logctx;                 /*   context for the transcript callback*/
} SBSMTPCFG;

typedef struct sbresult {          /* what happened                        */
     INT status;                   /*   SBR_xxx                            */
     INT code;                     /*   last SMTP reply code (0 = none)    */
     CHAR stage[16];               /*   step that decided the outcome      */
     CHAR text[SBR_TEXTSZ];        /*   explanation / server reply         */
     CHAR tlsinfo[SBNET_INFOSZ];   /*   negotiated TLS version, if any     */
     CHAR authmech[16];            /*   login method used, if any          */
} SBRESULT;

VOID
sbsmtpSend(                        /* deliver one message via SMTP         */
const SBSMTPCFG *cfg,              /*   relay settings                     */
SBNET *n,                          /*   connection (caller-owned so another*/
                                   /*   thread can sbnetAbort() it)        */
const CHAR *from,                  /*   envelope sender, NULL = test login */
                                   /*   only (connect, TLS, AUTH, QUIT)    */
const CHAR *to,                    /*   envelope recipient                 */
SBREADFN rd,                       /*   reads the RFC 5322 message (CRLF)  */
VOID *rdctx,                       /*   context for rd                     */
LONG size,                         /*   message size in bytes (0=unknown)  */
SBRESULT *res);                    /*   outcome                            */

#ifdef __cplusplus
}
#endif

#endif /* SBSMTP_H */
