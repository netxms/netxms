/*
** NetXMS - Network Management System
** Copyright (C) 2003-2027 Raden Solutions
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
** File: mobile_devices.cpp
**
**/

#include "webapi.h"

/**
 * Set error response for failed agent token management request and return HTTP status code to be sent to the client
 */
static int TokenManagementError(Context *context, uint32_t rcc)
{
   switch(rcc)
   {
      case RCC_INVALID_OBJECT_ID:
         return 404;
      case RCC_ACCESS_DENIED:
         return 403;
      case RCC_INCOMPATIBLE_OPERATION:
         context->setErrorResponse("Object is not a mobile device");
         return 400;
      default:
         return 500;
   }
}

/**
 * Handler for POST /v1/objects/:object-id/mobile-device-token - issue agent token for mobile device.
 * Token issued before becomes invalid. Clear text value of the token is returned here and nowhere else.
 */
int H_MobileDeviceTokenIssue(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(L"object-id");
   if (objectId == 0)
      return 400;

   UserAuthenticationToken token;
   time_t issueTime;
   uint32_t rcc = IssueMobileDeviceToken(objectId, context, &token, &issueTime);
   if (rcc != RCC_SUCCESS)
      return TokenManagementError(context, rcc);

   char tokenText[64];
   json_t *output = json_object();
   json_object_set_new(output, "token", json_string(token.toStringA(tokenText)));
   json_object_set_new(output, "issueTime", json_time_string(issueTime));
   context->setResponseData(output);
   json_decref(output);
   return 201;
}

/**
 * Handler for DELETE /v1/objects/:object-id/mobile-device-token - revoke agent token of mobile device
 */
int H_MobileDeviceTokenRevoke(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(L"object-id");
   if (objectId == 0)
      return 400;

   uint32_t rcc = RevokeMobileDeviceToken(objectId, context);
   return (rcc == RCC_SUCCESS) ? 204 : TokenManagementError(context, rcc);
}

/**
 * Communication protocol name for devices reporting through web API
 */
#define COMM_PROTO_WEBAPI  L"WebAPI"

/**
 * Find mobile device by agent token given in Authorization header of the request. Returns nullptr if token is not
 * provided, is malformed, or does not belong to any device.
 */
static shared_ptr<MobileDevice> AuthenticateMobileAgent(Context *context)
{
   const char *authorization = context->getRequestHeader("Authorization");
   if ((authorization == nullptr) || strnicmp(authorization, "Bearer ", 7))
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"Mobile agent report rejected: agent token not provided in request");
      return shared_ptr<MobileDevice>();
   }

   UserAuthenticationToken token = UserAuthenticationToken::parseA(&authorization[7]);
   shared_ptr<MobileDevice> device = FindMobileDeviceByToken(token);
   if (device == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"Mobile agent report rejected: agent token \"%s\" is malformed or unknown",
         token.isNull() ? L"" : token.toMaskedString().cstr());
   }
   return device;
}

/**
 * Read optional point in time (UNIX timestamp as integer or any format accepted by ParseTimestamp as string).
 * Returns false if property is present but is not a valid timestamp; absent property leaves *t unchanged.
 */
static bool ReadReportTime(json_t *object, const char *name, time_t *t)
{
   json_t *value = json_object_get(object, name);
   if ((value == nullptr) || json_is_null(value))
      return true;

   time_t v;
   if (json_is_integer(value))
      v = static_cast<time_t>(json_integer_value(value));
   else if (json_is_string(value))
      v = ParseTimestamp(json_string_value(value), -1);
   else
      return false;

   // Timestamps are stored in database as 32 bit values
   if ((v <= 0) || (v > 0x7FFFFFFF))
      return false;

   *t = v;
   return true;
}

/**
 * Read optional integer within given range. Returns false if property is present but is not an integer within
 * the range; absent property leaves *result unchanged.
 */
template<typename T> static bool ReadReportInteger(json_t *object, const char *name, json_int_t minValue, json_int_t maxValue, T *result)
{
   json_t *value = json_object_get(object, name);
   if ((value == nullptr) || json_is_null(value))
      return true;
   if (!json_is_integer(value))
      return false;
   json_int_t v = json_integer_value(value);
   if ((v < minValue) || (v > maxValue))
      return false;
   *result = static_cast<T>(v);
   return true;
}

/**
 * Read "info" section of mobile agent report. Returns nullptr on success or error text.
 */
