/***************************************************************************
 *                                                                         *
 *   SBWORK.C                                                              *
 *                                                                         *
 *   Better SMTP Relay (SNBSMTPR) for The Major BBS v10                    *
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   The delivery worker thread.  One job at a time:                      *
 *                                                                         *
 *     main thread                      worker thread                     *
 *     -----------                      -------------                     *
 *     sbworkSubmit(job)  --(event)-->  delivers it (SMTP or API)          *
 *     ...board keeps running...        writes the transcript log          *
 *     sbworkCollect(&job) <--------    marks the job done                 *
 *                                                                         *
 *   The job slot is protected by a critical section; the worker only     *
 *   touches its own copy of the job while delivering, so the main thread *
 *   never waits on the network.                                           *
 *                                                                         *
 *   No BBS SDK calls are made from this file.                             *
 *                                                                         *
 ***************************************************************************/

#include "SBWORK.H"
#include "SBUTIL.H"
#include <process.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

#define SLOT_EMPTY  0              /* no job                               */
#define SLOT_QUEUED 1              /* submitted, worker has not started    */
#define SLOT_ACTIVE 2              /* worker is delivering it              */
#define SLOT_DONE   3              /* finished, waiting to be collected    */

static HANDLE thread=NULL;         /* the worker thread                    */
static HANDLE wake=NULL;           /* signalled when a job is submitted    */
static CRITICAL_SECTION lock;      /* protects everything below            */
static BOOL started=FALSE;         /* worker running?                      */
static volatile LONG stopping=0;   /* shutdown requested?                  */
static INT slotstate=SLOT_EMPTY;   /* SLOT_xxx                             */
static SBJOB slot;                 /* the one job slot                     */
static SBNET *active=NULL;         /* connection in use (for aborting)     */

typedef struct logctx {            /* transcript log being written         */
     FILE *fp;
     LONG qid;
} LOGCTX;

static unsigned __stdcall workmain(VOID *arg);
static VOID deliver(SBJOB *job);
static VOID logline(VOID *ctx, const CHAR *line);
static INT readmem(VOID *ctx, CHAR *buf, INT max);

typedef struct memsrc {            /* message held in memory               */
     const CHAR *p;
     LONG pos,len;
} MEMSRC;

BOOL                               /*   TRUE if the worker is running      */
sbworkStart(VOID)                  /* start the worker thread              */
{
     unsigned tid;

     if (started) {
          return(TRUE);
     }
     InitializeCriticalSection(&lock);
     stopping=0;
     slotstate=SLOT_EMPTY;
     if ((wake=CreateEventA(NULL,FALSE,FALSE,NULL)) == NULL) {
          DeleteCriticalSection(&lock);
          return(FALSE);
     }
     thread=(HANDLE)_beginthreadex(NULL,0,workmain,NULL,0,&tid);
     if (thread == NULL) {
          CloseHandle(wake);
          wake=NULL;
          DeleteCriticalSection(&lock);
          return(FALSE);
     }
     started=TRUE;
     return(TRUE);
}

VOID
sbworkStop(                        /* stop the worker thread               */
DWORD waitms)                      /*   how long to wait for it to finish  */
{
     if (!started) {
          return;
     }
     /*
      * Ask the worker to stop, and if it is blocked on a slow relay, make
      * its socket fail at once so it notices.  A WinHTTP request cannot
      * be interrupted this way, so the wait is bounded: at shutdown the
      * process is about to exit anyway.
      */
     InterlockedExchange(&stopping,1);
     EnterCriticalSection(&lock);
     if (active != NULL) {
          sbnetAbort(active);
     }
     LeaveCriticalSection(&lock);
     SetEvent(wake);
     if (WaitForSingleObject(thread,waitms) == WAIT_OBJECT_0) {
          CloseHandle(thread);
          CloseHandle(wake);
          DeleteCriticalSection(&lock);
     }
     /* (if it did not finish, leave the handles: the thread still uses them) */
     thread=NULL;
     started=FALSE;
     SecureZeroMemory(&slot,sizeof(slot));
}

BOOL                               /*   TRUE if a job is in progress or    */
sbworkBusy(VOID)                   /*   its result has not been collected  */
{
     BOOL busy;

     if (!started) {
          return(TRUE);
     }
     EnterCriticalSection(&lock);
     busy=(slotstate != SLOT_EMPTY);
     LeaveCriticalSection(&lock);
     return(busy);
}

BOOL                               /*   FALSE if the worker is busy        */
sbworkSubmit(                      /* hand a job to the worker             */
const SBJOB *job)
{
     BOOL ok=FALSE;

     if (!started) {
          return(FALSE);
     }
     EnterCriticalSection(&lock);
     if (slotstate == SLOT_EMPTY) {
          memcpy(&slot,job,sizeof(slot));
          memset(&slot.res,0,sizeof(slot.res));
          slotstate=SLOT_QUEUED;
          ok=TRUE;
     }
     LeaveCriticalSection(&lock);
     if (ok) {
          SetEvent(wake);
     }
     return(ok);
}

