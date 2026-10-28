# Building Better Internet Email

## Requirements

| Tool | Version | Notes |
|------|---------|-------|
| Microsoft Visual Studio | 2022 (v143 toolset) | Community, Professional, or Build Tools with the C++ workload |
| Windows SDK | 10.0 | Installed with Visual Studio |
| MBBS v10 Module SDK | Current | https://github.com/TheMajorBBS/MBBS-v10-module-SDK |
| Target platform | **Win32 (x86) only** | The Major BBS v10 is a 32-bit server |

No third-party libraries are needed. TLS comes from Windows Schannel (`secur32`), HTTPS from WinHTTP, and hashing from CNG (`bcrypt`).

---

## SDK setup

The project finds the SDK through a `Local.props` file that each developer creates and that is never committed.

1. Copy `SRC\Local.props.example` to `SRC\Local.props`.
2. Set `MBBS10SDK` to your SDK folder. The trailing backslash is required:

   ```xml
   <MBBS10SDK>C:\Dev\MBBS 10 SDK\</MBBS10SDK>
   ```

---

## Building the module

From Visual Studio: open `SRC\SNBSMTPR.vcxproj`, select **Release | Win32**, and build.

From a Developer Command Prompt:

```
msbuild SRC\SNBSMTPR.vcxproj /p:Configuration=Release /p:Platform=Win32
```

