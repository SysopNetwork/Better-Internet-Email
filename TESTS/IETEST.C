/***************************************************************************
 *                                                                         *
 *   IETEST.C                                                              *
 *                                                                         *
 *   Better Internet Email - mail receiver (SNBIEMLR) for The Major BBS v10*
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   Tests for the receiver's message decoding (who a message is for,      *
 *   MIME, character sets, HTML, attachments).  No BBS and no network.     *
 *   Build and run with TESTS\RUNIETESTS.CMD.  Exit code 0 = all passed.   *
 *                                                                         *
 *   Every test message here is made up; real mail is never committed.     *
 *                                                                         *
 ***************************************************************************/

#include "IESPOOL.H"               /* first: winsock2 before windows.h */
#include "IEMSG.H"
#include "SBUTIL.H"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static INT failures=0;
static INT checks=0;

#define CHECK(cond,what) do { checks++; if (!(cond)) { failures++;          \
     printf("FAIL: %s (line %d)\n",what,__LINE__); } } while (0)

/*
 * Parse a test message written with '\n' line ends, sent as real mail
 * is (CRLF).  wrap 79 like the module.
 */
static BOOL
parse(
const CHAR *lf,
IEMAIL *m)
{
     size_t n=strlen(lf),i,o=0;
     CHAR *crlf=(CHAR *)malloc(n*2+1);
     BOOL ok;

     for (i=0 ; i < n ; i++) {
          if (lf[i] == '\n') {
               crlf[o++]='\r';
          }
          crlf[o++]=lf[i];
     }
     crlf[o]='\0';
     ok=iemailParse(crlf,o,79,m);
     free(crlf);
     return(ok);
}

static BOOL
hasrcpt(
const IEMAIL *m,
const CHAR *addr)
{
     INT i;

     for (i=0 ; i < m->nrcpt ; i++) {
          if (strcmp(m->rcpt[i],addr) == 0) {
               return(TRUE);
          }
     }
     return(FALSE);
}

/*
 * The invariant routing exists for: a message the mail host filed once
 * per recipient goes to exactly the one recipient its own copy names,
 * never to everyone on To:.  (The host's two copies of one message to
 * ann and bob both list both on To:.)
 */
