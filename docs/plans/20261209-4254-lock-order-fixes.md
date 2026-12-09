# Lock order fixes for GH 4254

## Overview

A Windows netxmsd 7.0.5.3 hung completely (syncer and poll manager "Not responding", client login stuck at "Synchronizing objects", event processor queue growing). The export-symbol stacks are consistent with a three-thread cycle on one node; matching object or lock addresses were not recovered:

- configuration poll: `Node::checkAgentPolicyBinding` holds the node's parent list read lock → `Template::checkPolicyDeployment` → `getAgentConnection` → `connectToAgent` → `clearFileUpdateConnection` → node `lockProperties()`;
- poll manager: `Node::lockForStatusPoll` holds node properties → `getCluster()` → parent list read;
- container auto-unbind: `NObject::deleteParentReference` waits for the parent list write lock.

`include/winrwlock.h` gives priority to waiting writers, so the second reader blocks and the properties/parent-list inversion becomes a deadlock. An audit of all parent list lock sites found more inversions of the same kind, some of them on every platform; this plan fixes those the user put in scope.

Approach (user decision): at each site, take a copy of the list (`shared_ptr` from `getParents()` / `getChildren()`) or read the value, release the lock, then call into other objects or take another lock. Ruled out: changing `winrwlock.h` to reader preference (writer starvation, global behaviour change in a maintenance branch, no help for the inversions that occur on every platform); a lock order checker (too large for a 7.0 fix).

## Decisions and scope

- Branches: master first, then a stable-7.0 backport. stable-7.0 `NetObj::publish` has no `pfOnObjectChange` module hook; the other lock scopes are the same.
- Stale results from a copy are accepted: a deployment queued from the old copy after a concurrent unbind's removal, or a removal queued after a concurrent bind's forced deployment, is corrected by the next configuration poll with a fresh inventory. No membership check is added to the queued policy jobs.
- `lockForStatusPoll` reads `getCluster()` before `lockProperties()` on every call, also for forced, deleted and disabled nodes. Because `Cluster::statusPoll` calls `lockForStatusPoll` under the cluster child list lock, the cluster loops land first (task 1), so no intermediate commit widens the member delete inversion.
- Out of scope, filed in task 5:
  1. IP change vs agent reconnect: `Node::modifyFromMessageInternal` holds node properties → `agentLock()`; `Node::connectToAgent` holds `m_agentMutex` → `clearFileUpdateConnection` → node properties. Two plain mutexes, every platform.
  2. Notifications from setters that hold properties: `NetObj::setModified` → `ClientSession::onObjectChange` (and on master the WebAPI `pfOnObjectChange`) → `checkAccessRights` → `getUserRights` → parent list read on an inherited ACL cache miss (`setHidden`, `setMgmtStatus`, `calculateCompoundStatus`).
  3. Relation lock nesting: `NetObj::deleteObject` holds the object's parent list write and takes each parent's child list write; `detachForClusterSync` nests the other way. `DataCollectionTarget::leaveMaintenanceMode` holds the node's child list read across `Interface::generateEventsAfterMaintenace` → `getParentNode` (interface parent list read), the reverse of deleting that interface. Child traversal with per-child ACL checks holds the parent's child list read and reads each child's parent list: `NetObj::getChildrenForNXSL`, `Node::getInterfacesForNXSL`, `NetObj::addChildNodesToList`, the `checkAccessRights` child loops in `chassis.cpp` and `rack.cpp`. Every platform.
  4. Custom attribute inheritance: `NObject::getCustomAttributeFromParent` / `checkCustomAttributeInConflict` hold the child's parent list read and take the parent's custom attribute mutex; `setInheritedCustomAttribute`, `deleteCustomAttribute`, `pruneCustomAttributes` hold the child's own attribute mutex while they read parents; propagation holds a child list write across child updates.
  5. Recursive `setMgmtStatus` holds the parent's child list read across `child->setMgmtStatus`, which can call back into the parent's status calculation; the generic `NetObj::enterMaintenanceMode` / `leaveMaintenanceMode` recursion has the same shape.
  6. `Cluster::statusPoll` sizes the resource tracking arrays from `m_dwNumResources` read without the properties lock and indexes them later under a separate lock acquisition; `Cluster::modifyFromMessageInternal` can replace the resource list in between (overrun or wrong attribution).