Output goes to `BUILD\Release\` (or `BUILD\Debug\`): `SNBSMTPR.dll`, plus copies of `SNBSMTPR.MSG` and `SNBSMTPR.MDF`. A `.MAP` file is also written for crash analysis.

Build settings that matter:

- `/J` (char is unsigned), `/Zp8` structure alignment, and the SDK preprocessor defines, all as in the SDK's sample module.
- The **static** C runtime (`/MT`), so the BBS server does not need the Visual C++ redistributable.
- Import libraries: `wgserver_lib`, `galgsbl_lib`, `galme_lib`, `galsmtp_lib`, `galalias_lib`, plus `ws2_32`, `secur32`, `bcrypt` and `winhttp`.

### Checking the DLL

```
dumpbin /exports SNBSMTPR.dll     (must export _init__snbsmtpr)
dumpbin /headers SNBSMTPR.dll     (machine 14C = x86)
```

The version resource (Explorer > Properties > Details) must match `SRC\SBVER.H`.

---

## The message file

`SRC\SNBSMTPR.MSG` is the source of truth for all screen text. It is a binary CP437 file with **CRLF** line endings and real ESC bytes for colour, so edit it with a byte-safe editor and never let a tool save it as UTF-8 or LF. The BBS compiles it into `SNBSMTPR.MCV` itself when it loads.

Code refers to messages by their position (see `SRC\SNBSMTPR.H`). Add new messages at the **end** of the file, so existing numbers do not move.

---

## Tests

```
TESTS\RUNTESTS.CMD
```

builds and runs `BUILD\TESTS\SBTEST.EXE`, which checks the rules for who sends each message (every combination of relay state, the hold-mail setting, local and invalid addresses), BBS text conversion and Base64. It needs no BBS and sends no mail. Exit code 0 means every check passed.

## The test tool

`TOOLS\SBSEND.EXE` runs the module's own message-building, SMTP/TLS and API code from a Command Prompt, without a BBS.

```
TOOLS\BUILDTOOLS.CMD
```

builds it into `BUILD\TOOLS\`. Copy `TOOLS\SBSEND.INI.EXAMPLE` to `TOOLS\SBSEND.INI` and fill in your relay details (`SBSEND.INI` is ignored by git; never commit it). Then:

```
SBSEND matrix                      connect and log in on every SMTP2GO port and mode
SBSEND test 587 starttls           one connection test, with the full conversation
SBSEND send 465 tls                send a test message over SMTP
SBSEND api                         send a test message through the HTTP API
SBSEND mime                        print the message exactly as SMTP would send it
```

---

## Building the receiver (SNBIEMLR)

The receiving module has its own project in `SRC\SNBIEMLR\` and uses the same `SRC\Local.props`:

```
msbuild SRC\SNBIEMLR\SNBIEMLR.vcxproj /p:Configuration=Release /p:Platform=Win32
```

Output goes to `BUILD\SNBIEMLR\Release\`: `SNBIEMLR.dll` plus copies of `SNBIEMLR.MSG` and `SNBIEMLR.MDF`. It must export `_init__snbiemlr`. Import libraries: `wgserver_lib`, `galgsbl_lib`, `galme_lib`, `galsmtp_lib`, plus `ws2_32`, `secur32` and `bcrypt`. `SRC\SNBIEMLR\IEVER.H` holds its version, with the same naming rules as `SBVER.H`.

Tests (no BBS, no network):

```
TESTS\RUNIETESTS.CMD
```

builds and runs `BUILD\TESTS\IETEST.EXE`: recipient routing, headers, MIME, character sets, HTML, wrapping, file names, and the spool files. Exit code 0 means every check passed.

The mailbox test tool runs the receiver's own POP3 and decoding code against a real mailbox. It has no command that deletes mail.

```
TOOLS\BUILDIETOOLS.CMD
```

builds `BUILD\TOOLS\IEFETCH.EXE`. Copy `TOOLS\IEFETCH.INI.EXAMPLE` to `TOOLS\IEFETCH.INI` and fill in the mailbox (never commit it; the password may instead be given in the `IEFETCH_PASS` environment variable). Then:

```
IEFETCH list                  log in and list waiting messages
IEFETCH headers 3             message 3's header
IEFETCH fetch 3 msg.eml       save message 3 exactly as received
IEFETCH parse 3               what the BBS would import from message 3
IEFETCH parsefile msg.eml     the same, for a saved message
IEFETCH poll C:\TEMP\SPOOL    one full module mailbox check into that folder
```

---

## Versions

`SRC\SBVER.H` holds the relay's version and `SRC\SNBIEMLR\IEVER.H` the receiver's. Both modules carry the package version.

| Build | `SBVER_STR` / `IEVER_STR` | `SBVER_NUMS` / `IEVER_NUMS` | Where it goes |
|---|---|---|---|
| Test build | `X.Y.Z dev M` | `X,Y,Z,<build>` | `BUILD\Release\`, copied to a test board by hand |
| Release | `X.Y.Z` | `X,Y,Z,<build>` | `DIST\vX.Y.Z\`, committed |

The last number counts every build of that DLL and is never reused, so every binary has its own number. Bump it (and `dev M`) for each build that leaves the development machine, even if only a comment changed.

## Packaging a release

1. In `SRC\SBVER.H` and `SRC\SNBIEMLR\IEVER.H`, set the version to `X.Y.Z` and bump each build number.
2. Update `CHANGELOG.MD` (give the release its date), `README.MD`, `SRC\SNBSMTPR.RLN` and `SRC\SNBIEMLR\SNBIEMLR.RLN`.
3. Build both modules (**Release | Win32**) and run `TESTS\RUNTESTS.CMD` and `TESTS\RUNIETESTS.CMD`.
4. Create `DIST\vX.Y.Z\` containing only the upper-case deployables of both modules:
   - `SNBSMTPR.DLL` (renamed from `SNBSMTPR.dll`), `SNBSMTPR.MDF`, `SNBSMTPR.MSG`, `SNBSMTPR.RLN`
   - `SNBIEMLR.DLL` (renamed from `SNBIEMLR.dll`), `SNBIEMLR.MDF`, `SNBIEMLR.MSG`, `SNBIEMLR.RLN`
   - `README.TXT`
5. Check each DLL's version details, check the `.MSG` files still have CRLF line endings, search the DLLs for the build folder's name (it must not appear), and check that no passwords, keys, internal host names or local paths appear anywhere in the repository.
6. Zip the folder's files (flat) as `Better-Internet-Email-vX.Y.Z.zip` and attach it to the GitHub release. The zip is not committed.
