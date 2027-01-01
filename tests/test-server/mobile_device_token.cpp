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
** File: mobile_device_token.cpp
**
** Tests for agent tokens of mobile device objects: issue, replacement,
** revocation, lookup of device by token, persistence, and token management
** on behalf of client session.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Save object to database
 */
static void SaveObject(const shared_ptr<MobileDevice>& object)
{
   object->markAsModified(MODIFY_ALL);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   AssertTrue(DBBegin(hdb));
   object->beginSave();
   bool success = object->saveToDatabase(hdb);
   if (success)
      DBCommit(hdb);
   else
      DBRollback(hdb);
   DBConnectionPoolReleaseConnection(hdb);
   AssertTrue(success);
}

/**
 * Load copy of object from database in the same way as on server start
 */
static shared_ptr<MobileDevice> LoadObject(uint32_t id)
{
   DB_STATEMENT preparedStatements[LSI_MAX_VALUE];
   memset(preparedStatements, 0, sizeof(preparedStatements));
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   shared_ptr<MobileDevice> object = make_shared<MobileDevice>();
   AssertTrue(object->loadFromDatabase(hdb, id, preparedStatements));
   for(int i = 0; i < LSI_MAX_VALUE; i++)
      if (preparedStatements[i] != nullptr)
         DBFreeStatement(preparedStatements[i]);
   DBConnectionPoolReleaseConnection(hdb);
   return object;
}

/**
 * Check if object is the given device
 */
static bool IsDevice(const shared_ptr<MobileDevice>& object, const shared_ptr<MobileDevice>& device)
{
   return (object != nullptr) && (object->getId() == device->getId());
}

/**
 * Test agent tokens of mobile devices
 */
