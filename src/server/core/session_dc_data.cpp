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
** File: session_dc_data.cpp
**
**/

#include "nxcore.h"
#include <nxtask.h>
#include "session.h"

/**
 * Externals
 */
extern ThreadPool *g_dataCollectorThreadPool;

bool RecalculateDCIValues(DataCollectionTarget *object, DCItem *dci, BackgroundTask *task);

/**
 * Recalculate values for DCI
 */
void ClientSession::recalculateDCIValues(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
            uint32_t dciId = request.getFieldAsUInt32(VID_DCI_ID);
            debugPrintf(4, _T("recalculateDCIValues: request for DCI %d at target %s [%u]"), dciId, object->getName(), object->getId());
            shared_ptr<DCObject> dci = static_cast<DataCollectionTarget&>(*object).getDCObjectById(dciId, m_userId);
            if (dci != nullptr)
            {
               if (dci->getType() == DCO_TYPE_ITEM)
               {
                  debugPrintf(4, _T("recalculateDCIValues: DCI \"%s\" [%u] at target %s [%u]"), dci->getDescription().cstr(), dciId, object->getName(), object->getId());

                  TCHAR description[1024];
                  _sntprintf(description, 1024, _T("Recalculate values for DCI \"%s\" on %s"), dci->getDescription().cstr(), object->getName());

                  DCItem *dciWorkCopy = new DCItem(static_cast<DCItem*>(dci.get()), true);
                  CreateBackgroundTask(g_dataCollectorThreadPool,
                     [object, dciWorkCopy] (BackgroundTask *task) -> bool
                     {
                        bool success = RecalculateDCIValues(static_cast<DataCollectionTarget*>(object.get()), dciWorkCopy, task);
                        delete dciWorkCopy;
                        return success;
                     }, description, 0, m_userId, object->getId());

                  writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Data recalculation for DCI \"%s\" [%u] on object \"%s\" [%u] started"),
                           dci->getDescription().cstr(), dci->getId(), object->getName(), object->getId());
                  response.setField(VID_RCC, RCC_SUCCESS);
               }
               else
               {
                  response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
               }
            }
            else
            {
               response.setField(VID_RCC, RCC_INVALID_DCI_ID);
               debugPrintf(4, _T("recalculateDCIValues: DCI [%u] at target %s [%u] not found"), dciId, object->getName(), object->getId());
            }
         }
         else  // User doesn't have MODIFY rights on object
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on recalculating DCI data"));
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
 * Clear all collected data for DCI
 */
void ClientSession::clearDCIData(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
				uint32_t dciId = request.getFieldAsUInt32(VID_DCI_ID);
				debugPrintf(4, _T("ClearDCIData: request for DCI %d at node %d"), dciId, object->getId());
            shared_ptr<DCObject> dci = static_cast<DataCollectionOwner&>(*object).getDCObjectById(dciId, m_userId);
				if (dci != nullptr)
				{
					response.setField(VID_RCC, dci->deleteAllData() ? RCC_SUCCESS : RCC_DB_FAILURE);
					debugPrintf(4, _T("ClearDCIData: DCI %d at node %d"), dciId, object->getId());
	            writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Collected data for DCI \"%s\" [%d] on object \"%s\" [%d] cleared"),
	                     dci->getDescription().cstr(), dci->getId(), object->getName(), object->getId());
               notify(NX_NOTIFY_FORCE_DCI_POLL, object->getId());
				}
				else
				{
					response.setField(VID_RCC, RCC_INVALID_DCI_ID);
					debugPrintf(4, _T("ClearDCIData: DCI %d at node %d not found"), dciId, object->getId());
				}
         }
         else  // User doesn't have DELETE rights on object
         {
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on clear DCI data"));
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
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

   // Send response
   sendMessage(response);
}

/**
 * Delete single entry from collected DCI data
 */
void ClientSession::deleteDCIEntry(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
            uint32_t dciId = request.getFieldAsUInt32(VID_DCI_ID);
            debugPrintf(4, _T("DeleteDCIEntry: request for DCI %d at node %d"), dciId, object->getId());
            shared_ptr<DCObject> dci = static_cast<DataCollectionOwner&>(*object).getDCObjectById(dciId, m_userId);
            if (dci != nullptr)
            {
               msg.setField(VID_RCC, dci->deleteEntry(request.getFieldAsTimestamp(VID_TIMESTAMP_MS)) ? RCC_SUCCESS : RCC_DB_FAILURE);
               debugPrintf(4, _T("DeleteDCIEntry: DCI %d at node %d"), dciId, object->getId());
               writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Collected data entry for DCI \"%s\" [%d] on object \"%s\" [%d] was deleted"),
                        dci->getDescription().cstr(), dci->getId(), object->getName(), object->getId());
            }
            else
            {
               msg.setField(VID_RCC, RCC_INVALID_DCI_ID);
               debugPrintf(4, _T("DeleteDCIEntry: DCI %d at node %d not found"), dciId, object->getId());
            }
         }
         else  // User doesn't have DELETE rights on object
         {
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on clear DCI data"));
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
 * Force DCI data poll for given DCI
 */
void ClientSession::forceDCIPoll(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
         {
				uint32_t dciId = request.getFieldAsUInt32(VID_DCI_ID);
				debugPrintf(4, _T("ForceDCIPoll: request for DCI %d at node %d"), dciId, object->getId());
            shared_ptr<DCObject> dci = static_cast<DataCollectionOwner&>(*object).getDCObjectById(dciId, m_userId);
				if (dci != nullptr)
				{
				   if (dci->hasAccess(m_userId))
				   {
                  dci->requestForcePoll(m_id);
                  response.setField(VID_RCC, RCC_SUCCESS);
                  debugPrintf(4, _T("ForceDCIPoll: DCI %d at node %d"), dciId, object->getId());
                  writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Forced DCI poll initiated for DCI \"%s\" [%u]"), dci->getDescription().cstr(), dci->getId());
				   }
				   else  // User doesn't have access to this DCI
				   {
		            response.setField(VID_RCC, RCC_ACCESS_DENIED);
		            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on forced poll for DCI \"%s\" [%u]"), dci->getDescription().cstr(), dci->getId());
				   }
				}
				else
				{
					response.setField(VID_RCC, RCC_INVALID_DCI_ID);
					debugPrintf(4, _T("ForceDCIPoll: DCI %d at node %d not found"), dciId, object->getId());
				}
         }
         else  // User doesn't have READ rights on object
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on forced DCI poll"));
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
 * Process results from aggregated SELECT statement for DCI data
 */
static void ProcessAggregatedDataSelectResults(DB_UNBUFFERED_RESULT hResult, ClientSession *session, uint32_t requestId)
{
   ByteStream data(32768);
   data.writeB(static_cast<int32_t>(0));  // Placeholder for number of rows
   data.writeB(static_cast<int16_t>(DCI_DT_FLOAT));  // Aggregated data is always double
   data.writeB(static_cast<uint16_t>(0x0002));  // Options: aggregated flag

   int32_t rows = 0;
   while(DBFetch(hResult))
   {
      rows++;
      data.writeB(DBGetFieldInt64(hResult, 0));   // Bucket timestamp
      data.writeB(DBGetFieldDouble(hResult, 1));  // Average
      data.writeB(DBGetFieldDouble(hResult, 2));  // Min
      data.writeB(DBGetFieldDouble(hResult, 3));  // Max
   }
   data.seek(0, SEEK_SET);
   data.writeB(rows);

   NXCP_MESSAGE *msg = CreateRawNXCPMessage(CMD_DCI_DATA, requestId, 0, data.buffer(), data.size(), nullptr, session->isCompressionEnabled());
   session->sendRawMessage(msg);
   MemFree(msg);
}

