/***************************************************************************
 *                                                                         *
 *   SNBSMTPR.C                                                            *
 *                                                                         *
 *   Better SMTP Relay (SNBSMTPR) for The Major BBS v10                    *
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   Sends the BBS's outgoing Internet e-mail through a modern relay      *
 *   service (SMTP2GO, SendGrid, and others) using an authenticated SMTP   *
 *   login with TLS, or the relay's HTTP API.                              *
 *                                                                         *
 *   How it fits into the BBS                                              *
 *   ------------------------                                              *
 *   Users keep writing Internet mail exactly as before (to IN:address).   *
 *   GALSMTP, the stock SMTP module, still owns the IN: prefix and all    *
 *   incoming mail.  Before GALSMTP queues an outgoing message it offers  *
 *   it to any registered "export hook" (smtpHook(SMTPHOOK_EXPORT, ...)).  *
 *   This module registers one, takes each message into its own queue     *
 *   folder, and delivers it through the relay.  If this module is        *
 *   switched off, or anything goes wrong while queueing, the hook        *
 *   declines and GALSMTP sends the message the old way, so mail is never *
 *   lost.                                                                 *
 *                                                                         *
 *   Threads                                                               *
 *   -------                                                               *
 *   Everything in this file runs on the BBS's single main thread and     *
 *   only does quick work: writing small queue files, bookkeeping, Audit  *
 *   Trail entries, returned-mail notices.  The slow part (connecting,    *
 *   TLS, talking to the relay) runs on the worker thread in SBWORK.C,    *
 *   which never calls the BBS.  A timer (rtkick) checks every couple of  *
 *   seconds for finished deliveries and starts the next one.             *
 *                                                                         *
 *   The queue folder (SNBSMTPR\ under the BBS directory)                 *
 *   ----------------------------------------------------                 *
 *   Each message is a set of files named by an 8-digit hex id:           *
 *     xxxxxxxx.QUE   who, to whom, subject, retry bookkeeping (text)      *
 *     xxxxxxxx.TXT   the message text (CP437, CRLF lines)                 *
 *     xxxxxxxx.ATT   the attached file, if any                            *
 *                                                                         *
 *   Settings                                                              *
 *   --------                                                              *
 *   All settings live in one record in SNBSMTPR.DAT and are changed     *
 *   online by the Sysop from the module's menu; changes apply at once.   *
 *   There are no CNF options.                                             *
 *                                                                         *
 ***************************************************************************/

#include "SBWORK.H"                /* worker (includes Winsock first)      */
#include "SBUTIL.H"
#include "SBVER.H"
#include "SBPOLICY.H"
#include "gcomm.h"
#include "majorbbs.h"
#include "gme.h"
#include "smtpexp.h"
#include "alias.h"
#include "SNBSMTPR.H"
#include <stddef.h>
#include <time.h>

/* ======================================================================== */
/*   Settings record                                                         */
/* ======================================================================== */

#define CFGVER       1             /* settings record layout version       */
#define CFGKEY       "SNBSMTPR"    /* key of the one settings record       */

#define METH_SMTP    'S'           /* deliver through an SMTP relay        */
#define METH_API     'A'           /* deliver through the HTTP API         */

/*
 * The settings record as stored in SNBSMTPR.DAT.  Packed to 1-byte
 * alignment so the layout never depends on compiler settings, and kept at
 * exactly 1024 bytes: new settings are carved out of spare[] so existing
 * files stay readable (zero bytes must always mean "old behaviour").
 */
#pragma pack(push,1)
struct sbcfg {
     CHAR recid[16];               /*   key: "SNBSMTPR"                    */
     CHAR version;                 /*   CFGVER                             */
     CHAR enabled;                 /*   'Y' = relay delivery on            */
     CHAR method;                  /*   METH_xxx                           */
     CHAR security;                /*   SBSEC_xxx                          */
     CHAR verify;                  /*   'Y' = check relay certificates     */
     CHAR auditok;                 /*   'Y' = audit successful deliveries  */
     CHAR auditbad;                /*   'Y' = audit delivery failures      */
     CHAR translog;                /*   'Y' = write SNBSMTPR.LOG           */
     INT port;                     /*   SMTP relay port                    */
     INT retrymin;                 /*   minutes between delivery attempts  */
     INT giveuphrs;                /*   hours before mail is returned      */
     INT timeout;                  /*   seconds to wait for each step      */
     CHAR host[64];                /*   SMTP relay host                    */
     CHAR user[64];                /*   SMTP login name                    */
     CHAR pass[64];                /*   SMTP password                      */
     CHAR apihost[64];             /*   HTTP API host                      */
     CHAR apikey[96];              /*   HTTP API key                       */
     CHAR fromadr[96];             /*   fixed From address ("" = sender's) */
     CHAR fromname[64];            /*   From display name template         */
     CHAR helo[64];                /*   EHLO name ("" = BBS host name)     */
     CHAR holdmail;                /*   'Y' = never let GALSMTP send       */
                                   /*   Internet mail directly (zero = NO) */
     CHAR replyto[96];             /*   Reply-To: "" = automatic, "NONE"   */
                                   /*   = no header, else this address     */
     CHAR apiprov;                 /*   API provider, SBAPI_xxx (zero =    */
                                   /*   SMTP2GO)                           */
     CHAR apidomain[64];           /*   Mailgun sending domain             */
     CHAR spare[246];              /*   room for future settings           */
};
#pragma pack(pop)

/* compile-time check: the build fails here if the record size drifts */
typedef CHAR sbcfg_is_1024[(sizeof(struct sbcfg) == 1024) ? 1 : -1];

static struct sbcfg cfg;           /* current settings                     */
static DFAFILE *cfgbb=NULL;        /* SNBSMTPR.DAT                         */

static struct dfaSegSpec cfgsegs[1]={  /* key 0: recid, unique string      */
     {0,16,DFAST_STRING,0,'\0'}
};
static struct dfaKeySpec cfgkeys[1]={{0,1,cfgsegs}};

/* ======================================================================== */
/*   Queue                                                                   */
/* ======================================================================== */

typedef struct qitem {             /* one queued message                   */
     LONG qid;                     /*   id (also the file name)            */
     time_t queued;                /*   when it entered the queue          */
     time_t nexttry;               /*   earliest time for the next attempt */
     INT tries;                    /*   attempts so far                    */
     BOOL inflight;                /*   currently with the worker?         */
     CHAR bbsfrom[MAXADR];         /*   BBS sender, for returned mail      */
     CHAR topic[TPCSIZ];           /*   original subject (CP437)           */
     CHAR lasterr[SBR_TEXTSZ];     /*   last failure, for the Sysop        */
     SBMAIL mail;                  /*   the message itself                 */
} QITEM;

static QITEM *queue=NULL;          /* queued messages                      */
static INT nqueue=0;               /* how many                             */
static INT qroom=0;                /* allocated slots                      */
static LONG lastqid=0;             /* last id handed out                   */

static CHAR bbsdir[MAX_PATH];      /* BBS directory, captured at startup   */
static CHAR spooldir[MAX_PATH];    /* queue folder, with trailing '\'      */
static CHAR logpath[MAX_PATH];     /* transcript log file                  */

static BOOL running=FALSE;         /* initialized and not shut down        */
static BOOL hooked=FALSE;          /* export hook registered?              */
static BOOL checkedgal=FALSE;      /* GALSMTP status reported yet?         */
static CHAR *bncbuf=NULL;          /* text buffer for returned mail        */

#define TICKSECS     2             /* seconds between queue checks         */

/* ======================================================================== */
/*   Text variables (named values usable in SNBSMTPR.MSG text)              */
/* ======================================================================== */

static CHAR tvversion[32];
static CHAR tvstatus[128];
static CHAR tvrownum[8];
static CHAR tvrowname[48];
static CHAR tvrowval[112];
static CHAR tvhint[96];
static CHAR tvpage[48];
static CHAR tvtestto[MAXADR];
static CHAR tvtestby[UIDSIZ];
static CHAR tvqto[64];
static CHAR tvqage[24];
static CHAR tvqtries[12];
static CHAR tvqerr[80];
static CHAR tvbncto[MAXADR];
static CHAR tvbncwhy[SBR_TEXTSZ+32];
static CHAR tvbncsubj[TPCSIZ];
static CHAR tvchnum[8];
static CHAR tvchname[16];
static CHAR tvchdesc[64];

