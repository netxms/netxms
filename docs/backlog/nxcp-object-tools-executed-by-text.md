---
worth: later
where: src/server/core/session_agent.cpp (executeAction, executeSshCommand), session_tools.cpp (executeServerCommand), session_scripts.cpp (executeLibraryScript)
added: 2026-11-28
---
# NXCP object tools are executed by command text, so the server cannot mask their password fields itself

`executeAction`, `executeServerCommand`, `executeLibraryScript` and `executeSshCommand` receive command
text and input field values from the client, not a tool ID. The server cannot look up field types there,
so audit log masking relies on the list of masked fields sent by the client (`VID_NUM_MASKED_FIELDS`).
nxmc is the main sender of it. Table tools (`execTableTool`) and REST
`POST /v1/object-tools/{id}/execute` have the tool ID, so this item does not concern them.

Adding an optional `VID_TOOL_ID` to these commands gains little: a client that leaves out the list can
leave out the ID as well. The real fix is a command that executes a tool by ID, with command text and
field definitions taken from the database as REST does.

Unknown that decides this: whether running arbitrary text with only CONTROL on the object (no tool, no
tool ACL) is meant to stay in NXCP. If it is, these handlers and the client-supplied list remain next to
the new command, and execution by ID is worth doing only for tool ACL and audit, not for masking.
