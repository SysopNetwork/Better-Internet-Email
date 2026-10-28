/***************************************************************************
 *                                                                         *
 *   SBSMTP.C                                                              *
 *                                                                         *
 *   Better SMTP Relay (SNBSMTPR) for The Major BBS v10                    *
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   SMTP submission client (RFC 5321, RFC 3207 STARTTLS, RFC 4954 AUTH).  *
 *                                                                         *
 *   The conversation, step by step:                                       *
 *     1. connect (and start TLS at once in "TLS"/"SSL" mode)              *
 *     2. read the 220 greeting                                            *
 *     3. EHLO, which lists what the relay supports                        *
 *     4. STARTTLS + a second EHLO, in STARTTLS mode                       *
 *     5. AUTH, if a login name is configured                              *
 *     6. MAIL FROM, RCPT TO, DATA, the message, and "."                   *
 *     7. QUIT                                                             *
 *                                                                         *
 *   How failures are classified matters: a temporary failure keeps the   *
 *   message queued for another try, a permanent one returns it to the     *
 *   sender.  Problems with the relay itself or our own settings (cannot   *
 *   connect, TLS failure, wrong password) are always temporary, so a      *
 *   sysop's typo never bounces users' mail.  Only a 5xx rejection of the  *
 *   sender, recipient or message is permanent.                            *
 *                                                                         *
 *   Worker-thread only: no BBS SDK calls are made from this file.         *
 *                                                                         *
 ***************************************************************************/

#include "SBSMTP.H"
#include "SBUTIL.H"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define LINESZ    1024             /* longest server reply line we keep    */
#define CMDSZ     1024             /* longest command we send              */
#define OUTSZ     8192             /* message data send buffer             */

typedef struct caps {              /* what the relay said it supports      */
     BOOL starttls;                /*   STARTTLS                           */
     BOOL plain;                   /*   AUTH PLAIN                         */
     BOOL login;                   /*   AUTH LOGIN                         */
     BOOL cram;                    /*   AUTH CRAM-MD5                      */
     BOOL size;                    /*   SIZE (message size declaration)    */
     BOOL ehlo;                    /*   EHLO worked (else plain HELO)      */
} CAPS;

typedef struct sess {              /* one SMTP conversation                */
     const SBSMTPCFG *cfg;
     SBNET *n;
     SBRESULT *res;
     CAPS caps;
     CHAR line[LINESZ];            /*   last reply line received           */
} SESS;

static BOOL greet(SESS *s);
static BOOL ehlo(SESS *s);
static BOOL auth(SESS *s);
static BOOL senddata(SESS *s, SBREADFN rd, VOID *rdctx);
static INT command(SESS *s, const CHAR *cmd, const CHAR *logas);
static INT reply(SESS *s, BOOL collectcaps);
static VOID parsecap(CAPS *c, const CHAR *cap);
static VOID fail(SESS *s, INT status, const CHAR *stage, const CHAR *fmt, ...);
static VOID failreply(SESS *s, const CHAR *stage, INT code);
static VOID logline(SESS *s, const CHAR *prefix, const CHAR *text);

