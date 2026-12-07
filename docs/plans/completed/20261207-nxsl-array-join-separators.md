# NXSL Array.join() separators (issue #4217)

## Overview

`Array.join()` and `ArrayToString()` decide whether to add the separator by looking at whether the
output buffer is still empty. That rule loses separators after leading empty elements
(`["", "a", "b"].join(",")` gives `a,b`) and adds duplicates before nested containers
(`[[1,2],[3]].join(",")` gives `1,2,,3`).

After the fix, the separator goes between elements by index, and nested arrays and hash maps are
not accepted at all. A script that needs the contents of a hash map calls `.keys` / `.values` first.

Master only. There is no stable-7.0 backport.

## Decisions

- The separator goes before each element with index `i > 0`. Empty strings and `null` count as
  fields: `["", "a", "b"]` gives `,a,b`, `["", "", "b"]` gives `,,b`, and `[1, null, 2]` gives `1,,2`.
- An array or hash map element stops the script with `NXSL_ERR_TYPE_CAST` ("Cannot do automatic
  type cast"), in both `Array.join` and `ArrayToString`. Scalars and objects convert as today
  (`getValueAsCString`).
- Ruled out:
  - Flattening nested containers with the same separator, with or without empty containers
    counted as fields.
  - Showing nested containers in brackets.
  - Skipping nested containers.

  The user decided that `join` does not support nested containers at all.
- Implicit string conversion (`"" .. [1, [2, 3], %{...}]`) keeps its bracketed, recursive output
  without change.
- The non-bracketed path of `toString` has no caller after this change, so it is removed, not
  kept for C++ ABI compatibility. The libnxsl soname follows major.minor (`NETXMS_LIBRARY_VERSION`
  in `configure.ac`), so the ABI changes with each master release anyway. There are no callers
  outside libnxsl (server, agent, modules and `private/` were checked).

## Tandem

| Task | Writer | Reviewer |
|------|--------|----------|
| 1    | claude | codex    |

## Implementation Steps

### Task 1: Array.join and ArrayToString reject nested containers, separator by index

Layers: libnxsl (C++), `include/nxsl_classes.h`, NXSL tests. There are no changes in the server,
the client, the UI, WebAPI or the DB schema.

The new `int NXSL_Array::join(StringBuffer *stringBuffer, const TCHAR *separator) const` returns
`NXSL_ERR_SUCCESS` or `NXSL_ERR_TYPE_CAST`. The `join` method in `NXSL_Array::callMethod` and
`F_ArrayToString` call it and return the error. On an error they do not set a result.

`NXSL_Array::toString` and `NXSL_HashMap::toString` lose `separator` and `withBrackets` and become
`toString(StringBuffer *stringBuffer) const`: always bracketed, with the separator `", "` (the only
caller, `NXSL_Value::updateString`, always passes these values), and the condition `i > 0`. The
output does not change, because the opening bracket made the buffer non-empty, so in this path
the old condition was already `i > 0`.

Test notes:

- A hash map literal needs a quoted key (`{"a": 1}`). In `%{a:1}` the key `a` is a variable, and
  when it is unbound the VM raises `NXSL_ERR_KEY_NOT_STRING` before `join` runs.
- `T_EQ` binds tighter than `T_CONCAT`, so a bracketed check needs parentheses:
  `assert(("" .. [1, [2, 3], []]) == "[1, [2, 3], []]")` (as in `concat.nxsl`).
- An error check uses `try { ...; assert(false); } catch { assert($errorcode == 13); }`.

- [x] `join` and `ArrayToString` produce `,a,b`, `,,b`, `1,,2` and `""` (empty array) for the cases above; one case uses an object element and a non-comma separator (`[new InetAddress("192.0.2.1"), "x"].join("|")` gives `192.0.2.1|x`)
- [x] a nested array or a hash map element in `join` and in `ArrayToString` causes runtime error 13, also when the container is not the first element and when it is empty (`[1, [2]]`, `["a", {"k": 1}]`, `[[]]`, each through both entry points)
- [x] bracketed implicit conversion is unchanged, including both recursive branches of `NXSL_HashMap::toString` and the hash map separator (`[1, [2, 3], []]`, `("" .. [{"a": 1, "b": {"c": [2, 3]}}]) == "[{a=1, b={c=[2, 3]}}]"`; key order is insertion order)
- [x] the three-argument `toString` is gone from both classes and from `nxsl_classes.h`
- [x] cases added to `tests/test-libnxsl/arrays.nxsl`; the existing `ArrayToString` case in `strings.nxsl` still passes
- [x] gate: build with `--with-tests`, then run `tests/test-libnxsl/test-libnxsl tests/test-libnxsl` (the script directory argument runs the scripts from the source tree); it passes. `gethost.nxsl` runs between `arrays.nxsl` and `strings.nxsl` and needs public DNS. If DNS stops the suite, run `arrays.nxsl` and `strings.nxsl` with the freshly built `nxscript` and report the suite failure separately

## Post-Completion

- The NXSL reference documentation (separate netxms-doc repository) for `Array.join()` and
  `ArrayToString()` needs to say that nested arrays and hash maps cause a runtime error.
- Commit subject ends with `(issue #4217)`; the issue gets the master milestone.
