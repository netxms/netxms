/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Victor Kirhenshtein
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
** File: traffic.cpp
**
**/

#include "webapi.h"
#include <traffic-connector.h>

/**
 * Handler for GET /v1/traffic-connectors
 */
int H_TrafficConnectors(Context *context)
{
   json_t *output = GetTrafficConnectorsAsJson();
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Convert result code of traffic data query to HTTP response code. Returns 0 on success.
 */
static int TrafficQueryResultToHttpCode(Context *context, uint32_t rcc)
{
   switch(rcc)
   {
      case RCC_SUCCESS:
         return 0;
      case RCC_ACCESS_DENIED:
         return 403;
      case RCC_INVALID_ARGUMENT:
         context->setErrorResponse("Invalid host key or instance");
         return 400;
      case RCC_INCOMPATIBLE_OPERATION:
      case RCC_NOT_IMPLEMENTED:
         context->setErrorResponse("Not supported by traffic connector of this object");
         return 400;
      case RCC_DCI_NOT_SUPPORTED:
         context->setErrorResponse("Metric is not supported");
         return 404;
      case RCC_NO_SUCH_INSTANCE:
         context->setErrorResponse("No such host");
         return 404;
      default:
         context->setErrorResponse("Cannot read data from traffic analyzer");
         return 502;
   }
}

/**
 * Find object referenced by request and check read access. Returns nullptr and sets *httpCode on failure.
 */
static shared_ptr<NetObj> GetTrafficQueryObject(Context *context, bool observationPointOnly, int *httpCode)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(L"object-id");
   if (objectId == 0)
   {
      *httpCode = 400;
      return shared_ptr<NetObj>();
   }

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
   {
      *httpCode = 404;
      return shared_ptr<NetObj>();
   }

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
   {
      *httpCode = 403;
      return shared_ptr<NetObj>();
   }

   if (observationPointOnly && (object->getObjectClass() != OBJECT_OBSERVATIONPOINT))
   {
      context->setErrorResponse("Object is not an observation point");
      *httpCode = 400;
      return shared_ptr<NetObj>();
   }
   return object;
}

/**
 * Handler for GET /v1/objects/:object-id/traffic/active-hosts
 */
int H_TrafficActiveHosts(Context *context)
{
   int httpCode;
   shared_ptr<NetObj> object = GetTrafficQueryObject(context, true, &httpCode);
   if (object == nullptr)
      return httpCode;

   shared_ptr<Table> table;
   httpCode = TrafficQueryResultToHttpCode(context, GetObservationPointActiveHosts(static_cast<ObservationPoint*>(object.get()), context->getUserId(), &table));
   if (httpCode != 0)
      return httpCode;

   json_t *response = json_object();
   json_object_set_new(response, "table", TableToJson(*table));
   context->setResponseData(response);
   json_decref(response);
   return 200;
}

/**
 * Handler for GET /v1/objects/:object-id/traffic/peers
 */
int H_TrafficHostPeers(Context *context)
{
   int httpCode;
   shared_ptr<NetObj> object = GetTrafficQueryObject(context, true, &httpCode);
   if (object == nullptr)
      return httpCode;

   const char *hostKey = context->getQueryParameter("host");
   if ((hostKey == nullptr) || (*hostKey == 0))
   {
      context->setErrorResponse("Query parameter host is required");
      return 400;
   }

   shared_ptr<Table> table;
   httpCode = TrafficQueryResultToHttpCode(context, GetObservationPointHostPeers(static_cast<ObservationPoint*>(object.get()), hostKey, context->getUserId(), &table));
   if (httpCode != 0)
      return httpCode;

   json_t *response = json_object();
   json_object_set_new(response, "table", TableToJson(*table));
   context->setResponseData(response);
   json_decref(response);
   return 200;
}

/**
 * Handler for GET /v1/objects/:object-id/traffic/timeseries
 */
int H_TrafficTimeseries(Context *context)
{
   int httpCode;
   shared_ptr<NetObj> object = GetTrafficQueryObject(context, false, &httpCode);
   if (object == nullptr)
      return httpCode;

   const char *metricParameter = context->getQueryParameter("metric");
   if ((metricParameter == nullptr) || (*metricParameter == 0))
   {
      context->setErrorResponse("Query parameter metric is required");
      return 400;
   }
   String metric(metricParameter, "utf8");
   String instance(CHECK_NULL_EX_A(context->getQueryParameter("instance")), "utf8");

   time_t timeTo = context->getQueryParameterAsTime("timeTo", 0);
   if (timeTo == 0)
      timeTo = time(nullptr);
   time_t timeFrom = context->getQueryParameterAsTime("timeFrom", 0);
   if ((timeFrom == 0) || (timeFrom >= timeTo))
      timeFrom = timeTo - 3600;
   uint32_t maxDataPoints = context->getQueryParameterAsUInt32("maxDataPoints", 500);
   if (maxDataPoints == 0)
      maxDataPoints = 500;

   shared_ptr<Table> table;
   httpCode = TrafficQueryResultToHttpCode(context, GetTrafficTimeseries(object.get(), instance, metric, timeFrom, timeTo, maxDataPoints, &table));
   if (httpCode != 0)
      return httpCode;

   json_t *values = json_array();
   for(int i = 0; i < table->getNumRows(); i++)
   {
      json_t *value = json_object();
      json_object_set_new(value, "timestamp", json_time_string(static_cast<time_t>(table->getAsUInt64(i, 0))));
      json_object_set_new(value, "value", json_real(table->getAsDouble(i, 1)));
      json_array_append_new(values, value);
   }

   json_t *response = json_object();
   json_object_set_new(response, "timeFrom", json_time_string(timeFrom));
   json_object_set_new(response, "timeTo", json_time_string(timeTo));
   json_object_set_new(response, "values", values);
   context->setResponseData(response);
   json_decref(response);
   return 200;
}
