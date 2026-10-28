/***************************************************************************
 *                                                                         *
 *   SBTEST.C                                                              *
 *                                                                         *
 *   Better SMTP Relay (SNBSMTPR) for The Major BBS v10                    *
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   Tests for the parts of the module that run without a BBS.  Build and *
 *   run with TESTS\RUNTESTS.CMD.  Exit code 0 = all passed.               *
 *                                                                         *
 ***************************************************************************/

#include "SBAPI.H"                 /* first: winsock2 before windows.h */
#include "SBPOLICY.H"
#include "SBMAIL.H"
#include "SBUTIL.H"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static INT failures=0;
static INT checks=0;

#define CHECK(cond,what) do { checks++; if (!(cond)) { failures++;          \
     printf("FAIL: %s (line %d)\n",what,__LINE__); } } while (0)

static const CHAR *
actname(INT a)
{
     return(a == SBH_GALSMTP ? "GALSMTP" : a == SBH_QUEUE ? "QUEUE"
            : a == SBH_REFUSE ? "REFUSE" : "?");
}

/*
 * Every combination of the four inputs, against the expected answer.
 */
static VOID
testhookaction(VOID)
{
     static const struct {
          BOOL ready,hold,local,valid;
          INT want;
     } t[]={
          /* ready hold  local valid   want                               */
          {FALSE,FALSE,FALSE,FALSE,SBH_GALSMTP},
          {FALSE,FALSE,FALSE,TRUE, SBH_GALSMTP},
          {FALSE,FALSE,TRUE, FALSE,SBH_GALSMTP},
          {FALSE,FALSE,TRUE, TRUE, SBH_GALSMTP},
          {FALSE,TRUE, FALSE,FALSE,SBH_REFUSE },
          {FALSE,TRUE, FALSE,TRUE, SBH_QUEUE  },  /* held until relay on  */
          {FALSE,TRUE, TRUE, FALSE,SBH_GALSMTP},
          {FALSE,TRUE, TRUE, TRUE, SBH_GALSMTP},
          {TRUE, FALSE,FALSE,FALSE,SBH_GALSMTP},
          {TRUE, FALSE,FALSE,TRUE, SBH_QUEUE  },
          {TRUE, FALSE,TRUE, FALSE,SBH_GALSMTP},
          {TRUE, FALSE,TRUE, TRUE, SBH_GALSMTP},
          {TRUE, TRUE, FALSE,FALSE,SBH_REFUSE },
          {TRUE, TRUE, FALSE,TRUE, SBH_QUEUE  },
          {TRUE, TRUE, TRUE, FALSE,SBH_GALSMTP},
          {TRUE, TRUE, TRUE, TRUE, SBH_GALSMTP}
     };
     INT i,got;
     CHAR what[128];

     for (i=0 ; i < (INT)(sizeof(t)/sizeof(t[0])) ; i++) {
          got=sbHookAction(t[i].ready,t[i].hold,t[i].local,t[i].valid);
          sprintf(what,"hook ready=%d hold=%d local=%d valid=%d: got %s, "
                  "want %s",t[i].ready,t[i].hold,t[i].local,t[i].valid,
                  actname(got),actname(t[i].want));
          CHECK(got == t[i].want,what);
     }
}

/*
 * The invariant the setting exists for, checked directly: with "hold"
 * on, GALSMTP is never asked to send Internet (non-local) mail, whatever
 * else is true.  And with "hold" off, a message this module cannot take
 * always goes back to GALSMTP: nothing is ever refused or lost.
 */