static CHAR *tv_version(VOID)  { return(tvversion); }
static CHAR *tv_status(VOID)   { return(tvstatus); }
static CHAR *tv_rownum(VOID)   { return(tvrownum); }
static CHAR *tv_rowname(VOID)  { return(tvrowname); }
static CHAR *tv_rowval(VOID)   { return(tvrowval); }
static CHAR *tv_hint(VOID)     { return(tvhint); }
static CHAR *tv_page(VOID)     { return(tvpage); }
static CHAR *tv_testto(VOID)   { return(tvtestto); }
static CHAR *tv_testby(VOID)   { return(tvtestby); }
static CHAR *tv_qto(VOID)      { return(tvqto); }
static CHAR *tv_qage(VOID)     { return(tvqage); }
static CHAR *tv_qtries(VOID)   { return(tvqtries); }
static CHAR *tv_qerr(VOID)     { return(tvqerr); }
static CHAR *tv_bncto(VOID)    { return(tvbncto); }
static CHAR *tv_bncwhy(VOID)   { return(tvbncwhy); }
static CHAR *tv_bncsubj(VOID)  { return(tvbncsubj); }
static CHAR *tv_chnum(VOID)    { return(tvchnum); }
static CHAR *tv_chname(VOID)   { return(tvchname); }
static CHAR *tv_chdesc(VOID)   { return(tvchdesc); }

/* ======================================================================== */
/*   Sysop settings editor: the list of settings                            */
/* ======================================================================== */

#define FT_YN        0             /* yes/no                               */
#define FT_NUM       1             /* number in a range                    */
#define FT_STR       2             /* text                                 */
#define FT_SECRET    3             /* password/key: never displayed        */
#define FT_METHOD    4             /* SMTP, or an API provider             */
#define FT_SEC       5             /* NONE, STARTTLS or TLS                */
#define FT_REPLY     6             /* Reply-To: blank, NONE, or an address */

typedef struct field {             /* one editable setting                 */
     const CHAR *name;             /*   label on the settings screen       */
     INT type;                     /*   FT_xxx                             */
     size_t off;                   /*   offset in struct sbcfg             */
     size_t size;                  /*   size of a text field               */
     INT min,max;                  /*   range of a number                  */
     const CHAR *hint;             /*   what may be entered                */
     INT help;                     /*   help message (? at its prompt)     */
} FIELD;

#define F(n,t,m,lo,hi,h,hm) {n,t,offsetof(struct sbcfg,m), \
                             sizeof(((struct sbcfg *)0)->m),lo,hi,h,hm}

/*
 * The settings, in the order they are numbered and shown.  The number a
 * sysop types is the position here; the record layout does not depend on
 * it, so settings can be renumbered freely.
 */
static const FIELD fields[]={
     F("Relay delivery enabled",   FT_YN,    enabled,  0,0,
       "YES or NO",HENABLE),
     F("Delivery method",          FT_METHOD,method,   0,0,
       "SMTP, or an API: SMTP2GO, SENDGRID, MAILGUN or BREVO",HMETHOD),
     F("SMTP relay host",          FT_STR,   host,     0,0,
       "host name, e.g. mail.smtp2go.com",HHOST),
     F("SMTP relay port",          FT_NUM,   port,     1,65535,
       "1-65535 (e.g. 587, 2525, 465)",HPORT),
     F("SMTP security",            FT_SEC,   security, 0,0,
       "STARTTLS, TLS (also called SSL), or NONE",HSEC),
     F("Verify TLS certificate",   FT_YN,    verify,   0,0,
       "YES (recommended) or NO",HVERIFY),
     F("SMTP user name",           FT_STR,   user,     0,0,
       "login name, or - for none",HUSER),
     F("SMTP password",            FT_SECRET,pass,     0,0,
       "password, or - to clear",HPASS),
     F("API host",                 FT_STR,   apihost,  0,0,
       "the provider's API host (setting 2 fills it in)",HAPIHOST),
     F("API key",                  FT_SECRET,apikey,   0,0,
       "API key, or - to clear",HAPIKEY),
     F("Mailgun domain",           FT_STR,   apidomain,0,0,
       "sending domain set up in Mailgun, e.g. mg.example.com",HMGDOM),
     F("From address",             FT_STR,   fromadr,  0,0,
       "verified sender address, or - to use each user's own",HFROM),
     F("From name",                FT_STR,   fromname, 0,0,
       "display name; {USER} = User-ID, {BBS} = BBS name",HFNAME),
     F("Reply-To address",         FT_REPLY, replyto,  0,0,
       "an address, NONE for no Reply-To, or - for automatic",HREPLY),
     F("EHLO name",                FT_STR,   helo,     0,0,
       "our host name, or - to use the BBS host name",HEHLO),
     F("Retry interval (minutes)", FT_NUM,   retrymin, 1,1440,
       "1-1440",HRETRY),
     F("Give up after (hours)",    FT_NUM,   giveuphrs,1,720,
       "1-720",HGIVEUP),
     F("Timeout (seconds)",        FT_NUM,   timeout,  10,300,
       "10-300",HTMOUT),
     F("Audit successful sends",   FT_YN,    auditok,  0,0,
       "YES or NO",HAUDOK),
     F("Audit delivery failures",  FT_YN,    auditbad, 0,0,
       "YES or NO",HAUDBAD),
     F("Transcript log file",      FT_YN,    translog, 0,0,
       "YES or NO (writes SNBSMTPR.LOG)",HTRANS),
     F("Hold mail when relay off", FT_YN,    holdmail, 0,0,
       "NO = GALSMTP sends direct; YES = mail waits for the relay",HHOLD)
};
#define NFIELDS ((INT)(sizeof(fields)/sizeof(fields[0])))

/*
 * The settings are shown on two pages so each screen fits a 24-line
 * terminal (about 20 lines per page).  Settings keep their numbers on
 * both pages, so any number can be typed from either page.
 */
typedef struct page {
     const CHAR *title;            /*   shown under the status line        */
     const INT *flds;              /*   field indexes (0-based), in order  */
     INT n;                        /*   how many                           */
} PAGE;

static const INT pg1flds[]={0,1,2,3,4,5,6,7,8,9,10};
static const INT pg2flds[]={11,12,13,14,15,16,17,18,19,20,21};

static const PAGE pages[]={
     {"Relay connection",    pg1flds,(INT)(sizeof(pg1flds)/sizeof(INT))},
     {"Sending and logging", pg2flds,(INT)(sizeof(pg2flds)/sizeof(INT))}
};
#define NPAGES ((INT)(sizeof(pages)/sizeof(pages[0])))

#define ROWVALW      42            /* widest value shown in a settings row */
                                   /* (keeps rows clear of the host's      */
                                   /* automatic wrap near column 80)       */

                                   /* editor states (usrptr->substt)       */
#define ST_MENU      1             /*   at the settings menu               */
#define ST_VALUE     2             /*   entering a new value               */
#define ST_TESTADR   3             /*   entering a test address            */
#define ST_CHOICE    4             /*   picking one of a setting's choices */

static INT editfld[MAXNTERM];      /* setting being edited, per channel    */
static GBOOL menushown;            /* full menu (with prompt) just printed?*/
static INT curpage[MAXNTERM];      /* settings page shown, per channel     */

/* ======================================================================== */
/*   Forward declarations                                                    */
/* ======================================================================== */

static GBOOL sbhook(INT *pRet, struct message *pMsg, CHAR const **pTo,
                    CHAR const **pAtt, CHAR **pText, size_t TextBufSize);
