/***************************************************************************
 *                                                                         *
 *   SBAPI.C                                                               *
 *                                                                         *
 *   Better SMTP Relay (SNBSMTPR) for The Major BBS v10                    *
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   HTTP API delivery through WinHTTP (built into Windows, so no extra   *
 *   DLLs ship with the module).  WinHTTP checks the provider's HTTPS     *
 *   certificate against the Windows certificate store.                    *
 *                                                                         *
 *   SMTP2GO: POST https://<host>/v3/email/send                            *
 *            header  X-Smtp2go-Api-Key: <key>                             *
 *            body    JSON: sender, to[], subject, text_body,              *
 *                    custom_headers[] (Reply-To), attachments[]           *
 *   This is the endpoint SMTP2GO API keys are allowed to use by default. *
 *   A 200 reply still has to be checked: "succeeded" must be at least 1.  *
 *                                                                         *
 *   SendGrid: POST https://<host>/v3/mail/send                            *
 *            header  Authorization: Bearer <key>                          *
 *            body    JSON: personalizations[].to[], from, reply_to,       *
 *                    subject, content[] (text/plain), attachments[]      *
 *   Success is 202 (200 in sandbox mode) with an empty body; the message *
 *   id comes back in the X-Message-Id header.  SendGrid refuses an       *
 *   empty content value, so an empty message is sent as one blank line.  *
 *                                                                         *
 *   Mailgun: POST https://<host>/v3/<domain>/messages                     *
 *            header  Authorization: Basic base64("api:" <key>)            *
 *            body    multipart/form-data: from, to, subject, text,        *
 *                    h:Reply-To, attachment (a file part)                 *
 *   Success is 200 with {"id":"<...>","message":"Queued..."}; errors are  *
 *   {"message":"..."}, except a bad key, which is a bare "Forbidden"     *
 *   (401).  Like SendGrid, Mailgun refuses an empty text.  A "domain     *
 *   sending key" only works with its own domain and region.               *
 *                                                                         *
 *   Brevo:   POST https://<host>/v3/smtp/email                            *
 *            header  api-key: <key>                                       *
 *            body    JSON: sender, to[], replyTo, subject, textContent,   *
 *                    attachment[] (name, content)                         *
 *   Success is 201 {"messageId":"<...>"}; errors are {"code","message"}. *
 *   Brevo refuses a whitespace-only textContent and accepts only a fixed *
 *   list of attachment types (checked live, 2026-10-12): anything else   *
 *   is sent inside a one-file ZIP.  Calls from an IP address the account *
 *   has not authorised get 401 "unrecognised IP address".  Sandbox mode  *
 *   is "headers":{"X-Sib-Sandbox":"drop"} in the JSON body: sent as an   *
 *   HTTP request header it is ignored and the mail really goes out       *
 *   (found the hard way, 2026-10-12: Brevo's event log showed every     *
 *   "sandbox" probe delivered).                                           *
 *                                                                         *
 *   Failure classes follow the SMTP client's rules: network trouble,      *
 *   provider outages, rate limits and a bad or unauthorised key are      *
 *   temporary (the mail stays queued).  Only an SMTP2GO 200 reply that   *
 *   lists the message as failed is permanent.  SendGrid, Mailgun and     *
 *   Brevo accept or refuse a request as a whole, so their failures are   *
 *   temporary, except Brevo's "Unsupported file format", which can only *
 *   be about this message's attachment.                                   *
 *                                                                         *
 *   Worker-thread only: no BBS SDK calls are made from this file.         *
 *                                                                         *
 ***************************************************************************/

#include "SBAPI.H"
#include "SBUTIL.H"
#include <winhttp.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#pragma comment(lib, "winhttp.lib")

typedef struct jbuf {              /* growable request body (JSON or form) */
     CHAR *p;
     size_t len,size;
     BOOL oom;
} JBUF;

static VOID jraw(JBUF *j, const CHAR *s, size_t n);
static VOID jputs(JBUF *j, const CHAR *s);
static VOID jstr(JBUF *j, const CHAR *s, size_t n);
static VOID jsmtp2go(JBUF *j, const SBMAIL *m, const CHAR *text,
                     LONG textlen);
static VOID jsendgrid(JBUF *j, const SBMAIL *m, const CHAR *text,
                      LONG textlen);
static VOID jattach(JBUF *j, INT provider, const SBMAIL *m, const CHAR *att,
                    LONG attlen);
static VOID fmailgun(JBUF *j, const SBAPICFG *cfg, const SBMAIL *m,
                     const CHAR *bnd, const CHAR *text, LONG textlen,
                     const CHAR *att, LONG attlen);
static VOID fpart(JBUF *j, const CHAR *bnd, const CHAR *name,
                  const CHAR *val, size_t n);
static VOID mkboundary(CHAR *bnd, const CHAR *text, LONG textlen,
                       const CHAR *att, LONG attlen);
static BOOL contains(const CHAR *hay, size_t hlen, const CHAR *needle);
static BOOL okdomain(const CHAR *dom);
static VOID jbrevo(JBUF *j, const SBMAIL *m, const CHAR *text, LONG textlen,
                   const CHAR *attname, const CHAR *att, LONG attlen);
static BOOL blank(const CHAR *text, LONG textlen);
static VOID fail(SBRESULT *res, INT status, const CHAR *stage,
                 const CHAR *fmt, ...);
