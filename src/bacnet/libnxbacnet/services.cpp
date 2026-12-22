/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Victor Kirhenshtein
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU Lesser General Public License as published by
** the Free Software Foundation; either version 3 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU Lesser General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: services.cpp
**
**/

#include "libnxbacnet.h"

/**
 * Number of array elements requested in one ReadPropertyMultiple when object list is read element by element
 */
#define OBJECT_LIST_BATCH_SIZE   16

/**
 * Number of objects which properties are read by one ReadPropertyMultiple request when listing device objects
 */
#define OBJECT_INFO_BATCH_SIZE   16

/**
 * Maximum number of objects accepted when object list is read element by element
 */
#define MAX_OBJECT_COUNT         100000

/**
 * Read property value enclosed in opening/closing tag with given number
 */
static BACnetValue *ReadEnclosedValue(BACnetReader *reader, uint8_t tagNumber)
{
   BACnetTag tag;
   if (!reader->readTag(&tag) || !tag.opening || (tag.number != tagNumber))
      return nullptr;
   size_t contentSize;
   if (!reader->findClosingTag(tagNumber, &contentSize))
      return nullptr;
   BACnetValue *value = BACnetValue::decode(reader->current(), contentSize);
   reader->skip(contentSize);
   reader->readTag(&tag);  // closing tag
   return value;
}

/**
 * Check that ReadProperty response is for requested property. Device responds to request for wildcard device instance with
 * its real instance. Missing array index is accepted.
 */
static bool IsExpectedProperty(const BACnetObjectId& requestObject, uint32_t requestProperty, uint32_t requestIndex,
      const BACnetObjectId& object, uint64_t property, bool hasIndex, uint64_t index)
{
   bool wildcard = (requestObject.type == BACNET_OBJECT_DEVICE) && (requestObject.instance == BACNET_WILDCARD_INSTANCE);
   if (wildcard ? (object.type != BACNET_OBJECT_DEVICE) : !object.equals(requestObject))
      return false;
   return (property == requestProperty) && (!hasIndex || (index == requestIndex));
}

/**
 * Read property with given timeout and number of retries. Response for another property (late response to an old request with
 * the same invoke ID) is discarded and request is repeated; number of retries applies to such repeats as well.
 */
BACnetResult BACnetClient::readProperty(const BACnetAddress& device, const BACnetObjectId& object, uint32_t property, uint32_t index, BACnetValue **value, uint32_t timeout, int retries)
{
   *value = nullptr;

   ByteStream request(32);
   BACnetEncodeContextObjectId(&request, 0, object);
   BACnetEncodeContextUnsigned(&request, 1, property);
   if (index != BACNET_NO_INDEX)
      BACnetEncodeContextUnsigned(&request, 2, index);

   for(int attempt = 0; attempt <= retries; attempt++)
   {
      ByteStream response(1024);
      BACnetResult result = executeConfirmedRequest(device, SERVICE_CONFIRMED_READ_PROPERTY, request, &response, timeout, retries);
      if (!result.isSuccess())
         return result;

      BACnetReader reader(response.buffer(), response.size());
      BACnetObjectId responseObject;
      uint64_t responseProperty, responseIndex = BACNET_NO_INDEX;
      if (!reader.readContextObjectId(0, &responseObject) || !reader.readContextUnsigned(1, &responseProperty))
      {
         nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("ReadProperty(%s): malformed response from %s"), object.toString().cstr(), device.toString().cstr());
         return BACnetResult(BACnetStatus::MALFORMED_RESPONSE);
      }
      bool hasIndex = reader.isContextTag(2);
      if (hasIndex && !reader.readContextUnsigned(2, &responseIndex))
         return BACnetResult(BACnetStatus::MALFORMED_RESPONSE);

      if (!IsExpectedProperty(object, property, index, responseObject, responseProperty, hasIndex, responseIndex))
      {
         nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("ReadProperty(%s): discarded response from %s for another property (%s)"), object.toString().cstr(),
            device.toString().cstr(), responseObject.toString().cstr());
         continue;
      }

      *value = ReadEnclosedValue(&reader, 3);
      if (*value == nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("ReadProperty(%s): cannot decode property value from %s"), object.toString().cstr(), device.toString().cstr());
         return BACnetResult(BACnetStatus::MALFORMED_RESPONSE);
      }
      return result;
   }
   return BACnetResult(BACnetStatus::MALFORMED_RESPONSE);
}

