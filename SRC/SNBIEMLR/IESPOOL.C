/***************************************************************************
 *                                                                         *
 *   IESPOOL.C                                                             *
 *                                                                         *
 *   Better Internet Email - mail receiver (SNBIEMLR) for The Major BBS v10*
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   Spool folder files shared by the worker and main threads (see         *
 *   IESPOOL.H for the layout).                                            *
 *                                                                         *
 *   No BBS SDK calls are made from this file.                             *
 *                                                                         *
 ***************************************************************************/

#include "IESPOOL.H"
#include "SBUTIL.H"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

#define RDYLINESZ  1024            /* longest line in a .RDY file          */

static BOOL writefile(const CHAR *path, const VOID *data, size_t len);
static BOOL writeatt(const CHAR *path, const IEMAIL *m, CHAR *attname);
static VOID putval(FILE *fp, const CHAR *key, const CHAR *val);
static VOID oneline(CHAR *s);

VOID
iespoolPath(                       /* full path of one spool file          */
CHAR *dst,                         /*   receives it (MAX_PATH)             */
const CHAR *dir,                   /*   spool folder, ending in '\'        */
const CHAR *sid,                   /*   spool id                           */
const CHAR *ext)                   /*   "TXT", "RDY", ...                  */
{
     _snprintf(dst,MAX_PATH-1,"%s%s.%s",dir,sid,ext);
     dst[MAX_PATH-1]='\0';
}

BOOL                               /*   TRUE if every file was written     */
iespoolWrite(                      /* store one decoded message            */
const CHAR *dir,                   /*   spool folder, ending in '\'        */
IERDY *r,                          /*   details (sid is filled in here)    */
const IEMAIL *m)                   /*   decoded message (text, files...)   */
{
     static LONG last=0;
     CHAR path[MAX_PATH],tmp[MAX_PATH];
     LONG id=(LONG)time(NULL) & 0x0FFFFFFFL;
     FILE *fp;
     INT i;

     /* a fresh id: ids grow over time; skip any already on disk */
     if (id <= last) {
          id=last+1;
     }
     for (;;) {
          _snprintf(r->sid,sizeof(r->sid)-1,"%08lX",(unsigned long)id);
          r->sid[sizeof(r->sid)-1]='\0';
          iespoolPath(path,dir,r->sid,"RDY");
          iespoolPath(tmp,dir,r->sid,"TXT");
          if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES
           && GetFileAttributesA(tmp) == INVALID_FILE_ATTRIBUTES) {
               break;
          }
          id++;
     }
     last=id;

     /* the files the .RDY points to come first */
     iespoolPath(path,dir,r->sid,"TXT");
     if (!writefile(path,m->text,m->textlen)) {
          goto fail;
     }
     iespoolPath(path,dir,r->sid,"HDR");
     if (!writefile(path,m->header,strlen(m->header))) {
          goto fail;
     }
     r->attname[0]='\0';
     r->natt=m->natt;
     r->dropped=m->dropped;
     if (m->natt > 0) {
          iespoolPath(path,dir,r->sid,"ATT");
          if (!writeatt(path,m,r->attname)) {
               goto fail;
          }
     }

     /* then the record itself, under a temporary name until complete */
     iespoolPath(tmp,dir,r->sid,"TMP");
     if ((fp=fopen(tmp,"wb")) == NULL) {
          goto fail;
     }
     {
          CHAR num[32];

          putval(fp,"uid",r->uid);
          sprintf(num,"%ld",r->size);
          putval(fp,"size",num);
          putval(fp,"oversize",r->oversize ? "1" : "0");
          sprintf(num,"%d",r->rcptsrc);
          putval(fp,"rcptsrc",num);
          for (i=0 ; i < r->nrcpt ; i++) {
               putval(fp,"rcpt",r->rcpt[i]);
          }
          putval(fp,"from",r->from);
          putval(fp,"fromname",r->fromname);
          putval(fp,"replyto",r->replyto);
          putval(fp,"retpath",r->retpath);
          putval(fp,"subject",r->subject);
          putval(fp,"date",r->date);
          putval(fp,"msgid",r->msgid);
          putval(fp,"autogen",r->autogen ? "1" : "0");
          putval(fp,"fromhtml",r->fromhtml ? "1" : "0");
          putval(fp,"attname",r->attname);
          sprintf(num,"%d",r->natt);
          putval(fp,"natt",num);
          sprintf(num,"%d",r->dropped);
          putval(fp,"dropped",num);
     }
     if (ferror(fp) | fclose(fp)) {
          DeleteFileA(tmp);
          goto fail;
     }
     iespoolPath(path,dir,r->sid,"RDY");
     if (!MoveFileExA(tmp,path,MOVEFILE_REPLACE_EXISTING)) {
          DeleteFileA(tmp);
          goto fail;
     }
     return(TRUE);