static VOID
testinvariants(VOID)
{
     INT ready,local,valid;

     for (ready=0 ; ready <= 1 ; ready++) {
          for (valid=0 ; valid <= 1 ; valid++) {
               CHECK(sbHookAction(ready,TRUE,FALSE,valid) != SBH_GALSMTP,
                     "hold=YES must never hand Internet mail to GALSMTP");
               CHECK(sbHookAction(ready,FALSE,FALSE,valid) != SBH_REFUSE,
                     "hold=NO must never refuse a message");
               for (local=0 ; local <= 1 ; local++) {
                    if (local) {
                         CHECK(sbHookAction(ready,TRUE,TRUE,valid)
                               == SBH_GALSMTP
                            && sbHookAction(ready,FALSE,TRUE,valid)
                               == SBH_GALSMTP,
                               "local mail must always go to GALSMTP");
                    }
               }
          }
     }
     CHECK(sbQueueFailAction(TRUE) == SBH_REFUSE,
           "queue failure with hold=YES must refuse, not send directly");
     CHECK(sbQueueFailAction(FALSE) == SBH_GALSMTP,
           "queue failure with hold=NO must fall back to GALSMTP");
}

/*
 * BBS text conversion: ANSI removed, CR line endings to CRLF, CP437 to
 * UTF-8.
 */
/*
 * Reply-To: automatic, NONE, and a fixed address, with and without a
 * fixed From address.
 */
static VOID
testreplyto(VOID)
{
     CHAR out[128];

     sbReplyTo("",TRUE,"joe@bbs.example",out,sizeof(out));
     CHECK(strcmp(out,"joe@bbs.example") == 0,
           "automatic + fixed From: Reply-To is the sender");
     sbReplyTo("",FALSE,"joe@bbs.example",out,sizeof(out));
     CHECK(out[0] == '\0',"automatic + sender's own From: no Reply-To");
     sbReplyTo("NONE",TRUE,"joe@bbs.example",out,sizeof(out));
     CHECK(out[0] == '\0',"NONE: no Reply-To even with a fixed From");
     sbReplyTo("none",TRUE,"joe@bbs.example",out,sizeof(out));
     CHECK(out[0] == '\0',"NONE is not case-sensitive");
     sbReplyTo("sysop@bbs.example",TRUE,"joe@bbs.example",out,sizeof(out));
     CHECK(strcmp(out,"sysop@bbs.example") == 0,"fixed Reply-To wins");
     sbReplyTo("sysop@bbs.example",FALSE,"joe@bbs.example",out,sizeof(out));
     CHECK(strcmp(out,"sysop@bbs.example") == 0,
           "fixed Reply-To also without a fixed From");
}

static VOID
testtext(VOID)
{
     CHAR out[256],utf8[512];

     sbCleanBbsText("\x1B[1;33mHi\x1B[0m\rline2\r",out,sizeof(out));
     CHECK(strcmp(out,"Hi\r\nline2\r\n") == 0,"ANSI stripped, CR to CRLF");
     sbCleanBbsText("no newline",out,sizeof(out));
     CHECK(strcmp(out,"no newline\r\n") == 0,"last line completed");
     sbCp437ToUtf8("caf\x82 \xC9",utf8,sizeof(utf8));
     CHECK(strcmp(utf8,"caf\xC3\xA9 \xE2\x95\x94") == 0,"CP437 to UTF-8");
}

static VOID
testbase64(VOID)
{
     CHAR enc[64],dec[64];
     INT n;

     sbB64Encode("\0user\0pass",10,enc);
     CHECK(strcmp(enc,"AHVzZXIAcGFzcw==") == 0,"Base64 AUTH PLAIN blob");
     n=sbB64Decode("AHVzZXIAcGFzcw==",dec,sizeof(dec));
     CHECK(n == 10 && memcmp(dec,"\0user\0pass",10) == 0,"Base64 decode");
}

static VOID
writefile(                         /* a scratch file for a test message    */
const CHAR *path,
const CHAR *text)
{
     FILE *fp=fopen(path,"wb");

     if (fp != NULL) {
          fwrite(text,1,strlen(text),fp);
          fclose(fp);
     }
}

