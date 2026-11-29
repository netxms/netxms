---
worth: later
where: docs/internal/debug_tags.txt
added: 2026-11-29
---
# debug_tags.txt does not match the debug tags in the code

CONTRIBUTING.md and CLAUDE.md require new tags to be registered in this file, but nothing checks it, and it has
drifted in both directions. Found while building the debug tag list for the documentation (netxms-doc,
`tools/debug-tags-check.py --list` prints the tags that the server and the agent log, without EE).

- Many tags that are logged have no entry. About half of them have only a wildcard that says nothing about the
  tag (`ncd.*`, `ndd.*`, `dc.*`); the rest are not covered at all (`agent`, `ai.chat`, `cloud.connector`, `core`, `downtime`,
  `events`, `nxsl`, ...).
- Entries with no such tag in the code: `job.manager`, `node.poller`, `notification` (the code has `notifications`),
  `npe.tsre`, `nxsagent`, `obj.netmap` (`netmap`), `poll.node` (`obj.poll.node`), `portcheck`, `sa.wineventsync`
  (`wineventsync`), `topology.conn_history` (`topology.history`), `topology.ipv4` (`topology.ip`), `topology.layer2`
  (`topo.layer2`).
- Entries whose tag is only a macro that nothing uses: `ndd.moxa.edr`, `poll.routes`, `webapi.objtools`.
- `dload`, `housekeeper` and `otlp` are listed twice, `leef` has no description.

Unresolved: whether the file is still worth keeping. The documentation gets its own list, written from the log
calls and checked nightly against master, so the choice is between correcting this file and adding a check for it, or
removing it together with the rule to register tags there.