static VOID
testrouting(VOID)
{
     IEMAIL m;
     static const CHAR *copies[2]={
          "Received: from mail.example.org by mx.host.test with ESMTPS id 1\n"
          "\tfor <Ann@BBS.Test>; Mon, 19 Oct 2026 19:59:30 +0000\n"
          "Received: by mail.example.org for <ann@bbs.test>; Mon, 1 Jan 2026\n"
          "To: ann@bbs.test, bob@bbs.test\n"
          "Subject: hi both\n\nbody\n",
          "Received: from mail.example.org by mx.host.test with ESMTPS id 2\n"
          "\tfor <bob@bbs.test>; Mon, 19 Oct 2026 19:59:30 +0000\n"
          "Received: by mail.example.org for <ann@bbs.test>; Mon, 1 Jan 2026\n"
          "To: ann@bbs.test, bob@bbs.test\n"
          "Subject: hi both\n\nbody\n"
     };
     static const CHAR *want[2]={"ann@bbs.test","bob@bbs.test"};
     INT i;

     for (i=0 ; i < 2 ; i++) {
          CHECK(parse(copies[i],&m),"parse copy");
          CHECK(m.rcptsrc == IERS_RECEIVED,"copy routed by Received: for");
          CHECK(m.nrcpt == 1,"each copy has exactly one recipient");
          CHECK(hasrcpt(&m,want[i]),"copy goes to the recipient it names "
                                    "(lower-cased)");
          iemailFree(&m);
     }

     /* "for" inside a comment is not a for-clause */
     CHECK(parse("Received: from x (claims to be for <evil@bbs.test>) by mx;"
                 " Mon, 1 Jan 2026\nTo: Carol <carol@bbs.test>\n\nx\n",&m),
           "parse comment case");
     CHECK(m.rcptsrc == IERS_HEADERS && m.nrcpt == 1
        && hasrcpt(&m,"carol@bbs.test"),"comment 'for' ignored, To: used");
     iemailFree(&m);

     /* only the top (mail host's) Received: counts; lower ones are the */
     /* sender's own and can say anything                               */
     CHECK(parse("Received: by mx.host.test; Mon, 1 Jan 2026\n"
                 "Received: by sender.example for <sysop@bbs.test>; Mon\n"
                 "To: dave@bbs.test\n\nx\n",&m),"parse lower received");
     CHECK(m.rcptsrc == IERS_HEADERS && hasrcpt(&m,"dave@bbs.test")
        && !hasrcpt(&m,"sysop@bbs.test"),"lower Received: for is ignored");
     iemailFree(&m);

     /* envelope header next */
     CHECK(parse("Received: by mx.host.test; Mon, 1 Jan 2026\n"
                 "X-Original-To: erin@bbs.test\nTo: list@lists.example\n\nx\n",
                 &m),"parse envelope");
     CHECK(m.rcptsrc == IERS_ENVELOPE && m.nrcpt == 1
        && hasrcpt(&m,"erin@bbs.test"),"X-Original-To used before To:");
     iemailFree(&m);

     /* fallback: To and Cc, each address once, odd syntax handled */
     CHECK(parse("To: \"Smith, Fred\" <fred@bbs.test>, gina@bbs.test (Gina),\n"
                 " undisclosed-recipients:;\nCc: FRED@bbs.test, <hal@bbs.test>\n"
                 "To: ivy@bbs.test\n\nx\n",&m),"parse fallback");
     CHECK(m.rcptsrc == IERS_HEADERS,"fallback source");
     CHECK(m.nrcpt == 4,"four distinct recipients (duplicate dropped)");
     CHECK(hasrcpt(&m,"fred@bbs.test") && hasrcpt(&m,"gina@bbs.test")
        && hasrcpt(&m,"hal@bbs.test") && hasrcpt(&m,"ivy@bbs.test"),
           "quoted comma, comment, group, second To: header");
     iemailFree(&m);

     CHECK(parse("Subject: nobody\n\nx\n",&m) && m.nrcpt == 0
        && m.rcptsrc == IERS_NONE,"no recipient at all");
     iemailFree(&m);
}

static VOID
testheaders(VOID)
{
     IEMAIL m;

     CHECK(parse("From: =?UTF-8?Q?Ren=C3=A9e_O'Brien?= <renee@example.org>\n"
                 "Subject: =?UTF-8?B?Q2Fmw6k=?= =?UTF-8?Q?_menu?=\n"
                 "  for today\n"
                 "Reply-To: replies@example.org\n"
                 "Message-ID: <abc.123@example.org>\n"
                 "Return-Path: <bounce@example.org>\n\nx\n",&m),"parse headers");
     /* CP437: e-acute is 0x82 */
     CHECK(strcmp(m.fromname,"Ren\x82" "e O'Brien") == 0,"encoded display name");
     CHECK(strcmp(m.from,"renee@example.org") == 0,"from address");
     CHECK(strcmp(m.subject,"Caf\x82 menu for today") == 0,
           "encoded words joined, folded line unfolded");
     CHECK(strcmp(m.replyto,"replies@example.org") == 0,"reply-to");
     CHECK(strcmp(m.msgid,"abc.123@example.org") == 0,"message-id without <>");
     CHECK(strcmp(m.retpath,"bounce@example.org") == 0,"return-path");
     CHECK(!m.autogen,"ordinary mail is not automatic");
     iemailFree(&m);

     /* raw UTF-8 in a header (no encoded words) */
     CHECK(parse("Subject: na\xC3\xAFve\n\nx\n",&m)
        && strcmp(m.subject,"na\x8Bve") == 0,"raw UTF-8 subject");
     iemailFree(&m);
}

/*
 * Mail that must never get an automatic reply (bounces, auto-replies,
 * lists): the "reply to sender" setting relies on this.
 */
