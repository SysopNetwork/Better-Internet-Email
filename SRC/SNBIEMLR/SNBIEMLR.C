/***************************************************************************
 *                                                                         *
 *   SNBIEMLR.C                                                            *
 *                                                                         *
 *   Better Internet Email - mail receiver (SNBIEMLR) for The Major BBS v10*
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   Brings Internet mail into users' BBS e-mail without running an       *
 *   Internet mail server on the BBS.                                      *
 *                                                                         *
 *   How it fits together                                                  *
 *   --------------------                                                  *
 *   The Sysop points every address at the board's domain to one          *
 *   "catch-all" mailbox at an ordinary mail host.  This module checks    *
 *   that mailbox over POP3 every few minutes.  Mail for user@domain goes  *
 *   into that user's BBS e-mail, found the same way GALSMTP finds local  *
 *   users (User-IDs, aliases, postmaster), with GALSMTP's own exported   *
 *   xltInt2GME().  GALSMTP's own SMTP server can stay switched off.       *
 *   Mail for names that are not users here is deleted, with notices as   *
 *   the Sysop chooses.  Outgoing mail is the relay module's job          *
 *   (SNBSMTPR); the two together are Better Internet Email.              *
 *                                                                         *
 *   Threads                                                               *
 *   -------                                                               *
 *   Everything in this file runs on the BBS's single main thread and     *
 *   only does quick work.  The slow part - connecting, TLS, downloading  *
 *   and decoding mail - runs on the worker thread (IEWORK.C), which      *
 *   never calls the BBS and leaves each message in the spool folder.     *
 *   A timer (rtkick) collects finished checks, starts new ones, and      *
 *   imports spooled messages a few at a time.                            *
 *                                                                         *
 *   Never lost, never twice                                               *
 *   -----------------------                                               *
 *   A message is deleted from the mailbox only on the check AFTER it was *
 *   imported and its unique ID written to DONE.LST.  If the board stops  *
 *   anywhere along the way, the message is either still spooled (and is *
 *   imported after the restart) or still in the mailbox.                 *
 *                                                                         *
 *   Settings live in one record in SNBIEMLR.DAT and are changed online   *
 *   by the Sysop from the module's menu.  There are no CNF options.       *
 *                                                                         *
 ***************************************************************************/

#include "IEWORK.H"                /* worker (includes Winsock first)      */
#include "SBUTIL.H"
#include "IEVER.H"
#include "gcomm.h"
#include "majorbbs.h"
#include "gme.h"
#include "smtpexp.h"
#include "cfgapi.h"
#include "SNBIEMLR.H"
#include <stddef.h>
#include <time.h>

/* ======================================================================== */
/*   Settings record                                                         */
/* ======================================================================== */

#define CFGVER       1             /* settings record layout version       */
#define CFGKEY       "SNBIEMLR"    /* key of the one settings record       */

                                   /* what happens to mail for unknown     */
                                   /* users, besides deleting it           */
#define UNM_DELETE   'D'           /*   nothing else                       */
#define UNM_SYSOP    'S'           /*   notice to the Sysop                */
#define UNM_SENDER   'R'           /*   reply to the sender                */
#define UNM_BOTH     'B'           /*   both                               */

/*
 * The settings record as stored in SNBIEMLR.DAT.  Packed to 1-byte
 * alignment so the layout never depends on compiler settings, and kept at
 * exactly 1024 bytes: new settings are carved out of spare[] so existing
 * files stay readable (zero bytes must always mean "old behaviour").
 */
#pragma pack(push,1)
struct iecfg {
     CHAR recid[16];               /*   key: "SNBIEMLR"                    */
     CHAR version;                 /*   CFGVER                             */
     CHAR enabled;                 /*   'Y' = check the mailbox            */
     CHAR security;                /*   IESEC_xxx                          */
     CHAR verify;                  /*   'Y' = check server certificates    */
     CHAR unmatched;               /*   UNM_xxx                            */
     CHAR anydomain;               /*   'Y' = match on the name only       */
     CHAR sndlines;                /*   'Y' = sender lines above the text  */
     CHAR savehdr;                 /*   'Y' = keep the Internet header     */
     CHAR auditok;                 /*   'Y' = audit each imported message  */
     CHAR auditnm;                 /*   'Y' = audit mail for unknown users */
     CHAR auditerr;                /*   'Y' = audit mailbox errors         */
     CHAR translog;                /*   'Y' = write SNBIEMLR.LOG           */
     INT port;                     /*   POP3 port                          */
     INT pollmin;                  /*   minutes between mailbox checks     */
     INT maxkb;                    /*   largest message taken, KB          */
     INT maxper;                   /*   most messages per check            */
     INT timeout;                  /*   seconds to wait for each step      */
     INT wrapcol;                  /*   word-wrap column (0 = off)         */
     CHAR host[96];                /*   POP3 server                        */
     CHAR user[128];               /*   mailbox login                      */
     CHAR pass[128];               /*   mailbox password                   */
     CHAR rcvkey[16];              /*   key needed to receive ("" = none)  */
     CHAR spare[604];              /*   room for future settings           */
};
#pragma pack(pop)

/* compile-time check: the build fails here if the record size drifts */
typedef CHAR iecfg_is_1024[(sizeof(struct iecfg) == 1024) ? 1 : -1];

static struct iecfg cfg;           /* current settings                     */
static DFAFILE *cfgbb=NULL;        /* SNBIEMLR.DAT                         */

static struct dfaSegSpec cfgsegs[1]={  /* key 0: recid, unique string      */
     {0,16,DFAST_STRING,0,'\0'}
};
static struct dfaKeySpec cfgkeys[1]={{0,1,cfgsegs}};

/* ======================================================================== */
/*   State                                                                   */
/* ======================================================================== */

#define TICKSECS     1             /* seconds between timer runs           */
#define STEPSPERTICK 8             /* import steps per timer run           */
#define MAXPARTS     50            /* longest message, in BBS messages     */
#define MAXTEXT      (2L*1024*1024)/* most text read for one message       */
#define NOTICEMAX    20            /* notices (Sysop + sender) per hour    */
#define RECENTN      256           /* recent (message, user) deliveries    */

typedef struct pend {              /* a spooled message waiting its turn   */
     CHAR sid[IESP_IDSZ];
     CHAR uid[IEPOP3_UIDSZ];
} PEND;

static PEND *pend=NULL;            /* waiting to be imported, oldest first */
static INT npend=0;
static INT pendroom=0;

static CHAR (*done)[IEPOP3_UIDSZ]=NULL;  /* imported; delete next check    */
static INT ndone=0;

/*
 * The message being imported.  One BBS message is limited to TXTLEN
 * bytes of text, so long mail goes in as several "parts"; each target
 * user gets every part, the first one with the attached file.
 */
typedef struct cur {
     BOOL active;                  /*   a message is being imported        */
     IERDY r;                      /*   its details                        */
     CHAR *text;                   /*   all text, BBS form ('\r' lines)    */
     size_t textlen;
     CHAR *appinf;                 /*   Internet header for GME, or NULL   */
     CHAR targets[IE_MAXRCPT][UIDSIZ]; /* User-IDs to deliver to          */
     INT ntargets;
     INT ti;                       /*   target being delivered to          */
     INT part;                     /*   part being delivered (0-based)     */
     INT nparts;
     size_t offs[MAXPARTS+1];      /*   where each part starts in text     */
     BOOL again;                   /*   impmsg() asked to be called again  */
     CHAR attpath[GCMAXPTH];       /*   attachment staged for GME          */
     struct message msg;           /*   message being imported             */
     INT delivered;                /*   targets that received it           */
} CUR;

static CUR cur;
static CHAR *partbuf=NULL;         /* text of the part being imported      */
static CHAR *workarea=NULL;        /* GME work area for impmsg()           */
static IEJOB *jobbuf=NULL;         /* job going to / coming from worker    */

static CHAR recent[RECENTN][IE_IDSZ+UIDSIZ+2]; /* "msgid|userid" delivered */
static INT recentpos=0;

static CHAR bbsdir[MAX_PATH];      /* BBS directory, captured at startup   */
static CHAR spooldir[MAX_PATH];    /* spool folder, with trailing '\'      */
static CHAR donepath[MAX_PATH];    /* DONE.LST                             */
static CHAR logpath[MAX_PATH];     /* transcript log file                  */

static BOOL running=FALSE;         /* initialized and not shut down        */
static BOOL checknow=FALSE;        /* Sysop asked for a check              */
static BOOL checking=FALSE;        /* a check is with the worker           */
static time_t nextcheck=0;         /* when the next check is due           */
static time_t lastcheck=0;         /* when the last check finished         */
static BOOL lastok=TRUE;           /* did it work?                         */
static CHAR lasterr[SBNET_ERRSZ];  /* if not, why                          */
static time_t lasterraudit=0;      /* last mailbox-error Audit Trail line  */
static INT lastnew=0;              /* messages the last check downloaded   */
static time_t noticehour=0;        /* start of the notice-counting hour    */
static INT noticecnt=0;            /* notices sent in that hour            */