static VOID logline(const SBAPICFG *cfg, const CHAR *line);
static LONG jsonnum(const CHAR *json, const CHAR *name);
static BOOL jsonstr(const CHAR *json, const CHAR *name, CHAR *out,
                    size_t outsz);
static VOID winhttperr(SBRESULT *res, const CHAR *what);

VOID
sbapiSend(                         /* deliver one message via the HTTP API */
const SBAPICFG *cfg,               /*   provider settings                  */
const SBMAIL *m,                   /*   the message                        */
SBRESULT *res)                     /*   outcome                            */
{
     HINTERNET ses=NULL,con=NULL,req=NULL;
     CHAR *body=NULL,*resp=NULL,line[512],msgid[128],path[300];
     CHAR ctype[SBAPI_CTYPESZ],login[300],auth[408];
     WCHAR whost[256],wheader[600],wid[128],wpath[300];
     size_t bodylen;
     DWORD status=0,statsz=sizeof(status),got,resplen=0,respsz=0,idsz;
     INT tmo;

     memset(res,0,sizeof(*res));
     memset(wheader,0,sizeof(wheader));
     memset(login,0,sizeof(login));
     memset(auth,0,sizeof(auth));
     msgid[0]='\0';
     res->status=SBR_TEMP;
     sbStrCopy(res->authmech,"API KEY",sizeof(res->authmech));

     if (cfg->key == NULL || cfg->key[0] == '\0') {
          fail(res,SBR_TEMP,"API","No API key is configured");
          return;
     }
     if (cfg->provider == SBAPI_SENDGRID) {
          sbStrCopy(path,"/v3/mail/send",sizeof(path));
     }
     else if (cfg->provider == SBAPI_BREVO) {
          sbStrCopy(path,"/v3/smtp/email",sizeof(path));
     }
     else if (cfg->provider == SBAPI_MAILGUN) {
          if (cfg->domain == NULL || cfg->domain[0] == '\0') {
               fail(res,SBR_TEMP,"API","No Mailgun domain is configured");
               return;
          }
          if (!okdomain(cfg->domain)) {
               fail(res,SBR_TEMP,"API","Mailgun domain \"%.64s\" is not a "
                    "valid domain name",cfg->domain);
               return;
          }
          _snprintf(path,sizeof(path)-1,"/v3/%s/messages",cfg->domain);
          path[sizeof(path)-1]='\0';
     }
     else {
          sbStrCopy(path,"/v3/email/send",sizeof(path));
     }
     MultiByteToWideChar(CP_ACP,0,path,-1,wpath,sizeof(wpath)/sizeof(wpath[0]));

     /* 1. the request body */
     if ((body=sbapiBuildBody(cfg,m,&bodylen,ctype,res)) == NULL) {
          return;
     }

     /* 2. open an HTTPS connection to the provider */
     MultiByteToWideChar(CP_ACP,0,cfg->host,-1,whost,
                         sizeof(whost)/sizeof(whost[0]));
     ses=WinHttpOpen(L"SNBSMTPR",WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                     WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0);
     if (ses == NULL) {
          winhttperr(res,"Could not start WinHTTP");
          goto done;
     }
     tmo=cfg->timeout*1000;
     WinHttpSetTimeouts(ses,tmo,tmo,tmo,tmo);
     _snprintf(line,sizeof(line)-1,"POST https://%s%s (%s%s, to %s, "
               "%lu byte request)",cfg->host,path,sbapiName(cfg->provider),
               cfg->sandbox ? " sandbox" : "",m->to,(unsigned long)bodylen);
     line[sizeof(line)-1]='\0';
     logline(cfg,line);
     if ((con=WinHttpConnect(ses,whost,INTERNET_DEFAULT_HTTPS_PORT,0))
         == NULL) {
          winhttperr(res,"Could not connect");
          goto done;
     }
     req=WinHttpOpenRequest(con,L"POST",wpath,NULL,
                            WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,
                            WINHTTP_FLAG_SECURE);
     if (req == NULL) {
          winhttperr(res,"Could not create request");
          goto done;
     }

     /* 3. send it; the key travels in a header, never in the log */
     if (cfg->provider == SBAPI_SENDGRID) {
          _snwprintf(wheader,sizeof(wheader)/sizeof(wheader[0])-1,
                     L"Content-Type: %S\r\n"
                     L"Accept: application/json\r\n"
                     L"Authorization: Bearer %S",ctype,cfg->key);
     }
     else if (cfg->provider == SBAPI_BREVO) {
          _snwprintf(wheader,sizeof(wheader)/sizeof(wheader[0])-1,
                     L"Content-Type: %S\r\n"
                     L"Accept: application/json\r\n"
                     L"api-key: %S",ctype,cfg->key);
     }
     else if (cfg->provider == SBAPI_MAILGUN) {
          _snprintf(login,sizeof(login)-1,"api:%s",cfg->key);
          if (sbB64Size(strlen(login)) > sizeof(auth)) {
               fail(res,SBR_TEMP,"API","API key is too long");
               goto done;
          }
          sbB64Encode(login,strlen(login),auth);
          _snwprintf(wheader,sizeof(wheader)/sizeof(wheader[0])-1,
                     L"Content-Type: %S\r\n"
                     L"Accept: application/json\r\n"
                     L"Authorization: Basic %S",ctype,auth);
     }
     else {
          _snwprintf(wheader,sizeof(wheader)/sizeof(wheader[0])-1,
                     L"Content-Type: %S\r\n"
                     L"Accept: application/json\r\n"
                     L"X-Smtp2go-Api-Key: %S",ctype,cfg->key);
     }
     wheader[sizeof(wheader)/sizeof(wheader[0])-1]=L'\0';
     if (!WinHttpSendRequest(req,wheader,(DWORD)-1L,body,(DWORD)bodylen,
                             (DWORD)bodylen,0)
      || !WinHttpReceiveResponse(req,NULL)) {
          winhttperr(res,"Request failed");
          goto done;
     }
     WinHttpQueryHeaders(req,WINHTTP_QUERY_STATUS_CODE
                        |WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,
                        &status,&statsz,WINHTTP_NO_HEADER_INDEX);
     idsz=sizeof(wid);
     if (WinHttpQueryHeaders(req,WINHTTP_QUERY_CUSTOM,L"X-Message-Id",wid,
                             &idsz,WINHTTP_NO_HEADER_INDEX)) {
          WideCharToMultiByte(CP_ACP,0,wid,-1,msgid,sizeof(msgid),NULL,NULL);
          msgid[sizeof(msgid)-1]='\0';
     }

     /* 4. read the JSON reply (kept small: we only need a few fields) */
     respsz=8192;
     if ((resp=(CHAR *)malloc(respsz)) == NULL) {
          fail(res,SBR_TEMP,"API","Out of memory");
          goto done;
     }
     while (resplen < respsz-1
         && WinHttpReadData(req,resp+resplen,respsz-1-resplen,&got)
         && got > 0) {
          resplen+=got;
     }
     resp[resplen]='\0';
     _snprintf(line,sizeof(line)-1,"HTTP %lu %.400s",(unsigned long)status,
               resp[0] != '\0' ? resp : msgid);
     line[sizeof(line)-1]='\0';
     logline(cfg,line);

     /* 5. decide what happened */
     sbapiJudge(cfg->provider,status,resp,msgid,res);

done:
     SecureZeroMemory(wheader,sizeof(wheader));
     SecureZeroMemory(login,sizeof(login));
     SecureZeroMemory(auth,sizeof(auth));
     if (req != NULL) {
          WinHttpCloseHandle(req);
     }
     if (con != NULL) {
          WinHttpCloseHandle(con);
     }
     if (ses != NULL) {
          WinHttpCloseHandle(ses);
     }
     free(body);
     free(resp);
}

