---
worth: yes
where: src/server/core/dcithreshold.cpp
added: 2026-12-28
---
# Threshold::check() comment names result codes that do not exist

The comment above `Threshold::check()` lists `THRESHOLD_REACHED`, `THRESHOLD_REARMED` and `NO_ACTION`. The method
returns `ThresholdCheckResult` values (`ACTIVATED`, `DEACTIVATED`, `ALREADY_ACTIVE`, `ALREADY_INACTIVE`,
`VALUE_CHANGED`). The comment also says that one non-match rearms the threshold, which ignores the deactivation
sample count. The comment of `checkError()` refers to it ("Return same values as Check()").

`DCTableThreshold::check()` already uses the current names. Surfaced in the review of PR #4354.