VOID
sbsmtpSend(                        /* deliver one message via SMTP         */
const SBSMTPCFG *cfg,              /*   relay settings                     */
SBNET *n,                          /*   connection                         */
const CHAR *from,                  /*   envelope sender, NULL = test login */
const CHAR *to,                    /*   envelope recipient                 */
SBREADFN rd,                       /*   reads the RFC 5322 message (CRLF)  */
VOID *rdctx,                       /*   context for rd                     */
LONG size,                         /*   message size in bytes (0=unknown)  */
SBRESULT *res)                     /*   outcome                            */
{
     SESS s;
     CHAR cmd[CMDSZ];
     INT code;

     memset(res,0,sizeof(*res));
     memset(&s,0,sizeof(s));
     s.cfg=cfg;
     s.n=n;
     s.res=res;
     res->status=SBR_TEMP;

     /* 1. connect, and in implicit TLS mode encrypt before anything else */
     sbStrCopy(cmd,"",sizeof(cmd));
     _snprintf(cmd,sizeof(cmd)-1,"Connecting to %s port %d",cfg->host,
               cfg->port);
     logline(&s,"*",cmd);
     if (!sbnetConnect(n,cfg->host,cfg->port,cfg->timeout)) {
          fail(&s,SBR_TEMP,"CONNECT","%s",n->err);
          goto done;
     }
     _snprintf(cmd,sizeof(cmd)-1,"Connected to %s",n->peer);
     logline(&s,"*",cmd);
     if (cfg->security == SBSEC_TLS) {
          if (!sbnetStartTLS(n,cfg->verify)) {
               fail(&s,SBR_TEMP,"TLS","%s",n->err);
               goto done;
          }
          sbStrCopy(res->tlsinfo,n->tlsinfo,sizeof(res->tlsinfo));
          _snprintf(cmd,sizeof(cmd)-1,"%s established",n->tlsinfo);
          logline(&s,"*",cmd);
     }

     /* 2-3. greeting and EHLO */
     if (!greet(&s) || !ehlo(&s)) {
          goto done;
     }

     /* 4. upgrade to TLS when asked to; never fall back to plain text */
     if (cfg->security == SBSEC_STARTTLS) {
          if (!s.caps.starttls) {
               fail(&s,SBR_TEMP,"STARTTLS",
                    "Relay does not offer STARTTLS on this port");
               goto done;
          }
          if ((code=command(&s,"STARTTLS",NULL)) != 220) {
               failreply(&s,"STARTTLS",code);
               if (res->status == SBR_PERM) {
                    res->status=SBR_TEMP;
               }
               goto done;
          }
          if (!sbnetStartTLS(n,cfg->verify)) {
               fail(&s,SBR_TEMP,"TLS","%s",n->err);
               goto done;
          }
          sbStrCopy(res->tlsinfo,n->tlsinfo,sizeof(res->tlsinfo));
          _snprintf(cmd,sizeof(cmd)-1,"%s established",n->tlsinfo);
          logline(&s,"*",cmd);
          /* capabilities can change once encrypted, so ask again */
          if (!ehlo(&s)) {
               goto done;
          }
     }

     /* 5. log in */
     if (cfg->user != NULL && cfg->user[0] != '\0') {
          if (!auth(&s)) {
               goto done;
          }
     }

     if (from == NULL) {
          /* connection test only: everything up to here worked */
          command(&s,"QUIT",NULL);
          res->status=SBR_OK;
          sbStrCopy(res->stage,"TEST",sizeof(res->stage));
          sbStrCopy(res->text,"Connection and login test passed",
                    sizeof(res->text));
          goto done;
     }

     /* 6. the envelope and the message itself */
     if (s.caps.size && size > 0) {
          _snprintf(cmd,sizeof(cmd)-1,"MAIL FROM:<%s> SIZE=%ld",from,size);
     }
     else {
          _snprintf(cmd,sizeof(cmd)-1,"MAIL FROM:<%s>",from);
     }
     cmd[sizeof(cmd)-1]='\0';
     if ((code=command(&s,cmd,NULL)) != 250) {
          failreply(&s,"MAIL FROM",code);
          goto done;
     }
     _snprintf(cmd,sizeof(cmd)-1,"RCPT TO:<%s>",to);
     cmd[sizeof(cmd)-1]='\0';
     code=command(&s,cmd,NULL);
     if (code != 250 && code != 251) {
          failreply(&s,"RCPT TO",code);
          goto done;
     }
     if ((code=command(&s,"DATA",NULL)) != 354) {
          failreply(&s,"DATA",code);
          goto done;
     }
     if (!senddata(&s,rd,rdctx)) {
          goto done;
     }
     if ((code=reply(&s,FALSE)) != 250) {
          failreply(&s,"END OF DATA",code);
          goto done;
     }

     /* accepted: from here on the relay is responsible for the message */
     res->status=SBR_OK;
     res->code=code;
     sbStrCopy(res->stage,"DELIVERED",sizeof(res->stage));
     sbStrCopy(res->text,s.line,sizeof(res->text));

     /* 7. a failed QUIT no longer matters */
     command(&s,"QUIT",NULL);

done:
     sbnetClose(n);
}

