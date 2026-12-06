# Prometheus remote write receiver: request size and connection limits

## Overview

The Prometheus subagent's remote write receiver can be made to allocate memory without limit by any host that reaches its port (private/netxms#54):

- `HandleConnection` (`receiver.cpp`) buffers the whole POST body with no cap.
- `HandleWriteRequest` (`handler.cpp`) allocates the size that `snappy::GetUncompressedLength` declares (up to 4 GiB) before `RawUncompress` validates the data, and passes the length to `ParseFromArray` as `int`.
- libmicrohttpd runs with its default options: no idle timeout and no explicit connection limit.
- `ConnectionData` is freed only on the 405, 404 and final-call paths, so a sender that disconnects or times out mid-upload leaks its buffer.

The default listen address is 127.0.0.1, so the exposure needs `Address` set to a non-loopback address or a proxy in front of the port.

The fix caps the received and decoded size with one parameter, answers 413, bounds connections and idle time, and moves per-request cleanup to the MHD completion callback.

Out of scope: authentication and TLS on the receiver (a separate decision); the memory a parsed protobuf object uses beyond its wire size (cannot be bounded with a fixed factor without measurement; the decoded-size cap and the single-threaded handler limit it).

## Decisions

- **Reject mechanics (approach A).** The header call (`*conCls == nullptr`) answers 405, then 404. When `Content-Length` is above the limit, it answers 413 at once only if the request carries `Expect: 100-continue` (the client waits, so no body is in flight). Otherwise, and for a body that goes over the limit while it arrives (chunked, or more bytes than declared), the body is discarded as it arrives and the final call answers 413.
  - Why not always early: MHD closes the connection after a header-call response to a POST; with unread body bytes in the socket the kernel sends a TCP RST, and the client can lose the 413 and see a transport error. Prometheus (Go `net/http`) sends the body at once without `Expect`, so it would retry instead of dropping the batch (user decision after the plan review; Codex considered the early 413 safe). Draining costs bandwidth, not memory.
  - 405/404 stay on the header call even without `Expect`: a lost status there only affects a misconfigured sender, and today's 405/404 runs on the second call, which may already carry upload data, when MHD does not accept a response. MHD rejects `MHD_queue_response` during upload-data calls (Codex checked 0.9.66 and 1.x sources), so a response can only be queued on the header call or the final call.
  - Ruled out: closing the connection (`MHD_NO`) on overflow. Prometheus retries transport errors and 5xx with backoff and drops a batch on 4xx (429 only with `retry_on_http_429`), so an aborted connection makes the sender resend the same oversized batch. 413 makes it drop the batch.
  - Ruled out: pre-sizing the buffer from `Content-Length`.
