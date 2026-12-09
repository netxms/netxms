# Windows builds: CodeView PDBs and a per-build debug bundle

## Overview

Windows release builds made with `config.mingw` compile without `-g` and link with `-s`. A minidump
of a hung or crashed netxmsd or nxagentd can then only be walked with DLL export names: functions
that are not exported (`Syncer` and `SaveObjects` were unresolved in the original dump; file-static
ones like `SaveObject` in syncer.cpp can never be) show up as the nearest export with a large
offset, and the images carry no RSDS debug directory record to match local files by build identity. Found while analyzing a 7.0.5.3 netxmsd hang (backlog item
`docs/backlog/windows-release-builds-without-debug-symbols.md`, deleted by this change).

Goal: a minidump from a customer Windows host can be analyzed with lldb on a dev host (Apple lldb on
macOS, or the llvm-mingw lldb on Windows) with function names, static functions included, and source
lines.

The change: llvm-mingw builds write a full CodeView PDB next to every image; a new make target packs
the images, their PDBs and the SDK DLLs of one build into a debug bundle that Jenkins archives;
installers do not ship PDBs and delete stale MSVC-era ones.

## Decisions

- llvm-mingw builds (x64, x86, arm64), Release **and** `DEBUG=1`, compile `-g -gcodeview` (full
  debug info, not line tables only) and link a PDB per image. One debug format for all llvm-mingw
  builds; nothing in the tree needs DWARF there (llvm-mingw ships lldb, no gdb).
- Release links keep `-s`. Tested with LLD 23 (Codex): with or without `-s` the PDB is written with
  matching RSDS and the image has no COFF symbols. In the measured probe `-s` only dropped a small
  x86 `.debug_frame` (x86 DLL 3,584 -> 2,560 bytes, x64 unchanged); LLD 18+ also drops any other
  DWARF sections that linked inputs bring. Apple lldb unwinds x86 image+PDB dumps without them. LLD up to 17 ignores `-s` when a
  PDB is requested; LLD 18+ strips and still writes the PDB.
- `make clean` stays as it is: leftover PDBs are harmless (the bundle skips a PDB without its image,
  the next link overwrites it). Deleting `bin/*.pdb` in `clean` would break the bundle after a
  `BUILD_EE`/`BUILD_ATM` switch, because `clean` leaves the images of disabled components.
- The XP profile (`config.mingw.xp`, legacy GCC 7.3 + GNU ld, no CodeView/PDB support) keeps today's
  flags: Release `-O2` + `-s`, Debug `-g -O0` DWARF.
- PDB name = full image name + `.pdb` (`nxcore.dll.pdb`, `netxmsd.exe.pdb`, `mssql.nsm.pdb`). The lld
  default `<base>.pdb` collides for mssql, mqtt, pgsql, db2, informix and oracle (subagent `.nsm`
  vs driver `.ddr`/`.ncd`, all in `$(BIN_DIR)`), one PDB overwriting the other.
- Installers do not ship PDBs (size); they only delete stale MSVC-era PDBs. lldb takes the first PDB
  it finds next to a DLL and checks only the GUID, so a stale one there hides the right one.
- The per-build archive is a debug bundle: images + PDBs + SDK DLLs. A PDB alone is not enough: a
  normal minidump holds no module code, and lldb needs the exact image (unwind data in
  `.pdata`/`.xdata`, RSDS GUID+age for module matching) with the PDB in the same folder. Tested with
  synthetic Windows minidumps and Apple lldb 2103 (`minidump`, `pe-coff`, `native-pdb` plugins):
  image+PDB gives named static frames with lines on x64, x86 and arm64; PDB alone gives one unnamed
  frame; image alone gives a misleading nearest-export name; an age mismatch makes lldb use a
  placeholder module.
- SDK DLLs are in the bundle so a stack that passes through libcrypto, libcurl, libc++ and so on can
  be unwound without the installer.
- EE/private components follow the same scheme with no extra build change; their installers get the
  same stale-PDB delete in their nested repos.
