# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

NetXMS is an enterprise-grade, open-source network and infrastructure monitoring solution. It's a distributed client-server system written primarily in C++ (server, agent, libraries) and Java (management console, client libraries).

A full-stack feature can touch server-side C++, the Java client library, the SWT UI, the RWT (web) UI, NXSL scripting bindings, the WebAPI layer and the database schema — check each.

A console feature that reads or changes server state needs a WebAPI endpoint (and its `openapi.yaml` entry) in the same change as the NXCP command — it is not optional follow-up work. The new Vue web UI (`netxms/web-ui`, see below) is replacing the RWT console and talks to the server only through the WebAPI. Put shared logic (object resolution, error mapping, failure logging, derived values the UI needs) in a core function called by both the NXCP and the WebAPI handler, so the web UI does not reimplement console-side logic.

## Design Principles

Do not introduce unnecessary abstraction layers or wrapper functions. Call existing methods directly unless there is a clear architectural reason for indirection. When in doubt, prefer the simpler approach.

Do not promote a value to a `g_*` global or a config-template field just to surface it to a single one-shot caller — read it into a local variable instead. Globals and template entries are long-lived surface area that only pay off when many callers need the value or it must persist across the run.

When designing APIs: do not pair a value argument with a boolean that means "ignore that argument" — split into separate, well-named methods instead. Do not thread a parameter through call sites when the receiving object can derive the value from its own state. When a downstream consumer needs a value not on the object it receives, add a parameter to the API signature rather than adding a setter and mutating a throwaway copy.

When replacing an in-tree mechanism (loader, registration scheme, plugin format), convert every in-tree user and delete all legacy machinery (old loader, macros, config variables, build glue, DB rows via upgrade) in the same change set. Do not keep a transitional dual path — both paths live in the same tree and release, so a coexistence window only adds review surface and dead code.

When a shared helper performs a lookup that can fail (e.g. resolving an imported object reference), make the helper emit the diagnostic itself — give it the context and descriptor parameters it needs — rather than having every caller wrap it with its own logging. Duplicated wrappers drift.

When hardening ingestion of an NXCP or JSON field, keep the existing `getFieldAs*` / `json_object_get_*` accessor and add the range or sanity check after it. Change the accessor type only when the current one actually loses information the code needs; the out-of-range value is the bug, not the narrow read.

Server code and modules never run database maintenance (`VACUUM`, `ANALYZE`, `REINDEX`, table rebuilds) on their own. That is the administrator's job: housekeeping deletes rows and leaves maintenance to the DBA or `nxdbmgr`.

## Quick Start

### C++ Components (Server, Agent, Libraries)

```bash
# First-time setup after clone
./init-source-tree # generate build-tag files and do autoreconf

# Configure with desired options
./configure --prefix=/opt/netxms --with-sqlite --with-server --with-agent --with-tests --enable-debug
# Database options: --with-pgsql --with-mysql --with-oracle --with-mssql

# Build and install (always pass -j; a serial build of this tree takes a very long time)
make -j$(nproc)
make install

# Run tests
./tests/suite/netxms-test-suite

# Run server/agent in debug mode (not as daemon)
/opt/netxms/bin/netxmsd -D6
/opt/netxms/bin/nxagentd -D6

# Add -q when netxmsd is started without an interactive terminal (background task,
# script): without it the server reads console commands from stdin and shuts down
# as soon as stdin closes
/opt/netxms/bin/netxmsd -q -D6

# Run an NXSL script outside the server
/opt/netxms/bin/nxscript script.nxsl
```

### Java Components (Management Console)

```bash
# Build base and client libraries (required first)
mvn -f src/java-common/netxms-base/pom.xml install
mvn -f src/client/java/netxms-client/pom.xml install

# Build desktop client (standalone)
mvn -f src/client/nxmc/java/pom.xml clean package -Pdesktop -Pstandalone

# Build web client
mvn -f src/client/nxmc/java/pom.xml clean package -Pweb

# Run standalone client
java -jar src/client/nxmc/java/target/netxms-nxmc-standalone-*.jar

# Run web client in dev mode
mvn -f src/client/nxmc/java/pom.xml jetty:run -Pweb -Dnetxms.build.disablePlatformProfile=true

# Run integration tests against a running server (tests/integration also depends on
# netxms-mobile-agent, so build it in addition to base and client libraries)
mvn -f src/mobile-agent/java/pom.xml install
mvn -f tests/integration/pom.xml test -Dtest=ScriptTest#testNXSLDataCollectionFunctions
```

