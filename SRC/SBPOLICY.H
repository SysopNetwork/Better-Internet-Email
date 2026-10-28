/***************************************************************************
 *                                                                         *
 *   SBPOLICY.H                                                            *
 *                                                                         *
 *   Better SMTP Relay (SNBSMTPR) for The Major BBS v10                    *
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   Who sends each outgoing message: this module, GALSMTP, or nobody.     *
 *                                                                         *
 *   Kept apart from the module code (no BBS SDK calls) so the rules can   *
 *   be checked by the test program in TESTS\ without a running BBS.       *
 *                                                                         *
 ***************************************************************************/

#ifndef SBPOLICY_H
#define SBPOLICY_H

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

                                   /* what to do with an outgoing message  */
#define SBH_GALSMTP  0             /*   decline: GALSMTP handles it        */
#define SBH_QUEUE    1             /*   take it into our relay queue       */
#define SBH_REFUSE   2             /*   report an error; nothing is sent   */

INT                                /*   SBH_xxx                            */
sbHookAction(                      /* decide when GALSMTP offers a message */
BOOL relayready,                   /*   relay on, configured, module up?   */
BOOL holdmail,                     /*   "Hold mail when relay off" = YES?  */
BOOL local,                        /*   addressed to one of our own hosts? */
BOOL validaddr);                   /*   an address the relay can take?     */

INT                                /*   SBH_GALSMTP or SBH_REFUSE          */
sbQueueFailAction(                 /* decide when queueing a message failed*/
BOOL holdmail);                    /*   "Hold mail when relay off" = YES?  */

VOID
sbReplyTo(                         /* the Reply-To address for a message   */
const CHAR *setting,               /*   "Reply-To address" setting         */
BOOL fixedfrom,                    /*   is a fixed From address in use?    */
const CHAR *useradr,               /*   the sender's own Internet address  */
CHAR *dst,                         /*   result ("" = no Reply-To header)   */
size_t dstsz);

#ifdef __cplusplus
}
#endif

#endif /* SBPOLICY_H */
