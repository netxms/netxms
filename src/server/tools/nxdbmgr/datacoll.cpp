/*
** nxdbmgr - NetXMS database manager
** Copyright (C) 2004-2024 Victor Kirhenshtein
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
** File: datacoll.cpp
**
**/

#include "nxdbmgr.h"

/**
 * Data collection object info
 */
struct DCObjectInfo
{
   uint32_t id;
   uint32_t ownerId;
   uint32_t templateId;
   bool isTable;
   int retentionTime;   // retention time that selects storage class, 0 for default class
};

/**
 * Data collection objects
 */
static HashMap<uint32_t, DCObjectInfo> s_dcObjects(Ownership::True);

/**
 * Get retention time (in days) that selects DCI storage class, 0 selects default class. Expects columns retention_type,
 * retention_policy_id, retention_time and retention_time of the referenced policy (null if policy does not exist),
 * starting at given column. Mirrors DCObject::getStorageClass() in the server.
 */
int GetStorageClassRetentionTime(DB_RESULT hResult, int row, int column)
{
   switch(DBGetFieldLong(hResult, row, column))
   {
      case 0:  // retention policy; built-in policy 1 and non-existing policies use default class
         return (DBGetFieldULong(hResult, row, column + 1) == 1) ? 0 : DBGetFieldLong(hResult, row, column + 3);
      case 1:  // custom retention time
         return DBGetFieldLong(hResult, row, column + 2);
      default:
         return 0;
   }
}

/**
 * Load data collection objects from given table
 */
static bool LoadDataCollectionObjects(const wchar_t *table, bool isTable)
{
   wchar_t query[512];
   nx_swprintf(query, 512, L"SELECT d.item_id,d.node_id,d.template_id,d.retention_type,d.retention_policy_id,d.retention_time,p.retention_time "
         L"FROM %s d LEFT OUTER JOIN dci_retention_policies p ON p.id=d.retention_policy_id", table);
   DB_RESULT hResult = SQLSelect(query);
   if (hResult == nullptr)
      return false;

   int count = DBGetNumRows(hResult);
   for(int i = 0; i < count; i++)
   {
      DCObjectInfo *object = new DCObjectInfo;
      object->isTable = isTable;
      object->id = DBGetFieldULong(hResult, i, 0);
      object->ownerId = DBGetFieldULong(hResult, i, 1);
      object->templateId = DBGetFieldULong(hResult, i, 2);
      object->retentionTime = GetStorageClassRetentionTime(hResult, i, 3);
      s_dcObjects.set(object->id, object);
   }
   DBFreeResult(hResult);
   return true;
}

/**
 * Load data collection objects
 */
bool LoadDataCollectionObjects()
{
   s_dcObjects.clear();
   return LoadDataCollectionObjects(L"items", false) && LoadDataCollectionObjects(L"dc_tables", true);
}

/**
 * Get storage class for DCI
 */
const wchar_t *GetDCObjectStorageClass(uint32_t id)
{
   DCObjectInfo *object = s_dcObjects.get(id);
   if ((object == nullptr) || (object->retentionTime == 0))
      return L"default";
   if (object->retentionTime <= 7)
      return L"7";
   if (object->retentionTime <= 30)
      return L"30";
   if (object->retentionTime <= 90)
      return L"90";
   if (object->retentionTime <= 180)
      return L"180";
   return L"other";
}
