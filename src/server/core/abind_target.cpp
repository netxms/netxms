/*
** NetXMS - Network Management System
** Copyright (C) 2003-2025 Raden Solutions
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
** File: abind_target.cpp
**
**/

#include "nxcore.h"

/**
 * Auto bind object constructor
 */
AutoBindTarget::AutoBindTarget(NetObj *_this) : m_mutexProperties(MutexType::FAST)
{
   m_this = _this;
   memset(m_autoBindFilters, 0, sizeof(m_autoBindFilters));
   memset(m_autoBindFilterSources, 0, sizeof(m_autoBindFilterSources));
   m_autoBindFlags = 0;
}

/**
 * Auto bind object destructor
 */
AutoBindTarget::~AutoBindTarget()
{
   for(int i = 0; i < MAX_AUTOBIND_TARGET_FILTERS; i++)
   {
      delete m_autoBindFilters[i];
      MemFree(m_autoBindFilterSources[i]);
   }
}

/**
 * Set auto bind mode for this auto bind target
 */
void AutoBindTarget::setAutoBindMode(int filterNumber, bool doBind, bool doUnbind)
{
   if ((filterNumber < 0) || (filterNumber >= MAX_AUTOBIND_TARGET_FILTERS))
      return;

   uint32_t flagMask = (AAF_AUTO_APPLY_1 | AAF_AUTO_REMOVE_1) << filterNumber * 2;
   uint32_t flags = (doBind ? AAF_AUTO_APPLY_1 : 0) | (doUnbind ? AAF_AUTO_REMOVE_1 : 0)  << filterNumber * 2;
   internalLock();
   m_autoBindFlags = (m_autoBindFlags & ~flagMask) | flags;
   internalUnlock();
   m_this->markAsModified(MODIFY_OTHER);
}

/**
 * Set auto bind filter.
 *
 * @param filterNumber filter's number (0 based)
 * @param filter new filter script code or NULL to clear filter
 */
void AutoBindTarget::setAutoBindFilter(int filterNumber, const TCHAR *filter)
{
   if ((filterNumber < 0) || (filterNumber >= MAX_AUTOBIND_TARGET_FILTERS))
      return;

   internalLock();
   MemFree(m_autoBindFilterSources[filterNumber]);
   delete m_autoBindFilters[filterNumber];
   if (filter != nullptr)
   {
      m_autoBindFilterSources[filterNumber] = MemCopyString(filter);
      m_autoBindFilters[filterNumber] = CompileServerScript(filter, SCRIPT_CONTEXT_AUTOBIND, m_this, 0, L"AutoBind::%s::%s::%d", m_this->getObjectClassName(), m_this->getName(), filterNumber);
   }
   else
   {
      m_autoBindFilterSources[filterNumber] = nullptr;
      m_autoBindFilters[filterNumber] = nullptr;
   }
   internalUnlock();
}

/**
 * Modify object from NXCP message
 */
void AutoBindTarget::modifyFromMessage(const NXCPMessage& msg)
{
   if (msg.isFieldExist(VID_AUTOBIND_FLAGS))
   {
      internalLock();
      m_autoBindFlags = msg.getFieldAsUInt32(VID_AUTOBIND_FLAGS);
      internalUnlock();
   }

   // Change apply filter
   if (msg.isFieldExist(VID_AUTOBIND_FILTER))
   {
      TCHAR *filter = msg.getFieldAsString(VID_AUTOBIND_FILTER);
      setAutoBindFilter(0, filter);
      MemFree(filter);
   }

   // Change apply filter
   if (msg.isFieldExist(VID_AUTOBIND_FILTER_2))
   {
      TCHAR *filter = msg.getFieldAsString(VID_AUTOBIND_FILTER_2);
      setAutoBindFilter(1, filter);
      MemFree(filter);
   }
}

/**
 * Modify auto-bind configuration from JSON document. The supplied document is
 * the auto-bind property group, e.g. the value of the top-level "autoBind" key:
 *
 *    { "autoBindFilters": [ { "autoBind": bool, "autoUnbind": bool, "source": string|null }, ... ] }
 *
 * Entries are applied positionally to filter slots 0..MAX_AUTOBIND_TARGET_FILTERS-1.
 * Within each entry omitted keys are left unchanged (merge-patch). A null or
 * missing "source" clears the filter script for that slot.
 */