static VOID
testautogen(VOID)
{
     static const struct { const CHAR *hdr; BOOL want; } t[]={
          {"Auto-Submitted: auto-replied\n",TRUE},
          {"Auto-Submitted: no\n",FALSE},
          {"Precedence: bulk\n",TRUE},
          {"List-Id: <news.example.org>\n",TRUE},
          {"List-Unsubscribe: <mailto:u@example.org>\n",TRUE},
          {"Return-Path: <>\n",TRUE},
          {"From: MAILER-DAEMON@mx.example.org\n",TRUE},
          {"From: someone@example.org\n",FALSE}
     };
     IEMAIL m;
     CHAR msg[256],what[128];
     INT i;

     for (i=0 ; i < (INT)(sizeof(t)/sizeof(t[0])) ; i++) {
          sprintf(msg,"%sTo: a@bbs.test\n\nx\n",t[i].hdr);
          CHECK(parse(msg,&m),"parse autogen");
          sprintf(what,"automatic=%d for %.60s",t[i].want,t[i].hdr);
          CHECK(m.autogen == t[i].want,what);
          iemailFree(&m);
     }
}

static VOID
testmime(VOID)
{
     IEMAIL m;

     /* plain text preferred over HTML */
     CHECK(parse("Content-Type: multipart/alternative; boundary=\"b1\"\n\n"
                 "preamble\n--b1\nContent-Type: text/plain; charset=utf-8\n\n"
                 "Plain version\n--b1\nContent-Type: text/html\n\n"
                 "<p>HTML version</p>\n--b1--\nepilogue\n",&m),"parse alt");
     CHECK(strcmp(m.text,"Plain version") == 0,"plain part chosen");
     CHECK(!m.fromhtml && m.natt == 0,"html alternative not used or attached");
     iemailFree(&m);

     /* HTML only: tags, entities, links, style dropped */
     CHECK(parse("Content-Type: text/html; charset=windows-1252\n"
                 "Content-Transfer-Encoding: quoted-printable\n\n"
                 "<html><head><style>p{color:red}</style></head><body>\n"
                 "<p>Hello &amp; welcome,=20<b>friend</b>!</p>\n"
                 "<p>See <a href=3D\"https://example.org/x\">our site</a> or =\n"
                 "<a href=3D\"https://example.org/\">https://example.org/</a>.<b=\n"
                 "r>Bye&nbsp;now &#8212; &mdash;</p><script>alert(1)</script>"
                 "</body></html>\n",&m),"parse html");
     CHECK(m.fromhtml,"html flagged");
     CHECK(strcmp(m.text,"Hello & welcome, friend!\n\n"
                         "See our site <https://example.org/x> or "
                         "https://example.org/.\nBye now - -") == 0,
           "html to text");
     iemailFree(&m);

     /* attachment, base64, filename from Content-Disposition */
     CHECK(parse("Content-Type: multipart/mixed; boundary=XyZ\n\n"
                 "--XyZ\nContent-Type: text/plain\n\nSee attached.\n"
                 "--XyZ\nContent-Type: application/octet-stream; name=\"wrong.bin\"\n"
                 "Content-Disposition: attachment; filename=\"Report 2026.pdf\"\n"
                 "Content-Transfer-Encoding: base64\n\n"
                 "SGVsbG8s\nIFdvcmxkIQ==\n--XyZ--\n",&m),"parse attachment");
     CHECK(strcmp(m.text,"See attached.") == 0,"text beside attachment");
     CHECK(m.natt == 1,"one attachment");
     CHECK(m.natt == 1 && strcmp(m.att[0].name,"Report 2026.pdf") == 0,
           "filename= preferred over name=");
     CHECK(m.natt == 1 && m.att[0].len == 13
        && memcmp(m.att[0].data,"Hello, World!",13) == 0,
           "base64 across lines decoded");
     iemailFree(&m);

     /* RFC 2231 file names, single and in pieces */
     CHECK(parse("Content-Type: multipart/mixed; boundary=b\n\n--b\n"
                 "Content-Type: text/plain\n"
                 "Content-Disposition: attachment; filename*=utf-8''na%C3%AFve.txt\n\n"
                 "x\n--b\nContent-Type: image/png\n"
                 "Content-Disposition: attachment;\n filename*0=\"part\";"
                 " filename*1=\"two.png\"\n\nPNG\n--b--\n",&m),"parse 2231");
     CHECK(m.natt == 2 && strcmp(m.att[0].name,"na\x8Bve.txt") == 0,
           "filename*= with charset");
     CHECK(m.natt == 2 && strcmp(m.att[1].name,"parttwo.png") == 0,
           "filename*0/*1 continuation");
     CHECK(m.textlen == 0,"text attachment is not shown as message text");
     iemailFree(&m);

     /* HTML with an embedded logo: the logo is not an attachment */
     CHECK(parse("Content-Type: multipart/alternative; boundary=o\n\n--o\n"
                 "Content-Type: multipart/related; boundary=r\n\n--r\n"
                 "Content-Type: text/html\n\n<p>Logo below</p>\n--r\n"
                 "Content-Type: image/png\nContent-ID: <logo>\n"
                 "Content-Disposition: inline; filename=logo.png\n\nPNG\n"
                 "--r\nContent-Type: application/pdf\n"
                 "Content-Disposition: attachment; filename=real.pdf\n\nPDF\n"
                 "--r--\n--o--\n",&m),"parse related");
     CHECK(strcmp(m.text,"Logo below") == 0,"html inside related inside alt");
     CHECK(m.natt == 1 && strcmp(m.att[0].name,"real.pdf") == 0,
           "inline logo skipped, real attachment kept");
     iemailFree(&m);

     /* signed message: signature skipped */
     CHECK(parse("Content-Type: multipart/signed; boundary=s; protocol=x\n\n"
                 "--s\nContent-Type: text/plain\n\nSigned text\n--s\n"
                 "Content-Type: application/pgp-signature\n\nSIG\n--s--\n",&m),
           "parse signed");
     CHECK(strcmp(m.text,"Signed text") == 0 && m.natt == 0,
           "signature is neither text nor attachment");
     iemailFree(&m);

     /* a boundary that is a prefix of a longer line is not a boundary */
     CHECK(parse("Content-Type: multipart/mixed; boundary=abc\n\n--abc\n"
                 "Content-Type: text/plain\n\none\n--abcdef\ntwo\n--abc--\n",&m),
           "parse boundary prefix");
     CHECK(strcmp(m.text,"one\n--abcdef\ntwo") == 0,"--abcdef is text");
     iemailFree(&m);

     /* no closing boundary: last part runs to the end */
     CHECK(parse("Content-Type: multipart/mixed; boundary=q\n\n--q\n"
                 "Content-Type: text/plain\n\ncut off\n",&m)
        && strcmp(m.text,"cut off") == 0,"missing closing boundary");
     iemailFree(&m);

     /* not MIME at all */
     CHECK(parse("Subject: old style\n\nJust text.\n",&m)
        && strcmp(m.text,"Just text.") == 0,"plain RFC 822 message");
     iemailFree(&m);

     /* a forwarded message is kept as a file */
     CHECK(parse("Content-Type: multipart/mixed; boundary=f\n\n--f\n"
                 "Content-Type: text/plain\n\nFYI\n--f\n"
                 "Content-Type: message/rfc822\n\nSubject: inner\n\ninner\n--f--\n",
                 &m),"parse forwarded");
     CHECK(m.natt == 1 && strcmp(m.att[0].type,"message/rfc822") == 0,
           "forwarded message attached");
     iemailFree(&m);
}