/**
 * Process results from a tier read against the hourly or daily aggregate table.
 *
 * For AVG/MIN/MAX the wire shape matches the raw single-value path: bucket_start_ms + double.
 * For MINMAX the row carries three doubles (avg, min, max) — the same shape as on-the-fly
 * bucketing — signaled by option bit 0x0002. Option bit 0x0008 indicates a trailing int32
 * sample_count is appended to every row (always set by tier reads — the client uses it for
 * hover tooltips and sample-weighted averages).
 */
static void ProcessTieredDataSelectResults(DB_UNBUFFERED_RESULT hResult, ClientSession *session, uint32_t requestId,
         DciAggregationFunction function)
{
   bool minmax = (function == DCI_HAGG_MINMAX);
   uint16_t options = (minmax ? 0x0002 : 0x0000) | 0x0008;

   ByteStream data(32768);
   data.writeB(static_cast<int32_t>(0));   // Placeholder for number of rows
   data.writeB(static_cast<int16_t>(DCI_DT_FLOAT));   // Tier values are always double
   data.writeB(options);

   int32_t rows = 0;
   while(DBFetch(hResult))
   {
      rows++;
      data.writeB(DBGetFieldInt64(hResult, 0));     // bucket_start (ms)
      data.writeB(DBGetFieldDouble(hResult, 1));    // single value (avg/min/max), or avg when minmax
      int sampleCountColumn;
      if (minmax)
      {
         data.writeB(DBGetFieldDouble(hResult, 2)); // min
         data.writeB(DBGetFieldDouble(hResult, 3)); // max
         sampleCountColumn = 4;
      }
      else
      {
         sampleCountColumn = 2;
      }
      data.writeB(static_cast<int32_t>(DBGetFieldLong(hResult, sampleCountColumn)));
   }
   data.seek(0, SEEK_SET);
   data.writeB(rows);

   NXCP_MESSAGE *msg = CreateRawNXCPMessage(CMD_DCI_DATA, requestId, 0, data.buffer(), data.size(), nullptr, session->isCompressionEnabled());
   session->sendRawMessage(msg);
   MemFree(msg);
}

/**
 * Process results from SELECT statement for DCI data
 */
static void ProcessDataSelectResults(DB_UNBUFFERED_RESULT hResult, ClientSession *session, uint32_t requestId,
         const shared_ptr<DCObject>& dci, HistoricalDataType historicalDataType, const TCHAR *dataColumn, const TCHAR *instance)
{
   int16_t dataType;
   switch(dci->getType())
   {
      case DCO_TYPE_ITEM:
         dataType = (historicalDataType == HDT_RAW) ? static_cast<DCItem&>(*dci).getDataType() : static_cast<DCItem&>(*dci).getTransformedDataType();
         break;
      case DCO_TYPE_TABLE:
         dataType = static_cast<DCTable&>(*dci).getColumnDataType(dataColumn);
         break;
      default:
         dataType = DCI_DT_STRING;
         break;
   }

   ByteStream data(32768);
   data.writeB(static_cast<int32_t>(0));  // Placeholder for number of rows
   data.writeB(dataType);
   data.writeB(static_cast<uint16_t>((historicalDataType == HDT_RAW_AND_PROCESSED) ? 1 : 0));   // Options

   // Fill memory block with records
   int32_t rows = 0;
   wchar_t textBuffer[MAX_DCI_STRING_VALUE];
   while(DBFetch(hResult))
   {
      rows++;
      data.writeB(DBGetFieldInt64(hResult, 0));
      if (dci->getType() == DCO_TYPE_ITEM)
      {
         switch(dataType)
         {
            case DCI_DT_INT:
               data.writeB(DBGetFieldLong(hResult, 1));
               break;
            case DCI_DT_UINT:
            case DCI_DT_COUNTER32:
               data.writeB(DBGetFieldULong(hResult, 1));
               break;
            case DCI_DT_INT64:
               data.writeB(DBGetFieldInt64(hResult, 1));
               break;
            case DCI_DT_UINT64:
            case DCI_DT_COUNTER64:
               data.writeB(DBGetFieldUInt64(hResult, 1));
               break;
            case DCI_DT_FLOAT:
               data.writeB(DBGetFieldDouble(hResult, 1));
               break;
            case DCI_DT_STRING:
               DBGetField(hResult, 1, textBuffer, MAX_DCI_STRING_VALUE);
               data.writeNXCPString(textBuffer);
               break;
         }

         if (historicalDataType == HDT_RAW_AND_PROCESSED)
         {
            DBGetField(hResult, 2, textBuffer, MAX_DCI_STRING_VALUE);
            data.writeNXCPString(textBuffer);
         }
      }
      else
      {
         char *encodedTable = DBGetFieldUTF8(hResult, 1, nullptr, 0);
         if (encodedTable != nullptr)
         {
            Table *table = Table::createFromPackedXML(encodedTable);
            if (table != nullptr)
            {
               int row = table->findRowByInstance(instance);
               int col = table->getColumnIndex(dataColumn);
               switch(dataType)
               {
                  case DCI_DT_INT:
                     data.writeB(table->getAsInt(row, col));
                     break;
                  case DCI_DT_UINT:
                  case DCI_DT_COUNTER32:
                     data.writeB(table->getAsUInt(row, col));
                     break;
                  case DCI_DT_INT64:
                     data.writeB(table->getAsInt64(row, col));
                     break;
                  case DCI_DT_UINT64:
                  case DCI_DT_COUNTER64:
                     data.writeB(table->getAsUInt64(row, col));
                     break;
                  case DCI_DT_FLOAT:
                     data.writeB(table->getAsDouble(row, col));
                     break;
                  case DCI_DT_STRING:
                     data.writeNXCPString(CHECK_NULL_EX(table->getAsString(row, col)));
                     break;
               }
               delete table;
            }
            MemFree(encodedTable);
         }
      }
   }
   data.seek(0, SEEK_SET);
   data.writeB(rows);

   // Prepare and send raw message with fetched data
   NXCP_MESSAGE *msg = CreateRawNXCPMessage(CMD_DCI_DATA, requestId, 0, data.buffer(), data.size(), nullptr, session->isCompressionEnabled());
   session->sendRawMessage(msg);
   MemFree(msg);
}

/**
 * Process results from SELECT statement for table DCI data with full tables as result
 */
static void ProcessTableDataSelectResults(DB_UNBUFFERED_RESULT hResult, ClientSession *session, uint32_t requestId)
{
   NXCPMessage msg(CMD_DCI_DATA, requestId);
   while(DBFetch(hResult))
   {
      char *encodedTable = DBGetFieldUTF8(hResult, 1, nullptr, 0);
      if (encodedTable != nullptr)
      {
         Table *table = Table::createFromPackedXML(encodedTable);
         if (table != nullptr)
         {
            msg.setField(VID_TIMESTAMP_MS, DBGetFieldInt64(hResult, 0));
            table->fillMessage(&msg, 0, -1);
            delete table;
            session->sendMessage(msg);
            msg.deleteAllFields();
         }
         MemFree(encodedTable);
      }
   }

   msg.setField(VID_TIMESTAMP_MS, static_cast<int64_t>(0));   // End of data indicator
   session->sendMessage(msg);
}