static VOID refuse(const struct message *pMsg, CHAR const **pAtt);
static VOID tick(VOID);
static VOID collect(VOID);
static VOID dispatch(VOID);
static VOID finish(INT idx, const SBRESULT *res);
static VOID bounce(QITEM *q, const CHAR *why);
static GBOOL enqueue(QITEM *q, const CHAR *text, const CHAR *att);
static VOID loadqueue(VOID);
static GBOOL writeque(const QITEM *q);
static GBOOL readque(const CHAR *path, QITEM *q);
static VOID delfiles(LONG qid);
static VOID qpath(CHAR *dst, LONG qid, const CHAR *ext);
static INT qfind(LONG qid);
static VOID qremove(INT idx);
static LONG newqid(VOID);
static VOID cvtfrom(CHAR *dst, const CHAR *src);
static VOID setsender(QITEM *q, const CHAR *useradr, const CHAR *userid);
static VOID fillname(CHAR *dst, size_t dstsz, const CHAR *tmpl,
                     const CHAR *userid);
static GBOOL ourdomain(const CHAR *to);
static VOID setprov(INT prov);
static GBOOL configured(VOID);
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
static INT curchoice(const FIELD *f);
static VOID showchoices(const FIELD *f);
static VOID applyvalue(const FIELD *f, const CHAR *value);
static const CHAR *unused(const FIELD *f);
static const CHAR *missing(VOID);
static VOID showqueue(VOID);
static VOID fieldvalue(const FIELD *f, CHAR *dst, size_t dstsz);
static GBOOL setfield(const FIELD *f, const CHAR *input);
static GBOOL queuetest(const CHAR *to);
static VOID retryall(VOID);
static VOID sanitize(CHAR *s);

GBOOL sbentry(VOID);
VOID sbshutdown(VOID);
VOID sbhangup(VOID);

/* ======================================================================== */
/*   Module registration                                                     */
/* ======================================================================== */

INT sbstate;                       /* our module's state number            */
static HMCVFILE sbmb=NULL;         /* SNBSMTPR.MCV                         */

struct module SNBSMTPR={           /* module interface block               */
     "",                           /*   name (filled in from the .MDF)     */
     NULL,                         /*   user logon routine                 */
     sbentry,                      /*   input routine (Sysop settings)     */
     dfsthn,                       /*   status-input routine (default)     */
     NULL,                         /*   "injoth" routine                   */
     NULL,                         /*   user logoff routine                */
     sbhangup,                     /*   hangup routine                     */
     NULL,                         /*   nightly cleanup routine            */
     NULL,                         /*   delete-account routine             */
     sbshutdown                    /*   system shutdown routine            */
};

VOID EXPORT
init__snbsmtpr(VOID)               /* module initialization                */
{
     CHAR msg[120];

     stzcpy(SNBSMTPR.descrp,gmdnam("SNBSMTPR.MDF"),MNMSIZ);
     sbstate=register_module(&SNBSMTPR);
     sbmb=opnmsg("SNBSMTPR.MCV");

     /* the working directory is the BBS directory while modules load */
     GetCurrentDirectoryA(sizeof(bbsdir),bbsdir);
     _snprintf(spooldir,sizeof(spooldir)-1,"%s\\SNBSMTPR\\",bbsdir);
     _snprintf(logpath,sizeof(logpath)-1,"%s\\SNBSMTPR.LOG",bbsdir);
     CreateDirectoryA(spooldir,NULL);

     stzcpy(tvversion,SBVER_STR,sizeof(tvversion));
     register_textvar("SNBR_VERSION",tv_version);
     register_textvar("SNBR_STATUS",tv_status);
     register_textvar("SNBR_ROWNUM",tv_rownum);
     register_textvar("SNBR_ROWNAME",tv_rowname);
     register_textvar("SNBR_ROWVAL",tv_rowval);
     register_textvar("SNBR_HINT",tv_hint);
     register_textvar("SNBR_PAGE",tv_page);
     register_textvar("SNBR_TESTTO",tv_testto);
     register_textvar("SNBR_TESTBY",tv_testby);
     register_textvar("SNBR_QTO",tv_qto);
     register_textvar("SNBR_QAGE",tv_qage);
     register_textvar("SNBR_QTRIES",tv_qtries);
     register_textvar("SNBR_QERR",tv_qerr);
     register_textvar("SNBR_BNCTO",tv_bncto);
     register_textvar("SNBR_BNCWHY",tv_bncwhy);
     register_textvar("SNBR_BNCSUBJ",tv_bncsubj);
     register_textvar("SNBR_CHNUM",tv_chnum);
     register_textvar("SNBR_CHNAME",tv_chname);
     register_textvar("SNBR_CHDESC",tv_chdesc);

     /*
      * Settings file: created on first run only (asking Btrieve to create
      * a file that exists logs a harmless but alarming error 59).
      */
     if (GetFileAttributesA("SNBSMTPR.DAT") == INVALID_FILE_ATTRIBUTES) {
          dfaCreateSpec("SNBSMTPR.DAT",FALSE,sizeof(struct sbcfg),2048,0,0,1,
                        cfgkeys,NULL);
     }
     cfgbb=dfaOpen("SNBSMTPR.DAT",(USHORT)sizeof(struct sbcfg),NULL);
     cfgload();

     bncbuf=(CHAR *)alczer(TXTLEN);
     loadqueue();

     if (!sbworkStart()) {
          audit("SMTP RELAY NOT STARTED","Could not start the delivery "
                "worker thread");
          return;
     }

     /*
      * Ask GALSMTP to offer us every outgoing message.  This works no
      * matter which module initializes first; whether GALSMTP's sender is
      * actually switched on is checked (and reported) on the first timer
      * tick, once every module has loaded.
      */
     hooked=smtpHook(SMTPHOOK_EXPORT,(voidfunc)sbhook,0);
     running=TRUE;
     rtkick(TICKSECS,tick);

     _snprintf(msg,sizeof(msg)-1,"v%s loaded; relay %s, %d queued",SBVER_STR,
               cfg.enabled == 'Y' ? "ON" : "OFF",nqueue);
     msg[sizeof(msg)-1]='\0';
     audit(SBPRODUCT,"%s",msg);
     if (!hooked) {
          audit("SMTP RELAY NOT HOOKED","GALSMTP refused the export hook; "
                "mail will be sent by GALSMTP");
     }
}

/* ======================================================================== */
/*   The GALSMTP export hook: takes each outgoing message into our queue    */
/* ======================================================================== */

/*
 * Called by GALSMTP for every message written to an IN: address, before
 * GALSMTP queues it.  Returning TRUE with *pRet=GMEOK means "handled, do
 * not send it yourself".  Returning FALSE hands it back to GALSMTP.
 *
 * Runs on the main thread inside the user's "send" action, so it only
 * does quick file work.  Delivery happens later, on the worker thread.
 */
