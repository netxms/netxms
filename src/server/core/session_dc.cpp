/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Raden Solutions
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
** File: session_dc.cpp
**
**/

#include "nxcore.h"
#include "session.h"

/**
 * Send node's DCIs to client and lock data collection settings
 */
void ClientSession::openNodeDCIList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   bool success = false;

   // Get node id and check object class and access rights
   uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG))
         {
            success = true;
            response.setField(VID_RCC, RCC_SUCCESS);
            if (!request.getFieldAsBoolean(VID_IS_REFRESH))
            {
               m_openDataCollectionConfigurations.put(objectId);
            }
         }
         else
         {
            writeAuditLog(AUDIT_OBJECTS, false, objectId, L"Access denied on reading data collection configuration for object %s", object->getName());
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);

   // If DCI list was successfully locked, send it to client
   if (success)
      static_cast<DataCollectionOwner&>(*object).sendItemsToClient(this, request.getId());
}

/**
 * Unlock node's data collection settings
 */
void ClientSession::closeNodeDCIList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG))
         {
            static_cast<DataCollectionOwner&>(*object).applyDCIChanges(false);
            if (!request.getFieldAsBoolean(VID_COMMIT_ONLY))
               m_openDataCollectionConfigurations.remove(objectId);
            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get information about single data collection item (do not lock DCI list)
 */
void ClientSession::getDCObject(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG))
         {
            uint32_t itemId = request.getFieldAsUInt32(VID_DCI_ID);
            shared_ptr<DCObject> dcObject = static_cast<DataCollectionOwner&>(*object).getDCObjectById(itemId, m_userId);
            if (dcObject != nullptr)
            {
               response.setField(VID_RCC, RCC_SUCCESS);
               dcObject->createMessage(&response);
            }
            else
            {
               response.setField(VID_RCC, RCC_INVALID_DCI_ID);
            }
         }
         else
         {
            writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on getting data collection item for object %s"), object->getName());
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Create, modify, or delete data collection item for node
 */
void ClientSession::modifyNodeDCI(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   uint32_t dwObjectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(dwObjectId);
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
            bool success = false;

            json_t *oldValue = nullptr;
            json_t *newValue = nullptr;

            uint32_t itemId;
            int dcObjectType = request.getFieldAsInt16(VID_DCOBJECT_TYPE);
            switch(request.getCode())
            {
               case CMD_MODIFY_NODE_DCI:
                  if ((request.getFieldAsUInt16(VID_RETENTION_TYPE) == DC_RETENTION_POLICY) && !IsRetentionPolicyExist(request.getFieldAsUInt32(VID_RETENTION_POLICY_ID)))
                  {
                     response.setField(VID_RCC, RCC_INVALID_RETENTION_POLICY_ID);
                     break;
                  }
                  itemId = request.getFieldAsUInt32(VID_DCI_ID);

                  // User should have read access to new source object
                  if (request.isFieldExist(VID_AGENT_PROXY))
                  {
                     uint32_t sourceNodeId = request.getFieldAsUInt32(VID_AGENT_PROXY);
                     uint32_t currentSourceNodeId = 0;
                     if (itemId != 0)
                     {
                        shared_ptr<DCObject> dcObject = static_cast<DataCollectionOwner&>(*object).getDCObjectById(itemId, m_userId);
                        if (dcObject != nullptr)
                           currentSourceNodeId = dcObject->getSourceNode();
                     }
                     if ((sourceNodeId != 0) && (sourceNodeId != currentSourceNodeId))
                     {
                        uint32_t rcc = CheckDataSourceAccess(sourceNodeId, m_userId);
                        if (rcc != RCC_SUCCESS)
                        {
                           response.setField(VID_RCC, rcc);
                           if (rcc == RCC_ACCESS_DENIED)
                              writeAuditLog(AUDIT_OBJECTS, false, dwObjectId, L"Access denied on setting object [%u] as source node for data collection configuration item [%u] on object %s", sourceNodeId, itemId, object->getName());
                           break;
                        }
                     }
                  }

                  if (itemId == 0) // create new if id is 0
                  {
                     int dcObjectType = request.getFieldAsInt16(VID_DCOBJECT_TYPE);
                     // Create dummy DCI. It gets retention settings from request, so that applying request to it
                     // does not change its storage class and does not start migration of (non-existing) collected data.
                     BYTE retentionType = static_cast<BYTE>(request.getFieldAsUInt16(VID_RETENTION_TYPE));
                     SharedString retentionTime = (retentionType == DC_RETENTION_CUSTOM) ? request.getFieldAsSharedString(VID_RETENTION_TIME, MAX_DB_STRING) : SharedString();
                     uint32_t retentionPolicyId = (retentionType == DC_RETENTION_POLICY) ? request.getFieldAsUInt32(VID_RETENTION_POLICY_ID) : DEFAULT_RETENTION_POLICY_ID;
                     DCObject *dcObject;
                     switch(dcObjectType)
                     {
                        case DCO_TYPE_ITEM:
                           dcObject = new DCItem(CreateUniqueId(IDG_ITEM), L"no name", DS_INTERNAL, DCI_DT_INT,
                                 DC_POLLING_SCHEDULE_DEFAULT, nullptr, retentionType, retentionTime,
                                 static_pointer_cast<DataCollectionOwner>(object), nullptr, nullptr, retentionPolicyId);
                           break;
                        case DCO_TYPE_TABLE:
                           dcObject = new DCTable(CreateUniqueId(IDG_ITEM), L"no name", DS_INTERNAL,
                                 DC_POLLING_SCHEDULE_DEFAULT, nullptr, retentionType, retentionTime,
                                 static_pointer_cast<DataCollectionOwner>(object), nullptr, nullptr, retentionPolicyId);
                           break;
                        default:
                           dcObject = nullptr;
                           break;
                     }
                     if (dcObject != nullptr)
                     {
                        dcObject->setStatus(ITEM_STATUS_DISABLED, false);
                        if (static_cast<DataCollectionOwner&>(*object).addDCObject(dcObject, false, false))
                        {
                           itemId = dcObject->getId();
                           response.setField(VID_RCC, RCC_SUCCESS);
                           success = true;
                           // Return new item id to client
                           response.setField(VID_DCI_ID, dcObject->getId());
                        }
                        else  // Unable to add item to node
                        {
                           delete dcObject;
                           response.setField(VID_RCC, RCC_DUPLICATE_DCI);
                        }
                     }
                     else
                     {
                        response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
                     }
                  }
                  else
                  {
                     shared_ptr<DCObject> dcObject = static_cast<DataCollectionOwner&>(*object).getDCObjectById(itemId, m_userId);
                     if ((dcObject != nullptr) && (dcObjectType == dcObject->getType()))
                     {
                        oldValue = dcObject->toJson();
                        success = true;
                     }
                     else
                     {
                        response.setField(VID_RCC, RCC_INVALID_DCI_ID);
                     }
                  }

                  // Update existing
                  if (success)
                  {
                     uint32_t mapCount = 0, *mapId = nullptr, *mapIndex = nullptr;
                     uint32_t result = static_cast<DataCollectionOwner&>(*object).updateDCObject(itemId, request, &mapCount, &mapIndex, &mapId, m_userId);
                     success = result == RCC_SUCCESS;
                     if (success)
                     {
                        response.setField(VID_RCC, RCC_SUCCESS);
                        shared_ptr<DCObject> dcObject = static_cast<DataCollectionOwner&>(*object).getDCObjectById(itemId, 0, true);
                        if (dcObject != nullptr)
                        {
                           NotifyClientsOnDCIUpdate(static_cast<DataCollectionOwner&>(*object), dcObject.get());
                           newValue = dcObject->toJson();
                        }

                        // Send index to id mapping for newly created thresholds to client
                        if (dcObjectType == DCO_TYPE_ITEM)
                        {
                           response.setField(VID_DCI_NUM_MAPS, mapCount);
                           for(uint32_t i = 0; i < mapCount; i++)
                           {
                              mapId[i] = htonl(mapId[i]);
                              mapIndex[i] = htonl(mapIndex[i]);
                           }
                           response.setField(VID_DCI_MAP_IDS, reinterpret_cast<BYTE*>(mapId), sizeof(uint32_t) * mapCount);
                           response.setField(VID_DCI_MAP_INDEXES, reinterpret_cast<BYTE*>(mapIndex), sizeof(uint32_t) * mapCount);
                           MemFree(mapId);
                           MemFree(mapIndex);
                        }
                     }
                     else
                     {
                        response.setField(VID_RCC, result);
                        if (result == RCC_ACCESS_DENIED)
                           writeAuditLog(AUDIT_OBJECTS, false, dwObjectId, _T("Access denied on change data collection configuration item [%u] for object %s"), itemId, object->getName());
                     }
                  }
                  break;
               case CMD_DELETE_NODE_DCI:
                  itemId = request.getFieldAsUInt32(VID_DCI_ID);
                  uint32_t rcc;
                  success = static_cast<DataCollectionOwner&>(*object).deleteDCObject(itemId, true, m_userId, &rcc, &oldValue);
                  if (rcc == RCC_ACCESS_DENIED)
                     writeAuditLog(AUDIT_OBJECTS, false, dwObjectId, _T("Access denied on delete data collection configuration item [%u] for object %s"), itemId, object->getName());
                  response.setField(VID_RCC, rcc);
                  break;
            }
            if (success)
            {
               if (!static_cast<DataCollectionOwner&>(*object).isDCIChangeProcessingDeferred() ||
                   !m_openDataCollectionConfigurations.contains(dwObjectId))
                  static_cast<DataCollectionOwner&>(*object).applyDCIChanges(false);
               writeAuditLogWithValues(AUDIT_OBJECTS, true, dwObjectId, oldValue, newValue, _T("Data collection configuration item [%u] on object %s %s"),
                     itemId, object->getName(), (newValue == nullptr) ? _T("deleted") : ((oldValue == nullptr) ? _T("created") : _T("updated")));
            }
            json_decref(oldValue);
            json_decref(newValue);
         }
         else  // User doesn't have MODIFY rights on object
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
            writeAuditLog(AUDIT_OBJECTS, false, dwObjectId, _T("Access denied on changing data collection configuration for object %s"), object->getName());
         }
      }
      else     // Object is not a node
      {
         response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Change status for one or more DCIs
 */
void ClientSession::changeDCIStatus(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
            int status = request.getFieldAsInt16(VID_DCI_STATUS);
            IntegerArray<uint32_t> dciList(request.getFieldAsUInt32(VID_NUM_ITEMS));
            request.getFieldAsInt32Array(VID_ITEM_LIST, &dciList);
            uint32_t successCount = 0;
            uint32_t failReason = RCC_SUCCESS;
            unique_ptr<IntegerArray<uint32_t>> result = static_cast<DataCollectionOwner&>(*object).setItemStatus(dciList, status, m_userId, true);
            for (int j = 0; j < result->size(); j++)
            {
               if (result->get(j) == RCC_SUCCESS)
               {
                  writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Data collection configuration item [%u] on object %s changed status to  %s"),
                     dciList.get(j), object->getName(), status == 0 ? _T("activated") : _T("disabled"));
                  successCount++;

               }
               else if (result->get(j) == RCC_ACCESS_DENIED)
               {
                  writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on changing data collection item [%u] state for object %s "),
                     dciList.get(j), object->getName(), status == 0 ? _T("activated") : _T("disabled"));
                  failReason |= RCC_ACCESS_DENIED;
               }
               else
               {
                  failReason |= RCC_INVALID_DCI_ID;
               }
            }
            if (result->size() == 1)
            {
               response.setField(VID_RCC, failReason);
               response.setFieldFromInt32Array(VID_ITEM_LIST, result.get());
            }
            else
            {
               if (successCount == result->size())
               {
                  response.setField(VID_RCC, RCC_SUCCESS);
               }
               else if (successCount == 0 && (failReason == RCC_ACCESS_DENIED || failReason == RCC_INVALID_DCI_ID))
               {
                  response.setField(VID_RCC, RCC_ACCESS_DENIED);
               }
               else
               {
                  response.setField(VID_RCC, RCC_PARTIAL_FAILURE);
               }
               response.setFieldFromInt32Array(VID_ITEM_LIST, result.get());
            }

            if (successCount > 0)
            {
               if (!static_cast<DataCollectionOwner&>(*object).isDCIChangeProcessingDeferred() ||
                   !m_openDataCollectionConfigurations.contains(object->getId()))
                  static_cast<DataCollectionOwner&>(*object).applyDCIChanges(false);
            }
         }
         else  // User doesn't have MODIFY rights on object
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on changing data collection configuration state for object %s"), object->getName());
         }
      }
      else     // Object is not a node
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Start new baseline for anomaly detection on given DCI and regenerate its anomaly profile in background
 */