uint32_t AutoBindTarget::modifyFromJSON(json_t *config)
{
   if (!json_is_object(config))
      return RCC_INVALID_ARGUMENT;

   json_t *filters = json_object_get(config, "autoBindFilters");
   if (filters == nullptr)
      return RCC_SUCCESS;   // nothing to change
   if (!json_is_array(filters))
      return RCC_INVALID_ARGUMENT;

   size_t count = json_array_size(filters);
   if (count > MAX_AUTOBIND_TARGET_FILTERS)
      count = MAX_AUTOBIND_TARGET_FILTERS;

   for(size_t i = 0; i < count; i++)
   {
      json_t *entry = json_array_get(filters, i);
      if (!json_is_object(entry))
         return RCC_INVALID_ARGUMENT;

      json_t *source = json_object_get(entry, "source");
      if (source != nullptr)
      {
         if (json_is_null(source))
         {
            setAutoBindFilter(static_cast<int>(i), nullptr);
         }
         else if (json_is_string(source))
         {
            wchar_t *script = WideStringFromUTF8String(json_string_value(source));
            setAutoBindFilter(static_cast<int>(i), script);
            MemFree(script);
         }
         else
         {
            return RCC_INVALID_ARGUMENT;
         }
      }

      json_t *bind = json_object_get(entry, "autoBind");
      json_t *unbind = json_object_get(entry, "autoUnbind");
      if ((bind != nullptr) || (unbind != nullptr))
      {
         if (((bind != nullptr) && !json_is_boolean(bind)) || ((unbind != nullptr) && !json_is_boolean(unbind)))
            return RCC_INVALID_ARGUMENT;
         bool doBind = (bind != nullptr) ? json_is_true(bind) : isAutoBindEnabled(static_cast<int>(i));
         bool doUnbind = (unbind != nullptr) ? json_is_true(unbind) : isAutoUnbindEnabled(static_cast<int>(i));
         setAutoBindMode(static_cast<int>(i), doBind, doUnbind);
      }
   }

   return RCC_SUCCESS;
}

/**
 * Create NXCP message with object's data
 */
void AutoBindTarget::fillMessage(NXCPMessage *msg) const
{
   internalLock();
   msg->setField(VID_AUTOBIND_FLAGS, m_autoBindFlags);
   msg->setField(VID_AUTOBIND_FILTER, CHECK_NULL_EX(m_autoBindFilterSources[0]));
   msg->setField(VID_AUTOBIND_FILTER_2, CHECK_NULL_EX(m_autoBindFilterSources[1]));
   internalUnlock();
}

/**
 * Load object from database
 */
bool AutoBindTarget::loadFromDatabase(DB_HANDLE hdb, uint32_t objectId)
{
   bool success = false;
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT bind_filter_1,bind_filter_2,flags FROM auto_bind_target WHERE object_id=?");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, objectId);
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         TCHAR *filter = DBGetField(hResult, 0, 0, nullptr, 0);
         setAutoBindFilter(0, filter);
         MemFree(filter);

         filter = DBGetField(hResult, 0, 1, nullptr, 0);
         setAutoBindFilter(1, filter);
         MemFree(filter);

         m_autoBindFlags = DBGetFieldULong(hResult, 0, 2);
         DBFreeResult(hResult);
         success = true;
      }
      DBFreeStatement(hStmt);
   }

   return success;
}

/**
 * Save object to database
 */
bool AutoBindTarget::saveToDatabase(DB_HANDLE hdb)
{
   bool success = false;

   static const wchar_t *columns[] = { L"bind_filter_1", L"bind_filter_2", L"flags", nullptr };
   DB_STATEMENT hStmt = DBPrepareMerge(hdb, L"auto_bind_target", L"object_id", m_this->getId(), columns);
   if (hStmt != nullptr)
   {
      internalLock();
      DBBind(hStmt, 1, DB_SQLTYPE_TEXT, m_autoBindFilterSources[0], DB_BIND_STATIC);
      DBBind(hStmt, 2, DB_SQLTYPE_TEXT, m_autoBindFilterSources[1], DB_BIND_STATIC);
      DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_autoBindFlags);
      DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, m_this->getId());
      success = DBExecute(hStmt);
      internalUnlock();
      DBFreeStatement(hStmt);
   }

   return success;
}