static BOOL
greet(                             /* wait for the 220 greeting            */
SESS *s)
{
     INT code;

     if ((code=reply(s,FALSE)) != 220) {
          failreply(s,"GREETING",code);
          if (code < 0 && s->cfg->security != SBSEC_TLS) {
               /* a TLS-only port waits silently for a TLS handshake */
               sbStrCat(s->res->text," (if this port expects TLS from the "
                        "start, set security to TLS)",sizeof(s->res->text));
          }
          /* a refusal at hello time is the relay's problem, not the msg's */
          s->res->status=SBR_TEMP;
          return(FALSE);
     }
     return(TRUE);
}

static BOOL
ehlo(                              /* introduce ourselves, learn features  */
SESS *s)
{
     CHAR cmd[CMDSZ];
     INT code;

     memset(&s->caps,0,sizeof(s->caps));
     _snprintf(cmd,sizeof(cmd)-1,"EHLO %s",s->cfg->helo);
     cmd[sizeof(cmd)-1]='\0';
     if (sbnetSend(s->n,cmd,(INT)strlen(cmd)) && sbnetSend(s->n,"\r\n",2)) {
          logline(s,"C:",cmd);
          code=reply(s,TRUE);
     }
     else {
          fail(s,SBR_TEMP,"EHLO","%s",s->n->err);
          return(FALSE);
     }
     if (code == 250) {
          s->caps.ehlo=TRUE;
          return(TRUE);
     }
     if (code < 0) {
          fail(s,SBR_TEMP,"EHLO","%s",s->n->err);
          return(FALSE);
     }

     /* very old servers only know HELO (and offer no extensions) */
     _snprintf(cmd,sizeof(cmd)-1,"HELO %s",s->cfg->helo);
     cmd[sizeof(cmd)-1]='\0';
     if ((code=command(s,cmd,NULL)) != 250) {
          failreply(s,"HELO",code);
          s->res->status=SBR_TEMP;
          return(FALSE);
     }
     return(TRUE);
}

static BOOL
auth(                              /* log in to the relay                  */
SESS *s)
{
     const CHAR *user=s->cfg->user,*pass=s->cfg->pass;
     CHAR cmd[CMDSZ],buf[CMDSZ],b64[CMDSZ*2];
     INT code,len;

     if (pass == NULL) {
          pass="";
     }

     /*
      * Pick a login method.  CRAM-MD5 never sends the password itself, so
      * it is preferred on an unencrypted connection.  Over TLS the whole
      * session is already private and PLAIN is the most widely supported.
      */
     if (s->caps.cram && !s->n->tls) {
          CHAR challenge[512],answer[CMDSZ],hex[33];

          sbStrCopy(s->res->authmech,"CRAM-MD5",sizeof(s->res->authmech));
          if ((code=command(s,"AUTH CRAM-MD5",NULL)) != 334) {
               goto authfail;
          }
          /* the server's challenge follows "334 ", Base64-encoded */
          len=sbB64Decode(s->line+4,challenge,sizeof(challenge)-1);
          if (len < 0) {
               fail(s,SBR_TEMP,"AUTH","Relay sent an invalid CRAM-MD5 "
                    "challenge");
               return(FALSE);
          }
          if (!sbHmacMd5Hex(pass,(INT)strlen(pass),challenge,len,hex)) {
               fail(s,SBR_TEMP,"AUTH","CRAM-MD5 calculation failed");
               return(FALSE);
          }
          _snprintf(answer,sizeof(answer)-1,"%s %s",user,hex);
          answer[sizeof(answer)-1]='\0';
          sbB64Encode(answer,strlen(answer),b64);
          code=command(s,b64,"********");
     }
     else if (s->caps.plain) {
          /* PLAIN: Base64 of "\0user\0password" */
          sbStrCopy(s->res->authmech,"PLAIN",sizeof(s->res->authmech));
          len=0;
          buf[len++]='\0';
          sbStrCopy(buf+len,user,sizeof(buf)-len);
          len+=(INT)strlen(buf+len)+1;
          sbStrCopy(buf+len,pass,sizeof(buf)-len);
          len+=(INT)strlen(buf+len);
          sbB64Encode(buf,(size_t)len,b64);
          SecureZeroMemory(buf,sizeof(buf));
          _snprintf(cmd,sizeof(cmd)-1,"AUTH PLAIN %s",b64);
          cmd[sizeof(cmd)-1]='\0';
          code=command(s,cmd,"AUTH PLAIN ********");
     }
     else if (s->caps.login) {
          /* LOGIN: user name and password sent one at a time in Base64 */
          sbStrCopy(s->res->authmech,"LOGIN",sizeof(s->res->authmech));
          if ((code=command(s,"AUTH LOGIN",NULL)) != 334) {
               goto authfail;
          }
          sbB64Encode(user,strlen(user),b64);
          if ((code=command(s,b64,"********")) != 334) {
               goto authfail;
          }
          sbB64Encode(pass,strlen(pass),b64);
          code=command(s,b64,"********");
     }
     else {
          fail(s,SBR_TEMP,"AUTH",
               "Relay does not offer a supported login method%s",
               s->n->tls ? "" : " on an unencrypted connection (try TLS)");
          return(FALSE);
     }
     SecureZeroMemory(b64,sizeof(b64));
     SecureZeroMemory(cmd,sizeof(cmd));
     if (code == 235) {
          return(TRUE);
     }

authfail:
     /* a wrong password is a settings problem: keep the mail queued */
     failreply(s,"AUTH",code);
     s->res->status=SBR_TEMP;
     return(FALSE);
}

