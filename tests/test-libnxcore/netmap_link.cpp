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
** File: netmap_link.cpp
**
** Unit tests for handling of network map link configuration that is not a JSON object.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <netxms_maps.h>
#include <testtools.h>

/**
 * Link configurations that do not give JSON object
 */
static const char *s_invalidConfigs[] = { "[]", "[1,2]", "42", "\"text\"", "null", "{", "" };

/**
 * Create DCI descriptor with given ID
 */
static shared_ptr<DCObjectInfo> CreateDciInfo(uint32_t id)
{
   NXCPMessage msg;
   msg.setField(VID_DCI_ID, id);
   msg.setField(VID_OBJECT_ID, static_cast<uint32_t>(100));
   msg.setField(VID_DCOBJECT_TYPE, static_cast<int16_t>(DCO_TYPE_ITEM));
   return make_shared<DCObjectInfo>(msg, nullptr);
}

/**
 * Parse link configuration and check that it is an object with given number of data sources
 */
static void AssertConfigObject(const NetworkMapLink *link, size_t expectedDataSources)
{
   json_error_t error;
   json_t *config = json_loads(link->getConfig(), 0, &error);
   AssertTrue(json_is_object(config));
   AssertEquals(json_array_size(json_object_get(config, "dciList")), expectedDataSources);
   json_decref(config);
}

/**
 * Test data source update on link with configuration that is not JSON object
 */
static void TestDataSourceUpdate()
{
   StartTest(_T("Network map link - data source update with non-object configuration"));
   for(size_t i = 0; i < sizeof(s_invalidConfigs) / sizeof(s_invalidConfigs[0]); i++)
   {
      NetworkMapLink link(1, 10, 20, LINK_TYPE_NORMAL);
      link.setConfig(MemCopyStringA(s_invalidConfigs[i]));

      NetworkMapLinkContainer container(link);
      container.updateDataSource(CreateDciInfo(1001), L"%s", LinkDataLocation::CENTER, LinkDataDirection::FORWARD);
      container.addSystemDataSource(CreateDciInfo(1002), L"%s", LinkDataLocation::OBJECT1, LinkDataDirection::REVERSE);

      unique_ptr<ObjectArray<LinkDataSouce>> dataSources = container.getDataSource();
      AssertEquals(dataSources->size(), 2);
      AssertEquals(dataSources->get(0)->getDciId(), static_cast<uint32_t>(1001));
      AssertEquals(dataSources->get(1)->getDciId(), static_cast<uint32_t>(1002));

      container.updateConfig();
      AssertConfigObject(container.get(), 2);
   }
   EndTest();
}

/**
 * Test topology update of link with configuration that is not JSON object
 */
static void TestTopologyUpdate()
{
   StartTest(_T("Network map link - topology update with non-object configuration"));
   for(size_t i = 0; i < sizeof(s_invalidConfigs) / sizeof(s_invalidConfigs[0]); i++)
   {
      NetworkMapLink link(1, 10, 20, LINK_TYPE_NORMAL);
      link.setConfig(MemCopyStringA(s_invalidConfigs[i]));

      ObjLink src;
      src.object1 = 10;
      src.object2 = 20;
      src.type = LINK_TYPE_VPN;
      AssertTrue(link.update(src, false));

      json_error_t error;
      json_t *config = json_loads(link.getConfig(), 0, &error);
      AssertTrue(json_is_object(config));
      AssertEquals(json_object_get_int32(config, "style", 0), 3);
      json_decref(config);
   }
   EndTest();
}

/**
 * Network map link tests
 */
void TestNetworkMapLinkConfig()
{
   TestDataSourceUpdate();
   TestTopologyUpdate();
}