void ClientSession::regenerateAnomalyProfile(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object == nullptr)
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   else if (!object->isDataCollectionTarget())
   {
      response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
   }
   else if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on regenerating anomaly profile");
   }
   else
   {
      uint32_t dciId = request.getFieldAsUInt32(VID_DCI_ID);
      shared_ptr<DCObject> dci = static_cast<DataCollectionTarget&>(*object).getDCObjectById(dciId, m_userId);
      if (dci == nullptr)
      {
         response.setField(VID_RCC, RCC_INVALID_DCI_ID);
      }
      else if ((dci->getType() != DCO_TYPE_ITEM) || !static_cast<DCItem&>(*dci).isAnomalyDetectionEnabled())
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
      else
      {
         RegenerateAnomalyProfileAsync(dciId, object->getId());
         writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"Anomaly profile regeneration for DCI \"%s\" [%u] on object \"%s\" [%u] started",
                  dci->getDescription().cstr(), dciId, object->getName(), object->getId());
         response.setField(VID_RCC, RCC_SUCCESS);
      }
   }

   sendMessage(response);
}

/**
 * Copy or move DCI from one node or template to another
 */
void ClientSession::copyDCI(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get source and destination
   shared_ptr<NetObj> sourceObject = FindObjectById(request.getFieldAsUInt32(VID_SOURCE_OBJECT_ID));
   shared_ptr<NetObj> destinationObject = FindObjectById(request.getFieldAsUInt32(VID_DESTINATION_OBJECT_ID));
   if ((sourceObject != nullptr) && (destinationObject != nullptr))
   {
      // Check object types
      if ((sourceObject->isDataCollectionTarget() || (sourceObject->getObjectClass() == OBJECT_TEMPLATE)) &&
		    (destinationObject->isDataCollectionTarget() || (destinationObject->getObjectClass() == OBJECT_TEMPLATE)))
      {
         bool doMove = request.getFieldAsBoolean(VID_MOVE_FLAG);
         // Check access rights
         uint32_t sourceAccess = OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG;
         if (doMove)
            sourceAccess |= OBJECT_ACCESS_MODIFY;
         if (request.getFieldAsUInt32(VID_NUM_ITEMS) > MAX_DCI_LIST_REQUEST_SIZE)
         {
            response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
         }
         else if (sourceObject->checkAccessRights(m_userId, sourceAccess) && destinationObject->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
            UINT32 i, *pdwItemList, dwNumItems;
            int iErrors = 0;

            // Get list of items to be copied/moved
            dwNumItems = request.getFieldAsUInt32(VID_NUM_ITEMS);
            pdwItemList = MemAllocArray<UINT32>(dwNumItems);
            request.getFieldAsInt32Array(VID_ITEM_LIST, dwNumItems, pdwItemList);

            // Copy items
            for(i = 0; i < dwNumItems; i++)
            {
               shared_ptr<DCObject> srcItem = static_cast<DataCollectionOwner&>(*sourceObject).getDCObjectById(pdwItemList[i], m_userId);
               if ((srcItem != nullptr) && srcItem->hasAccess(m_userId))
               {
                  DCObject *dstItem = srcItem->clone();
                  dstItem->setTemplateId(0, 0);
                  dstItem->changeBinding(CreateUniqueId(IDG_ITEM), static_pointer_cast<DataCollectionOwner>(destinationObject), false);
                  if (static_cast<DataCollectionOwner&>(*destinationObject).addDCObject(dstItem))
                  {
                     json_t *json = dstItem->toJson();
                     writeAuditLogWithValues(AUDIT_OBJECTS, true, destinationObject->getId(), nullptr, json, _T("Data collection configuration item [%u] on object %s copied from %s [%u]"),
                           dstItem->getId(), destinationObject->getName(), sourceObject->getName(), sourceObject->getId());
                     json_decref(json);
                     if (doMove)
                     {
                        // Delete original item
                        json = nullptr;
                        if (static_cast<DataCollectionOwner&>(*sourceObject).deleteDCObject(pdwItemList[i], true, m_userId, nullptr, &json))
                        {
                           writeAuditLogWithValues(AUDIT_OBJECTS, true, sourceObject->getId(), json, nullptr, _T("Data collection configuration item [%u] on object %s deleted (moved to %s [%u])"),
                                 pdwItemList[i], sourceObject->getName(), destinationObject->getName(), destinationObject->getId());
                        }
                        else
                        {
                           iErrors++;
                        }
                        json_decref(json);
                     }
                  }
                  else
                  {
                     delete dstItem;
                     iErrors++;
                  }
               }
               else
               {
                  iErrors++;
               }
            }

            // Cleanup
            MemFree(pdwItemList);
            if (!static_cast<DataCollectionOwner&>(*destinationObject).isDCIChangeProcessingDeferred() ||
                !m_openDataCollectionConfigurations.contains(destinationObject->getId()))
               static_cast<DataCollectionOwner&>(*destinationObject).applyDCIChanges(false);
            if (doMove &&
                (!static_cast<DataCollectionOwner&>(*sourceObject).isDCIChangeProcessingDeferred() ||
                 !m_openDataCollectionConfigurations.contains(sourceObject->getId())))
               static_cast<DataCollectionOwner&>(*sourceObject).applyDCIChanges(false);
            response.setField(VID_RCC, (iErrors == 0) ? RCC_SUCCESS : RCC_DCI_COPY_ERRORS);

            // Queue template/cluster update
            if ((destinationObject->getObjectClass() == OBJECT_TEMPLATE) || (destinationObject->getObjectClass() == OBJECT_CLUSTER))
               static_cast<DataCollectionOwner&>(*destinationObject).queueUpdate();
         }
         else  // User doesn't have enough rights on object(s)
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else     // Object(s) is not a node
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else  // No object(s) with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Perform bulk update of DCI set
 */
void ClientSession::bulkDCIUpdate(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
      {
         if (request.isFieldExist(VID_RETENTION_POLICY_ID) && !IsRetentionPolicyExist(request.getFieldAsUInt32(VID_RETENTION_POLICY_ID)))
         {
            response.setField(VID_RCC, RCC_INVALID_RETENTION_POLICY_ID);
         }
         else if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
            response.setField(VID_NUM_ITEMS, static_cast<DataCollectionOwner&>(*object).updateMultipleDCObjects(request, m_userId));
            if (!static_cast<DataCollectionOwner&>(*object).isDCIChangeProcessingDeferred() ||
                !m_openDataCollectionConfigurations.contains(object->getId()))
               static_cast<DataCollectionOwner&>(*object).applyDCIChanges(false);
            response.setField(VID_RCC, RCC_SUCCESS);
            writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Successful bulk DCI update"));
         }
         else  // User doesn't have MODIFY rights on object
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on DCI bulk update"));
         }
      }
      else     // Object is not a node
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Check if user has access to given DCI of given object through delegate object (object that displays
 * DCIs of other objects, like dashboard or network map). Delegate object must contain that DCI.
 */
bool ClientSession::checkDelegatedDciAccess(const NetObj& object, uint32_t delegateObjectId, uint32_t dciId, uint64_t additionalRights)
{
   shared_ptr<NetObj> delegateObject = FindObjectById(delegateObjectId);
   return (delegateObject != nullptr) && delegateObject->isDelegate() &&
          delegateObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ) &&
          object.checkAccessRights(m_userId, OBJECT_ACCESS_DELEGATED_READ | additionalRights) &&
          delegateObject->getAsDelegate()->containsDci(dciId);
}

/**
 * Send list of thresholds for DCI
 */
void ClientSession::sendDCIThresholds(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG) ||
          checkDelegatedDciAccess(*object, request.getFieldAsUInt32(VID_DELEGATE_OBJECT_ID), request.getFieldAsUInt32(VID_DCI_ID), OBJECT_ACCESS_READ_DC_CONFIG))
      {
			if (object->isDataCollectionTarget())
			{
				shared_ptr<DCObject> dci = static_cast<DataCollectionTarget&>(*object).getDCObjectById(request.getFieldAsUInt32(VID_DCI_ID), m_userId);
				if ((dci != nullptr) && (dci->getType() == DCO_TYPE_ITEM))
				{
				   if (dci->hasAccess(m_userId))
				   {
                  static_cast<DCItem&>(*dci).fillMessageWithThresholds(&response);
                  response.setField(VID_RCC, RCC_SUCCESS);
				   }
				   else
				   {
			         response.setField(VID_RCC, RCC_ACCESS_DENIED);
				   }
				}
				else
				{
					response.setField(VID_RCC, RCC_INVALID_DCI_ID);
				}
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on reading data collection configuration for object %s", object->getName());
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Resolve single DCI name
 */
uint32_t ClientSession::resolveDCIName(uint32_t nodeId, uint32_t dciId, WCHAR *metric, WCHAR *displayName, WCHAR *tag)
{
   uint32_t rcc;
   shared_ptr<NetObj> object = FindObjectById(nodeId);
   if (object != nullptr)
   {
		if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
		{
			if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
			{
				shared_ptr<DCObject> dci = static_cast<DataCollectionOwner&>(*object).getDCObjectById(dciId, m_userId);
				if (dci != nullptr)
				{
               wcslcpy(metric, dci->getName(), MAX_ITEM_NAME);
               wcslcpy(displayName, dci->getDescription(), MAX_DB_STRING);
               wcslcpy(tag, dci->getUserTag(), MAX_DCI_TAG_LENGTH);
					rcc = RCC_SUCCESS;
				}
				else
				{
               _sntprintf(metric, MAX_DB_STRING, _T("[%d]"), dciId);
               _sntprintf(displayName, MAX_DB_STRING, _T("[%d]"), dciId);
               tag[0] = 0;
					rcc = RCC_SUCCESS;
				}
			}
			else
			{
				rcc = RCC_ACCESS_DENIED;
			}
		}
		else
		{
	      rcc = RCC_INCOMPATIBLE_OPERATION;
		}
   }
   else
   {
      rcc = RCC_INVALID_OBJECT_ID;
   }
   return rcc;
}

/**
 * Resolve DCI identifiers to names
 */
void ClientSession::resolveDCINames(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   IntegerArray<uint32_t> nodeList, dciList;
   request.getFieldAsInt32Array(VID_NODE_LIST, &nodeList);
   request.getFieldAsInt32Array(VID_DCI_LIST, &dciList);

   uint32_t rcc = RCC_INVALID_ARGUMENT;
   int count = std::min(nodeList.size(), dciList.size());
   int i = 0;
   uint32_t fieldId = VID_DCI_LIST_BASE;
   for(; i < count; i++)
   {
      WCHAR metric[MAX_ITEM_NAME], displayName[MAX_DB_STRING], tag[MAX_DCI_TAG_LENGTH];
      rcc = resolveDCIName(nodeList.get(i), dciList.get(i), metric, displayName, tag);
      if (rcc != RCC_SUCCESS)
         break;
      response.setField(fieldId++, dciList.get(i));
      response.setField(fieldId++, metric);
      response.setField(fieldId++, displayName);
      response.setField(fieldId++, tag);
   }
   response.setField(VID_NUM_ITEMS, static_cast<uint32_t>(i));

   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Test DCI transformation script
 */
void ClientSession::testDCITransformation(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG))
         {
				TCHAR *script = request.getFieldAsString(VID_SCRIPT);
				if (script != nullptr)
				{
				   shared_ptr<DCObjectInfo> dcObjectInfo;
				   if (request.isFieldExist(VID_DCI_ID))
				   {
				      uint32_t dciId = request.getFieldAsUInt32(VID_DCI_ID);
				      shared_ptr<DCObject> dcObject = static_cast<DataCollectionTarget&>(*object).getDCObjectById(dciId, m_userId);
				      dcObjectInfo = make_shared<DCObjectInfo>(request, dcObject.get());
				   }

				   TCHAR value[256], result[256];
					request.getFieldAsString(VID_VALUE, value, sizeof(value) / sizeof(TCHAR));
               bool success = DCItem::testTransformation(static_cast<DataCollectionTarget*>(object.get()), dcObjectInfo, script, value,
                     new NXSL_UserSecurityContext(this), result, sizeof(result) / sizeof(TCHAR));
					MemFree(script);
					msg.setField(VID_RCC, RCC_SUCCESS);
					msg.setField(VID_EXECUTION_STATUS, success);
					msg.setField(VID_EXECUTION_RESULT, result);
				}
				else
				{
	            msg.setField(VID_RCC, RCC_INVALID_ARGUMENT);
				}
         }
         else  // User doesn't have rights to read data collection configuration
         {
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on reading data collection configuration for object %s", object->getName());
            msg.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else     // Object is not a node
      {
         msg.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else  // No object with given ID
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   // Send response
   sendMessage(&msg);
}

/**
 * List DCI retention policies
 */
void ClientSession::listRetentionPolicies(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   FillRetentionPolicyListMessage(&response);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Create or modify DCI retention policy
 */
void ClientSession::updateRetentionPolicy(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      uint32_t policyId = 0;
      response.setField(VID_RCC, ModifyRetentionPolicy(RetentionPolicy(request), &policyId, this));
      response.setField(VID_RETENTION_POLICY_ID, policyId);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on modifying DCI retention policy [%u]", request.getFieldAsUInt32(VID_RETENTION_POLICY_ID));
   }
   sendMessage(response);
}

/**
 * Delete DCI retention policy
 */
void ClientSession::deleteRetentionPolicy(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t policyId = request.getFieldAsUInt32(VID_RETENTION_POLICY_ID);
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      response.setField(VID_RCC, DeleteRetentionPolicy(policyId, this));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting DCI retention policy [%u]", policyId);
   }
   sendMessage(response);
}

/**
 * Get list of configured DCI summary tables
 */
void ClientSession::getSummaryTables(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, GetSummaryTablesIntoMessage(&response, m_userId));
   sendMessage(response);
}

/**
 * Get details of DCI summary table
 */
void ClientSession::getSummaryTableDetails(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

	if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SUMMARY_TBLS)
	{
      uint32_t id = request.getFieldAsUInt32(VID_SUMMARY_TABLE_ID);
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT menu_path,title,node_filter,flags,columns,guid,table_dci_name FROM dci_summary_tables WHERE id=?");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, id);
         DB_RESULT hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            if (DBGetNumRows(hResult) > 0)
            {
               TCHAR buffer[256];
               msg.setField(VID_SUMMARY_TABLE_ID, id);
               msg.setField(VID_MENU_PATH, DBGetField(hResult, 0, 0, buffer, 256));
               msg.setField(VID_TITLE, DBGetField(hResult, 0, 1, buffer, 256));
               TCHAR *tmp = DBGetField(hResult, 0, 2, nullptr, 0);
               if (tmp != nullptr)
               {
                  msg.setField(VID_FILTER, tmp);
                  free(tmp);
               }
               msg.setField(VID_FLAGS, DBGetFieldULong(hResult, 0, 3));
               tmp = DBGetField(hResult, 0, 4, nullptr, 0);
               if (tmp != nullptr)
               {
                  msg.setField(VID_COLUMNS, tmp);
                  free(tmp);
               }
               uuid guid = DBGetFieldGUID(hResult, 0, 5);
               msg.setField(VID_GUID, guid);
               msg.setField(VID_DCI_NAME, DBGetField(hResult, 0, 6, buffer, 256));

               IntegerArray<uint32_t> acl;
               GetSummaryTableACL(id, &acl);
               msg.setFieldFromInt32Array(VID_ACL, acl);
            }
            else
            {
               msg.setField(VID_RCC, RCC_INVALID_SUMMARY_TABLE_ID);
            }
            DBFreeResult(hResult);
         }
         else
         {
            msg.setField(VID_RCC, RCC_DB_FAILURE);
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         msg.setField(VID_RCC, RCC_DB_FAILURE);
      }
      DBConnectionPoolReleaseConnection(hdb);
	}
	else
	{
		msg.setField(VID_RCC, RCC_ACCESS_DENIED);
	}

   // Send response
   sendMessage(&msg);
}