- `Node::findInterfaceByIP` is not changed (it still calls `Interface::hasIpAddress` under the node child list read).
- Commits are on the worktree branch, rebased on current `origin/master` before task 1 (the branch base is older than `8409fa2c1c`). Each commit subject ends with `(issue #4254)`.

## Verification

No test fixture can create these interleavings deterministically, and the user ruled out a timing-based stress test. Gates:

- One-time setup in the worktree: `./init-source-tree`; configure with a scratch prefix and no private extensions (`--prefix=<scratch> --with-sqlite --with-server --with-agent --with-client --with-tests --enable-debug --without-gui-client --disable-mib-compilation`, plus the Homebrew paths for OpenSSL, PCRE, libmicrohttpd, libssh, argon2 on macOS); `make -j10`; `make install`, which must succeed. On stable-7.0 `configure` has no `--disable-mib-compilation`; there only the MIB compilation install hook may fail, and the server, libraries and `test-server` must be installed.
- Per task: `make -j10 && make install`, then `NETXMS_HOME=<scratch> <scratch>/bin/netxms-test-suite`. The suite runs the installed `test-server`; the output must show the `test-server` run, and the new test cases of the task by name where it adds any, so an old binary or a skipped `test-server` cannot pass the gate. New test cases are registered in `tests/test-server/test-server.cpp`; a new source file goes into both `Makefile.am` and `Makefile.w32`.
- Review of each changed site: no relation lock is held across a call into another object's methods that take locks, and no properties lock is held across a relation list read.
- Before the stable-7.0 cherry-pick: GitHub Actions `build_and_test` green (Linux GCC with `-Wcast-function-type`; it runs the native suite only), a Windows build from the branch, and the Maven integration tests (`tests/integration`) against a server built from the branch.
- Manual cases in task 6.

## Implementation Steps

### Task 1: Cluster member loops

Server core: `src/server/core/cluster.cpp`.

`Cluster::statusPoll`, `Cluster::configurationPoll` and both `Cluster::collectAggregatedData` overloads iterate a `getChildren()` copy instead of holding the cluster child list read lock while they call into members. This breaks a cycle that occurs on every platform: `NetObj::deleteObject` of a member holds the member's parent list write lock and takes the cluster's child list write lock, while `statusPoll` holds the cluster child list read lock and calls the member's `lockForStatusPoll` → `getCluster()`. In `statusPoll` the copy is taken before `pollList` is built and sizes it (today the capacity reads the live list before the lock). `statusPoll` keeps ignoring the `lockForStatusPoll()` return value (cluster members normally return false) and polls the members it selected. `Cluster::enterMaintenanceMode` / `leaveMaintenanceMode` hold the same lock across `member->enterMaintenanceMode()`, which reaches `setModified` → `onObjectChange` → member parent list read: same cycle; these two loops also iterate a `getChildren()` copy (user decision).

In both `collectAggregatedData` overloads, `dco->matchClusterResource()` is replaced by a check against the collecting cluster, with the resource ID read once: `rid == 0 || (node->isDirectParent(getId()) && isResourceOnNode(rid, node->getId()))`. With a copy, a member can leave the cluster during the loop. The check holds at the moment `isDirectParent()` observes membership; a detach between that and `isResourceOnNode` or the value read can still count one sample, which is accepted. `Cluster::removeNode` does not clear the cached resource owner, so `isResourceOnNode` alone would still count the detached member. Membership is tested with `isDirectParent()` rather than `Node::getCluster()`, which returns only the first cluster parent: autobind can put a node in two clusters, and the collecting cluster may be the second one (revmux round 1). This covers aggregation of values already collected; `DCObject::isReadyForPolling()` still uses `matchClusterResource()` and the node's first cluster to schedule new samples. Other callers of `matchClusterResource()` are not changed. Temporary arrays are sized from the copy; the table merge index stays the ordinal among accepted values.

