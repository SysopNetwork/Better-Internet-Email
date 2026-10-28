/***************************************************************************
 *                                                                         *
 *   SBSEND.C                                                              *
 *                                                                         *
 *   Better SMTP Relay (SNBSMTPR) for The Major BBS v10                    *
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   Command-line test tool for the relay delivery code.  It runs the     *
 *   exact message-building, SMTP/TLS and API code the module uses,       *
 *   without a BBS, so delivery problems can be diagnosed from a Command  *
 *   Prompt.                                                               *
 *                                                                         *
 *   Usage:                                                                *
 *     SBSEND test   <port> <none|starttls|tls>  connect + login only      *
 *     SBSEND matrix                             test every port and mode  *
 *     SBSEND send   <port> <none|starttls|tls>  send a test message       *
 *     SBSEND api                                send a test via SMTP2GO   *
 *     SBSEND sendgrid                           send a test via SendGrid  *
 *     SBSEND mailgun                            send a test via Mailgun   *
 *     SBSEND brevo                              send a test via Brevo     *
 *     SBSEND mime                               print the test message    *
 *                                                                         *
 *   Settings are read from SBSEND.INI next to the program (see           *
 *   SBSEND.INI.EXAMPLE).  Never commit a real SBSEND.INI.                 *
 *                                                                         *
 ***************************************************************************/

#include "SBSMTP.H"
#include "SBAPI.H"
#include "SBMAIL.H"
#include "SBUTIL.H"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <io.h>
#include <fcntl.h>

typedef struct cfg {               /* settings from SBSEND.INI             */
     CHAR host[256];
     CHAR user[128];
     CHAR pass[128];
     CHAR helo[256];
     CHAR from[256];
     CHAR fromname[128];
     CHAR replyto[256];
     CHAR to[256];
     CHAR attach[MAX_PATH];
     CHAR apihost[256];
     CHAR apikey[128];
     CHAR sghost[256];
     CHAR sgkey[128];
     BOOL sgsandbox;
     CHAR mghost[256];
     CHAR mgdomain[256];
     CHAR mgkey[128];
     BOOL mgtestmode;
     CHAR bvhost[256];
     CHAR bvkey[128];
     BOOL bvsandbox;
     INT timeout;
     BOOL verify;
     BOOL verbose;
} CFG;

typedef struct msgsrc {            /* in-memory message reader             */
     const CHAR *text;
     size_t pos,len;
} MSGSRC;

static VOID loadcfg(CFG *c);
static INT parsesec(const CHAR *name);
static const CHAR *secname(INT sec);
static BOOL buildmail(const CFG *c, const CHAR *how, SBMAIL *m);
static VOID runone(const CFG *c, INT port, INT sec, BOOL send, BOOL quiet,
                   SBRESULT *res);
static VOID showresult(const SBRESULT *res, const CHAR *codename);
static VOID printlog(VOID *ctx, const CHAR *line);
static INT readmsg(VOID *ctx, CHAR *buf, INT max);
static VOID usage(VOID);

