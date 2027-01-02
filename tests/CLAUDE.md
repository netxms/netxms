# CLAUDE.md — Tests

## Build Gating

Nothing in this tree is built by a default `make`. `tests` is added to
`TOP_LEVEL_MODULES` (in `configure.ac` and the top-level `Makefile`) only when
the tree is configured `--with-tests`. Within it, `include`, `config`, `data`, `suite`,
`test-libnetxms` and `test-libnxdb` are unconditional `SUBDIRS` in
`tests/Makefile.am`; everything else comes in through `@TEST_MODULES@` /
`@AGENT_UNIT_TESTS@` (in `tests/Makefile.am` and `tests/agent/unit/Makefile.am`),
populated by `configure.ac`. `integration/` is built by Maven separately;
`nx-2488/`, `nxdbmgr-check/` and `tools/` are manual helpers outside the build.

`fuzz/` holds libFuzzer targets for the NXCP message code and is gated separately: `--enable-fuzzer` appends
`tests/fuzz` to `TOP_LEVEL_MODULES` directly, so a fuzz build needs neither `--with-tests` nor the rest of
this tree, and its `Makefile.am` defines programs only under the `ENABLE_FUZZER` conditional. A `--with-dist`
tree reaches it through `TEST_MODULES` instead, so it is in the tarball. The targets are not part of
`netxms-test-suite`, have no Windows wiring, and need upstream clang. See [fuzz/README.md](fuzz/README.md)
for building, running, reproducing a failure and the corpus rules.

`data/` holds test vector files shared by several consumers (`vuln-schemes.json`: firmware version
schemes, read by `test-libnxsrv`; `assess-conditions.json`, `assess-config-dialects.json`, `assess-advisories.json`,
`assess-matching.json`, `assess-rules.json` and `assess-enrichment.json`: condition evaluator, configuration dialect
parsers, advisory records, matching, advisory rules and enrichment of the assessment module; `assess-ingest.json`: conversion of CVE records,
CSAF documents, NVD records, KEV and EPSS files into bundle members by `nxbundle`. The `assess-*` files are read by `test-assess`, which compiles the module's sources
that do not need server core and the conversion sources of `nxbundle`, and takes the directory with these files as argument). They are installed to `$(pkgdatadir)/test-data`; a test binary reads
them from there by default and takes an alternative path as its first argument, which is how the Windows
runner passes the file from the source tree.

## Windows build

The Windows (MinGW) build has its own wiring, parallel to the autotools one:

- Each test directory has a `Makefile.w32` that sets `TOOL` / `SOURCES` /
  `TOOL_CPPFLAGS` / `TOOL_LIBS` and includes `build/tool-common.mk`. Tests that
  compile sources from outside their own directory (the webhook helpers, the
  subagent sources under `agent/unit/*`) locate them with `vpath` so the objects
  land in the test's own object directory rather than the component's.
- The top-level `Makefile.w32` lists the test directories in `TESTS_DIRS`, gated
  on `BUILD_TESTS` in `config.mingw` (forced off for non-x64 architectures).
- `mingw32-make -f Makefile.w32 test` builds and runs `suite/netxms-test-suite.cmd`,
  the Windows counterpart of `netxms-test-suite.in`. See
  [BUILD_WINDOWS.md](../BUILD_WINDOWS.md) for details.
- There is no install step on Windows: the runner sets `NETXMS_HOME` to
  `out\<arch>\<type>`, and the server build stages the SQL scripts that
  `test-server` needs for `nxdbmgr init` into `out\<arch>\<type>\share\sql` and
  the OpenAPI specification (`openapi.yaml`) served by the web API into
  `out\<arch>\<type>\share`. Any other share directory file that a test needs
  has to be staged by the `Makefile.w32` of its component in the same way.

Test binaries that resolve or parse IP addresses must call `WSAStartup()` after
`InitNetXMSProcess()` under `#ifdef _WIN32` — `InetAddress::parse()` uses
`WSAStringToAddress()` and silently returns an invalid address until Winsock is
initialized.

## Test framework

There is **no external framework** (no GoogleTest/Catch). Tests are hand-rolled:

- Each `test-*` directory builds one `bin_PROGRAM` whose `main()` calls a
  sequence of `Test*()` functions. Example: `test-libnetxms/test-libnetxms.cpp`
  declares the tests as `extern` and invokes them in order; the individual
  tests live in sibling `.cpp` files (`crypto.cpp`, `queue.cpp`, `tp.cpp`, …).
- `main()` starts with `InitNetXMSProcess(true)`.
- Assertions come from `tests/include/testtools.h`:
  - `StartTest(_T("name"))` … work … `EndTest()` (or `EndTest(ms)` to print timing).
  - `Assert(c)`, `AssertEx(c, msg)`, `AssertTrue/AssertFalse`,
    `AssertNull/AssertNotNull`, `AssertEquals(x, y)` (overloaded for
    int32/int64/uint/size_t/ssize_t and `char*`/`wchar_t*`).
  - A failing assert prints a red `FAIL` with file:line and **exits the
    process non-zero** (via `ptrace(PT_TRACE_ME)` so a debugger can catch it,
    unless ASan is active). There is no "continue after failure" — first
    failure aborts that binary, and the suite runner stops.
- `SetTestFailureHook(fn)` registers a function that `ExitTestProcess()` calls
  before exiting on a failed assert; `test-server` uses it to `FastShutdown()`
  the live server so the database is unlocked and the log flushed.
- Literals follow the code under test: `L"..."` in server tests (`test-server`, `test-libnxcore`),
  `_T()` and `TCHAR` in tests of libraries built in either mode.

## Building and running

Configure with `--with-tests` (see root Quick Start). Each test binary is
installed to `$BINDIR` and can be run directly (`/opt/netxms/bin/test-libnetxms`).
The suite runner (`suite/netxms-test-suite.in`) invokes each test binary in
turn and `exit 1`s on the first non-zero exit. Optional binaries are guarded
with `[ -x ... ]` so a suite built without a given module still runs.

In an `--enable-sanitizer` build the runner starts `test-server` through
`nx-run-asan-binary -ndd test-server` (detected via `ldd | grep libasan`), the
same wrapper `netxmsd-asan` uses. The wrapper preloads `libasan`, the SQLite
database driver and the network device drivers so that LeakSanitizer can
symbolize allocations made in libraries the server unloads at shutdown;
without it those show up as false leaks and fail the run. Run a sanitizer
build of `test-server` by hand the same way, not directly.

ThreadSanitizer (`-fsanitize=thread` in `CFLAGS`/`CXXFLAGS`/`LDFLAGS`, in a separate
build tree) aborts at start with `FATAL: ThreadSanitizer: unexpected memory mapping`
on kernels with high mmap randomization. Run `configure`, `make` (the build runs
generated programs) and every test binary under `setarch -R`; the failure is
intermittent for small programs, so without it `configure` fails with "cannot run C
compiled programs". Helgrind is no substitute for code using `shared_ptr`: it reports
destruction after the last release as a race with earlier reads by other holders.

## Adding a new unit test

For a **new test binary** five places must stay in sync — updating the
Makefile alone is not enough:

1. Create `tests/<name>/Makefile.am` defining the `bin_PROGRAM`, its
   `_SOURCES`, `_CPPFLAGS` (add `-I@top_srcdir@/tests/include`), and `_LDADD`
   (link the library under test + `@top_srcdir@/src/libnetxms/libnetxms.la` +
   `@EXEC_LIBS@`; add the internal-jansson `if USE_INTERNAL_JANSSON` block if
   you use JSON).
2. Wire it into `configure.ac`: append the dir to `TEST_MODULES` (server/lib
   test) or the subagent name to `AGENT_UNIT_TESTS` (agent test), **and** add
   the `Makefile` to the `AC_CONFIG_FILES` list near the other
   `tests/*/Makefile` entries.
3. Add an executable-guarded stanza to `suite/netxms-test-suite.in` so the
   runner picks it up.
4. Create `tests/<name>/Makefile.w32` (see "Windows build" above) and add the
   directory to `TESTS_DIRS` in the top-level `Makefile.w32`.
5. Add a `call :RunTest <binary>` line to `suite/netxms-test-suite.cmd`.