static CHAR ctype[SBAPI_CTYPESZ];   /* Content-Type of the last body built  */
static size_t bodylen;             /* length of the last body built        */

static CHAR *                      /*   malloc'd body, or NULL             */
apibody(                           /* build a request body for a provider  */
INT provider,
BOOL sandbox,
const SBMAIL *m)
{
     SBAPICFG cfg;
     SBRESULT res;

     memset(&cfg,0,sizeof(cfg));
     memset(&res,0,sizeof(res));
     cfg.provider=provider;
     cfg.sandbox=sandbox;
     return(sbapiBuildBody(&cfg,m,&bodylen,ctype,&res));
}

/*
 * The JSON each provider is sent.  The SendGrid field names were checked
 * live against /v3/mail/send (sandbox mode) on 2026-10-12.
 */
static VOID
testapibody(VOID)
{
     CHAR dir[MAX_PATH],body[MAX_PATH],att[MAX_PATH],empty[MAX_PATH],*j;
     SBMAIL m;

     GetTempPathA(sizeof(dir),dir);
     _snprintf(body,sizeof(body),"%sSBTEST.TXT",dir);
     _snprintf(att,sizeof(att),"%sSBTEST.ZIP",dir);
     _snprintf(empty,sizeof(empty),"%sSBTEST0.TXT",dir);
     writefile(body,"Hello \"there\"\r\n");
     writefile(att,"PK");
     writefile(empty,"");

     memset(&m,0,sizeof(m));
     strcpy(m.fromname,"Sysop, The");
     strcpy(m.fromadr,"sysop@bbs.example");
     strcpy(m.replyto,"help@bbs.example");
     strcpy(m.to,"joe@example.com");
     strcpy(m.subject,"Hi");
     strcpy(m.bodyfile,body);
     strcpy(m.attfile,att);
     strcpy(m.attname,"FILE.ZIP");

     j=apibody(SBAPI_SENDGRID,FALSE,&m);
     CHECK(j != NULL,"SendGrid body built");
     if (j != NULL) {
          CHECK(strstr(j,"{\"personalizations\":[{\"to\":[{\"email\":"
                         "\"joe@example.com\"}]}]") == j,
                "SendGrid: recipient in personalizations");
          CHECK(strstr(j,"\"from\":{\"email\":\"sysop@bbs.example\","
                         "\"name\":\"Sysop, The\"}") != NULL,
                "SendGrid: from address and name");
          CHECK(strstr(j,"\"reply_to\":{\"email\":\"help@bbs.example\"}")
                != NULL,"SendGrid: reply_to");
          CHECK(strstr(j,"\"content\":[{\"type\":\"text/plain\",\"value\":"
                         "\"Hello \\\"there\\\"\\r\\n\"}]") != NULL,
                "SendGrid: text content, escaped");
          CHECK(strstr(j,"\"attachments\":[{\"filename\":\"FILE.ZIP\","
                         "\"type\":\"application/zip\",\"disposition\":"
                         "\"attachment\",\"content\":\"UEs=\"}]") != NULL,
                "SendGrid: attachment");
          CHECK(strstr(j,"sandbox") == NULL,"SendGrid: no sandbox unless set");
          CHECK(strstr(j,"\"sender\"") == NULL
             && strstr(j,"fileblob") == NULL
             && strstr(j,"custom_headers") == NULL,
                "SendGrid: no SMTP2GO field names");
          CHECK(j[strlen(j)-1] == '}',"SendGrid: body closed");
          free(j);
     }
     j=apibody(SBAPI_SENDGRID,TRUE,&m);
     CHECK(j != NULL && strstr(j,",\"mail_settings\":{\"sandbox_mode\":"
                                 "{\"enable\":true}}}") != NULL,
           "SendGrid: sandbox mode when asked");
     free(j);

     /* SendGrid refuses "value":"" (HTTP 400), measured live */
     strcpy(m.bodyfile,empty);
     m.attfile[0]='\0';
     m.replyto[0]='\0';
     m.fromname[0]='\0';
     j=apibody(SBAPI_SENDGRID,FALSE,&m);
     CHECK(j != NULL && strstr(j,"\"value\":\"\"") == NULL
        && strstr(j,"\"value\":\"\\r\\n\"") != NULL,
           "SendGrid: an empty message is never sent as an empty value");
     CHECK(j != NULL && strstr(j,"reply_to") == NULL
        && strstr(j,"\"name\"") == NULL && strstr(j,"attachments") == NULL,
           "SendGrid: optional fields left out");
     free(j);

     /* SMTP2GO keeps its own field names */
     strcpy(m.fromname,"Sysop");
     strcpy(m.replyto,"help@bbs.example");
     strcpy(m.bodyfile,body);
     strcpy(m.attfile,att);
     j=apibody(SBAPI_SMTP2GO,FALSE,&m);
     CHECK(j != NULL && strstr(j,"{\"sender\":\"Sysop <sysop@bbs.example>\""
                                 ",\"to\":[\"joe@example.com\"]") == j
        && strstr(j,"\"fileblob\":\"UEs=\"") != NULL
        && strstr(j,"{\"header\":\"Reply-To\",\"value\":\"help@bbs.example\"}")
           != NULL
        && strstr(j,"personalizations") == NULL
        && strstr(j,",\"fastaccept\":false}") != NULL,
           "SMTP2GO body unchanged");
     free(j);

     /*
      * Mailgun: multipart/form-data.  Field names and the quoted From were
      * checked live against /v3/<domain>/messages (o:testmode) on
      * 2026-10-12: an unquoted comma in the name splits the address.
      */
     strcpy(m.fromname,"Smith, \"Joe\"");
     j=apibody(SBAPI_MAILGUN,FALSE,&m);
     CHECK(j != NULL,"Mailgun body built");
     if (j != NULL) {
          CHAR bnd[64],want[600];
          const CHAR *b=strstr(ctype,"boundary=");

          CHECK(strncmp(ctype,"multipart/form-data; boundary=",30) == 0
                && b != NULL,"Mailgun: multipart Content-Type");
          strcpy(bnd,b != NULL ? b+9 : "?");
          CHECK(strlen(j) == bodylen,"Mailgun: no NUL bytes in a text body");
          sprintf(want,"--%s\r\nContent-Disposition: form-data; name=\"from\""
                  "\r\n\r\n\"Smith, \\\"Joe\\\"\" <sysop@bbs.example>\r\n",bnd);
          CHECK(strstr(j,want) == j,"Mailgun: From first, name quoted");
          sprintf(want,"--%s\r\nContent-Disposition: form-data; name=\"to\""
                  "\r\n\r\njoe@example.com\r\n",bnd);
          CHECK(strstr(j,want) != NULL,"Mailgun: to");
          sprintf(want,"name=\"text\"\r\n\r\nHello \"there\"\r\n\r\n--%s",bnd);
          CHECK(strstr(j,want) != NULL,"Mailgun: text sent as-is");
          CHECK(strstr(j,"name=\"h:Reply-To\"\r\n\r\nhelp@bbs.example\r\n")
                != NULL,"Mailgun: Reply-To header");
          CHECK(strstr(j,"name=\"attachment\"; filename=\"FILE.ZIP\"\r\n"
                         "Content-Type: application/zip\r\n\r\nPK\r\n")
                != NULL,"Mailgun: attachment as a file part");
          CHECK(strstr(j,"testmode") == NULL,"Mailgun: no test mode unless set");
          sprintf(want,"\r\n--%s--\r\n",bnd);
          CHECK(bodylen >= strlen(want)
                && strcmp(j+bodylen-strlen(want),want) == 0,
                "Mailgun: closing boundary");
          free(j);
     }
     j=apibody(SBAPI_MAILGUN,TRUE,&m);
     CHECK(j != NULL && strstr(j,"name=\"o:testmode\"\r\n\r\nyes\r\n") != NULL,
           "Mailgun: test mode when asked");
     free(j);
     strcpy(m.bodyfile,empty);
     m.attfile[0]='\0';
     m.replyto[0]='\0';
     m.fromname[0]='\0';
     j=apibody(SBAPI_MAILGUN,FALSE,&m);
     CHECK(j != NULL && strstr(j,"name=\"text\"\r\n\r\n\r\n\r\n--") != NULL,
           "Mailgun: an empty message is sent as a blank line");
     CHECK(j != NULL && strstr(j,"\r\n\r\n<sysop@bbs.example>\r\n") != NULL
        && strstr(j,"Reply-To") == NULL && strstr(j,"attachment") == NULL,
           "Mailgun: optional fields left out");
     free(j);

     /*
      * A boundary must never occur in the data it separates.  The first
      * boundary tried depends only on the data's length, so a message of
      * the same length that consists of that boundary forces a collision.
      */
     writefile(body,"xxxxxxxxxxxxxxxxxxxxxxxxxxxx");     /* 28 = boundary length */
     strcpy(m.bodyfile,body);
     j=apibody(SBAPI_MAILGUN,FALSE,&m);
     if (j != NULL) {
          CHAR first[64];
          const CHAR *b=strstr(ctype,"boundary=");

          strcpy(first,b != NULL ? b+9 : "?");
          free(j);
          CHECK(strlen(first) == 28,"Mailgun: boundary length as expected");
          writefile(body,first);
          j=apibody(SBAPI_MAILGUN,FALSE,&m);
          b=strstr(ctype,"boundary=");
          CHECK(j != NULL && b != NULL && strcmp(b+9,first) != 0
                && strstr(first,b+9) == NULL,
                "Mailgun: boundary chosen to avoid the message text");
          free(j);
     }

     DeleteFileA(body);
     DeleteFileA(att);
     DeleteFileA(empty);
}

