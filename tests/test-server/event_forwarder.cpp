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
** File: event_forwarder.cpp
**
** Tests for reporting of forward event action failures and for SNMP trap forwarder driver
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <efdrv.h>
#include <nxsnmp.h>
#include <testtools.h>

#define FORWARDER_NAME  L"EF Test Forwarder"

static Condition s_driverEntered(true);
static Condition s_driverRelease(true);

/**
 * Event forwarder driver that blocks until released by the test
 */
class BlockingEventForwarderDriver : public EventForwarderDriver
{
public:
   virtual bool forward(const Event& event, const TCHAR *recipient, const shared_ptr<NetObj>& source) override
   {
      s_driverEntered.set();
      s_driverRelease.wait(INFINITE);
      return true;
   }
};

/**
 * Driver factory
 */
static EventForwarderDriver *CreateBlockingDriver(json_t *configuration)
{
   return new BlockingEventForwarderDriver();
}

/**
 * Execute forward event action through event processing policy rule that matches given event. Returns ID of the event.
 */
static uint64_t ProcessEvent(uint32_t actionId, uint32_t eventCode, const shared_ptr<Node>& node)
{
   ObjectQueue<Event> queue(16, Ownership::False);
   AssertTrue(EventBuilder(eventCode, *node).post(&queue));
   Event *event = queue.get();
   AssertNotNull(event);

   json_t *json = json_object();
   json_t *events = json_array();
   json_array_append_new(events, json_integer(eventCode));
   json_object_set_new(json, "events", events);
   json_object_set_new(json, "flags", json_integer(RF_STOP_PROCESSING | RF_SEVERITY_INFO | RF_SEVERITY_WARNING | RF_SEVERITY_MINOR | RF_SEVERITY_MAJOR | RF_SEVERITY_CRITICAL));
   json_t *action = json_object();
   json_object_set_new(action, "id", json_integer(actionId));
   json_t *actions = json_array();
   json_array_append_new(actions, action);
   json_object_set_new(json, "actions", actions);
   EPRule rule(json, nullptr);
   json_decref(json);

   EventProcessingContext context{};
   AssertTrue(rule.processEvent(event, &context));

   uint64_t eventId = event->getId();
   delete event;
   return eventId;
}

/**
 * Read single integer from database
 */
static int QueryInteger(const wchar_t *query)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   AssertNotNull(hResult);
   int value = (DBGetNumRows(hResult) > 0) ? DBGetFieldLong(hResult, 0, 0) : -1;
   DBFreeResult(hResult);
   DBConnectionPoolReleaseConnection(hdb);
   return value;
}

/**
 * Get success flag from action execution log (-1 if there is no record)
 */
static int GetLoggedResult(uint64_t eventId)
{
   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT success FROM server_action_execution_log WHERE event_id=" UINT64_FMT, eventId);
   return QueryInteger(query);
}

/**
 * Get number of logged action execution failure events
 */
static int GetFailureEventCount()
{
   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT count(*) FROM event_log WHERE event_code=%u", EVENT_ACTION_EXECUTION_FAILURE);
   return QueryInteger(query);
}

/**
 * Check that number of logged action execution failure events reaches expected value and does not grow above it
 */
static void CheckFailureEventCount(int expectedCount)
{
   for(int i = 0; (i < 100) && (GetFailureEventCount() < expectedCount); i++)
      ThreadSleepMs(100);
   ThreadSleepMs(500);
   AssertEquals(GetFailureEventCount(), expectedCount);
}

/**
 * Test that forward event action is reported as failed when event is not accepted by forwarder
 */
void TestForwardEventAction()
{
   StartTest(_T("Forward event action - missing forwarder"));

   NewNodeData data((InetAddress()));
   shared_ptr<Node> node = make_shared<Node>(&data, 0);
   node->setName(L"EF Test Node");
   node->unpublish();   // Keep poll manager away from this node
   NetObjInsert(node, true, false);

   uint32_t actionId;
   AssertEquals(CreateAction(L"EF Test Action", &actionId), RCC_SUCCESS);
   json_t *json = json_object();
   json_object_set_new(json, "type", json_integer(static_cast<int>(ServerActionType::FORWARD_EVENT)));
   json_object_set_new(json, "isDisabled", json_false());
   json_object_set_new(json, "notificationChannelName", json_string_t(FORWARDER_NAME));
   json_t *oldValue = nullptr, *newValue = nullptr;
   AssertEquals(ModifyActionFromJson(actionId, json, &oldValue, &newValue), RCC_SUCCESS);
   json_decref(json);
   json_decref(oldValue);
   json_decref(newValue);

   int failureCount = GetFailureEventCount();
   AssertEquals(GetLoggedResult(ProcessEvent(actionId, EVENT_NODE_UP, node)), 0);
   CheckFailureEventCount(++failureCount);

   // Failure to forward action execution failure event is logged but does not generate next failure event
   AssertEquals(GetLoggedResult(ProcessEvent(actionId, EVENT_ACTION_EXECUTION_FAILURE, node)), 0);
   CheckFailureEventCount(failureCount);

   EndTest();

   StartTest(_T("Forward event action - queue overflow"));

   uint32_t savedQueueSize = ConfigReadULong(L"EventForwarders.MaxQueueSize", 1000);
   AssertTrue(ConfigWriteInt(L"EventForwarders.MaxQueueSize", 1, true));
   RegisterEventForwarderDriver(L"EFTestBlocking", CreateBlockingDriver);
   CreateEventForwarder(FORWARDER_NAME, L"", L"EFTestBlocking", nullptr);

   // First event is held by the driver, second one fills the queue, third one is dropped
   AssertEquals(GetLoggedResult(ProcessEvent(actionId, EVENT_NODE_UP, node)), 1);
   AssertTrue(s_driverEntered.wait(10000));
   AssertEquals(GetLoggedResult(ProcessEvent(actionId, EVENT_NODE_UP, node)), 1);
   CheckFailureEventCount(failureCount);
   AssertEquals(GetLoggedResult(ProcessEvent(actionId, EVENT_NODE_UP, node)), 0);
   CheckFailureEventCount(++failureCount);

   s_driverRelease.set();
   AssertTrue(ConfigWriteInt(L"EventForwarders.MaxQueueSize", savedQueueSize, true));
   AssertTrue(DeleteEventForwarder(FORWARDER_NAME));
   for(int i = 0; (i < 100) && IsEventForwarderExists(FORWARDER_NAME); i++)
      ThreadSleepMs(100);
   AssertFalse(IsEventForwarderExists(FORWARDER_NAME));
   AssertEquals(DeleteAction(actionId), RCC_SUCCESS);
   node->deleteObject();

   EndTest();
}