INT
main(
INT argc,
CHAR *argv[])
{
     WSADATA wsa;
     CFG c;
     SBRESULT res;
     INT rc=0;

     if (argc < 2) {
          usage();
          return(2);
     }
     if (WSAStartup(MAKEWORD(2,2),&wsa) != 0) {
          printf("Winsock failed to start\n");
          return(1);
     }
     loadcfg(&c);

     if (_stricmp(argv[1],"mime") == 0) {
          /* show exactly what SMTP delivery would send */
          SBMAIL m;
          CHAR *mime,err[128];
          LONG len;

          if (!buildmail(&c,"preview",&m)) {
               return(1);
          }
          if ((mime=sbmailBuildMime(&m,&len,err,sizeof(err))) == NULL) {
               printf("%s\n",err);
               return(1);
          }
          _setmode(_fileno(stdout),_O_BINARY);     /* keep CRLF as-is   */
          fwrite(mime,1,(size_t)len,stdout);
          free(mime);
     }
     else if (_stricmp(argv[1],"matrix") == 0) {
          /* every port and security mode the relay is documented to offer */
          static const struct { INT port; INT sec; } combos[]={
               {2525,SBSEC_NONE},{8025,SBSEC_NONE},{587,SBSEC_NONE},
               {80,SBSEC_NONE},{25,SBSEC_NONE},
               {2525,SBSEC_STARTTLS},{8025,SBSEC_STARTTLS},
               {587,SBSEC_STARTTLS},{80,SBSEC_STARTTLS},{25,SBSEC_STARTTLS},
               {465,SBSEC_TLS},{8465,SBSEC_TLS},{443,SBSEC_TLS}
          };
          INT i,passed=0,total=(INT)(sizeof(combos)/sizeof(combos[0]));

          printf("Relay %s, login %s\n\n",c.host,
                 c.user[0] != '\0' ? "configured" : "NOT configured");
          printf("%-6s %-9s %-7s %-9s %-9s %s\n","PORT","SECURITY","RESULT",
                 "TLS","LOGIN","DETAIL");
          for (i=0 ; i < total ; i++) {
               runone(&c,combos[i].port,combos[i].sec,FALSE,TRUE,&res);
               printf("%-6d %-9s %-7s %-9s %-9s %s\n",combos[i].port,
                      secname(combos[i].sec),
                      res.status == SBR_OK ? "PASS" : "FAIL",
                      res.tlsinfo[0] != '\0' ? res.tlsinfo : "-",
                      res.authmech[0] != '\0' ? res.authmech : "-",
                      res.status == SBR_OK ? "" : res.text);
               if (res.status == SBR_OK) {
                    passed++;
               }
          }
          printf("\n%d of %d passed\n",passed,total);
          rc=(passed == total) ? 0 : 1;
     }
     else if (_stricmp(argv[1],"api") == 0
           || _stricmp(argv[1],"sendgrid") == 0
           || _stricmp(argv[1],"mailgun") == 0
           || _stricmp(argv[1],"brevo") == 0) {
          SBAPICFG ac;
          SBMAIL m;
          BOOL sg=(_stricmp(argv[1],"sendgrid") == 0);
          BOOL mg=(_stricmp(argv[1],"mailgun") == 0);
          BOOL bv=(_stricmp(argv[1],"brevo") == 0);

          memset(&ac,0,sizeof(ac));
          if (bv) {
               ac.provider=SBAPI_BREVO;
               ac.host=c.bvhost;
               ac.key=c.bvkey;
               ac.sandbox=c.bvsandbox;
          }
          else if (mg) {
               ac.provider=SBAPI_MAILGUN;
               ac.host=c.mghost;
               ac.domain=c.mgdomain;
               ac.key=c.mgkey;
               ac.sandbox=c.mgtestmode;
          }
          else if (sg) {
               ac.provider=SBAPI_SENDGRID;
               ac.host=c.sghost;
               ac.key=c.sgkey;
               ac.sandbox=c.sgsandbox;
          }
          else {
               ac.provider=SBAPI_SMTP2GO;
               ac.host=c.apihost;
               ac.key=c.apikey;
          }
          if (ac.key[0] == '\0') {
               printf("This test needs [%s] key= in SBSEND.INI\n",
                      bv ? "brevo" : mg ? "mailgun" : sg ? "sendgrid"
                                                         : "api");
               return(2);
          }
          if (!buildmail(&c,bv ? "Brevo API" : mg ? "Mailgun API"
                            : sg ? "SendGrid API" : "HTTP API",&m)) {
               return(1);
          }
          ac.timeout=c.timeout;
          ac.log=printlog;
          sbapiSend(&ac,&m,&res);
          showresult(&res,"HTTP");
          rc=(res.status == SBR_OK) ? 0 : 1;
     }
     else if ((_stricmp(argv[1],"test") == 0 || _stricmp(argv[1],"send") == 0)
           && argc >= 4) {
          INT sec=parsesec(argv[3]);

          if (sec < 0) {
               usage();
               return(2);
          }
          runone(&c,atoi(argv[2]),sec,_stricmp(argv[1],"send") == 0,FALSE,
                 &res);
          showresult(&res,"code");
          rc=(res.status == SBR_OK) ? 0 : 1;
     }
     else {
          usage();
          rc=2;
     }
     WSACleanup();
     return(rc);
}

