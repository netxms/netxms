/*
** NetXMS - Network Management System
** Copyright (C) 2026 Raden Solutions
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: epp_filter.cpp
**
** Tests for filtering script evaluation in event processing policy rules
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Check if event processing policy rule with given filtering script matches event. Rule has stop processing
 * flag and no actions, so EPRule::processEvent() returns true only when rule matches.
 */
static bool RuleMatches(const char *filterScript, Event *event)
{
   json_t *json = json_object();
   json_t *events = json_array();
   json_array_append_new(events, json_integer(EVENT_NODE_UP));
   json_object_set_new(json, "events", events);
   json_object_set_new(json, "flags", json_integer(RF_STOP_PROCESSING | RF_SEVERITY_INFO));
   json_object_set_new(json, "filterScript", json_string(filterScript));
   EPRule rule(json, nullptr);
   json_decref(json);

   EventProcessingContext context{};
   return rule.processEvent(event, &context);
}

/**
 * Test that failed filtering script does not make rule match
 */
void TestEPPFilterScriptFailure()
{
   StartTest(_T("EPP rule filtering script failure"));

   NewNodeData data((InetAddress()));
   shared_ptr<Node> node = make_shared<Node>(&data, 0);
   node->setName(_T("EPP Filter Test Node"));
   node->unpublish();   // Keep poll manager away from this node
   NetObjInsert(node, true, false);

   ObjectQueue<Event> queue(16, Ownership::False);
   AssertTrue(EventBuilder(EVENT_NODE_UP, *node).post(&queue));
   Event *event = queue.get();
   AssertNotNull(event);

   AssertTrue(RuleMatches("return true;", event));
   AssertFalse(RuleMatches("return false;", event));
   AssertFalse(RuleMatches("abort \"EPP test\";", event));
   AssertFalse(RuleMatches("import EppTestMissingModule4221; return true;", event));
   AssertFalse(RuleMatches("return (1 +;", event));
   AssertTrue(RuleMatches("// comment only", event));
   AssertTrue(RuleMatches("", event));

   delete event;
   node->deleteObject();

   EndTest();
}
