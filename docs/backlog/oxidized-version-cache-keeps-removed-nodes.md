---
worth: later
where: src/server/oxidized/backups.cpp
added: 2026-12-09
---
# Oxidized version cache keeps entries of unregistered and deleted nodes

`s_versionCache` in the Oxidized module gets an entry for each node whose backups were listed or whose latest backup was
read (`FetchAndCacheVersionList`). Nothing removes an entry: not unregistration (`OxidizedDeleteDevice`), not "not found in
Oxidized" in validation, not node deletion. A long-running server that often replaces devices keeps the version metadata
(OID and timestamp per revision) of every removed node it ever listed, until restart.

Found by the revmux review of the #4201 branch (pre-existing, not changed by it). Open question that settles the value:
whether the growth matters in practice; an entry is a few dozen bytes per revision, so it takes many removed nodes with
long histories before it is noticeable.
