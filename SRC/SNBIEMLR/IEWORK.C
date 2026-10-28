/***************************************************************************
 *                                                                         *
 *   IEWORK.C                                                              *
 *                                                                         *
 *   Better Internet Email - mail receiver (SNBIEMLR) for The Major BBS v10*
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   The mailbox worker thread (see IEWORK.H).  Built like the relay's    *
 *   SBWORK.C: one job slot guarded by a critical section; the worker     *
 *   works on its own copy, so the main thread never waits on the network.*
 *                                                                         *
 *   Why nothing is ever lost or imported twice:                          *
 *     - a message is only DELETED after the main thread has imported it   *
 *       and recorded its unique ID (DONE.LST), on a later check;          *
 *     - a message already downloaded but not yet imported is skipped;    *
 *     - the server only deletes at QUIT, so a broken connection deletes   *
 *       nothing, and the IDs stay listed for the next check.              *
 *                                                                         *
 *   No BBS SDK calls are made from this file.                             *
 *                                                                         *
 ***************************************************************************/

#include "IEWORK.H"
#include "SBUTIL.H"
#include <process.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

#define SLOT_EMPTY  0              /* no job                               */
#define SLOT_QUEUED 1              /* submitted, worker has not started    */
#define SLOT_ACTIVE 2              /* worker is checking the mailbox       */
#define SLOT_DONE   3              /* finished, waiting to be collected    */

static HANDLE thread=NULL;         /* the worker thread                    */
static HANDLE wake=NULL;           /* signalled when a job is submitted    */
static CRITICAL_SECTION lock;      /* protects everything below            */
static BOOL started=FALSE;         /* worker running?                      */
static volatile LONG stopping=0;   /* shutdown requested?                  */
static INT slotstate=SLOT_EMPTY;   /* SLOT_xxx                             */
static IEJOB slot;                 /* the one job slot                     */
static SBNET *active=NULL;         /* connection in use (for aborting)     */

typedef struct membuf {            /* a message being downloaded           */
     CHAR *data;
     size_t len;
     size_t cap;
     size_t limit;                 /*   give up beyond this many bytes     */
} MEMBUF;

static unsigned __stdcall workmain(VOID *arg);
static BOOL inlist(CHAR (*ids)[IEPOP3_UIDSZ], INT n, const CHAR *uid);
static VOID fetchone(IEJOB *job, IEPOP3 *p, const IEPOP3MSG *msg);
static BOOL tomem(VOID *ctx, const CHAR *data, INT len);
static VOID logline(VOID *ctx, const CHAR *line);