const CHAR *                       /*   e.g. "SendGrid"                    */
sbapiName(                         /* a provider's name, for display       */
INT provider)                      /*   SBAPI_xxx                          */
{
     return(provider == SBAPI_SENDGRID ? "SendGrid"
          : provider == SBAPI_MAILGUN  ? "Mailgun"
          : provider == SBAPI_BREVO    ? "Brevo" : "SMTP2GO");
}

const CHAR *                       /*   e.g. "api.sendgrid.com"            */
sbapiDefaultHost(                  /* a provider's usual API host          */
INT provider)                      /*   SBAPI_xxx                          */
{
     return(provider == SBAPI_SENDGRID ? "api.sendgrid.com"
          : provider == SBAPI_MAILGUN  ? "api.mailgun.net"
          : provider == SBAPI_BREVO    ? "api.brevo.com" : "api.smtp2go.com");
}

/*
 * The attachment types Brevo accepts.  Measured 2026-10-12 against
 * /v3/smtp/email in sandbox mode: exactly these 52 passed (case does not
 * matter); ARJ, LZH, RAR, 7Z, GZ, ANS, NFO, QWK, EXE, files without an
 * extension and others got 400 "Unsupported file format".
 */
static const CHAR *brevotypes[]={
     "xlsx","xls","ods","docx","docm","doc","csv","pdf","txt","gif","jpg",
     "jpeg","png","tif","tiff","rtf","bmp","cgm","css","shtml","html","htm",
     "zip","xml","ppt","pptx","tar","ez","ics","mobi","msg","pub","eps",
     "odt","mp3","m4a","m4v","wma","ogg","flac","wav","aif","aifc","aiff",
     "mp4","mov","avi","mkv","mpeg","mpg","wmv","pkpass"
};

BOOL                               /*   TRUE if Brevo takes it as it is    */
sbapiBrevoType(                    /* is this attachment type allowed?     */
const CHAR *fname)                 /*   attachment file name               */
{
     const CHAR *dot=strrchr(fname,'.');
     size_t i;

     if (dot == NULL || dot[1] == '\0') {
          return(FALSE);
     }
     for (i=0 ; i < sizeof(brevotypes)/sizeof(brevotypes[0]) ; i++) {
          if (_stricmp(dot+1,brevotypes[i]) == 0) {
               return(TRUE);
          }
     }
     return(FALSE);
}