static VOID
testtext(VOID)
{
     IEMAIL m;
     CHAR buf[64],in[64];
     size_t n;

     /* no terminal control codes can get through */
     CHECK(parse("Content-Type: text/plain\n\nBefore\x1B[2J\x1B[31mred\x07 after\n",
                 &m),"parse escapes");
     CHECK(strchr(m.text,0x1B) == NULL && strchr(m.text,0x07) == NULL,
           "ESC and BEL removed");
     CHECK(strcmp(m.text,"Before[2J[31mred after") == 0,"rest of text kept");
     iemailFree(&m);

     /* typographic characters and accents */
     CHECK(parse("Content-Type: text/plain; charset=utf-8\n\n"
                 "\xE2\x80\x9CQuoted\xE2\x80\x9D \xE2\x80\x93 caf\xC3\xA9\xE2\x80\xA6 "
                 "\xF0\x9F\x98\x80\n",&m),"parse typography");
     CHECK(strcmp(m.text,"\"Quoted\" - caf\x82... ?") == 0,
           "quotes, dash, accent, ellipsis, emoji");
     iemailFree(&m);

     /* mislabelled as us-ascii but really UTF-8 */
     CHECK(parse("Content-Type: text/plain; charset=us-ascii\n\nCaf\xC3\xA9\n",&m)
        && strcmp(m.text,"Caf\x82") == 0,"us-ascii label with UTF-8 bytes");
     iemailFree(&m);

     /* Latin-1 */
     CHECK(parse("Content-Type: text/plain; charset=iso-8859-1\n\nCaf\xE9\n",&m)
        && strcmp(m.text,"Caf\x82") == 0,"iso-8859-1");
     iemailFree(&m);

     /* quoted-printable */
     sbStrCopy(in,"a=3Db=\r\nc=XYd=",sizeof(in));
     n=ietextQPDecode(in,strlen(in));
     in[n]='\0';
     CHECK(strcmp(in,"a=bc=XYd=") == 0,"QP: =3D, soft break, bad escapes kept");

     /* wrapping: words wrap at 79; a long link is never cut or stranded */
     CHECK(parse("\nword word word word word word word word word word word word "
                 "word word word word word\n"
                 "( https://example.org/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
                 "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa )\n",&m),"parse wrap");
     CHECK(strcmp(m.text,"word word word word word word word word word word word "
                         "word word word word word\nword\n"
                         "( https://example.org/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
                         "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa )") == 0,
           "wrapped at 79 at a space; long link kept whole with its ( and )");
     iemailFree(&m);

     /* DOS-safe attachment names */
     ietextSafeName("../../evil.exe","application/octet-stream",1,buf);
     CHECK(strcmp(buf,"EVIL.EXE") == 0,"path removed");
     ietextSafeName("","image/png",2,buf);
     CHECK(strcmp(buf,"ATTACH2.PNG") == 0,"no name: numbered, ext from type");
     ietextSafeName("My long file name.jpeg","image/jpeg",1,buf);
     CHECK(strcmp(buf,"MYLONGFI.JPE") == 0,"8.3 cut");
     ietextSafeName("\x8B\x82.txt","text/plain",3,buf);
     CHECK(strcmp(buf,"ATTACH3.TXT") == 0,"no usable letters: numbered");
     ietextSafeName("README","text/plain",1,buf);
     CHECK(strcmp(buf,"README.TXT") == 0,"no extension: from type");
}

