/*
** NetXMS - Network Management System
** Copyright (C) 2003-2025 Victor Kirhenshtein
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
** File: mobile.cpp
**/

#include "nxcore.h"

#define DEBUG_TAG_MOBILE   _T("mobile")

/**
 * Default constructor
 */
MobileDevice::MobileDevice() : super(Pollable::NONE)
{
   m_commProtocol[0] = 0;
	m_lastReportTime = 0;
	m_batteryLevel = -1;
	m_speed = -1;
	m_direction = -1;
	m_altitude = 0;
   memset(m_tokenHash, 0, sizeof(m_tokenHash));
   m_tokenIssueTime = 0;
}

/**
 * Constructor for creating new mobile device object
 */
MobileDevice::MobileDevice(const TCHAR *name, const TCHAR *deviceId) : super(name, Pollable::NONE), m_deviceId(deviceId)
{
   m_commProtocol[0] = 0;
	m_lastReportTime = 0;
	m_batteryLevel = -1;
   m_speed = -1;
   m_direction = -1;
   m_altitude = 0;
   memset(m_tokenHash, 0, sizeof(m_tokenHash));
   m_tokenIssueTime = 0;
}

/**
 * Destructor
 */
MobileDevice::~MobileDevice()
{
}

/**
 * Create object from database data
 */
bool MobileDevice::loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements)
{
   m_id = id;

   if (!loadCommonProperties(hdb, preparedStatements) || !super::loadFromDatabase(hdb, id, preparedStatements))
      return false;

   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT device_id,vendor,model,serial_number,os_name,os_version,user_id,battery_level,comm_protocol,speed,direction,altitude,token_hash,token_issue_time FROM mobile_devices WHERE id=?"));
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
	DB_RESULT hResult = DBSelectPrepared(hStmt);
	if (hResult == nullptr)
	{
	   DBFreeStatement(hStmt);
		return false;
	}

	m_deviceId = DBGetFieldAsSharedString(hResult, 0, 0);
	m_vendor = DBGetFieldAsSharedString(hResult, 0, 1);
	m_model = DBGetFieldAsSharedString(hResult, 0, 2);
	m_serialNumber = DBGetFieldAsSharedString(hResult, 0, 3);
	m_osName = DBGetFieldAsSharedString(hResult, 0, 4);
	m_osVersion = DBGetFieldAsSharedString(hResult, 0, 5);
	m_userId = DBGetFieldAsSharedString(hResult, 0, 6);
	m_batteryLevel = static_cast<int8_t>(DBGetFieldLong(hResult, 0, 7));
	DBGetField(hResult, 0, 8, m_commProtocol, 32);
   m_speed = static_cast<float>(DBGetFieldDouble(hResult, 0, 9));
   m_direction = static_cast<int16_t>(DBGetFieldLong(hResult, 0, 10));
   m_altitude = DBGetFieldLong(hResult, 0, 11);

   // Token is accepted only if stored hash is complete
   wchar_t tokenHash[SHA256_DIGEST_SIZE * 2 + 1];
   DBGetField(hResult, 0, 12, tokenHash, SHA256_DIGEST_SIZE * 2 + 1);
   time_t tokenIssueTime = static_cast<time_t>(DBGetFieldULong(hResult, 0, 13));
   if ((tokenIssueTime != 0) && (StrToBin(tokenHash, m_tokenHash, SHA256_DIGEST_SIZE) == SHA256_DIGEST_SIZE))
      m_tokenIssueTime = tokenIssueTime;

	DBFreeResult(hResult);
   DBFreeStatement(hStmt);

   // Load DCI and access list
   loadACLFromDB(hdb, preparedStatements);
   loadItemsFromDB(hdb, preparedStatements);
   for(int i = 0; i < m_dcObjects.size(); i++)
      if (!m_dcObjects.get(i)->loadThresholdsFromDB(hdb, preparedStatements))
         return false;
   loadDCIListForCleanup(hdb);

   return true;
}