/**
 * Delete object from database
 */
bool AutoBindTarget::deleteFromDatabase(DB_HANDLE hdb)
{
   return ExecuteQueryOnObject(hdb, m_this->getId(), L"DELETE FROM auto_bind_target WHERE object_id=?");
}

/**
 * Check if object should be automatically applied to given data collection target using given filter.
 * Filter VM will be cached in location pointed by cachedFilterVM and must be destroyed by the caller.
 * Returns AutoBindDecision_Bind if applicable, AutoBindDecision_Unbind if not,
 * AutoBindDecision_Ignore if no change required (script error or no auto apply)
 */
AutoBindDecision AutoBindTarget::isApplicable(NXSL_VM **cachedFilterVM, const shared_ptr<NetObj>& target, const shared_ptr<DCObject>& dci, int filterNumber, NetObj *pollContext) const
{
   AutoBindDecision result = AutoBindDecision_Ignore;

   if (!isAutoBindEnabled(filterNumber))
      return result;

   NXSL_VM *filter = *cachedFilterVM;
   if (filter == nullptr)
   {
      internalLock();
      NXSL_Program *filterProgram = m_autoBindFilters[filterNumber];
      if ((filterProgram != nullptr) && !filterProgram->isEmpty())
      {
         filter = CreateServerScriptVM(filterProgram, target);
         if (filter != nullptr)
         {
            SetRestrictedSecurityContext(filter);
            *cachedFilterVM = filter;
         }
         else
         {
            ReportScriptError(SCRIPT_CONTEXT_AUTOBIND, m_this, 0, L"Script load error", L"AutoBind::%s::%s::%d", m_this->getObjectClassName(), m_this->getName(), filterNumber);
         }
      }
      internalUnlock();
   }
   else
   {
      // Update variables in cached VM
      filter->setGlobalVariable("$object", target->createNXSLObject(filter));
      if (target->getObjectClass() == OBJECT_NODE)
         filter->setGlobalVariable("$node", target->createNXSLObject(filter));
      else
         filter->removeGlobalVariable("$node");
      filter->setGlobalVariable("$isCluster", filter->createValue(target->getObjectClass() == OBJECT_CLUSTER));
   }

   if (filter == nullptr)
      return result;

   filter->setGlobalVariable("$container", m_this->createNXSLObject(filter));
   switch(m_this->getObjectClass())
   {
      case OBJECT_CLUSTER:
         filter->setGlobalVariable("$cluster", m_this->createNXSLObject(filter));
         break;
      case OBJECT_DASHBOARD:
         filter->setGlobalVariable("$dashboard", m_this->createNXSLObject(filter));
         break;
      case OBJECT_NETWORKMAP:
         filter->setGlobalVariable("$map", m_this->createNXSLObject(filter));
         break;
      case OBJECT_BUSINESSSERVICE:
         filter->setGlobalVariable("$service", m_this->createNXSLObject(filter));
         break;
      case OBJECT_TEMPLATE:
      case OBJECT_DASHBOARDTEMPLATE:
         filter->setGlobalVariable("$template", m_this->createNXSLObject(filter));
         break;
   }

   if (dci != nullptr)
      filter->setGlobalVariable("$dci", dci->createNXSLObject(filter));
   else
      filter->removeGlobalVariable("$dci");

   filter->setUserData((pollContext != nullptr) ? pollContext : target.get());  // For PollerTrace()
   if (filter->run())
   {
      const NXSL_Value *value = filter->getResult();
      if (!value->isNull())
         result = value->isTrue() ? AutoBindDecision_Bind : AutoBindDecision_Unbind;
   }
   else
   {
      ReportScriptError(SCRIPT_CONTEXT_AUTOBIND, m_this, dci != nullptr ? dci->getId() : 0, filter->getErrorText(), L"AutoBind::%s::%s::%d", m_this->getObjectClassName(), m_this->getName(), filterNumber);
   }
   return result;
}

/**
 * Serialize object to JSON
 */