/* ======================================================================== */
/*   Text variables (named values usable in SNBIEMLR.MSG text)              */
/* ======================================================================== */

static CHAR tvversion[32];
static CHAR tvstatus[128];
static CHAR tvrownum[8];
static CHAR tvrowname[48];
static CHAR tvrowval[112];
static CHAR tvhint[96];
static CHAR tvpage[48];
static CHAR tvchnum[8];
static CHAR tvchname[16];
static CHAR tvchdesc[64];
static CHAR tvto[160];
static CHAR tvfrom[IE_NAMESZ+IE_ADRSZ+4];
static CHAR tvsubj[IE_SUBJSZ];
static CHAR tvdate[64];
static CHAR tvsize[16];
static CHAR tvlimit[16];
static CHAR tvattname[48];
static CHAR tvpart[8];
static CHAR tvnparts[8];

static CHAR *tv_version(VOID)  { return(tvversion); }
static CHAR *tv_status(VOID)   { return(tvstatus); }
static CHAR *tv_rownum(VOID)   { return(tvrownum); }
static CHAR *tv_rowname(VOID)  { return(tvrowname); }
static CHAR *tv_rowval(VOID)   { return(tvrowval); }
static CHAR *tv_hint(VOID)     { return(tvhint); }
static CHAR *tv_page(VOID)     { return(tvpage); }
static CHAR *tv_chnum(VOID)    { return(tvchnum); }
static CHAR *tv_chname(VOID)   { return(tvchname); }
static CHAR *tv_chdesc(VOID)   { return(tvchdesc); }
static CHAR *tv_to(VOID)       { return(tvto); }
static CHAR *tv_from(VOID)     { return(tvfrom); }
static CHAR *tv_subj(VOID)     { return(tvsubj); }
static CHAR *tv_date(VOID)     { return(tvdate); }
static CHAR *tv_size(VOID)     { return(tvsize); }
static CHAR *tv_limit(VOID)    { return(tvlimit); }
static CHAR *tv_attname(VOID)  { return(tvattname); }
static CHAR *tv_part(VOID)     { return(tvpart); }
static CHAR *tv_nparts(VOID)   { return(tvnparts); }
static CHAR *tv_bbs(VOID)      { return(bbsttl); }

/* ======================================================================== */
/*   Sysop settings editor: the list of settings                            */
/* ======================================================================== */

#define FT_YN        0             /* yes/no                               */
#define FT_NUM       1             /* number in a range                    */
#define FT_STR       2             /* text                                 */
#define FT_SECRET    3             /* password: never displayed            */
#define FT_SEC       4             /* TLS, STARTTLS or NONE                */
#define FT_UNM       5             /* DELETE, SYSOP, SENDER or BOTH        */
#define FT_WRAP      6             /* 0, or a column from 40 to 200        */
#define FT_KEY       7             /* a key name, or - for none            */

typedef struct field {             /* one editable setting                 */
     const CHAR *name;             /*   label on the settings screen       */
     INT type;                     /*   FT_xxx                             */
     size_t off;                   /*   offset in struct iecfg             */
     size_t size;                  /*   size of a text field               */
     INT min,max;                  /*   range of a number                  */
     const CHAR *hint;             /*   what may be entered                */
     INT help;                     /*   help message (? at its prompt)     */
} FIELD;

#define F(n,t,m,lo,hi,h,hm) {n,t,offsetof(struct iecfg,m), \
                             sizeof(((struct iecfg *)0)->m),lo,hi,h,hm}

/*
 * The settings, in the order they are numbered and shown.  The number a
 * sysop types is the position here; the record layout does not depend on
 * it, so settings can be renumbered freely.
 */
static const FIELD fields[]={
     F("Receiving enabled",        FT_YN,    enabled,  0,0,
       "YES or NO",HENABLE),
     F("POP3 server",              FT_STR,   host,     0,0,
       "host name, e.g. pop.example.com",HHOST),
     F("POP3 port",                FT_NUM,   port,     1,65535,
       "1-65535 (usually 995)",HPORT),
     F("Security",                 FT_SEC,   security, 0,0,
       "TLS (also called SSL), STARTTLS, or NONE",HSEC),
     F("Verify TLS certificate",   FT_YN,    verify,   0,0,
       "YES (recommended) or NO",HVERIFY),
     F("Mailbox user name",        FT_STR,   user,     0,0,
       "the catch-all mailbox login, e.g. catchall@example.com",HUSER),
     F("Mailbox password",         FT_SECRET,pass,     0,0,
       "password, or - to clear",HPASS),
     F("Check every (minutes)",    FT_NUM,   pollmin,  1,1440,
       "1-1440",HPOLL),
     F("Mail for unknown users",   FT_UNM,   unmatched,0,0,
       "DELETE, SYSOP, SENDER or BOTH",HUNMATCH),
     F("Match user names only",    FT_YN,    anydomain,0,0,
       "YES (any domain) or NO (BBS host names only)",HANYDOM),
     F("Largest message (KB)",     FT_NUM,   maxkb,    16,102400,
       "16-102400",HMAXKB),
     F("Messages per check",       FT_NUM,   maxper,   1,IEW_MAXFETCH,
       "1-200",HMAXPER),
     F("Sender lines at top",      FT_YN,    sndlines, 0,0,
       "YES or NO",HSNDHDR),
     F("Keep Internet headers",    FT_YN,    savehdr,  0,0,
       "YES or NO",HSAVHDR),
     F("Key needed to receive",    FT_KEY,   rcvkey,   0,0,
       "a key name, or - for everyone",HRCVKEY),
     F("Wrap column",              FT_WRAP,  wrapcol,  0,200,
       "0 = off, or 40-200",HWRAP),
     F("Timeout (seconds)",        FT_NUM,   timeout,  10,300,
       "10-300",HTMOUT),
     F("Audit received mail",      FT_YN,    auditok,  0,0,
       "YES or NO",HAUDOK),
     F("Audit unknown-user mail",  FT_YN,    auditnm,  0,0,
       "YES or NO",HAUDNM),
     F("Audit mailbox errors",     FT_YN,    auditerr, 0,0,
       "YES or NO",HAUDERR),
     F("Transcript log file",      FT_YN,    translog, 0,0,
       "YES or NO (writes SNBIEMLR.LOG)",HTRANS)
};
#define NFIELDS ((INT)(sizeof(fields)/sizeof(fields[0])))

/*
 * Two pages, so each screen fits a 24-line terminal.  Settings keep their
 * numbers on both pages, so any number can be typed from either page.
 */
typedef struct page {
     const CHAR *title;            /*   shown under the status line        */
     const INT *flds;              /*   field indexes (0-based), in order  */
     INT n;                        /*   how many                           */
} PAGE;

static const INT pg1flds[]={0,1,2,3,4,5,6,7,8,9,10};
static const INT pg2flds[]={11,12,13,14,15,16,17,18,19,20};

static const PAGE pages[]={
     {"Mailbox",                pg1flds,(INT)(sizeof(pg1flds)/sizeof(INT))},
     {"Delivery and logging",   pg2flds,(INT)(sizeof(pg2flds)/sizeof(INT))}
};
#define NPAGES ((INT)(sizeof(pages)/sizeof(pages[0])))

#define ROWVALW      42            /* widest value shown in a settings row */
                                   /* (keeps rows clear of the host's      */
                                   /* automatic wrap near column 80)       */

                                   /* editor states (usrptr->substt)       */
#define ST_MENU      1             /*   at the settings menu               */
#define ST_VALUE     2             /*   entering a new value               */
#define ST_CHOICE    3             /*   picking one of a setting's choices */

static INT editfld[MAXNTERM];      /* setting being edited, per channel    */
static GBOOL menushown;            /* full menu (with prompt) just printed?*/
static INT curpage[MAXNTERM];      /* settings page shown, per channel     */

/* ======================================================================== */
/*   Forward declarations                                                    */
/* ======================================================================== */

