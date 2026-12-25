# Server Component (netxmsd)

## Exporting Functions for Modules

Server core is a shared library. External modules (e.g., `webapi/`, `jira/`, `ntcb/`) link against it. Any function or class defined in `core/` that needs to be called from a module must be marked with `NXCORE_EXPORTABLE` in its declaration (in the header under `include/`); exported variables use the same macro (`extern NXCORE_EXPORTABLE int g_var;`). Without this, the symbol is not visible to modules and linking fails at runtime.

When exporting a function for module use, also export the sibling functions declared alongside it in the same header group (unless clearly internal) — a module rarely calls exactly one function from a subsystem, and exporting the whole family up front avoids a churn of one-symbol export edits and rebuild/reinstall cycles later.

The converse also matters: a missing `NXCORE_EXPORTABLE` on a function declared in a server header can be deliberate. Leaving it off keeps the symbol reachable only from within core, which is how a security-sensitive primitive is restricted to a single call site — the linker enforces the rule instead of a comment. `ConsumeAuthenticationToken()` (`include/nms_users.h`) is the reference case: it is the sole spend point for single-use authentication tokens and is undecorated on purpose. Before adding the decoration to an undecorated declaration, check for a comment explaining why it is absent.

## String Handling

Server code is always built in Unicode mode. Use `L"..."` string literals and wide-character functions (`wcsncmp`, `wcslen`, etc.) directly. Do **not** use `_T()` / `TCHAR` / `_tcsncmp` wrappers in new server code — those are remnants from older versions that supported non-Unicode builds. The `_T()` abstraction is only needed in agent code and shared libraries that may be built in either mode.

For formatting into a `wchar_t *` buffer, use `nx_swprintf(buffer, size, L"...", ...)` rather than `swprintf()` / `_snwprintf()`: `%s` means `wchar_t*` on Windows but `char*` on glibc, and `nx_swprintf` normalizes `%s` to `wchar_t*` on both platforms. Same argument order as `swprintf`.

**Opaque pass-through blobs stay UTF-8.** When a string member is an opaque blob the server only stores and forwards without processing (XML/JSON configuration blobs like `Node::m_chassisPlacementConf`), declare it as UTF-8 `char*`, not `wchar_t*` — this avoids wide↔UTF-8 conversion on every DB and NXCP round-trip. Load with `DBGetFieldUTF8`, bind with `DB_CTYPE_UTF8_STRING`, use `setFieldFromUtf8String` / `getFieldAsUtf8String` on NXCP, and emit to JSON with `json_string()` directly (no conversion).

**Database text going straight to JSON** (AI tools, WebAPI handlers, `toJson()` methods) is read with `DBGetFieldUTF8(hResult, row, col, charBuffer, size)` and wrapped with `json_string()`, not read with `DBGetField()` into a `wchar_t` buffer and wrapped with `json_string_t()` — most databases store UTF-8 natively, so the wide round trip is two pointless conversions. Size the `char` buffer in UTF-8 bytes for the widest column it serves.

## Server Core Conventions

- **Polls on one object never overlap.** `pollerLock(name, output)` / `pollerUnlock()` (`nms_objects.h`) take a single object-wide `m_pollerMutex`; `name` only selects the `PollState` used for timing. The macros also install and clear `NetObj::m_pollOutputWriter` (`PollOutputWriter`, levels `PollOutputLevel::NORMAL` / `INFO` / `WARNING` / `FAILURE` — there is no `ERROR`, it collides with a Windows macro). Child objects polled under the parent's lock (`Interface`, `NetworkService`) set and clear the writer themselves. Poll output messages are single lines without a terminator. Shared forced-poll dispatch: `ValidateForcedPoll` / `ExecuteForcedPoll` / `PollTypeFromName` in `core/poll.cpp`.

