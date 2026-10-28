/***************************************************************************
 *                                                                         *
 *   IEVER.H                                                               *
 *                                                                         *
 *   Better Internet Email - mail receiver (SNBIEMLR) for The Major BBS v10*
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   The single source of the receiver's version number.  Used by the C   *
 *   code (Audit Trail at startup, Sysop screens, transcript log) and by   *
 *   SNBIEMLR.RC (the DLL's Windows version resource).                     *
 *                                                                         *
 *   Version names follow the relay's (SBVER.H):                           *
 *     release          "X.Y.Z"              shipped as DIST\vX.Y.Z        *
 *     test build       "X.Y.Z dev M"        not shipped; for testing the  *
 *                                           next release                  *
 *   The last FileVersion number counts every build and is never reused,  *
 *   so each binary has its own number: bump it for every build that      *
 *   leaves this machine.                                                  *
 *                                                                         *
 ***************************************************************************/

#ifndef IEVER_H
#define IEVER_H

#define IEVER_STR       "1.0.0"             /* shown to sysops             */
#define IEVER_DOTTED    "1.0.0.3"           /* Windows FileVersion string  */
#define IEVER_NUMS      1,0,0,3             /* Windows FILEVERSION numbers */

#define IEPRODUCT       "Better Internet Email"
#define IEMODNAME       "SNBIEMLR"
#define IECOPYRIGHT     "Copyright (C) 2026 Sysop Network"

#endif /* IEVER_H */