void TestMobileDeviceTokens()
{
   shared_ptr<MobileDevice> device = make_shared<MobileDevice>(L"test-mobile-token-1", L"TEST-TOKEN-DEVICE-1");
   NetObjInsert(device, true, false);
   device->publish();   // New data collection target is hidden until published, as after creation by client
   shared_ptr<MobileDevice> otherDevice = make_shared<MobileDevice>(L"test-mobile-token-2", L"TEST-TOKEN-DEVICE-2");
   NetObjInsert(otherDevice, true, false);
   otherDevice->publish();

   StartTest(L"Mobile device token - issue and lookup");
   AssertEquals(static_cast<int64_t>(device->getTokenIssueTime()), static_cast<int64_t>(0));
   time_t issueTime = 0;
   UserAuthenticationToken token = device->issueToken(&issueTime);
   AssertFalse(token.isNull());
   AssertTrue(issueTime != 0);
   AssertEquals(static_cast<int64_t>(device->getTokenIssueTime()), static_cast<int64_t>(issueTime));
   AssertTrue(IsDevice(FindMobileDeviceByToken(token), device));

   // Text form accepted from agent resolves to the same device
   char tokenText[64];
   token.toStringA(tokenText);
   AssertTrue(IsDevice(FindMobileDeviceByToken(UserAuthenticationToken::parseA(tokenText)), device));
   EndTest();

   StartTest(L"Mobile device token - unknown and malformed tokens");
   BYTE unknownBytes[USER_AUTHENTICATION_TOKEN_LENGTH];
   memset(unknownBytes, 0x5A, sizeof(unknownBytes));
   AssertNull(FindMobileDeviceByToken(UserAuthenticationToken(unknownBytes)).get());
   AssertNull(FindMobileDeviceByToken(UserAuthenticationToken()).get());
   AssertNull(FindMobileDeviceByToken(UserAuthenticationToken::parseA("")).get());
   AssertNull(FindMobileDeviceByToken(UserAuthenticationToken::parseA("not-a-token")).get());
   AssertNull(FindMobileDeviceByToken(UserAuthenticationToken::parseA("!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!")).get());
   EndTest();

   StartTest(L"Mobile device token - tokens of different devices");
   time_t otherIssueTime = 0;
   UserAuthenticationToken otherToken = otherDevice->issueToken(&otherIssueTime);
   AssertFalse(token.equals(otherToken));
   AssertTrue(IsDevice(FindMobileDeviceByToken(token), device));
   AssertTrue(IsDevice(FindMobileDeviceByToken(otherToken), otherDevice));
   EndTest();

   StartTest(L"Mobile device token - new token replaces previous one");
   UserAuthenticationToken secondToken = device->issueToken(&issueTime);
   AssertFalse(token.equals(secondToken));
   AssertNull(FindMobileDeviceByToken(token).get());
   AssertTrue(IsDevice(FindMobileDeviceByToken(secondToken), device));
   AssertTrue(IsDevice(FindMobileDeviceByToken(otherToken), otherDevice));
   EndTest();

   StartTest(L"Mobile device token - save and reload");
   SaveObject(device);
   SaveObject(otherDevice);
   BYTE secondTokenHash[SHA256_DIGEST_SIZE];
   CalculateSHA256Hash(secondToken.value(), USER_AUTHENTICATION_TOKEN_LENGTH, secondTokenHash);
   BYTE otherTokenHash[SHA256_DIGEST_SIZE];
   CalculateSHA256Hash(otherToken.value(), USER_AUTHENTICATION_TOKEN_LENGTH, otherTokenHash);
   shared_ptr<MobileDevice> loaded = LoadObject(device->getId());
   AssertEquals(static_cast<int64_t>(loaded->getTokenIssueTime()), static_cast<int64_t>(issueTime));
   AssertTrue(loaded->isTokenHashEqual(secondTokenHash));
   AssertFalse(loaded->isTokenHashEqual(otherTokenHash));
   EndTest();

   StartTest(L"Mobile device token - JSON document");
   json_t *json = device->toJson();
   AssertTrue(json_is_string(json_object_get(json, "tokenIssueTime")));
   AssertEquals(static_cast<int64_t>(json_object_get_time(json, "tokenIssueTime", 0)), static_cast<int64_t>(issueTime));
   char *jsonText = json_dumps(json, 0);
   json_decref(json);
   AssertNotNull(jsonText);
   secondToken.toStringA(tokenText);
   AssertNull(strstr(jsonText, tokenText));
   char hashText[SHA256_DIGEST_SIZE * 2 + 1];
   BinToStrA(secondTokenHash, SHA256_DIGEST_SIZE, hashText);
   AssertNull(strstr(jsonText, hashText));
   strlwr(hashText);
   AssertNull(strstr(jsonText, hashText));
   MemFree(jsonText);
   EndTest();

   StartTest(L"Mobile device token - revoke");
   AssertTrue(device->revokeToken());
   AssertEquals(static_cast<int64_t>(device->getTokenIssueTime()), static_cast<int64_t>(0));
   AssertNull(FindMobileDeviceByToken(secondToken).get());
   AssertFalse(device->isTokenHashEqual(secondTokenHash));
   AssertFalse(device->revokeToken());
   AssertTrue(IsDevice(FindMobileDeviceByToken(otherToken), otherDevice));

   // Device without token does not match hash of null token
   BYTE nullTokenHash[SHA256_DIGEST_SIZE];
   CalculateSHA256Hash(UserAuthenticationToken().value(), USER_AUTHENTICATION_TOKEN_LENGTH, nullTokenHash);
   AssertFalse(device->isTokenHashEqual(nullTokenHash));
   BYTE zeroHash[SHA256_DIGEST_SIZE];
   memset(zeroHash, 0, sizeof(zeroHash));
   AssertFalse(device->isTokenHashEqual(zeroHash));

   json = device->toJson();
   AssertTrue(json_is_null(json_object_get(json, "tokenIssueTime")));
   json_decref(json);

   SaveObject(device);
   loaded = LoadObject(device->getId());
   AssertEquals(static_cast<int64_t>(loaded->getTokenIssueTime()), static_cast<int64_t>(0));
   AssertFalse(loaded->isTokenHashEqual(secondTokenHash));
   AssertFalse(loaded->isTokenHashEqual(zeroHash));
   EndTest();

   StartTest(L"Mobile device token - management on behalf of client session");
   DetachedClientSession session(0, L"test");
   DetachedClientSession stranger(0x7FFFFFF0, L"test");
   UserAuthenticationToken sessionToken;
   time_t sessionIssueTime = 0;

   AssertEquals(IssueMobileDeviceToken(0x7FFFFFF0, &session, &sessionToken, &sessionIssueTime), static_cast<uint32_t>(RCC_INVALID_OBJECT_ID));
   AssertEquals(RevokeMobileDeviceToken(0x7FFFFFF0, &session), static_cast<uint32_t>(RCC_INVALID_OBJECT_ID));

   AssertEquals(IssueMobileDeviceToken(g_infrastructureServiceRoot->getId(), &session, &sessionToken, &sessionIssueTime), static_cast<uint32_t>(RCC_INCOMPATIBLE_OPERATION));
   AssertEquals(RevokeMobileDeviceToken(g_infrastructureServiceRoot->getId(), &session), static_cast<uint32_t>(RCC_INCOMPATIBLE_OPERATION));

   AssertEquals(IssueMobileDeviceToken(device->getId(), &stranger, &sessionToken, &sessionIssueTime), static_cast<uint32_t>(RCC_ACCESS_DENIED));
   AssertTrue(sessionToken.isNull());
   AssertEquals(static_cast<int64_t>(device->getTokenIssueTime()), static_cast<int64_t>(0));
   AssertEquals(RevokeMobileDeviceToken(otherDevice->getId(), &stranger), static_cast<uint32_t>(RCC_ACCESS_DENIED));
   AssertTrue(IsDevice(FindMobileDeviceByToken(otherToken), otherDevice));

   AssertEquals(IssueMobileDeviceToken(device->getId(), &session, &sessionToken, &sessionIssueTime), static_cast<uint32_t>(RCC_SUCCESS));
   AssertFalse(sessionToken.isNull());
   AssertEquals(static_cast<int64_t>(device->getTokenIssueTime()), static_cast<int64_t>(sessionIssueTime));
   AssertTrue(IsDevice(FindMobileDeviceByToken(sessionToken), device));

   AssertEquals(RevokeMobileDeviceToken(device->getId(), &session), static_cast<uint32_t>(RCC_SUCCESS));
   AssertNull(FindMobileDeviceByToken(sessionToken).get());
   AssertEquals(RevokeMobileDeviceToken(device->getId(), &session), static_cast<uint32_t>(RCC_SUCCESS));
   EndTest();

   StartTest(L"Mobile device token - deleted device");
   otherDevice->deleteObject();
   AssertNull(FindMobileDeviceByToken(otherToken).get());
   device->deleteObject();
   EndTest();
}