fail:
     iespoolDelete(dir,r->sid);
     return(FALSE);
}

BOOL                               /*   TRUE if read                       */
iespoolRead(                       /* load one .RDY file                   */
const CHAR *path,                  /*   full path of the .RDY              */
IERDY *r)
{
     FILE *fp;
     CHAR line[RDYLINESZ];
     const CHAR *base,*dot;

     memset(r,0,sizeof(*r));
     if ((fp=fopen(path,"rb")) == NULL) {
          return(FALSE);
     }
     /* the spool id is the file's name */
     base=strrchr(path,'\\');
     base=(base == NULL) ? path : base+1;
     if ((dot=strchr(base,'.')) != NULL && (size_t)(dot-base) < sizeof(r->sid)) {
          memcpy(r->sid,base,dot-base);
          r->sid[dot-base]='\0';
     }
     while (fgets(line,sizeof(line),fp) != NULL) {
          CHAR *v=strchr(line,'='),*e;

          if (v == NULL) {
               continue;
          }
          *v++='\0';
          if ((e=strpbrk(v,"\r\n")) != NULL) {
               *e='\0';
          }
          if (strcmp(line,"uid") == 0) sbStrCopy(r->uid,v,sizeof(r->uid));
          else if (strcmp(line,"size") == 0) r->size=atol(v);
          else if (strcmp(line,"oversize") == 0) r->oversize=(atoi(v) != 0);
          else if (strcmp(line,"rcptsrc") == 0) r->rcptsrc=atoi(v);
          else if (strcmp(line,"rcpt") == 0) {
               if (r->nrcpt < IE_MAXRCPT) {
                    sbStrCopy(r->rcpt[r->nrcpt++],v,IE_ADRSZ);
               }
          }
          else if (strcmp(line,"from") == 0) sbStrCopy(r->from,v,sizeof(r->from));
          else if (strcmp(line,"fromname") == 0) sbStrCopy(r->fromname,v,sizeof(r->fromname));
          else if (strcmp(line,"replyto") == 0) sbStrCopy(r->replyto,v,sizeof(r->replyto));
          else if (strcmp(line,"retpath") == 0) sbStrCopy(r->retpath,v,sizeof(r->retpath));
          else if (strcmp(line,"subject") == 0) sbStrCopy(r->subject,v,sizeof(r->subject));
          else if (strcmp(line,"date") == 0) sbStrCopy(r->date,v,sizeof(r->date));
          else if (strcmp(line,"msgid") == 0) sbStrCopy(r->msgid,v,sizeof(r->msgid));
          else if (strcmp(line,"autogen") == 0) r->autogen=(atoi(v) != 0);
          else if (strcmp(line,"fromhtml") == 0) r->fromhtml=(atoi(v) != 0);
          else if (strcmp(line,"attname") == 0) sbStrCopy(r->attname,v,sizeof(r->attname));
          else if (strcmp(line,"natt") == 0) r->natt=atoi(v);
          else if (strcmp(line,"dropped") == 0) r->dropped=atoi(v);
     }
     fclose(fp);
     return(r->uid[0] != '\0');
}

VOID
iespoolDelete(                     /* remove one message's spool files     */
const CHAR *dir,
const CHAR *sid)
{
     static const CHAR *exts[]={"RDY","TMP","TXT","HDR","ATT",NULL};
     CHAR path[MAX_PATH];
     INT i;

     /* the .RDY goes first: without it the rest is never looked at */
     for (i=0 ; exts[i] != NULL ; i++) {
          iespoolPath(path,dir,sid,exts[i]);
          DeleteFileA(path);
     }
}

INT                                /*   number of IDs read                 */
iespoolLoadIds(                    /* read a list of unique IDs (one/line) */
const CHAR *path,
CHAR (*ids)[IEPOP3_UIDSZ],
INT max)
{
     FILE *fp;
     CHAR line[IEPOP3_UIDSZ+8];
     INT n=0;

     if ((fp=fopen(path,"rb")) == NULL) {
          return(0);
     }
     while (n < max && fgets(line,sizeof(line),fp) != NULL) {
          CHAR *e=strpbrk(line,"\r\n");
          if (e != NULL) {
               *e='\0';
          }
          if (line[0] != '\0') {
               sbStrCopy(ids[n++],line,IEPOP3_UIDSZ);
          }
     }
     fclose(fp);
     return(n);
}