static BOOL
buildmail(                         /* make a test message the module's way */
const CFG *c,
const CHAR *how,                   /*   delivery method, for the subject   */
SBMAIL *m)
{
     /*
      * The body is written the way BBS text arrives: CP437 characters,
      * ANSI colour codes and CR-only line endings.  The module's own
      * conversion routines turn it into clean UTF-8 with CRLF lines, so
      * this exercises the real conversion path end to end.
      */
     static const CHAR bbstext[]=
          "\x1B[1;33mThis is a test message from the SNBSMTPR test tool."
          "\x1B[0m\r"
          "\r"
          "CP437 box drawing: \xC9\xCD\xCD\xCD\xBB  accents: caf\x82 "
          "na\x8Bve  symbols: \xF8 \xF1 \xE3\r"
          ".This line starts with a dot to test dot-stuffing.\r"
          "A line with trailing spaces   \r";
     CHAR cleaned[sizeof(bbstext)*2+3],utf8[sizeof(cleaned)*3];
     CHAR tmpdir[MAX_PATH],subj[128];
     FILE *fp;

     if (c->from[0] == '\0' || c->to[0] == '\0') {
          printf("Sending needs [relay] from= and to= in SBSEND.INI\n");
          return(FALSE);
     }
     memset(m,0,sizeof(*m));
     sbStrCopy(m->envfrom,c->from,sizeof(m->envfrom));
     sbStrCopy(m->fromadr,c->from,sizeof(m->fromadr));
     sbStrCopy(m->fromname,c->fromname,sizeof(m->fromname));
     sbStrCopy(m->replyto,c->replyto,sizeof(m->replyto));
     sbStrCopy(m->to,c->to,sizeof(m->to));
     _snprintf(subj,sizeof(subj)-1,"SNBSMTPR test (%s) \xC4 caf\x82",how);
     subj[sizeof(subj)-1]='\0';
     sbCp437ToUtf8(subj,m->subject,sizeof(m->subject));
     sbRfc5322Date(m->date,sizeof(m->date));
     sbMakeMsgId(m->msgid,sizeof(m->msgid),c->helo);

     sbCleanBbsText(bbstext,cleaned,sizeof(cleaned));
     sbCp437ToUtf8(cleaned,utf8,sizeof(utf8));
     GetTempPathA(sizeof(tmpdir),tmpdir);
     _snprintf(m->bodyfile,sizeof(m->bodyfile)-1,"%sSBSEND.TXT",tmpdir);
     if ((fp=fopen(m->bodyfile,"wb")) == NULL) {
          printf("Could not write %s\n",m->bodyfile);
          return(FALSE);
     }
     fwrite(utf8,1,strlen(utf8),fp);
     fclose(fp);

     if (c->attach[0] != '\0') {
          const CHAR *slash=strrchr(c->attach,'\\');
          sbStrCopy(m->attfile,c->attach,sizeof(m->attfile));
          sbStrCopy(m->attname,slash != NULL ? slash+1 : c->attach,
                    sizeof(m->attname));
     }
     return(TRUE);
}

static VOID
runone(                            /* one SMTP connection attempt          */
const CFG *c,
INT port,
INT sec,
BOOL send,
BOOL quiet,
SBRESULT *res)
{
     SBSMTPCFG sc;
     SBNET n;
     SBMAIL m;
     MSGSRC src;
     CHAR *mime,err[128],how[64];
     LONG len;

     memset(&sc,0,sizeof(sc));
     sc.host=c->host;
     sc.port=port;
     sc.security=sec;
     sc.verify=c->verify;
     sc.user=c->user;
     sc.pass=c->pass;
     sc.helo=c->helo;
     sc.timeout=c->timeout;
     sc.log=(quiet && !c->verbose) ? NULL : printlog;
     sbnetInit(&n);

     if (!send) {
          sbsmtpSend(&sc,&n,NULL,NULL,NULL,NULL,0,res);
          return;
     }
     _snprintf(how,sizeof(how)-1,"SMTP port %d, %s",port,secname(sec));
     how[sizeof(how)-1]='\0';
     memset(res,0,sizeof(*res));
     res->status=SBR_TEMP;
     if (!buildmail(c,how,&m)) {
          sbStrCopy(res->text,"Could not build the test message",
                    sizeof(res->text));
          return;
     }
     if ((mime=sbmailBuildMime(&m,&len,err,sizeof(err))) == NULL) {
          sbStrCopy(res->text,err,sizeof(res->text));
          return;
     }
     src.text=mime;
     src.pos=0;
     src.len=(size_t)len;
     sbsmtpSend(&sc,&n,m.envfrom,m.to,readmsg,&src,len,res);
     free(mime);
}

static VOID
showresult(
const SBRESULT *res,
const CHAR *codename)
{
     printf("\nResult: %s  (stage %s, %s %d)\n%s\n",
            res->status == SBR_OK ? "OK" : res->status == SBR_TEMP
            ? "TEMPORARY FAILURE (would retry)"
            : "PERMANENT FAILURE (would bounce)",
            res->stage,codename,res->code,res->text);
}

static INT
readmsg(                           /* in-memory message reader             */
VOID *ctx,
CHAR *buf,
INT max)
{
     MSGSRC *s=(MSGSRC *)ctx;
     size_t left=s->len-s->pos;

     if (left > (size_t)max) {
          left=(size_t)max;
     }
     memcpy(buf,s->text+s->pos,left);
     s->pos+=left;
     return((INT)left);
}

static VOID
printlog(                          /* print one transcript line            */
VOID *ctx,
const CHAR *line)
{
     (VOID)ctx;
     printf("%s\n",line);
}