VOID
sbapiJudge(                        /* decide the outcome of an API reply   */
INT provider,                      /*   SBAPI_xxx                          */
DWORD status,                      /*   HTTP status code                   */
const CHAR *resp,                  /*   reply body (may be "")             */
const CHAR *msgid,                 /*   message id header (may be "")      */
SBRESULT *res)                     /*   outcome                            */
{
     CHAR why[SBR_TEXTSZ],code[96];

     res->code=(INT)status;
     if (provider == SBAPI_BREVO) {
          if (status >= 200 && status <= 299) {
               res->status=SBR_OK;
               sbStrCopy(res->stage,"DELIVERED",sizeof(res->stage));
               if (jsonstr(resp,"messageId",why,sizeof(why))) {
                    _snprintf(res->text,sizeof(res->text)-1,
                              "Accepted by API (message id %s)",why);
                    res->text[sizeof(res->text)-1]='\0';
               }
               else {
                    sbStrCopy(res->text,"Accepted by API",sizeof(res->text));
               }
               return;
          }
          /* {"code":"invalid_parameter","message":"..."} */
          if (!jsonstr(resp,"message",why,sizeof(why))) {
               _snprintf(why,sizeof(why)-1,"HTTP status %lu",
                         (unsigned long)status);
               why[sizeof(why)-1]='\0';
          }
          else if (jsonstr(resp,"code",code,sizeof(code))) {
               sbStrCat(why," [",sizeof(why));
               sbStrCat(why,code,sizeof(why));
               sbStrCat(why,"]",sizeof(why));
          }
          /*
           * Temporary like every other API failure, with one exception: an
           * attachment type Brevo will not take can never be sent, however
           * long it waits, so it goes back to the sender now.  Unsupported
           * types are normally zipped first; this catches a change in
           * Brevo's list.
           */
          fail(res,status == 400 && strncmp(why,"Unsupported file format",23)
                   == 0 ? SBR_PERM : SBR_TEMP,"API","%s",why);
          return;
     }
     if (provider == SBAPI_MAILGUN) {
          if (status >= 200 && status <= 299) {
               res->status=SBR_OK;
               sbStrCopy(res->stage,"DELIVERED",sizeof(res->stage));
               if (jsonstr(resp,"id",why,sizeof(why))) {
                    _snprintf(res->text,sizeof(res->text)-1,
                              "Accepted by API (message id %s)",why);
                    res->text[sizeof(res->text)-1]='\0';
               }
               else {
                    sbStrCopy(res->text,"Accepted by API",sizeof(res->text));
               }
               return;
          }
          /* {"message":"..."}; a bad key is a bare "Forbidden" (401) */
          if (!jsonstr(resp,"message",why,sizeof(why))) {
               _snprintf(why,sizeof(why)-1,"HTTP status %lu%s%.80s",
                         (unsigned long)status,
                         resp[0] != '\0' && resp[0] != '{' ? ": " : "",
                         resp[0] != '{' ? resp : "");
               why[sizeof(why)-1]='\0';
               why[strcspn(why,"\r\n")]='\0';
          }
          if (status == 401) {     /* one answer for three different mistakes */
               sbStrCat(why," (check the API key, the Mailgun domain, and "
                        "the API host's region)",sizeof(why));
          }
          /*
           * Mailgun accepts or refuses the request as a whole, and a bad
           * key, a key for another domain or region, and a bad address
           * all come back as 400/401, so the mail stays queued.
           */
          fail(res,SBR_TEMP,"API","%s",why);
          return;
     }
     if (provider == SBAPI_SENDGRID) {
          if (status >= 200 && status <= 299) {
               res->status=SBR_OK;
               sbStrCopy(res->stage,"DELIVERED",sizeof(res->stage));
               if (msgid != NULL && msgid[0] != '\0') {
                    _snprintf(res->text,sizeof(res->text)-1,
                              "Accepted by API (message id %s)",msgid);
                    res->text[sizeof(res->text)-1]='\0';
               }
               else {
                    sbStrCopy(res->text,"Accepted by API",sizeof(res->text));
               }
               return;
          }
          /* {"errors":[{"message":"...","field":"...","help":...}]} */
          if (!jsonstr(resp,"message",why,sizeof(why))) {
               _snprintf(why,sizeof(why)-1,"HTTP status %lu",
                         (unsigned long)status);
               why[sizeof(why)-1]='\0';
          }
          else if (jsonstr(resp,"field",code,sizeof(code))) {
               sbStrCat(why," [",sizeof(why));
               sbStrCat(why,code,sizeof(why));
               sbStrCat(why,"]",sizeof(why));
          }
          /*
           * SendGrid accepts or refuses the request as a whole.  A 400 can
           * be a settings problem as easily as a bad message, and 401/403
           * (key, unverified sender) are settings problems, so the mail
           * stays queued.  A message that really cannot be sent is
           * returned to its sender when it expires from the queue.
           */
          fail(res,SBR_TEMP,"API","%s",why);
          return;
     }

     if (status == 200) {
          LONG ok=jsonnum(resp,"succeeded");
          LONG bad=jsonnum(resp,"failed");

          if (ok >= 1 && bad <= 0) {
               res->status=SBR_OK;
               sbStrCopy(res->stage,"DELIVERED",sizeof(res->stage));
               if (jsonstr(resp,"email_id",why,sizeof(why))) {
                    _snprintf(res->text,sizeof(res->text)-1,
                              "Accepted by API (email id %s)",why);
                    res->text[sizeof(res->text)-1]='\0';
               }
               else {
                    sbStrCopy(res->text,"Accepted by API",sizeof(res->text));
               }
               return;
          }
          /* 200 with failures listed: the provider refused this message */
          if (!jsonstr(resp,"failures",why,sizeof(why))
           && !jsonstr(resp,"error",why,sizeof(why))) {
               sbStrCopy(why,"Provider reported the message as failed",
                         sizeof(why));
          }
          fail(res,SBR_PERM,"API","%s",why);
          return;
     }
     if (!jsonstr(resp,"error",why,sizeof(why))) {
          _snprintf(why,sizeof(why)-1,"HTTP status %lu",
                    (unsigned long)status);
          why[sizeof(why)-1]='\0';
     }
     if (jsonstr(resp,"error_code",code,sizeof(code))) {
          sbStrCat(why," [",sizeof(why));
          sbStrCat(why,code,sizeof(why));
          sbStrCat(why,"]",sizeof(why));
     }
     /*
      * Any non-200 reply keeps the message queued.  SMTP2GO reports
      * settings problems (wrong key, key without permission for this
      * endpoint, unverified sender) as HTTP 400 alongside genuine
      * request errors, and the two cannot be told apart reliably, so
      * a 400 must never bounce users' mail.  A message that really
      * cannot be sent is returned to its sender when it expires from
      * the queue.
      */
     fail(res,SBR_TEMP,"API","%s",why);
}

