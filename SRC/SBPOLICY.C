/***************************************************************************
 *                                                                         *
 *   SBPOLICY.C                                                            *
 *                                                                         *
 *   Better SMTP Relay (SNBSMTPR) for The Major BBS v10                    *
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   Who sends each outgoing message.                                      *
 *                                                                         *
 *   "Hold mail when relay off" = NO (the default): whenever this module  *
 *   cannot take a message, GALSMTP sends it directly, as it did before   *
 *   the module was installed.                                             *
 *                                                                         *
 *   "Hold mail when relay off" = YES: GALSMTP never sends Internet mail  *
 *   directly.  While the relay is off or incomplete, mail waits in our   *
 *   queue.  If a message cannot be queued, or the relay could never      *
 *   deliver it, the sender gets an error instead of a direct send.       *
 *                                                                         *
 *   Either way, mail to the BBS's own domain always goes to GALSMTP: that *
 *   is local delivery, not Internet mail.                                 *
 *                                                                         *
 *   Reply-To ("Reply-To address" setting):                               *
 *     blank   automatic: the sender's own address when mail goes out from *
 *             a fixed From address (so answers still reach them), and no  *
 *             Reply-To when it already comes from the sender's address    *
 *     NONE    never a Reply-To header                                     *
 *     address always that address                                         *
 *                                                                         *
 ***************************************************************************/

#include "SBPOLICY.H"
#include "SBUTIL.H"
#include <string.h>

INT                                /*   SBH_xxx                            */
sbHookAction(                      /* decide when GALSMTP offers a message */
BOOL relayready,
BOOL holdmail,
BOOL local,
BOOL validaddr)
{
     if (local) {
          return(SBH_GALSMTP);     /* our own domain: local delivery      */
     }
     if (!relayready && !holdmail) {
          return(SBH_GALSMTP);     /* relay off: GALSMTP sends as before  */
     }
     if (!validaddr) {
          /* the relay cannot take it: GALSMTP may try, unless held      */
          return(holdmail ? SBH_REFUSE : SBH_GALSMTP);
     }
     return(SBH_QUEUE);            /* ours (sent now, or held until the   */
}                                  /* relay is on again)                  */

INT                                /*   SBH_GALSMTP or SBH_REFUSE          */
sbQueueFailAction(                 /* decide when queueing a message failed*/
BOOL holdmail)
{
     return(holdmail ? SBH_REFUSE : SBH_GALSMTP);
}

VOID
sbReplyTo(                         /* the Reply-To address for a message   */
const CHAR *setting,
BOOL fixedfrom,
const CHAR *useradr,
CHAR *dst,
size_t dstsz)
{
     if (_stricmp(setting,"NONE") == 0) {
          sbStrCopy(dst,"",dstsz);
     }
     else if (setting[0] != '\0') {
          sbStrCopy(dst,setting,dstsz);
     }
     else {
          sbStrCopy(dst,fixedfrom ? useradr : "",dstsz);
     }
}