- **Database API details.** There is no `DBIsNull()`: integer getters return 0 for NULL. `DBIsTableExist()` returns `DBIsTableExist_Found` / `DBIsTableExist_NotFound` / `DBIsTableExist_Failure` (1 / 0 / -1), so do not test it as a boolean. `Timestamp` holds milliseconds, and binding one with `DBBind` binds milliseconds.

- **Cache hot-path config, refresh on change.** For a `config` DB variable read on a hot path, cache it in a file-scoped static loaded at init and refresh it from `OnConfigVariableChange` (`core/config.cpp`) — do not call `ConfigReadInt`/`ConfigReadStr` on every use. Add an `else if` prefix-match branch dispatching to a per-subsystem handler (mirrors the existing OTLP/Syslog/SNMP/WindowsEvents branches); the config cache is updated before the handler runs, so a fresh `ConfigReadInt` inside it returns the new value. This keeps the variable runtime-tunable (`need_server_restart=0`).

- **Errors to clients are RCC codes, not strings.** When conveying an error or warning over NXCP, send a numeric `RCC_*` code — the client localizes it via `RCC.getText()`. Server-formed message strings cannot be translated client-side; keep messages generic (no node IDs baked in). Fatal errors go in `VID_RCC`; a non-fatal warning on a success response goes in a separate field (e.g. `VID_WARNING_RCC`). Adding a new RCC touches `include/nxcldefs.h`, the `RCC.java` mirror, and an `RCC_0NNN=` entry in `netxms-client-messages.properties`. To translate an agent `ERR_*` code, use `AgentErrorToRCC()` (libnxsrv) — don't hand-roll a switch. The inverse applies at *external* integration boundaries (OTLP export, webhooks): never emit internal numeric enum codes there — encode them as symbolic name strings (numeric identifiers like event/DCI/object IDs are fine as integers).

- **Range scans use the parallel primitives.** Never probe a multi-host IP range in a serial per-IP loop. Use `ScanAddressRangeICMP` (`core/discovery.cpp`), `TCPScanAddressRange` (libnxagent), `SnmpScanAddressRange` (libnxsnmp), or the high-level `CheckRange` wrapper (handles zone proxies and well-known ports/communities, coupled to `NetworkDiscovery.ActiveDiscovery.*` config) with a callback. The callback fires once per (IP, protocol) detection — aggregate by IP in your context if you need per-host records.

- **Console commands:** when adding or substantially rewriting a branch in `ProcessConsoleCommand()` (`core/console.cpp`, already >1000 lines), extract the logic into a dedicated `static void HandleXxxCommand(ServerConsole*, const wchar_t *arg)` defined earlier in the file. The branch body should be a one- or two-line call.

- **Object update from JSON (WebAPI `modifyFromJSON*` handlers):** when reading a scalar property into an object field, use the strict `json_object_update_*` helpers in `include/nxjson.h` instead of hand-writing the get/validate/cast block. Each returns `false` only when the property is present with an incompatible type — map that to `RCC_INVALID_ARGUMENT`; absent leaves the field unchanged:
  - `json_object_update_integer(json, "tag", &field)` — any integer field type; null = 0.
  - `json_object_update_boolean(json, "tag", &boolField)`.
  - `json_object_update_flag(json, "tag", BIT, &setFlags, &mask)` — collect bits for one trailing `updateFlags(setFlags, mask)`.
  - `json_object_update_string(json, "tag", wcharBuf, capacityChars)` / `json_object_update_string_utf8(json, "tag", charBuf, capacityBytes)` — fixed buffers; null/empty clear.

  These are strict (fail on wrong type) — distinct from the lenient coercing `json_object_get_*` getters. Keep blocks manual when the field has side effects, needs object-ID validation, targets a setter or `String`/`SharedString` member, or uses null-means-clear semantics — the helpers don't cover those.