- [x] the cluster poll, aggregation and maintenance loops hold no child list lock while they call into members
- [x] aggregation checks the member's current cluster and the collecting cluster's resource owner
- [x] scratch build, install and installed native suite passed on macOS, including `test-server`; task 6 covers the manual cluster cases
- [x] commit ending with `(issue #4254)`

### Task 2: Policy binding and status poll scheduling

Server core: `src/server/core/node.cpp`.

`Node::checkAgentPolicyBinding`: after `getPolicyInventory()` succeeds, take one unfiltered `getParents()` copy of the node's parents and flatten it in its order: a template is added as is, a cluster is replaced in place by `cluster->getParents(OBJECT_TEMPLATE)`. Parents are not sorted by class, so this keeps today's order of queued deployments; duplicates stay. Both loops (removal of unbound installed policies via `hasPolicy`, deployment via `checkPolicyDeployment(self(), ap)`) use the flattened list with no relation lock held. This also removes a second path: the fallback `getAgentConnection` → `createAgentConnection` → `isPortBlocked` → `getParents()` could block on the thread's own read lock behind a waiting writer.

`Node::lockForStatusPoll`: `getCluster()` is evaluated before `lockProperties()`; the condition uses the saved result. The forced-poll branch keeps its behaviour.

- [x] `checkAgentPolicyBinding` uses one flattened template list for both loops; no relation lock held during `hasPolicy`, `checkPolicyDeployment` or `getAgentConnection`
- [x] `lockForStatusPoll` takes no relation lock while it holds properties
- [x] gate passes (order and convergence: task 6 cases)
- [x] commit ending with `(issue #4254)`

### Task 3: Publish and NXSL parent getters

Server core: `src/server/core/netobj.cpp`, `node.cpp`, `dctarget.cpp`. Scripting bindings: the getters back NXSL `parents` / `templates`.

`NetObj::publish`: under `lockProperties()` only `m_isUnpublished = false`. After the unlock, in the same order: `EnumerateClientSessions(... onObjectChange ...)`, then `CALL_ALL_MODULES(pfOnObjectChange, ...)`. The child loop (`child->publish()`) and the parent loop (`parent->markAsModified(0)`) iterate `getChildren()` / `getParents()` copies. Notifications now report the current state rather than the state at the flag write: `ClientSession::sendObjectUpdates` re-checks existence, deletion and rights at send time (not `isUnpublished()`), and the WebAPI `ObjectChangeSession::sendChanges` also re-checks `isUnpublished()`. `notifyClientsOnAccessChange` already calls the hook without the lock.

`Node::getParentsForNXSL`, `DataCollectionTarget::getTemplatesForNXSL`, `NetObj::getParentsForNXSL`: filter a `getParents()` (or `getParents(OBJECT_TEMPLATE)`) copy with the existing checks in the existing order: class filter, `isTrustedObject(m_id)` (Node and DataCollectionTarget versions only), `vm->validateAccess`, `createNXSLObject`. Result order stays the parent list order.

- [x] `publish` holds no properties lock during notifications and no relation lock during the child/parent loops
- [x] the three NXSL getters hold no relation lock during trust, access checks and object creation
- [x] `test-server` case: a node linked to two containers and two templates, and a container linked to two containers; `parents` / `templates` return the expected objects in parent list order for the node (`Node::getParentsForNXSL`, `getTemplatesForNXSL`) and the container (`NetObj::getParentsForNXSL`); a parent denied by `validateAccess` for a restricted test user (`NXSL_UserSecurityContext`, as in `nxsl_audit.cpp`) is left out (`tests/test-server/nxsl_parents.cpp`)
- [x] gate passes, new case shown by name
- [x] commit ending with `(issue #4254)`