/**
 * Get collected data for table or simple DCI
 */
bool ClientSession::getCollectedDataFromDB(const NXCPMessage& request, NXCPMessage *response, const DataCollectionTarget& dcTarget, int dciType, HistoricalDataType historicalDataType)
{
	// Find DCI object
	shared_ptr<DCObject> dci = dcTarget.getDCObjectById(request.getFieldAsUInt32(VID_DCI_ID), 0);
	if (dci == nullptr)
	{
		response->setField(VID_RCC, RCC_INVALID_DCI_ID);
		return false;
	}

	if (!dci->hasAccess(m_userId))
	{
      response->setField(VID_RCC, RCC_ACCESS_DENIED);
      return false;
	}

	// DCI type in request should match actual DCI type
	// "full table" request type is only available for table DCIs
	// "raw" request type is only available for single value DCI
	if ((dci->getType() != dciType) || ((historicalDataType == HDT_FULL_TABLE) && (dciType != DCO_TYPE_TABLE)) ||
	    (((historicalDataType == HDT_RAW) || (historicalDataType == HDT_RAW_AND_PROCESSED)) && (dciType != DCO_TYPE_ITEM)))
	{
		response->setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
		return false;
	}

	// Check that all required data present in message
	if ((dciType == DCO_TYPE_TABLE) && (historicalDataType != HDT_FULL_TABLE) && (!request.isFieldExist(VID_DATA_COLUMN) || !request.isFieldExist(VID_INSTANCE)))
	{
		response->setField(VID_RCC, RCC_INVALID_ARGUMENT);
		return false;
	}

	// Get request parameters
	uint32_t maxRows = request.getFieldAsUInt32(VID_MAX_ROWS);
	uint32_t maxDataPoints = request.getFieldAsUInt32(VID_MAX_DATA_POINTS);
	int64_t timeFrom = request.getFieldAsInt64(VID_TIME_FROM);
	int64_t timeTo = request.getFieldAsInt64(VID_TIME_TO);

	// Phase 4 tier dispatch: explicit tier + function selection (defaults: AUTO + AVG).
	// VID_TIME_FROM / VID_TIME_TO are already in milliseconds (matches Date.getTime() on Java side).
	DciTier requestedTier = static_cast<DciTier>(request.getFieldAsInt16(VID_DCI_TIER));
	DciAggregationFunction aggFunction = static_cast<DciAggregationFunction>(request.getFieldAsInt16(VID_DCI_AGG_FUNCTION));
	int autoSelectThreshold = ConfigReadInt(L"DataCollection.Aggregation.MaxAutoSelectPoints", 5000);
	// Hourly and daily tiers hold aggregates of processed values only, so requests for raw values are served from the raw tier
	DciTier resolvedTier = ResolveDciTier((historicalDataType == HDT_PROCESSED) ? requestedTier : DCI_TIER_RAW, *dci, dciType, timeFrom, timeTo,
	         dcTarget.getRuntimeFlags(), autoSelectThreshold);

	// Check if aggregation is applicable (only for numeric single-value DCIs, raw values are checked by their own
	// data type, raw and processed values together are not aggregated)
	bool useAggregation = (maxDataPoints > 0) && (dciType == DCO_TYPE_ITEM) &&
	   (((historicalDataType == HDT_PROCESSED) && (static_cast<DCItem&>(*dci).getTransformedDataType() != DCI_DT_STRING)) ||
	    ((historicalDataType == HDT_RAW) && (static_cast<DCItem&>(*dci).getDataType() != DCI_DT_STRING))) &&
	   (timeFrom != 0) && (timeTo != 0) && (timeTo > timeFrom) &&
	   (resolvedTier == DCI_TIER_RAW);

	if ((maxRows == 0) || (maxRows > MAX_DCI_DATA_RECORDS))
		maxRows = MAX_DCI_DATA_RECORDS;

	// If only last value requested, try to get it from cache first
	if ((maxRows == 1) && (timeTo == 0) && (historicalDataType == HDT_PROCESSED))
	{
	   debugPrintf(7, _T("getCollectedDataFromDB: maxRows set to 1, will try to read cached value"));

      TCHAR dataColumn[MAX_COLUMN_NAME] = _T("");
      ItemValue value;

	   if (dciType == DCO_TYPE_ITEM)
	   {
	      ItemValue *v = static_cast<DCItem&>(*dci).getInternalLastValue();
	      if (v == nullptr)
	         goto read_from_db;
	      value = *v;
	      delete v;
	   }
	   else
	   {
         request.getFieldAsString(VID_DATA_COLUMN, dataColumn, MAX_COLUMN_NAME);
         shared_ptr<Table> t = static_cast<DCTable&>(*dci).getLastValue();
         if (t == nullptr)
            goto read_from_db;

         int column = t->getColumnIndex(dataColumn);
         if (column == -1)
            goto read_from_db;

         wchar_t instance[256];
         request.getFieldAsString(VID_INSTANCE, instance, 256);
         int row = t->findRowByInstance(instance);

         switch(static_cast<DCTable*>(dci.get())->getColumnDataType(dataColumn))
         {
            case DCI_DT_INT:
               value = (row != -1) ? t->getAsInt(row, column) : (int32_t)0;
               break;
            case DCI_DT_UINT:
            case DCI_DT_COUNTER32:
               value = (row != -1) ? t->getAsUInt(row, column) : (uint32_t)0;
               break;
            case DCI_DT_INT64:
               value = (row != -1) ? t->getAsInt64(row, column) : (int64_t)0;
               break;
            case DCI_DT_UINT64:
            case DCI_DT_COUNTER64:
               value = (row != -1) ? t->getAsUInt64(row, column) : (uint64_t)0;
               break;
            case DCI_DT_FLOAT:
               value = (row != -1) ? t->getAsDouble(row, column) : (double)0;
               break;
            case DCI_DT_STRING:
               value = (row != -1) ? t->getAsString(row, column) : _T("");
               break;
         }
	   }

      // Send CMD_REQUEST_COMPLETED message
      response->setField(VID_RCC, RCC_SUCCESS);
      if (dciType == DCO_TYPE_ITEM)
      {
         DCItem* dciItem = static_cast<DCItem*>(dci.get());
         dciItem->fillMessageWithThresholds(response);
         response->setField(VID_CURRENT_SEVERITY, dciItem->getThresholdSeverity());
         response->setField(VID_UNITS_NAME, dciItem->getUnitName());
         response->setField(VID_MULTIPLIER, dciItem->getMultiplier());
         response->setField(VID_USE_MULTIPLIER, dciItem->getUseMultiplier());
         response->setField(VID_MAPPING_TABLE_ID, dciItem->getMappingTableId());
      }
      response->setField(VID_DCI_NAME, dci->getName());
      response->setField(VID_DESCRIPTION, dci->getDescription());
      int dataSource = dci->getDataSource();
      response->setField(VID_POLLING_INTERVAL, ((dataSource != DS_PUSH_AGENT) && (dataSource != DS_OTLP) && (dataSource != DS_COMPUTED)) ? dci->getEffectivePollingInterval() : 0);
      response->setField(VID_STORE_CHANGES_ONLY, dci->isStoreChangesOnly());
      response->setField(VID_DCI_STATUS, static_cast<uint16_t>(dci->getStatus()));
      response->setField(VID_ERROR_COUNT, dci->getErrorCount());
      response->setField(VID_LAST_COLLECTION_ERROR, static_cast<uint16_t>(dci->getLastCollectionError()));
      response->setField(VID_DCI_TIER_USED, static_cast<int16_t>(DCI_TIER_RAW));
      sendMessage(response);

      int16_t dataType;
      switch(dciType)
      {
         case DCO_TYPE_ITEM:
            dataType = static_cast<DCItem*>(dci.get())->getTransformedDataType();
            break;
         case DCO_TYPE_TABLE:
            dataType = static_cast<DCTable*>(dci.get())->getColumnDataType(dataColumn);
            break;
         default:
            dataType = DCI_DT_STRING;
            break;
      }

      ByteStream data(4096);
      data.writeB(static_cast<int32_t>(1));  // Number of rows
      data.writeB(dataType);
      data.writeB(static_cast<uint16_t>(0));   // Options

      data.writeB(dci->getLastPollTime().asMilliseconds());
      switch(dataType)
      {
         case DCI_DT_INT:
            data.writeB(value.getInt32());
            break;
         case DCI_DT_UINT:
         case DCI_DT_COUNTER32:
            data.writeB(value.getUInt32());
            break;
         case DCI_DT_INT64:
            data.writeB(value.getInt64());
            break;
         case DCI_DT_UINT64:
         case DCI_DT_COUNTER64:
            data.writeB(value.getUInt64());
            break;
         case DCI_DT_FLOAT:
            data.writeB(value.getDouble());
            break;
         case DCI_DT_STRING:
            data.writeNXCPString(value.getString());
            break;
      }

      // Prepare and send raw message with fetched data
      NXCP_MESSAGE *msg = CreateRawNXCPMessage(CMD_DCI_DATA, request.getId(), 0, data.buffer(), data.size(), nullptr, isCompressionEnabled());
      sendRawMessage(msg);
      MemFree(msg);

      return true;
	}

read_from_db:
   debugPrintf(7, _T("getCollectedDataFromDB: will read from database (maxRows = %u, tier = %d)"), maxRows, static_cast<int>(resolvedTier));

   TCHAR condition[256] = _T("");
	if (resolvedTier != DCI_TIER_RAW)
	{
      // Tier reads use bucket_start. On TSDB the unified views expose it as timestamptz;
      // on other backends the per-object aggregate tables store it as BIGINT (ms).
      if (g_dbSyntax == DB_SYNTAX_TSDB)
      {
         if (timeFrom != 0)
            _tcscpy(condition, _T(" AND bucket_start>=ms_to_timestamptz(?)"));
         if (timeTo != 0)
            _tcscat(condition, _T(" AND bucket_start<=ms_to_timestamptz(?)"));
      }
      else
      {
         if (timeFrom != 0)
            _tcscpy(condition, _T(" AND bucket_start>=?"));
         if (timeTo != 0)
            _tcscat(condition, _T(" AND bucket_start<=?"));
      }
	}
	else if ((g_dbSyntax == DB_SYNTAX_TSDB) && (g_flags & AF_SINGLE_TABLE_PERF_DATA))
	{
      if (timeFrom != 0)
         _tcscpy(condition, (dciType == DCO_TYPE_TABLE) ? _T(" AND tdata_timestamp>=ms_to_timestamptz(?)") : _T(" AND idata_timestamp>=ms_to_timestamptz(?)"));
      if (timeTo != 0)
         _tcscat(condition, (dciType == DCO_TYPE_TABLE) ? _T(" AND tdata_timestamp<=ms_to_timestamptz(?)") : _T(" AND idata_timestamp<=ms_to_timestamptz(?)"));
	}
	else
	{
      if (timeFrom != 0)
         _tcscpy(condition, (dciType == DCO_TYPE_TABLE) ? _T(" AND tdata_timestamp>=?") : _T(" AND idata_timestamp>=?"));
      if (timeTo != 0)
         _tcscat(condition, (dciType == DCO_TYPE_TABLE) ? _T(" AND tdata_timestamp<=?") : _T(" AND idata_timestamp<=?"));
	}

	bool success = false;
	DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

	DB_STATEMENT hStmt;
	if (resolvedTier != DCI_TIER_RAW)
	{
	   hStmt = PrepareTieredDataSelect(hdb, dcTarget.getId(), resolvedTier, aggFunction, maxRows, condition);
	}
	else if (useAggregation)
	{
	   hStmt = PrepareAggregatedDataSelect(hdb, *dci, CalculateAggregationBucketSize(timeFrom, timeTo, maxDataPoints), historicalDataType, condition);
	}
	else
	{
	   hStmt = PrepareDataSelect(hdb, *dci, maxRows, historicalDataType, condition);
	}

	if (hStmt != nullptr)
	{
		TCHAR dataColumn[MAX_COLUMN_NAME] = _T("");
      TCHAR instance[256];

		int pos = 1;
		DBBind(hStmt, pos++, DB_SQLTYPE_INTEGER, dci->getId());
		if (dciType == DCO_TYPE_TABLE)
		{
			request.getFieldAsString(VID_DATA_COLUMN, dataColumn, MAX_COLUMN_NAME);
         request.getFieldAsString(VID_INSTANCE, instance, 256);
		}
		if (timeFrom != 0)
			DBBind(hStmt, pos++, DB_SQLTYPE_BIGINT, timeFrom);
		if (timeTo != 0)
			DBBind(hStmt, pos++, DB_SQLTYPE_BIGINT, timeTo);

		DB_UNBUFFERED_RESULT hResult = DBSelectPreparedUnbuffered(hStmt);
		if (hResult != nullptr)
		{
			// Send CMD_REQUEST_COMPLETED message
			response->setField(VID_RCC, RCC_SUCCESS);
	      if (dciType == DCO_TYPE_ITEM)
	      {
	         DCItem* dciItem = static_cast<DCItem*>(dci.get());
	         dciItem->fillMessageWithThresholds(response);
	         response->setField(VID_CURRENT_SEVERITY, dciItem->getThresholdSeverity());
	         response->setField(VID_UNITS_NAME, dciItem->getUnitName());
	         response->setField(VID_MULTIPLIER, dciItem->getMultiplier());
	         response->setField(VID_USE_MULTIPLIER, dciItem->getUseMultiplier());
	         response->setField(VID_MAPPING_TABLE_ID, dciItem->getMappingTableId());
	      }
	      response->setField(VID_DCI_NAME, dci->getName());
	      response->setField(VID_DESCRIPTION, dci->getDescription());
	      int dataSource = dci->getDataSource();
	      response->setField(VID_POLLING_INTERVAL, ((dataSource != DS_PUSH_AGENT) && (dataSource != DS_OTLP) && (dataSource != DS_COMPUTED)) ? dci->getEffectivePollingInterval() : 0);
	      response->setField(VID_STORE_CHANGES_ONLY, dci->isStoreChangesOnly());
	      response->setField(VID_DCI_STATUS, static_cast<uint16_t>(dci->getStatus()));
	      response->setField(VID_ERROR_COUNT, dci->getErrorCount());
	      response->setField(VID_LAST_COLLECTION_ERROR, static_cast<uint16_t>(dci->getLastCollectionError()));
	      response->setField(VID_DCI_TIER_USED, static_cast<int16_t>(resolvedTier));
	      sendMessage(response);

			if (resolvedTier != DCI_TIER_RAW)
			   ProcessTieredDataSelectResults(hResult, this, request.getId(), aggFunction);
			else if (useAggregation)
			   ProcessAggregatedDataSelectResults(hResult, this, request.getId());
			else if (historicalDataType == HDT_FULL_TABLE)
            ProcessTableDataSelectResults(hResult, this, request.getId());
			else
			   ProcessDataSelectResults(hResult, this, request.getId(), dci, historicalDataType, dataColumn, instance);

		   DBFreeResult(hResult);
		}
		else
		{
			response->setField(VID_RCC, RCC_DB_FAILURE);
		}
		DBFreeStatement(hStmt);
	}
	else
	{
		response->setField(VID_RCC, RCC_DB_FAILURE);
	}
	DBConnectionPoolReleaseConnection(hdb);
	return success;
}

