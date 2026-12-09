---
worth: yes
where: src/client/nxmc/java/src/main/java/org/netxms/nxmc/modules/objecttools/views/ObjectToolResultView.java
added: 2026-12-09
---
# ObjectToolResultView restores ObjectContext.contextId from a key it never writes

`ObjectToolResultView.saveState` stores `contextObject.contextId`, but `restoreState` reads `object.contextId`,
so the `ObjectContext` held by a restored view gets contextId 0. The view's own contextId restores correctly
through `AdHocObjectView` (key `contextId`), and nothing reads `ObjectContext.contextId` after a restore, so
there is no user-visible effect today. Fix: read the key that `saveState` writes. Found during the plan review
for issue #4246.