/**
 * Forward event to SNMP trap forwarder and return value of sysUpTime.0 from received trap
 */
static uint32_t ForwardAndGetUptime(const Event& event, const shared_ptr<Node>& node, SNMP_UDPTransport *receiver)
{
   AssertTrue(ForwardEventToForwarder(FORWARDER_NAME, event, L"", node));

   SNMP_PDU *pdu = nullptr;
   AssertTrue(receiver->readMessage(&pdu, 10000) > 0);
   AssertNotNull(pdu);
   AssertEquals(pdu->getCommand(), SNMP_TRAP);
   SNMP_Variable *v = pdu->getVariable(0);
   AssertTrue(v->getName().equals({ 1, 3, 6, 1, 2, 1, 1, 3, 0 }));
   AssertEquals(v->getType(), static_cast<uint32_t>(ASN_TIMETICKS));
   uint32_t uptime = v->getValueAsUInt();
   delete pdu;
   return uptime;
}

/**
 * Test that SNMP trap forwarder reports uptime in TimeTicks (hundredths of a second)
 */
void TestSnmpTrapForwarderUptime()
{
   StartTest(L"SNMP trap event forwarder - sysUpTime units");

   SOCKET s = CreateSocket(AF_INET, SOCK_DGRAM, 0);
   AssertTrue(s != INVALID_SOCKET);
   struct sockaddr_in addr;
   memset(&addr, 0, sizeof(addr));
   addr.sin_family = AF_INET;
   addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
   AssertEquals(bind(s, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)), 0);
   socklen_t addrLen = sizeof(addr);
   AssertEquals(getsockname(s, reinterpret_cast<struct sockaddr*>(&addr), &addrLen), 0);
   SNMP_UDPTransport receiver(s);   // Closes socket on destruction

   NewNodeData data((InetAddress()));
   shared_ptr<Node> node = make_shared<Node>(&data, 0);
   node->setName(L"EF Test Trap Node");
   node->unpublish();   // Keep poll manager away from this node
   NetObjInsert(node, true, false);

   ObjectQueue<Event> queue(16, Ownership::False);
   AssertTrue(EventBuilder(EVENT_NODE_UP, *node).post(&queue));
   Event *event = queue.get();
   AssertNotNull(event);
   event->expandMessageText();   // Done by event processor in normal event flow

   json_t *config = json_object();
   json_object_set_new(config, "hostname", json_string("127.0.0.1"));
   json_object_set_new(config, "port", json_integer(ntohs(addr.sin_port)));
   json_object_set_new(config, "version", json_string("2c"));
   CreateEventForwarder(FORWARDER_NAME, L"", L"snmptrap", config);

   // Uptime has one second resolution, so allow one second of rounding error on each side
   int64_t startTime = GetMonotonicClockTime();
   uint32_t uptime1 = ForwardAndGetUptime(*event, node, &receiver);
   ThreadSleepMs(3000);
   uint32_t uptime2 = ForwardAndGetUptime(*event, node, &receiver);
   uint32_t elapsed = static_cast<uint32_t>((GetMonotonicClockTime() - startTime) / 10);
   AssertTrue(uptime2 - uptime1 >= 200);
   AssertTrue(uptime2 - uptime1 <= elapsed + 100);

   delete event;
   AssertTrue(DeleteEventForwarder(FORWARDER_NAME));
   for(int i = 0; (i < 100) && IsEventForwarderExists(FORWARDER_NAME); i++)
      ThreadSleepMs(100);
   AssertFalse(IsEventForwarderExists(FORWARDER_NAME));
   node->deleteObject();

   EndTest();
}