CHAR *                             /*   malloc'd JSON, NULL on failure     */
sbapiBuildBody(                    /* the request body for a provider      */
const SBAPICFG *cfg,               /*   provider settings                  */
const SBMAIL *m,                   /*   the message                        */
size_t *len,                       /*   receives the body length           */
CHAR *ctype,                       /*   receives its Content-Type          */
SBRESULT *res)                     /*   reason, on failure                 */
{
     JBUF j;
     CHAR *text,*att=NULL,bnd[48],zname[SBM_ATTNSZ+4];
     LONG textlen,attlen=0;

     memset(&j,0,sizeof(j));
     if ((text=sbmailReadBody(m,&textlen,SBAPI_MAXATT)) == NULL) {
          fail(res,SBR_TEMP,"API","Could not read the queued message text");
          return(NULL);
     }
     if (m->attfile[0] != '\0'
      && (att=sbReadFile(m->attfile,&attlen,SBAPI_MAXATT)) == NULL) {
          fail(res,SBR_TEMP,"API","Could not read the attachment file "
               "(missing, or larger than %ld MB)",SBAPI_MAXATT/(1024L*1024L));
          free(text);
          return(NULL);
     }

     sbStrCopy(ctype,"application/json",SBAPI_CTYPESZ);
     if (cfg->provider == SBAPI_MAILGUN) {
          mkboundary(bnd,text,textlen,att,attlen);
          _snprintf(ctype,SBAPI_CTYPESZ-1,"multipart/form-data; boundary=%s",
                    bnd);
          ctype[SBAPI_CTYPESZ-1]='\0';
          fmailgun(&j,cfg,m,bnd,text,textlen,att,attlen);
     }
     else if (cfg->provider == SBAPI_BREVO) {
          if (att != NULL && !sbapiBrevoType(m->attname)) {
               CHAR *zip,line[300];
               size_t ziplen;

               /* a type Brevo refuses travels inside a ZIP */
               if ((zip=sbZipStore(m->attname,att,(size_t)attlen,time(NULL),
                                   &ziplen)) == NULL) {
                    j.oom=TRUE;
               }
               else {
                    free(att);
                    att=zip;
                    attlen=(LONG)ziplen;
               }
               sbStrCopy(zname,m->attname,sizeof(zname)-4);
               sbStrCat(zname,".ZIP",sizeof(zname));
               _snprintf(line,sizeof(line)-1,"Brevo does not accept %s "
                         "attachments: sent as %s",m->attname,zname);
               line[sizeof(line)-1]='\0';
               logline(cfg,line);
          }
          else {
               sbStrCopy(zname,m->attname,sizeof(zname));
          }
          jbrevo(&j,m,text,textlen,zname,att,attlen);
          if (cfg->sandbox) {
               /* a mail header in the body; as an HTTP header it is ignored */
               jputs(&j,",\"headers\":{\"X-Sib-Sandbox\":\"drop\"}");
          }
          jputs(&j,"}");
     }
     else if (cfg->provider == SBAPI_SENDGRID) {
          jsendgrid(&j,m,text,textlen);
          jattach(&j,cfg->provider,m,att,attlen);
          if (cfg->sandbox) {
               jputs(&j,",\"mail_settings\":{\"sandbox_mode\":"
                     "{\"enable\":true}}");
          }
          jputs(&j,"}");
     }
     else {
          jsmtp2go(&j,m,text,textlen);
          jattach(&j,cfg->provider,m,att,attlen);
          jputs(&j,",\"fastaccept\":false}");
     }
     free(text);
     free(att);
     if (j.oom) {
          free(j.p);
          fail(res,SBR_TEMP,"API","Out of memory");
          return(NULL);
     }
     *len=j.len;
     return(j.p);
}

