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
** File: truststore.cpp
**
**/

#include "assess.h"

/**
 * Trust store keeps public keys the server accepts signatures of assessment bundles from, each with the name
 * of the publisher it belongs to. It is read from database every time it is needed: bundles are imported
 * rarely, and a key added, disabled or deleted on one server of a cluster is in effect on the others at once.
 */

#define KEY_COLUMNS L"key_id,public_key,publisher,enabled,created_by,creation_time"

/**
 * Read key from query result
 */
static bool ReadKey(DB_RESULT hResult, int row, TrustedKey *key)
{
   DBGetField(hResult, row, 0, key->keyId, BUNDLE_KEY_ID_LENGTH + 1);
   size_t keySize = DBGetFieldBinary(hResult, row, 1, key->publicKey, ED25519_KEY_SIZE);
   DBGetField(hResult, row, 2, key->publisher, MAX_BUNDLE_PUBLISHER_LENGTH);
   key->enabled = (DBGetFieldInt32(hResult, row, 3) != 0);
   key->createdBy = DBGetFieldUInt32(hResult, row, 4);
   key->creationTime = static_cast<time_t>(DBGetFieldUInt32(hResult, row, 5));
   return keySize == ED25519_KEY_SIZE;
}

/**
 * Get all keys from trust store
 */
bool GetTrustedKeys(StructArray<TrustedKey> *keys)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, L"SELECT " KEY_COLUMNS L" FROM assess_trusted_keys ORDER BY publisher,creation_time");
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         TrustedKey key;
         if (ReadKey(hResult, i, &key))
            keys->add(key);
         else
            nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_ASSESS, L"Key %s in trust store of assessment bundles is not valid and is ignored", key.keyId);
      }
      DBFreeResult(hResult);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return hResult != nullptr;
}

/**
 * Find key in trust store by its ID
 */
TrustStoreResult FindTrustedKey(const wchar_t *keyId, TrustedKey *key)
{
   TrustStoreResult result = TrustStoreResult::DB_FAILURE;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT " KEY_COLUMNS L" FROM assess_trusted_keys WHERE key_id=?");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, keyId, DB_BIND_STATIC);
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         result = ((DBGetNumRows(hResult) > 0) && ReadKey(hResult, 0, key)) ? TrustStoreResult::SUCCESS : TrustStoreResult::NOT_FOUND;
         DBFreeResult(hResult);
      }
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return result;
}

/**
 * Add public key (32 bytes, base64 encoded) of given publisher to trust store. ID of the key is placed
 * into provided buffer (BUNDLE_KEY_ID_LENGTH + 1 characters) when key is valid.
 */
TrustStoreResult AddTrustedKey(const wchar_t *publisher, const wchar_t *publicKeyText, uint32_t userId, wchar_t *keyId)
{
   if (!IsValidBundlePublisher(publisher))
      return TrustStoreResult::INVALID_PUBLISHER;

   char encodedKey[64];
   wchar_to_ASCII(publicKeyText, -1, encodedKey, sizeof(encodedKey));
   encodedKey[sizeof(encodedKey) - 1] = 0;
   char publicKey[ED25519_KEY_SIZE + 16];   // Larger than key to tell key of wrong size from valid one
   size_t keySize = sizeof(publicKey);
   if ((wcslen(publicKeyText) >= sizeof(encodedKey)) || !base64_decode(encodedKey, strlen(encodedKey), publicKey, &keySize) || (keySize != ED25519_KEY_SIZE))
      return TrustStoreResult::INVALID_KEY;

   GetBundleKeyId(reinterpret_cast<BYTE*>(publicKey), keyId);
   TrustedKey existingKey;
   TrustStoreResult result = FindTrustedKey(keyId, &existingKey);
   if (result != TrustStoreResult::NOT_FOUND)
      return (result == TrustStoreResult::SUCCESS) ? TrustStoreResult::ALREADY_EXISTS : result;

   result = TrustStoreResult::DB_FAILURE;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO assess_trusted_keys (" KEY_COLUMNS L") VALUES (?,?,?,'1',?,?)");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, keyId, DB_BIND_STATIC);
      DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, publicKey, static_cast<size_t>(ED25519_KEY_SIZE), DB_BIND_STATIC);
      DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, publisher, DB_BIND_STATIC);
      DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, userId);
      DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(time(nullptr)));
      if (DBExecute(hStmt))
         result = TrustStoreResult::SUCCESS;
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);

   if (result == TrustStoreResult::SUCCESS)
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_ASSESS, L"Key %s of publisher \"%s\" added to trust store of assessment bundles by user [%u]", keyId, publisher, userId);
   return result;
}

/**
 * Change key in trust store with given statement that has key ID as its only parameter
 */
static TrustStoreResult ChangeTrustedKey(const wchar_t *keyId, const wchar_t *query, TrustedKey *key)
{
   TrustStoreResult result = FindTrustedKey(keyId, key);
   if (result != TrustStoreResult::SUCCESS)
      return result;

   result = TrustStoreResult::DB_FAILURE;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, query);
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, keyId, DB_BIND_STATIC);
      if (DBExecute(hStmt))
         result = TrustStoreResult::SUCCESS;
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return result;
}

/**
 * Enable or disable key in trust store. Bundles signed with disabled key are not accepted.
 */
TrustStoreResult SetTrustedKeyState(const wchar_t *keyId, bool enabled, uint32_t userId)
{
   TrustedKey key;
   TrustStoreResult result = ChangeTrustedKey(keyId, enabled ? L"UPDATE assess_trusted_keys SET enabled='1' WHERE key_id=?" : L"UPDATE assess_trusted_keys SET enabled='0' WHERE key_id=?", &key);
   if (result == TrustStoreResult::SUCCESS)
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_ASSESS, L"Key %s of publisher \"%s\" in trust store of assessment bundles %s by user [%u]",
         keyId, key.publisher, enabled ? L"enabled" : L"disabled", userId);
   return result;
}

/**
 * Delete key from trust store
 */
TrustStoreResult DeleteTrustedKey(const wchar_t *keyId, uint32_t userId)
{
   TrustedKey key;
   TrustStoreResult result = ChangeTrustedKey(keyId, L"DELETE FROM assess_trusted_keys WHERE key_id=?", &key);
   if (result == TrustStoreResult::SUCCESS)
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_ASSESS, L"Key %s of publisher \"%s\" deleted from trust store of assessment bundles by user [%u]", keyId, key.publisher, userId);
   return result;
}

/**
 * Open bundle file and verify it against trust store: bundle should be signed with enabled key from trust
 * store and issued by the publisher that key belongs to. Members of the bundle are checked when they are read.
 */
bool OpenTrustedBundle(const wchar_t *fileName, SignedBundle *bundle, StringBuffer *errorText)
{
   if (!bundle->open(fileName))
   {
      errorText->append(bundle->getErrorText());
      return false;
   }

   TrustedKey key;
   TrustStoreResult result = FindTrustedKey(bundle->getKeyId(), &key);
   if (result != TrustStoreResult::SUCCESS)
   {
      if (result == TrustStoreResult::NOT_FOUND)
         errorText->appendFormattedString(L"bundle is signed with key %s which is not in trust store", bundle->getKeyId());
      else
         errorText->append(L"cannot read trust store");
      return false;
   }
   if (!key.enabled)
   {
      errorText->appendFormattedString(L"bundle is signed with key %s of publisher \"%s\" which is disabled", key.keyId, key.publisher);
      return false;
   }

   if (!bundle->verify(key.publicKey, key.publisher))
   {
      errorText->append(bundle->getErrorText());
      return false;
   }
   return true;
}