- **No synthetic measurements in serialized state.** When emitting derived or aggregate fields (timer min/max/average, sample counts) to JSON or NXCP, gate them on an "observed at least once" predicate (`lastCompleted != TIMESTAMP_NEVER`, count > 0, a non-null timestamp). A default-constructed zero reads as a real "0 ms" measurement. Omit the key (or emit `json_null()`) instead; identity and status fields stay unconditional. Reference: `PollState::toJson()`.

- **Configuration import leaves existing ACLs alone.** When an import matches an existing entity by GUID and updates it, do not touch its stored access control list. Insert the default "Everyone" ACL row only on the branch that creates a new record. The unconditional delete-and-reinsert in `ImportObjectTool()` (`core/objtools.cpp`) is a bug to avoid copying, not a pattern to follow.

- **Audit subsystem for deferred actions.** Scheduled task create/update/delete is audited under `AUDIT_SYSCFG` for every handler type, including `Maintenance.*`. `AUDIT_OBJECTS` is written when the object itself changes, i.e. when the scheduled task executes. Generally: audit the scheduling under its configuration subsystem and the effect under the subsystem of the thing affected.

- **Zoning is on by default.** `Objects.EnableZoning` is `1` in `sql/setup.in`; the `false` fallback in `ConfigReadBoolean(L"Objects.EnableZoning", false)` only applies to a database without the row. With zoning on, address lookups go through the per-zone indexes (`Zone::m_idxNodeByAddr` / `m_idxInterfaceByAddr` / `m_idxSubnetByAddr`), not `g_idxNodeByAddr` / `g_idxInterfaceByAddr` / `g_idxSubnetByAddr`. Treat the `IsZoningEnabled()` branch as the primary path: when code branches on it, implement, review and test the zoning branch first. The non-zoning branch must not be the only one exercised.

- **User ID 0 is the system account.** It is normally disabled and used by server code to mean "system / no user session" (`checkAccessRights` grants everything, background AI chats run as 0). Per-user features (AI memory, preferences, history) may legitimately skip it — do not report that as a bug.

- **Object tool input fields.** `TOOL_TYPE_ACTION`, `SERVER_COMMAND`, `SERVER_SCRIPT`, `SSH_COMMAND`, `URL` and library-script execution expand input fields (via `expandText()` or NXSL `$INPUT`). The table tools expand them too: `TOOL_TYPE_SNMP_TABLE` into the column OIDs, `AGENT_TABLE` into the table name, `AGENT_LIST` into the list name, and all three into the table title. The title is returned to the client, so it is expanded from the masked copy (`BuildMaskedInputFields()`); the values sent to the agent or SNMP use the real ones. Where the tool ID is known (WebAPI execute, `execTableTool`) the mask comes from the tool definition (`GetObjectToolPasswordFields()`); a list of fields sent by the client is ignored there.

- **Buffers mirroring a column.** Size a C/C++ buffer that mirrors a `varchar(N)` column to exactly `N + 1`. The column is the canonical constraint; don't add speculative headroom (propose a schema change instead if the column is too narrow).

- **Use NetXMS utilities in module helper headers.** Server modules include `nms_common.h` / `nms_util.h` / `nms_core.h` through their main header, so a helper header included after them may use `IntegerToString`, `String`, containers etc. freely. The clangd LSP analyzing such a header in isolation reports `undeclared identifier` (the same false positive recurs in `nms_events.h` / `nms_core.h`); ignore it rather than rewriting to raw libc to make the header self-contained.

## NXSL Bindings

When an NXSL method accepts an argument that may be either an NXSL object or an integer ID, cast the object's data straight to the `shared_ptr` — don't extract the ID and re-resolve it via `FindObjectById`. The round-trip risks a spurious `nullptr` if the object becomes unreachable by ID while the script still holds it. Use `FindObjectById` only for the integer-ID branch:

```cpp
shared_ptr<Interface> peer;
if (argv[0]->isObject(L"Interface"))
   peer = *static_cast<shared_ptr<Interface>*>(argv[0]->getValueAsObject()->getData());
else if (argv[0]->isInteger())
   peer = static_pointer_cast<Interface>(FindObjectById(argv[0]->getValueAsUInt32(), OBJECT_INTERFACE));
```