/*
 * Brevo: JSON body, a visible text for blank messages, and attachments of
 * a type Brevo refuses sent inside a ZIP.  Field names, the blank-text
 * rule and the type list were measured live (sandbox) on 2026-10-12.
 */
static VOID
testbrevo(VOID)
{
     CHAR dir[MAX_PATH],body[MAX_PATH],att[MAX_PATH],*j,*p,*q,*zip;
     INT zlen;
     SBMAIL m;

     CHECK(sbapiBrevoType("FILE.ZIP") && sbapiBrevoType("photo.Jpeg")
        && sbapiBrevoType("A.B.PDF"),"Brevo: accepted types, any case");
     CHECK(!sbapiBrevoType("GAME.ARJ") && !sbapiBrevoType("README")
        && !sbapiBrevoType("X.") && !sbapiBrevoType("MSGS.QWK")
        && !sbapiBrevoType("TOOL.EXE") && !sbapiBrevoType("ZIP"),
           "Brevo: refused types");

     GetTempPathA(sizeof(dir),dir);
     _snprintf(body,sizeof(body),"%sSBTESTB.TXT",dir);
     _snprintf(att,sizeof(att),"%sSBTESTB.BIN",dir);
     writefile(body,"Hi\r\n");
     writefile(att,"ARJ!");

     memset(&m,0,sizeof(m));
     strcpy(m.fromname,"Sysop, The");
     strcpy(m.fromadr,"sysop@bbs.example");
     strcpy(m.replyto,"help@bbs.example");
     strcpy(m.to,"joe@example.com");
     strcpy(m.subject,"Hi");
     strcpy(m.bodyfile,body);
     strcpy(m.attfile,att);
     strcpy(m.attname,"PIC.GIF");

     j=apibody(SBAPI_BREVO,FALSE,&m);
     CHECK(j != NULL && strcmp(ctype,"application/json") == 0,
           "Brevo body built, JSON");
     if (j != NULL) {
          CHECK(strstr(j,"{\"sender\":{\"email\":\"sysop@bbs.example\","
                         "\"name\":\"Sysop, The\"},\"to\":[{\"email\":"
                         "\"joe@example.com\"}],\"replyTo\":{\"email\":"
                         "\"help@bbs.example\"},\"subject\":\"Hi\","
                         "\"textContent\":\"Hi\\r\\n\"") == j,
                "Brevo: sender, to, replyTo, subject, text");
          CHECK(strstr(j,",\"attachment\":[{\"name\":\"PIC.GIF\",\"content\":"
                         "\"QVJKIQ==\"}]}") != NULL,
                "Brevo: accepted type sent as it is");
          CHECK(strstr(j,"Sandbox") == NULL && j[strlen(j)-1] == '}'
                && j[strlen(j)-2] == ']',
                "Brevo: no sandbox unless asked, body closed");
          CHECK(strstr(j,"personalizations") == NULL
             && strstr(j,"fileblob") == NULL,"Brevo: own field names only");
          free(j);
     }

     /* a type Brevo refuses goes inside a ZIP that holds the original */
     strcpy(m.attname,"GAME.ARJ");
     j=apibody(SBAPI_BREVO,FALSE,&m);
     CHECK(j != NULL && strstr(j,"\"name\":\"GAME.ARJ.ZIP\"") != NULL,
           "Brevo: refused type renamed .ZIP");
     if (j != NULL && (p=strstr(j,"\"content\":\"")) != NULL) {
          p+=11;
          q=strchr(p,'"');
          if (q != NULL) {
               *q='\0';
          }
          zip=(CHAR *)malloc(strlen(p));
          zlen=sbB64Decode(p,zip,(INT)strlen(p));
          /* local header, stored, name GAME.ARJ, data ARJ!, CRC of ARJ! */
          CHECK(zlen > 30+8+4 && memcmp(zip,"PK\x03\x04",4) == 0
             && zip[8] == 0 && zip[9] == 0
             && memcmp(zip+30,"GAME.ARJ",8) == 0
             && memcmp(zip+38,"ARJ!",4) == 0,
                "Brevo: ZIP holds the original file, stored");
          CHECK(zlen > 18 && ((ULONG)(UCHAR)zip[14]
                | ((ULONG)(UCHAR)zip[15] << 8)
                | ((ULONG)(UCHAR)zip[16] << 16)
                | ((ULONG)(UCHAR)zip[17] << 24)) == sbCrc32("ARJ!",4),
                "Brevo: ZIP CRC matches the file");
          CHECK(zlen > 22 && memcmp(zip+zlen-22,"PK\x05\x06",4) == 0,
                "Brevo: ZIP end record");
          free(zip);
     }
     free(j);

     /* Brevo refuses blank text, including whitespace (measured) */
     writefile(body," \r\n\t\r\n");
     m.attfile[0]='\0';
     m.replyto[0]='\0';
     m.fromname[0]='\0';
     j=apibody(SBAPI_BREVO,TRUE,&m);
     CHECK(j != NULL && strstr(j,"\"textContent\":\"(This message has no "
                                 "text.)\\r\\n\"") != NULL,
           "Brevo: blank message gets a visible text");
     CHECK(j != NULL && strstr(j,"replyTo") == NULL
        && strstr(j,"\"name\"") == NULL && strstr(j,"attachment") == NULL,
           "Brevo: optional fields left out");
     /*
      * Sandbox must be a mail header INSIDE the JSON body.  Sent as an
      * HTTP request header, Brevo ignored it and delivered every message
      * (seen in Brevo's event log, 2026-10-12).
      */
     CHECK(j != NULL && strlen(j) > 36
        && strcmp(j+strlen(j)-36,",\"headers\":{\"X-Sib-Sandbox\":"
                                 "\"drop\"}}") == 0,
           "Brevo: sandbox is a mail header in the body");
     free(j);

     DeleteFileA(body);
     DeleteFileA(att);
}

