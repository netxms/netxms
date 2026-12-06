---
worth: yes
where: CLAUDE.md
added: 2026-12-07
---
# UTF-8 converter pattern in CLAUDE.md drops the last byte at exact fit

The CLAUDE.md "Strings" section recommends `tchar_to_utf8(value, -1, buffer, bufferSize - 1)` and then `buffer[bytes] = 0`. With `srcLen == -1` the converters (`ucs4_to_utf8` in `src/libnetxms/cc_ucs4.cpp`, and the UCS-2 one) write a terminator over `dst[dcount - 1]` when `dcount == dstLen`. So a value that fits exactly in `bufferSize - 1` bytes loses its last byte, and a final multi-byte character is split into invalid UTF-8.

Correct pattern: pass the explicit source length (`wcslen(value)`) into `bufferSize - 1`, then terminate with the return value. `ConfigReadStrUTF8` in `src/server/core/config.cpp` already uses it.

Fix the CLAUDE.md example, then audit the call sites that copied it. Candidates (not all are wrong: some buffers can never be filled exactly):

    grep -rnE "_to_utf8\([^;]*-1,[^;]*- 1\)" src include

Found in revmux round issue-4190/01-initial, while fixing the cached `ConfigReadStrUTF8` read.