/**
 * Save object to database
 */
bool MobileDevice::saveToDatabase(DB_HANDLE hdb)
{
   bool success = super::saveToDatabase(hdb);
   if (success && (m_saveFlags & MODIFY_OTHER))
   {
      static const TCHAR *columns[] = {
         _T("device_id") ,_T("vendor"), _T("model"), _T("serial_number"), _T("os_name"), _T("os_version"), _T("user_id"), _T("battery_level"),
         _T("comm_protocol"), _T("speed"), _T("direction"), _T("altitude"), _T("token_hash"), _T("token_issue_time"), nullptr
      };
      DB_STATEMENT hStmt = DBPrepareMerge(hdb, _T("mobile_devices"), _T("id"), m_id, columns);
      if (hStmt != nullptr)
      {
         lockProperties();

         // Speed is stored as text; 9 significant digits are enough for single precision number
         wchar_t speed[21];
         nx_swprintf(speed, 21, L"%.9g", m_speed);

         wchar_t tokenHash[SHA256_DIGEST_SIZE * 2 + 1] = L"";
         if (m_tokenIssueTime != 0)
            BinToStr(m_tokenHash, SHA256_DIGEST_SIZE, tokenHash);

         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, m_deviceId, DB_BIND_STATIC);
         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, m_vendor, DB_BIND_STATIC);
         DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, m_model, DB_BIND_STATIC);
         DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, m_serialNumber, DB_BIND_STATIC);
         DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, m_osName, DB_BIND_STATIC);
         DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, m_osVersion, DB_BIND_STATIC);
         DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, m_userId, DB_BIND_STATIC);
         DBBind(hStmt, 8, DB_SQLTYPE_INTEGER, m_batteryLevel);
         DBBind(hStmt, 9, DB_SQLTYPE_VARCHAR, m_commProtocol, DB_BIND_STATIC);
         DBBind(hStmt, 10, DB_SQLTYPE_VARCHAR, speed, DB_BIND_STATIC);
         DBBind(hStmt, 11, DB_SQLTYPE_INTEGER, m_direction);
         DBBind(hStmt, 12, DB_SQLTYPE_INTEGER, m_altitude);
         DBBind(hStmt, 13, DB_SQLTYPE_VARCHAR, tokenHash, DB_BIND_STATIC);
         DBBind(hStmt, 14, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_tokenIssueTime));
         DBBind(hStmt, 15, DB_SQLTYPE_INTEGER, m_id);

         success = DBExecute(hStmt);

         unlockProperties();

         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }
   }
   return success;
}

/**
 * Delete object from database
 */
bool MobileDevice::deleteFromDatabase(DB_HANDLE hdb)
{
   bool success = super::deleteFromDatabase(hdb);
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM mobile_devices WHERE id=?"));
   return success;
}

/**
 * Create CSCP message with object's data
 */
void MobileDevice::fillMessageLocked(NXCPMessage *msg, uint32_t userId)
{
   super::fillMessageLocked(msg, userId);

   msg->setField(VID_COMM_PROTOCOL, m_commProtocol);
	msg->setField(VID_DEVICE_ID, m_deviceId);
	msg->setField(VID_VENDOR, m_vendor);
	msg->setField(VID_MODEL, m_model);
	msg->setField(VID_SERIAL_NUMBER, m_serialNumber);
	msg->setField(VID_OS_NAME, m_osName);
	msg->setField(VID_OS_VERSION, m_osVersion);
	msg->setField(VID_USER_ID, m_userId);
	msg->setField(VID_BATTERY_LEVEL, static_cast<int16_t>(m_batteryLevel));
	msg->setFieldFromTime(VID_LAST_CHANGE_TIME, m_lastReportTime);
   msg->setField(VID_SPEED, m_speed);
   msg->setField(VID_DIRECTION, m_direction);
   msg->setField(VID_ALTITUDE, m_altitude);
   msg->setFieldFromTime(VID_TOKEN_ISSUE_TIME, m_tokenIssueTime);
}

