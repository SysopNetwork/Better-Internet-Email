/***************************************************************************
 *                                                                         *
 *   IEFETCH.C                                                             *
 *                                                                         *
 *   Better Internet Email - mail receiver (SNBIEMLR) for The Major BBS v10*
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   Command-line test tool for the receiver's mailbox code.  It runs the *
 *   exact POP3/TLS code the module uses, without a BBS.  It NEVER deletes *
 *   mail: it has no command that sends DELE.                              *
 *                                                                         *
 *   Usage:                                                                *
 *     IEFETCH list               log in and list waiting messages         *
 *     IEFETCH headers <n>        print message n's header (TOP n 0)       *
 *     IEFETCH fetch <n> <file>   save message n exactly as received       *
 *     IEFETCH parse <n>          show what the BBS would import from n    *
 *     IEFETCH parsefile <file>   the same, for a saved message file       *
 *     IEFETCH poll <dir> [max]   one module mailbox check into <dir>,     *
 *                                without deleting anything                *
 *                                                                         *
 *   Settings are read from IEFETCH.INI next to the program (see          *
 *   IEFETCH.INI.EXAMPLE).  The password may instead come from the         *
 *   IEFETCH_PASS environment variable.  Never commit a real IEFETCH.INI.  *
 *                                                                         *
 ***************************************************************************/

#include "IEPOP3.H"
#include "IEMSG.H"
#include "IEWORK.H"
#include "SBUTIL.H"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

typedef struct cfg {               /* settings from IEFETCH.INI            */
     CHAR host[256];
     INT port;
     INT security;
     BOOL verify;
     CHAR user[256];
     CHAR pass[256];
     INT timeout;
     BOOL trace;
} CFG;

static VOID loadcfg(CFG *c);
static BOOL opensession(const CFG *c, IEPOP3CFG *pc, IEPOP3 *p, SBNET *n);
static VOID printlog(VOID *ctx, const CHAR *line);
static BOOL tostdout(VOID *ctx, const CHAR *data, INT len);
static BOOL tofile(VOID *ctx, const CHAR *data, INT len);
static BOOL tomem(VOID *ctx, const CHAR *data, INT len);
static VOID showparse(const CHAR *raw, size_t len);

typedef struct membuf {            /* a message collected in memory        */
     CHAR *data;
     size_t len;
} MEMBUF;
static VOID usage(VOID);