Maven must run online for `tests/integration` - offline mode (`-o`) cannot resolve the
`nexus-staging-maven-plugin` build extension. Server address and credentials default to
`127.0.0.1` and `admin`/`netxms` (see `TestConstants.java`); override them with
`-DConfigFile=<properties file>` containing `server.address`, `server.login` and `server.password`.
The tests locate their target node through `TestHelper.findManagementServer()`, so the server must have a node with the
`NC_IS_LOCAL_MGMT` capability. `findManagementServer()` also sets that node's agent port to `agent.port` (default
5019, the port of the Jenkins test agent), so against a local agent on 4700 run with `-Dagent.port=4700`; otherwise the
first test leaves the server unable to reach its own agent.

## C++ Development Guidelines

### Language Version and Compiler Floor

- **Maximum C++14** — must compile with GCC 5+, Clang 3.4+, and xlclang++ 16.1 on AIX (no C++17 support). Solaris builds use GCC; Oracle Developer Studio is not supported. Windows builds use MinGW with clang; Visual C++ is no longer used. RHEL 7 and SLES 12 need a newer GCC than the system one (devtoolset on RHEL 7).
- `configure` selects C++17 when the compiler accepts it, so a local Linux build does not catch C++17-only code. Configure with `nx_cv_cxx17=no` to build in C++14 mode; CI has a separate job for that.
- xlclang++ is the most restrictive: check GNU extensions and features that need run time library support against it, and provide a fallback or a configure check where they differ (e.g. `HAVE_THREAD_LOCAL_DESTRUCTORS` - destructors of `thread_local` objects do not link on AIX 7.1).
- Use `nullptr` instead of `NULL`
- Preprocessor gates that can never be false at these minimums (`__GNUC__ < 4` and the like), as well as `_MSC_VER` gates in first-party code, are dead and may be removed during cleanups. Keep fallbacks for C++17+ features (e.g. `__cpp_if_constexpr` in `src/libnetxms/bytestream.cpp`).
- Exception: the Windows XP / pre-2003 64-bit atomic block in `include/nxatomic.h` (`!defined(_WIN64) && (_WIN32_WINNT < 0x0502)`) stays — a WinXP agent build may still be needed.

### Strings

- Server code is always Unicode and uses `L"..."` literals directly (see `src/server/CLAUDE.md`). Agent code and shared libraries that may be built in either mode use `TCHAR` and `_T("...")`.
- String and character literals in C/C++ code (tests included) contain only ASCII; non-ASCII characters are written as escapes: `L"\x041F\x0440"` in wide literals, UTF-8 bytes `"\xD0\x9F"` in narrow ones, `П` inside NXSL scripts embedded in C++ strings. The compiler converts raw UTF-8 in a wide literal using its source charset, which depends on the compiler and on the locale of the build, so code comparing against such a literal can fail on only some platforms.
- Choosing a class for a string member:
  - Set once at construction (ctor arg or move) → `String` (its `operator=` is deleted).
  - Reassigned wholesale but never appended/inserted → `MutableString` (assignable from `String` / `MutableString` / `const TCHAR*`).
  - Built up incrementally (append/insert/format) → `StringBuffer`.
- Other key classes: `StringList`, `StringMap`.
- `String` and `SharedString` convert implicitly to `const TCHAR*`: pass them directly to functions taking `const wchar_t*` (`DBBind`, `NXCPMessage::setField`, `EventBuilder::param`, `json_string_t`). Write `.cstr()` only for variadic arguments (`nxlog_debug_tag`, `_sntprintf` and other printf-style calls).
- `wchar_to_utf8` / `ucs2_to_utf8` / `ucs4_to_utf8` / `mb_to_utf8` / `tchar_to_utf8` do not null-terminate when the destination is too small for the next multi-byte sequence. Convert into `bufferSize - 1` and terminate via the return value:

  ```cpp
  size_t bytes = tchar_to_utf8(value, -1, buffer, bufferSize - 1);
  buffer[bytes] = 0;
  ```

### Memory Management