BOOL                               /*   TRUE if the worker is running      */
iewStart(VOID)                     /* start the worker thread              */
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
iewStop(                           /* stop the worker thread               */
DWORD waitms)                      /*   how long to wait for it to finish  */
{
     if (!started) {
          return;
     }
     /*
      * Ask the worker to stop; if it is waiting on a slow server, make its
      * socket fail at once so it notices.  A check cut short this way
      * deletes nothing (no QUIT is sent), so no mail can be lost.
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

BOOL                               /*   TRUE if a check is in progress or  */
iewBusy(VOID)                      /*   its result has not been collected  */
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
iewSubmit(                         /* hand a job to the worker             */
const IEJOB *job)
{
     BOOL ok=FALSE;

     if (!started) {
          return(FALSE);
     }
     EnterCriticalSection(&lock);
     if (slotstate == SLOT_EMPTY) {
          memcpy(&slot,job,sizeof(slot));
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
iewCollect(                        /* pick up a finished job               */
IEJOB *job)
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
iewWipe(                           /* erase the password from a job        */
IEJOB *job)
{
     SecureZeroMemory(job->pass,sizeof(job->pass));
}

static unsigned __stdcall
workmain(                          /* the worker thread itself             */
VOID *arg)
{
     IEJOB *job;
     SBNET n;

     (VOID)arg;
     /* the job is large (ID lists), so the private copy lives on the heap */
     if ((job=(IEJOB *)malloc(sizeof(IEJOB))) == NULL) {
          return(1);
     }
     for (;;) {
          WaitForSingleObject(wake,INFINITE);
          if (stopping) {
               break;
          }
          EnterCriticalSection(&lock);
          if (slotstate != SLOT_QUEUED) {
               LeaveCriticalSection(&lock);
               continue;
          }
          memcpy(job,&slot,sizeof(*job));
          slotstate=SLOT_ACTIVE;
          sbnetInit(&n);
          active=&n;               /* published so a shutdown can abort it */
          LeaveCriticalSection(&lock);

          if (!stopping) {
               iewRun(job,&n);
          }

          EnterCriticalSection(&lock);
          active=NULL;
          sbnetClose(&n);
          memcpy(&slot,job,sizeof(slot));
          slotstate=SLOT_DONE;
          LeaveCriticalSection(&lock);
          SecureZeroMemory(job,sizeof(*job));
          if (stopping) {
               break;
          }
     }
     free(job);
     return(0);
}

VOID
iewRun(                            /* do one mailbox check now             */
IEJOB *job,
SBNET *n)
{
     IEPOP3CFG pc;
     IEPOP3 p;
     IEPOP3MSG *list=NULL;
     FILE *log=NULL;
     INT cnt,i;

     job->ok=job->quitok=FALSE;
     job->stage[0]=job->err[0]='\0';
     job->nwaiting=job->nfetched=job->noversize=job->nbad=0;
     job->ndeleted=job->npresent=job->ndelfail=job->nnew=0;

     if (job->logfile[0] != '\0' && (log=fopen(job->logfile,"a")) != NULL) {
          CHAR stamp[64];
          time_t now=time(NULL);
          strftime(stamp,sizeof(stamp),"%Y-%m-%d %H:%M:%S",localtime(&now));
          fprintf(log,"%s Mailbox check: %s at %s port %d\n",stamp,job->user,
                  job->host,job->port);
     }
     memset(&pc,0,sizeof(pc));
     pc.host=job->host;
     pc.port=job->port;
     pc.security=job->security;
     pc.verify=job->verify;
     pc.user=job->user;
     pc.pass=job->pass;
     pc.timeout=job->timeout;
     pc.log=(log != NULL) ? logline : NULL;
     pc.logctx=log;

     if (!iepop3Open(&p,&pc,n) || (cnt=iepop3List(&p,&list)) < 0) {
          sbStrCopy(job->stage,p.stage,sizeof(job->stage));
          sbStrCopy(job->err,p.err,sizeof(job->err));
          goto done;
     }
     job->ok=TRUE;
     job->nwaiting=cnt;
     for (i=0 ; i < cnt && job->npresent < IEW_MAXIDS ; i++) {
          sbStrCopy(job->present[job->npresent++],list[i].uid,IEPOP3_UIDSZ);
     }

     /* 1. messages already imported: delete them (takes effect at QUIT) */
     for (i=0 ; i < cnt && !job->nodelete && !stopping ; i++) {
          if (inlist(job->done,job->ndone,list[i].uid)) {
               if (iepop3Dele(&p,list[i].num)) {
                    job->ndeleted++;
               }
               else if (job->ndelfail < IEW_MAXIDS) {
                    sbStrCopy(job->delfail[job->ndelfail++],list[i].uid,
                              IEPOP3_UIDSZ);
               }
          }
     }

     /* 2. new messages: download, decode and spool */
     for (i=0 ; i < cnt && !stopping ; i++) {
          if (job->nnew >= job->maxfetch || job->nnew >= IEW_MAXFETCH) {
               break;              /* the rest wait for the next check     */
          }
          if (inlist(job->done,job->ndone,list[i].uid)
           || inlist(job->held,job->nheld,list[i].uid)) {
               continue;
          }
          fetchone(job,&p,&list[i]);
          if (p.broken) {
               break;              /* connection lost                      */
          }
     }

     /* 3. QUIT: deletions happen now, and only if the server confirms */
     if (!stopping) {
          job->quitok=iepop3Quit(&p);
     }

done:
     free(list);
     if (log != NULL) {
          if (job->ok) {
               fprintf(log,"  => %d waiting, %d downloaded (%d header only),"
                       " %d failed, %d deleted%s\n\n",job->nwaiting,
                       job->nfetched,job->noversize,job->nbad,job->ndeleted,
                       job->quitok ? "" : " (not confirmed)");
          }
          else {
               fprintf(log,"  => FAILED at %s: %s\n\n",job->stage,job->err);
          }
          fclose(log);
     }
}

/*
 * Download one message, decode it and put it in the spool folder.  A
 * message larger than the limit is not downloaded: only its header is,
 * so the recipient can be told about it.
 */
static VOID
fetchone(
IEJOB *job,
IEPOP3 *p,
const IEPOP3MSG *msg)
{
     MEMBUF mb;
     IEMAIL m;
     IERDY r;
     BOOL over=(job->maxbytes > 0 && msg->size > job->maxbytes);
     INT i;

     memset(&mb,0,sizeof(mb));
     mb.limit=(job->maxbytes > 0) ? (size_t)job->maxbytes+65536 : (size_t)-1;
     if (!iepop3Retr(p,msg->num,over ? 0 : -1,tomem,&mb)) {
          free(mb.data);
          if (over || p->broken) {
               job->nbad++;
               return;
          }
          /* bigger than the server said: take just the header instead */
          memset(&mb,0,sizeof(mb));
          mb.limit=(size_t)1048576;
          over=TRUE;
          if (!iepop3Retr(p,msg->num,0,tomem,&mb)) {
               free(mb.data);
               job->nbad++;
               return;
          }
     }
     if (!iemailParse(mb.data != NULL ? mb.data : "",mb.len,job->wrapcol,&m)) {
          free(mb.data);
          iemailFree(&m);
          job->nbad++;
          return;
     }
     free(mb.data);

     memset(&r,0,sizeof(r));
     sbStrCopy(r.uid,msg->uid,sizeof(r.uid));
     r.size=msg->size;
     r.oversize=over;
     r.nrcpt=m.nrcpt;
     for (i=0 ; i < m.nrcpt ; i++) {
          sbStrCopy(r.rcpt[i],m.rcpt[i],IE_ADRSZ);
     }
     r.rcptsrc=m.rcptsrc;
     sbStrCopy(r.from,m.from,sizeof(r.from));
     sbStrCopy(r.fromname,m.fromname,sizeof(r.fromname));
     sbStrCopy(r.replyto,m.replyto,sizeof(r.replyto));
     sbStrCopy(r.retpath,m.retpath,sizeof(r.retpath));
     sbStrCopy(r.subject,m.subject,sizeof(r.subject));
     sbStrCopy(r.date,m.date,sizeof(r.date));
     sbStrCopy(r.msgid,m.msgid,sizeof(r.msgid));
     r.autogen=m.autogen;
     r.fromhtml=m.fromhtml;
     if (over) {
          /* a header-only download has no text or files to keep */
          m.textlen=0;
          for (i=0 ; i < m.natt ; i++) {
               free(m.att[i].data);
          }
          m.natt=0;
     }
     if (iespoolWrite(job->spooldir,&r,&m)) {
          job->nfetched++;
          if (over) {
               job->noversize++;
          }
          sbStrCopy(job->newsid[job->nnew++],r.sid,IESP_IDSZ);
     }
     else {
          job->nbad++;
     }
     iemailFree(&m);
}

static BOOL
inlist(
CHAR (*ids)[IEPOP3_UIDSZ],
INT n,
const CHAR *uid)
{
     INT i;

     for (i=0 ; i < n ; i++) {
          if (strcmp(ids[i],uid) == 0) {
               return(TRUE);
          }
     }
     return(FALSE);
}

static BOOL
tomem(                             /* IEWRITEFN: collect into memory       */
VOID *ctx,
const CHAR *data,
INT len)
{
     MEMBUF *mb=(MEMBUF *)ctx;

     if (mb->len+(size_t)len > mb->limit) {
          return(FALSE);           /* larger than allowed: stop keeping it */
     }
     if (mb->len+(size_t)len+1 > mb->cap) {
          size_t cap=(mb->cap == 0) ? 65536 : mb->cap*2;
          CHAR *bigger;
          while (cap < mb->len+(size_t)len+1) {
               cap*=2;
          }
          if ((bigger=(CHAR *)realloc(mb->data,cap)) == NULL) {
               return(FALSE);
          }
          mb->data=bigger;
          mb->cap=cap;
     }
     memcpy(&mb->data[mb->len],data,len);
     mb->len+=(size_t)len;
     mb->data[mb->len]='\0';
     return(TRUE);
}

static VOID
logline(                           /* one transcript line into the log     */
VOID *ctx,
const CHAR *line)
{
     fprintf((FILE *)ctx,"  %s\n",line);
}
