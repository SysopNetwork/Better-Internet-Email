/***************************************************************************
 *                                                                         *
 *   SNBSMTPR.H                                                            *
 *                                                                         *
 *   Better SMTP Relay (SNBSMTPR) for The Major BBS v10                    *
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   Message numbers for SNBSMTPR.MSG.                                     *
 *                                                                         *
 *   Code finds a message by its position in the .MSG file.  The file     *
 *   starts with its only LEVEL6 marker, which takes no number, so the     *
 *   first message is 1.  New messages must be APPENDED at the end of the  *
 *   .MSG: inserting one renumbers every message after it.                 *
 *                                                                         *
 ***************************************************************************/

#ifndef SNBSMTPR_H
#define SNBSMTPR_H

#define SYSONLY      1             /* "this area is for the Sysop only"    */
#define MAINHDR      2             /* settings screen header               */
#define SETROW       3             /* one settings row                     */
#define MAINFTR      4             /* settings screen commands and prompt  */
#define ASKVAL       5             /* prompt for a new value               */
#define SAVED        6             /* setting saved                        */
#define BADVAL       7             /* value rejected                       */
#define TESTASK      8             /* ask for a test message address       */
#define TESTOK       9             /* test message queued                  */
#define TESTBAD     10             /* test message could not be queued     */
#define QHDR        11             /* queue list header                    */
#define QROW        12             /* one queued message                   */
#define QEMPTY      13             /* queue is empty                       */
#define RETRYOK     14             /* retry-now confirmation               */
#define BADSEL      15             /* unknown menu choice                  */
#define LEAVE       16             /* leaving the module                   */
#define BOUNCE      17             /* body of a returned-mail notice       */
#define TESTMSG     18             /* body of a test message               */
#define QMORE       19             /* "...and more" after the queue list   */
#define PROMPT      20             /* settings menu prompt                 */
#define CHOICES     21             /* a list setting: its current value    */
#define CHOICEP     22             /* a list setting: the prompt           */
#define HELPMENU    23             /* quick-start help (H at the menu)     */
                                   /* help for each setting (? at its      */
                                   /* prompt), in settings order:          */
#define HENABLE     24             /*    1 Relay delivery enabled          */
#define HMETHOD     25             /*    2 Delivery method                 */
#define HHOST       26             /*    3 SMTP relay host                 */
#define HPORT       27             /*    4 SMTP relay port                 */
#define HSEC        28             /*    5 SMTP security                   */
#define HVERIFY     29             /*    6 Verify TLS certificate          */
#define HUSER       30             /*    7 SMTP user name                  */
#define HPASS       31             /*    8 SMTP password                   */
#define HAPIHOST    32             /*    9 API host                        */
#define HAPIKEY     33             /*   10 API key                         */
#define HMGDOM      34             /*   11 Mailgun domain                  */
#define HFROM       35             /*   12 From address                    */
#define HFNAME      36             /*   13 From name                       */
#define HREPLY      37             /*   14 Reply-To address                */
#define HEHLO       38             /*   15 EHLO name                       */
#define HRETRY      39             /*   16 Retry interval                  */
#define HGIVEUP     40             /*   17 Give up after                   */
#define HTMOUT      41             /*   18 Timeout                         */
#define HAUDOK      42             /*   19 Audit successful sends          */
#define HAUDBAD     43             /*   20 Audit delivery failures         */
#define HTRANS      44             /*   21 Transcript log file             */
#define HHOLD       45             /*   22 Hold mail when relay off        */
#define CHROW       46             /* one choice in a setting's list       */

#endif /* SNBSMTPR_H */