/* little-endian helpers for reading a ZIP back */
static ULONG rd16(const UCHAR *p) { return((ULONG)p[0] | ((ULONG)p[1] << 8)); }
static ULONG rd32(const UCHAR *p) { return(rd16(p) | (rd16(p+2) << 16)); }

/*
 * The spool hand-off between worker and main thread: what is written is
 * what is read back, several attachments become one valid ZIP, and the
 * ID list survives a round trip.
 */
static VOID
testspool(VOID)
{
     CHAR dir[MAX_PATH],path[MAX_PATH];
     IEMAIL m;
     IERDY w,r;
     FILE *fp;
     UCHAR zip[4096];
     size_t zlen;
     CHAR ids[3][IEPOP3_UIDSZ]={"0001aaaa","0002bbbb","0003cccc"};
     CHAR back[5][IEPOP3_UIDSZ];

     GetTempPathA(sizeof(dir),dir);
     sbStrCat(dir,"IETEST.SPL\\",sizeof(dir));
     CreateDirectoryA(dir,NULL);

     CHECK(parse("Received: by mx\n\tfor <ann@bbs.test>; Mon, 1 Jan 2026\n"
                 "From: \"Ann\" <ann@example.org>\nSubject: files\n"
                 "Content-Type: multipart/mixed; boundary=b\n\n"
                 "--b\nContent-Type: text/plain\n\nTwo files.\n"
                 "--b\nContent-Type: text/plain\n"
                 "Content-Disposition: attachment; filename=a.txt\n\nAAA\n"
                 "--b\nContent-Type: text/plain\n"
                 "Content-Disposition: attachment; filename=a.txt\n\nBBBB\n"
                 "--b--\n",&m),"parse spool message");
     memset(&w,0,sizeof(w));
     sbStrCopy(w.uid,"uid-123",sizeof(w.uid));
     w.size=999;
     w.nrcpt=m.nrcpt;
     sbStrCopy(w.rcpt[0],m.rcpt[0],IE_ADRSZ);
     w.rcptsrc=m.rcptsrc;
     sbStrCopy(w.from,m.from,sizeof(w.from));
     sbStrCopy(w.subject,"line\nbreak",sizeof(w.subject));
     CHECK(iespoolWrite(dir,&w,&m),"spool written");
     iespoolPath(path,dir,w.sid,"RDY");
     CHECK(iespoolRead(path,&r),"spool read back");
     CHECK(strcmp(r.uid,"uid-123") == 0 && r.size == 999 && r.nrcpt == 1
        && strcmp(r.rcpt[0],"ann@bbs.test") == 0 && strcmp(r.sid,w.sid) == 0,
           "fields survive the round trip");
     CHECK(strcmp(r.subject,"line break") == 0,"a value cannot break its line");
     CHECK(strcmp(r.attname,"ATTACHED.ZIP") == 0 && r.natt == 2,
           "two attachments become one ZIP");

     /* the ZIP: two entries, names made unique, contents and CRCs right */
     iespoolPath(path,dir,w.sid,"ATT");
     zlen=0;
     if ((fp=fopen(path,"rb")) != NULL) {
          zlen=fread(zip,1,sizeof(zip),fp);
          fclose(fp);
     }
     CHECK(zlen > 22 && rd32(zip) == 0x04034B50UL,"ZIP starts with a file");
     if (zlen > 22) {
          const UCHAR *end=zip+zlen-22,*cd;
          CHECK(rd32(end) == 0x06054B50UL && rd16(end+10) == 2,
                "end record lists two files");
          cd=zip+rd32(end+16);
          CHECK(rd32(cd) == 0x02014B50UL && rd16(cd+28) == 5
             && memcmp(cd+46,"a.txt",5) == 0,"first name kept");
          cd+=46+rd16(cd+28);
          CHECK(rd32(cd) == 0x02014B50UL && rd16(cd+28) == 7
             && memcmp(cd+46,"2-a.txt",7) == 0,"duplicate name numbered");
          CHECK(rd32(cd+16) == sbCrc32("BBBB",4) && rd32(cd+24) == 4,
                "second file's CRC and size");
          CHECK(memcmp(zip+30+5,"AAA",3) == 0,"first file's data stored as is");
     }
     iespoolDelete(dir,w.sid);
     iespoolPath(path,dir,w.sid,"RDY");
     CHECK(GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES,"spool deleted");
     iemailFree(&m);

     /* DONE.LST-style ID list */
     sbStrCopy(path,dir,sizeof(path));
     sbStrCat(path,"IDS.LST",sizeof(path));
     CHECK(iespoolSaveIds(path,ids,3),"ids saved");
     CHECK(iespoolLoadIds(path,back,5) == 3 && strcmp(back[2],"0003cccc") == 0,
           "ids read back");
     CHECK(iespoolLoadIds(path,back,2) == 2,"never more than asked for");
     DeleteFileA(path);
     RemoveDirectoryA(dir);
}

int
main(VOID)
{
     testrouting();
     testheaders();
     testautogen();
     testmime();
     testtext();
     testspool();
     printf("%d checks, %d failed\n",checks,failures);
     return(failures == 0 ? 0 : 1);
}
