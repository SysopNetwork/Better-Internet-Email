/***************************************************************************
 *                                                                         *
 *   SNBIEMLR.H                                                            *
 *                                                                         *
 *   Better Internet Email - mail receiver (SNBIEMLR) for The Major BBS v10*
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   Message numbers for SNBIEMLR.MSG.                                     *
 *                                                                         *
 *   Code finds a message by its position in the .MSG file.  The file     *
 *   starts with its only LEVEL6 marker, which takes no number, so the     *
 *   first message is 1.  New messages must be APPENDED at the end of the  *
 *   .MSG: inserting one renumbers every message after it.                 *
 *                                                                         *
 ***************************************************************************/

#ifndef SNBIEMLR_H
#define SNBIEMLR_H

#define SYSONLY      1             /* "this area is for the Sysop only"    */
#define MAINHDR      2             /* settings screen header               */
#define SETROW       3             /* one settings row                     */
#define MAINFTR      4             /* settings screen commands             */
#define ASKVAL       5             /* prompt for a new value               */
#define SAVED        6             /* setting saved                        */
#define BADVAL       7             /* value rejected                       */
#define CHECKOK      8             /* "mailbox will be checked now"        */
#define CHECKBAD     9             /* mailbox cannot be checked now        */
#define BADSEL      10             /* unknown menu choice                  */
#define LEAVE       11             /* leaving the module                   */
#define PROMPT      12             /* settings menu prompt                 */
#define CHOICES     13             /* a list setting: its current value    */
#define CHOICEP     14             /* a list setting: the prompt           */
#define CHROW       15             /* one choice in a setting's list       */
#define HELPMENU    16             /* quick-start help (H at the menu)     */
                                   /* help for each setting (? at its      */
                                   /* prompt), in settings order:          */
#define HENABLE     17             /*    1 Receiving enabled               */
#define HHOST       18             /*    2 POP3 server                     */
#define HPORT       19             /*    3 POP3 port                       */
#define HSEC        20             /*    4 Security                        */
#define HVERIFY     21             /*    5 Verify TLS certificate          */
#define HUSER       22             /*    6 Mailbox user name               */
#define HPASS       23             /*    7 Mailbox password                */
#define HPOLL       24             /*    8 Check every (minutes)           */
#define HUNMATCH    25             /*    9 Mail for unknown users          */
#define HANYDOM     26             /*   10 Match user names only           */
#define HMAXKB      27             /*   11 Largest message (KB)            */
#define HMAXPER     28             /*   12 Messages per check              */
#define HSNDHDR     29             /*   13 Sender lines at top             */
#define HSAVHDR     30             /*   14 Keep Internet headers           */
#define HRCVKEY     31             /*   15 Key needed to receive           */
#define HWRAP       32             /*   16 Wrap column                     */
#define HTMOUT      33             /*   17 Timeout                         */
#define HAUDOK      34             /*   18 Audit received mail             */
#define HAUDNM      35             /*   19 Audit mail for unknown users    */
#define HAUDERR     36             /*   20 Audit mailbox errors            */
#define HTRANS      37             /*   21 Transcript log file             */
                                   /* text placed in BBS mail (no ANSI):   */
#define SNDLINES    38             /*   sender lines above the text        */
#define ATTLINE     39             /*   "attached file" line               */
#define PARTLINE    40             /*   "part N of M" line                 */
#define OVERSZ      41             /*   too-large message notice           */
#define NOMATCH     42             /*   Sysop notice: mail for unknown user*/
#define SNDRNOTE    43             /*   notice to the sender of such mail  */
#define NEWMAIL     44             /* "new Internet mail" for online users */

#endif /* SNBIEMLR_H */