void AutoBindTarget::toJson(json_t *root)
{
   json_t *filters = json_array();
   internalLock();
   for(int i = 0; i < MAX_AUTOBIND_TARGET_FILTERS; i++)
   {
      json_t *filter = json_object();
      json_object_set_new(filter, "autoBind", json_boolean(isAutoBindEnabled(i)));
      json_object_set_new(filter, "autoUnbind", json_boolean(isAutoUnbindEnabled(i)));
      json_object_set_new(filter, "source", json_string_t(m_autoBindFilterSources[i]));
      json_array_append_new(filters, filter);
   }
   internalUnlock();
   json_object_set_new(root, "autoBindFilters", filters);
}

/**
 * Create configuration export record
 */
json_t *AutoBindTarget::createExportRecord()
{
   json_t *filters = json_object();
   internalLock();
   for(int i = 0; i < MAX_AUTOBIND_TARGET_FILTERS; i++)
   {
      if (m_autoBindFilterSources[i] == nullptr)
         continue;

      json_t *filter = json_object();
      json_object_set_new(filter, "autoBind", json_boolean(isAutoBindEnabled(i)));
      json_object_set_new(filter, "autoUnbind", json_boolean(isAutoUnbindEnabled(i)));
      json_object_set_new(filter, "source", json_string_t(m_autoBindFilterSources[i]));
      
      // Use filter naming convention: "filter", "filter2", "filter3", etc.
      char filterName[16];
      if (i == 0)
         strcpy(filterName, "filter");
      else
         snprintf(filterName, sizeof(filterName), "filter%d", i + 1);
      
      json_object_set_new(filters, filterName, filter);
   }
   internalUnlock();
   return filters;
}

/**
 * Update from import record
 */
void AutoBindTarget::updateFromImport(const ConfigEntry& config, bool defaultAutoBindFlag, bool nxslV5)
{
   for(int i = 0; i < MAX_AUTOBIND_TARGET_FILTERS; i++)
   {
      wchar_t entryName[32];
      if (i == 0)
         wcscpy(entryName, L"filter");
      else
         _sntprintf(entryName, 32, L"filter%d", i + 1);
      ConfigEntry *filter = config.findEntry(entryName);
      if (filter != nullptr)
      {
         if (nxslV5)
         {
            setAutoBindFilter(i, filter->getValue());
         }
         else
         {
            std::string output = NXSLConvertToV5(filter->getValue());
            setAutoBindFilter(i, StringBuffer().appendUtf8String(output.c_str(), output.length()));
         }
         setAutoBindMode(i, filter->getAttributeAsBoolean(L"autoBind", defaultAutoBindFlag), filter->getAttributeAsBoolean(L"autoUnbind"));
      }
      else
      {
         setAutoBindFilter(i, nullptr);
         setAutoBindMode(i, false, false);
      }
   }
}

/**
 * Update from import JSON record
 */
void AutoBindTarget::updateFromImport(json_t *data)
{
   // Handle autoBind object structure: autoBind.filter, autoBind.filter2, etc.
   json_t *autoBindObj = json_object_get(data, "autoBind");
   if (json_is_object(autoBindObj))
   {
      for(int i = 0; i < MAX_AUTOBIND_TARGET_FILTERS; i++)
      {
         char filterName[16];
         if (i == 0)
            strcpy(filterName, "filter");
         else
            snprintf(filterName, sizeof(filterName), "filter%d", i + 1);
            
         json_t *filterObj = json_object_get(autoBindObj, filterName);
         if (json_is_object(filterObj))
         {
            TCHAR *filter = json_object_get_string_t(filterObj, "source", nullptr);
            setAutoBindFilter(i, filter);
            MemFree(filter);
            
            setAutoBindMode(i, 
               json_object_get_boolean(filterObj, "autoBind", false), 
               json_object_get_boolean(filterObj, "autoUnbind", false));
         }
         else
         {
            setAutoBindFilter(i, nullptr);
            setAutoBindMode(i, false, false);
         }
      }
   }
}

/**
 * Class filter data for object selection for Container and Collector, Template autobind
 */
struct AutoBindClassFilterData
{
   bool processAccessPoints;
   bool processClusters;
   bool processCollectors;
   bool processCoolingZones;
   bool processFacilities;
   bool processMobileDevices;
   bool processPowerDomains;
   bool processRacks;
   bool processRooms;
   bool processSensors;
};

/**
 * Object filter for autobind
 */