- Use `MemAlloc`, `MemFree`, `MemAllocStruct<T>()`, `MemAllocArray<T>()` instead of malloc/free
- Use `MemCopyStringA` / `MemCopyStringW` / `MemCopyString` (in `nms_common.h`) instead of `strdup` / `wcsdup` / `_tcsdup` — they are nullptr-safe and their results are interchangeable with `MemFree`
- Container classes (ObjectArray, HashMap) manage object ownership via `Ownership::True/False`
- For a scratch buffer that should live on the stack when small and on the heap when large, use `Buffer<T, BUFFER_SIZE>` (`nms_util.h`) instead of the hand-rolled `T local[N]; T *p = (len < N) ? local : MemAllocArrayNoInit<T>(len)` + `MemFree` pattern. `BUFFER_SIZE` is in bytes, `reserve()` does not initialize contents, and `operator T*()` makes it a drop-in `T*`. Its inline storage is `alignas(T)`, which makes it the fix for unaligned-access/SIGBUS bugs on strict-alignment CPUs (SPARC, older ARM/MIPS): `memcpy` bytes from an arbitrary wire/stream offset into the `Buffer`, do the `T`-typed work there, `memcpy` back — never `reinterpret_cast<T*>` into a raw byte stream.

### Threading

- Thread pools (`ThreadPoolExecute()`, `ThreadPoolScheduleRelative()`) and `ThreadCreateEx()` for threads; `Mutex`, `Condition`, `RWLock` with `LockGuard` for RAII locking.
- Do not use `std::atomic<bool>` or other byte-sized atomics — byte-sized atomic read-modify-write (`exchange`, `compare_exchange`, `fetch_*`) does not build with AIX XL C++ on all POWER targets (issue #3364). Use a plain `bool` for advisory flags where a stale read is harmless; when atomicity is really needed, use a 32- or 64-bit atomic (`std::atomic<int32_t>`, `std::atomic<uint64_t>`).
- For trivial accessors to mutex-guarded members, use the `GetAttributeWithLock(attr, mutex)` / `SetAttributeWithLock` templates (`nms_util.h`) as header one-liners instead of hand-written LockGuard getter bodies in the .cpp (pattern: `DCObject` getters in `nms_dcoll.h`). Give the explicit template argument to convert derived types (`MutableString`/`StringBuffer` → `String`). Raw array members (`wchar_t[]`, `char[]`) can't go through the template — argument binding would copy outside the lock; use `{ LockGuard g(m_mutex); return String(m_arr); }` for those.

### Container Classes

`ObjectArray<T>`, `SharedObjectArray<T>`, `IntegerArray<T>`, `HashMap<K,V>` (fixed-size keys), `StringObjectMap<T>`, `StringMap`, `ObjectQueue<T>` (thread-safe).

Prefer NetXMS containers for object collections and ownership management. For maps of plain scalar values (e.g. `nodeId → double`), `std::map` is acceptable and preferred — `HashMap` stores heap-allocated pointers, which forces a pointless per-entry allocation for scalars. `#include <map>` explicitly; it is not pulled in by `nms_util.h`.

### Network and SNMP

- For a MAC address or bridge ID member, use `MacAddress`, not a raw `BYTE[MAC_ADDR_LENGTH]` — it provides `isValid()`, `equals()`, `parse()`, `toString()`, `toJson()`. When persisting, `MacAddressNotation::FLAT_STRING` matches the old `BinToStr` flat-hex format, so converting an existing `BYTE[]` field keeps on-disk values compatible. On NXCP, send a fixed-width field with `setField(VID_x, mac.value(), 6)`: the `setField(uint32_t, const MacAddress&)` overload sends `length()` bytes, which is 0 for an empty address.
- Pass OIDs to `SnmpGet`, `SNMP_Variable`, `CheckSNMPIntegerValue` etc. in binary form — a `uint32_t oid[N]` array, an `SNMP_ObjectId`, or the `{1, 3, 6, ...}` initializer-list overload. Do not build a text OID with `_sntprintf` to splice in a row index; that re-parses the string on every call. For a per-row OID: `uint32_t oid[N] = { ..., 0 }; oid[N-1] = ifIndex;` (example: `getInterfaceState` in `src/server/libnxsrv/ndd.cpp`).

### JSON (jansson)

- Never `#include <jansson.h>` directly — include `nms_util.h`, which selects the system or bundled copy.
- Prefer the typed helpers over manual `json_object_get` + `json_is_*` + `json_*_value` chains: `json_object_get_string_t` (allocated `TCHAR*`) / `json_object_get_string_utf8` (no-alloc view) / `json_object_get_string` (`String`), `json_object_get_int32` / `int64` / `uint32` / `uint64` / `boolean` / `time` / `uuid`, and the lenient `json_object_get_array_ex` / `json_object_get_object_ex` for LLM tool arguments that may arrive stringified. Full list near `json_object_get` in `include/nxjson.h` (included by `nms_util.h`).
- `json_t` reference counts are not thread-safe: the system jansson package may be built without atomic refcounts, and the bundled copy has none on Windows. Never let two threads hold references to the same `json_t` unless every incref, decref and access happens under one lock; a cache hands out `json_deep_copy` results, not extra references.
- Emit a `uuid` with `guid.toJson()` (`include/uuid.h`).
- New JSON helper placement: trivial single-expression helpers go `static inline` in `include/nxjson.h`; anything with a non-trivial body or extra dependencies gets a `LIBNETXMS_EXPORTABLE` declaration there and its body in `src/libnetxms/tools.cpp`.

### Build System

- Before removing an `AC_CHECK_FUNCS` / `AC_CHECK_*` probe from `configure.ac` because no first-party code reads its `HAVE_*` macro, grep the bundled third-party sources too: `src/jansson/jansson_private_config.h` includes the top-level `config.h` (non-Windows) and `hashtable_seed.c` reads `HAVE_GETTIMEOFDAY` / `HAVE_GETPID`; `src/sqlite/sqlite3.c` reads `HAVE_USLEEP`. When the symbol is guaranteed on the relevant platforms, the preferred fix is to hardcode the `HAVE_*` in the bundled library's own private config header (platform-guarded), not to keep the configure probe.

### Cryptography

- OpenSSL is a mandatory dependency of every component (server, agent, libraries). Do not add `#ifdef`s or "built without encryption" runtime checks around TLS/crypto code.
- MD4, MD5 and SHA-1 (`MD5Init`/`SHA1Init`/`CalculateMD5Hash`/... in `nxcrypto.h`) always use the built-in implementations in `src/libnetxms`, so protocol uses (SNMPv3 auth, legacy agent auth, file checksums) keep working when OpenSSL runs in FIPS mode or with a restricted provider configuration. Do not route them through OpenSSL EVP. SHA-2 goes through OpenSSL.

### Logging

- Use `nxlog_debug_tag(tag, level, format, ...)` for debug output
- Debug levels 7 to 9 (`NXLOG_SENSITIVE_DEBUG_LEVEL` and above) are officially unsafe: they exist for short-term deep troubleshooting and may write sensitive data (credentials, keys, message payloads, SQL with values) to the log. Server and agent write a warning to the log at startup and after each log rotation (`nxlog_write_sensitive_debug_level_warnings()`), and the server console `debug` command warns on the console and in the log when it sets such a level, for the default level or for any tag. Sensitive data in debug output at level 7 or above is therefore not a finding in reviews. Sensitive data at level 6 or below, or in non-debug log messages (`nxlog_write*`), still is.

### Code Style

- 3-space indentation
- Opening brace on new line
- Use PascalCase for functions and classes (`ValidateUser`)
- Use camelCase for class methods (`MyClass::newInstance`)
- Use camelCase with m_ prefix for class members (`int m_objectId`)
- Use camelCase for variables; add g_ prefix for global variables and s_ prefix for static variables
- Modern code avoids Hungarian notation; older code may use it (`dwResult`, `szName`)
- Comments describe current behavior, not change history

## Java Development Guidelines

- 3-space indentation
- Opening brace on new line (except for anonymous class opening bracket)
- Minimize external dependencies
- Desktop client uses SWT, legacy web client uses RWT. The new web UI is a separate Vue repository (`netxms/web-ui`); a developer checkout may have it cloned as the gitignored `webui/` directory, with its own CLAUDE.md
- Always add an `import` for any class referenced in code — never write a fully-qualified name inline (e.g. `org.netxms.nxmc.modules.X.Y.method()`). Exceptions: `java.lang.*` and same-package classes.

## CI / Static Analysis

- **Semgrep SAST** runs on every PR (diff-aware, blocks on ERROR severity). Workflow: `.github/workflows/semgrep.yaml`. Custom rules go in `.semgrep.yml`, exclusions in `.semgrepignore`. Inline suppression: `// nosemgrep: <rule-id>` (C/C++, Java) or `# nosemgrep: <rule-id>` (Python), always with the rule-id.
- **Function pointer cast check** blocks on every push and PR. `configure` enables `-Wcast-function-type` for every GCC/clang build (clang's stricter `-Wcast-function-type-strict` part is turned off); CI fails if any such warning appears. Workflow: `.github/workflows/build_and_test.yaml`
- `.woodpecker/` mirrors the GitHub Actions workflows (except semgrep and the issue-milestone check) and the Drone javadoc pipeline on a Woodpecker test instance (ci.netxms.org, repo id 4). GitHub Actions and Drone remain the CI of record; a change to a mirrored check goes into both places. Woodpecker substitutes the braced form `${VAR}` in the raw YAML before parsing, so a braced shell variable or secret in `commands` compiles to an empty string unless written `$${VAR}`; unbraced `$VAR` and `$(...)` pass through unchanged. Lint with `woodpecker-cli lint .woodpecker/<file>.yaml`; run one locally in a scratch clone (the build steps configure and compile in-tree) with `woodpecker-cli exec --local --pipeline-event push --commit-branch master .woodpecker/build.yaml` — the default `manual` event matches none of the workflows

## NXCP Protocol Changes

When adding a new NXCP command code or renaming an existing one, update the `NXCPMessageCodeName()` function in `src/libnetxms/nxcp.cpp` to include the corresponding command code to name mapping. Also mirror the new `CMD_*` constant into `src/java-common/netxms-base/src/main/java/org/netxms/base/NXCPCodes.java` — the Java enum tracks the full command-code namespace even for codes the Java client does not yet use, so fill any adjacent gaps you notice while in the file.

When adding an NXCP field that semantically matches an existing `VID_*` constant (e.g. "ID of a mapping table" → `VID_MAPPING_TABLE_ID`), reuse the existing constant rather than minting a new one. NXCP fields are not typed by ID, so a duplicate just bloats the constant table.

By contract, client and server need to be protocol-compatible only within the same major.minor version. In a feature release (work on master), changing a record layout, or removing and replacing NXCP commands, is fine — no transitional support for older clients and no workaround designs to avoid the change.

Client and server of the same major.minor must work in any combination of patch releases, including a newer client against an older server. A maintenance release therefore does not get a feature that needs a new client-server command: the older server answers a command it does not know with `RCC_NOT_IMPLEMENTED`. Such features go to master.

New NXCP fields normally do not go into a maintenance release either, and adding one is strongly discouraged. The only exception is a field sent from server to client where the value a newer client reads when an older server does not send it is a sane default (for example a field read as int32 yields 0, and 0 is acceptable). Never insert a field into the middle of an existing record layout (for example the fixed-stride DCI last-value summary entry): shifting subsequent fields breaks every released client of that version, and compensating with a `CLIENT_PROTOCOL_VERSION_*` bump is a product version change that is not acceptable in a maintenance release.

## Translations

Console PO files live in `src/client/nxmc/java/src/main/resources/po/`. Use `msgfmt --statistics` to check completeness and `msgfmt -c` to validate format specifiers; edit them programmatically with Python `polib`. Technical terms (SNMP, SSH, DCI) stay untranslated. Translate long sentences as whole phrases, not word by word. Spanish uses the formal "usted" and "No es posible ..." for failures.

## Filing Bugs

A bug in a feature that is still in development (code only on master, not in a release) goes to `docs/backlog/` only. Do not open a GitHub issue for it.

## Commits

Commit subjects reference the tracked issue at the end: `fixed incorrect handling of ... (issue #3781)`.

Commit on the currently checked-out branch, including `master` — do not create a branch first unless asked to.

`private/` is gitignored and holds separate nested git checkouts (enterprise modules). `git status` in this repository does not show changes under it; commit those inside the nested repository. The same applies to `webui/` (new web UI). Private modules are not built by the top-level `make`: build and install them with `make -C <module dir> install` (for example `private/atm/src/server/atmcore`), also after a change to a server header they include.