static VOID
jsmtp2go(                          /* SMTP2GO fields, before attachments   */
JBUF *j,
const SBMAIL *m,
const CHAR *text,
LONG textlen)
{
     CHAR sender[SBM_NAMESZ+SBM_ADRSZ+8];
     const CHAR *subj=m->subject[0] != '\0' ? m->subject : "(no subject)";

     /* sender in "Name <address>" form, as SMTP2GO documents it */
     if (m->fromname[0] != '\0') {
          _snprintf(sender,sizeof(sender)-1,"%s <%s>",m->fromname,m->fromadr);
     }
     else {
          _snprintf(sender,sizeof(sender)-1,"<%s>",m->fromadr);
     }
     sender[sizeof(sender)-1]='\0';

     jputs(j,"{\"sender\":");
     jstr(j,sender,strlen(sender));
     jputs(j,",\"to\":[");
     jstr(j,m->to,strlen(m->to));
     jputs(j,"],\"subject\":");
     jstr(j,subj,strlen(subj));
     jputs(j,",\"text_body\":");
     jstr(j,text,(size_t)textlen);
     if (m->replyto[0] != '\0') {
          jputs(j,",\"custom_headers\":[{\"header\":\"Reply-To\",\"value\":");
          jstr(j,m->replyto,strlen(m->replyto));
          jputs(j,"}]");
     }
}

static VOID
jsendgrid(                         /* SendGrid fields, before attachments  */
JBUF *j,
const SBMAIL *m,
const CHAR *text,
LONG textlen)
{
     const CHAR *subj=m->subject[0] != '\0' ? m->subject : "(no subject)";

     jputs(j,"{\"personalizations\":[{\"to\":[{\"email\":");
     jstr(j,m->to,strlen(m->to));
     jputs(j,"}]}],\"from\":{\"email\":");
     jstr(j,m->fromadr,strlen(m->fromadr));
     if (m->fromname[0] != '\0') {
          jputs(j,",\"name\":");
          jstr(j,m->fromname,strlen(m->fromname));
     }
     jputs(j,"}");
     if (m->replyto[0] != '\0') {
          jputs(j,",\"reply_to\":{\"email\":");
          jstr(j,m->replyto,strlen(m->replyto));
          jputs(j,"}");
     }
     jputs(j,",\"subject\":");
     jstr(j,subj,strlen(subj));
     jputs(j,",\"content\":[{\"type\":\"text/plain\",\"value\":");
     if (textlen > 0) {
          jstr(j,text,(size_t)textlen);
     }
     else {
          jputs(j,"\"\\r\\n\"");   /* SendGrid refuses an empty value      */
     }
     jputs(j,"}]");
}

static VOID
jattach(                           /* the attachment list, if there is one */
JBUF *j,
INT provider,
const SBMAIL *m,
const CHAR *att,
LONG attlen)
{
     CHAR *b64;
     const CHAR *mime;

     if (att == NULL) {
          return;
     }
     if ((b64=(CHAR *)malloc(sbB64Size((size_t)attlen))) == NULL) {
          j->oom=TRUE;
          return;
     }
     sbB64Encode(att,(size_t)attlen,b64);
     mime=sbMimeType(m->attname);
     jputs(j,",\"attachments\":[{\"filename\":");
     jstr(j,m->attname,strlen(m->attname));
     if (provider == SBAPI_SENDGRID) {
          jputs(j,",\"type\":");
          jstr(j,mime,strlen(mime));
          jputs(j,",\"disposition\":\"attachment\",\"content\":\"");
     }
     else {
          jputs(j,",\"mimetype\":");
          jstr(j,mime,strlen(mime));
          jputs(j,",\"fileblob\":\"");
     }
     jraw(j,b64,strlen(b64));
     jputs(j,"\"}]");
     free(b64);
}

static VOID
fmailgun(                          /* Mailgun's multipart/form-data body   */
JBUF *j,
const SBAPICFG *cfg,
const SBMAIL *m,
const CHAR *bnd,
const CHAR *text,
LONG textlen,
const CHAR *att,
LONG attlen)
{
     CHAR from[SBM_NAMESZ*2+SBM_ADRSZ+8],fname[SBM_ATTNSZ];
     const CHAR *subj=m->subject[0] != '\0' ? m->subject : "(no subject)";
     const CHAR *mime;
     size_t n=0,i;

     /*
      * From as "Name" <address>: the name is always quoted (Mailgun reads
      * an unquoted comma as a second address), with \ and " escaped.
      */
     if (m->fromname[0] != '\0') {
          from[n++]='"';
          for (i=0 ; m->fromname[i] != '\0' && n < sizeof(from)-4 ; i++) {
               CHAR c=m->fromname[i];

               if (c == '\r' || c == '\n') {
                    c=' ';
               }
               if (c == '"' || c == '\\') {
                    from[n++]='\\';
               }
               from[n++]=c;
          }
          from[n++]='"';
          from[n++]=' ';
     }
     from[n]='\0';
     sbStrCat(from,"<",sizeof(from));
     sbStrCat(from,m->fromadr,sizeof(from));
     sbStrCat(from,">",sizeof(from));

     fpart(j,bnd,"from",from,strlen(from));
     fpart(j,bnd,"to",m->to,strlen(m->to));
     fpart(j,bnd,"subject",subj,strlen(subj));
     if (textlen > 0) {
          fpart(j,bnd,"text",text,(size_t)textlen);
     }
     else {
          fpart(j,bnd,"text","\r\n",2);  /* Mailgun refuses an empty text */
     }
     if (m->replyto[0] != '\0') {
          fpart(j,bnd,"h:Reply-To",m->replyto,strlen(m->replyto));
     }
     if (cfg->sandbox) {
          fpart(j,bnd,"o:testmode","yes",3);
     }
     if (att != NULL) {
          /* the file name goes in a quoted header parameter: keep it tame */
          for (i=0 ; m->attname[i] != '\0' && i < sizeof(fname)-1 ; i++) {
               CHAR c=m->attname[i];

               fname[i]=(c == '"' || c == '\\' || (UCHAR)c < 0x20) ? '_' : c;
          }
          fname[i]='\0';
          mime=sbMimeType(m->attname);
          jputs(j,"--");
          jputs(j,bnd);
          jputs(j,"\r\nContent-Disposition: form-data; name=\"attachment\"; "
                "filename=\"");
          jputs(j,fname);
          jputs(j,"\"\r\nContent-Type: ");
          jputs(j,mime);
          jputs(j,"\r\n\r\n");
          jraw(j,att,(size_t)attlen);
          jputs(j,"\r\n");
     }
     jputs(j,"--");
     jputs(j,bnd);
     jputs(j,"--\r\n");
}