/**
 * Read properties one by one (fallback for devices without ReadPropertyMultiple)
 */
static void ReadPropertiesSequentially(BACnetClient *client, const BACnetAddress& device, ObjectArray<BACnetPropertyAccess> *requests, int start, int count)
{
   for(int i = start; i < start + count; i++)
   {
      BACnetPropertyAccess *r = requests->get(i);
      BACnetValue *value;
      r->result = client->readProperty(device, r->object, r->property, r->index, &value);
      r->setValue(value);
   }
}

/**
 * Check if result means that response was too large for one APDU and request should be split
 */
static bool IsResponseTooLarge(const BACnetResult& result)
{
   if (result.status == BACnetStatus::ABORT)
      return (result.reason == BACNET_ABORT_BUFFER_OVERFLOW) || (result.reason == BACNET_ABORT_SEGMENTATION_NOT_SUPPORTED) || (result.reason == BACNET_ABORT_APDU_TOO_LONG);
   if (result.status == BACnetStatus::REJECT)
      return result.reason == BACNET_REJECT_BUFFER_OVERFLOW;
   return false;
}

/**
 * Read properties with one ReadPropertyMultiple request. Splits request if response does not fit
 * into one APDU and falls back to ReadProperty if device does not support ReadPropertyMultiple.
 */
void BACnetClient::readPropertyMultipleBatch(const BACnetAddress& device, ObjectArray<BACnetPropertyAccess> *requests, int start, int count)
{
   if (count == 1)
   {
      ReadPropertiesSequentially(this, device, requests, start, 1);
      return;
   }

   ByteStream request(256);
   for(int i = start; i < start + count; )
   {
      const BACnetObjectId& object = requests->get(i)->object;
      BACnetEncodeContextObjectId(&request, 0, object);
      BACnetEncodeOpeningTag(&request, 1);
      for(; (i < start + count) && requests->get(i)->object.equals(object); i++)
      {
         BACnetPropertyAccess *r = requests->get(i);
         BACnetEncodeContextUnsigned(&request, 0, r->property);
         if (r->index != BACNET_NO_INDEX)
            BACnetEncodeContextUnsigned(&request, 1, r->index);
      }
      BACnetEncodeClosingTag(&request, 1);
   }

   ByteStream response(2048);
   BACnetResult result = executeConfirmedRequest(device, SERVICE_CONFIRMED_READ_PROPERTY_MULTIPLE, request, &response, m_timeout, m_retries);
   if (!result.isSuccess())
   {
      if (IsResponseTooLarge(result))
      {
         int half = count / 2;
         readPropertyMultipleBatch(device, requests, start, half);
         readPropertyMultipleBatch(device, requests, start + half, count - half);
      }
      else if (((result.status == BACnetStatus::REJECT) && (result.reason == BACNET_REJECT_UNRECOGNIZED_SERVICE)) ||
               ((result.status == BACnetStatus::DEVICE_ERROR) && (result.errorClass == BACNET_ERROR_CLASS_SERVICES)))
      {
         nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("ReadPropertyMultiple is not supported by %s, using ReadProperty"), device.toString().cstr());
         ReadPropertiesSequentially(this, device, requests, start, count);
      }
      else
      {
         for(int i = start; i < start + count; i++)
            requests->get(i)->result = result;
      }
      return;
   }

   // Results are returned in the order of request
   BACnetReader reader(response.buffer(), response.size());
   int next = start;
   bool malformed = false;
   while(!reader.eof() && !malformed && (next < start + count))
   {
      BACnetObjectId object;
      BACnetTag tag;
      if (!reader.readContextObjectId(0, &object) || !reader.readTag(&tag) || !tag.opening || (tag.number != 1))
      {
         malformed = true;
         break;
      }
      while(!reader.isClosingTag(1))
      {
         uint64_t property, index = BACNET_NO_INDEX;
         if (!reader.readContextUnsigned(2, &property) || ((reader.isContextTag(3)) && !reader.readContextUnsigned(3, &index)))
         {
            malformed = true;
            break;
         }

         BACnetPropertyAccess *r = (next < start + count) ? requests->get(next) : nullptr;
         if ((r == nullptr) || !r->object.equals(object) || (r->property != property) || (r->index != static_cast<uint32_t>(index)))
         {
            malformed = true;
            break;
         }

         if (reader.isOpeningTag(4))
         {
            BACnetValue *value = ReadEnclosedValue(&reader, 4);
            if (value == nullptr)
            {
               malformed = true;
               break;
            }
            r->setValue(value);
            r->result = BACnetResult(BACnetStatus::SUCCESS);
         }
         else if (reader.isOpeningTag(5))
         {
            reader.readTag(&tag);
            BACnetResult error(BACnetStatus::DEVICE_ERROR);
            if (!reader.readApplicationEnumerated(&error.errorClass) || !reader.readApplicationEnumerated(&error.errorCode) || !reader.isClosingTag(5))
            {
               malformed = true;
               break;
            }
            reader.readTag(&tag);
            r->setValue(nullptr);
            r->result = error;
         }
         else
         {
            malformed = true;
            break;
         }
         next++;
      }
      if (!malformed)
         reader.readTag(&tag);  // closing tag 1
   }

   if (malformed || (next < start + count))
   {
      nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("ReadPropertyMultiple: malformed or incomplete response from %s"), device.toString().cstr());
      for(int i = next; i < start + count; i++)
         requests->get(i)->result = BACnetResult(BACnetStatus::MALFORMED_RESPONSE);
   }
}