static const char *ReadReportInfo(json_t *json, MobileDeviceInfo *info)
{
   // Buffers mirror columns of mobile_devices table, longer values are cut
   wchar_t vendor[65] = L"", model[129] = L"", serialNumber[65] = L"", osName[33] = L"", osVersion[65] = L"", userId[65] = L"";
   if (!json_object_update_string(json, "vendor", vendor, 65) ||
       !json_object_update_string(json, "model", model, 129) ||
       !json_object_update_string(json, "serialNumber", serialNumber, 65) ||
       !json_object_update_string(json, "osName", osName, 33) ||
       !json_object_update_string(json, "osVersion", osVersion, 65) ||
       !json_object_update_string(json, "userId", userId, 65))
      return "Properties of \"info\" must be strings";

   info->commProtocol = COMM_PROTO_WEBAPI;
   info->vendor = SharedString(vendor);
   info->model = SharedString(model);
   info->serialNumber = SharedString(serialNumber);
   info->osName = SharedString(osName);
   info->osVersion = SharedString(osVersion);
   info->userId = SharedString(userId);
   return nullptr;
}

/**
 * Read "geoLocation" property of "status" section of mobile agent report. Returns nullptr on success or error text.
 */
static const char *ReadReportGeoLocation(json_t *json, time_t defaultTimestamp, GeoLocation *location)
{
   if (!json_is_object(json))
      return "Property \"geoLocation\" must be a JSON object";

   json_t *latitude = json_object_get(json, "latitude");
   json_t *longitude = json_object_get(json, "longitude");
   if (!json_is_number(latitude) || !json_is_number(longitude) ||
       (json_number_value(latitude) < -90.0) || (json_number_value(latitude) > 90.0) ||
       (json_number_value(longitude) < -180.0) || (json_number_value(longitude) > 180.0))
      return "Properties \"latitude\" and \"longitude\" of \"geoLocation\" must be valid coordinates in degrees";

   int accuracy = 0;
   if (!ReadReportInteger(json, "accuracy", 0, INT32_MAX, &accuracy))
      return "Property \"accuracy\" of \"geoLocation\" must be a non-negative integer";

   int type = GL_GPS;
   json_t *typeValue = json_object_get(json, "type");
   if ((typeValue != nullptr) && !json_is_null(typeValue))
   {
      const char *typeName = json_string_value(typeValue);
      if (typeName == nullptr)
         return "Property \"type\" of \"geoLocation\" must be one of GPS, NETWORK, MANUAL";
      if (!stricmp(typeName, "GPS"))
         type = GL_GPS;
      else if (!stricmp(typeName, "NETWORK"))
         type = GL_NETWORK;
      else if (!stricmp(typeName, "MANUAL"))
         type = GL_MANUAL;
      else
         return "Property \"type\" of \"geoLocation\" must be one of GPS, NETWORK, MANUAL";
   }

   time_t timestamp = defaultTimestamp;
   if (!ReadReportTime(json, "timestamp", &timestamp))
      return "Invalid timestamp in \"geoLocation\"";

   *location = GeoLocation(type, json_number_value(latitude), json_number_value(longitude), accuracy, timestamp);
   return nullptr;
}

/**
 * Read "status" section of mobile agent report. Returns nullptr on success or error text.
 */
static const char *ReadReportStatus(json_t *json, MobileDeviceStatus *status)
{
   status->commProtocol = COMM_PROTO_WEBAPI;

   if (!ReadReportTime(json, "timestamp", &status->timestamp))
      return "Invalid timestamp in \"status\"";

   if (!ReadReportInteger(json, "batteryLevel", -1, 100, &status->batteryLevel))
      return "Property \"batteryLevel\" must be an integer from 0 to 100, or -1 if not known";

   if (!ReadReportInteger(json, "direction", -1, 359, &status->direction))
      return "Property \"direction\" must be an integer from 0 to 359, or -1 if not known";

   if (!ReadReportInteger(json, "altitude", INT32_MIN, INT32_MAX, &status->altitude))
      return "Property \"altitude\" must be an integer";

   json_t *speed = json_object_get(json, "speed");
   if ((speed != nullptr) && !json_is_null(speed))
   {
      double v = json_number_value(speed);
      if (!json_is_number(speed) || ((v < 0) && (v != -1)) || (v > 100000))
         return "Property \"speed\" must be a non-negative number, or -1 if not known";
      status->speed = static_cast<float>(v);
   }

   json_t *ipAddress = json_object_get(json, "ipAddress");
   if ((ipAddress != nullptr) && !json_is_null(ipAddress))
   {
      if (json_is_string(ipAddress))
         status->ipAddress = InetAddress::parse(json_string_value(ipAddress));
      if (!status->ipAddress.isValid())
         return "Property \"ipAddress\" must be a valid IP address";
   }

   json_t *geoLocation = json_object_get(json, "geoLocation");
   if ((geoLocation != nullptr) && !json_is_null(geoLocation))
   {
      // Location without own timestamp is taken at the time of the status report
      const char *error = ReadReportGeoLocation(geoLocation, (status->timestamp != 0) ? status->timestamp : time(nullptr), &status->geoLocation);
      if (error != nullptr)
         return error;
   }

   return nullptr;
}