BOOL                               /*   TRUE if written                    */
iespoolSaveIds(                    /* write a list of unique IDs           */
const CHAR *path,
CHAR (*ids)[IEPOP3_UIDSZ],
INT n)
{
     CHAR tmp[MAX_PATH];
     FILE *fp;
     INT i;

     /* write a new copy, then swap it in, so a crash never leaves half */
     _snprintf(tmp,sizeof(tmp)-1,"%s.TMP",path);
     tmp[sizeof(tmp)-1]='\0';
     if ((fp=fopen(tmp,"wb")) == NULL) {
          return(FALSE);
     }
     for (i=0 ; i < n ; i++) {
          fprintf(fp,"%s\r\n",ids[i]);
     }
     if (ferror(fp) | fclose(fp)) {
          DeleteFileA(tmp);
          return(FALSE);
     }
     if (!MoveFileExA(tmp,path,MOVEFILE_REPLACE_EXISTING)) {
          DeleteFileA(tmp);
          return(FALSE);
     }
     return(TRUE);
}

static BOOL
writefile(
const CHAR *path,
const VOID *data,
size_t len)
{
     FILE *fp;
     BOOL ok;

     if ((fp=fopen(path,"wb")) == NULL) {
          return(FALSE);
     }
     ok=(len == 0 || fwrite(data,1,len,fp) == len);
     ok=(fclose(fp) == 0) && ok;
     return(ok);
}

/*
 * A BBS message carries one attached file.  One attachment is stored as
 * it is; several go into one ZIP, under their own names (made unique).
 */
static BOOL
writeatt(
const CHAR *path,
const IEMAIL *m,
CHAR *attname)                     /*   receives the DOS name (16 bytes)   */
{
     const CHAR *names[IE_MAXATT];
     const VOID *datas[IE_MAXATT];
     size_t lens[IE_MAXATT],zlen;
     CHAR inzip[IE_MAXATT][IE_FNAMESZ+8];
     CHAR *zip;
     BOOL ok;
     INT i,j;

     if (m->natt == 1) {
          ietextSafeName(m->att[0].name,m->att[0].type,1,attname);
          return(writefile(path,m->att[0].data,m->att[0].len));
     }
     for (i=0 ; i < m->natt ; i++) {
          CHAR *p;
          const CHAR *q,*base=m->att[i].name;

          /* the name without any folder part; a usable name if none */
          for (q=m->att[i].name ; *q != '\0' ; q++) {
               if (*q == '/' || *q == '\\' || *q == ':') {
                    base=q+1;
               }
          }
          if (*base == '\0') {
               ietextSafeName("",m->att[i].type,i+1,inzip[i]);
          }
          else {
               sbStrCopy(inzip[i],base,IE_FNAMESZ);
               for (p=inzip[i] ; *p != '\0' ; p++) {
                    if ((UCHAR)*p < 0x20) {
                         *p='_';
                    }
               }
          }
          /* two files with one name: number the later ones */
          for (j=0 ; j < i ; j++) {
               if (_stricmp(inzip[j],inzip[i]) == 0) {
                    CHAR tmp[IE_FNAMESZ+8];
                    _snprintf(tmp,sizeof(tmp)-1,"%d-%s",i+1,inzip[i]);
                    tmp[sizeof(tmp)-1]='\0';
                    sbStrCopy(inzip[i],tmp,sizeof(inzip[i]));
                    j=-1;          /* check the new name against all again */
               }
          }
          names[i]=inzip[i];
          datas[i]=m->att[i].data;
          lens[i]=m->att[i].len;
     }
     if ((zip=sbZipStoreMany(m->natt,names,datas,lens,time(NULL),&zlen)) == NULL) {
          return(FALSE);
     }
     ok=writefile(path,zip,zlen);
     free(zip);
     sbStrCopy(attname,"ATTACHED.ZIP",16);
     return(ok);
}

static VOID
putval(
FILE *fp,
const CHAR *key,
const CHAR *val)
{
     CHAR buf[RDYLINESZ];

     sbStrCopy(buf,val,sizeof(buf));
     oneline(buf);
     fprintf(fp,"%s=%s\r\n",key,buf);
}

static VOID
oneline(                           /* a value must stay on its own line    */
CHAR *s)
{
     for ( ; *s != '\0' ; s++) {
          if (*s == '\r' || *s == '\n') {
               *s=' ';
          }
     }
}