/**
 * Read multiple properties. Result and value of each request element are set on return.
 */
void BACnetClient::readPropertyMultiple(const BACnetAddress& device, ObjectArray<BACnetPropertyAccess> *requests)
{
   if (!requests->isEmpty())
      readPropertyMultipleBatch(device, requests, 0, requests->size());
}

/**
 * Add object identifiers from value (single identifier or list) to array
 */
static void AddObjectIds(const BACnetValue *value, StructArray<BACnetObjectId> *objects)
{
   if (value->getType() == BACnetValueType::OBJECT_ID)
   {
      BACnetObjectId oid = value->getAsObjectId();
      objects->add(&oid);
   }
   else if (value->isList())
   {
      for(int i = 0; i < value->getElementCount(); i++)
         AddObjectIds(value->getElement(i), objects);
   }
}

/**
 * Read device object list. Falls back to element by element reading if whole array cannot be
 * transferred in one response.
 */
BACnetResult BACnetClient::readObjectList(const BACnetAddress& device, uint32_t instance, StructArray<BACnetObjectId> *objects)
{
   BACnetObjectId deviceObject(BACNET_OBJECT_DEVICE, instance);
   BACnetValue *value;
   BACnetResult result = readProperty(device, deviceObject, BACNET_PROP_OBJECT_LIST, BACNET_NO_INDEX, &value);
   if (result.isSuccess())
   {
      AddObjectIds(value, objects);
      delete value;
      return result;
   }
   if ((result.status != BACnetStatus::ABORT) && (result.status != BACnetStatus::REJECT))
      return result;

   nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("readObjectList(%s): reading object list element by element"), device.toString().cstr());
   result = readProperty(device, deviceObject, BACNET_PROP_OBJECT_LIST, 0, &value);
   if (!result.isSuccess())
      return result;
   if (value->getType() != BACnetValueType::UNSIGNED)
   {
      delete value;
      return BACnetResult(BACnetStatus::MALFORMED_RESPONSE);
   }
   uint64_t reportedCount = value->getAsUInt64();
   delete value;
   if (reportedCount > MAX_OBJECT_COUNT)
   {
      nxlog_debug_tag(DEBUG_TAG_BACNET, 5, _T("readObjectList(%s): invalid size of object list (") UINT64_FMT _T(")"), device.toString().cstr(), reportedCount);
      return BACnetResult(BACnetStatus::MALFORMED_RESPONSE);
   }
   uint32_t count = static_cast<uint32_t>(reportedCount);

   for(uint32_t index = 1; index <= count; index += OBJECT_LIST_BATCH_SIZE)
   {
      ObjectArray<BACnetPropertyAccess> requests(OBJECT_LIST_BATCH_SIZE, 16, Ownership::True);
      for(uint32_t i = index; (i <= count) && (i < index + OBJECT_LIST_BATCH_SIZE); i++)
         requests.add(new BACnetPropertyAccess(deviceObject, BACNET_PROP_OBJECT_LIST, i));
      readPropertyMultiple(device, &requests);
      for(int i = 0; i < requests.size(); i++)
      {
         BACnetPropertyAccess *r = requests.get(i);
         if (!r->result.isSuccess())
            return r->result;
         AddObjectIds(r->value, objects);
      }
   }
   return BACnetResult(BACnetStatus::SUCCESS);
}