static BOOL
senddata(                          /* send the message with dot-stuffing   */
SESS *s,
SBREADFN rd,
VOID *rdctx)
{
     CHAR in[4096],out[OUTSZ];
     INT got,i,olen=0;
     BOOL bol=TRUE;                /* at the beginning of a line?          */
     CHAR prev='\n';
     LONG total=0;

     /*
      * SMTP ends the message with a line holding only ".", so any line of
      * the message that starts with "." gets a second "." in front
      * (RFC 5321 section 4.5.2).  The relay removes it again.
      */
     while ((got=rd(rdctx,in,sizeof(in))) > 0) {
          for (i=0 ; i < got ; i++) {
               if (olen >= OUTSZ-2) {
                    if (!sbnetSend(s->n,out,olen)) {
                         fail(s,SBR_TEMP,"DATA","%s",s->n->err);
                         return(FALSE);
                    }
                    olen=0;
               }
               if (bol && in[i] == '.') {
                    out[olen++]='.';
               }
               out[olen++]=in[i];
               bol=(in[i] == '\n');
               prev=in[i];
          }
          total+=got;
     }
     if (got < 0) {
          fail(s,SBR_TEMP,"DATA","Could not read the queued message file");
          return(FALSE);
     }

     /* make sure the last line is complete, then the "." terminator */
     if (prev != '\n') {
          out[olen++]='\r';
          out[olen++]='\n';
     }
     if (olen > 0 && !sbnetSend(s->n,out,olen)) {
          fail(s,SBR_TEMP,"DATA","%s",s->n->err);
          return(FALSE);
     }
     if (!sbnetSend(s->n,".\r\n",3)) {
          fail(s,SBR_TEMP,"DATA","%s",s->n->err);
          return(FALSE);
     }
     _snprintf(in,sizeof(in)-1,"<message, %ld bytes>",total);
     in[sizeof(in)-1]='\0';
     logline(s,"C:",in);
     logline(s,"C:",".");
     return(TRUE);
}

static INT                         /*   reply code, or -1 on network error */
command(                           /* send one command, read its reply     */
SESS *s,
const CHAR *cmd,                   /*   command (without CRLF)             */
const CHAR *logas)                 /*   what to log instead (NULL = cmd)   */
{
     if (!sbnetSend(s->n,cmd,(INT)strlen(cmd))
      || !sbnetSend(s->n,"\r\n",2)) {
          return(-1);
     }
     logline(s,"C:",logas != NULL ? logas : cmd);
     return(reply(s,FALSE));
}

