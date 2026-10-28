/***************************************************************************
 *                                                                         *
 *   IEPOP3.C                                                              *
 *                                                                         *
 *   Better Internet Email - mail receiver (SNBIEMLR) for The Major BBS v10*
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   POP3 client (RFC 1939, RFC 2595 STLS, RFC 5034 AUTH PLAIN).           *
 *                                                                         *
 *   The conversation, step by step:                                       *
 *     1. connect (and start TLS at once in "TLS"/"SSL" mode)              *
 *     2. read the +OK greeting                                            *
 *     3. CAPA, which lists what the server supports                       *
 *     4. STLS, in STARTTLS mode (never falls back to plain text)          *
 *     5. USER + PASS, or AUTH PLAIN if the server only offers SASL        *
 *     6. UIDL + LIST, RETR, DELE as the caller asks                       *
 *     7. QUIT - only now does the server really delete messages, so a     *
 *        session that breaks before QUIT deletes nothing                  *
 *                                                                         *
 *   Worker-thread only: no BBS SDK calls are made from this file.         *
 *                                                                         *
 ***************************************************************************/

#include "IEPOP3.H"
#include "SBUTIL.H"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>

#define CMDSZ     512              /* longest command we send              */
#define CHUNKSZ   8192             /* message download buffer              */

static BOOL capa(IEPOP3 *p);
static BOOL login(IEPOP3 *p);
static BOOL command(IEPOP3 *p, const CHAR *cmd, const CHAR *logas);
static BOOL status(IEPOP3 *p);
static INT multiline(IEPOP3 *p, IEWRITEFN wr, VOID *wrctx);
static BOOL linecollect(VOID *ctx, const CHAR *data, INT len);
static VOID fail(IEPOP3 *p, const CHAR *stage, const CHAR *fmt, ...);
static VOID logline(IEPOP3 *p, const CHAR *prefix, const CHAR *text);

BOOL                               /*   TRUE if logged in                  */
iepop3Open(                        /* connect, secure and log in           */
IEPOP3 *p,                         /*   session to fill in                 */
const IEPOP3CFG *cfg,              /*   mailbox settings                   */
SBNET *n)                          /*   connection (initialized)           */
{
     CHAR msg[CMDSZ];

     memset(p,0,sizeof(*p));
     p->cfg=cfg;
     p->n=n;

     /* 1. connect, and in implicit TLS mode encrypt before anything else */
     _snprintf(msg,sizeof(msg)-1,"Connecting to %s port %d",cfg->host,
               cfg->port);
     msg[sizeof(msg)-1]='\0';
     logline(p,"*",msg);
     if (!sbnetConnect(n,cfg->host,cfg->port,cfg->timeout)) {
          fail(p,"CONNECT","%s",n->err);
          return(FALSE);
     }
     _snprintf(msg,sizeof(msg)-1,"Connected to %s",n->peer);
     logline(p,"*",msg);
     if (cfg->security == IESEC_TLS) {
          if (!sbnetStartTLS(n,cfg->verify)) {
               fail(p,"TLS","%s",n->err);
               return(FALSE);
          }
          _snprintf(msg,sizeof(msg)-1,"%s established",n->tlsinfo);
          logline(p,"*",msg);
     }

     /* 2. greeting */
     if (!status(p)) {
          fail(p,"GREETING","Server refused the connection: %s",p->line);
          return(FALSE);
     }

     /* 3. capabilities (optional in POP3: a server may not support CAPA) */
     capa(p);

     /* 4. upgrade to TLS when asked to */
     if (cfg->security == IESEC_STARTTLS) {
          if (!p->capstls) {
               fail(p,"STLS","Server does not offer STLS on this port");
               return(FALSE);
          }
          if (!command(p,"STLS",NULL)) {
               fail(p,"STLS","Server refused STLS: %s",p->line);
               return(FALSE);
          }
          if (!sbnetStartTLS(n,cfg->verify)) {
               fail(p,"TLS","%s",n->err);
               return(FALSE);
          }
          _snprintf(msg,sizeof(msg)-1,"%s established",n->tlsinfo);
          logline(p,"*",msg);
          /* capabilities can change once encrypted, so ask again */
          p->capstls=p->capuidl=p->capplain=FALSE;
          capa(p);
     }

     /* 5. log in */
     return(login(p));
}

