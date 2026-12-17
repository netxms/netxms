---
worth: later
where: src/server/core/session.h
added: 2026-12-17
---
# MAX_DCI_LIST_REQUEST_SIZE comment names a removed request

On master the comment says "a single DCI copy, last values or active thresholds request". The active
thresholds request was removed by `efb31e0135`. The users of the constant are `copyDCI` and
`getLastValuesByDciId`. The text was moved verbatim from `session.cpp` by the session.cpp split, which
had to stay move-only. Change the comment to "DCI copy or last values request". `stable-7.0` already
has the correct text.
