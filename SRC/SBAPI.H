/***************************************************************************
 *                                                                         *
 *   SBAPI.H                                                               *
 *                                                                         *
 *   Better SMTP Relay (SNBSMTPR) for The Major BBS v10                    *
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   HTTP API delivery: sends the message parts to a relay's web API      *
 *   instead of speaking SMTP.  Supported providers: SMTP2GO, SendGrid,    *
 *   Mailgun, Brevo.                                                       *
 *                                                                         *
 *   Worker-thread only: no BBS SDK calls are made from this code.         *
 *                                                                         *
 ***************************************************************************/

#ifndef SBAPI_H
#define SBAPI_H

#include "SBSMTP.H"                /* SBRESULT, SBLOGFN                    */
#include "SBMAIL.H"                /* SBMAIL                               */

#ifdef __cplusplus
extern "C" {
#endif

#define SBAPI_SMTP2GO   0          /* provider: SMTP2GO /v3/email/send     */
#define SBAPI_SENDGRID  1          /* provider: SendGrid /v3/mail/send     */
#define SBAPI_MAILGUN   2          /* provider: Mailgun /v3/<dom>/messages */
#define SBAPI_BREVO     3          /* provider: Brevo /v3/smtp/email       */
#define SBAPI_NPROV     4          /* number of providers                  */

#define SBAPI_CTYPESZ   96         /* room for a request's Content-Type    */

#define SBAPI_MAXATT    (15L*1024L*1024L) /* largest attachment we post    */

typedef struct sbapicfg {          /* how to reach the provider's API      */
     INT provider;                 /*   SBAPI_xxx                          */
     const CHAR *host;             /*   API host, e.g. "api.smtp2go.com"   */
     const CHAR *key;              /*   API key                            */
     const CHAR *domain;           /*   Mailgun sending domain             */
     INT timeout;                  /*   seconds                            */
     BOOL sandbox;                 /*   provider test mode: check, but     */
                                   /*   deliver nothing (SendGrid sandbox, */
                                   /*   Mailgun o:testmode, Brevo          */
                                   /*   "X-Sib-Sandbox":"drop" mail header)*/
     SBLOGFN log;                  /*   transcript callback (may be NULL)  */
     VOID *logctx;
} SBAPICFG;

VOID
sbapiSend(                         /* deliver one message via the HTTP API */
const SBAPICFG *cfg,               /*   provider settings                  */
const SBMAIL *m,                   /*   the message                        */
SBRESULT *res);                    /*   outcome                            */

const CHAR *                       /*   e.g. "SendGrid"                    */
sbapiName(                         /* a provider's name, for display       */
INT provider);                     /*   SBAPI_xxx                          */

const CHAR *                       /*   e.g. "api.sendgrid.com"            */
sbapiDefaultHost(                  /* a provider's usual API host          */
INT provider);                     /*   SBAPI_xxx                          */

BOOL                               /*   TRUE if Brevo takes it as it is    */
sbapiBrevoType(                    /* is this attachment type allowed?     */
const CHAR *fname);                /*   attachment file name               */

/* --- the two halves of a send, separate so they can be tested -------- */

CHAR *                             /*   malloc'd JSON, NULL on failure     */
sbapiBuildBody(                    /* the request body for a provider      */
const SBAPICFG *cfg,               /*   provider settings                  */
const SBMAIL *m,                   /*   the message                        */
size_t *len,                       /*   receives the body length           */
CHAR *ctype,                       /*   receives its Content-Type          */
SBRESULT *res);                    /*   reason, on failure                 */

VOID
sbapiJudge(                        /* decide the outcome of an API reply   */
INT provider,                      /*   SBAPI_xxx                          */
DWORD status,                      /*   HTTP status code                   */
const CHAR *resp,                  /*   reply body (may be "")             */
const CHAR *msgid,                 /*   message id header (may be "")      */
SBRESULT *res);                    /*   outcome                            */

#ifdef __cplusplus
}
#endif

#endif /* SBAPI_H */