int
main(
int argc,
char *argv[])
{
     CFG c;
     IEPOP3CFG pc;
     IEPOP3 p;
     SBNET n;
     WSADATA wsa;
     INT rc=1;

     if (argc < 2) {
          usage();
          return(2);
     }
     if (WSAStartup(MAKEWORD(2,2),&wsa) != 0) {
          printf("Winsock could not be started.\n");
          return(1);
     }
     if (_stricmp(argv[1],"parsefile") == 0 && argc >= 3) {
          FILE *fp=fopen(argv[2],"rb");
          MEMBUF mb={NULL,0};
          CHAR buf[8192];
          size_t got;

          if (fp == NULL) {
               printf("Cannot open %s\n",argv[2]);
               WSACleanup();
               return(1);
          }
          while ((got=fread(buf,1,sizeof(buf),fp)) > 0) {
               tomem(&mb,buf,(INT)got);
          }
          fclose(fp);
          showparse(mb.data,mb.len);
          free(mb.data);
          WSACleanup();
          return(0);
     }
     loadcfg(&c);
     if (c.host[0] == '\0' || c.user[0] == '\0' || c.pass[0] == '\0') {
          printf("IEFETCH.INI needs [pop3] host, user and pass "
                 "(or IEFETCH_PASS).\n");
          WSACleanup();
          return(2);
     }
     sbnetInit(&n);
     if (_stricmp(argv[1],"list") == 0) {
          IEPOP3MSG *list;
          INT cnt,i;

          if (opensession(&c,&pc,&p,&n)
           && (cnt=iepop3List(&p,&list)) >= 0) {
               printf("\n%d message(s) waiting:\n",cnt);
               for (i=0 ; i < cnt ; i++) {
                    printf("  %4ld  %9ld bytes  %s\n",list[i].num,
                           list[i].size,list[i].uid);
               }
               free(list);
               iepop3Quit(&p);
               rc=0;
          }
     }
     else if (_stricmp(argv[1],"headers") == 0 && argc >= 3) {
          if (opensession(&c,&pc,&p,&n)
           && iepop3Retr(&p,atol(argv[2]),0,tostdout,NULL)) {
               iepop3Quit(&p);
               rc=0;
          }
     }
     else if (_stricmp(argv[1],"fetch") == 0 && argc >= 4) {
          FILE *fp;

          if ((fp=fopen(argv[3],"wb")) == NULL) {
               printf("Cannot create %s\n",argv[3]);
          }
          else {
               if (opensession(&c,&pc,&p,&n)
                && iepop3Retr(&p,atol(argv[2]),-1,tofile,fp)) {
                    iepop3Quit(&p);
                    printf("Saved message %s to %s (%ld bytes)\n",argv[2],
                           argv[3],ftell(fp));
                    rc=0;
               }
               fclose(fp);
          }
     }
     else if (_stricmp(argv[1],"parse") == 0 && argc >= 3) {
          MEMBUF mb={NULL,0};

          if (opensession(&c,&pc,&p,&n)
           && iepop3Retr(&p,atol(argv[2]),-1,tomem,&mb)) {
               iepop3Quit(&p);
               showparse(mb.data,mb.len);
               rc=0;
          }
          free(mb.data);
     }
     else if (_stricmp(argv[1],"poll") == 0 && argc >= 3) {
          IEJOB *job=(IEJOB *)calloc(1,sizeof(IEJOB));
          INT i;

          /*
           * One mailbox check exactly as the module runs it, except that
           * nothing is deleted: messages land in the given spool folder.
           */
          memset(&p,0,sizeof(p));
          if (job == NULL) {
               printf("Out of memory.\n");
          }
          else {
               sbStrCopy(job->host,c.host,sizeof(job->host));
               job->port=c.port;
               job->security=c.security;
               job->verify=c.verify;
               sbStrCopy(job->user,c.user,sizeof(job->user));
               sbStrCopy(job->pass,c.pass,sizeof(job->pass));
               job->timeout=c.timeout;
               _snprintf(job->spooldir,sizeof(job->spooldir)-1,"%s\\",argv[2]);
               CreateDirectoryA(argv[2],NULL);
               job->maxbytes=(argc >= 4) ? atol(argv[3]) : 10L*1024*1024;
               job->maxfetch=50;
               job->wrapcol=79;
               job->nodelete=TRUE;
               iewRun(job,&n);
               iewWipe(job);
               if (job->ok) {
                    printf("%d waiting, %d spooled (%d header only), "
                           "%d failed\n",job->nwaiting,job->nfetched,
                           job->noversize,job->nbad);
                    for (i=0 ; i < job->nnew ; i++) {
                         CHAR path[MAX_PATH];
                         IERDY r;
                         INT k;
                         iespoolPath(path,job->spooldir,job->newsid[i],"RDY");
                         if (iespoolRead(path,&r)) {
                              printf("  %s uid=%s to=",r.sid,r.uid);
                              for (k=0 ; k < r.nrcpt ; k++) {
                                   printf("%s%s",k > 0 ? "," : "",r.rcpt[k]);
                              }
                              printf(" from=%s subj=\"%s\"%s%s%s\n",r.from,
                                     r.subject,r.oversize ? " OVERSIZE" : "",
                                     r.attname[0] != '\0' ? " att=" : "",
                                     r.attname);
                         }
                    }
                    rc=0;
               }
               else {
                    sbStrCopy(p.stage,job->stage,sizeof(p.stage));
                    sbStrCopy(p.err,job->err,sizeof(p.err));
               }
               free(job);
          }
     }
     else {
          usage();
          rc=2;
     }
     if (rc == 1) {
          printf("\nFAILED at %s: %s\n",p.stage,p.err);
     }
     sbnetClose(&n);
     SecureZeroMemory(c.pass,sizeof(c.pass));
     WSACleanup();
     return(rc);
}