/**
 * Get device instance by reading object identifier of Device object with wildcard instance. Devices
 * that do not accept wildcard instance are identified by unicast Who-Is; I-Am from such device is
 * received only if it is sent back as unicast or the client listens on the standard port. Timeout and
 * number of retries apply to the wildcard read; Who-Is responses are awaited for the same timeout.
 */
BACnetResult BACnetClient::identifyDevice(const BACnetAddress& device, uint32_t *instance, uint32_t timeout, int retries)
{
   BACnetValue *value;
   BACnetResult result = readProperty(device, BACnetObjectId(BACNET_OBJECT_DEVICE, BACNET_WILDCARD_INSTANCE), BACNET_PROP_OBJECT_IDENTIFIER, BACNET_NO_INDEX, &value, timeout, retries);
   if ((result.status == BACnetStatus::DEVICE_ERROR) || (result.status == BACnetStatus::REJECT) || (result.status == BACnetStatus::ABORT))
   {
      nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("identifyDevice(%s): wildcard device instance not accepted, using Who-Is"), device.toString().cstr());
      StructArray<BACnetDeviceBinding> *devices = whoIs(device, 0, BACNET_WILDCARD_INSTANCE, timeout);
      for(int i = 0; i < devices->size(); i++)
      {
         if (devices->get(i)->address.equals(device))
         {
            *instance = devices->get(i)->instance;
            result = BACnetResult(BACnetStatus::SUCCESS);
            break;
         }
      }
      delete devices;
      return result;
   }
   if (!result.isSuccess())
      return result;

   if ((value->getType() == BACnetValueType::OBJECT_ID) && (value->getAsObjectId().type == BACNET_OBJECT_DEVICE))
      *instance = value->getAsObjectId().instance;
   else
      result.status = BACnetStatus::MALFORMED_RESPONSE;
   delete value;
   return result;
}

/**
 * Read device information. Properties that cannot be read are left at default values.
 * Returns result of reading object name (required property of every device).
 */
