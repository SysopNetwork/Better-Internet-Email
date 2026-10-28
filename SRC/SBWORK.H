/***************************************************************************
 *                                                                         *
 *   SBWORK.H                                                              *
 *                                                                         *
 *   Better SMTP Relay (SNBSMTPR) for The Major BBS v10                    *
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   The delivery worker thread.                                           *
 *                                                                         *
 *   The BBS runs every user on one thread, so anything slow (DNS, TCP,   *
 *   TLS, waiting for a relay to answer) must happen elsewhere or the      *
 *   whole board would freeze while a message is sent.  The main thread    *
 *   fills in an SBJOB with copies of everything the delivery needs and    *
 *   submits it; the worker delivers it and leaves the outcome in the job  *
 *   for the main thread to collect on its next timer tick.                *
 *                                                                         *
 *   The worker makes no BBS SDK calls and reads no BBS globals.           *
 *                                                                         *
 ***************************************************************************/

#ifndef SBWORK_H
#define SBWORK_H

#include "SBSMTP.H"
#include "SBAPI.H"
#include "SBMAIL.H"

#ifdef __cplusplus
extern "C" {
#endif

#define SBW_SMTP        0          /* delivery method: SMTP relay          */
#define SBW_API         1          /* delivery method: HTTP API            */

#define SBW_STRSZ       256        /* room for each copied setting         */

typedef struct sbjob {             /* one delivery, self-contained         */
     LONG qid;                     /*   queue item this job belongs to     */
     INT method;                   /*   SBW_xxx                            */
     CHAR host[SBW_STRSZ];         /*   SMTP relay host                    */
     INT port;                     /*   SMTP relay port                    */
     INT security;                 /*   SBSEC_xxx                          */
     BOOL verify;                  /*   check the relay's certificate?     */
     CHAR user[SBW_STRSZ];         /*   SMTP login name                    */
     CHAR pass[SBW_STRSZ];         /*   SMTP password                      */
     CHAR helo[SBW_STRSZ];         /*   name sent in EHLO                  */
     INT apiprov;                  /*   API provider, SBAPI_xxx            */
     CHAR apihost[SBW_STRSZ];      /*   API host                           */
     CHAR apikey[SBW_STRSZ];       /*   API key                            */
     CHAR apidomain[SBW_STRSZ];    /*   Mailgun sending domain             */
     INT timeout;                  /*   seconds per step                   */
     CHAR logfile[MAX_PATH];       /*   transcript log ("" = no log)       */
     SBMAIL mail;                  /*   the message                        */
     SBRESULT res;                 /*   outcome, filled in by the worker   */
} SBJOB;

BOOL                               /*   TRUE if the worker is running      */
sbworkStart(VOID);                 /* start the worker thread              */

VOID
sbworkStop(                        /* stop the worker thread               */
DWORD waitms);                     /*   how long to wait for it to finish  */

BOOL                               /*   TRUE if a job is in progress or    */
sbworkBusy(VOID);                  /*   its result has not been collected  */

BOOL                               /*   FALSE if the worker is busy        */
sbworkSubmit(                      /* hand a job to the worker             */
const SBJOB *job);                 /*   job (copied; caller may reuse it)  */

BOOL                               /*   TRUE if a finished job was returned*/
sbworkCollect(                     /* pick up a finished job               */
SBJOB *job);                       /*   receives the job and its outcome   */

VOID
sbworkWipe(                        /* erase passwords and keys from a job  */
SBJOB *job);

#ifdef __cplusplus
}
#endif

#endif /* SBWORK_H */