static VOID tick(VOID);
static VOID collect(VOID);
static VOID dispatch(VOID);
static VOID importsome(VOID);
static BOOL loadnext(VOID);
static BOOL step(VOID);
static VOID finishcur(VOID);
static VOID dropcur(VOID);
static INT resolve(const IERDY *r, CHAR (*targets)[UIDSIZ]);
static BOOL matchone(const IERDY *r, const CHAR *addr, CHAR *userid);
static VOID buildtext(const CHAR *body, size_t bodylen);
static VOID addtext(const CHAR *s);
static VOID splitparts(VOID);
static VOID buildmsg(VOID);
static VOID unknownuser(const IERDY *r);
static BOOL noticeok(VOID);
static VOID senderfield(const IERDY *r, CHAR *dst, size_t dstsz);
static CHAR *msgtext(INT msgnum);
static VOID notifyuser(const CHAR *userid);
static BOOL isrecent(const CHAR *msgid, const CHAR *userid);
static VOID addrecent(const CHAR *msgid, const CHAR *userid);
static VOID adddone(const CHAR *uid);
static VOID savedone(VOID);
static VOID addpend(const CHAR *sid, const CHAR *uid);
static VOID loadspool(VOID);
static BOOL inids(CHAR (*ids)[IEPOP3_UIDSZ], INT n, const CHAR *uid);
static CHAR *readtext(const CHAR *path, size_t *len);
static GBOOL configured(VOID);
static const CHAR *missing(VOID);
static VOID cfgdefaults(VOID);
static VOID cfgload(VOID);
static GBOOL cfgsave(VOID);
static VOID audit(const CHAR *brief, const CHAR *fmt, ...);
static VOID setstatus(VOID);
static VOID showmenu(VOID);
static INT pageof(INT fld);
static INT nchoices(const FIELD *f);
static const CHAR *choicekey(const FIELD *f, INT i);
static const CHAR *choicedesc(const FIELD *f, INT i);
static VOID showchoices(const FIELD *f);
static VOID applyvalue(const FIELD *f, const CHAR *value);
static VOID fieldvalue(const FIELD *f, CHAR *dst, size_t dstsz);
static GBOOL setfield(const FIELD *f, const CHAR *input);

GBOOL ieentry(VOID);
VOID ieshutdown(VOID);
VOID iehangup(VOID);

/* ======================================================================== */
/*   Module registration                                                     */
/* ======================================================================== */

INT iestate;                       /* our module's state number            */
static HMCVFILE iemb=NULL;         /* SNBIEMLR.MCV                         */

struct module SNBIEMLR={           /* module interface block               */
     "",                           /*   name (filled in from the .MDF)     */
     NULL,                         /*   user logon routine                 */
     ieentry,                      /*   input routine (Sysop settings)     */
     dfsthn,                       /*   status-input routine (default)     */
     NULL,                         /*   "injoth" routine                   */
     NULL,                         /*   user logoff routine                */
     iehangup,                     /*   hangup routine                     */
     NULL,                         /*   nightly cleanup routine            */
     NULL,                         /*   delete-account routine             */
     ieshutdown                    /*   system shutdown routine            */
};

VOID EXPORT
init__snbiemlr(VOID)               /* module initialization                */
{
     CHAR msg[120];

     stzcpy(SNBIEMLR.descrp,gmdnam("SNBIEMLR.MDF"),MNMSIZ);
     iestate=register_module(&SNBIEMLR);
     iemb=opnmsg("SNBIEMLR.MCV");

     /* the working directory is the BBS directory while modules load */
     GetCurrentDirectoryA(sizeof(bbsdir),bbsdir);
     _snprintf(spooldir,sizeof(spooldir)-1,"%s\\SNBIEMLR\\",bbsdir);
     _snprintf(donepath,sizeof(donepath)-1,"%sDONE.LST",spooldir);
     _snprintf(logpath,sizeof(logpath)-1,"%s\\SNBIEMLR.LOG",bbsdir);
     CreateDirectoryA(spooldir,NULL);

     stzcpy(tvversion,IEVER_STR,sizeof(tvversion));
     register_textvar("SNIE_VERSION",tv_version);
     register_textvar("SNIE_STATUS",tv_status);
     register_textvar("SNIE_ROWNUM",tv_rownum);
     register_textvar("SNIE_ROWNAME",tv_rowname);
     register_textvar("SNIE_ROWVAL",tv_rowval);
     register_textvar("SNIE_HINT",tv_hint);
     register_textvar("SNIE_PAGE",tv_page);
     register_textvar("SNIE_CHNUM",tv_chnum);
     register_textvar("SNIE_CHNAME",tv_chname);
     register_textvar("SNIE_CHDESC",tv_chdesc);
     register_textvar("SNIE_TO",tv_to);
     register_textvar("SNIE_FROM",tv_from);
     register_textvar("SNIE_SUBJ",tv_subj);
     register_textvar("SNIE_DATE",tv_date);
     register_textvar("SNIE_SIZE",tv_size);
     register_textvar("SNIE_LIMIT",tv_limit);
     register_textvar("SNIE_ATTNAME",tv_attname);
     register_textvar("SNIE_PART",tv_part);
     register_textvar("SNIE_NPARTS",tv_nparts);
     register_textvar("SNIE_BBS",tv_bbs);

     /*
      * Settings file: created on first run only (asking Btrieve to create
      * a file that exists logs a harmless but alarming error 59).
      */
     if (GetFileAttributesA("SNBIEMLR.DAT") == INVALID_FILE_ATTRIBUTES) {
          dfaCreateSpec("SNBIEMLR.DAT",FALSE,sizeof(struct iecfg),2048,0,0,1,
                        cfgkeys,NULL);
     }
     cfgbb=dfaOpen("SNBIEMLR.DAT",(USHORT)sizeof(struct iecfg),NULL);
     cfgload();

     partbuf=(CHAR *)alczer(TXTLEN);
     workarea=(CHAR *)alczer(GMEWRKSZ);
     jobbuf=(IEJOB *)alczer(sizeof(IEJOB));
     done=(CHAR (*)[IEPOP3_UIDSZ])alczer(IEW_MAXIDS*IEPOP3_UIDSZ);
     ndone=iespoolLoadIds(donepath,done,IEW_MAXIDS);
     loadspool();

     if (!iewStart()) {
          audit("INTERNET MAIL NOT STARTED","Could not start the mailbox "
                "worker thread");
          return;
     }
     running=TRUE;
     nextcheck=time(NULL)+30;      /* first check once the board settles  */
     rtkick(TICKSECS,tick);

     _snprintf(msg,sizeof(msg)-1,"v%s loaded; receiving %s, %d to import",
               IEVER_STR,cfg.enabled == 'Y' ? "ON" : "OFF",npend);
     msg[sizeof(msg)-1]='\0';
     audit("BETTER INTERNET EMAIL","%s",msg);
}

/* ======================================================================== */
/*   The timer                                                               */
/* ======================================================================== */

static VOID
tick(VOID)
{
     if (!running) {
          return;                  /* shut down: let the timer lapse      */
     }
     collect();
     /* scheduled checks while receiving is on; C at the menu at any time */
     if (configured() && !checking && !iewBusy()
      && (checknow || (cfg.enabled == 'Y' && time(NULL) >= nextcheck))) {
          dispatch();
     }
     importsome();
     rtkick(TICKSECS,tick);
}

/*
 * Start a mailbox check.  The job carries copies of everything the worker
 * needs, including which messages to delete (imported) and which to skip
 * (downloaded, not yet imported).
 */
static VOID
dispatch(VOID)
{
     IEJOB *job=jobbuf;
     INT i;

     setmem((CHAR *)job,sizeof(*job),0);
     stzcpy(job->host,cfg.host,sizeof(job->host));
     job->port=cfg.port;
     job->security=cfg.security;
     job->verify=(cfg.verify == 'Y');
     stzcpy(job->user,cfg.user,sizeof(job->user));
     stzcpy(job->pass,cfg.pass,sizeof(job->pass));
     job->timeout=cfg.timeout;
     stzcpy(job->spooldir,spooldir,sizeof(job->spooldir));
     if (cfg.translog == 'Y') {
          stzcpy(job->logfile,logpath,sizeof(job->logfile));
     }
     job->maxbytes=(LONG)cfg.maxkb*1024L;
     job->maxfetch=cfg.maxper;
     job->wrapcol=cfg.wrapcol;
     for (i=0 ; i < ndone && i < IEW_MAXIDS ; i++) {
          stzcpy(job->done[i],done[i],IEPOP3_UIDSZ);
     }
     job->ndone=i;
     for (i=0 ; i < npend && job->nheld < IEW_MAXIDS ; i++) {
          stzcpy(job->held[job->nheld++],pend[i].uid,IEPOP3_UIDSZ);
     }
     if (cur.active && job->nheld < IEW_MAXIDS) {
          stzcpy(job->held[job->nheld++],cur.r.uid,IEPOP3_UIDSZ);
     }
     if (iewSubmit(job)) {
          checking=TRUE;
          checknow=FALSE;
     }
     iewWipe(job);
}

/*
 * Take in a finished check: note the result, forget the IDs the mailbox
 * no longer has, and queue the newly downloaded messages for import.
 */