static VOID
loadcfg(                           /* read SBSEND.INI next to the program  */
CFG *c)
{
     CHAR ini[MAX_PATH],*slash;

     memset(c,0,sizeof(*c));
     GetModuleFileNameA(NULL,ini,sizeof(ini));
     if ((slash=strrchr(ini,'\\')) != NULL) {
          slash[1]='\0';
     }
     sbStrCat(ini,"SBSEND.INI",sizeof(ini));
     if (GetFileAttributesA(ini) == INVALID_FILE_ATTRIBUTES) {
          sbStrCopy(ini,".\\SBSEND.INI",sizeof(ini));
     }
     GetPrivateProfileStringA("relay","host","",c->host,sizeof(c->host),ini);
     GetPrivateProfileStringA("relay","user","",c->user,sizeof(c->user),ini);
     GetPrivateProfileStringA("relay","pass","",c->pass,sizeof(c->pass),ini);
     GetPrivateProfileStringA("relay","helo","localhost",c->helo,
                              sizeof(c->helo),ini);
     GetPrivateProfileStringA("relay","from","",c->from,sizeof(c->from),ini);
     GetPrivateProfileStringA("relay","fromname","",c->fromname,
                              sizeof(c->fromname),ini);
     GetPrivateProfileStringA("relay","replyto","",c->replyto,
                              sizeof(c->replyto),ini);
     GetPrivateProfileStringA("relay","to","",c->to,sizeof(c->to),ini);
     GetPrivateProfileStringA("relay","attach","",c->attach,
                              sizeof(c->attach),ini);
     GetPrivateProfileStringA("api","host","api.smtp2go.com",c->apihost,
                              sizeof(c->apihost),ini);
     GetPrivateProfileStringA("api","key","",c->apikey,sizeof(c->apikey),ini);
     GetPrivateProfileStringA("sendgrid","host",
                              sbapiDefaultHost(SBAPI_SENDGRID),c->sghost,
                              sizeof(c->sghost),ini);
     GetPrivateProfileStringA("sendgrid","key","",c->sgkey,sizeof(c->sgkey),
                              ini);
     c->sgsandbox=GetPrivateProfileIntA("sendgrid","sandbox",0,ini) != 0;
     GetPrivateProfileStringA("mailgun","host",
                              sbapiDefaultHost(SBAPI_MAILGUN),c->mghost,
                              sizeof(c->mghost),ini);
     GetPrivateProfileStringA("mailgun","domain","",c->mgdomain,
                              sizeof(c->mgdomain),ini);
     GetPrivateProfileStringA("mailgun","key","",c->mgkey,sizeof(c->mgkey),
                              ini);
     c->mgtestmode=GetPrivateProfileIntA("mailgun","testmode",0,ini) != 0;
     GetPrivateProfileStringA("brevo","host",sbapiDefaultHost(SBAPI_BREVO),
                              c->bvhost,sizeof(c->bvhost),ini);
     GetPrivateProfileStringA("brevo","key","",c->bvkey,sizeof(c->bvkey),ini);
     c->bvsandbox=GetPrivateProfileIntA("brevo","sandbox",0,ini) != 0;
     c->timeout=(INT)GetPrivateProfileIntA("relay","timeout",30,ini);
     c->verify=GetPrivateProfileIntA("relay","verify",1,ini) != 0;
     c->verbose=GetPrivateProfileIntA("relay","verbose",0,ini) != 0;
}

static INT
parsesec(
const CHAR *name)
{
     if (_stricmp(name,"none") == 0) {
          return(SBSEC_NONE);
     }
     if (_stricmp(name,"starttls") == 0) {
          return(SBSEC_STARTTLS);
     }
     if (_stricmp(name,"tls") == 0 || _stricmp(name,"ssl") == 0) {
          return(SBSEC_TLS);
     }
     return(-1);
}

static const CHAR *
secname(
INT sec)
{
     switch (sec) {
     case SBSEC_STARTTLS:
          return("STARTTLS");
     case SBSEC_TLS:
          return("TLS");
     default:
          return("NONE");
     }
}

static VOID
usage(VOID)
{
     printf("SNBSMTPR relay test tool\n\n"
            "  SBSEND test   <port> <none|starttls|tls>   connect and log in\n"
            "  SBSEND matrix                              test all ports/modes\n"
            "  SBSEND send   <port> <none|starttls|tls>   send a test message\n"
            "  SBSEND api                                 send a test via SMTP2GO\n"
            "  SBSEND sendgrid                            send a test via SendGrid\n"
            "  SBSEND mailgun                             send a test via Mailgun\n"
            "  SBSEND brevo                               send a test via Brevo\n"
            "  SBSEND mime                                show the test message\n"
            "\nSettings are read from SBSEND.INI (see SBSEND.INI.EXAMPLE).\n");
}