/**
 * Get attributes of samples of a DCI that have non-default attributes (quality, bounds, completeness, method) within
 * time range given in milliseconds. Samples are sent as JSON array in field VID_JSON_DOCUMENT.
 */
void ClientSession::getDciSampleAttributes(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t dciId = request.getFieldAsUInt32(VID_DCI_ID);
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object == nullptr)
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   else if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_READ) && !checkDelegatedDciAccess(*object, request.getFieldAsUInt32(VID_DELEGATE_OBJECT_ID), dciId))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   else if (!object->isDataCollectionTarget() || (static_cast<DataCollectionTarget&>(*object).getDCObjectById(dciId, m_userId) == nullptr))
   {
      response.setField(VID_RCC, RCC_INVALID_DCI_ID);
   }
   else
   {
      json_t *samples = ReadSampleAttributesAsJson(dciId, request.getFieldAsInt64(VID_TIME_FROM), request.getFieldAsInt64(VID_TIME_TO), 100000);
      if (samples != nullptr)
      {
         response.setField(VID_RCC, RCC_SUCCESS);
         response.setField(VID_JSON_DOCUMENT, samples);
         json_decref(samples);
      }
      else
      {
         response.setField(VID_RCC, RCC_DB_FAILURE);
      }
   }
   sendMessage(response);
}