static VOID
collect(VOID)
{
     IEJOB *job=jobbuf;
     BOOL changed=FALSE,fulllist;
     INT i,k;

     if (!iewCollect(job)) {
          return;
     }
     iewWipe(job);
     checking=FALSE;
     lastcheck=time(NULL);
     nextcheck=lastcheck+(time_t)cfg.pollmin*60;
     if (!job->ok) {
          stzcpy(lasterr,job->err,sizeof(lasterr));
          if (cfg.auditerr == 'Y'
           && (lastok || lastcheck-lasterraudit >= 3600)) {
               audit("INTERNET MAIL CHECK FAILED","%.16s: %.90s",job->stage,
                     job->err);
               lasterraudit=lastcheck;
          }
          lastok=FALSE;
          return;
     }
     if (!lastok && cfg.auditerr == 'Y') {
          audit("INTERNET MAIL CHECK OK","The mailbox can be reached again");
     }
     lastok=TRUE;
     lasterr[0]='\0';
     lastnew=job->nfetched;

     /*
      * DONE.LST: an ID this check was asked to delete is finished with
      * once the server confirmed (QUIT) or once the mailbox no longer
      * lists it.  IDs added while the check ran were not part of it.
      */
     fulllist=(job->npresent == job->nwaiting);
     for (i=0 ; i < ndone ; ) {
          BOOL asked=inids(job->done,job->ndone,done[i]);
          BOOL present=inids(job->present,job->npresent,done[i]);
          BOOL gone=FALSE;

          if (asked) {
               if (!present && fulllist) {
                    gone=TRUE;
               }
               else if (present && job->quitok
                     && !inids(job->delfail,job->ndelfail,done[i])) {
                    gone=TRUE;
               }
          }
          if (gone) {
               for (k=i ; k < ndone-1 ; k++) {
                    stzcpy(done[k],done[k+1],IEPOP3_UIDSZ);
               }
               ndone--;
               changed=TRUE;
          }
          else {
               i++;
          }
     }
     if (changed) {
          savedone();
     }

     /* newly downloaded messages join the import queue */
     for (i=0 ; i < job->nnew ; i++) {
          CHAR path[MAX_PATH];
          IERDY r;

          iespoolPath(path,spooldir,job->newsid[i],"RDY");
          if (iespoolRead(path,&r)) {
               addpend(r.sid,r.uid);
          }
     }
     if (job->nbad > 0 && cfg.auditerr == 'Y') {
          audit("INTERNET MAIL NOT TAKEN","%d message(s) could not be "
                "downloaded or stored; tried again next check",job->nbad);
     }
}

/* ======================================================================== */
/*   Importing spooled messages into BBS e-mail                             */
/* ======================================================================== */

/*
 * A few import steps per timer run, so a burst of mail never holds up
 * the board.  impmsg() may ask to be called again (GMEAGAIN); then the
 * rest waits for the next run.
 */
static VOID
importsome(VOID)
{
     INT n;

     for (n=0 ; n < STEPSPERTICK ; n++) {
          if (!cur.active && !loadnext()) {
               return;             /* nothing waiting                     */
          }
          if (!cur.active) {
               continue;           /* that one needed no import           */
          }
          if (cur.ti >= cur.ntargets) {
               finishcur();
               continue;
          }
          if (!step()) {
               return;             /* GME is busy: next timer run         */
          }
     }
}

/*
 * Start on the next spooled message: work out who gets it, and build the
 * BBS text.  Mail for nobody here is dealt with at once.
 */
static BOOL                        /*   FALSE when nothing is waiting      */
loadnext(VOID)
{
     CHAR path[MAX_PATH];
     CHAR *body=NULL;
     size_t bodylen=0;

     if (npend == 0) {
          return(FALSE);
     }
     setmem((CHAR *)&cur,sizeof(cur),0);
     iespoolPath(path,spooldir,pend[0].sid,"RDY");
     if (!iespoolRead(path,&cur.r)) {
          /* gone or damaged: nothing to import; forget it */
          if (npend > 1) {
               memmove(&pend[0],&pend[1],(npend-1)*sizeof(PEND));
          }
          npend--;
          return(TRUE);
     }
     if (npend > 1) {
          memmove(&pend[0],&pend[1],(npend-1)*sizeof(PEND));
     }
     npend--;

     cur.ntargets=resolve(&cur.r,cur.targets);
     if (cur.ntargets == 0) {
          unknownuser(&cur.r);
          adddone(cur.r.uid);
          iespoolDelete(spooldir,cur.r.sid);
          setmem((CHAR *)&cur,sizeof(cur),0);
          return(TRUE);
     }

     if (!cur.r.oversize) {
          iespoolPath(path,spooldir,cur.r.sid,"TXT");
          body=readtext(path,&bodylen);
     }
     buildtext(body,bodylen);
     free(body);
     if (cfg.savehdr == 'Y') {
          size_t hlen;
          CHAR *hdr,*s,*d;

          iespoolPath(path,spooldir,cur.r.sid,"HDR");
          if ((hdr=readtext(path,&hlen)) != NULL
           && (cur.appinf=(CHAR *)malloc(TXTLEN)) != NULL) {
               /* stored the way GALSMTP stores it: CRs removed */
               for (s=d=hdr ; *s != '\0' ; s++) {
                    if (*s != '\r') {
                         *d++=*s;
                    }
               }
               *d='\0';
               cur.appinf[0]='\0';
               if (strlen(hdr) >= (size_t)TXTLEN/2) {
                    hdr[TXTLEN/2]='\0';
               }
               cfgSetStr(SMTPSECTHDR,NULL,hdr,cur.appinf,TXTLEN);
          }
          free(hdr);
     }
     splitparts();
     cur.active=TRUE;
     return(TRUE);
}

/*
 * One impmsg() call for the current user and part.  Returns FALSE when
 * GME asks to be called again later.
 */
static BOOL
step(VOID)
{
     INT rc;
     const CHAR *att;

     if (!cur.again) {
          buildmsg();
          inigmerq(workarea);
          if (cur.part == 0 && cur.appinf != NULL) {
               gmeSetAppInfo(workarea,cur.appinf);
          }
     }
     /* no file: an empty name, exactly as GALSMTP's importer passes it */
     att=(cur.part == 0 && cur.attpath[0] != '\0') ? cur.attpath : "";
     rc=impmsg(workarea,&cur.msg,partbuf,att);
     if (rc == GMEAGAIN) {
          cur.again=TRUE;
          return(FALSE);
     }
     cur.again=FALSE;
     if (gmerqopn(workarea)) {
          clsgmerq(workarea);
     }
     switch (rc) {
     case GMEOK:
     case GMEAFWD:
     case GMERRG:
          if (cur.part == 0) {
               cur.delivered++;
               addrecent(cur.r.msgid,cur.targets[cur.ti]);
               notifyuser(cur.targets[cur.ti]);
          }
          break;
     default:
          if (att[0] != '\0') {
               DeleteFileA(att);   /* GME did not take the file           */
          }
          audit("INTERNET MAIL IMPORT ERROR","For %.30s: GME code %d",
                cur.targets[cur.ti],rc);
          cur.part=cur.nparts;     /* skip this user's other parts        */
          break;
     }
     if (++cur.part >= cur.nparts) {
          cur.part=0;
          cur.ti++;
     }
     return(TRUE);
}

/*
 * Everyone has it: record the ID (so the next check deletes it from the
 * mailbox), then remove the spool files.  In that order: if the board
 * stops in between, the message is not imported a second time.
 */
static VOID
finishcur(VOID)
{
     if (cfg.auditok == 'Y' && cur.delivered > 0) {
          audit("INTERNET MAIL RECEIVED","To %.30s from %.60s",
                cur.targets[0],cur.r.from);
     }
     adddone(cur.r.uid);
     iespoolDelete(spooldir,cur.r.sid);
     dropcur();
}

static VOID
dropcur(VOID)                      /* release the current message          */
{
     free(cur.text);
     free(cur.appinf);
     setmem((CHAR *)&cur,sizeof(cur),0);
}

/* ======================================================================== */
/*   Who gets a message                                                      */
/* ======================================================================== */

static INT                         /*   number of users found              */
resolve(                           /* the BBS users a message is for       */
const IERDY *r,
CHAR (*targets)[UIDSIZ])           /*   receives their User-IDs            */
{
     CHAR userid[MAXADR];
     INT i,j,n=0;

     for (i=0 ; i < r->nrcpt ; i++) {
          if (!matchone(r,r->rcpt[i],userid)) {
               continue;
          }
          for (j=0 ; j < n ; j++) {
               if (sameas(targets[j],userid)) {
                    break;         /* two addresses for one user: once    */
               }
          }
          if (j < n || isrecent(r->msgid,userid)) {
               continue;           /* already has it                      */
          }
          stzcpy(targets[n++],userid,UIDSIZ);
     }
     return(n);
}

/*
 * One recipient address to a User-ID, by GALSMTP's own rules (User-IDs,
 * aliases, postmaster/root/MAILER-DAEMON to the Sysop).  Mail to the
 * catch-all mailbox's own address goes to the Sysop.
 */