BACnetResult BACnetClient::readDeviceInfo(const BACnetAddress& device, uint32_t instance, BACnetDeviceInfo *info)
{
   static const uint32_t properties[] =
   {
      BACNET_PROP_OBJECT_NAME, BACNET_PROP_VENDOR_NAME, BACNET_PROP_VENDOR_IDENTIFIER, BACNET_PROP_MODEL_NAME,
      BACNET_PROP_FIRMWARE_REVISION, BACNET_PROP_APPLICATION_SOFTWARE_VERSION, BACNET_PROP_SERIAL_NUMBER,
      BACNET_PROP_LOCATION, BACNET_PROP_DESCRIPTION, BACNET_PROP_SYSTEM_STATUS, BACNET_PROP_PROTOCOL_VERSION,
      BACNET_PROP_PROTOCOL_REVISION, BACNET_PROP_MAX_APDU_LENGTH_ACCEPTED, BACNET_PROP_SEGMENTATION_SUPPORTED
   };

   info->instance = instance;
   BACnetObjectId deviceObject(BACNET_OBJECT_DEVICE, instance);
   ObjectArray<BACnetPropertyAccess> requests(16, 16, Ownership::True);
   for(size_t i = 0; i < sizeof(properties) / sizeof(properties[0]); i++)
      requests.add(new BACnetPropertyAccess(deviceObject, properties[i]));
   readPropertyMultiple(device, &requests);

   for(int i = 0; i < requests.size(); i++)
   {
      BACnetPropertyAccess *r = requests.get(i);
      if (!r->result.isSuccess() || (r->value == nullptr))
         continue;

      const BACnetValue *v = r->value;
      switch(r->property)
      {
         case BACNET_PROP_OBJECT_NAME:
            info->objectName = v->toString();
            break;
         case BACNET_PROP_VENDOR_NAME:
            info->vendorName = v->toString();
            break;
         case BACNET_PROP_VENDOR_IDENTIFIER:
            info->vendorId = static_cast<uint32_t>(v->getAsUInt64());
            break;
         case BACNET_PROP_MODEL_NAME:
            info->modelName = v->toString();
            break;
         case BACNET_PROP_FIRMWARE_REVISION:
            info->firmwareRevision = v->toString();
            break;
         case BACNET_PROP_APPLICATION_SOFTWARE_VERSION:
            info->applicationSoftwareVersion = v->toString();
            break;
         case BACNET_PROP_SERIAL_NUMBER:
            info->serialNumber = v->toString();
            break;
         case BACNET_PROP_LOCATION:
            info->location = v->toString();
            break;
         case BACNET_PROP_DESCRIPTION:
            info->description = v->toString();
            break;
         case BACNET_PROP_SYSTEM_STATUS:
            info->systemStatus = static_cast<int32_t>(v->getAsUInt64());
            break;
         case BACNET_PROP_PROTOCOL_VERSION:
            info->protocolVersion = static_cast<int32_t>(v->getAsUInt64());
            break;
         case BACNET_PROP_PROTOCOL_REVISION:
            info->protocolRevision = static_cast<int32_t>(v->getAsUInt64());
            break;
         case BACNET_PROP_MAX_APDU_LENGTH_ACCEPTED:
            info->maxApdu = static_cast<uint32_t>(v->getAsUInt64());
            break;
         case BACNET_PROP_SEGMENTATION_SUPPORTED:
            info->segmentation = static_cast<int32_t>(v->getAsUInt64());
            break;
      }
   }
   return requests.get(0)->result;
}

/**
 * Read list of device objects with their names, descriptions, units, and present values. Device is located at given
 * address or behind it (see locateDevice). Properties that object does not have or that cannot be read are left at
 * default values. Returns result of reading object list.
 */
BACnetResult BACnetClient::readDeviceObjects(const BACnetAddress& address, uint32_t addressInstance, uint32_t instance, ObjectArray<BACnetObjectInfo> *objects)
{
   BACnetAddress deviceAddress;
   if (!locateDevice(address, addressInstance, instance, &deviceAddress))
      return BACnetResult(BACnetStatus::TIMEOUT);

   StructArray<BACnetObjectId> ids(0, 64);
   BACnetResult result = readObjectList(deviceAddress, instance, &ids);
   if (!result.isSuccess())
   {
      if ((result.status == BACnetStatus::TIMEOUT) && (instance != addressInstance))
         invalidateBinding(address, instance);
      return result;
   }

   static const uint32_t properties[] = { BACNET_PROP_OBJECT_NAME, BACNET_PROP_DESCRIPTION, BACNET_PROP_UNITS, BACNET_PROP_PRESENT_VALUE };
   static const int propertyCount = sizeof(properties) / sizeof(properties[0]);
   for(int start = 0; start < ids.size(); start += OBJECT_INFO_BATCH_SIZE)
   {
      int end = std::min(start + OBJECT_INFO_BATCH_SIZE, ids.size());
      ObjectArray<BACnetPropertyAccess> requests(OBJECT_INFO_BATCH_SIZE * propertyCount, 16, Ownership::True);
      for(int i = start; i < end; i++)
         for(int p = 0; p < propertyCount; p++)
            requests.add(new BACnetPropertyAccess(*ids.get(i), properties[p]));
      readPropertyMultiple(deviceAddress, &requests);

      for(int i = start; i < end; i++)
      {
         auto object = new BACnetObjectInfo(*ids.get(i));
         for(int p = 0; p < propertyCount; p++)
         {
            BACnetPropertyAccess *r = requests.get((i - start) * propertyCount + p);
            if (!r->result.isSuccess() || (r->value == nullptr) || r->value->isNull())
               continue;
            switch(r->property)
            {
               case BACNET_PROP_OBJECT_NAME:
                  object->name = r->value->toString();
                  break;
               case BACNET_PROP_DESCRIPTION:
                  object->description = r->value->toString();
                  break;
               case BACNET_PROP_UNITS:
                  object->units = static_cast<int32_t>(r->value->getAsUInt64());
                  break;
               case BACNET_PROP_PRESENT_VALUE:
                  object->presentValue = r->value->toString();
                  break;
            }
         }
         objects->add(object);
      }
   }
   return result;
}