/**
 * Get collected data
 */
void ClientSession::getCollectedData(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	bool success = false;

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ) ||
		    checkDelegatedDciAccess(*object, request.getFieldAsUInt32(VID_DELEGATE_OBJECT_ID), request.getFieldAsUInt32(VID_DCI_ID)))
		{
			if (object->isDataCollectionTarget())
			{
				if (!(g_flags & AF_DB_CONNECTION_LOST))
				{
					success = getCollectedDataFromDB(request, &response, static_cast<DataCollectionTarget&>(*object),
					         DCO_TYPE_ITEM, static_cast<HistoricalDataType>(request.getFieldAsInt16(VID_HISTORICAL_DATA_TYPE)));
				}
				else
				{
					response.setField(VID_RCC, RCC_DB_CONNECTION_LOST);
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
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   // Send response
   if (!success)
      sendMessage(response);
}

/**
 * Get collected data for table DCI
 */
void ClientSession::getTableCollectedData(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	bool success = false;

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ) ||
		    checkDelegatedDciAccess(*object, request.getFieldAsUInt32(VID_DELEGATE_OBJECT_ID), request.getFieldAsUInt32(VID_DCI_ID)))
		{
			if (object->isDataCollectionTarget())
			{
				if (!(g_flags & AF_DB_CONNECTION_LOST))
				{
					success = getCollectedDataFromDB(request, &response, static_cast<DataCollectionTarget&>(*object),
					         DCO_TYPE_TABLE, static_cast<HistoricalDataType>(request.getFieldAsInt16(VID_HISTORICAL_DATA_TYPE)));
				}
				else
				{
					response.setField(VID_RCC, RCC_DB_CONNECTION_LOST);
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
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

	if (!success)
      sendMessage(response);
}

/**
 * Send latest collected values for all DCIs of given node
 */
void ClientSession::getDataCollectionSummary(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> delegateObject = FindObjectById(request.getFieldAsUInt32(VID_MAP_ID), OBJECT_NETWORKMAP);

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ) ||
               (delegateObject != nullptr && object->checkAccessRights(m_userId, OBJECT_ACCESS_DELEGATED_READ) &&
               delegateObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ) &&
               request.getFieldAsBoolean(VID_OBJECT_TOOLTIP_ONLY) &&
               delegateObject->getAsDelegate()->containsObject(object)))
      {
         if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
         {
            response.setField(VID_RCC,
               static_cast<DataCollectionTarget&>(*object).getDataCollectionSummary(&response,
                  request.getFieldAsBoolean(VID_OBJECT_TOOLTIP_ONLY),
                  request.getFieldAsBoolean(VID_OVERVIEW_ONLY),
                  request.getFieldAsBoolean(VID_INCLUDE_NOVALUE_OBJECTS),
                  m_userId));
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
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Send latest collected values for all DCIs from given list.
 * Inaccessible or missing DCIs are skipped; error is returned only for invalid list size.
 */
void ClientSession::getLastValuesByDciId(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   int size = request.getFieldAsInt32(VID_NUM_ITEMS);
   if ((size < 0) || (size > MAX_DCI_LIST_REQUEST_SIZE))
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      sendMessage(response);
      return;
   }

   uint32_t incomingIndex = VID_DCI_VALUES_BASE;
   uint32_t outgoingIndex = VID_DCI_VALUES_BASE;
   for(int i = 0; i < size; i++, incomingIndex += 10)
   {
      shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(incomingIndex));
      if (object != nullptr)
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ) ||
             checkDelegatedDciAccess(*object, request.getFieldAsUInt32(incomingIndex + 2), request.getFieldAsUInt32(incomingIndex + 1)))
         {
            if (object->isDataCollectionTarget())
            {
               uint32_t dciID = request.getFieldAsUInt32(incomingIndex + 1);
               shared_ptr<DCObject> dcoObj = static_cast<DataCollectionTarget&>(*object).getDCObjectById(dciID, m_userId);
               if (dcoObj == nullptr)
                  continue;

               SharedString column = request.getFieldAsSharedString(incomingIndex + 3);
               SharedString instance = request.getFieldAsSharedString(incomingIndex + 4);
               dcoObj->fillLastValueSummaryMessage(&response, outgoingIndex, column, instance);
               outgoingIndex += 50;
            }
         }
      }
   }

   response.setField(VID_NUM_ITEMS, (outgoingIndex - VID_DCI_VALUES_BASE) / 50);
   response.setField(VID_RCC, RCC_SUCCESS);

   sendMessage(response);
}