INT                                /*   messages listed, -1 on failure     */
iepop3List(                        /* list waiting messages with unique IDs*/
IEPOP3 *p,                         /*   open session                       */
IEPOP3MSG **list)                  /*   receives a malloc'd array (free it)*/
{
     CHAR *text=NULL,*line,*next;
     IEPOP3MSG *arr=NULL;
     INT cnt=0,cap=0,i;
     LONG num,size;
     CHAR uid[IEPOP3_UIDSZ];

     *list=NULL;

     /*
      * UIDL gives each message an ID that stays the same from session to
      * session; message numbers do not.  The IDs are what let the module
      * remember which messages it has already imported.
      */
     if (!command(p,"UIDL",NULL)) {
          fail(p,"UIDL","Server cannot list message IDs (UIDL): %s",p->line);
          return(-1);
     }
     if (multiline(p,linecollect,&text) < 0) {
          free(text);
          return(-1);
     }
     for (line=text ; line != NULL && *line != '\0' ; line=next) {
          if ((next=strchr(line,'\n')) != NULL) {
               *next++='\0';
          }
          uid[0]='\0';
          if (sscanf(line,"%ld %71s",&num,uid) != 2 || num <= 0) {
               continue;
          }
          if (cnt == cap) {
               IEPOP3MSG *bigger;
               cap=(cap == 0) ? 64 : cap*2;
               if ((bigger=(IEPOP3MSG *)realloc(arr,cap*sizeof(*arr))) == NULL) {
                    free(arr);
                    free(text);
                    fail(p,"UIDL","Out of memory listing messages");
                    return(-1);
               }
               arr=bigger;
          }
          memset(&arr[cnt],0,sizeof(arr[cnt]));
          arr[cnt].num=num;
          sbStrCopy(arr[cnt].uid,uid,sizeof(arr[cnt].uid));
          cnt++;
     }
     free(text);
     text=NULL;

     /* sizes come from LIST; a message missing from it keeps size 0 */
     if (cnt > 0) {
          if (!command(p,"LIST",NULL)) {
               free(arr);
               fail(p,"LIST","Server refused LIST: %s",p->line);
               return(-1);
          }
          if (multiline(p,linecollect,&text) < 0) {
               free(text);
               free(arr);
               return(-1);
          }
          for (line=text ; line != NULL && *line != '\0' ; line=next) {
               if ((next=strchr(line,'\n')) != NULL) {
                    *next++='\0';
               }
               if (sscanf(line,"%ld %ld",&num,&size) != 2) {
                    continue;
               }
               for (i=0 ; i < cnt ; i++) {
                    if (arr[i].num == num) {
                         arr[i].size=size;
                         break;
                    }
               }
          }
          free(text);
     }
     *list=arr;
     return(cnt);
}

BOOL                               /*   TRUE if the message was received   */
iepop3Retr(                        /* download one message (RETR or TOP)   */
IEPOP3 *p,                         /*   open session                       */
LONG num,                          /*   message number                     */
LONG toplines,                     /*   -1 = RETR, else TOP n toplines     */
IEWRITEFN wr,                      /*   receives the message bytes         */
VOID *wrctx)                       /*   context for wr                     */
{
     CHAR cmd[CMDSZ];
     INT rc;

     if (toplines < 0) {
          _snprintf(cmd,sizeof(cmd)-1,"RETR %ld",num);
     }
     else {
          _snprintf(cmd,sizeof(cmd)-1,"TOP %ld %ld",num,toplines);
     }
     cmd[sizeof(cmd)-1]='\0';
     if (!command(p,cmd,NULL)) {
          fail(p,"RETR","Server refused %s: %s",cmd,p->line);
          return(FALSE);
     }
     if ((rc=multiline(p,wr,wrctx)) < 0) {
          return(FALSE);
     }
     if (rc == 0) {
          /* the whole message was read, but the caller could not keep it */
          fail(p,"RETR","Message %ld could not be saved",num);
          return(FALSE);
     }
     return(TRUE);
}

BOOL                               /*   TRUE if marked for deletion        */
iepop3Dele(                        /* mark one message for deletion        */
IEPOP3 *p,                         /*   open session                       */
LONG num)                          /*   message number                     */
{
     CHAR cmd[CMDSZ];

     _snprintf(cmd,sizeof(cmd)-1,"DELE %ld",num);
     cmd[sizeof(cmd)-1]='\0';
     if (!command(p,cmd,NULL)) {
          fail(p,"DELE","Server refused %s: %s",cmd,p->line);
          return(FALSE);
     }
     return(TRUE);
}