### Task 4: Interface peer events, EtherNet/IP scan, subnet binding

Server core: `src/server/core/interface.cpp`, `node.cpp`.

`Interface::setPeer` (both overloads): copy the local MAC address and the first unicast IP address into locals while the function still holds properties, reading `m_macAddress` and `m_ipAddressList` directly (the getters lock `m_mutexProperties`, which is not recursive); post the events over a `getParents()` copy. Today the loop holds the parent list read lock and calls `getMacAddress()` (same interface's properties), while `Interface::setExpectedStateInternal` holds properties and reads the parent list. Event parameters stay the same.

`Node::confPollEthernetIP`: the interface address scan iterates a `getChildren(OBJECT_INTERFACE)` copy, so the 3000 ms probes and the `lockProperties()` for `m_eipAddress` run without the node child list lock (reverse order exists in `Node::modifyFromMessageInternal`, primary host name branch). Verified by review only unless an EtherNet/IP device is available (task 6).

`Node::checkSubnetBinding`: the initial address collection iterates a `getChildren(OBJECT_INTERFACE)` copy. The final scan uses a `getParents(OBJECT_SUBNET)` copy, which also keeps the subnets alive through unlink and recalculation (today the unlink list holds raw pointers after the unlock); the child list lock in the final scan is dropped because the scan only uses the address list prepared earlier. The bad-netmask event uses the interface reference found earlier for the same address instead of a second `findInterfaceByIP()` that is dereferenced without a null check.

- [x] `setPeer` holds no parent list lock while it reads interface properties
- [x] `confPollEthernetIP` and the two `checkSubnetBinding` scans hold no relation lock across properties of other objects or network probes; subnets in the unlink list are owned references
- [x] `test-server` case: a node with an interface address in subnet A, linked to subnet A and to a disjoint subnet B; after `checkSubnetBinding()` the node is still a child of A and A a parent of the node, and B no longer has the node as child nor the node B as parent (`tests/test-server/subnet_binding.cpp`)
- ➕ the test creates and links both subnets itself: `InetAddress::parse()` gives an IPv4 host address a /32 mask, and `createNewInterface()` creates a subnet only when `getHostBits() > 1`; the node's primary address is outside both subnets, so only the interface address can keep the correct binding
- [x] gate passes, new case shown by name
- [x] commit ending with `(issue #4254)`

### Task 5: File the follow-up issues

GitHub `netxms/netxms`, milestone 7.1.0, no customer names. One issue for each out-of-scope item under Decisions and scope, with the lock pair and the functions on both sides as listed there. Each draft, and the comment that adds the issue numbers to GH 4254, is reviewed with `/webrev` and posted only after the user's go-ahead.

- [x] follow-up issues filed; GH 4254 comment lists them: #4261, #4262, #4263, #4264, #4265, #4266, #4267

### Task 6: Manual verification

Test server built from the branch, debug tags `obj.relations` 7, `poll.autobind` 4, `agent.policy` 5, `poll.conf` 6, `poll.status` 6. Cases:

- Policy order: node with parents [cluster C, template A], where C has templates [B, A] and each template has one policy; a configuration poll schedules deployments in the order B, A, A (poller messages from `Template::checkPolicyDeployment`).
- Convergence: bind and unbind a template with agent policies and move the node in and out of an auto-bind container while configuration polls and scheduled status polls run (the poll manager calls `lockForStatusPoll()`; a forced status poll does not). After the queued per-node work finishes, run a configuration poll with a successful inventory and let its work finish. Run once ending bound and once ending unbound; the agent has exactly the policies of the final bindings.
- Cluster: scheduled status and configuration polls of a cluster, deletion of a member during them, enter/leave maintenance on the cluster.
- Cluster aggregation: an item DCI and a table DCI aggregated on the cluster and bound to a cluster resource count only the node that owns the resource. Detached member, for each overload: in a debugger, stop only the collecting thread in `Cluster::collectAggregatedData` after the member DCI is obtained and before the resource check, remove the owning node from the cluster on another thread (the cached resource owner stays), resume, and check that its sample is not counted.
- NXSL `$node->parents`, `$node->templates`, `$container->parents` return the same objects as before the change.
- Publish: a client and a WebAPI object change subscriber (`Module=webapi`) receive the new object, its child and the parent update when an object with a child is created and published; login object sync works meanwhile.
- Peer change: `Interface.setPeer` from NXSL posts one `SYS_IF_PEER_CHANGED` per parent node with the local MAC and IP and the remote interface fields. The access point overload is reached only from `Node::topologyPoll` with a discovered AP (remote interface fields are the AP ID, index 1, name eth0); run it if an AP is available, otherwise note it as not exercised.
- EtherNet/IP alternate address scan (failed primary probe, no explicit EtherNet/IP address, no proxy, a responding alternate interface address) selects the alternate address, or the result notes that the environment could not exercise it.

- [x] all cases pass or are noted as not exercised; results recorded in this plan
- ⚠️ tandem run results, on a disposable SQLite server from the scratch prefix (loopback, WebAPI on 18000):
  - Publish, WebAPI subscriber: a script created a container with a child container and two nodes; the `/v1/objects/changes/stream` WebSocket received the new container, its child, the parent service root, both nodes, their fake interfaces and the new subnet. Passed.
  - Peer change: `Interface.setPeer` between the two fake interfaces posted one `SYS_IF_PEER_CHANGED` per parent node (both directions); parameters had the local first IP (192.0.2.1) and the remote node, interface ID, index, name and IP (192.0.2.2), swapped in the reciprocal event. Passed, except that both fake interfaces have MAC 00:00:00:00:00:00, so the run shows the MAC fields are present but cannot tell local from remote MAC selection.
  - NXSL `parents` on a node created by the script returned its subnet and container. Passed (order and access filtering are in `nxsl_parents.cpp`).
  - NXCP login object sync: a Java client (7.1-SNAPSHOT jars from the local Maven cache) logged in on the client port and `syncObjects()` returned 149 objects, including the container, child and both nodes created by the script. Passed.
  - Policy order: with a scratch `nxagentd` on the management node (agent port 14750), templates A and B with one agent configuration policy each, cluster C bound to B then A, the node added to C and A applied directly, a configuration poll printed "Scheduling deployment policy pol-B from template manual-tB", then pol-A from manual-tA twice. Order B, A, A. Passed.
  - Convergence, partial (sequential, not concurrent with polls): after that poll the agent had both policies; after removing A from the node and the node from C, the agent had no policies after the next configuration poll. Concurrent bind/unbind during polls was not run.
  - Cluster smoke, partial: configuration and status poll of a cluster with two members, enter and leave maintenance on the cluster, five status polls in a second thread while one member was deleted; all completed, no watchdog "Not responding". The order of delete and polls was not controlled.
- Not exercised: cluster aggregation with resource-bound DCIs (item and table) and the detached-member debugger case (needs a cluster with resources and collected DCI values), concurrent bind/unbind convergence. Hardware-dependent, not exercised: AP peer overload (needs a discovered access point), EtherNet/IP alternate address scan (needs an EtherNet/IP device). Linux CI, Windows build and Maven integration tests are open before the stable-7.0 cherry-pick.

## Post-Completion

- Backport to stable-7.0: cherry-pick the task commits; in `NetObj::publish` there is no `CALL_ALL_MODULES(pfOnObjectChange, ...)` to move. Run the gate there.

## Tandem

| Task | Writer | Reviewer |
|---|---|---|
| 1 | codex | claude |
| 2 | claude | codex |
| 3 | claude | codex |
| 4 | claude | codex |
| 5 | claude (drafts only; the user posts) | codex |
| 6 | claude (cases this machine allows; the rest reported as not verified) | codex |