BOOL                               /*   TRUE if a finished job was returned*/
sbworkCollect(                     /* pick up a finished job               */
SBJOB *job)
{
     BOOL ok=FALSE;

     if (!started) {
          return(FALSE);
     }
     EnterCriticalSection(&lock);
     if (slotstate == SLOT_DONE) {
          memcpy(job,&slot,sizeof(*job));
          SecureZeroMemory(&slot,sizeof(slot));
          slotstate=SLOT_EMPTY;
          ok=TRUE;
     }
     LeaveCriticalSection(&lock);
     return(ok);
}

VOID
sbworkWipe(                        /* erase passwords and keys from a job  */
SBJOB *job)
{
     SecureZeroMemory(job->pass,sizeof(job->pass));
     SecureZeroMemory(job->apikey,sizeof(job->apikey));
}

static unsigned __stdcall
workmain(                          /* the worker thread itself             */
VOID *arg)
{
     SBJOB job;

     (VOID)arg;
     for (;;) {
          WaitForSingleObject(wake,INFINITE);
          if (stopping) {
               break;
          }
          /* take a private copy of the job and mark the slot active */
          EnterCriticalSection(&lock);
          if (slotstate != SLOT_QUEUED) {
               LeaveCriticalSection(&lock);
               continue;
          }
          memcpy(&job,&slot,sizeof(job));
          slotstate=SLOT_ACTIVE;
          LeaveCriticalSection(&lock);

          deliver(&job);

          /* hand the outcome back */
          EnterCriticalSection(&lock);
          memcpy(&slot,&job,sizeof(slot));
          slotstate=SLOT_DONE;
          LeaveCriticalSection(&lock);
          SecureZeroMemory(&job,sizeof(job));
          if (stopping) {
               break;
          }
     }
     return(0);
}

static VOID
deliver(                           /* deliver one job (may take a while)   */
SBJOB *job)
{
     LOGCTX lc;
     SBLOGFN logfn=NULL;
     CHAR stamp[64];
     time_t now;

     /* optional transcript log, appended to (one block per attempt) */
     memset(&lc,0,sizeof(lc));
     lc.qid=job->qid;
     if (job->logfile[0] != '\0' && (lc.fp=fopen(job->logfile,"a")) != NULL) {
          time(&now);
          strftime(stamp,sizeof(stamp),"%Y-%m-%d %H:%M:%S",localtime(&now));
          fprintf(lc.fp,"%s [%08lX] To <%s> via %s\n",stamp,
                  (unsigned long)job->qid,job->mail.to,
                  job->method == SBW_API ? "HTTP API" : "SMTP");
          logfn=logline;
     }

     if (job->method == SBW_API) {
          SBAPICFG ac;

          memset(&ac,0,sizeof(ac));
          ac.provider=job->apiprov;
          ac.host=job->apihost;
          ac.key=job->apikey;
          ac.domain=job->apidomain;
          ac.timeout=job->timeout;
          ac.log=logfn;
          ac.logctx=&lc;
          sbapiSend(&ac,&job->mail,&job->res);
     }
     else {
          SBSMTPCFG sc;
          SBNET n;
          MEMSRC src;
          CHAR *mime,err[128];
          LONG len;

          memset(&job->res,0,sizeof(job->res));
          job->res.status=SBR_TEMP;
          if ((mime=sbmailBuildMime(&job->mail,&len,err,sizeof(err)))
              == NULL) {
               sbStrCopy(job->res.stage,"PREPARE",sizeof(job->res.stage));
               sbStrCopy(job->res.text,err,sizeof(job->res.text));
               if (logfn != NULL) {
                    logline(&lc,err);
               }
          }
          else {
               memset(&sc,0,sizeof(sc));
               sc.host=job->host;
               sc.port=job->port;
               sc.security=job->security;
               sc.verify=job->verify;
               sc.user=job->user;
               sc.pass=job->pass;
               sc.helo=job->helo;
               sc.timeout=job->timeout;
               sc.log=logfn;
               sc.logctx=&lc;
               src.p=mime;
               src.pos=0;
               src.len=len;
               sbnetInit(&n);

               /* publish the connection so a shutdown can abort it */
               EnterCriticalSection(&lock);
               active=&n;
               LeaveCriticalSection(&lock);
               if (!stopping) {
                    sbsmtpSend(&sc,&n,job->mail.envfrom,job->mail.to,readmem,
                               &src,len,&job->res);
               }
               EnterCriticalSection(&lock);
               active=NULL;
               LeaveCriticalSection(&lock);
               free(mime);
          }
     }

     if (lc.fp != NULL) {
          fprintf(lc.fp,"  => %s: %s\n\n",job->res.status == SBR_OK ? "OK"
                  : job->res.status == SBR_TEMP ? "TEMPORARY FAILURE"
                  : "PERMANENT FAILURE",job->res.text);
          fclose(lc.fp);
     }
}

static VOID
logline(                           /* one transcript line into the log     */
VOID *ctx,
const CHAR *line)
{
     LOGCTX *lc=(LOGCTX *)ctx;

     if (lc->fp != NULL) {
          fprintf(lc->fp,"  %s\n",line);
     }
}

static INT
readmem(                           /* message source: memory buffer        */
VOID *ctx,
CHAR *buf,
INT max)
{
     MEMSRC *s=(MEMSRC *)ctx;
     LONG left=s->len-s->pos;

     if (left > (LONG)max) {
          left=(LONG)max;
     }
     memcpy(buf,s->p+s->pos,(size_t)left);
     s->pos+=left;
     return((INT)left);
}