BOOL                               /*   TRUE if the server confirmed       */
iepop3Quit(                        /* end the session; deletions take      */
IEPOP3 *p)                         /*   effect only when this succeeds     */
{
     if (!command(p,"QUIT",NULL)) {
          fail(p,"QUIT","Server did not confirm QUIT: %s",p->line);
          return(FALSE);
     }
     return(TRUE);
}

/*
 * CAPA (RFC 2449).  A server without CAPA answers -ERR; that is not a
 * failure, it just means we assume plain USER/PASS and UIDL.
 */
static BOOL
capa(
IEPOP3 *p)
{
     CHAR *text=NULL,*line,*next;

     if (!command(p,"CAPA",NULL)) {
          p->capuidl=TRUE;
          return(FALSE);
     }
     if (multiline(p,linecollect,&text) < 0) {
          free(text);
          return(FALSE);
     }
     for (line=text ; line != NULL && *line != '\0' ; line=next) {
          if ((next=strchr(line,'\n')) != NULL) {
               *next++='\0';
          }
          if (_stricmp(line,"STLS") == 0) {
               p->capstls=TRUE;
          }
          else if (_stricmp(line,"UIDL") == 0) {
               p->capuidl=TRUE;
          }
          else if (_strnicmp(line,"SASL ",5) == 0) {
               CHAR *tok=line+4;
               while ((tok=strstr(tok," ")) != NULL) {
                    tok++;
                    if (_strnicmp(tok,"PLAIN",5) == 0
                     && (tok[5] == ' ' || tok[5] == '\0')) {
                         p->capplain=TRUE;
                    }
               }
          }
     }
     free(text);
     return(TRUE);
}

/*
 * Log in with USER/PASS, the method every POP3 server supports.  If the
 * server turns USER away but offers SASL PLAIN, try that instead.
 */
static BOOL
login(
IEPOP3 *p)
{
     CHAR cmd[CMDSZ];
     const IEPOP3CFG *cfg=p->cfg;

     _snprintf(cmd,sizeof(cmd)-1,"USER %s",cfg->user);
     cmd[sizeof(cmd)-1]='\0';
     if (command(p,cmd,NULL)) {
          _snprintf(cmd,sizeof(cmd)-1,"PASS %s",cfg->pass);
          cmd[sizeof(cmd)-1]='\0';
          if (command(p,cmd,"PASS ********")) {
               return(TRUE);
          }
          fail(p,"LOGIN","Mailbox login refused: %s",p->line);
          return(FALSE);
     }
     if (p->capplain) {
          CHAR raw[CMDSZ],*b64;
          INT ulen=(INT)strlen(cfg->user),plen=(INT)strlen(cfg->pass);

          /* AUTH PLAIN: "\0user\0password", Base64-encoded */
          if (ulen+plen+2 < (INT)sizeof(raw)
           && (b64=(CHAR *)malloc(sbB64Size(ulen+plen+2))) != NULL) {
               BOOL ok;
               raw[0]='\0';
               memcpy(&raw[1],cfg->user,ulen);
               raw[ulen+1]='\0';
               memcpy(&raw[ulen+2],cfg->pass,plen);
               sbB64Encode(raw,ulen+plen+2,b64);
               _snprintf(cmd,sizeof(cmd)-1,"AUTH PLAIN %s",b64);
               cmd[sizeof(cmd)-1]='\0';
               ok=command(p,cmd,"AUTH PLAIN ********");
               SecureZeroMemory(raw,sizeof(raw));
               SecureZeroMemory(b64,strlen(b64));
               free(b64);
               SecureZeroMemory(cmd,sizeof(cmd));
               if (ok) {
                    return(TRUE);
               }
          }
     }
     fail(p,"LOGIN","Mailbox login refused: %s",p->line);
     return(FALSE);
}

/*
 * Send one command and read its status line.  Returns TRUE for +OK.
 * logas, when given, is what the transcript shows instead of the command
 * (so passwords never reach the log).
 */
static BOOL
command(
IEPOP3 *p,
const CHAR *cmd,
const CHAR *logas)
{
     CHAR buf[CMDSZ+2];
     INT len;

     logline(p,">",logas != NULL ? logas : cmd);
     len=(INT)strlen(cmd);
     if (len > CMDSZ-2) {
          len=CMDSZ-2;
     }
     memcpy(buf,cmd,len);
     buf[len++]='\r';
     buf[len++]='\n';
     if (!sbnetSend(p->n,buf,len)) {
          p->broken=TRUE;
          sbStrCopy(p->line,p->n->err,sizeof(p->line));
          SecureZeroMemory(buf,sizeof(buf));
          return(FALSE);
     }
     SecureZeroMemory(buf,sizeof(buf));
     return(status(p));
}