- **One parameter `MaxRequestSize`** (bytes, default 16777216 = 16 MiB, valid 1..INT_MAX) caps both the received body and the declared decoded size. 16 MiB leaves room for senders that build multi-MB batches by default (vmagent, the OTel exporter). Codex proposed 4 MiB; the user chose 16 MiB. INT_MAX as the upper bound makes the narrowing to the `int` length of `ParseFromArray` safe.
- **Standard accessor.** `MaxRequestSize` is read with `Config::getValueAsUInt64`, as every other agent parameter is, plus the range check. `_tcstoul` accepts a numeric prefix, so `16MiB` is read as 16 bytes; the README states the unit. Codex wanted a strict parser; the user declined.
- **`MaxConnections`** (default 64, read with `getValueAsInt` and must be > 0, so `-1` is rejected rather than wrapping to 4294967295) is configurable: the number of parallel requests depends on the senders (Prometheus: up to 50 shards per queue by default). The idle timeout is hardcoded at 30 s, the same as Prometheus's own `remote_timeout`. MHD's timeout is an inactivity timeout, so a slow but progressing upload is bounded only by `MaxRequestSize`.
- An invalid `MaxRequestSize` or `MaxConnections` is logged and fails `SubagentInit`, as `Port = 0` does now.
- **Status codes.** `HandleWriteRequest` returns an HTTP status: 400 for unreadable length, corrupt snappy data or invalid protobuf; 413 when the declared decoded size is above the limit (checked before allocation); 500 when allocation fails (the sender retries); 200 on success.
- **Cleanup in `MHD_OPTION_NOTIFY_COMPLETED`** (pattern: `RequestCompleted` in `src/server/core/webapi.cpp`). MHD calls it for every request whose access handler ran, including requests answered on the header call (then `*conCls` is null) and aborted ones. A socket closed before any handler call gets no callback and holds nothing. The handler itself no longer frees anything.
- `MemRealloc` (C++ template in `nms_common.h`) frees the old block when it fails. A failed buffer growth sets the pending status to 500 and drains the rest; today the code copies into the unchecked result.
- No null check after `MemAllocStruct` (a small calloc; the code base does not check these). No special handling of a request with both `Transfer-Encoding` and `Content-Length`: MHD resolves the framing, and the byte cap applies regardless of headers.
- 413 is written as `MHD_HTTP_CONTENT_TOO_LARGE`, with a fallback define for older MHD headers that only have the deprecated names. Both `handler.cpp` and `receiver.cpp` use it, so the define goes where both see it (`prometheus.h`), not into `receiver.cpp` only.
- **Tests.** A new unit test binary `test-unit-prometheus` in `tests/agent/unit/prometheus`, built with autotools and MinGW. It compiles `handler.cpp`, `receiver.cpp`, `printer.cpp` (`HandleWriteRequest` references `PrintWriteRequest`) and the generated protobuf sources, links libnxagent (the `AgentPushParameterData*` functions are dllimport on Windows; extcheck links libnxagent the same way) and libnetxms, and defines only an empty `GetMetricMappings`. It runs its own protoc step (input and `--proto_path` in the subagent source directory, output in the test's own `generated/`), so a direct build of the test directory does not depend on the subagent having built first; the test's include path has the test directory itself first (`-I.` on MinGW) so `prometheus.h`'s `"generated/remote.pb.h"` resolves there when the subagent has not generated it. Compile flags mirror `prometheus_la_CPPFLAGS` (`PROTOBUF_CPPFLAGS` can carry `-DGOOGLE_PROTOBUF_NO_RTTI`). Both copies come from the same `.proto` with the same protoc, so the subagent's `generated/` that `prometheus.h` may pick up first in an in-tree build has the same content.
- **Abseil link for the test executable.** With protobuf 22+, generated `.pb.cc` code references Abseil symbols (`ABSL_DCHECK` in a debug build). The subagent links only because a libtool module may leave symbols undefined; an executable cannot, and `configure.ac` has no `ABSEIL_LIBS` (`PROTOBUF_LIBS` is `-lprotobuf` only). Checked: linking the generated code with `-lprotobuf` fails on this Mac without `-DNDEBUG`. In the prometheus block of `configure.ac`, take `pkg-config --libs protobuf` into a new substituted variable that only the test uses; fall back to `PROTOBUF_LIBS`. pkg-config is looked up on this path itself (the only `AC_PATH_PROG(PKG_CONFIG)` is inside the MongoDB block), with `PKG_CONFIG_PATH` pointing at the `--with-protobuf` prefix first, so another installed protobuf cannot supply the flags. MinGW is not affected: the subagent DLL already links fully with `-lprotobuf`.
- **MinGW build order.** `TESTS_DIRS` depend only on `LIBS`, but the test links `-lnxagent` from `src/agent/libnxagent` (in `AGENT_DIRS`). The new test is listed only when `BUILD_AGENT` is set and gets an explicit prerequisite on `src/agent/libnxagent`. extcheck has the same missing edge; it gets the same prerequisite in the same change.
- No GitHub workflow or Woodpecker pipeline configures `--with-prometheus`, so CI does not run the new test. It runs in builds configured with `--with-tests --with-prometheus` and in the MinGW test build.
- **Branches.** Master first, then cherry-pick to stable-7.0 (the Prometheus directory and `tests/agent/unit` are identical there). Commit subjects reference a public GitHub issue with neutral wording ("Prometheus remote write receiver has no request size limit") and the 7.0.x milestone; it must be filed before the first commit. The commit subjects in this plan use `#ISSUE` until then.

## Verification

Once per fresh worktree (including the stable-7.0 backport): `./init-source-tree` (generates `build/netxms-build-tag.h` and runs autoreconf); after task 1 changes `configure.ac` and adds a `Makefile.am`: `./reconf`. Then configure with `--with-agent --with-tests --with-prometheus --enable-debug` (debug, so the Abseil link is exercised), then a top-level `make -j8` (subdirectory builds do not build libnetxms/libnxagent). Gate for every task:

```bash
make -j8 -C src/agent/subagents/prometheus   # main.cpp is not in the test binary; this catches SubagentInit/StartReceiver breakage
make -j8 -C tests/agent/unit/prometheus
tests/agent/unit/prometheus/test-unit-prometheus
```

The leak case of task 3 detects a regression only in an `--enable-sanitizer` build; one such run is part of task 3's gate.

The MinGW build (`mingw32-make -f Makefile.w32 test` with `BUILD_TESTS=1`) is checked where a Windows build environment is available; otherwise it is listed under Post-Completion.

## Tandem

| Task | Writer | Reviewer |
|---|---|---|
| 1 | codex | claude |
| 2 | claude | codex |
| 3 | claude | codex |

## Implementation Steps

### Task 1: Unit test binary for the Prometheus subagent

Layers: agent subagent tests, build system (autotools, MinGW), test suite runners.

Creates the test binary with cases against the current behaviour, so later tasks only add cases. The five places from `tests/CLAUDE.md` plus the Prometheus-specific build needs: protoc rules (autotools `BUILT_SOURCES` as in the subagent `Makefile.am`; MinGW rules, `.SECONDARY` and the order-only prerequisite on the generated headers as in the subagent `Makefile.w32`), a `.cc` object rule in `build/tool-common.mk` (it has only `.cpp` and `.c`; same rule as `subagent-common.mk`), and protobuf and snappy DLL directories in `TEST_DLL_PATH` of the top-level `Makefile.w32`. `prometheus` is appended to `AGENT_UNIT_TESTS` in the configure block that enables the subagent and in the `--with-dist` list, without a duplicate when both are set. On Windows the test calls `WSAStartup` after `InitNetXMSProcess`.

- [x] `tests/agent/unit/prometheus` with `Makefile.am`, `Makefile.w32` and `main.cpp` builds and links on autotools
- [x] wired into `configure.ac` (enable block, `--with-dist` list, `AC_CONFIG_FILES`), `netxms-test-suite.in`, `netxms-test-suite.cmd`, top-level `Makefile.w32` (`TESTS_DIRS`, `TEST_DLL_PATH`) and `build/tool-common.mk`
- [x] `.gitignore` lists the test binary and its `generated/`; `Makefile.am` has `EXTRA_DIST = Makefile.w32` and the generated sources as `nodist_`
- [x] the Abseil link variable in `configure.ac`; MinGW `BUILD_AGENT` gating and the `src/agent/libnxagent` prerequisite for the new test and extcheck
- [x] test cases: a valid snappy-compressed `WriteRequest` is accepted by `HandleWriteRequest`; corrupt snappy data with a small declared length (valid length header, broken body) is rejected
- [x] the test directory builds before the subagent has generated its protobuf sources (clean subagent `generated/`)
- [x] `make dist` from a `--with-dist` configure includes the test sources and `Makefile.w32`
- [x] test binary passes

Verified on macOS arm64 with a debug top-level build, both Task 1 cases, and an independent `--with-dist` tarball. The test binary also built and ran before the subagent generated its protobuf headers. The MinGW makefile dry run covered generation, compilation and linking commands. A native Windows run remains under Post-Completion.

Commit: `added unit tests for Prometheus subagent remote write handler (issue #ISSUE)`

### Task 2: MaxRequestSize and decoded-size cap in the write handler

Layers: agent subagent (`main.cpp`, `receiver.cpp` start-up and final call, `handler.cpp`, `prometheus.h`), README, tests.

`HandleWriteRequest(data, size, maxDecodedSize)` returns the HTTP status from Decisions and checks the declared decoded size before `MemAlloc`. `SubagentInit` reads and validates `MaxRequestSize`; `StartReceiver` takes the limit and keeps it in a file-static next to `s_endpoint`; the final call of `HandleConnection` answers with the returned status. The receive-side cap comes in task 3, so after this task an oversized decoded size is rejected but the body buffer is still unbounded.

- [x] declared decoded size above the limit gives 413 without allocating it; malformed input gives 400; allocation failure gives 500
- [x] `MaxRequestSize` read with the standard accessor, outside 1..INT_MAX fails init with an error log; startup log shows it
- [x] README "Receiver Options" documents `MaxRequestSize` (unit: bytes, default, 413 is not retried by the sender)
- [x] task 1's boolean assertions become exact status assertions
- [x] test cases: declared decoded size exactly at the limit is accepted; limit + 1 gives 413; corrupt snappy and invalid protobuf give 400; valid request gives 200
- [x] test binary passes

The README describes only the decoded-size cap; task 3 extends `MaxRequestSize` to the received body and updates the README text.

Commit: `Prometheus remote write receiver checks decoded request size before allocation; new subagent parameter MaxRequestSize (issue #ISSUE)`

### Task 3: Bounded request reception, connection limits and cleanup in the receiver

Layers: agent subagent (`receiver.cpp`, `main.cpp`, `prometheus.h`), README, tests.

Implements the receive side of approach A: 405/404 on the header call, 413 there only with `Expect: 100-continue` (otherwise an oversized `Content-Length` starts draining at once), `ConnectionData` with a pending status (0 = accepting, 413 or 500 = draining) instead of a flag, overflow check written as `chunk > limit - used` so the addition cannot overflow, buffer capacity never above the limit, checked `MemRealloc`, completion-callback cleanup, `MHD_OPTION_CONNECTION_LIMIT` from `MaxConnections` and a 30 s `MHD_OPTION_CONNECTION_TIMEOUT`. The three copies of the build/queue/destroy response code become one static helper. The test starts the receiver on 127.0.0.1 with a small limit, trying a bounded range of ports upward from a fixed base until `StartReceiver` succeeds (a successful bind owns the port, so no probe race and no API change) and failing with the tried range otherwise, and talks raw HTTP over a socket with every read bounded by a timeout. It calls `StopReceiver` before exit and between starts (`s_daemon` is file-static).

- [x] `MaxConnections` read and validated (> 0, invalid fails init), passed to MHD with the hardcoded idle timeout; startup log shows it
- [x] a request body can never make the buffer exceed `MaxRequestSize`; the completion callback frees per-request state for completed, early-answered and aborted requests
- [x] README documents `MaxConnections` and the 30 s idle timeout
- [x] README states that `MaxConnections` x `MaxRequestSize` is the ceiling on retained upload-buffer memory (the decoded copy and parsed protobuf objects come on top, one request at a time), and that a request still progressing is bounded by size, not by time
- [x] test cases, each with its own failure signal:
  - `Content-Length` = limit + 1 with `Expect: 100-continue`, headers only: the first status read is 413 (early rejection)
  - `Content-Length` = limit + 1 without `Expect`, body sent at once (as Prometheus does): the client reads 413 after the body
  - same, but the last body byte is withheld: a bounded poll sees no status yet (proves the drain path, not an early answer); after the last byte, 413
  - chunked, no `Content-Length`, each chunk within the limit, using a fixture that the handler alone would answer with 200 or 400 under the same limit (so only the receive-side check can produce 413): one request ending at exactly limit + 1, and one that sends further chunks after crossing the limit; both get 413
  - valid `WriteRequest` exactly at the limit on the wire, whose decoded size is not above its compressed size (snappy literals): exactly 200
  - wire size below the limit, declared decoded size above it: 413 reaches the client (final-call forwarding of the handler status)
  - body-bearing GET and wrong path with `Expect: 100-continue`: 405 and 404 as the first status, before any body is sent
  - empty POST: 400
  - disconnect after `100 Continue` on an accepted incomplete upload (proves the request context exists): the receiver still serves the next request; no leak in the sanitizer run
- [x] test binary passes

⚠️ Leak gate: LeakSanitizer is not supported on macOS, so the leak case was checked with the macOS `leaks --atExit` tool on a copy of the test binary relinked to the build-tree dylibs: 0 leaks with the change, 12 leaks (848 bytes) with `MHD_OPTION_NOTIFY_COMPLETED` removed. A Linux `--enable-sanitizer` run is still open (Post-Completion).

➕ Mutation check of the receiver cases: always-early 413, removed receive-side overflow check, `>=` instead of `>` in it, and a removed `Content-Length` check each make a distinct test fail.

Commit: `Prometheus remote write receiver limits request size, number of connections and idle time; new subagent parameter MaxConnections (issue #ISSUE)`

## Post-Completion

- File the public GitHub issue before the first commit and replace `#ISSUE`; link the commits from private/netxms#54.
- Cherry-pick the three commits to stable-7.0 in a separate worktree; build and run `test-unit-prometheus` there.
- MinGW build and test run (`BUILD_TESTS=1`) if no Windows environment was available during implementation.
- Linux `--enable-sanitizer` run of `test-unit-prometheus` (the disconnect case under LeakSanitizer).
- Manual check against a real Prometheus with `remote_write` pointed at the agent: batches are accepted with the default limit; with `MaxRequestSize` below the batch's wire size (so the `Content-Length` path is used), the agent answers 413 and Prometheus logs a non-recoverable error and drops the batch instead of retrying.
- Manual cases (the test binary does not compile `main.cpp`): `MaxRequestSize` = 0, 2147483648 and -1, and `MaxConnections` = 0 and -1, each fail subagent init with a log line; defaults appear in the startup log; with `MaxConnections` = 2, a third connection gets no HTTP service while two are held open, and gets it after one is released (TCP connect alone can succeed through the listen backlog); an idle connection is closed after 30 s.
- Verified by review only (no deterministic test without allocation instrumentation): the decoded-size check precedes `MemAlloc`; the buffer capacity never exceeds the limit; `MemAlloc` and `MemRealloc` failures give 500.