static GBOOL
sbhook(
INT *pRet,                         /*   GME status code to report          */
struct message *pMsg,              /*   header of the message              */
CHAR const **pTo,                  /*   Internet recipient address         */
CHAR const **pAtt,                 /*   attachment path (if any)           */
CHAR **pText,                      /*   message text (CP437)               */
size_t TextBufSize)                /*   size of the text buffer            */
{
     QITEM q;
     CHAR useradr[MAXADR];
     const CHAR *att=NULL;
     GBOOL hold,valid;

     (VOID)TextBufSize;

     /*
      * Who sends it (rules in SBPOLICY.C): GALSMTP, us, or nobody.  With
      * "Hold mail when relay off" = YES, Internet mail is never handed
      * back to GALSMTP for direct delivery: it waits in our queue while
      * the relay is off, and is refused (the user sees an error) if it
      * cannot be queued at all.
      */
     hold=(cfg.holdmail == 'Y');
     valid=(*pTo != NULL && strchr(*pTo,'@') != NULL
         && strlen(*pTo) < SBM_ADRSZ);
     switch (sbHookAction(running && cfg.enabled == 'Y' && configured(),hold,
                          valid && ourdomain(*pTo),valid)) {
     case SBH_GALSMTP:
          return(FALSE);           /* GALSMTP sends (or delivers locally) */
     case SBH_REFUSE:
          audit("SMTP RELAY REFUSED","Not an address the relay can take: "
                "%.60s",*pTo != NULL ? *pTo : "");
          refuse(pMsg,pAtt);
          *pRet=GMEERR;
          return(TRUE);
     }

     setmem((CHAR *)&q,sizeof(q),0);
     q.qid=newqid();
     q.queued=q.nexttry=time(NULL);
     stzcpy(q.bbsfrom,pMsg->from,sizeof(q.bbsfrom));
     stzcpy(q.topic,pMsg->topic,sizeof(q.topic));
     sanitize(q.topic);

     /*
      * Sender.  The user's own Internet address is worked out the same way
      * GALSMTP does it; setsender() then applies the From address, From
      * name and Reply-To settings.
      */
     cvtfrom(useradr,pMsg->from);
     setsender(&q,useradr,pMsg->from);
     stzcpy(q.mail.to,*pTo,sizeof(q.mail.to));
     sanitize(q.mail.to);
     sbCp437ToUtf8(q.topic,q.mail.subject,sizeof(q.mail.subject));
     sbRfc5322Date(q.mail.date,sizeof(q.mail.date));
     sbMakeMsgId(q.mail.msgid,sizeof(q.mail.msgid),smtpHost());
     if ((pMsg->flags&FILATT) && *pAtt != NULL && **pAtt != '\0') {
          att=*pAtt;
          stzcpy(q.mail.attname,pMsg->attname[0] != '\0' ? pMsg->attname
                 : "ATTACH.DAT",sizeof(q.mail.attname));
     }

     if (!enqueue(&q,*pText,att)) {
          if (sbQueueFailAction(hold) == SBH_GALSMTP) {
               return(FALSE);      /* could not queue: GALSMTP sends it   */
          }
          audit("SMTP RELAY QUEUE ERROR","Mail to %.60s not sent: could not "
                "queue it",q.mail.to);
          refuse(pMsg,pAtt);
          *pRet=GMEERR;
          return(TRUE);
     }
     *pRet=GMEOK;
     return(TRUE);
}

/*
 * A refused message is not sent by anyone, so its attachment (which GME
 * handed to the exporter) is removed, as GALSMTP does on its own errors.
 */
static VOID
refuse(
const struct message *pMsg,
CHAR const **pAtt)
{
     if ((pMsg->flags&FILATT) && *pAtt != NULL && **pAtt != '\0') {
          DeleteFileA(*pAtt);
     }
}

/*
 * Write a message's files into the queue folder and add it to the queue.
 * Order matters: the text first, then the attachment (moved, not copied),
 * then the .QUE file that makes it a real queue entry.  Any failure undoes
 * what was done, so GALSMTP can still send the message itself.
 */
static GBOOL                       /*   TRUE if queued                     */
enqueue(
QITEM *q,
const CHAR *text,                  /*   CP437 message text                 */
const CHAR *att)                   /*   attachment to move in (or NULL)    */
{
     CHAR *clean;
     size_t len;
     FILE *fp;
     QITEM *bigger;

     qpath(q->mail.bodyfile,q->qid,"TXT");
     q->mail.cp437body=TRUE;
     len=strlen(text);
     if ((clean=(CHAR *)malloc(len*2+3)) == NULL) {
          return(FALSE);
     }
     len=sbCleanBbsText(text,clean,len*2+3);
     if ((fp=fopen(q->mail.bodyfile,"wb")) == NULL) {
          free(clean);
          audit("SMTP RELAY QUEUE ERROR","Cannot write to the SNBSMTPR "
                "folder");
          return(FALSE);
     }
     if (fwrite(clean,1,len,fp) != len) {
          fclose(fp);
          free(clean);
          DeleteFileA(q->mail.bodyfile);
          return(FALSE);
     }
     fclose(fp);
     free(clean);

     if (att != NULL) {
          qpath(q->mail.attfile,q->qid,"ATT");
          if (!MoveFileExA(att,q->mail.attfile,MOVEFILE_COPY_ALLOWED
                                              |MOVEFILE_REPLACE_EXISTING)) {
               DeleteFileA(q->mail.bodyfile);
               return(FALSE);
          }
     }

     if (nqueue >= qroom) {
          bigger=(QITEM *)realloc(queue,(qroom+32)*sizeof(QITEM));
          if (bigger == NULL) {
               goto undo;
          }
          queue=bigger;
          qroom+=32;
     }
     if (!writeque(q)) {
          goto undo;
     }
     memcpy(&queue[nqueue++],q,sizeof(QITEM));
     return(TRUE);

undo:
     if (att != NULL) {
          MoveFileExA(q->mail.attfile,att,MOVEFILE_COPY_ALLOWED);
     }
     DeleteFileA(q->mail.bodyfile);
     return(FALSE);
}

/* ======================================================================== */
/*   The timer: collect finished deliveries, start the next one             */
/* ======================================================================== */

static VOID
tick(VOID)
{
     if (!running) {
          return;                  /* shut down: let the timer lapse      */
     }
     if (!checkedgal) {
          /* first tick: every module has loaded, so GALSMTP is settled */
          checkedgal=TRUE;
          if (usemgi) {
               audit("SMTP RELAY INACTIVE","MG/I handles Internet mail on "
                     "this system");
          }
          else if (!smtponl) {
               audit("SMTP RELAY INACTIVE","Outbound SMTP is turned off in "
                     "GALSMTP (SMTPONL)");
          }
     }
     collect();
     if (cfg.enabled == 'Y' && configured() && !sbworkBusy()) {
          dispatch();
     }
     rtkick(TICKSECS,tick);
}

static VOID
collect(VOID)                      /* take in a finished delivery          */
{
     SBJOB job;
     INT idx;

     if (!sbworkCollect(&job)) {
          return;
     }
     sbworkWipe(&job);
     if ((idx=qfind(job.qid)) >= 0) {
          queue[idx].inflight=FALSE;
          finish(idx,&job.res);
     }
}

static VOID
dispatch(VOID)                     /* start delivering the next due message*/
{
     SBJOB job;
     time_t now=time(NULL);
     INT i,best=-1;

     /* the message that has been waiting longest for its turn goes first */
     for (i=0 ; i < nqueue ; i++) {
          if (!queue[i].inflight && queue[i].nexttry <= now
           && (best < 0 || queue[i].nexttry < queue[best].nexttry)) {
               best=i;
          }
     }
     if (best < 0) {
          return;
     }

     /* everything the worker needs, copied: it must not touch our data */
     setmem((CHAR *)&job,sizeof(job),0);
     job.qid=queue[best].qid;
     job.method=(cfg.method == METH_API) ? SBW_API : SBW_SMTP;
     job.apiprov=cfg.apiprov;
     stzcpy(job.host,cfg.host,sizeof(job.host));
     job.port=cfg.port;
     job.security=cfg.security;
     job.verify=(cfg.verify == 'Y');
     stzcpy(job.user,cfg.user,sizeof(job.user));
     stzcpy(job.pass,cfg.pass,sizeof(job.pass));
     stzcpy(job.helo,cfg.helo[0] != '\0' ? cfg.helo : smtpHost(),
            sizeof(job.helo));
     stzcpy(job.apihost,cfg.apihost,sizeof(job.apihost));
     stzcpy(job.apikey,cfg.apikey,sizeof(job.apikey));
     stzcpy(job.apidomain,cfg.apidomain,sizeof(job.apidomain));
     job.timeout=cfg.timeout;
     if (cfg.translog == 'Y') {
          stzcpy(job.logfile,logpath,sizeof(job.logfile));
     }
     memcpy(&job.mail,&queue[best].mail,sizeof(job.mail));
     if (sbworkSubmit(&job)) {
          queue[best].inflight=TRUE;
          queue[best].tries++;
     }
     sbworkWipe(&job);
}

/*
 * Act on a delivery outcome: delivered (remove from the queue), refused
 * for good (return to sender), or failed for now (try again later, or
 * return to sender once the message has waited too long).
 */
