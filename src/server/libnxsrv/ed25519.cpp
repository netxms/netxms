/*
** NetXMS - Network Management System
** Server Library
** Copyright (C) 2003-2026 Raden Solutions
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
** File: ed25519.cpp
**
**/

#include "libnxsrv.h"
#include <nxcrypto.h>

#ifdef WITH_ED25519

/**
 * Generate Ed25519 key pair. Both keys are in raw form (ED25519_KEY_SIZE bytes each). Always fails if OpenSSL
 * library does not support Ed25519.
 */
bool LIBNXSRV_EXPORTABLE Ed25519GenerateKey(BYTE *privateKey, BYTE *publicKey)
{
   EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
   if (ctx == nullptr)
      return false;

   EVP_PKEY *key = nullptr;
   size_t privateKeySize = ED25519_KEY_SIZE, publicKeySize = ED25519_KEY_SIZE;
   bool success = (EVP_PKEY_keygen_init(ctx) == 1) && (EVP_PKEY_keygen(ctx, &key) == 1) &&
      (EVP_PKEY_get_raw_private_key(key, privateKey, &privateKeySize) == 1) &&
      (EVP_PKEY_get_raw_public_key(key, publicKey, &publicKeySize) == 1);
   EVP_PKEY_free(key);
   EVP_PKEY_CTX_free(ctx);
   return success;
}

/**
 * Sign data with Ed25519 private key in raw form. Signature buffer should be ED25519_SIGNATURE_SIZE bytes long.
 * Always fails if OpenSSL library does not support Ed25519.
 */
bool LIBNXSRV_EXPORTABLE Ed25519Sign(const BYTE *privateKey, const void *data, size_t size, BYTE *signature)
{
   EVP_PKEY *key = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, privateKey, ED25519_KEY_SIZE);
   if (key == nullptr)
      return false;

   EVP_MD_CTX *ctx = EVP_MD_CTX_new();
   size_t signatureSize = ED25519_SIGNATURE_SIZE;
   bool success = (ctx != nullptr) && (EVP_DigestSignInit(ctx, nullptr, nullptr, nullptr, key) == 1) &&
      (EVP_DigestSign(ctx, signature, &signatureSize, static_cast<const BYTE*>(data), size) == 1) &&
      (signatureSize == ED25519_SIGNATURE_SIZE);
   EVP_MD_CTX_free(ctx);
   EVP_PKEY_free(key);
   return success;
}

/**
 * Check Ed25519 signature (ED25519_SIGNATURE_SIZE bytes) of data against public key in raw form. Returns true
 * only if signature is valid (never if OpenSSL library does not support Ed25519).
 */
bool LIBNXSRV_EXPORTABLE Ed25519Verify(const BYTE *publicKey, const void *data, size_t size, const BYTE *signature)
{
   EVP_PKEY *key = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, publicKey, ED25519_KEY_SIZE);
   if (key == nullptr)
   {
      ERR_clear_error();
      return false;
   }

   EVP_MD_CTX *ctx = EVP_MD_CTX_new();
   bool valid = (ctx != nullptr) && (EVP_DigestVerifyInit(ctx, nullptr, nullptr, nullptr, key) == 1) &&
      (EVP_DigestVerify(ctx, signature, ED25519_SIGNATURE_SIZE, static_cast<const BYTE*>(data), size) == 1);
   EVP_MD_CTX_free(ctx);
   EVP_PKEY_free(key);
   if (!valid)
      ERR_clear_error();   // Invalid signature is an expected outcome and should not stay in error queue of the thread
   return valid;
}

#else   /* WITH_ED25519 */

bool LIBNXSRV_EXPORTABLE Ed25519GenerateKey(BYTE *privateKey, BYTE *publicKey)
{
   return false;
}

bool LIBNXSRV_EXPORTABLE Ed25519Sign(const BYTE *privateKey, const void *data, size_t size, BYTE *signature)
{
   return false;
}

bool LIBNXSRV_EXPORTABLE Ed25519Verify(const BYTE *publicKey, const void *data, size_t size, const BYTE *signature)
{
   return false;
}

#endif   /* WITH_ED25519 */