static VOID
fpart(                             /* one text field of a form body        */
JBUF *j,
const CHAR *bnd,
const CHAR *name,
const CHAR *val,
size_t n)
{
     jputs(j,"--");
     jputs(j,bnd);
     jputs(j,"\r\nContent-Disposition: form-data; name=\"");
     jputs(j,name);
     jputs(j,"\"\r\n\r\n");
     jraw(j,val,n);
     jputs(j,"\r\n");
}

static VOID
mkboundary(                        /* a boundary found nowhere in the data */
CHAR *bnd,                         /*   receives it (at least 48 bytes)    */
const CHAR *text,
LONG textlen,
const CHAR *att,
LONG attlen)
{
     /* depends only on the data, so a build is repeatable (and testable) */
     ULONG seed=(ULONG)textlen ^ ((ULONG)attlen << 7);

     do {
          seed=seed*1103515245UL+12345UL;
          sprintf(bnd,"----SNBSMTPR%08lX%08lX",(unsigned long)seed,
                  (unsigned long)(seed*2654435761UL));
     } while (contains(text,(size_t)textlen,bnd)
           || (att != NULL && contains(att,(size_t)attlen,bnd)));
}

static BOOL                        /*   TRUE if needle occurs in hay       */
contains(                          /* binary-safe substring search         */
const CHAR *hay,
size_t hlen,
const CHAR *needle)
{
     size_t nlen=strlen(needle),i;

     for (i=0 ; i+nlen <= hlen ; i++) {
          if (hay[i] == needle[0] && memcmp(hay+i,needle,nlen) == 0) {
               return(TRUE);
          }
     }
     return(FALSE);
}

static VOID
jbrevo(                            /* Brevo's JSON fields (caller closes)  */
JBUF *j,
const SBMAIL *m,
const CHAR *text,
LONG textlen,
const CHAR *attname,               /*   name to send the attachment under  */
const CHAR *att,                   /*   attachment (NULL = none)           */
LONG attlen)
{
     static const CHAR notext[]="(This message has no text.)\r\n";
     const CHAR *subj=m->subject[0] != '\0' ? m->subject : "(no subject)";
     CHAR *b64;

     jputs(j,"{\"sender\":{\"email\":");
     jstr(j,m->fromadr,strlen(m->fromadr));
     if (m->fromname[0] != '\0') {
          jputs(j,",\"name\":");
          jstr(j,m->fromname,strlen(m->fromname));
     }
     jputs(j,"},\"to\":[{\"email\":");
     jstr(j,m->to,strlen(m->to));
     jputs(j,"}]");
     if (m->replyto[0] != '\0') {
          jputs(j,",\"replyTo\":{\"email\":");
          jstr(j,m->replyto,strlen(m->replyto));
          jputs(j,"}");
     }
     jputs(j,",\"subject\":");
     jstr(j,subj,strlen(subj));
     jputs(j,",\"textContent\":");
     if (blank(text,textlen)) {
          jstr(j,notext,strlen(notext));  /* Brevo refuses blank text   */
     }
     else {
          jstr(j,text,(size_t)textlen);
     }
     if (att != NULL) {
          if ((b64=(CHAR *)malloc(sbB64Size((size_t)attlen))) == NULL) {
               j->oom=TRUE;
          }
          else {
               sbB64Encode(att,(size_t)attlen,b64);
               jputs(j,",\"attachment\":[{\"name\":");
               jstr(j,attname,strlen(attname));
               jputs(j,",\"content\":\"");
               jraw(j,b64,strlen(b64));
               jputs(j,"\"}]");
               free(b64);
          }
     }
}

static BOOL                        /*   TRUE if nothing would be seen      */
blank(                             /* only spaces, tabs and line breaks?   */
const CHAR *text,
LONG textlen)
{
     LONG i;

     for (i=0 ; i < textlen ; i++) {
          if (text[i] != ' ' && text[i] != '\t' && text[i] != '\r'
           && text[i] != '\n') {
               return(FALSE);
          }
     }
     return(TRUE);
}

static BOOL                        /*   TRUE if safe to put in the URL     */
okdomain(                          /* letters, digits, dots, hyphens only  */
const CHAR *dom)
{
     return(strspn(dom,"abcdefghijklmnopqrstuvwxyz"
                       "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")
            == strlen(dom));
}

