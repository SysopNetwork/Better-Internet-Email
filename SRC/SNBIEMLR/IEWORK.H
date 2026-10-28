/***************************************************************************
 *                                                                         *
 *   IEWORK.H                                                              *
 *                                                                         *
 *   Better Internet Email - mail receiver (SNBIEMLR) for The Major BBS v10*
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   The mailbox worker thread.  One job is one mailbox check:            *
 *                                                                         *
 *     1. log in to the catch-all mailbox (POP3, usually TLS on 995)       *
 *     2. delete the messages the BBS has already imported                 *
 *     3. download and decode new messages into the spool folder           *
 *     4. QUIT, which is when the deletions really happen                  *
 *                                                                         *
 *   The main thread gives the worker everything it needs in the job and  *
 *   collects the result on its next timer tick.  The worker makes no BBS *
 *   SDK calls and reads no BBS globals.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef IEWORK_H
#define IEWORK_H

#include "IEPOP3.H"
#include "IESPOOL.H"

#ifdef __cplusplus
extern "C" {
#endif

#define IEW_MAXIDS      500        /* unique IDs passed either way         */
#define IEW_MAXFETCH    200        /* most messages downloaded per check   */
#define IEW_STRSZ       256        /* room for each copied setting         */

typedef struct iejob {             /* one mailbox check, self-contained    */
     /* --- settings, filled in by the main thread --- */
     CHAR host[IEW_STRSZ];         /*   POP3 server                        */
     INT port;
     INT security;                 /*   IESEC_xxx                          */
     BOOL verify;                  /*   check the server's certificate?    */
     CHAR user[IEW_STRSZ];         /*   mailbox login                      */
     CHAR pass[IEW_STRSZ];         /*   mailbox password                   */
     INT timeout;                  /*   seconds per step                   */
     CHAR spooldir[MAX_PATH];      /*   spool folder, ending in '\'        */
     CHAR logfile[MAX_PATH];       /*   transcript log ("" = no log)       */
     LONG maxbytes;                /*   larger messages: header only       */
     INT maxfetch;                 /*   most messages to download          */
     INT wrapcol;                  /*   word-wrap column (0 = none)        */
     BOOL nodelete;                /*   never delete (test tool)           */
     INT ndone;                    /*   imported: delete from the mailbox  */
     CHAR done[IEW_MAXIDS][IEPOP3_UIDSZ];
     INT nheld;                    /*   downloaded, not yet imported: skip */
     CHAR held[IEW_MAXIDS][IEPOP3_UIDSZ];

     /* --- outcome, filled in by the worker --- */
     BOOL ok;                      /*   logged in and listed the mailbox   */
     CHAR stage[16];               /*   step that failed                   */
     CHAR err[SBNET_ERRSZ];        /*   why                                */
     INT nwaiting;                 /*   messages in the mailbox            */
     INT nfetched;                 /*   downloaded into the spool now      */
     INT noversize;                /*   ...of which header only            */
     INT nbad;                     /*   could not be downloaded or stored  */
     INT ndeleted;                 /*   deletions requested                */
     BOOL quitok;                  /*   QUIT confirmed (deletions done)    */
     INT npresent;                 /*   IDs in the mailbox at this check   */
     CHAR present[IEW_MAXIDS][IEPOP3_UIDSZ];
     INT ndelfail;                 /*   IDs the server would not delete    */
     CHAR delfail[IEW_MAXIDS][IEPOP3_UIDSZ];
     INT nnew;                     /*   spool ids written                  */
     CHAR newsid[IEW_MAXFETCH][IESP_IDSZ];
} IEJOB;

BOOL                               /*   TRUE if the worker is running      */
iewStart(VOID);                    /* start the worker thread              */

VOID
iewStop(                           /* stop the worker thread               */
DWORD waitms);                     /*   how long to wait for it to finish  */

BOOL                               /*   TRUE if a check is in progress or  */
iewBusy(VOID);                     /*   its result has not been collected  */

BOOL                               /*   FALSE if the worker is busy        */
iewSubmit(                         /* hand a job to the worker             */
const IEJOB *job);                 /*   job (copied; caller may reuse it)  */

BOOL                               /*   TRUE if a finished job was returned*/
iewCollect(                        /* pick up a finished job               */
IEJOB *job);                       /*   receives the job and its outcome   */

VOID
iewRun(                            /* do one mailbox check now, on the     */
IEJOB *job,                        /*   calling thread (the worker, or the */
SBNET *n);                         /*   test tool); n is initialized       */

VOID
iewWipe(                           /* erase the password from a job        */
IEJOB *job);

#ifdef __cplusplus
}
#endif

#endif /* IEWORK_H */