/**
 * Locate device with given instance at given address or behind it. Address is the address of device with instance
 * addressInstance (BACNET_WILDCARD_INSTANCE if not known). Other devices are resolved by Who-Is sent through that
 * address as BACnet router (to all networks); resolved bindings are cached.
 */
bool BACnetClient::locateDevice(const BACnetAddress& address, uint32_t addressInstance, uint32_t device, BACnetAddress *deviceAddress)
{
   if (device == addressInstance)
   {
      *deviceAddress = address;
      return true;
   }

   BACnetAddress router(address);
   router.network = BACNET_GLOBAL_NETWORK;
   router.macLength = 0;
   BACnetDeviceBinding binding;
   if (!resolveDevice(device, router, m_timeout, &binding))
   {
      nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("Cannot resolve address of device %u through %s"), device, address.toString().cstr());
      return false;
   }
   *deviceAddress = binding.address;
   return true;
}

/**
 * Read device information of device with given instance located at given address or behind it (see locateDevice).
 * Binding of device behind the address is dropped when request to it times out.
 */
BACnetResult BACnetClient::readDeviceInfo(const BACnetAddress& address, uint32_t addressInstance, uint32_t instance, BACnetDeviceInfo *info)
{
   BACnetAddress deviceAddress;
   if (!locateDevice(address, addressInstance, instance, &deviceAddress))
      return BACnetResult(BACnetStatus::TIMEOUT);

   BACnetResult result = readDeviceInfo(deviceAddress, instance, info);
   if ((result.status == BACnetStatus::TIMEOUT) && (instance != addressInstance))
      invalidateBinding(address, instance);
   return result;
}

/**
 * Read property given by reference in form [device:]object-type:instance[.property][[index]] (see
 * BACnetParsePropertyReference). Address is the address of device with given instance. Device named in
 * reference that is different from that device is located behind that address (see locateDevice); its binding
 * is dropped when request to it times out, so that moved device is resolved again on next request.
 */
BACnetResult BACnetClient::readPropertyReference(const BACnetAddress& address, uint32_t deviceInstance, const TCHAR *reference, BACnetValue **value)
{
   *value = nullptr;

   uint32_t device = deviceInstance;
   BACnetObjectId object;
   uint32_t property, index;
   if (!BACnetParsePropertyReference(reference, &device, &object, &property, &index))
   {
      nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("readPropertyReference(%s): invalid property reference"), reference);
      return BACnetResult(BACnetStatus::INVALID_ARGUMENT);
   }

   BACnetAddress deviceAddress;
   if (!locateDevice(address, deviceInstance, device, &deviceAddress))
      return BACnetResult(BACnetStatus::TIMEOUT);

   BACnetResult result = readProperty(deviceAddress, object, property, index, value);
   if ((result.status == BACnetStatus::TIMEOUT) && (device != deviceInstance))
      invalidateBinding(address, device);
   return result;
}
