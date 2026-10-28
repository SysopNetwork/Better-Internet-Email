/***************************************************************************
 *                                                                         *
 *   IESPOOL.H                                                             *
 *                                                                         *
 *   Better Internet Email - mail receiver (SNBIEMLR) for The Major BBS v10*
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   The spool folder (SNBIEMLR\ under the BBS directory) between the     *
 *   worker thread, which downloads and decodes mail, and the main thread, *
 *   which imports it into BBS e-mail.  Each downloaded message is a set   *
 *   of files named by an 8-digit hex spool id:                            *
 *                                                                         *
 *     xxxxxxxx.TXT   the text the user reads (CP437, '\n' lines)          *
 *     xxxxxxxx.ATT   the attached file (several are put in one ZIP)       *
 *     xxxxxxxx.HDR   the original Internet header block                   *
 *     xxxxxxxx.RDY   who, from, subject... (key=value text).  Written     *
 *                    LAST, by renaming, so a .RDY file always means the   *
 *                    whole set is there.                                  *
 *                                                                         *
 *   DONE.LST lists the unique IDs of messages already imported, which    *
 *   the next mailbox check deletes from the server.                       *
 *                                                                         *
 *   No BBS SDK calls: used by both threads and by the test programs.      *
 *                                                                         *
 ***************************************************************************/

#ifndef IESPOOL_H
#define IESPOOL_H

#include "IEPOP3.H"                /* first: winsock2 before windows.h */
#include "IEMSG.H"

#ifdef __cplusplus
extern "C" {
#endif

#define IESP_IDSZ       12         /* a spool id ("0001A2B3") + room       */

typedef struct ierdy {             /* one message waiting to be imported   */
     CHAR sid[IESP_IDSZ];          /*   spool id (file names)              */
     CHAR uid[IEPOP3_UIDSZ];       /*   mailbox unique ID                  */
     LONG size;                    /*   size in the mailbox, bytes         */
     BOOL oversize;                /*   too big: only the header was taken */
     CHAR rcpt[IE_MAXRCPT][IE_ADRSZ]; /* who it is for                     */
     INT nrcpt;
     INT rcptsrc;                  /*   IERS_xxx                           */
     CHAR from[IE_ADRSZ];
     CHAR fromname[IE_NAMESZ];
     CHAR replyto[IE_ADRSZ];
     CHAR retpath[IE_ADRSZ];
     CHAR subject[IE_SUBJSZ];
     CHAR date[64];
     CHAR msgid[IE_IDSZ];
     BOOL autogen;                 /*   never answer automatically         */
     BOOL fromhtml;                /*   text was converted from HTML       */
     CHAR attname[16];             /*   DOS name of the .ATT ("" = none)   */
     INT natt;                     /*   attachments in the original        */
     INT dropped;                  /*   attachments that were not kept     */
} IERDY;

VOID
iespoolPath(                       /* full path of one spool file          */
CHAR *dst,                         /*   receives it (MAX_PATH)             */
const CHAR *dir,                   /*   spool folder, ending in '\'        */
const CHAR *sid,                   /*   spool id                           */
const CHAR *ext);                  /*   "TXT", "RDY", ...                  */

BOOL                               /*   TRUE if every file was written     */
iespoolWrite(                      /* store one decoded message            */
const CHAR *dir,                   /*   spool folder, ending in '\'        */
IERDY *r,                          /*   details (sid is filled in here)    */
const IEMAIL *m);                  /*   decoded message (text, files...)   */

BOOL                               /*   TRUE if read                       */
iespoolRead(                       /* load one .RDY file                   */
const CHAR *path,                  /*   full path of the .RDY              */
IERDY *r);

VOID
iespoolDelete(                     /* remove one message's spool files     */
const CHAR *dir,
const CHAR *sid);

INT                                /*   number of IDs read                 */
iespoolLoadIds(                    /* read a list of unique IDs (one/line) */
const CHAR *path,
CHAR (*ids)[IEPOP3_UIDSZ],
INT max);

BOOL                               /*   TRUE if written                    */
iespoolSaveIds(                    /* write a list of unique IDs           */
const CHAR *path,
CHAR (*ids)[IEPOP3_UIDSZ],
INT n);

#ifdef __cplusplus
}
#endif

#endif /* IESPOOL_H */