static VOID
finish(
INT idx,
const SBRESULT *res)
{
     QITEM *q=&queue[idx];
     CHAR why[SBR_TEXTSZ+64];

     if (res->status == SBR_OK) {
          if (cfg.auditok == 'Y') {
               audit("SMTP RELAY SENT","To %.60s from %.40s",q->mail.to,
                     q->bbsfrom);
          }
          delfiles(q->qid);
          qremove(idx);
          return;
     }

     stzcpy(q->lasterr,res->text,sizeof(q->lasterr));
     if (res->status == SBR_PERM) {
          if (cfg.auditbad == 'Y') {
               audit("SMTP RELAY REJECTED","%.40s: %.70s",q->mail.to,
                     res->text);
          }
          bounce(q,res->text);
          delfiles(q->qid);
          qremove(idx);
          return;
     }

     /* temporary failure */
     if (cfg.auditbad == 'Y') {
          audit("SMTP RELAY RETRY","%.36s (try %d): %.64s",q->mail.to,
                q->tries,res->text);
     }
     if (time(NULL)-q->queued >= (time_t)cfg.giveuphrs*3600) {
          _snprintf(why,sizeof(why)-1,"Could not be delivered for %d hours. "
                    "Last error: %s",cfg.giveuphrs,res->text);
          why[sizeof(why)-1]='\0';
          bounce(q,why);
          delfiles(q->qid);
          qremove(idx);
          return;
     }
     q->nexttry=time(NULL)+(time_t)cfg.retrymin*60;
     writeque(q);
}

/*
 * Send the BBS user a "returned mail" notice in their BBS mailbox, built
 * from the BOUNCE text in SNBSMTPR.MSG plus a copy of the original text.
 */
static VOID
bounce(
QITEM *q,
const CHAR *why)
{
     struct message msg;
     CHAR *body,*p;
     LONG bodylen;
     size_t used,room;

     if (bncbuf == NULL) {
          return;
     }
     stzcpy(tvbncto,q->mail.to,sizeof(tvbncto));
     stzcpy(tvbncwhy,why,sizeof(tvbncwhy));
     stzcpy(tvbncsubj,q->topic,sizeof(tvbncsubj));

     setmem((CHAR *)&msg,sizeof(msg),0);
     stlcpy(msg.from,smtfpx,MAXADR);
     stlcat(msg.from,MAILDAEM "@",MAXADR);
     stlcat(msg.from,smtpHost(),MAXADR);
     /* mail from no-one (or from the mailer itself) goes to the Sysop */
     if (q->bbsfrom[0] == '\0' || sameto(MAILDAEM,crpstr(q->bbsfrom,':'))) {
          stzcpy(msg.to,smtdpuid,MAXADR);
     }
     else {
          stzcpy(msg.to,q->bbsfrom,MAXADR);
     }
     stzcpy(msg.topic,"Returned mail: delivery failed",TPCSIZ);

     /* the explanation (BBS message text lines end in a bare CR) */
     setmbk(sbmb);
     clrprf();
     prfmsg(BOUNCE);
     stzcpy(bncbuf,stpans(prfbuf),TXTLEN);
     clrprf();
     rstmbk();
     for (p=bncbuf ; *p != '\0' ; p++) {
          if (*p == '\n') {
               *p='\r';
          }
     }

     /* then as much of the original message as fits */
     used=strlen(bncbuf);
     room=((size_t)TXTLEN > used+2) ? (size_t)TXTLEN-used-2 : 0;
     if (room > 0 && (body=sbReadFile(q->mail.bodyfile,&bodylen,1048576L))
         != NULL) {
          CHAR *s,*d=bncbuf+used;
          for (s=body ; *s != '\0' && room > 0 ; s++) {
               if (*s == '\n') {
                    continue;      /* CRLF back to the BBS's bare CR      */
               }
               *d++=*s;
               room--;
          }
          *d='\0';
          free(body);
     }
     simpsnd(&msg,bncbuf,NULL);
}

/* ======================================================================== */
/*   Queue files                                                             */
/* ======================================================================== */

static VOID
loadqueue(VOID)                    /* read the queue folder at startup     */
{
     WIN32_FIND_DATAA fd;
     HANDLE h;
     CHAR pattern[MAX_PATH],path[MAX_PATH];
     QITEM q,*bigger;

     _snprintf(pattern,sizeof(pattern)-1,"%s*.QUE",spooldir);
     pattern[sizeof(pattern)-1]='\0';
     if ((h=FindFirstFileA(pattern,&fd)) == INVALID_HANDLE_VALUE) {
          return;
     }
     do {
          _snprintf(path,sizeof(path)-1,"%s%s",spooldir,fd.cFileName);
          path[sizeof(path)-1]='\0';
          if (!readque(path,&q)) {
               continue;
          }
          if (nqueue >= qroom) {
               if ((bigger=(QITEM *)realloc(queue,(qroom+32)*sizeof(QITEM)))
                   == NULL) {
                    break;
               }
               queue=bigger;
               qroom+=32;
          }
          memcpy(&queue[nqueue++],&q,sizeof(q));
          if (q.qid > lastqid) {
               lastqid=q.qid;
          }
     } while (FindNextFileA(h,&fd));
     FindClose(h);
}

/*
 * The .QUE file is plain "name=value" text, one setting per line, so a
 * Sysop can look at a stuck message with Notepad.  It is written to a
 * temporary file first and then swapped in, so a crash mid-write never
 * leaves a half-written entry.
 */
static GBOOL
writeque(
const QITEM *q)
{
     CHAR path[MAX_PATH],tmp[MAX_PATH];
     FILE *fp;

     qpath(path,q->qid,"QUE");
     qpath(tmp,q->qid,"QTM");
     if ((fp=fopen(tmp,"w")) == NULL) {
          return(FALSE);
     }
     fprintf(fp,"version=1\n");
     fprintf(fp,"queued=%lld\n",(long long)q->queued);
     fprintf(fp,"nexttry=%lld\n",(long long)q->nexttry);
     fprintf(fp,"tries=%d\n",q->tries);
     fprintf(fp,"bbsfrom=%s\n",q->bbsfrom);
     fprintf(fp,"topic=%s\n",q->topic);
     fprintf(fp,"envfrom=%s\n",q->mail.envfrom);
     fprintf(fp,"fromname=%s\n",q->mail.fromname);
     fprintf(fp,"fromadr=%s\n",q->mail.fromadr);
     fprintf(fp,"replyto=%s\n",q->mail.replyto);
     fprintf(fp,"to=%s\n",q->mail.to);
     fprintf(fp,"subject=%s\n",q->mail.subject);
     fprintf(fp,"date=%s\n",q->mail.date);
     fprintf(fp,"msgid=%s\n",q->mail.msgid);
     fprintf(fp,"attname=%s\n",q->mail.attname);
     fprintf(fp,"hasatt=%d\n",q->mail.attfile[0] != '\0');
     fprintf(fp,"lasterr=%s\n",q->lasterr);
     if (fclose(fp) != 0) {
          DeleteFileA(tmp);
          return(FALSE);
     }
     if (!MoveFileExA(tmp,path,MOVEFILE_REPLACE_EXISTING)) {
          DeleteFileA(tmp);
          return(FALSE);
     }
     return(TRUE);
}