static VOID
loadcfg(
CFG *c)
{
     CHAR ini[MAX_PATH],*slash,sec[32];
     DWORD len;

     memset(c,0,sizeof(*c));
     len=GetModuleFileNameA(NULL,ini,sizeof(ini));
     if (len == 0 || len >= sizeof(ini)) {
          ini[0]='\0';
     }
     if ((slash=strrchr(ini,'\\')) != NULL) {
          slash[1]='\0';
     }
     sbStrCat(ini,"IEFETCH.INI",sizeof(ini));
     GetPrivateProfileStringA("pop3","host","",c->host,sizeof(c->host),ini);
     c->port=GetPrivateProfileIntA("pop3","port",995,ini);
     GetPrivateProfileStringA("pop3","security","tls",sec,sizeof(sec),ini);
     c->security=(_stricmp(sec,"none") == 0) ? IESEC_NONE
               : (_stricmp(sec,"starttls") == 0) ? IESEC_STARTTLS : IESEC_TLS;
     c->verify=GetPrivateProfileIntA("pop3","verify",1,ini) != 0;
     GetPrivateProfileStringA("pop3","user","",c->user,sizeof(c->user),ini);
     GetPrivateProfileStringA("pop3","pass","",c->pass,sizeof(c->pass),ini);
     if (c->pass[0] == '\0' && getenv("IEFETCH_PASS") != NULL) {
          sbStrCopy(c->pass,getenv("IEFETCH_PASS"),sizeof(c->pass));
     }
     c->timeout=GetPrivateProfileIntA("pop3","timeout",30,ini);
     c->trace=GetPrivateProfileIntA("pop3","trace",1,ini) != 0;
}

static BOOL
opensession(
const CFG *c,
IEPOP3CFG *pc,
IEPOP3 *p,
SBNET *n)
{
     memset(pc,0,sizeof(*pc));
     pc->host=c->host;
     pc->port=c->port;
     pc->security=c->security;
     pc->verify=c->verify;
     pc->user=c->user;
     pc->pass=c->pass;
     pc->timeout=c->timeout;
     pc->log=c->trace ? printlog : NULL;
     return(iepop3Open(p,pc,n));
}

static VOID
printlog(
VOID *ctx,
const CHAR *line)
{
     (VOID)ctx;
     printf("%s\n",line);
}

static BOOL
tostdout(
VOID *ctx,
const CHAR *data,
INT len)
{
     (VOID)ctx;
     fwrite(data,1,len,stdout);
     return(TRUE);
}

static BOOL
tofile(
VOID *ctx,
const CHAR *data,
INT len)
{
     return(fwrite(data,1,len,(FILE *)ctx) == (size_t)len);
}

static BOOL
tomem(
VOID *ctx,
const CHAR *data,
INT len)
{
     MEMBUF *mb=(MEMBUF *)ctx;
     CHAR *bigger;

     if ((bigger=(CHAR *)realloc(mb->data,mb->len+len+1)) == NULL) {
          return(FALSE);
     }
     mb->data=bigger;
     memcpy(&mb->data[mb->len],data,len);
     mb->len+=len;
     mb->data[mb->len]='\0';
     return(TRUE);
}

static VOID
showparse(
const CHAR *raw,
size_t len)
{
     static const CHAR *srcs[]={"none found","Received: for","envelope header",
                                "To:/Cc: (fallback)"};
     IEMAIL m;
     INT i;

     if (raw == NULL || !iemailParse(raw,len,79,&m)) {
          printf("Out of memory decoding the message.\n");
          return;
     }
     printf("\n--- what the BBS would import ---\n");
     printf("Recipients (%s):",srcs[m.rcptsrc]);
     for (i=0 ; i < m.nrcpt ; i++) {
          printf(" %s",m.rcpt[i]);
     }
     printf("\nFrom:        %s <%s>\n",m.fromname,m.from);
     printf("Reply-To:    %s\n",m.replyto);
     printf("Return-Path: %s\n",m.retpath);
     printf("Subject:     %s\n",m.subject);
     printf("Date:        %s\n",m.date);
     printf("Message-ID:  %s\n",m.msgid);
     printf("Automatic:   %s\n",m.autogen ? "YES (never auto-answer)" : "no");
     printf("Text:        %u bytes%s\n",(UINT)m.textlen,
            m.fromhtml ? " (converted from HTML)" : "");
     for (i=0 ; i < m.natt ; i++) {
          CHAR safe[13];
          ietextSafeName(m.att[i].name,m.att[i].type,i+1,safe);
          printf("Attachment:  %s (%s, %u bytes) -> %s\n",m.att[i].name,
                 m.att[i].type,(UINT)m.att[i].len,safe);
     }
     if (m.dropped > 0) {
          printf("Attachments dropped (too many): %d\n",m.dropped);
     }
     printf("------------------------------------------------------------"
            "-------------------\n%s\n-----------------------------------"
            "--------------------------------------------\n",m.text);
     iemailFree(&m);
}

static VOID
usage(VOID)
{
     printf("IEFETCH - Better Internet Email mailbox test tool "
            "(never deletes mail)\n\n"
            "  IEFETCH list               list waiting messages\n"
            "  IEFETCH headers <n>        print message n's header\n"
            "  IEFETCH fetch <n> <file>   save message n to a file\n");
}