static bool AutoBindObjectFilter(NetObj* object, AutoBindClassFilterData* filterData)
{
   return (object->getObjectClass() == OBJECT_NODE) ||
         (filterData->processAccessPoints && (object->getObjectClass() == OBJECT_ACCESSPOINT)) ||
         (filterData->processClusters && (object->getObjectClass() == OBJECT_CLUSTER)) ||
         (filterData->processCollectors && (object->getObjectClass() == OBJECT_COLLECTOR)) ||
         (filterData->processCoolingZones && (object->getObjectClass() == OBJECT_COOLINGZONE)) ||
         (filterData->processFacilities && (object->getObjectClass() == OBJECT_FACILITY)) ||
         (filterData->processMobileDevices && (object->getObjectClass() == OBJECT_MOBILEDEVICE)) ||
         (filterData->processPowerDomains && (object->getObjectClass() == OBJECT_POWERDOMAIN)) ||
         (filterData->processRacks && (object->getObjectClass() == OBJECT_RACK)) ||
         (filterData->processRooms && (object->getObjectClass() == OBJECT_ROOM)) ||
         (filterData->processSensors && (object->getObjectClass() == OBJECT_SENSOR));
}

/**
 * Get potential objects for autobind operation
 */
unique_ptr<SharedObjectArray<NetObj>> AutoBindTarget::getObjectsForAutoBind(const TCHAR *configurationSuffix)
{
   AutoBindClassFilterData filterData;
   filterData.processAccessPoints = ConfigReadBoolean(StringBuffer(_T("Objects.AccessPoints.")).append(configurationSuffix), false);
   filterData.processClusters = ConfigReadBoolean(StringBuffer(_T("Objects.Clusters.")).append(configurationSuffix), false);
   filterData.processCollectors = ConfigReadBoolean(StringBuffer(_T("Objects.Collectors.")).append(configurationSuffix), false);
   filterData.processCoolingZones = ConfigReadBoolean(StringBuffer(_T("Objects.CoolingZones.")).append(configurationSuffix), false);
   filterData.processFacilities = ConfigReadBoolean(StringBuffer(_T("Objects.Facilities.")).append(configurationSuffix), false);
   filterData.processMobileDevices = ConfigReadBoolean(StringBuffer(_T("Objects.MobileDevices.")).append(configurationSuffix), false);
   filterData.processPowerDomains = ConfigReadBoolean(StringBuffer(_T("Objects.PowerDomains.")).append(configurationSuffix), false);
   filterData.processRacks = ConfigReadBoolean(StringBuffer(_T("Objects.Racks.")).append(configurationSuffix), false);
   filterData.processRooms = ConfigReadBoolean(StringBuffer(_T("Objects.Rooms.")).append(configurationSuffix), false);
   filterData.processSensors = ConfigReadBoolean(StringBuffer(_T("Objects.Sensors.")).append(configurationSuffix), false);
   return g_idxObjectById.getObjects(AutoBindObjectFilter, &filterData);
}

/**
 * Run container auto-bind poll body for container-type object (this object is the container):
 * evaluate auto-bind rules against candidate objects and bind or unbind them. Caller is
 * responsible for poller locking. Candidates that cannot be bound to this object (class
 * matrix or object-specific hierarchy rules) are skipped.
 */