static GBOOL
readque(                           /* load one .QUE file                   */
const CHAR *path,
QITEM *q)
{
     FILE *fp;
     CHAR line[1024],*eq,*val,*fname;
     INT hasatt=0;

     setmem((CHAR *)q,sizeof(*q),0);
     fname=strrchr(path,'\\');
     q->qid=strtol(fname != NULL ? fname+1 : path,NULL,16);
     if (q->qid <= 0 || (fp=fopen(path,"r")) == NULL) {
          return(FALSE);
     }
     while (fgets(line,sizeof(line),fp) != NULL) {
          line[strcspn(line,"\r\n")]='\0';
          if ((eq=strchr(line,'=')) == NULL) {
               continue;
          }
          *eq='\0';
          val=eq+1;
          if (sameas(line,"queued")) {
               q->queued=(time_t)_atoi64(val);
          }
          else if (sameas(line,"nexttry")) {
               q->nexttry=(time_t)_atoi64(val);
          }
          else if (sameas(line,"tries")) {
               q->tries=atoi(val);
          }
          else if (sameas(line,"bbsfrom")) {
               stzcpy(q->bbsfrom,val,sizeof(q->bbsfrom));
          }
          else if (sameas(line,"topic")) {
               stzcpy(q->topic,val,sizeof(q->topic));
          }
          else if (sameas(line,"envfrom")) {
               stzcpy(q->mail.envfrom,val,sizeof(q->mail.envfrom));
          }
          else if (sameas(line,"fromname")) {
               stzcpy(q->mail.fromname,val,sizeof(q->mail.fromname));
          }
          else if (sameas(line,"fromadr")) {
               stzcpy(q->mail.fromadr,val,sizeof(q->mail.fromadr));
          }
          else if (sameas(line,"replyto")) {
               stzcpy(q->mail.replyto,val,sizeof(q->mail.replyto));
          }
          else if (sameas(line,"to")) {
               stzcpy(q->mail.to,val,sizeof(q->mail.to));
          }
          else if (sameas(line,"subject")) {
               stzcpy(q->mail.subject,val,sizeof(q->mail.subject));
          }
          else if (sameas(line,"date")) {
               stzcpy(q->mail.date,val,sizeof(q->mail.date));
          }
          else if (sameas(line,"msgid")) {
               stzcpy(q->mail.msgid,val,sizeof(q->mail.msgid));
          }
          else if (sameas(line,"attname")) {
               stzcpy(q->mail.attname,val,sizeof(q->mail.attname));
          }
          else if (sameas(line,"hasatt")) {
               hasatt=atoi(val);
          }
          else if (sameas(line,"lasterr")) {
               stzcpy(q->lasterr,val,sizeof(q->lasterr));
          }
     }
     fclose(fp);
     if (q->mail.to[0] == '\0' || q->mail.envfrom[0] == '\0') {
          return(FALSE);           /* damaged entry: leave it for the Sysop*/
     }
     qpath(q->mail.bodyfile,q->qid,"TXT");
     q->mail.cp437body=TRUE;
     if (hasatt) {
          qpath(q->mail.attfile,q->qid,"ATT");
     }
     return(TRUE);
}

static VOID
delfiles(                          /* remove a message's queue files       */
LONG qid)
{
     CHAR path[MAX_PATH];

     qpath(path,qid,"QUE");
     DeleteFileA(path);
     qpath(path,qid,"TXT");
     DeleteFileA(path);
     qpath(path,qid,"ATT");
     DeleteFileA(path);
}

static VOID
qpath(                             /* full path of a queue file            */
CHAR *dst,
LONG qid,
const CHAR *ext)
{
     _snprintf(dst,MAX_PATH-1,"%s%08lX.%s",spooldir,(unsigned long)qid,ext);
     dst[MAX_PATH-1]='\0';
}

static INT
qfind(                             /* index of a queue item, -1 if gone    */
LONG qid)
{
     INT i;

     for (i=0 ; i < nqueue ; i++) {
          if (queue[i].qid == qid) {
               return(i);
          }
     }
     return(-1);
}

static VOID
qremove(                           /* drop a queue item from memory        */
INT idx)
{
     if (idx < nqueue-1) {
          memmove(&queue[idx],&queue[idx+1],(nqueue-idx-1)*sizeof(QITEM));
     }
     nqueue--;
}

static LONG
newqid(VOID)                       /* a fresh queue id (file name)         */
{
     CHAR path[MAX_PATH];
     LONG id=(LONG)time(NULL)&0x7FFFFFFFL;

     /* ids increase over time; skip any that are somehow already in use */
     if (id <= lastqid) {
          id=lastqid+1;
     }
     for (;;) {
          qpath(path,id,"QUE");
          if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES
           && qfind(id) < 0) {
               break;
          }
          id++;
     }
     lastqid=id;
     return(id);
}

/* ======================================================================== */
/*   Addresses                                                               */
/* ======================================================================== */

/*
 * A BBS sender's Internet address, worked out exactly the way GALSMTP's
 * own sender does it: GALSMTP's address translation first, otherwise the
 * user's alias (or User-ID) at the BBS's mail host name.
 */
static VOID
cvtfrom(
CHAR *dst,                         /*   output, MAXADR bytes               */
const CHAR *src)                   /*   BBS sender (User-ID)               */
{
     stlcpy(dst,src,MAXADR);
     if (!xltGME2Int(dst)) {
          stlcpy(dst,(*alsofusr)((CHAR *)src),MAXADR);
          stlcat(dst,"@",MAXADR);
          stlcat(dst,smtpHost(),MAXADR);
     }
}

/*
 * Fill in a message's sender, From name and Reply-To from the settings.
 *
 * From: with a fixed From address configured (the usual case for relays
 * that only accept verified senders) mail goes out from that address;
 * otherwise from the user's own BBS address.
 *
 * Reply-To ("Reply-To address" setting):
 *   blank (automatic) - the user's own address when a fixed From address
 *                       is used, so answers still reach them; none when
 *                       mail is already from the user's address
 *   NONE              - never a Reply-To header
 *   an address        - always that address
 */
static VOID
setsender(
QITEM *q,
const CHAR *useradr,               /*   user's Internet address            */
const CHAR *userid)                /*   user's User-ID (for {USER})        */
{
     CHAR tmpl[SBM_NAMESZ];

     if (cfg.fromadr[0] != '\0') {
          stzcpy(q->mail.envfrom,cfg.fromadr,sizeof(q->mail.envfrom));
          stzcpy(q->mail.fromadr,cfg.fromadr,sizeof(q->mail.fromadr));
     }
     else {
          stzcpy(q->mail.envfrom,useradr,sizeof(q->mail.envfrom));
          stzcpy(q->mail.fromadr,useradr,sizeof(q->mail.fromadr));
     }
     sbReplyTo(cfg.replyto,cfg.fromadr[0] != '\0',useradr,
               q->mail.replyto,sizeof(q->mail.replyto));
     fillname(tmpl,sizeof(tmpl),cfg.fromname,userid);
     sbCp437ToUtf8(tmpl,q->mail.fromname,sizeof(q->mail.fromname));
}

static VOID
fillname(                          /* expand {USER} and {BBS} in From name */
CHAR *dst,
size_t dstsz,
const CHAR *tmpl,
const CHAR *userid)
{
     const CHAR *p;
     size_t len=0;

     for (p=tmpl ; *p != '\0' && len < dstsz-1 ; ) {
          const CHAR *sub=NULL;
          size_t skip=0;

          if (_strnicmp(p,"{USER}",6) == 0) {
               sub=userid;
               skip=6;
          }
          else if (_strnicmp(p,"{BBS}",5) == 0) {
               sub=bbsttl;
               skip=5;
          }
          if (sub != NULL) {
               while (*sub != '\0' && len < dstsz-1) {
                    dst[len++]=*sub++;
               }
               p+=skip;
          }
          else {
               dst[len++]=*p++;
          }
     }
     dst[len]='\0';
     sanitize(dst);
}

static GBOOL
ourdomain(                         /* is the address one of our own hosts? */
const CHAR *to)
{
     const CHAR *at=strrchr(to,'@');

     return(at != NULL && ourHost(at+1));
}

/* ======================================================================== */
/*   Settings                                                                */
/* ======================================================================== */

/*
 * Switch API provider.  The API host follows along while it is blank or
 * still one of the providers' usual hosts; a host the Sysop typed in (a
 * regional one, say) is left alone.
 */
static VOID
setprov(                           /* choose the HTTP API provider         */
INT prov)                          /*   SBAPI_xxx                          */
{
     INT i;
     GBOOL usual=(cfg.apihost[0] == '\0');

     for (i=0 ; i < SBAPI_NPROV ; i++) {
          if (sameas(cfg.apihost,sbapiDefaultHost(i))) {
               usual=TRUE;
          }
     }
     cfg.apiprov=(CHAR)prov;
     if (usual) {
          stzcpy(cfg.apihost,sbapiDefaultHost(prov),sizeof(cfg.apihost));
     }
}

static GBOOL
configured(VOID)                   /* enough settings to attempt delivery? */
{
     return(missing() == NULL);
}