static BOOL                        /*   TRUE if it is a user here          */
matchone(
const IERDY *r,
const CHAR *addr,
CHAR *userid)                      /*   receives the User-ID (MAXADR)      */
{
     CHAR buf[MAXADR],from[MAXADR];
     const CHAR *at=strrchr(addr,'@');
     const CHAR *boxat=strrchr(cfg.user,'@');

     if (sameas(addr,cfg.user)) {
          stzcpy(userid,smtdpuid,UIDSIZ);
          return(TRUE);
     }
     /*
      * From To:/Cc: (no envelope information), an address is only ours if
      * its domain is the mailbox's or the BBS's own; otherwise "bob" on
      * Cc: at some other site would reach our user Bob.
      */
     if (r->rcptsrc == IERS_HEADERS && at != NULL
      && !(boxat != NULL && sameas(at,boxat)) && !ourHost(at+1)) {
          return(FALSE);
     }
     stzcpy(buf,addr,sizeof(buf));
     if (cfg.anydomain == 'Y' && (at=strrchr(buf,'@')) != NULL) {
          buf[at-buf]='\0';        /* the name alone: domain not checked  */
     }
     stzcpy(from,r->from,sizeof(from));
     if (xltInt2GME(buf,from) != LOCADDR) {
          return(FALSE);
     }
     if (cfg.rcvkey[0] != '\0' && !sameas(buf,smtdpuid)
      && uhskey(buf,cfg.rcvkey) != 1) {
          return(FALSE);           /* lacks the key: treated as unknown   */
     }
     stzcpy(userid,buf,UIDSIZ);
     return(TRUE);
}

/* ======================================================================== */
/*   Building the BBS message                                                */
/* ======================================================================== */

/*
 * The whole text in BBS form (lines end in a bare CR): the sender lines,
 * the attached-file line, then the message itself (or the too-large
 * notice).
 */
static VOID
buildtext(
const CHAR *body,
size_t bodylen)
{
     size_t i;

     senderfield(&cur.r,tvfrom,sizeof(tvfrom));
     stzcpy(tvdate,cur.r.date,sizeof(tvdate));
     if (cfg.sndlines == 'Y') {
          addtext(msgtext(SNDLINES));
     }
     if (cur.r.attname[0] != '\0') {
          if (cur.r.natt > 1) {
               _snprintf(tvattname,sizeof(tvattname)-1,"%s (%d files)",
                         cur.r.attname,cur.r.natt);
               tvattname[sizeof(tvattname)-1]='\0';
          }
          else {
               stzcpy(tvattname,cur.r.attname,sizeof(tvattname));
          }
          addtext(msgtext(ATTLINE));
     }
     if (cfg.sndlines == 'Y' || cur.r.attname[0] != '\0') {
          addtext("\n");
     }
     if (cur.r.oversize) {
          sprintf(tvsize,"%ld",(cur.r.size+1023L)/1024L);
          sprintf(tvlimit,"%d",cfg.maxkb);
          addtext(msgtext(OVERSZ));
     }
     else if (body != NULL && bodylen > 0) {
          addtext(body);
     }
     /* BBS text: lines end in a bare CR */
     for (i=0 ; i < cur.textlen ; i++) {
          if (cur.text[i] == '\n') {
               cur.text[i]='\r';
          }
     }
}

static VOID
addtext(                           /* append to the message being built    */
const CHAR *s)
{
     size_t n=strlen(s);
     CHAR *bigger;

     if ((bigger=(CHAR *)realloc(cur.text,cur.textlen+n+1)) == NULL) {
          return;
     }
     cur.text=bigger;
     memcpy(&cur.text[cur.textlen],s,n+1);
     cur.textlen+=n;
}

/*
 * Cut the text into parts that fit one BBS message, at line ends where
 * possible.  Room is left for the "(part N of M)" line.
 */
static VOID
splitparts(VOID)
{
     size_t room=(size_t)TXTLEN-80,pos=0;

     if (cur.text == NULL) {
          addtext("");
     }
     cur.nparts=0;
     cur.offs[0]=0;
     while (cur.nparts < MAXPARTS) {
          size_t end;

          if (cur.textlen-pos <= room) {
               cur.offs[++cur.nparts]=cur.textlen;
               return;
          }
          end=pos+room;
          while (end > pos+room/2 && cur.text[end-1] != '\r') {
               end--;
          }
          if (end <= pos+room/2) {
               end=pos+room;       /* no line end nearby: cut anyway      */
          }
          cur.offs[++cur.nparts]=end;
          pos=end;
     }
     /* longer than MAXPARTS messages: the rest is not delivered */
     cur.textlen=cur.offs[cur.nparts];
}

/*
 * The message header and text for the current user and part, and the
 * attached file staged where GME expects it (first part only).
 */
static VOID
buildmsg(VOID)
{
     struct addrinf ai;
     const CHAR *adr;
     size_t len=0,n;

     setmem((CHAR *)&cur.msg,sizeof(cur.msg),0);
     /* replies go to Reply-To when there is one, as with GALSMTP */
     adr=(cur.r.replyto[0] != '\0') ? cur.r.replyto
       : (cur.r.from[0] != '\0') ? cur.r.from : cur.r.retpath;
     parseIntAddr(adr,&ai);
     smtpCvtFrom(cur.msg.from,&ai);
     stzcpy(cur.msg.to,cur.targets[cur.ti],MAXADR);
     stzcpy(cur.msg.topic,cur.r.subject[0] != '\0' ? cur.r.subject
                                                   : "<none>",TPCSIZ);
     cur.msg.crdate=cur.msg.crtime=0U;

     partbuf[0]='\0';
     if (cur.nparts > 1) {
          sprintf(tvpart,"%d",cur.part+1);
          sprintf(tvnparts,"%d",cur.nparts);
          stzcpy(partbuf,msgtext(PARTLINE),TXTLEN);
          for (len=0 ; partbuf[len] != '\0' ; len++) {
               if (partbuf[len] == '\n') {
                    partbuf[len]='\r';
               }
          }
     }
     n=cur.offs[cur.part+1]-cur.offs[cur.part];
     if (len+n >= (size_t)TXTLEN) {
          n=(size_t)TXTLEN-len-1;
     }
     memcpy(&partbuf[len],&cur.text[cur.offs[cur.part]],n);
     partbuf[len+n]='\0';

     cur.attpath[0]='\0';
     if (cur.part == 0 && cur.r.attname[0] != '\0') {
          CHAR src[MAX_PATH];

          cur.msg.flags|=FILATT|FILAPV;
          stzcpy(cur.msg.attname,cur.r.attname,GCMAXFNM);
          iespoolPath(src,spooldir,cur.r.sid,"ATT");
          stzcpy(cur.attpath,ulname(&cur.msg),sizeof(cur.attpath));
          if (!CopyFileA(src,cur.attpath,FALSE)) {
               /* no file after all: send the text without it */
               cur.attpath[0]='\0';
               cur.msg.flags&=~(FILATT|FILAPV);
               cur.msg.attname[0]='\0';
          }
     }
}

/*
 * The sender as shown to users: "Name <address>", or the address alone.
 */
static VOID
senderfield(
const IERDY *r,
CHAR *dst,
size_t dstsz)
{
     if (r->fromname[0] != '\0') {
          _snprintf(dst,dstsz-1,"%s <%s>",r->fromname,r->from);
     }
     else {
          _snprintf(dst,dstsz-1,"%s",r->from[0] != '\0' ? r->from
                                                       : "(unknown sender)");
     }
     dst[dstsz-1]='\0';
}

/*
 * A message from SNBIEMLR.MSG as plain text (ANSI removed), '\n' lines.
 * Returns a static buffer.
 */
static CHAR *
msgtext(
INT msgnum)
{
     static CHAR buf[2048];

     setmbk(iemb);
     clrprf();
     prfmsg(msgnum);
     stzcpy(buf,stpans(prfbuf),sizeof(buf));
     clrprf();
     rstmbk();
     return(buf);
}

static VOID
notifyuser(                        /* "new Internet mail" if online        */
const CHAR *userid)
{
     if (onsys(userid)) {
          setmbk(iemb);
          clrmlt();
          prfmlt(NEWMAIL);
          injoth();
          rstmbk();
     }
}

/* ======================================================================== */
/*   Mail for unknown users                                                  */
/* ======================================================================== */