/**
 * Modify DCI summary table
 */
void ClientSession::modifySummaryTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SUMMARY_TBLS)
   {
      uint32_t id;
      uint32_t rcc = ModifySummaryTable(request, &id);
      response.setField(VID_RCC, rcc);
      response.setField(VID_SUMMARY_TABLE_ID, id);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, _T("DCI summary table [%u] updated"), id);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on updating DCI summary table [%u]"), request.getFieldAsUInt32(VID_SUMMARY_TABLE_ID));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Delete DCI summary table
 */
void ClientSession::deleteSummaryTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t tableId = request.getFieldAsUInt32(VID_SUMMARY_TABLE_ID);
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SUMMARY_TBLS)
   {
      uint32_t rcc = DeleteSummaryTable(tableId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, _T("DCI summary table [%u] deleted"), tableId);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on deleting DCI summary table [%u]"), tableId);
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Clean configuration and collected data of DCIs on agent
 */
void ClientSession::cleanAgentDciConfiguration(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t objectId = request.getFieldAsUInt32(VID_NODE_ID);
	shared_ptr<NetObj> object = FindObjectById(objectId);
	if (object != nullptr)
	{
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
		{
			if (object->getObjectClass() == OBJECT_NODE)
			{
            shared_ptr<AgentConnectionEx> conn = static_cast<Node&>(*object).createAgentConnection();
            if (conn != nullptr)
            {
               static_cast<Node&>(*object).clearDataCollectionConfigFromAgent(conn.get());
               response.setField(VID_RCC, RCC_SUCCESS);
            }
            else
            {
               response.setField(VID_RCC, RCC_NO_CONNECTION_TO_AGENT);
            }
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
	}

   sendMessage(response);
}

/**
 * Triggers offline DCI configuration synchronization with node
 */
void ClientSession::resyncAgentDciConfiguration(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t objectId = request.getFieldAsUInt32(VID_NODE_ID);
	shared_ptr<NetObj> node = FindObjectById(objectId);
   if (node != nullptr)
	{
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
		{
			if (node->getObjectClass() == OBJECT_NODE)
			{
			   static_cast<Node&>(*node).scheduleDataCollectionSyncWithAgent();
				response.setField(VID_RCC, RCC_SUCCESS);
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
	}

   sendMessage(response);
}

/**
 * Resolve object DCO's by regex, if objectNameRegex is nullptr, objectId will be used instead
 *
 * @param objectId for single object
 * @param objectNameRegex for multiple objects
 * @param dciRegex
 * @param searchByName
 * @return
 */
unique_ptr<SharedObjectArray<DCObject>> ClientSession::resolveDCOsByRegex(UINT32 objectId, const TCHAR *objectNameRegex, const TCHAR *dciRegex, bool searchByName)
{
   if (dciRegex == nullptr || dciRegex[0] == 0)
      return unique_ptr<SharedObjectArray<DCObject>>();

   unique_ptr<SharedObjectArray<DCObject>> dcoList;

   if (objectNameRegex == nullptr || objectNameRegex[0] == 0)
   {
      shared_ptr<NetObj> object = FindObjectById(objectId);
      if ((object != nullptr) && object->isDataCollectionTarget() && object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
         dcoList = static_cast<DataCollectionTarget&>(*object).getDCObjectsByRegex(dciRegex, searchByName, m_userId);
   }
   else
   {
      unique_ptr<SharedObjectArray<NetObj>> objects = FindObjectsByRegex(objectNameRegex);
      if (objects != nullptr)
      {
         dcoList = make_unique<SharedObjectArray<DCObject>>();
         for(int i = 0; i < objects->size(); i++)
         {
            NetObj *object = objects->get(i);
            if (object->isDataCollectionTarget() && object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
            {
               unique_ptr<SharedObjectArray<DCObject>> nodeDcoList = static_cast<DataCollectionTarget&>(*object).getDCObjectsByRegex(dciRegex, searchByName, m_userId);
               if (nodeDcoList != nullptr)
               {
                  for(int n = 0; n < nodeDcoList->size(); n++)
                  {
                     dcoList->add(nodeDcoList->getShared(n));
                  }
               }
            }
         }
      }
   }

   return dcoList;
}

/**
 * Get a list of dci's matched by regex
 *
 * @param request
 */
void ClientSession::getMatchingDCI(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   TCHAR objectName[MAX_OBJECT_NAME], dciName[MAX_OBJECT_NAME];
   objectName[0] = 0, dciName[0] = 0;
   uint32_t objectId = 0;

   if (request.isFieldExist(VID_OBJECT_NAME))
      request.getFieldAsString(VID_OBJECT_NAME, objectName, MAX_OBJECT_NAME);
   else
      objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   uint32_t flags = request.getFieldAsInt32(VID_FLAGS);
   request.getFieldAsString(VID_DCI_NAME, dciName, MAX_OBJECT_NAME);

   unique_ptr<SharedObjectArray<DCObject>> dcoList = resolveDCOsByRegex(objectId, objectName, dciName, (flags & DCI_RES_SEARCH_NAME));
   if (dcoList != nullptr)
   {
      uint32_t dciBase = VID_DCI_VALUES_BASE, count = 0;
      for(int i = 0; i < dcoList->size(); i++)
      {
         if (dcoList->get(i)->getType() == DCO_TYPE_ITEM)
         {
            dcoList->get(i)->fillLastValueSummaryMessage(&response, dciBase);
            dciBase += 50;
            count++;
         }
      }
      response.setField(VID_NUM_ITEMS, count);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
   }

   sendMessage(&response);
}

/**
 * Find DCI by given parameters
 * Expected input parameters:
 * VID_OBJECT_ID                 Root object id
 * VID_SEARCH_PATTERN            Search string
 *
 * Return values:
 * VID_NUM_ITEMS                 Number of found DCIs
 * VID_DCI_VALUES_BASE           DCI last value summaries, 50 fields per DCI
 * VID_RCC                       Request Completion Code
 */
void ClientSession::findDci(const NXCPMessage &request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> rootObject = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (rootObject != nullptr)
   {
      if (rootObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         SearchQuery query(request.getFieldAsSharedString(VID_SEARCH_PATTERN));
         SharedObjectArray<DCObject> result(0, 64);

         SharedObjectArray<DataCollectionTarget> targets;
         if (rootObject->isDataCollectionTarget())
         {
            targets.add(static_pointer_cast<DataCollectionTarget>(rootObject));
         }
         rootObject->addChildDCTargetsToList(&targets, m_userId);
         for(int i = 0; i < targets.size(); i++)
         {
            if (targets.get(i)->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
               targets.get(i)->findDcis(query, m_userId, &result);
         }

         uint32_t fieldId = VID_DCI_VALUES_BASE;
         uint32_t count = 0;
         for(const shared_ptr<DCObject>& dci : result)
         {
            dci->fillLastValueSummaryMessage(&response, fieldId);
            fieldId += 50;
            count++;
         }
         response.setField(VID_NUM_ITEMS, count);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}