/*
 * Read one status line: "+OK ..." or "-ERR ...".
 */
static BOOL
status(
IEPOP3 *p)
{
     if (sbnetReadLine(p->n,p->line,sizeof(p->line)) <= 0) {
          p->broken=TRUE;
          sbStrCopy(p->line,p->n->err,sizeof(p->line));
          return(FALSE);
     }
     logline(p,"<",p->line);
     return(strncmp(p->line,"+OK",3) == 0);
}

/*
 * Read a multi-line response up to the "." line, removing the extra dot
 * the server puts in front of any line that starts with a dot.  Every
 * byte is passed on unchanged otherwise, however long a line is.
 * Returns 1 when complete, 0 when complete but the writer gave up
 * (the rest was read and thrown away so the session stays usable), and
 * -1 when the connection failed.
 */
static INT
multiline(
IEPOP3 *p,
IEWRITEFN wr,
VOID *wrctx)
{
     CHAR in[CHUNKSZ],out[CHUNKSZ];
     INT inlen=0,inpos=0,outlen=0;
     BOOL bol=TRUE;                /* at the beginning of a line           */
     BOOL dot=FALSE;               /* line began with a dot (held back)    */
     BOOL dotcr=FALSE;             /* ...followed by CR (maybe the end)    */
     BOOL keep=TRUE;               /* writer still accepting data          */

#define PUT(c)  do { out[outlen++]=(CHAR)(c);                              \
                     if (outlen == CHUNKSZ) {                              \
                          if (keep && !(*wr)(wrctx,out,outlen)) keep=FALSE;\
                          outlen=0;                                        \
                     } } while (0)

     for (;;) {
          CHAR c;

          if (inpos == inlen) {
               if ((inlen=sbnetRead(p->n,in,sizeof(in))) <= 0) {
                    p->broken=TRUE;
                    fail(p,"RECEIVE","%s",p->n->err);
                    return(-1);
               }
               inpos=0;
          }
          c=in[inpos++];
          if (dotcr) {
               dotcr=FALSE;
               if (c == '\n') {
                    break;         /* ".\r\n": end of the response         */
               }
               PUT('\r');          /* a lone CR after a stuffed dot        */
               bol=FALSE;
          }
          else if (dot) {
               dot=FALSE;
               if (c == '\r') {
                    dotcr=TRUE;
                    continue;
               }
               if (c == '\n') {
                    break;         /* ".\n" from a sloppy server           */
               }
               /* the leading dot was stuffing: drop it, keep this byte */
          }
          else if (bol && c == '.') {
               dot=TRUE;
               bol=FALSE;
               continue;
          }
          PUT(c);
          bol=(c == '\n');
     }
     if (outlen > 0 && keep && !(*wr)(wrctx,out,outlen)) {
          keep=FALSE;
     }
#undef PUT
     return(keep ? 1 : 0);
}

/*
 * IEWRITEFN that gathers a short multi-line response (CAPA, UIDL, LIST)
 * into one malloc'd string, with CRs removed so lines split on '\n'.
 */
static BOOL
linecollect(
VOID *ctx,
const CHAR *data,
INT len)
{
     CHAR **text=(CHAR **)ctx,*bigger;
     size_t have=(*text == NULL) ? 0 : strlen(*text);
     INT i;

     if ((bigger=(CHAR *)realloc(*text,have+len+1)) == NULL) {
          return(FALSE);
     }
     *text=bigger;
     for (i=0 ; i < len ; i++) {
          if (data[i] != '\r') {
               bigger[have++]=data[i];
          }
     }
     bigger[have]='\0';
     return(TRUE);
}

static VOID
fail(
IEPOP3 *p,
const CHAR *stage,
const CHAR *fmt,
...)
{
     va_list ap;

     sbStrCopy(p->stage,stage,sizeof(p->stage));
     va_start(ap,fmt);
     _vsnprintf(p->err,sizeof(p->err)-1,fmt,ap);
     va_end(ap);
     p->err[sizeof(p->err)-1]='\0';
     logline(p,"!",p->err);
}

static VOID
logline(
IEPOP3 *p,
const CHAR *prefix,
const CHAR *text)
{
     CHAR buf[IEPOP3_LINESZ+8];

     if (p->cfg == NULL || p->cfg->log == NULL) {
          return;
     }
     _snprintf(buf,sizeof(buf)-1,"%s %s",prefix,text);
     buf[sizeof(buf)-1]='\0';
     (*p->cfg->log)(p->cfg->logctx,buf);
}