/**
 * Get section of mobile agent report. Returns false if section is present but is not of expected type;
 * *section is set to nullptr for absent section.
 */
static bool GetReportSection(json_t *request, const char *name, bool array, json_t **section)
{
   json_t *value = json_object_get(request, name);
   if ((value == nullptr) || json_is_null(value))
   {
      *section = nullptr;
      return true;
   }
   *section = value;
   return array ? json_is_array(value) : json_is_object(value);
}

/**
 * Handler for POST /v1/mobile-agent/report - report from agent running on mobile device. Request is authenticated by
 * agent token of the device and not by user token. Request body is a JSON object with optional sections "info" (device
 * information), "status" (device status), and "values" (values for push DCIs of the device). Each section present
 * replaces corresponding data of the device as a whole. Whole request is checked before anything is applied.
 */
int H_MobileAgentReport(Context *context)
{
   shared_ptr<MobileDevice> device = AuthenticateMobileAgent(context);
   if (device == nullptr)
      return 401;

   json_t *request = context->getRequestDocument();
   if (!json_is_object(request))
   {
      context->setErrorResponse("Request body must be a JSON object");
      return 400;
   }

   json_t *infoSection, *statusSection, *valuesSection;
   if (!GetReportSection(request, "info", false, &infoSection) ||
       !GetReportSection(request, "status", false, &statusSection) ||
       !GetReportSection(request, "values", true, &valuesSection))
   {
      context->setErrorResponse("Sections \"info\" and \"status\" must be JSON objects, section \"values\" must be a JSON array");
      return 400;
   }
   if ((infoSection == nullptr) && (statusSection == nullptr) && (valuesSection == nullptr))
   {
      context->setErrorResponse("At least one of sections \"info\", \"status\", \"values\" must be provided");
      return 400;
   }

   MobileDeviceInfo info;
   if (infoSection != nullptr)
   {
      const char *error = ReadReportInfo(infoSection, &info);
      if (error != nullptr)
      {
         context->setErrorResponse(error);
         return 400;
      }
   }

   MobileDeviceStatus status;
   if (statusSection != nullptr)
   {
      const char *error = ReadReportStatus(statusSection, &status);
      if (error != nullptr)
      {
         context->setErrorResponse(error);
         return 400;
      }
   }

   ObjectArray<PushDataElement> values(static_cast<int>((valuesSection != nullptr) ? json_array_size(valuesSection) : 0), 16, Ownership::True);
   if (valuesSection != nullptr)
   {
      size_t index;
      json_t *element;
      json_array_foreach(valuesSection, index, element)
      {
         if (!json_is_object(element))
            return PushDataError(context, index, 400, "Push element must be a JSON object");
         if ((json_object_get(element, "objectId") != nullptr) || (json_object_get(element, "objectName") != nullptr))
            return PushDataError(context, index, 400, "Target object cannot be selected, values are pushed to the reporting device");

         // Device reports its own data, so DCIs are accessed without user level restrictions
         int httpCode = AddPushDataElement(context, index, element, device, 0, &values);
         if (httpCode != 0)
            return httpCode;
      }
   }

   if (infoSection != nullptr)
      device->updateSystemInfo(info);
   if (statusSection != nullptr)
      device->updateStatus(status);
   PushData(values);

   nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"Mobile agent report accepted for device %s [%u] (info=%s status=%s values=%d)",
      device->getName(), device->getId(), BooleanToString(infoSection != nullptr), BooleanToString(statusSection != nullptr), values.size());
   return 204;
}