/**
 * Modify object from message
 */
uint32_t MobileDevice::modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session)
{
   return super::modifyFromMessageInternal(msg, session);
}

/**
 * Update system information from NXCP message
 */
void MobileDevice::updateSystemInfo(const MobileDeviceInfo& deviceInfo)
{
	lockProperties();
   m_lastReportTime = time(nullptr);
   _tcslcpy(m_commProtocol, deviceInfo.commProtocol, 32);
	m_vendor = deviceInfo.vendor;
	m_model = deviceInfo.model;
	m_serialNumber = deviceInfo.serialNumber;
	m_osName = deviceInfo.osName;
	m_osVersion = deviceInfo.osVersion;
	m_userId = deviceInfo.userId;

	setModified(MODIFY_OTHER | MODIFY_COMMON_PROPERTIES);
	unlockProperties();
}

/**
 * Update status from NXCP message
 */
void MobileDevice::updateStatus(const MobileDeviceStatus& status)
{
	lockProperties();

	if (status.timestamp != 0)
	{
	   if (status.timestamp > m_lastReportTime)
	      m_lastReportTime = status.timestamp;
	}
	else
	{
	   m_lastReportTime = time(nullptr);
	}

	_tcslcpy(m_commProtocol, status.commProtocol, 32);
	m_batteryLevel = status.batteryLevel;
   m_speed = status.speed;
   m_direction = status.direction;
	if (status.geoLocation.isValid())
	{
      m_altitude = status.altitude;
	   updateGeoLocation(status.geoLocation);
   }
	if (!m_ipAddress.equals(status.ipAddress))
	{
	   m_ipAddress = status.ipAddress;
      setModified(MODIFY_COMMON_PROPERTIES);
	}

	TCHAR temp[64];
	nxlog_debug_tag(DEBUG_TAG_MOBILE, 5, _T("Mobile device %s [%u] status update (battery=%d addr=%s timestamp=%u loc=[%s %s] accuracy=%d)"),
	      m_name, m_id, m_batteryLevel, m_ipAddress.toString(temp), static_cast<uint32_t>(status.geoLocation.getTimestamp()),
			status.geoLocation.getLatitudeAsString(), status.geoLocation.getLongitudeAsString(), status.geoLocation.getAccuracy());

	setModified(MODIFY_OTHER);
	unlockProperties();
}

/**
 * Issue new agent token for this device. Token issued before becomes invalid. Clear text value of the token is
 * returned to the caller and is not kept by the server, only its hash is.
 */
UserAuthenticationToken MobileDevice::issueToken(time_t *issueTime)
{
   BYTE bytes[USER_AUTHENTICATION_TOKEN_LENGTH];
   GenerateRandomBytes(bytes, USER_AUTHENTICATION_TOKEN_LENGTH);

   lockProperties();
   CalculateSHA256Hash(bytes, USER_AUTHENTICATION_TOKEN_LENGTH, m_tokenHash);
   m_tokenIssueTime = time(nullptr);
   *issueTime = m_tokenIssueTime;
   setModified(MODIFY_OTHER);
   unlockProperties();

   nxlog_debug_tag(DEBUG_TAG_MOBILE, 4, L"New agent token issued for mobile device %s [%u]", m_name, m_id);
   return UserAuthenticationToken(bytes);
}

/**
 * Revoke agent token of this device. Returns false if token was not set.
 */
bool MobileDevice::revokeToken()
{
   lockProperties();
   bool revoked = (m_tokenIssueTime != 0);
   if (revoked)
   {
      memset(m_tokenHash, 0, sizeof(m_tokenHash));
      m_tokenIssueTime = 0;
      setModified(MODIFY_OTHER);
   }
   unlockProperties();

   if (revoked)
      nxlog_debug_tag(DEBUG_TAG_MOBILE, 4, L"Agent token revoked for mobile device %s [%u]", m_name, m_id);
   return revoked;
}

