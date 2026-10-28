/***************************************************************************
 *                                                                         *
 *   SBVER.H                                                               *
 *                                                                         *
 *   Better SMTP Relay (SNBSMTPR) for The Major BBS v10                    *
 *   Copyright (C) 2026 Sysop Network.  Released under the MIT License.    *
 *                                                                         *
 *   The single source of the version number.  Used by the C code (Audit  *
 *   Trail at startup, sysop screens, transcript log) and by SNBSMTPR.RC   *
 *   (the DLL's Windows version resource).                                 *
 *                                                                         *
 *   Version names:                                                        *
 *     release          "X.Y.Z"              shipped as DIST\vX.Y.Z        *
 *     test build       "X.Y.Z dev M"        not shipped; for testing the  *
 *                                           next release                  *
 *   The last FileVersion number counts every build and is never reused,  *
 *   so each binary has its own number: bump it for every build that      *
 *   leaves this machine.                                                  *
 *                                                                         *
 ***************************************************************************/

#ifndef SBVER_H
#define SBVER_H

#define SBVER_STR       "1.0.0"             /* shown to sysops             */
#define SBVER_DOTTED    "1.0.0.14"          /* Windows FileVersion string  */
#define SBVER_NUMS      1,0,0,14            /* Windows FILEVERSION numbers */

#define SBPRODUCT       "Better SMTP Relay"
#define SBMODNAME       "SNBSMTPR"
#define SBCOPYRIGHT     "Copyright (C) 2026 Sysop Network"

#endif /* SBVER_H */