void AutoBindTarget::runContainerAutoBindPoll()
{
   if (!isAutoBindEnabled())
   {
      m_this->sendPollerMsg(_T("Automatic object binding is disabled\r\n"));
      return;
   }

   const TCHAR *className = m_this->getObjectClassName();
   NXSL_VM *cachedFilterVM = nullptr;
   unique_ptr<SharedObjectArray<NetObj>> objects = getObjectsForAutoBind(_T("ContainerAutoBind"));
   for (int i = 0; i < objects->size(); i++)
   {
      shared_ptr<NetObj> object = objects->getShared(i);
      if ((object->getId() == m_this->getId()) || object->isDeleteInitiated())
         continue;

      AutoBindDecision decision = isApplicable(&cachedFilterVM, object, m_this);
      if ((decision == AutoBindDecision_Ignore) || ((decision == AutoBindDecision_Unbind) && !isAutoUnbindEnabled()))
         continue;   // Decision cannot affect checks

      if ((decision == AutoBindDecision_Bind) && !m_this->isDirectChild(object->getId()))
      {
         uint32_t rcc = ValidateObjectBinding(*object, *m_this);
         if (rcc != RCC_SUCCESS)
         {
            m_this->sendPollerMsg(_T("   Cannot bind object %s (%s)\r\n"), object->getName(),
                  (rcc == RCC_OBJECT_HIERARCHY_VIOLATION) ? _T("object hierarchy violation") : ((rcc == RCC_OBJECT_LOOP) ? _T("object loop") : _T("incompatible object class")));
            nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 4, _T("AutoBindTarget::runContainerAutoBindPoll(): cannot bind object \"%s\" [%u] to %s \"%s\" [%u] (RCC=%u)"),
                  object->getName(), object->getId(), className, m_this->getName(), m_this->getId(), rcc);
            continue;
         }

         m_this->sendPollerMsg(_T("   Binding object %s\r\n"), object->getName());
         nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 4, _T("AutoBindTarget::runContainerAutoBindPoll(): binding object \"%s\" [%u] to %s \"%s\" [%u]"),
               object->getName(), object->getId(), className, m_this->getName(), m_this->getId());
         if (!NetObj::linkObjects(m_this->self(), object))
            continue;
         EventBuilder(EVENT_CONTAINER_AUTOBIND, GetServerEventSourceId())
            .param(_T("nodeId"), object->getId(), EventBuilder::OBJECT_ID_FORMAT)
            .param(_T("nodeName"), object->getName())
            .param(_T("containerId"), m_this->getId(), EventBuilder::OBJECT_ID_FORMAT)
            .param(_T("containerName"), m_this->getName())
            .post();
         m_this->calculateCompoundStatus();
      }
      else if ((decision == AutoBindDecision_Unbind) && m_this->isDirectChild(object->getId()))
      {
         m_this->sendPollerMsg(_T("   Removing object %s\r\n"), object->getName());
         nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 4, _T("AutoBindTarget::runContainerAutoBindPoll(): removing object \"%s\" [%u] from %s \"%s\" [%u]"),
               object->getName(), object->getId(), className, m_this->getName(), m_this->getId());
         NetObj::unlinkObjects(m_this, object.get());
         EventBuilder(EVENT_CONTAINER_AUTOUNBIND, GetServerEventSourceId())
            .param(_T("nodeId"), object->getId(), EventBuilder::OBJECT_ID_FORMAT)
            .param(_T("nodeName"), object->getName())
            .param(_T("containerId"), m_this->getId(), EventBuilder::OBJECT_ID_FORMAT)
            .param(_T("containerName"), m_this->getName())
            .post();
         m_this->calculateCompoundStatus();
      }
   }
   delete cachedFilterVM;
}

/**
 * Get script dependencies from auto-bind filters
 */
void AutoBindTarget::getAutoBindScriptDependencies(StringSet *dependencies) const
{
   for (int i = 0; i < MAX_AUTOBIND_TARGET_FILTERS; i++)
   {
      AddScriptDependencies(dependencies, m_autoBindFilters[i]);
   }
}

/**
 * Get AutoBindTarget interface for given object, or nullptr if object's class
 * does not support auto-binding. Uses object class dispatch (no RTTI).
 */
AutoBindTarget *GetObjectAsAutoBindTarget(NetObj *object)
{
   if (object == nullptr)
      return nullptr;
   switch(object->getObjectClass())
   {
      case OBJECT_BUSINESSSERVICE:
         return static_cast<BusinessService*>(object);
      case OBJECT_BUSINESSSERVICEPROTO:
         return static_cast<BusinessServicePrototype*>(object);
      case OBJECT_CIRCUIT:
         return static_cast<Circuit*>(object);
      case OBJECT_CLUSTER:
         return static_cast<Cluster*>(object);
      case OBJECT_COLLECTOR:
      case OBJECT_COOLINGZONE:
      case OBJECT_FACILITY:
      case OBJECT_POWERDOMAIN:
      case OBJECT_ROOM:
         return static_cast<DataCollectionContainer*>(object);
      case OBJECT_CONTAINER:
         return static_cast<Container*>(object);
      case OBJECT_DASHBOARD:
         return static_cast<Dashboard*>(object);
      case OBJECT_NETWORKMAP:
         return static_cast<NetworkMap*>(object);
      case OBJECT_TEMPLATE:
         return static_cast<Template*>(object);
      default:
         return nullptr;
   }
}