/**
 * Check if given hash is the hash of agent token of this device. Device without token does not match any hash.
 */
bool MobileDevice::isTokenHashEqual(const BYTE *hash) const
{
   lockProperties();
   bool equal = (m_tokenIssueTime != 0) && !memcmp(m_tokenHash, hash, SHA256_DIGEST_SIZE);
   unlockProperties();
   return equal;
}

/**
 * Find mobile device object for agent token management on behalf of client session. The session user must have modify
 * access to the object. On failure request completion code is stored in *rcc and denied access is written to audit log.
 */
static shared_ptr<MobileDevice> FindMobileDeviceForTokenManagement(uint32_t objectId, GenericClientSession *session, uint32_t *rcc)
{
   shared_ptr<NetObj> object = FindObjectById(objectId);
   if ((object == nullptr) || object->isUnpublished() || object->isDeleted())
   {
      *rcc = RCC_INVALID_OBJECT_ID;
      return shared_ptr<MobileDevice>();
   }

   if (!object->checkAccessRights(session->getUserId(), OBJECT_ACCESS_MODIFY))
   {
      session->writeAuditLog(AUDIT_OBJECTS, false, objectId, L"Access denied on agent token management for object %s [%u]", object->getName(), objectId);
      *rcc = RCC_ACCESS_DENIED;
      return shared_ptr<MobileDevice>();
   }

   if (object->getObjectClass() != OBJECT_MOBILEDEVICE)
   {
      *rcc = RCC_INCOMPATIBLE_OPERATION;
      return shared_ptr<MobileDevice>();
   }

   *rcc = RCC_SUCCESS;
   return static_pointer_cast<MobileDevice>(object);
}

/**
 * Issue agent token for mobile device on behalf of client session. Clear text value of the token and its issue time
 * are stored in *token and *issueTime on success.
 */
uint32_t NXCORE_EXPORTABLE IssueMobileDeviceToken(uint32_t objectId, GenericClientSession *session, UserAuthenticationToken *token, time_t *issueTime)
{
   uint32_t rcc;
   shared_ptr<MobileDevice> device = FindMobileDeviceForTokenManagement(objectId, session, &rcc);
   if (device == nullptr)
      return rcc;

   *token = device->issueToken(issueTime);
   session->writeAuditLog(AUDIT_OBJECTS, true, objectId, L"Agent token issued for mobile device %s [%u]", device->getName(), objectId);
   return RCC_SUCCESS;
}

/**
 * Revoke agent token of mobile device on behalf of client session. Revoking a token that is not set is a successful no-op.
 */
uint32_t NXCORE_EXPORTABLE RevokeMobileDeviceToken(uint32_t objectId, GenericClientSession *session)
{
   uint32_t rcc;
   shared_ptr<MobileDevice> device = FindMobileDeviceForTokenManagement(objectId, session, &rcc);
   if (device == nullptr)
      return rcc;

   if (device->revokeToken())
      session->writeAuditLog(AUDIT_OBJECTS, true, objectId, L"Agent token revoked for mobile device %s [%u]", device->getName(), objectId);
   return RCC_SUCCESS;
}

/**
 * Get value for server's internal parameter
 */