static VOID
unknownuser(
const IERDY *r)
{
     struct message msg;
     CHAR *text,*p;
     const CHAR *sender;
     INT i;

     tvto[0]='\0';
     for (i=0 ; i < r->nrcpt ; i++) {
          if (i > 0) {
               stlcat(tvto,", ",sizeof(tvto));
          }
          stlcat(tvto,r->rcpt[i],sizeof(tvto));
     }
     if (r->nrcpt == 0) {
          stzcpy(tvto,"(no recipient found)",sizeof(tvto));
     }
     senderfield(r,tvfrom,sizeof(tvfrom));
     stzcpy(tvsubj,r->subject,sizeof(tvsubj));
     stzcpy(tvdate,r->date,sizeof(tvdate));
     if (cfg.auditnm == 'Y') {
          audit("INTERNET MAIL UNKNOWN USER","To %.50s from %.50s",tvto,
                r->from);
     }

     if ((cfg.unmatched == UNM_SYSOP || cfg.unmatched == UNM_BOTH)
      && noticeok()) {
          setmem((CHAR *)&msg,sizeof(msg),0);
          stlcpy(msg.from,smtfpx,MAXADR);
          stlcat(msg.from,MAILDAEM "@",MAXADR);
          stlcat(msg.from,smtpHost(),MAXADR);
          stzcpy(msg.to,smtdpuid,MAXADR);
          stzcpy(msg.topic,"Internet mail for unknown user deleted",TPCSIZ);
          text=msgtext(NOMATCH);
          for (p=text ; *p != '\0' ; p++) {
               if (*p == '\n') *p='\r';
          }
          simpsnd(&msg,text,NULL);
     }

     /*
      * The reply goes to the envelope sender (Return-Path), never to mail
      * that is itself automatic, and never to our own domain.
      */
     sender=(r->retpath[0] != '\0') ? r->retpath : r->from;
     if ((cfg.unmatched == UNM_SENDER || cfg.unmatched == UNM_BOTH)
      && !r->autogen && strchr(sender,'@') != NULL
      && !ourHost(strrchr(sender,'@')+1) && noticeok()) {
          setmem((CHAR *)&msg,sizeof(msg),0);
          stlcpy(msg.from,smtfpx,MAXADR);
          stlcat(msg.from,MAILDAEM "@",MAXADR);
          stlcat(msg.from,smtpHost(),MAXADR);
          stlcpy(msg.to,smtfpx,MAXADR);
          stlcat(msg.to,sender,MAXADR);
          stzcpy(msg.topic,"Undeliverable: no such user",TPCSIZ);
          text=msgtext(SNDRNOTE);
          for (p=text ; *p != '\0' ; p++) {
               if (*p == '\n') *p='\r';
          }
          simpsnd(&msg,text,NULL);
     }
}

static BOOL                        /*   TRUE if another notice may go out  */
noticeok(VOID)                     /* at most NOTICEMAX notices an hour    */
{
     time_t now=time(NULL);

     if (now-noticehour >= 3600) {
          noticehour=now;
          noticecnt=0;
     }
     if (noticecnt >= NOTICEMAX) {
          return(FALSE);
     }
     noticecnt++;
     return(TRUE);
}

/* ======================================================================== */
/*   Bookkeeping                                                             */
/* ======================================================================== */

/*
 * Recently delivered (message, user) pairs.  Where a mail host keeps one
 * copy per recipient but gives no envelope details, To:/Cc: is all there
 * is, and each copy would reach every user it lists; this stops repeats.
 */
static BOOL
isrecent(
const CHAR *msgid,
const CHAR *userid)
{
     CHAR key[IE_IDSZ+UIDSIZ+2];
     INT i;

     if (msgid[0] == '\0') {
          return(FALSE);
     }
     _snprintf(key,sizeof(key)-1,"%s|%s",msgid,userid);
     key[sizeof(key)-1]='\0';
     for (i=0 ; i < RECENTN ; i++) {
          if (sameas(recent[i],key)) {
               return(TRUE);
          }
     }
     return(FALSE);
}

static VOID
addrecent(
const CHAR *msgid,
const CHAR *userid)
{
     if (msgid[0] == '\0') {
          return;
     }
     _snprintf(recent[recentpos],sizeof(recent[0])-1,"%s|%s",msgid,userid);
     recent[recentpos][sizeof(recent[0])-1]='\0';
     recentpos=(recentpos+1)%RECENTN;
}

static VOID
adddone(                           /* an ID to delete on the next check    */
const CHAR *uid)
{
     if (inids(done,ndone,uid)) {
          return;
     }
     if (ndone >= IEW_MAXIDS) {
          /* (never expected) drop the oldest rather than lose the newest */
          memmove(&done[0],&done[1],(IEW_MAXIDS-1)*IEPOP3_UIDSZ);
          ndone--;
     }
     stzcpy(done[ndone++],uid,IEPOP3_UIDSZ);
     savedone();
}

static VOID
savedone(VOID)
{
     if (!iespoolSaveIds(donepath,done,ndone)) {
          audit("INTERNET MAIL FILE ERROR","Could not write DONE.LST");
     }
}

static VOID
addpend(                           /* queue a spooled message for import   */
const CHAR *sid,
const CHAR *uid)
{
     INT i;

     for (i=0 ; i < npend ; i++) {
          if (sameas(pend[i].sid,sid)) {
               return;
          }
     }
     if (npend == pendroom) {
          INT room=(pendroom == 0) ? 64 : pendroom*2;
          PEND *bigger=(PEND *)realloc(pend,room*sizeof(PEND));
          if (bigger == NULL) {
               return;             /* picked up again at the next restart */
          }
          pend=bigger;
          pendroom=room;
     }
     stzcpy(pend[npend].sid,sid,IESP_IDSZ);
     stzcpy(pend[npend].uid,uid,IEPOP3_UIDSZ);
     npend++;
}

/*
 * At startup: messages downloaded before the board stopped are imported
 * now - except any that were already imported (their ID is in DONE.LST),
 * whose leftover files are just removed.
 */
static VOID
loadspool(VOID)
{
     WIN32_FIND_DATAA fd;
     HANDLE h;
     CHAR pattern[MAX_PATH],path[MAX_PATH];
     IERDY r;

     _snprintf(pattern,sizeof(pattern)-1,"%s*.RDY",spooldir);
     pattern[sizeof(pattern)-1]='\0';
     if ((h=FindFirstFileA(pattern,&fd)) == INVALID_HANDLE_VALUE) {
          return;
     }
     do {
          _snprintf(path,sizeof(path)-1,"%s%s",spooldir,fd.cFileName);
          path[sizeof(path)-1]='\0';
          if (!iespoolRead(path,&r)) {
               continue;
          }
          if (inids(done,ndone,r.uid)) {
               iespoolDelete(spooldir,r.sid);
          }
          else {
               addpend(r.sid,r.uid);
          }
     } while (FindNextFileA(h,&fd));
     FindClose(h);
     /* spool ids grow over time, so name order is arrival order */
     if (npend > 1) {
          INT i,j;
          for (i=1 ; i < npend ; i++) {
               PEND t=pend[i];
               for (j=i ; j > 0 && strcmp(pend[j-1].sid,t.sid) > 0 ; j--) {
                    pend[j]=pend[j-1];
               }
               pend[j]=t;
          }
     }
}