## Server core tests

Do not create a new standalone binary for server core code. There are two homes:

- **`test-libnxcore/`** links the real `libnxcore` (plus the same library set as
  `netxmsd`) and is for functions and classes that work without an initialized
  server. The test is in the wrong place if it needs the DB connection pool, the
  configuration cache, the user database, or loaded objects — such code hangs
  (`DBConnectionPoolAcquireConnection()` retries forever) or fails instead of
  being unit-testable, and stubbing core symbols is not an option because the
  library is linked, not compiled in. Add a `TestXxx()` entry function in a new
  `.cpp`, list it in both Makefiles, and call it from `test-libnxcore.cpp`.
- **`test-server/`** is a launcher that replaces `netxmsd`: it writes a
  `netxmsd.conf` into a scratch directory under `$TMPDIR`, creates a SQLite
  database with `nxdbmgr init` (found via `GetNetXMSDirectory(nxDirBin)`, so
  the tree must be installed), moves the client, tunnel and SNMP trap
  listeners to ports 147xx, puts the web API on loopback port 14708 (without the
  `webapi.nxm` module, so only core routes and routes registered by a test exist),
  disables the local admin interface, then calls `LoadConfig()` / `Initialize()`,
  runs the test functions
  inside the live server, and calls `Shutdown()`. Tests create the objects they
  need through the normal object API after initialization rather than through
  SQL. `-D <level>` sets the server debug level (log goes to the work
  directory), `-k` keeps the work directory after a successful run; it is always
  kept after a failure.
  Collected data is written by a different background writer and into different tables
  depending on the database, so code that reads or writes collected data should also be run
  outside the default configuration. `-s` switches the database to a single data table
  (`SingleTablePerfData`), also with SQLite. `-d <file>` runs the tests on an external
  database: the file holds the `DBDriver` / `DBServer` / `DBName` / `DBLogin` / `DBPassword`
  lines of a server configuration file and is copied into the generated `netxmsd.conf`.
  `-t <type>` is passed to `nxdbmgr init` and is required with the PostgreSQL and ODBC
  drivers, where the type cannot be deduced from the driver name (`-t pgsql`, or `-t tsdb`
  for TimescaleDB; the extension must already be created in the database). The external
  database must be empty, because
  `nxdbmgr init` refuses an initialized one, and it is left initialized after the run.
  `nx-run-asan-binary` reads the driver name from the `-d` file and preloads that driver.
  The database comes from `nxdbmgr init` with default configuration, so the server
  runs with zoning enabled and objects created with `zoneUIN` 0 land in the default
  zone. For code with an `IsZoningEnabled()` branch, the zoning path is covered as is
  (`AssertTrue(IsZoningEnabled())` keeps it from silently switching). To cover the
  non-zoning path, clear `AF_ENABLE_ZONING` in `g_flags` around the case and set it
  again afterwards, so later tests still run with zoning (reference: decommission
  cases in `test-server/recommission.cpp`).

Both binaries need `@MICROHTTPD_CPPFLAGS@` / `-I$(MICROHTTPD_ROOT)/include`
because `nms_core.h` reaches `netxms-webapi.h`, which includes `<microhttpd.h>`.

For a **new test case in an existing binary**: add the `Test*()` function (new
`.cpp` if substantial, listed in that dir's `_SOURCES`), declare it in the
runner's `main()` file, and call it from `main()`.

Agent subagent unit tests compile the subagent's own `.cpp` files directly into
the test binary (see `agent/unit/entsoe/Makefile.am`) rather than linking a
built subagent — keep the `_SOURCES` list current when the subagent gains files.

## Conventions

- Any test that links objects into parent/child relations must unlink or delete
  them (`deleteObject()`) before returning. Parent/child lists are
  `SharedObjectArray` on both sides, so every linked pair is a `shared_ptr`
  cycle; objects still linked at exit are reported by LeakSanitizer as indirect
  leaks and break the `--enable-sanitizer` build (issue #3732). `CleanupObjects()`
  does not break these cycles, and LSan suppressions cannot target them without
  also masking real object leaks.
- When fixing a library bug, add or extend a case in the matching `test-lib*`
  binary.