static VOID
testzip(VOID)
{
     CHAR *z;
     size_t n;

     CHECK(sbCrc32("123456789",9) == 0xCBF43926UL,"CRC-32 check value");
     z=sbZipStore("A.TXT","hello",5,(time_t)0,&n);
     CHECK(z != NULL && n == 30+5+5+46+5+22,"ZIP size for one stored file");
     if (z != NULL) {
          CHECK(memcmp(z+n-22,"PK\x05\x06",4) == 0
             && memcmp(z+40,"PK\x01\x02",4) == 0
             && (UCHAR)z[n-6] == 40 && z[n-5] == 0,
                "ZIP central directory found from the end record");
          free(z);
     }
}

/*
 * How API replies are classed.  The rule: only a success is
 * OK, and nothing about the account, key or provider may return users'
 * mail, so every SendGrid failure is TEMP.
 */
static VOID
testapijudge(VOID)
{
     static const CHAR sgerr[]="{\"errors\":[{\"message\":\"The from address "
          "does not match a verified Sender Identity.\",\"field\":\"from\","
          "\"help\":null}]}";
     SBRESULT res;
     DWORD st;
     INT bad=0;

     for (st=100 ; st <= 599 ; st++) {
          memset(&res,0,sizeof(res));
          sbapiJudge(SBAPI_SENDGRID,st,sgerr,"",&res);
          if (res.status != (st >= 200 && st <= 299 ? SBR_OK : SBR_TEMP)) {
               bad++;
          }
     }
     CHECK(bad == 0,"SendGrid: 2xx is OK, every other status is TEMP");

     memset(&res,0,sizeof(res));
     sbapiJudge(SBAPI_SENDGRID,202,"","abc123",&res);
     CHECK(res.status == SBR_OK && strstr(res.text,"abc123") != NULL,
           "SendGrid: 202 accepted, message id reported");
     memset(&res,0,sizeof(res));
     sbapiJudge(SBAPI_SENDGRID,403,sgerr,"",&res);
     CHECK(strcmp(res.text,"The from address does not match a verified "
                  "Sender Identity. [from]") == 0,
           "SendGrid: error message and field reported");
     memset(&res,0,sizeof(res));
     sbapiJudge(SBAPI_SENDGRID,401,"{\"errors\":[{\"message\":\"The provided "
                "authorization grant is invalid, expired, or revoked\","
                "\"field\":null,\"help\":null}]}","",&res);
     CHECK(res.status == SBR_TEMP && strcmp(res.text,"The provided "
           "authorization grant is invalid, expired, or revoked") == 0,
           "SendGrid: bad key is TEMP, null field left out");
     memset(&res,0,sizeof(res));
     sbapiJudge(SBAPI_SENDGRID,502,"","",&res);
     CHECK(res.status == SBR_TEMP && strcmp(res.text,"HTTP status 502") == 0,
           "SendGrid: no error body");

     bad=0;
     for (st=100 ; st <= 599 ; st++) {
          memset(&res,0,sizeof(res));
          sbapiJudge(SBAPI_MAILGUN,st,"{\"message\":\"x\"}","",&res);
          if (res.status != (st >= 200 && st <= 299 ? SBR_OK : SBR_TEMP)) {
               bad++;
          }
     }
     CHECK(bad == 0,"Mailgun: 2xx is OK, every other status is TEMP");
     memset(&res,0,sizeof(res));
     sbapiJudge(SBAPI_MAILGUN,200,"{\"id\":\"<20261012.abc@mg.example>\","
                "\"message\":\"Queued. Thank you.\"}","",&res);
     CHECK(res.status == SBR_OK && strstr(res.text,"<20261012.abc@mg.example>")
           != NULL,"Mailgun: 200 accepted, message id reported");
     memset(&res,0,sizeof(res));
     sbapiJudge(SBAPI_MAILGUN,400,"{\"message\":\"to parameter is not a valid "
                "address. please check documentation\"}","",&res);
     CHECK(strcmp(res.text,"to parameter is not a valid address. please "
                  "check documentation") == 0,"Mailgun: error message reported");
     memset(&res,0,sizeof(res));
     sbapiJudge(SBAPI_MAILGUN,401,"Forbidden\n","",&res);
     CHECK(res.status == SBR_TEMP
        && strcmp(res.text,"HTTP status 401: Forbidden (check the API key, "
                  "the Mailgun domain, and the API host's region)") == 0,
           "Mailgun: bare Forbidden reported, with what to check");

     /* Brevo: only an unsupported attachment type is PERM */
     bad=0;
     for (st=100 ; st <= 599 ; st++) {
          memset(&res,0,sizeof(res));
          sbapiJudge(SBAPI_BREVO,st,"{\"code\":\"invalid_parameter\","
                     "\"message\":\"email is not valid in to\"}","",&res);
          if (res.status != (st >= 200 && st <= 299 ? SBR_OK : SBR_TEMP)) {
               bad++;
          }
     }
     CHECK(bad == 0,"Brevo: 2xx is OK, every other status is TEMP");
     memset(&res,0,sizeof(res));
     sbapiJudge(SBAPI_BREVO,201,"{\"messageId\":\"<2026.1@smtp-relay>\"}","",
                &res);
     CHECK(res.status == SBR_OK && strstr(res.text,"<2026.1@smtp-relay>")
           != NULL,"Brevo: 201 accepted, message id reported");
     memset(&res,0,sizeof(res));
     sbapiJudge(SBAPI_BREVO,400,"{\"code\":\"invalid_parameter\",\"message\":"
                "\"Unsupported file format: arj\"}","",&res);
     CHECK(res.status == SBR_PERM && strcmp(res.text,"Unsupported file "
           "format: arj [invalid_parameter]") == 0,
           "Brevo: unsupported attachment type is PERM");
     memset(&res,0,sizeof(res));
     sbapiJudge(SBAPI_BREVO,401,"{\"message\":\"We have detected you are "
                "using an unrecognised IP address 192.0.2.1.\",\"code\":"
                "\"unauthorized\"}","",&res);
     CHECK(res.status == SBR_TEMP && strncmp(res.text,"We have detected you "
           "are using an unrecognised IP address",56) == 0,
           "Brevo: unauthorised IP is TEMP and explained");

     /* SMTP2GO rules are unchanged */
     memset(&res,0,sizeof(res));
     sbapiJudge(SBAPI_SMTP2GO,200,"{\"data\":{\"succeeded\":1,\"failed\":0,"
                "\"email_id\":\"x1\"}}","",&res);
     CHECK(res.status == SBR_OK,"SMTP2GO: succeeded is OK");
     memset(&res,0,sizeof(res));
     sbapiJudge(SBAPI_SMTP2GO,200,"{\"data\":{\"succeeded\":0,\"failed\":1,"
                "\"failures\":[\"bad address\"]}}","",&res);
     CHECK(res.status == SBR_PERM,"SMTP2GO: listed failure is PERM");
     memset(&res,0,sizeof(res));
     sbapiJudge(SBAPI_SMTP2GO,400,"{\"data\":{\"error\":\"no permission\"}}",
                "",&res);
     CHECK(res.status == SBR_TEMP,"SMTP2GO: 400 is TEMP");
}

INT
main(VOID)
{
     testhookaction();
     testinvariants();
     testreplyto();
     testtext();
     testbase64();
     testapibody();
     testbrevo();
     testzip();
     testapijudge();
     printf("%d checks, %d failed\n",checks,failures);
     return(failures == 0 ? 0 : 1);
}