static BOOL
inids(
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

static CHAR *                      /*   malloc'd, NUL-terminated, or NULL  */
readtext(                          /* read a spool text file               */
const CHAR *path,
size_t *len)
{
     FILE *fp;
     CHAR *buf;
     LONG size;

     *len=0;
     if ((fp=fopen(path,"rb")) == NULL) {
          return(NULL);
     }
     fseek(fp,0L,SEEK_END);
     size=ftell(fp);
     fseek(fp,0L,SEEK_SET);
     if (size < 0) {
          size=0;
     }
     if (size > MAXTEXT) {
          size=MAXTEXT;
     }
     if ((buf=(CHAR *)malloc((size_t)size+1)) == NULL) {
          fclose(fp);
          return(NULL);
     }
     *len=fread(buf,1,(size_t)size,fp);
     buf[*len]='\0';
     fclose(fp);
     return(buf);
}

/* ======================================================================== */
/*   Settings                                                                */
/* ======================================================================== */

static GBOOL
configured(VOID)                   /* enough settings to check the mailbox?*/
{
     return(missing() == NULL);
}

static const CHAR *                /*   the first setting missing, or NULL */
missing(VOID)
{
     if (cfg.host[0] == '\0') {
          return("POP3 server");
     }
     if (cfg.user[0] == '\0') {
          return("mailbox user name");
     }
     if (cfg.pass[0] == '\0') {
          return("mailbox password");
     }
     return(NULL);
}

static VOID
cfgdefaults(VOID)                  /* settings for a brand-new install     */
{
     setmem((CHAR *)&cfg,sizeof(cfg),0);
     stzcpy(cfg.recid,CFGKEY,sizeof(cfg.recid));
     cfg.version=CFGVER;
     cfg.enabled='N';              /* off until the Sysop sets it up      */
     cfg.security=IESEC_TLS;
     cfg.verify='Y';
     cfg.unmatched=UNM_SYSOP;
     cfg.anydomain='Y';
     cfg.sndlines='Y';
     cfg.savehdr='N';
     cfg.auditok='N';
     cfg.auditnm='N';
     cfg.auditerr='Y';
     cfg.translog='N';
     cfg.port=995;
     cfg.pollmin=5;
     cfg.maxkb=10240;
     cfg.maxper=50;
     cfg.timeout=60;
     cfg.wrapcol=79;
}

static VOID
cfgload(VOID)                      /* read the settings record             */
{
     struct iecfg rec;

     cfgdefaults();
     if (cfgbb == NULL) {
          audit("INTERNET MAIL SETTINGS","SNBIEMLR.DAT could not be opened; "
                "using defaults");
          return;
     }
     /* the lookup key must be in writable memory, never a literal */
     setmem((CHAR *)&rec,sizeof(rec),0);
     stzcpy(rec.recid,CFGKEY,sizeof(rec.recid));
     dfaSetBlk(cfgbb);
     if (dfaAcqEQ(&rec,rec.recid,0)) {
          if (rec.version == CFGVER) {
               memcpy(&cfg,&rec,sizeof(cfg));
          }
          dfaRstBlk();
          return;
     }
     dfaRstBlk();
     cfgsave();                    /* first run: store the defaults       */
}

static GBOOL
cfgsave(VOID)                      /* write the settings record            */
{
     struct iecfg rec;
     GBOOL ok;

     if (cfgbb == NULL) {
          return(FALSE);
     }
     setmem((CHAR *)&rec,sizeof(rec),0);
     stzcpy(rec.recid,CFGKEY,sizeof(rec.recid));
     dfaSetBlk(cfgbb);
     /* an update must directly follow an acquire of the same record */
     if (dfaAcqEQ(&rec,rec.recid,0)) {
          ok=dfaUpdateDup(&cfg);
     }
     else {
          ok=dfaInsertDup(&cfg);
     }
     dfaRstBlk();
     if (!ok) {
          audit("INTERNET MAIL SETTINGS","Could not save SNBIEMLR.DAT");
     }
     return(ok);
}

/* ======================================================================== */
/*   Sysop settings editor (the module's menu entry)                        */
/* ======================================================================== */

GBOOL
ieentry(VOID)                      /* input while the user is in the module*/
{
     CHAR line[256];
     INT n;

     setmbk(iemb);
     if (haskey("SYSOP") != 1) {
          prfmsg(SYSONLY);
          outprf(usrnum);
          rstmbk();
          return(0);
     }
     btuxnf(usrnum,0,19);          /* no "More?" pauses on these screens  */
     /*
      * The whole line as typed (rstrin() puts back the spaces the BBS took
      * out when it split the line into words), trimmed at both ends.
      */
     rstrin();
     {
          CHAR *b=input;

          while (*b == ' ') {
               b++;
          }
          stzcpy(line,b,sizeof(line));
          n=(INT)strlen(line);
          while (n > 0 && line[n-1] == ' ') {
               line[--n]='\0';
          }
     }

     menushown=FALSE;
     switch (usrptr->substt) {
     case 0:                       /* just arrived                        */
          usrptr->substt=ST_MENU;
          curpage[usrnum]=0;
          showmenu();
          break;
     case ST_MENU:
          if (line[0] == '\0' || sameas(line,"?")) {
               showmenu();
          }
          else if (sameas(line,"X")) {
               prfmsg(LEAVE);
               outprf(usrnum);
               rstrxf();
               rstmbk();
               return(0);
          }
          else if (sameas(line,"N") || sameas(line,"P")) {
               curpage[usrnum]=(curpage[usrnum]+1)%NPAGES;
               showmenu();
          }
          else if (sameas(line,"H")) {
               prfmsg(HELPMENU);
          }
          else if ((line[0] == 'H' || line[0] == 'h' || line[0] == '?')
                && (n=atoi(line+1+strspn(line+1," "))) >= 1 && n <= NFIELDS) {
               const FIELD *f=&fields[n-1];     /* "H 9": help on a setting */

               sprintf(tvrownum,"%d",n);
               stzcpy(tvrowname,f->name,sizeof(tvrowname));
               stzcpy(tvhint,f->hint,sizeof(tvhint));
               prfmsg(f->help);
          }
          else if (sameas(line,"C")) {
               if (!configured()) {
                    _snprintf(tvhint,sizeof(tvhint)-1,"set the %s first",
                              missing());
                    tvhint[sizeof(tvhint)-1]='\0';
                    prfmsg(CHECKBAD);
               }
               else if (checking) {
                    stzcpy(tvhint,"a check is already running",
                           sizeof(tvhint));
                    prfmsg(CHECKBAD);
               }
               else {
                    /* the timer starts it; works with receiving off too */
                    checknow=TRUE;
                    prfmsg(CHECKOK);
               }
          }
          else if ((n=atoi(line)) >= 1 && n <= NFIELDS) {
               const FIELD *f=&fields[n-1];

               editfld[usrnum]=n-1;
               sprintf(tvrownum,"%d",n);
               stzcpy(tvrowname,f->name,sizeof(tvrowname));
               fieldvalue(f,tvrowval,sizeof(tvrowval));
               stzcpy(tvhint,f->hint,sizeof(tvhint));
               if (nchoices(f) > 0) {
                    usrptr->substt=ST_CHOICE;
                    showchoices(f);
               }
               else {
                    usrptr->substt=ST_VALUE;
                    prfmsg(ASKVAL);
               }
          }
          else {
               prfmsg(BADSEL);
          }
          break;
     case ST_VALUE:
          {
               const FIELD *f=&fields[editfld[usrnum]];

               if (sameas(line,"?")) {
                    prfmsg(f->help);
                    prfmsg(ASKVAL);
                    break;
               }
               usrptr->substt=ST_MENU;
               if (line[0] == '\0') {
                    showmenu();    /* blank: keep the current value       */
                    break;
               }
               applyvalue(f,line);
          }
          break;
     case ST_CHOICE:               /* a list setting: number or name      */
          {
               const FIELD *f=&fields[editfld[usrnum]];
               INT nc=nchoices(f);

               if (sameas(line,"?")) {
                    prfmsg(f->help);
                    showchoices(f);
                    break;
               }
               usrptr->substt=ST_MENU;
               if (line[0] == '\0') {
                    showmenu();    /* blank: keep the current value       */
               }
               else if ((n=atoi(line)) >= 1 && n <= nc
                     && strspn(line,"0123456789") == strlen(line)) {
                    applyvalue(f,choicekey(f,n-1));
               }
               else {
                    applyvalue(f,line);     /* the choice typed by name   */
               }
          }
          break;
     }
     /* back at the menu: finish with the prompt unless the menu has it */
     if (usrptr->substt == ST_MENU && !menushown) {
          prfmsg(PROMPT);
     }
     outprf(usrnum);
     rstmbk();
     return(1);
}

/*
 * Settings with a fixed set of values list them, numbered, each with a
 * short description; the Sysop types a number or the name.  choicekey()
 * is the value setfield() accepts, in the order of the list.
 */
static const CHAR *seckeys[]={"TLS","STARTTLS","NONE"};
static const CHAR *secdesc[]={
     "encrypted from the start, also called SSL (995)",
     "plain connect, then encrypt (110)",
     "no encryption (not recommended)"
};
static const CHAR *unmkeys[]={"DELETE","SYSOP","SENDER","BOTH"};
static const CHAR *unmdesc[]={
     "just delete it",
     "delete it and tell the Sysop",
     "delete it and tell the sender",
     "delete it and tell both"
};
static const CHAR *ynkeys[]={"YES","NO"};

static INT                         /*   0 = not a list setting             */
nchoices(                          /* how many choices a setting has       */
const FIELD *f)
{
     switch (f->type) {
     case FT_SEC:
          return((INT)(sizeof(seckeys)/sizeof(seckeys[0])));
     case FT_UNM:
          return((INT)(sizeof(unmkeys)/sizeof(unmkeys[0])));
     case FT_YN:
          return(2);
     }
     return(0);
}

static const CHAR *                /*   value that setfield() accepts      */
choicekey(
const FIELD *f,
INT i)
{
     switch (f->type) {
     case FT_SEC:
          return(seckeys[i]);
     case FT_UNM:
          return(unmkeys[i]);
     }
     return(ynkeys[i]);
}

static const CHAR *                /*   "" if none                         */
choicedesc(                        /* a choice's description in the list   */
const FIELD *f,
INT i)
{
     switch (f->type) {
     case FT_SEC:
          return(secdesc[i]);
     case FT_UNM:
          return(unmdesc[i]);
     }
     return("");
}

static VOID
showchoices(                       /* list a setting's choices, and prompt */
const FIELD *f)
{
     INT i,nc=nchoices(f);

     prfmsg(CHOICES);
     for (i=0 ; i < nc ; i++) {
          sprintf(tvchnum,"%d",i+1);
          stzcpy(tvchname,choicekey(f,i),sizeof(tvchname));
          stzcpy(tvchdesc,choicedesc(f,i),sizeof(tvchdesc));
          prfmsg(CHROW);
     }
     sprintf(tvchnum,"%d",nc);
     prfmsg(CHOICEP);
}

static VOID
applyvalue(                        /* set, save and report a new value     */
const FIELD *f,
const CHAR *value)
{
     if (!setfield(f,value)) {
          stzcpy(tvhint,f->hint,sizeof(tvhint));
          prfmsg(BADVAL);
          return;
     }
     cfgsave();
     audit("INTERNET MAIL SETTINGS","%s changed %s",usaptr->userid,f->name);
     stzcpy(tvrowname,f->name,sizeof(tvrowname));
     prfmsg(SAVED);
     curpage[usrnum]=pageof(editfld[usrnum]);
     showmenu();
}

static INT
pageof(                            /* which page a setting is on           */
INT fld)
{
     INT p,k;

     for (p=0 ; p < NPAGES ; p++) {
          for (k=0 ; k < pages[p].n ; k++) {
               if (pages[p].flds[k] == fld) {
                    return(p);
               }
          }
     }
     return(0);
}

static VOID
showmenu(VOID)                     /* the settings screen (current page)   */
{
     const PAGE *pg;
     INT i,k;

     if (curpage[usrnum] < 0 || curpage[usrnum] >= NPAGES) {
          curpage[usrnum]=0;
     }
     pg=&pages[curpage[usrnum]];
     setstatus();
     _snprintf(tvpage,sizeof(tvpage)-1,"%d of %d: %s",curpage[usrnum]+1,
               NPAGES,pg->title);
     tvpage[sizeof(tvpage)-1]='\0';
     prfmsg(MAINHDR);
     for (k=0 ; k < pg->n ; k++) {
          i=pg->flds[k];
          sprintf(tvrownum,"%2d",i+1);
          stzcpy(tvrowname,fields[i].name,sizeof(tvrowname));
          fieldvalue(&fields[i],tvrowval,sizeof(tvrowval));
          /* a long value is shortened on the menu (shown in full when edited) */
          if (strlen(tvrowval) > ROWVALW) {
               strcpy(tvrowval+ROWVALW-3,"...");
          }
          prfmsg(SETROW);
     }
     prfmsg(MAINFTR);
     prfmsg(PROMPT);
     menushown=TRUE;
}

static VOID
setstatus(VOID)                    /* one-line summary for the screens     */
{
     CHAR when[16],*p=tvstatus;
     size_t room=sizeof(tvstatus);

     if (cfg.enabled != 'Y' && !checking) {
          _snprintf(p,room-1,"receiving OFF");
     }
     else if (!configured()) {
          _snprintf(p,room-1,"receiving ON, needs %s",missing());
     }
     else if (checking) {
          _snprintf(p,room-1,"checking the mailbox now");
     }
     else if (lastcheck == 0) {
          _snprintf(p,room-1,"receiving ON, first check soon");
     }
     else {
          strftime(when,sizeof(when),"%H:%M",localtime(&lastcheck));
          if (lastok) {
               _snprintf(p,room-1,"ON; checked %s, %d new; next in %ldm",when,
                         lastnew,(LONG)((nextcheck-time(NULL)+59)/60));
          }
          else {
               _snprintf(p,room-1,"check at %s FAILED: %.40s",when,lasterr);
          }
     }
     tvstatus[room-1]='\0';
     if (npend > 0 || cur.active) {
          CHAR more[32];
          _snprintf(more,sizeof(more)-1,"; %d to import",
                    npend+(cur.active ? 1 : 0));
          more[sizeof(more)-1]='\0';
          stlcat(tvstatus,more,sizeof(tvstatus));
     }
}

static VOID
fieldvalue(                        /* a setting's value, for display       */
const FIELD *f,
CHAR *dst,
size_t dstsz)
{
     const CHAR *p=((const CHAR *)&cfg)+f->off;
     INT i;

     switch (f->type) {
     case FT_YN:
          stzcpy(dst,*p == 'Y' ? "YES" : "NO",dstsz);
          break;
     case FT_NUM:
     case FT_WRAP:
          _snprintf(dst,dstsz-1,"%d",*(const INT *)p);
          dst[dstsz-1]='\0';
          if (f->type == FT_WRAP && *(const INT *)p == 0) {
               stzcpy(dst,"0 (off)",dstsz);
          }
          break;
     case FT_SEC:
          stzcpy(dst,*p == IESEC_TLS ? "TLS" : *p == IESEC_STARTTLS
                 ? "STARTTLS" : "NONE",dstsz);
          break;
     case FT_UNM:
          i=(*p == UNM_DELETE) ? 0 : (*p == UNM_SENDER) ? 2
           : (*p == UNM_BOTH) ? 3 : 1;
          stzcpy(dst,unmkeys[i],dstsz);
          break;
     case FT_SECRET:
          stzcpy(dst,*p != '\0' ? "(set)" : "(not set)",dstsz);
          break;
     case FT_KEY:
          stzcpy(dst,*p != '\0' ? p : "(everyone)",dstsz);
          break;
     default:
          stzcpy(dst,*p != '\0' ? p : "(blank)",dstsz);
          break;
     }
}

static GBOOL                       /*   FALSE if the value is not valid    */
setfield(                          /* apply a new value to a setting       */
const FIELD *f,
const CHAR *input)
{
     CHAR *p=((CHAR *)&cfg)+f->off;
     INT n;

     switch (f->type) {
     case FT_YN:
          if (sameas(input,"Y") || sameas(input,"YES")) {
               *p='Y';
          }
          else if (sameas(input,"N") || sameas(input,"NO")) {
               *p='N';
          }
          else {
               return(FALSE);
          }
          return(TRUE);
     case FT_NUM:
     case FT_WRAP:
          n=atoi(input);
          if (n < f->min || n > f->max || strspn(input,"0123456789")
                                          != strlen(input)) {
               return(FALSE);
          }
          if (f->type == FT_WRAP && n != 0 && n < 40) {
               return(FALSE);
          }
          *(INT *)p=n;
          return(TRUE);
     case FT_SEC:
          if (sameas(input,"NONE")) {
               *p=IESEC_NONE;
          }
          else if (sameas(input,"STARTTLS") || sameas(input,"STLS")) {
               *p=IESEC_STARTTLS;
          }
          else if (sameas(input,"TLS") || sameas(input,"SSL")) {
               *p=IESEC_TLS;
          }
          else {
               return(FALSE);
          }
          return(TRUE);
     case FT_UNM:
          if (sameas(input,"DELETE") || sameas(input,"D")) {
               *p=UNM_DELETE;
          }
          else if (sameas(input,"SYSOP") || sameas(input,"S")) {
               *p=UNM_SYSOP;
          }
          else if (sameas(input,"SENDER")) {
               *p=UNM_SENDER;
          }
          else if (sameas(input,"BOTH") || sameas(input,"B")) {
               *p=UNM_BOTH;
          }
          else {
               return(FALSE);
          }
          return(TRUE);
     case FT_KEY:
          if (sameas(input,"-")) {
               setmem(p,(UINT)f->size,0);
               return(TRUE);
          }
          if (strlen(input) >= f->size || strchr(input,' ') != NULL) {
               return(FALSE);
          }
          setmem(p,(UINT)f->size,0);
          stzcpy(p,input,(INT)f->size);
          strupr(p);
          return(TRUE);
     default:                      /* text and secrets                    */
          if (sameas(input,"-")) {
               setmem(p,(UINT)f->size,0);
               return(TRUE);
          }
          if (strlen(input) >= f->size || strchr(input,'\r') != NULL) {
               return(FALSE);
          }
          setmem(p,(UINT)f->size,0);
          stzcpy(p,input,(INT)f->size);
          return(TRUE);
     }
}

VOID
iehangup(VOID)                     /* user hung up: forget editor state    */
{
     editfld[usrnum]=0;
     curpage[usrnum]=0;
}

/* ======================================================================== */
/*   Shutdown and helpers                                                    */
/* ======================================================================== */

VOID
ieshutdown(VOID)                   /* clean BBS shutdown                   */
{
     /*
      * Stop the timer and the worker.  A check cut short deletes nothing;
      * a message half imported is imported again after the restart, but
      * users who already have it are skipped only within one run, so at
      * worst one user sees one message twice.
      */
     running=FALSE;
     iewStop(5000);
     if (cur.again && gmerqopn(workarea)) {
          clsgmerq(workarea);
     }
     SecureZeroMemory(&cfg,sizeof(cfg));
     if (cfgbb != NULL) {
          dfaClose(cfgbb);
          cfgbb=NULL;
     }
     if (iemb != NULL) {
          clsmsg(iemb);
          iemb=NULL;
     }
}

static VOID
audit(                             /* Audit Trail entry                    */
const CHAR *brief,                 /*   short title (at most 32 chars)     */
const CHAR *fmt,                   /*   detail format (a literal)          */
...)
{
     CHAR detail[120],title[33];
     va_list ap;

     /*
      * The detail is formatted here and passed as "%s": the Audit Trail
      * treats its detail as a format string, and runtime text containing
      * '%' would otherwise be misread.  Lengths are capped well below the
      * limits that halt the board (128 detail, 33 title).
      */
     va_start(ap,fmt);
     _vsnprintf(detail,sizeof(detail)-1,fmt,ap);
     va_end(ap);
     detail[sizeof(detail)-1]='\0';
     stzcpy(title,brief,sizeof(title));
     shocst(title,"%s",detail);
}

VOID EXPORT
end_snbiemlr(VOID)                 /* marks the end of the code for crash  */
{                                  /* report (GALEXCEP.OUT) analysis       */
}