`NXSL_Value::isFalse()` returns `true` for both `false` and `null`. To distinguish an explicit `false` from "no return value", check `isNull()` first.

## AI Subsystem Terminology

Use these terms consistently in code, prompts, UI strings and documentation:

- **AI assistant**: the interactive, user-facing actor (UI chat, chat bot session, one-shot query). It is the only actor that may ask the user questions.
- **AI operator**: a perpetual autonomous monitoring loop. One execution is a **cycle**.
- **AI task**: a scheduled job executed by the background assistant. One execution is a **run**.
- **Worker**: a child execution with its own context, started via `run-workers` by an assistant, operator or task. Workers run in parallel, run as the parent's user, inherit its origin, cannot ask questions, and cannot start other workers.
- **Tool** (`AITool`, `RegisterAITool`): anything the model can call. Do not call them "functions". **Agent tool**: a tool provided by a NetXMS agent.
- **Skill** (`AISkill`): domain instructions plus tools, either loaded into the current context (`load-skill`) or run in a worker.
- **Step**: one LLM round trip with tool calls (limits `AI.MaxInteractiveSteps` / `AI.MaxBackgroundSteps`).
- **Origin** (`AIChatOrigin` + origin ID): provenance of memory entries and AI messages.

"Agent" always means the NetXMS agent; never use "AI agent". Do not use "delegation" or "iteration" for AI concepts.

## AI Skill Texts

Skill prompts (`RegisterAISkill`, `skills/*.md`) and `AddAIAssistantPrompt` fragments reach both the AI assistant and MCP clients (as `skill://` resources and server instructions), so they say what to do, not how the chat does it:

- Never name chat-only tools: `load-skill`, `run-workers`, `get-session-info`, `ask-user-*`, `create-approval-request`. Write "load the `ssh` skill" or "get the operator's sign-off"; the chat system prompt maps these to tools (`s_signOffPrompt` in `core/ai_core.cpp`), MCP clients use their own mechanisms.
- Do not list a skill's own reference documents (skills registered as `<skill>:<document>`). `Chat::loadSkill` appends the list for the chat; the MCP module serves them as `skill://<skill>/references/<document>.md` and lists them in the generated `SKILL.md`.
- Skill and reference document names use lowercase letters, digits and single hyphens (at most 64 characters), descriptions are at most 1024 characters (Agent Skills specification). The MCP module skips skills that do not conform.
- Chat-only guidance (memory, sign-off) is added in the `Chat` constructor, not through `AddAIAssistantPrompt`.

## AI Tool Arguments

A point-in-time argument of an AI tool, and any time format a prompt or skill text describes, goes through `ParseTimestamp()` (libnetxms) and is documented with its full format set: relative `[+|-]N[s|m|h|d|w]`, `now`, UNIX seconds, ISO 8601 with `Z`, a UTC offset, or none (server local time). When a prompt advertises a narrower format than the consumer accepts, route the consumer through `ParseTimestamp()` instead of removing the format from the prompt; separate parsers are how AI history queries with relative times broke before. Check the real consumer (WebAPI handler, the web UI renderer of `netxms-viz` blocks) before changing a format description.

## AI Tool Results

A tool handler (`AIToolHandler`, `include/nxai.h`) returns `AIToolResult`: text plus a `failed` flag. The flag drives `isError` and the audit success flag for MCP calls, and `is_error` on tool results sent to Anthropic models.