- Ruled out:
  - Line tables only (`-gline-tables-only`): the user wants locals for hang dumps.
  - Shipping PDBs in installers, or as an optional installer component.
  - A symbol store (symstore): the user transfers bundles by hand.
  - DWARF variants: split `.debug` files need a per-image objcopy step in every link recipe; an
    unstripped DWARF image archived with a stripped shipping copy needs a strip step between bundle
    and installer in Jenkins, because installers read straight from `out\<arch>\Release\bin`. PDB has
    no ordering constraint.
  - PDB override for subagents only (`<base>.pdb` elsewhere): the user chose one naming rule.
- No GitHub issue: the change is not user-visible. Commit subjects carry no issue reference.

## Verified facts the implementation relies on

- Every image in the public and private trees links through `$(CXX) -o $@ $^ $(LDFLAGS) $(LIBS)` (or
  `$(CC)`) with `LDFLAGS = $(COMMON_LDFLAGS) ...`, and lands in `$(BIN_DIR)`. Image extensions built:
  `.dll .exe .nsm .ddr .ncd .nxm .ndd .pdsd`. Nothing copies other files into `$(BIN_DIR)`.
- Sub-makes get `COMMON_LDFLAGS` from the environment (`build/exports.mk`), not by re-including the
  config. `$$@` in the config is exported as literal `$@`; GNU make does not re-expand
  environment-origin variables when it exports them again, so dispatchers pass it through and each
  leaf link expands it to its own target. Codex tested this on GNU make 3.81 and 4.4.1 with the
  real config and exports, including standalone `private/atm`. It breaks if a dispatcher assigns
  `COMMON_LDFLAGS` (or `LDFLAGS`) before it recurses (the dispatcher's own target then wins); none
  does today. `private/{atm,netxms,common}/Makefile.w32` include config + exports only under
  `ifndef BIN_DIR`.
- `-g -gcodeview` on `*-w64-mingw32` clang emits CodeView only (`.debug$S`/`.debug$T`); x86 images keep a
  small `.debug_frame` unless linked with `-s`. The repeated `-g` in Debug is harmless.
- `pdbaltpath:%_PDB%` would also work, but `cmd.exe` expands `%...%` if a link ever runs through it
  (`mingw32-make` may use cmd as its shell); the literal `$$(@F).pdb` has no such dependency.
  `--pdb=` (joined) needs LLD 9 or newer.
- `src/install/files/windows/<ARCH>/` (gitignored, staged outside the repo) holds what the
  installers ship from the SDK: PE files at the top level, `CRT/*` (installed flat into
  `{app}\bin`), `jre/` (client and web UI only), and non-PE files (`LICENSE.reproxy`,
  `nxempower.exe.config` for ATM). Folder names match `ARCH` (`x64`, `x86`, `arm64`).
- The MSVC server installers had an optional pdb component that wrote PDBs to `{app}\bin`,
  `{app}\lib\ncdrv` and `{app}\lib\ndd` (removed in 3ea38d985b public and bf18ba0 private/netxms).
  Agent installers stopped shipping PDBs in 2011; the old ATM installer shipped `nxvs.pdb` into bin.
  Client installers never shipped PDBs. No installer takes a wildcard `Source` from `Release\bin`.

## Implementation Steps

### Task 1: CodeView compile and PDB link flags

Components: Windows build system (`config.mingw`), Windows build docs.

**Files:**
- Modify: `config.mingw`
- Modify: `BUILD_WINDOWS.md`

One block gated on `WINXP` = 0 and independent of `DEBUG`: `COMMON_CFLAGS += -g -gcodeview`;
`COMMON_LDFLAGS += -Wl,--pdb=$$@.pdb -Wl,--Xlink=-pdbaltpath:$$(@F).pdb`. Release keeps `-s` as
today. A comment next to the link flags says why the dollar is doubled and states the rule that
no dispatcher may assign `COMMON_LDFLAGS`/`LDFLAGS` before it recurses. `config.mingw.xp` needs no
change (it sets `WINXP := 1` before the include).

- [x] llvm-mingw Release and Debug compile with `-g -gcodeview`, link with full-name `--pdb` and
  `pdbaltpath`; Release still links with `-s`, Debug without
- [x] XP Release keeps `-O2 -s`, XP Debug keeps `-g -O0`, neither gets `-gcodeview`/`--pdb`
- [x] `BUILD_WINDOWS.md` "Debug vs Release" and the `DEBUG` comment in `config.mingw`: both modes
  write `<image>.<ext>.pdb` next to each image (XP excepted); the first build after this change must
  be clean (objects do not depend on flags)
- [x] verified with dry runs on macOS (no Windows host or SDK needed; `RC_SOURCE=/dev/null` stands in
  for the build-tag resource that a fresh tree lacks):
  `make -n -f Makefile.w32 RC_SOURCE=/dev/null DEBUG=0`, the same with `DEBUG=1`, and both again with
  `CONFIG=config.mingw.xp`. Normal profile: the link lines of `mssql.nsm`, `mssql.ddr`, `nxcore.dll`
  and `libndcddc.dll` (private/atm) each name their own `.../<image>.<ext>.pdb` and
  `pdbaltpath:<image>.<ext>.pdb`, with `-s` for `DEBUG=0` and without it for `DEBUG=1`. XP profile: Release lines have `-s` and no `--pdb`/`-gcodeview`,
  Debug lines have `-g -O0` and no `-s`/`--pdb` (XP builds no nxcore by design)

### Task 2: debug-bundle target

Components: Windows build system (`Makefile.w32`, new Perl script), Windows build docs, backlog.

**Files:**
- Create: `build/debugbundle.pl`
- Modify: `Makefile.w32`
- Modify: `BUILD_WINDOWS.md`
- Delete: `docs/backlog/windows-release-builds-without-debug-symbols.md`

`make -f Makefile.w32 debug-bundle`, run after `all` with the same `CONFIG`/`ARCH`/`PLATFORM`/`DEBUG`.
The make target refuses the XP profile (`WINXP` = 1) itself and calls `build/debugbundle.pl` (core
Perl `IO::Compress::Zip`: Perl is a documented build prerequisite, zip.exe is not) with `$(BIN_DIR)`,
the staging folder `src/install/files/windows/$(ARCH)`, the properties file, `$(PLATFORM)` and
`$(BUILD_TYPE)`; the script reads the version and builds the output name.

- Contents, one flat folder (lldb needs each PDB next to its image and one
  `target.exec-search-paths` entry for all modules):
  - every image in `$(BIN_DIR)` with extension `.dll .exe .nsm .ddr .ncd .nxm .ndd .pdsd` (test
    executables included) and its `<image>.pdb`; a PDB whose image is gone is skipped
  - PE files (`*.dll`, `*.exe`) at the top level of the staging folder and in its `CRT/` subfolder
    (what the installers put into `{app}\bin`, so what gets loaded into netxmsd/nxagentd); not
    `jre/`, not non-PE files
- Name: `out/netxms-<NETXMS_VERSION>-<PLATFORM>-<BUILD_TYPE>-debug-bundle.zip`, `NETXMS_VERSION` read
  from `build/netxms-build-tag.properties` (written by the `build-tag` step of `all`). Written to a
  temp file and renamed on success.
- Fails with a non-zero exit and a message naming the cause: XP profile (`WINXP` = 1); properties
  file missing; an image without its PDB (name the image: an up-to-date image whose PDB was deleted
  would otherwise drop out silently); no image at all; staging folder missing; two inputs with the
  same basename compared case-insensitively (name both source paths).
- Switching `BUILD_EE`/`BUILD_ATM` or private trees reuses the same `out/<platform>/<type>` folder,
  and `clean` visits only the components enabled at the time; release builds use one output tree per
  component set so leftover images of another build set do not get in. This goes into the docs, not
  into a check.

- [x] `debug-bundle` target and `help` text in `Makefile.w32`
- [x] `build/debugbundle.pl` builds the flat bundle with the contents, name and failures above
- [x] `BUILD_WINDOWS.md` "Makefile Targets" lists `debug-bundle`; a short section on analyzing a
  minidump with the bundle: unpack it, then in a fresh lldb session
  `settings set target.exec-search-paths "<unpacked dir>"`, `target create --core "<dump>.dmp"`,
  `image list`, `bt all`; a module still listed with its `C:\` path is a placeholder (image not
  matched: RSDS GUID+age must come from the exact build); a frame in a Windows system DLL (ntdll,
  kernel32) needs the matching DLL too, from the customer host or the Microsoft symbol server; the
  bundle of an EE build holds private code and is for internal archiving only
- [x] backlog item deleted
- [x] verified on macOS by running `build/debugbundle.pl` against a fake bin folder, a fake staging
  folder and a fake properties file: orphan PDB skipped; two images with one PDB fails naming the
  other image; no image at all fails; missing properties file fails; `CRT/` file taken, `jre/` and
  non-PE files not taken; case-insensitive name collision fails naming both paths; missing staging
  folder fails; flat layout; Release and Debug zip names; a rerun after changing the inputs replaces
  the zip (the old member is gone); a failing run leaves the previous zip intact
- [x] verified the make wiring: `make -n -f Makefile.w32 RC_SOURCE=/dev/null debug-bundle` shows the
  perl call with `$(BIN_DIR)`, `src/install/files/windows/$(ARCH)`, the properties file,
  `PLATFORM` and `BUILD_TYPE`; with `CONFIG=config.mingw.xp` the target refuses

### Task 3: public installers delete stale PDBs

Components: Windows installers (public).

**Files:**
- Modify: `src/install/windows/netxms-server-x64.iss`
- Modify: `src/agent/install/common.iss`

- [x] server `[InstallDelete]`: `{app}\bin\*.pdb`, `{app}\lib\ncdrv\*.pdb`, `{app}\lib\ndd\*.pdb`
- [x] agent `common.iss` `[InstallDelete]` (included by all four agent installers, XP too):
  `{app}\bin\*.pdb`
- [x] verified by reading: no installer gains a PDB `Source`; client and web UI installers unchanged

### Task 4: EE server installer deletes stale PDBs (private/netxms)

Components: Windows installers (private/netxms nested repo; committed there, not in the public repo).

**Files:**
- Modify: `private/netxms/install/netxms-ee-server-x64.iss`

- [x] `[InstallDelete]`: the same three entries as the public server installer
- [x] verified by reading: no PDB `Source` added

### Task 5: ATM agent installers delete stale PDBs (private/atm)

Components: Windows installers (private/atm nested repo; committed there).

**Files:**
- Modify: `private/atm/install/agent/nxagent-atm-common.iss`

- [x] new `[InstallDelete]` section with `{app}\bin\*.pdb`; `nxagent-atm-common.iss` is included by
  both the ATM and the ATM-XP installer, so both get it
- [x] verified by reading: no PDB `Source` added; the section sits in the shared file, not in one of
  the two including installers

## Post-Completion

**Manual verification on a Windows build host:**
- clean Release builds for x64, x86 (the production ATM agent; no `.pdata`) and arm64, and a clean
  Debug x64 build: every image in `bin` has its PDB; `llvm-readobj --coff-debug-directory` on
  nxcore.dll (x64) and on nxagentd.exe (x86 and arm64 are agent-only builds) shows
  `PDBFileName: <image>.<ext>.pdb`, no path
- `debug-bundle` produces the zip with the SDK DLLs
- a real minidump of netxmsd (x64), opened on macOS with the documented lldb sequence: named frames
  with source lines; `image lookup -v -n SaveObject` finds the file-static `SaveObject` in
  nxcore.dll; an argument or local shows on a controlled frame (optimized Release may legitimately
  omit some values)
- if possible, a real minidump of nxagentd (x86): an agent frame with name and source line
- the XP build still produces no PDBs
- ISCC compiles the public server and agent installers, the EE server installer and the ATM agent
  installer; no PDB of a NetXMS image is in any payload (vendor files under `CRT\*` are outside this
  change); an upgrade over an install with stale PDBs in the listed folders removes them
- llvm-mingw lldb on the build host has the needed plugins:
  `lldb -b -o "plugin list" | findstr /i "minidump pdb pe-coff"`

**Jenkins (outside the repo, user's step):**
- a build host that patched `config.mingw` locally (allowed since b6a9b04687) must take over the new
  block, or it keeps building without PDBs and `debug-bundle` fails on the first image
- run the first Windows build after this change clean; keep one output tree per component set
  (`BUILD_EE`/`BUILD_ATM`), because `clean` visits only the components enabled at the time
- call `make -f Makefile.w32 debug-bundle` after each non-XP Windows build, with the same
  `CONFIG`/`ARCH`/`PLATFORM`/`DEBUG` as `all`, and archive the zip as an internal artifact (EE
  bundles contain private code)

## Tandem

| Task | Writer | Reviewer |
|---|---|---|
| 1 | claude | codex |
| 2 | claude | codex |
| 3 | codex | claude |
| 4 | codex | claude |
| 5 | codex | claude |