DataCollectionError MobileDevice::getInternalMetric(const TCHAR *name, TCHAR *buffer, size_t size)
{
   DataCollectionError rc = super::getInternalMetric(name, buffer, size);
	if (rc != DCE_NOT_SUPPORTED)
		return rc;

	rc = DCE_SUCCESS;
   if (!_tcsicmp(name, _T("MobileDevice.Altitude")))
   {
      _sntprintf(buffer, size, _T("%d"), m_altitude);
   }
   else if (!_tcsicmp(name, _T("MobileDevice.BatteryLevel")))
   {
      _sntprintf(buffer, size, _T("%d"), static_cast<int32_t>(m_batteryLevel));
   }
   else if (!_tcsicmp(name, _T("MobileDevice.CommProtocol")))
   {
      _tcslcpy(buffer, m_commProtocol, size);
   }
   else if (!_tcsicmp(name, _T("MobileDevice.DeviceId")))
   {
		_tcslcpy(buffer, m_deviceId, size);
   }
   else if (!_tcsicmp(name, _T("MobileDevice.Direction")))
   {
      _sntprintf(buffer, size, _T("%d"), static_cast<int32_t>(m_direction));
   }
   else if (!_tcsicmp(name, _T("MobileDevice.LastReportTime")))
   {
		_sntprintf(buffer, size, INT64_FMT, static_cast<int64_t>(m_lastReportTime));
   }
   else if (!_tcsicmp(name, _T("MobileDevice.Model")))
   {
		_tcslcpy(buffer, m_model, size);
   }
   else if (!_tcsicmp(name, _T("MobileDevice.OS.Name")))
   {
		_tcslcpy(buffer, m_osName, size);
   }
   else if (!_tcsicmp(name, _T("MobileDevice.OS.Version")))
   {
		_tcslcpy(buffer, m_osVersion, size);
   }
   else if (!_tcsicmp(name, _T("MobileDevice.SerialNumber")))
   {
		_tcslcpy(buffer, m_serialNumber, size);
   }
   else if (!_tcsicmp(name, _T("MobileDevice.Speed")))
   {
      _sntprintf(buffer, size, _T("%f"), m_speed);
   }
   else if (!_tcsicmp(name, _T("MobileDevice.Vendor")))
   {
		_tcslcpy(buffer, m_vendor, size);
   }
   else if (!_tcsicmp(name, _T("MobileDevice.UserId")))
   {
		_tcslcpy(buffer, m_userId, size);
   }
   else
   {
      rc = DCE_NOT_SUPPORTED;
   }

   return rc;
}

/**
 * Calculate compound status
 */
void MobileDevice::calculateCompoundStatus(bool forcedRecalc)
{
   NetObj::calculateCompoundStatus(forcedRecalc);

   // Assume normal status by default for mobile device
   lockProperties();
   if (m_status == STATUS_UNKNOWN)
   {
      m_status = STATUS_NORMAL;
      setModified(MODIFY_RUNTIME);
   }
   unlockProperties();
}

/**
 * Create NXSL object for this object
 */
NXSL_Value *MobileDevice::createNXSLObject(NXSL_VM *vm)
{
   return vm->createValue(vm->createObject(&g_nxslMobileDeviceClass, new shared_ptr<MobileDevice>(self())));
}

/**
 * Serialize object to JSON
 */
json_t *MobileDevice::toJson(uint32_t flags)
{
   json_t *root = super::toJson(flags);

   lockProperties();
   if (flags & OBJECT_JSON_RUNTIME_DATA)
   {
      json_object_set_new(root, "altitude", json_integer(m_altitude));
      json_object_set_new(root, "batteryLevel", json_integer(m_batteryLevel));
      json_object_set_new(root, "direction", json_integer(m_direction));
      json_object_set_new(root, "lastReportTime", json_integer(m_lastReportTime));
      json_object_set_new(root, "speed", json_real(m_speed));
   }
   json_object_set_new(root, "commProtocol", json_string_t(m_commProtocol));
   json_object_set_new(root, "deviceId", json_string_t(m_deviceId));
   json_object_set_new(root, "ipAddress", m_ipAddress.toJson());
   json_object_set_new(root, "model", json_string_t(m_model));
   json_object_set_new(root, "osName", json_string_t(m_osName));
   json_object_set_new(root, "osVersion", json_string_t(m_osVersion));
   json_object_set_new(root, "serialNumber", json_string_t(m_serialNumber));
   json_object_set_new(root, "tokenIssueTime", json_time_string(m_tokenIssueTime));
   json_object_set_new(root, "userId", json_string_t(m_userId));
   json_object_set_new(root, "vendor", json_string_t(m_vendor));
   unlockProperties();

   return root;
}