static VOID
jstr(                              /* append a quoted, escaped JSON string */
JBUF *j,
const CHAR *s,
size_t n)
{
     size_t i;

     jraw(j,"\"",1);
     for (i=0 ; i < n ; i++) {
          UCHAR c=(UCHAR)s[i];
          CHAR esc[8];

          switch (c) {
          case '"':
               jraw(j,"\\\"",2);
               break;
          case '\\':
               jraw(j,"\\\\",2);
               break;
          case '\r':
               jraw(j,"\\r",2);
               break;
          case '\n':
               jraw(j,"\\n",2);
               break;
          case '\t':
               jraw(j,"\\t",2);
               break;
          default:
               if (c < 0x20) {
                    sprintf(esc,"\\u%04x",c);
                    jraw(j,esc,6);
               }
               else {
                    jraw(j,&s[i],1);    /* UTF-8 bytes pass through as-is */
               }
               break;
          }
     }
     jraw(j,"\"",1);
}

static VOID
jputs(
JBUF *j,
const CHAR *s)
{
     jraw(j,s,strlen(s));
}

static VOID
jraw(                              /* append bytes to the JSON body        */
JBUF *j,
const CHAR *s,
size_t n)
{
     if (j->oom) {
          return;
     }
     if (j->len+n+1 > j->size) {
          size_t want=j->size == 0 ? 16384 : j->size;
          CHAR *bigger;

          while (want < j->len+n+1) {
               want*=2;
          }
          if ((bigger=(CHAR *)realloc(j->p,want)) == NULL) {
               j->oom=TRUE;
               return;
          }
          j->p=bigger;
          j->size=want;
     }
     memcpy(j->p+j->len,s,n);
     j->len+=n;
     j->p[j->len]='\0';
}

static LONG                        /*   value, or -1 if not present        */
jsonnum(                           /* find "name": <number> in a reply     */
const CHAR *json,
const CHAR *name)
{
     CHAR pat[64];
     const CHAR *p;

     _snprintf(pat,sizeof(pat)-1,"\"%s\"",name);
     pat[sizeof(pat)-1]='\0';
     if ((p=strstr(json,pat)) == NULL) {
          return(-1L);
     }
     p+=strlen(pat);
     while (*p == ' ' || *p == ':') {
          p++;
     }
     return(*p >= '0' && *p <= '9' ? atol(p) : -1L);
}

static BOOL                        /*   TRUE if found                      */
jsonstr(                           /* find "name": "<text>" or [..] value  */
const CHAR *json,
const CHAR *name,
CHAR *out,
size_t outsz)
{
     CHAR pat[64];
     const CHAR *p;
     size_t len=0;

     _snprintf(pat,sizeof(pat)-1,"\"%s\"",name);
     pat[sizeof(pat)-1]='\0';
     if ((p=strstr(json,pat)) == NULL) {
          return(FALSE);
     }
     p+=strlen(pat);
     while (*p == ' ' || *p == ':') {
          p++;
     }
     if (*p == '[') {
          /* a list (e.g. "failures"): copy its readable text, unquoted */
          for (p++ ; *p != '\0' && *p != ']' && len < outsz-1 ; p++) {
               if (*p != '"' && *p != '\\') {
                    out[len++]=*p;
               }
          }
     }
     else if (*p == '"') {
          for (p++ ; *p != '\0' && *p != '"' && len < outsz-1 ; p++) {
               if (*p == '\\' && p[1] != '\0') {
                    p++;
               }
               out[len++]=*p;
          }
     }
     else {
          return(FALSE);
     }
     out[len]='\0';
     return(len > 0);
}

static VOID
winhttperr(                        /* record a WinHTTP failure             */
SBRESULT *res,
const CHAR *what)
{
     DWORD code=GetLastError();
     const CHAR *why;

     switch (code) {
     case ERROR_WINHTTP_TIMEOUT:
          why="timed out";
          break;
     case ERROR_WINHTTP_NAME_NOT_RESOLVED:
          why="API host name not found";
          break;
     case ERROR_WINHTTP_CANNOT_CONNECT:
          why="could not connect to the API host";
          break;
     case ERROR_WINHTTP_SECURE_FAILURE:
          why="HTTPS certificate or TLS problem";
          break;
     case ERROR_WINHTTP_CONNECTION_ERROR:
          why="connection was reset";
          break;
     default:
          why="network error";
          break;
     }
     fail(res,SBR_TEMP,"API","%s: %s (%lu)",what,why,(unsigned long)code);
}

static VOID
fail(                              /* record a failure with explanation    */
SBRESULT *res,
INT status,
const CHAR *stage,
const CHAR *fmt,
...)
{
     va_list ap;

     res->status=status;
     sbStrCopy(res->stage,stage,sizeof(res->stage));
     va_start(ap,fmt);
     _vsnprintf(res->text,sizeof(res->text)-1,fmt,ap);
     va_end(ap);
     res->text[sizeof(res->text)-1]='\0';
}

static VOID
logline(                           /* pass one transcript line to the log  */
const SBAPICFG *cfg,
const CHAR *line)
{
     if (cfg->log != NULL) {
          CHAR buf[600];

          _snprintf(buf,sizeof(buf)-1,"* %s",line);
          buf[sizeof(buf)-1]='\0';
          (*cfg->log)(cfg->logctx,buf);
     }
}