static const CHAR *                /*   the first setting missing, or NULL */
missing(VOID)                      /* what delivery still needs            */
{
     if (cfg.method == METH_API) {
          if (cfg.apikey[0] == '\0') {
               return("API key");
          }
          if (cfg.apihost[0] == '\0') {
               return("API host");
          }
          if (cfg.apiprov == SBAPI_MAILGUN && cfg.apidomain[0] == '\0') {
               return("Mailgun domain");
          }
          return(NULL);
     }
     if (cfg.host[0] == '\0') {
          return("SMTP relay host");
     }
     if (cfg.port <= 0) {
          return("SMTP relay port");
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
     cfg.method=METH_SMTP;
     cfg.security=SBSEC_STARTTLS;
     cfg.verify='Y';
     cfg.auditok='N';
     cfg.auditbad='Y';
     cfg.translog='N';
     cfg.holdmail='N';             /* GALSMTP sends if the relay is off   */
     cfg.port=587;
     cfg.retrymin=15;
     cfg.giveuphrs=72;
     cfg.timeout=30;
     stzcpy(cfg.apihost,"api.smtp2go.com",sizeof(cfg.apihost));
     stzcpy(cfg.fromname,"{USER}",sizeof(cfg.fromname));
}

static VOID
cfgload(VOID)                      /* read the settings record             */
{
     struct sbcfg rec;

     cfgdefaults();
     if (cfgbb == NULL) {
          audit("SMTP RELAY SETTINGS","SNBSMTPR.DAT could not be opened; "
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
     struct sbcfg rec;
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
          audit("SMTP RELAY SETTINGS","Could not save SNBSMTPR.DAT");
     }
     return(ok);
}

/* ======================================================================== */
/*   Sysop settings editor (the module's menu entry)                        */
/* ======================================================================== */

GBOOL
sbentry(VOID)                      /* input while the user is in the module*/
{
     CHAR line[256];
     INT n;

     setmbk(sbmb);
     if (haskey("SYSOP") != 1) {
          prfmsg(SYSONLY);
          outprf(usrnum);
          rstmbk();
          return(0);
     }
     btuxnf(usrnum,0,19);          /* no "More?" pauses on these screens  */
     /*
      * The whole line as typed (rstrin() puts back the spaces the BBS took
      * out when it split the line into words), trimmed at both ends, so
      * values such as a From name can contain spaces.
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
               const FIELD *f=&fields[n-1];     /* "H 12": help on a setting */

               sprintf(tvrownum,"%d",n);
               stzcpy(tvrowname,f->name,sizeof(tvrowname));
               stzcpy(tvhint,f->hint,sizeof(tvhint));
               prfmsg(f->help);
          }
          else if (sameas(line,"T")) {
               usrptr->substt=ST_TESTADR;
               prfmsg(TESTASK);
          }
          else if (sameas(line,"Q")) {
               showqueue();
          }
          else if (sameas(line,"R")) {
               retryall();
               setstatus();
               prfmsg(RETRYOK);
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
     case ST_TESTADR:
          usrptr->substt=ST_MENU;
          if (line[0] == '\0') {
               showmenu();
               break;
          }
          stzcpy(tvtestto,line,sizeof(tvtestto));
          if (queuetest(line)) {
               prfmsg(TESTOK);
          }
          else {
               prfmsg(TESTBAD);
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
static const CHAR *methkeys[]={"SMTP","SMTP2GO","SENDGRID","MAILGUN","BREVO"};
static const CHAR *methdesc[]={
     "log in to your relay's mail server (settings 3-8)",
     "SMTP2GO web API (API key: setting 10)",
     "SendGrid web API (API key: setting 10)",
     "Mailgun web API (API key 10, domain 11)",
     "Brevo web API (API key: setting 10)"
};
static const CHAR *seckeys[]={"STARTTLS","TLS","NONE"};
static const CHAR *secdesc[]={
     "plain connect, then encrypt (ports 587, 2525)",
     "encrypted from the start, also called SSL (465)",
     "no encryption (not recommended)"
};
static const CHAR *ynkeys[]={"YES","NO"};

static INT                         /*   0 = not a list setting             */
nchoices(                          /* how many choices a setting has       */
const FIELD *f)
{
     switch (f->type) {
     case FT_METHOD:
          return((INT)(sizeof(methkeys)/sizeof(methkeys[0])));
     case FT_SEC:
          return((INT)(sizeof(seckeys)/sizeof(seckeys[0])));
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
     case FT_METHOD:
          return(methkeys[i]);
     case FT_SEC:
          return(seckeys[i]);
     }
     return(ynkeys[i]);
}

static const CHAR *                /*   "" if none                         */
choicedesc(                        /* a choice's description in the list   */
const FIELD *f,
INT i)
{
     switch (f->type) {
     case FT_METHOD:
          return(methdesc[i]);
     case FT_SEC:
          return(secdesc[i]);
     }
     return("");
}

static INT                         /*   index of the value set now         */
curchoice(
const FIELD *f)
{
     const CHAR *p=((const CHAR *)&cfg)+f->off;

     switch (f->type) {
     case FT_METHOD:
          if (*p != METH_API) {
               return(0);
          }
          return(cfg.apiprov >= 0 && cfg.apiprov < SBAPI_NPROV
                 ? 1+cfg.apiprov : 1);
     case FT_SEC:
          return(*p == SBSEC_TLS ? 1 : *p == SBSEC_NONE ? 2 : 0);
     }
     return(*p == 'Y' ? 0 : 1);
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
     audit("SMTP RELAY SETTINGS","%s changed %s",usaptr->userid,f->name);
     stzcpy(tvrowname,f->name,sizeof(tvrowname));
     prfmsg(SAVED);
     curpage[usrnum]=pageof(editfld[usrnum]);
     showmenu();
}

static const CHAR *                /*   method it is not used with, or NULL*/
unused(                            /* does this setting apply right now?   */
const FIELD *f)
{
     GBOOL smtponly=(f->off == offsetof(struct sbcfg,host)
                  || f->off == offsetof(struct sbcfg,port)
                  || f->off == offsetof(struct sbcfg,security)
                  || f->off == offsetof(struct sbcfg,verify)
                  || f->off == offsetof(struct sbcfg,user)
                  || f->off == offsetof(struct sbcfg,pass)
                  || f->off == offsetof(struct sbcfg,helo));
     GBOOL apionly=(f->off == offsetof(struct sbcfg,apihost)
                 || f->off == offsetof(struct sbcfg,apikey));
     GBOOL mgonly=(f->off == offsetof(struct sbcfg,apidomain));

     if (cfg.method != METH_API) {
          return(apionly || mgonly ? "SMTP" : NULL);
     }
     if (smtponly || (mgonly && cfg.apiprov != SBAPI_MAILGUN)) {
          return(sbapiName(cfg.apiprov));
     }
     return(NULL);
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
     INT i,k,len;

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
          if (unused(&fields[i]) != NULL) {
               _snprintf(tvrowval,sizeof(tvrowval)-1,"(not used with %s)",
                         unused(&fields[i]));
               tvrowval[sizeof(tvrowval)-1]='\0';
          }
          /* a long value is shortened on the menu (shown in full when edited) */
          if ((len=(INT)strlen(tvrowval)) > ROWVALW) {
               strcpy(tvrowval+ROWVALW-3,"...");
          }
          prfmsg(SETROW);
     }
     prfmsg(MAINFTR);
     prfmsg(PROMPT);
     menushown=TRUE;
}

static VOID
showqueue(VOID)                    /* list waiting messages                */
{
     time_t now=time(NULL);
     INT i,shown=0;

     setstatus();
     prfmsg(QHDR);
     for (i=0 ; i < nqueue && shown < 12 ; i++,shown++) {   /* fits 24 lines */
          LONG mins=(LONG)((now-queue[i].queued)/60);

          stzcpy(tvqto,queue[i].mail.to,sizeof(tvqto));
          if (mins < 60) {
               sprintf(tvqage,"%ldm",mins);
          }
          else {
               sprintf(tvqage,"%ldh%02ldm",mins/60,mins%60);
          }
          sprintf(tvqtries,"%d",queue[i].tries);
          stzcpy(tvqerr,queue[i].inflight ? "(sending now)"
                 : queue[i].lasterr[0] != '\0' ? queue[i].lasterr
                 : "(waiting)",sizeof(tvqerr));
          prfmsg(QROW);
     }
     if (nqueue == 0) {
          prfmsg(QEMPTY);
     }
     else if (nqueue > shown) {
          sprintf(tvstatus,"%d more not shown",nqueue-shown);
          prfmsg(QMORE);
     }
}

static VOID
setstatus(VOID)                    /* one-line summary for the screens     */
{
     const CHAR *state;
     CHAR why[80];

     if (cfg.enabled != 'Y') {
          state=(cfg.holdmail == 'Y') ? "relay OFF, holding mail"
                                      : "relay OFF (GALSMTP sends mail)";
     }
     else if (!configured()) {
          _snprintf(why,sizeof(why)-1,cfg.holdmail == 'Y'
                    ? "needs %s, holding mail"
                    : "relay ON, needs %s",missing());
          why[sizeof(why)-1]='\0';
          state=why;
     }
     else if (!smtponl) {
          state="relay ON, but GALSMTP outbound is off";
     }
     else {
          state="relay ON";
     }
     _snprintf(tvstatus,sizeof(tvstatus)-1,"%s; %d message%s queued",state,
               nqueue,nqueue == 1 ? "" : "s");
     tvstatus[sizeof(tvstatus)-1]='\0';
}

static VOID
fieldvalue(                        /* a setting's value, for display       */
const FIELD *f,
CHAR *dst,
size_t dstsz)
{
     const CHAR *p=((const CHAR *)&cfg)+f->off;

     switch (f->type) {
     case FT_YN:
          stzcpy(dst,*p == 'Y' ? "YES" : "NO",dstsz);
          break;
     case FT_NUM:
          _snprintf(dst,dstsz-1,"%d",*(const INT *)p);
          dst[dstsz-1]='\0';
          break;
     case FT_METHOD:
          if (*p == METH_API) {
               _snprintf(dst,dstsz-1,"API (%s)",sbapiName(cfg.apiprov));
               dst[dstsz-1]='\0';
          }
          else {
               stzcpy(dst,"SMTP",dstsz);
          }
          break;
     case FT_SEC:
          stzcpy(dst,*p == SBSEC_TLS ? "TLS" : *p == SBSEC_STARTTLS
                 ? "STARTTLS" : "NONE",dstsz);
          break;
     case FT_SECRET:
          stzcpy(dst,*p != '\0' ? "(set)" : "(not set)",dstsz);
          break;
     case FT_REPLY:
          stzcpy(dst,*p == '\0' ? "(automatic)" : p,dstsz);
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
          n=atoi(input);
          if (n < f->min || n > f->max || strspn(input,"0123456789")
                                          != strlen(input)) {
               return(FALSE);
          }
          *(INT *)p=n;
          return(TRUE);
     case FT_METHOD:
          if (sameas(input,"SMTP") || sameas(input,"S")) {
               *p=METH_SMTP;
          }
          else if (sameas(input,"SMTP2GO") || sameas(input,"API")
                || sameas(input,"A")) {
               *p=METH_API;
               setprov(SBAPI_SMTP2GO);
          }
          else if (sameas(input,"SENDGRID") || sameas(input,"SG")) {
               *p=METH_API;
               setprov(SBAPI_SENDGRID);
          }
          else if (sameas(input,"MAILGUN") || sameas(input,"MG")) {
               *p=METH_API;
               setprov(SBAPI_MAILGUN);
          }
          else if (sameas(input,"BREVO")) {
               *p=METH_API;
               setprov(SBAPI_BREVO);
          }
          else {
               return(FALSE);
          }
          return(TRUE);
     case FT_SEC:
          if (sameas(input,"NONE")) {
               *p=SBSEC_NONE;
          }
          else if (sameas(input,"STARTTLS")) {
               *p=SBSEC_STARTTLS;
          }
          else if (sameas(input,"TLS") || sameas(input,"SSL")) {
               *p=SBSEC_TLS;
          }
          else {
               return(FALSE);
          }
          return(TRUE);
     case FT_REPLY:
          if (sameas(input,"NONE")) {
               setmem(p,(UINT)f->size,0);
               stzcpy(p,"NONE",(INT)f->size);
               return(TRUE);
          }
          if (!sameas(input,"-") && (strchr(input,'@') == NULL
                                  || strchr(input,' ') != NULL)) {
               return(FALSE);      /* must look like an e-mail address    */
          }
          /* fall through: stored like any other text setting */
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

/*
 * Queue a short test message through the normal path, so a Sysop can
 * check the whole chain (queue, worker, relay) from the BBS itself.
 */
static GBOOL
queuetest(
const CHAR *to)
{
     QITEM q;
     CHAR useradr[MAXADR];
     GBOOL ok;

     if (strchr(to,'@') == NULL || strchr(to,' ') != NULL
      || strlen(to) >= SBM_ADRSZ) {
          stzcpy(tvhint,"That does not look like an e-mail address",
                 sizeof(tvhint));
          return(FALSE);
     }
     if (!configured()) {
          stzcpy(tvhint,"Relay settings are incomplete",sizeof(tvhint));
          return(FALSE);
     }

     setmem((CHAR *)&q,sizeof(q),0);
     q.qid=newqid();
     q.queued=q.nexttry=time(NULL);
     stzcpy(q.bbsfrom,usaptr->userid,sizeof(q.bbsfrom));
     stzcpy(q.topic,"Better SMTP Relay test",sizeof(q.topic));
     cvtfrom(useradr,usaptr->userid);
     setsender(&q,useradr,usaptr->userid);
     stzcpy(q.mail.to,to,sizeof(q.mail.to));
     sbCp437ToUtf8(q.topic,q.mail.subject,sizeof(q.mail.subject));
     sbRfc5322Date(q.mail.date,sizeof(q.mail.date));
     sbMakeMsgId(q.mail.msgid,sizeof(q.mail.msgid),smtpHost());

     /* the body comes from the TESTMSG text in SNBSMTPR.MSG */
     stzcpy(tvtestby,usaptr->userid,sizeof(tvtestby));
     clrprf();
     prfmsg(TESTMSG);
     stzcpy(bncbuf,stpans(prfbuf),TXTLEN);
     clrprf();
     ok=enqueue(&q,bncbuf,NULL);
     if (!ok) {
          stzcpy(tvhint,"Could not write to the SNBSMTPR folder",
                 sizeof(tvhint));
     }
     return(ok);
}

static VOID
retryall(VOID)                     /* make every waiting message due now   */
{
     time_t now=time(NULL);
     INT i;

     for (i=0 ; i < nqueue ; i++) {
          if (!queue[i].inflight) {
               queue[i].nexttry=now;
          }
     }
}

VOID
sbhangup(VOID)                     /* user hung up: forget editor state    */
{
     editfld[usrnum]=0;
     curpage[usrnum]=0;
}

/* ======================================================================== */
/*   Shutdown and helpers                                                    */
/* ======================================================================== */

VOID
sbshutdown(VOID)                   /* clean BBS shutdown                   */
{
     /*
      * Stop the timer and the worker.  A message being sent right now
      * stays in the queue folder and is tried again after the restart.
      */
     running=FALSE;
     sbworkStop(5000);
     SecureZeroMemory(&cfg,sizeof(cfg));
     if (cfgbb != NULL) {
          dfaClose(cfgbb);
          cfgbb=NULL;
     }
     if (sbmb != NULL) {
          clsmsg(sbmb);
          sbmb=NULL;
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

static VOID
sanitize(                          /* remove control characters in place   */
CHAR *s)
{
     for ( ; *s != '\0' ; s++) {
          if ((UCHAR)*s < 0x20) {
               *s=' ';
          }
     }
}

VOID EXPORT
end_snbsmtpr(VOID)                 /* marks the end of the code for crash  */
{                                  /* report (GALEXCEP.OUT) analysis       */
}