- Success: return the text (`std::string`, literal, `JsonToString(...)`) - it converts implicitly.
- Failure: `return AIToolResult::error(text)` when the tool could not do what was asked - invalid or missing arguments, object not found, access denied, backend or agent error, refused action (including "already in requested state").
- When one return statement serves both outcomes, use `AIToolResult(text, failed)`.
- Not a failure: empty result or no data available, negative outcome of a check or test (connectivity probe reporting "connection refused"), failure of some elements of a bulk operation. A bulk operation is failed only when nothing succeeded.
- Never signal failure through the text. There is no `Error:` prefix convention, and consumers do not look for `{"error": ...}` in the output. Keep the text self-explanatory anyway - OpenAI-compatible providers get only the text.
- A helper that only builds an error string for several callers stays `std::string` (`EppFilterError`, argument validators returning an empty string for "valid"); the handler wraps it with `AIToolResult::error()`.
- The chat loop marks failed `role: "tool"` messages with an internal `is_error` key. OpenAI-compatible APIs can reject unknown message properties, so a new OpenAI-style provider builds its message list with `LLMProvider::buildMessageList()`, which removes the key.

## Network Device Drivers

Drivers live in `drivers/<vendor>/`; the interface is `include/nddrv.h`, the generic base implementation `libnxsrv/ndd.cpp`. Use `DECLARE_NDD_ENTRY_POINT(Class)` for a single driver, or `NDD_BEGIN_DRIVER_LIST` / `NDD_DRIVER(Class)` / `NDD_END_DRIVER_LIST` / `DECLARE_NDD_MODULE_ENTRY_POINT` for several drivers in one module. `isPotentialDevice()` returns a priority (0 = not supported); the highest-priority match wins.

Do **not** override `getHardwareInformation()` in a new driver when the device supports standard ENTITY-MIB — the generic driver already reads vendor/model/serial from it. Override only for devices that expose hardware info via a proprietary MIB or lack ENTITY-MIB support.

Firmware and operating system versions are reported by `getFirmwareInformation()` as a list of `FirmwareInfo`, never through `DeviceHardwareInfo::productVersion` (hardware revision only). The generic implementation reports `entPhysicalSoftwareRev` / `entPhysicalFirmwareRev` of the root entity without a platform; a driver that knows the platform overrides the method and adds entries with `AddFirmwareInfo()`, passing a platform ID from the registry in `libnxsrv/firmware.cpp`, the output of the matching `Normalize*FirmwareVersion()` function as version, and the device's own string as raw version. The name of an entry is the product name of the firmware ("RouterOS", "Junos OS") and is empty when there is none: clients label entries by role, so a placeholder like "Firmware" must not be passed as name. A device that reports the version of its only firmware in one SNMP object needs a one-line override calling `getFirmwareInformationFromSnmpObject()`; `ReadFirmwareVersion()` reads such an object for drivers that need more logic. When the version cannot be found where the driver expects it, fall back to the generic implementation (`NetworkDeviceDriver::getFirmwareInformation()`) instead of guessing. Return `false` only when the device could not be read: `true` with an empty list replaces the stored list with nothing. A new platform or version scheme needs vectors in `tests/data/vuln-schemes.json`. All sources of firmware information end in `Node::updateFirmwareInformation()`, which detects changes and posts `SYS_FIRMWARE_CHANGED`; nothing else writes `Node::m_firmware`.

A device that needs no code - identification by SNMP object ID, system description or probe OIDs, hardware and firmware information from fixed OIDs, health metrics from scalars and sensor tables - gets a device profile (JSON file in `contrib/device-profiles`) instead of a compiled driver. The `profile` driver module creates one driver per profile; format, metric vocabulary and test procedure are in [drivers/profile/README.md](drivers/profile/README.md). Profile drivers have priorities below 127 for vendor object IDs, so a compiled driver for the same device always wins. Metrics reported by any driver for a node are listed in internal table `Driver.Metrics`.

## Database Changes

Schema rules are in [sql/CLAUDE.md](../../sql/CLAUDE.md); upgrade procedures and the multi-branch backport procedure are in [tools/nxdbmgr/CLAUDE.md](tools/nxdbmgr/CLAUDE.md).