static INT                         /*   reply code, or -1 on network error */
reply(                             /* read a (possibly multi-line) reply   */
SESS *s,
BOOL collectcaps)                  /*   record EHLO capabilities?          */
{
     INT len,code=-1;
     BOOL first=TRUE;

     /*
      * Multi-line replies look like "250-first", "250-second", "250 last":
      * a '-' after the code means more lines follow.  In an EHLO reply the
      * first line is the server's name and every later line (including
      * the last) names one supported feature.
      */
     for (;;) {
          len=sbnetReadLine(s->n,s->line,sizeof(s->line));
          if (len <= 0) {
               return(-1);
          }
          logline(s,"S:",s->line);
          if (strlen(s->line) < 3 || s->line[0] < '1' || s->line[0] > '5') {
               sbStrCopy(s->n->err,"Relay sent an invalid reply",
                         sizeof(s->n->err));
               return(-1);
          }
          code=atoi(s->line);
          if (collectcaps && !first && strlen(s->line) > 4) {
               parsecap(&s->caps,s->line+4);
          }
          first=FALSE;
          if (s->line[3] != '-') {
               break;
          }
     }
     s->res->code=code;
     return(code);
}

static VOID
parsecap(                          /* note one EHLO capability line        */
CAPS *c,
const CHAR *cap)
{
     if (_stricmp(cap,"STARTTLS") == 0) {
          c->starttls=TRUE;
     }
     else if (_strnicmp(cap,"SIZE",4) == 0
           && (cap[4] == '\0' || cap[4] == ' ')) {
          c->size=TRUE;
     }
     else if (_strnicmp(cap,"AUTH",4) == 0
           && (cap[4] == ' ' || cap[4] == '=')) {
          /* "AUTH PLAIN LOGIN CRAM-MD5" (or the old "AUTH=LOGIN" form) */
          CHAR list[LINESZ],*tok,*ctx=NULL;

          sbStrCopy(list,cap+5,sizeof(list));
          for (tok=strtok_s(list," ",&ctx) ; tok != NULL
             ; tok=strtok_s(NULL," ",&ctx)) {
               if (_stricmp(tok,"PLAIN") == 0) {
                    c->plain=TRUE;
               }
               else if (_stricmp(tok,"LOGIN") == 0) {
                    c->login=TRUE;
               }
               else if (_stricmp(tok,"CRAM-MD5") == 0) {
                    c->cram=TRUE;
               }
          }
     }
}

static VOID
fail(                              /* record a failure with explanation    */
SESS *s,
INT status,
const CHAR *stage,
const CHAR *fmt,
...)
{
     va_list ap;

     s->res->status=status;
     sbStrCopy(s->res->stage,stage,sizeof(s->res->stage));
     va_start(ap,fmt);
     _vsnprintf(s->res->text,sizeof(s->res->text)-1,fmt,ap);
     va_end(ap);
     s->res->text[sizeof(s->res->text)-1]='\0';
     logline(s,"!",s->res->text);
}

static VOID
failreply(                         /* record a failure from a reply code   */
SESS *s,
const CHAR *stage,
INT code)
{
     if (code < 0) {
          /* lost the connection or timed out: always worth retrying */
          fail(s,SBR_TEMP,stage,"%s",s->n->err);
          return;
     }
     /* 5xx = rejected for good, anything else = try again later */
     fail(s,code >= 500 && code < 600 ? SBR_PERM : SBR_TEMP,stage,"%s",
          s->line);
}

static VOID
logline(                           /* pass one transcript line to the log  */
SESS *s,
const CHAR *prefix,
const CHAR *text)
{
     CHAR buf[LINESZ+8];

     if (s->cfg->log != NULL) {
          _snprintf(buf,sizeof(buf)-1,"%s %s",prefix,text);
          buf[sizeof(buf)-1]='\0';
          (*s->cfg->log)(s->cfg->logctx,buf);
     }
}