/**
 * Send tooltip visible latest collected values for all nodes
 * Error message will never be returned. Will be returned only
 * possible DCI values.
 */
void ClientSession::getTooltipLastValues(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   IntegerArray<uint32_t> nodes;
   request.getFieldAsInt32Array(VID_OBJECT_LIST, &nodes);
   uint32_t index = VID_DCI_VALUES_BASE;
   for(int i = 0; i < nodes.size(); i++)
   {
      shared_ptr<NetObj> object = FindObjectById(nodes.get(i));
      if (object != nullptr)
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
         {
            if (object->isDataCollectionTarget())
            {
               static_cast<DataCollectionTarget&>(*object).getTooltipLastValues(&response, m_userId, &index);
            }
         }
      }
   }

   response.setField(VID_NUM_ITEMS, (index - VID_DCI_VALUES_BASE) / 50);
   response.setField(VID_RCC, RCC_SUCCESS);

   sendMessage(response);
}

/**
 * Send latest collected value for given table DCI of given node
 */
void ClientSession::getTableLastValue(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (object->isDataCollectionTarget())
         {
				response.setField(VID_RCC, static_cast<DataCollectionTarget&>(*object).getTableLastValue(request.getFieldAsUInt32(VID_DCI_ID), m_userId, &response));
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
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Send latest collected value for given DCI (table or single valued) of given node
 */
void ClientSession::getLastValue(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (object->isDataCollectionTarget())
         {
            response.setField(VID_RCC, static_cast<DataCollectionTarget&>(*object).getDciLastValue(request.getFieldAsUInt32(VID_DCI_ID), m_userId, &response));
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
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get agent data reconciliation status for a node
 */
void ClientSession::getReconciliationStatus(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (!static_cast<Node&>(*object).fillReconciliationStatusMessage(&response))
            response.setField(VID_RECONCILIATION_ACTIVE, false);   // node never reported reconciliation status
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

   sendMessage(response);
}

/**
 * Data push element
 */
struct ClientDataPushElement
{
   shared_ptr<DataCollectionTarget> dcTarget;
   shared_ptr<DCObject> dci;
   wchar_t *value;

   ClientDataPushElement(const shared_ptr<DataCollectionTarget>& _dcTarget, const shared_ptr<DCObject> &_dci, TCHAR *_value) : dcTarget(_dcTarget), dci(_dci)
   {
      value = _value;
   }

   ~ClientDataPushElement()
   {
      MemFree(value);
   }
};

/**
 * Push DCI data
 */
void ClientSession::pushDCIData(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   int count = request.getFieldAsInt32(VID_NUM_ITEMS);
   if (count > 0)
   {
      ObjectArray<ClientDataPushElement> values(count, 16, Ownership::True);

      uint32_t fieldId = VID_PUSH_DCI_DATA_BASE;
      bool bOK = true;
      int i;
      for(i = 0; (i < count) && bOK; i++)
      {
         bOK = false;

         // Find object either by ID or name (id ID==0)
         shared_ptr<DataCollectionTarget> object;
         uint32_t objectId = request.getFieldAsUInt32(fieldId++);
         if (objectId != 0)
         {
            shared_ptr<NetObj> o = FindObjectById(objectId);
            if ((o != nullptr) && o->isDataCollectionTarget())
               object = static_pointer_cast<DataCollectionTarget>(o);
         }
         else
         {
            wchar_t name[256];
            request.getFieldAsString(fieldId++, name, 256);
				if (name[0] == L'@')
				{
               InetAddress ipAddr = InetAddress::resolveHostName(&name[1]);
					object = FindNodeByIP(0, ipAddr);
				}
				else
				{
					object = FindDataCollectionTargetByName(name);
				}
         }

         // Validate object
         if (object != nullptr)
         {
            if (object->checkAccessRights(m_userId, OBJECT_ACCESS_PUSH_DATA))
            {
               // Object OK, find DCI by ID or name (if ID==0)
               uint32_t dciId = request.getFieldAsUInt32(fieldId++);
               shared_ptr<DCObject> dci;
               if (dciId != 0)
               {
                  dci = object->getDCObjectById(dciId, m_userId);
               }
               else
               {
                  wchar_t name[256];
                  request.getFieldAsString(fieldId++, name, 256);
                  dci = object->getDCObjectByName(name, m_userId);
                  if (dci == nullptr)
                  {
                     debugPrintf(5, _T("data push: DCI not found for %s, trying to create one using instance discovery"), object->getName(), name);
                     dci = object->createPushDciInstance(name);
                  }
               }

               if ((dci != nullptr) && (dci->getType() == DCO_TYPE_ITEM))
               {
                  if (dci->getDataSource() == DS_PUSH_AGENT)
                  {
                     wchar_t *value = request.getFieldAsString(fieldId++);
                     if (value != nullptr)
                     {
                        values.add(new ClientDataPushElement(object, dci, value));
                        bOK = true;
                     }
                     else
                     {
                        response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
                     }
                  }
                  else
                  {
                     response.setField(VID_RCC, RCC_NOT_PUSH_DCI);
                  }
               }
               else
               {
                  response.setField(VID_RCC, RCC_INVALID_DCI_ID);
               }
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

      // If all items was checked OK, push data
      if (bOK)
      {
         bool localTimestamp = false;
         Timestamp t = request.getFieldAsTimestamp(VID_TIMESTAMP_MS);
         if (t.isNull())
         {
            t = Timestamp::fromTime(request.getFieldAsTime(VID_TIMESTAMP));
            if (t.isNull())
            {
               t = Timestamp::now();
               localTimestamp = true;
            }
         }
         shared_ptr<Table> tableValue; // Empty pointer to pass to processNewDCValue()
         for(int i = 0; i < values.size(); i++)
         {
            ClientDataPushElement *e = values.get(i);
				if (wcslen(e->value) >= MAX_DCI_STRING_VALUE)
					e->value[MAX_DCI_STRING_VALUE - 1] = 0;
				if (localTimestamp && e->dci->getLastValueTimestamp() == t)
            {
               // Prevent multiple values with the same timestamp
				   ThreadSleepMs(1);
               t = Timestamp::now();
            }
				e->dcTarget->processNewDCValue(e->dci, t, e->value, tableValue, true);
            if (t > e->dci->getLastPollTime())
				   e->dci->setLastPollTime(t);
         }
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_FAILED_DCI_INDEX, i - 1);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
   }

   sendMessage(response);
}

/**
 * Get list of DCIs to be shown in performance tab
 */
void ClientSession::getPerfTabDCIList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
	if (object != nullptr)
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
		{
			if (object->isDataCollectionTarget())
			{
				response.setField(VID_RCC, static_cast<DataCollectionTarget&>(*object).getPerfTabDCIList(&response, m_userId));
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
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

   sendMessage(&response);
}

/**
 * Get threshold summary for underlying data collection targets
 */
void ClientSession::getThresholdSummary(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get object id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
			if (object->showThresholdSummary())
			{
				auto targets = new SharedObjectArray<DataCollectionTarget>();
				object->addChildDCTargetsToList(targets, m_userId);
				uint32_t fieldId = VID_THRESHOLD_BASE;
				for(int i = 0; i < targets->size(); i++)
				{
					if (targets->get(i)->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
						fieldId = targets->get(i)->getThresholdSummary(&response, fieldId, m_userId);
				}
				delete targets;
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
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Query DCI summary table
 */
void ClientSession::querySummaryTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t rcc;
   Table *result = QuerySummaryTable(request.getFieldAsUInt32(VID_SUMMARY_TABLE_ID), nullptr,
         request.getFieldAsUInt32(VID_OBJECT_ID), m_userId, &rcc);
   if (result != nullptr)
   {
      debugPrintf(6, _T("querySummaryTable: %d rows in resulting table"), result->getNumRows());
      response.setField(VID_RCC, RCC_SUCCESS);
      result->fillMessage(&response, 0, -1);
      delete result;
   }
   else
   {
      response.setField(VID_RCC, rcc);
   }

   sendMessage(response);
}

/**
 * Query ad hoc DCI summary table
 */
void ClientSession::queryAdHocSummaryTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   SummaryTable tableDefinition(request);
   uint32_t rcc;
   Table *result = QuerySummaryTable(0, &tableDefinition, request.getFieldAsUInt32(VID_OBJECT_ID), m_userId, &rcc);
   if (result != nullptr)
   {
      debugPrintf(6, _T("queryAdHocSummaryTable: %d rows in resulting table"), result->getNumRows());
      response.setField(VID_RCC, RCC_SUCCESS);
      result->fillMessage(&response, 0, -1);
      delete result;
   }
   else
   {
      response.setField(VID_RCC, rcc);
   }

   sendMessage(response);
}

/**
 * Start real-time DCI read feed. Feed ID is the request ID; data is pushed as CMD_RT_DCI_DATA
 * messages with that ID until feed is stopped or session is closed.
 */
void ClientSession::startRealTimeDciRead(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if ((object != nullptr) && object->isDataCollectionTarget())
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         uint32_t dciId = request.getFieldAsUInt32(VID_DCI_ID);
         shared_ptr<DCObject> dci = static_cast<DataCollectionTarget&>(*object).getDCObjectById(dciId, m_userId);
         if (dci != nullptr)
         {
            int origin = dci->getDataSource();
            if ((dci->getType() != DCO_TYPE_ITEM) || (origin == DS_PUSH_AGENT) || (origin == DS_OTLP) || (origin == DS_COMPUTED))
            {
               response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
            }
            else
            {
               // Requests are processed concurrently, so checks and feed registration must be atomic
               LockGuard lockGuard(m_rtDciFeedStartLock);
               if (m_rtDciFeeds.contains(request.getId()))
               {
                  debugPrintf(4, L"startRealTimeDciRead: feed [%u] already exists", request.getId());
                  response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
               }
               else if (m_rtDciFeeds.size() >= MAX_RT_DCI_FEEDS_PER_SESSION)
               {
                  debugPrintf(4, L"startRealTimeDciRead: feed limit reached");
                  response.setField(VID_RCC, RCC_RESOURCE_NOT_AVAILABLE);
               }
               else
               {
                  uint32_t interval = request.getFieldAsUInt32(VID_POLLING_INTERVAL);
                  if (interval < 1)
                     interval = 1;
                  else if (interval > 3600)
                     interval = 3600;

                  auto feed = make_shared<RealTimeDciFeed>(request.getId(), m_id, static_cast<DCItem&>(*dci), interval);
                  m_rtDciFeeds.set(request.getId(), feed);
                  RealTimeDciFeed::start(feed);
                  debugPrintf(5, L"Real-time read feed [%u] started for DCI \"%s\" [%u] on %s [%u] (interval %u s)",
                        request.getId(), dci->getDescription().cstr(), dciId, object->getName(), object->getId(), interval);
                  response.setField(VID_RCC, RCC_SUCCESS);
               }
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_DCI_ID);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, (object != nullptr) ? RCC_INCOMPATIBLE_OPERATION : RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Stop real-time DCI read feed
 */
void ClientSession::stopRealTimeDciRead(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t feedId = request.getFieldAsUInt32(VID_REQUEST_ID);
   shared_ptr<RealTimeDciFeed> feed = m_rtDciFeeds.getShared(feedId);
   if (feed != nullptr)
   {
      feed->cancel();
      m_rtDciFeeds.remove(feedId);
      debugPrintf(5, L"Real-time read feed [%u] stopped", feedId);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
   }

   sendMessage(response);
}

/**
 * Start export of DCI history (tagged DCIs under root object, or explicit DCI list) as background task. Export can
 * also include event log records of selected objects, which requires access to event log.
 *
 * Called by:
 * CMD_EXPORT_DCI_DATA
 */
void ClientSession::exportDciData(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   DataExportRequest exportRequest(request);
   int64_t now = GetCurrentTimeMs();
   if (exportRequest.timeTo > now)
      exportRequest.timeTo = now;   // History cannot extend into the future; also keeps chunked reading bounded
   shared_ptr<NetObj> rootObject = FindObjectById(exportRequest.rootObjectId);
   if ((rootObject == nullptr) && exportRequest.dciList.empty())
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   else if ((rootObject != nullptr) && !rootObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_OBJECTS, false, rootObject->getId(), L"Access denied on DCI data export");
   }
   else if (exportRequest.includeEvents && !(m_systemAccessRights & SYSTEM_ACCESS_VIEW_EVENT_LOG))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_OBJECTS, false, (rootObject != nullptr) ? rootObject->getId() : 0, L"Access denied on event export (no access to event log)");
   }
   else if ((exportRequest.timeFrom < 0) || (exportRequest.timeTo <= exportRequest.timeFrom) ||
            ((exportRequest.tier != DCI_TIER_RAW) && (exportRequest.tier != DCI_TIER_HOURLY) && (exportRequest.tier != DCI_TIER_DAILY)) ||
            (exportRequest.format != DATA_EXPORT_FORMAT_CSV))
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
   }
   else
   {
      shared_ptr<BackgroundTask> task = StartDataExport(exportRequest, m_userId);
      if (task != nullptr)
      {
         wchar_t timeFrom[64], timeTo[64];
         wchar_t *patterns = exportRequest.tagPatterns.join(L" ");
         writeAuditLog(AUDIT_OBJECTS, true, (rootObject != nullptr) ? rootObject->getId() : 0,
            L"DCI data export started (task " UINT64_FMT L"): root object \"%s\", %d explicit DCIs, tag patterns \"%s\", period %s - %s, tier %d%s%s",
            task->getId(), (rootObject != nullptr) ? rootObject->getName() : L"", static_cast<int>(exportRequest.dciList.size()), patterns,
            FormatTimestampMs(exportRequest.timeFrom, timeFrom), FormatTimestampMs(exportRequest.timeTo, timeTo),
            static_cast<int>(exportRequest.tier), exportRequest.includeEvents ? L", with events" : L"", exportRequest.anonymize ? L", anonymized" : L"");
         MemFree(patterns);
         response.setField(VID_TASK_ID, task->getId());
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_INTERNAL_ERROR);
      }
   }

   sendMessage(response);
}

/**
 * Resolve metrics that an export request would select (preview before export).
 *
 * Called by:
 * CMD_GET_DCI_DATA_EXPORT_METRICS
 */
void ClientSession::getDciDataExportMetrics(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   DataExportRequest exportRequest(request);
   shared_ptr<NetObj> rootObject = FindObjectById(exportRequest.rootObjectId);
   if ((rootObject == nullptr) && exportRequest.dciList.empty())
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   else if ((rootObject != nullptr) && !rootObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   else
   {
      std::vector<DataExportMetricInfo> metrics;
      uint32_t skipped;
      ResolveDataExportSelection(exportRequest, m_userId, metrics, &skipped);
      uint32_t fieldId = VID_ITEM_LIST;
      for(const DataExportMetricInfo& m : metrics)
      {
         m.fillMessage(&response, fieldId);
         fieldId += 10;
      }
      response.setField(VID_NUM_ITEMS, static_cast<uint32_t>(metrics.size()));
      response.setField(VID_NUM_RECORDS, skipped);
      response.setField(VID_RCC, RCC_SUCCESS);
   }

   sendMessage(response);
}

/**
 * Send file produced by completed DCI data export to client. Response with RCC and export statistics is sent first,
 * followed by file data under the same request ID.
 *
 * Called by:
 * CMD_GET_DCI_DATA_EXPORT_FILE
 */
void ClientSession::getDciDataExportFile(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint64_t taskId = request.getFieldAsUInt64(VID_TASK_ID);
   int fileType = request.getFieldAsInt16(VID_FILE_TYPE);

   DataExportInfo info;
   shared_ptr<BackgroundTask> task = GetBackgroundTask(taskId);
   if ((task == nullptr) || !GetDataExportInfo(taskId, &info))
   {
      response.setField(VID_RCC, RCC_INVALID_TASK_ID);
      sendMessage(response);
      return;
   }

   if (info.userId != m_userId)
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_OBJECTS, false, 0, L"Access denied on downloading DCI data export produced by another user (task " UINT64_FMT L")", taskId);
      sendMessage(response);
      return;
   }

   const String& fileName = (fileType == DATA_EXPORT_FILE_MAPPING) ? info.mappingFile : info.archiveFile;
   if ((task->getState() != BackgroundTaskState::COMPLETED) || fileName.isEmpty() || (_waccess(fileName, 0) != 0))
   {
      response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      sendMessage(response);
      return;
   }

   response.setField(VID_RCC, RCC_SUCCESS);
   response.setField(VID_NUM_ITEMS, info.metricCount);
   response.setField(VID_NUM_RECORDS, info.sampleCount);
   response.setField(VID_NUM_EVENTS, info.eventCount);
   response.setField(VID_FILE_SIZE, static_cast<uint64_t>(FileSize(fileName)));
   sendMessage(response);

   if (sendFile(fileName, request.getId(), 0))
   {
      debugPrintf(5, L"getDciDataExportFile: file %s sent (task " UINT64_FMT L")", fileName.cstr(), taskId);
      MarkDataExportFileDownloaded(taskId, fileType);
   }
   else
   {
      debugPrintf(5, L"getDciDataExportFile: cannot send file %s (task " UINT64_FMT L")", fileName.cstr(), taskId);
   }
}

/**
 * Set to message traffic and utilization DCIs and it's units
 */
static void GetInterfaceTrafficDcis(shared_ptr<Node> node, uint32_t interfaceId, NXCPMessage *response)
{
   bool foundElements[6] = {false, false, false, false, false, false};
   uint32_t dciId[4] = { 0, 0, 0, 0 };
   StringBuffer units[4];

   node->getDCObjectByFilter([interfaceId, &foundElements, &dciId, &units] (DCObject *obj)
      {
         const int IN_BITS = 0;
         const int OUT_BITS = 1;
         const int IN_UTIL = 2;
         const int OUT_UTIL = 3;
         const int IN_BYTES = 4;
         const int OUT_BYTES = 5;

         if ((obj->getType() != DCO_TYPE_ITEM) || (obj->getRelatedObject() != interfaceId))
            return false;

         String tag = obj->getSystemTag();
         if (foundElements[IN_BITS] && foundElements[OUT_BITS] && foundElements[IN_UTIL] && foundElements[OUT_UTIL])
            return true;

         if (!foundElements[IN_BITS] && tag.equals(L"iface.inbound.bits"))
         {
            dciId[IN_BITS] = obj->getId();
            units[IN_BITS] = static_cast<DCItem *>(obj)->getUnitName();
            foundElements[IN_BITS] = true;
            return false;
         }
         if ((!foundElements[IN_BITS] || !foundElements[IN_BYTES]) && tag.equals(L"iface.inbound.bytes"))
         {
            dciId[IN_BITS] = obj->getId();
            units[IN_BITS] = static_cast<DCItem *>(obj)->getUnitName();
            foundElements[IN_BYTES] = true;
            return false;
         }

         if (!foundElements[OUT_BITS] && tag.equals(L"iface.outbound.bits"))
         {
            dciId[OUT_BITS] = obj->getId();
            units[OUT_BITS] = static_cast<DCItem *>(obj)->getUnitName();
            foundElements[OUT_BITS] = true;
            return false;
         }
         if ((!foundElements[OUT_BITS] || !foundElements[OUT_BYTES]) && tag.equals(L"iface.outbound.bytes"))
         {
            dciId[OUT_BITS] = obj->getId();
            units[OUT_BITS] = static_cast<DCItem *>(obj)->getUnitName();
            foundElements[OUT_BYTES] = true;
            return false;
         }

         if (!foundElements[IN_UTIL] && tag.equals(L"iface.inbound.util"))
         {
            dciId[IN_UTIL] = obj->getId();
            units[IN_UTIL] = static_cast<DCItem *>(obj)->getUnitName();
            foundElements[IN_UTIL] = true;
            return false;
         }
         if (!foundElements[OUT_UTIL] && tag.equals(L"iface.outbound.util"))
         {
            dciId[OUT_UTIL] = obj->getId();
            units[OUT_UTIL] = static_cast<DCItem *>(obj)->getUnitName();
            foundElements[OUT_UTIL] = true;
            return false;
         }
         return false;
      });

   response->setFieldFromInt32Array(VID_DCI_IDS, 4, dciId);
   uint32_t base = VID_UNIT_NAMES_BASE;
   for (int i = 0; i < 4; i++)
   {
      response->setField(base++, units[i]);
   }
}

/**
 * Get interface related DCI list with traffic and utilization
 */
void ClientSession::getInterfaceTrafficDcis(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t interfaceId = request.getFieldAsInt32(VID_INTERFACE_ID);
   shared_ptr<NetObj> iface = FindObjectById(interfaceId, OBJECT_INTERFACE);
   if (iface != nullptr)
   {
      if (iface->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         shared_ptr<Node> node = static_cast<Interface&>(*iface).getParentNode();
         if (node != nullptr)
         {
            if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ) || node->checkAccessRights(m_userId, OBJECT_ACCESS_DELEGATED_READ))
            {
               GetInterfaceTrafficDcis(node, interfaceId, &response);
               response.setField(VID_RCC, RCC_SUCCESS);
            }
            else
            {
               response.setField(VID_RCC, RCC_ACCESS_DENIED);
            }
         }
         else
         {
            debugPrintf(5, L"ClientSession::getInterfaceTrafficDcis: cannot find parent node for interface \"%s\" [%u]", iface->getName(), iface->getId());
            response.setField(VID_RCC, RCC_INVALID_REQUEST);
         }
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

   sendMessage(response);
}
