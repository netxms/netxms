/*
** NetXMS - Network Management System
** Copyright (C) 2007-2026 Raden Solutions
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
** File: cert.cpp
**
**/

#include "nxcore.h"
#include <nxcore_agent_tunnel.h>
#include <nxcrypto.h>
#include <nxstat.h>
#include <openssl/x509v3.h>

#define DEBUG_TAG    L"crypto.cert"

#if OPENSSL_VERSION_NUMBER < 0x10100000L
static inline ASN1_TIME *X509_getm_notBefore(const X509 *x)
{
   return X509_get_notBefore(x);
}

static inline ASN1_TIME *X509_getm_notAfter(const X509 *x)
{
   return X509_get_notAfter(x);
}

static inline const ASN1_TIME *X509_get0_notAfter(const X509 *x)
{
   return X509_get_notAfter(x);
}

static inline const unsigned char *ASN1_STRING_get0_data(const ASN1_STRING *s)
{
   return s->data;
}
#endif

/**
 * Server certificate file information
 */
StringSet g_trustedCertificates;
StringSet g_crlList;
wchar_t g_serverCertificatePath[MAX_PATH] = L"";
wchar_t g_serverCertificateKeyPath[MAX_PATH] = L"";
char g_serverCertificatePassword[MAX_PASSWORD] = "";
wchar_t g_internalCACertificatePath[MAX_PATH] = L"";
wchar_t g_internalCACertificateKeyPath[MAX_PATH] = L"";
char g_internalCACertificatePassword[MAX_PASSWORD] = "";

/**
 * Server certificate
 */
static X509 *s_serverCertificate = nullptr;
static EVP_PKEY *s_serverCertificateKey = nullptr;

/**
 * Server internal certificate
 */
static X509 *s_internalCACertificate = nullptr;
static EVP_PKEY *s_internalCACertificateKey = nullptr;

/**
 * Trusted CA certificate store
 */
static X509_STORE *s_trustedCertificateStore = nullptr;
static Mutex s_certificateStoreLock;

/**
 * Log record ID
 */
static VolatileCounter s_logRecordId = 0;

#if OPENSSL_VERSION_NUMBER >= 0x30000000L

/**
 * Verify CSR signature without enforcing the PKCS#10 version field. NetXMS agents up to and
 * including 6.1.2 send CSRs with version=1, which OpenSSL 3.5+ rejects in X509_REQ_verify_ex.
 */
static bool VerifyCertificateRequestSignature(X509_REQ *request, EVP_PKEY *pubkey)
{
   const ASN1_BIT_STRING *signature = nullptr;
   const X509_ALGOR *algorithm = nullptr;
   X509_REQ_get0_signature(request, &signature, &algorithm);
   if ((signature == nullptr) || (algorithm == nullptr))
      return false;

   int digestNid = NID_undef;
   if (!OBJ_find_sigid_algs(OBJ_obj2nid(algorithm->algorithm), &digestNid, nullptr) || (digestNid == NID_undef))
      return false;

   const EVP_MD *md = EVP_get_digestbynid(digestNid);
   if (md == nullptr)
      return false;

   unsigned char *tbs = nullptr;
   int tbsLen = i2d_re_X509_REQ_tbs(request, &tbs);
   if (tbsLen <= 0)
      return false;

   bool result = false;
   EVP_MD_CTX *ctx = EVP_MD_CTX_new();
   if (ctx != nullptr)
   {
      if ((EVP_DigestVerifyInit(ctx, nullptr, md, nullptr, pubkey) == 1) &&
          (EVP_DigestVerify(ctx, ASN1_STRING_get0_data(signature), ASN1_STRING_length(signature), tbs, tbsLen) == 1))
      {
         result = true;
      }
      EVP_MD_CTX_free(ctx);
   }
   OPENSSL_free(tbs);
   return result;
}

#endif   /* OPENSSL_VERSION_NUMBER >= 0x30000000L */

/**
 * OIDs of private certificate extensions carrying agent identity attributes (non-critical)
 */
#define OID_AGENT_IDENTITY_HARDWARE_ID "1.3.6.1.4.1.57163.2.1"
#define OID_AGENT_IDENTITY_HOSTNAME    "1.3.6.1.4.1.57163.2.2"

/**
 * Add non-critical private extension with given DER encoded value to certificate
 */
static bool AddPrivateExtension(X509 *cert, const char *oid, const BYTE *der, int derLen)
{
   ASN1_OBJECT *obj = OBJ_txt2obj(oid, 1);
   if (obj == nullptr)
      return false;

   bool success = false;
   ASN1_OCTET_STRING *data = ASN1_OCTET_STRING_new();
   if ((data != nullptr) && ASN1_OCTET_STRING_set(data, der, derLen))
   {
      X509_EXTENSION *ext = X509_EXTENSION_create_by_OBJ(nullptr, obj, 0, data);
      if (ext != nullptr)
      {
         success = (X509_add_ext(cert, ext, -1) == 1);
         X509_EXTENSION_free(ext);
      }
   }
   ASN1_OCTET_STRING_free(data);
   ASN1_OBJECT_free(obj);
   return success;
}

/**
 * Add agent identity attributes to certificate
 */
static bool AddAgentIdentityAttributes(X509 *cert, const wchar_t *hostname, const BYTE *hardwareId)
{
   if (hardwareId != nullptr)
   {
      ASN1_OCTET_STRING *value = ASN1_OCTET_STRING_new();
      if (value == nullptr)
         return false;
      BYTE *der = nullptr;
      int len = ASN1_OCTET_STRING_set(value, hardwareId, HARDWARE_ID_LENGTH) ? i2d_ASN1_OCTET_STRING(value, &der) : 0;
      ASN1_OCTET_STRING_free(value);
      bool success = (len > 0) && AddPrivateExtension(cert, OID_AGENT_IDENTITY_HARDWARE_ID, der, len);
      OPENSSL_free(der);
      if (!success)
         return false;
   }

   if ((hostname != nullptr) && (*hostname != 0))
   {
      ASN1_UTF8STRING *value = ASN1_UTF8STRING_new();
      if (value == nullptr)
         return false;
      char *utf8name = UTF8StringFromWideString(hostname);
      BYTE *der = nullptr;
      int len = ASN1_STRING_set(value, utf8name, -1) ? i2d_ASN1_UTF8STRING(value, &der) : 0;
      MemFree(utf8name);
      ASN1_UTF8STRING_free(value);
      bool success = (len > 0) && AddPrivateExtension(cert, OID_AGENT_IDENTITY_HOSTNAME, der, len);
      OPENSSL_free(der);
      if (!success)
         return false;
   }

   return true;
}

/**
 * Get DER encoded value of certificate extension with given OID
 */
static const ASN1_OCTET_STRING *GetExtensionValue(const X509 *cert, const char *oid)
{
   ASN1_OBJECT *obj = OBJ_txt2obj(oid, 1);
   if (obj == nullptr)
      return nullptr;
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
   int index = X509_get_ext_by_OBJ(cert, obj, -1);
#else
   int index = X509_get_ext_by_OBJ(const_cast<X509*>(cert), obj, -1);
#endif
   ASN1_OBJECT_free(obj);
   if (index == -1)
      return nullptr;
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
   X509_EXTENSION *ext = const_cast<X509_EXTENSION*>(X509_get_ext(cert, index));
#else
   X509_EXTENSION *ext = X509_get_ext(const_cast<X509*>(cert), index);
#endif
   return (ext != nullptr) ? X509_EXTENSION_get_data(ext) : nullptr;
}

/**
 * Get agent identity attributes from certificate. Hardware ID is left unchanged and hostname
 * is set to empty string if corresponding attribute is not present in certificate.
 */
void GetAgentCertificateIdentity(const X509 *cert, StringBuffer *hostname, GenericId<HARDWARE_ID_LENGTH> *hardwareId)
{
   hostname->clear();

   const ASN1_OCTET_STRING *ext = GetExtensionValue(cert, OID_AGENT_IDENTITY_HARDWARE_ID);
   if (ext != nullptr)
   {
      const unsigned char *bytes = ASN1_STRING_get0_data(ext);
      ASN1_OCTET_STRING *value = d2i_ASN1_OCTET_STRING(nullptr, &bytes, ASN1_STRING_length(ext));
      if (value != nullptr)
      {
         if (ASN1_STRING_length(value) == HARDWARE_ID_LENGTH)
            *hardwareId = GenericId<HARDWARE_ID_LENGTH>(ASN1_STRING_get0_data(value), HARDWARE_ID_LENGTH);
         ASN1_OCTET_STRING_free(value);
      }
   }

   ext = GetExtensionValue(cert, OID_AGENT_IDENTITY_HOSTNAME);
   if (ext != nullptr)
   {
      const unsigned char *bytes = ASN1_STRING_get0_data(ext);
      ASN1_UTF8STRING *value = d2i_ASN1_UTF8STRING(nullptr, &bytes, ASN1_STRING_length(ext));
      if (value != nullptr)
      {
         hostname->appendUtf8String(reinterpret_cast<const char*>(ASN1_STRING_get0_data(value)), ASN1_STRING_length(value));
         ASN1_UTF8STRING_free(value);
      }
   }
}

/**
 * Issue certificate signed with server's certificate
 */
X509 *IssueCertificate(X509_REQ *request, const char *ou, const char *cn, int days, const wchar_t *identityHostname,
         const BYTE *identityHardwareId, bool acceptLegacyVersion)
{
   nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: new certificate request (CN override: %hs, OU override: %hs)"),
            (cn != nullptr) ? cn : "<not set>", (ou != nullptr) ? ou : "<not set>");


   if (s_internalCACertificate == nullptr || s_internalCACertificateKey == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: CA certificate not set"));
      return nullptr;
   }

   X509_NAME *requestSubject = const_cast<X509_NAME*>(X509_REQ_get_subject_name(request));
   if (requestSubject == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: cannot get subject from certificate request"));
      return nullptr;
   }

   X509 *cert = X509_new();
   if (cert == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: call to X509_new() failed"));
      return nullptr;
   }

   if (X509_set_version(cert, 2) != 1)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: call to X509_set_version() failed"));
      X509_free(cert);
      return nullptr;
   }

#if OPENSSL_VERSION_NUMBER >= 0x10100000L
   ASN1_INTEGER *serial = ASN1_INTEGER_new();
#else
   ASN1_INTEGER *serial = M_ASN1_INTEGER_new();
#endif
   ASN1_INTEGER_set(serial, 0);
   int rc = X509_set_serialNumber(cert, serial);
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
   ASN1_INTEGER_free(serial);
#else
   M_ASN1_INTEGER_free(serial);
#endif
   if (rc != 1)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: cannot set certificate serial number"));
      X509_free(cert);
      return nullptr;
   }

   X509_NAME *subject;
   if ((cn != nullptr) || (ou != nullptr))
   {
      subject = X509_NAME_dup(requestSubject);
      if (subject != nullptr)
      {
         if (ou != nullptr)
         {
            int idx = X509_NAME_get_index_by_NID(subject, NID_organizationalUnitName, -1);
            if (idx != -1)
               X509_NAME_ENTRY_free(X509_NAME_delete_entry(subject, idx));
            if (!X509_NAME_add_entry_by_txt(subject, "OU", MBSTRING_UTF8, (const BYTE *)ou, -1, -1, 0))
               nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: X509_NAME_add_entry_by_txt failed for OU=%hs"), ou);
         }
         if (cn != nullptr)
         {
            int idx = X509_NAME_get_index_by_NID(subject, NID_commonName, -1);
            if (idx != -1)
               X509_NAME_ENTRY_free(X509_NAME_delete_entry(subject, idx));
            if (!X509_NAME_add_entry_by_txt(subject, "CN", MBSTRING_UTF8, (const BYTE *)cn, -1, -1, 0))
               nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: X509_NAME_add_entry_by_txt failed for CN=%hs"), cn);
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: call to X509_NAME_dup() failed"));
      }
   }
   else
   {
      subject = requestSubject;
   }

   if (subject == nullptr)
   {
      X509_free(cert);
      return nullptr;
   }

   rc = X509_set_subject_name(cert, subject);
   if (subject != requestSubject)
      X509_NAME_free(subject);
   if (rc != 1)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: call to X509_set_subject_name() failed"));
      X509_free(cert);
      return nullptr;
   }

   X509_NAME *issuerName = const_cast<X509_NAME*>(X509_get_subject_name(s_internalCACertificate));
   if (issuerName == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: cannot get CA subject name"));
      X509_free(cert);
      return nullptr;
   }

   if (X509_set_issuer_name(cert, issuerName) != 1)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: call to X509_set_issuer_name() failed"));
      X509_free(cert);
      return nullptr;
   }

   EVP_PKEY *pubkey = X509_REQ_get_pubkey(request);
   if (pubkey == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: call to X509_REQ_get_pubkey() failed"));
      X509_free(cert);
      return nullptr;
   }

   bool verified = (X509_REQ_verify(request, pubkey) == 1);
#if OPENSSL_VERSION_NUMBER >= 0x30000000L
   if (!verified && acceptLegacyVersion)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: standard verification failed for legacy agent, retrying without PKCS#10 version check"));
      verified = VerifyCertificateRequestSignature(request, pubkey);
   }
#endif
   if (!verified)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: certificate request verification failed"));
      EVP_PKEY_free(pubkey);
      X509_free(cert);
      return nullptr;
   }

   rc = X509_set_pubkey(cert, pubkey);
   EVP_PKEY_free(pubkey);
   if (rc != 1)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: call to X509_set_pubkey() failed"));
      X509_free(cert);
      return nullptr;
   }

   if (X509_gmtime_adj(X509_getm_notBefore(cert), 0) == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: cannot set start time"));
      X509_free(cert);
      return nullptr;
   }

   if (X509_gmtime_adj(X509_getm_notAfter(cert), days * 86400) == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: cannot set end time"));
      X509_free(cert);
      return nullptr;
   }

   if (!AddAgentIdentityAttributes(cert, identityHostname, identityHardwareId))
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"IssueCertificate: cannot add identity attributes");
      X509_free(cert);
      return nullptr;
   }

   if (X509_sign(cert, s_internalCACertificateKey, EVP_sha256()) == 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: call to X509_sign() failed"));
      X509_free(cert);
      return nullptr;
   }

   char subjectName[1024];
   X509_NAME_oneline(X509_get_subject_name(cert), subjectName, 1024);
   nxlog_debug_tag(DEBUG_TAG, 4, _T("IssueCertificate: new certificate with subject \"%hs\" issued successfully"), subjectName);
   return cert;
}

/**
 * Get country name from server certificate
 */
bool GetServerCertificateCountry(TCHAR *buffer, size_t size)
{
   if (s_serverCertificate == nullptr)
      return false;
   return GetCertificateSubjectField(s_serverCertificate, NID_countryName, buffer, size);
}

/**
 * Get organization name from server certificate
 */
bool GetServerCertificateOrganization(TCHAR *buffer, size_t size)
{
   if (s_serverCertificate == nullptr)
      return false;
   return GetCertificateSubjectField(s_serverCertificate, NID_organizationName, buffer, size);
}

/**
 * Create X509 certificate structure from login message
 */
X509 *CertificateFromLoginMessage(const NXCPMessage& msg)
{
	X509 *cert = nullptr;
   size_t len;
   const BYTE *data = msg.getBinaryFieldPtr(VID_CERTIFICATE, &len);
	if ((data != nullptr) && (len > 0))
	{
      const BYTE *p = data;
		cert = d2i_X509(nullptr, &p, (long)len);
	}
	return cert;
}

/**
 * Get public key fingerprint as hex string - SHA-256 hash of DER encoded SubjectPublicKeyInfo structure. Same value
 * can be obtained with standard tools:
 *    openssl x509 -in cert.pem -pubkey -noout | openssl pkey -pubin -outform DER | sha256sum
 * Buffer must be at least SHA256_DIGEST_SIZE * 2 + 1 characters long.
 */
bool GetPublicKeyFingerprint(EVP_PKEY *key, wchar_t *buffer)
{
   int len = i2d_PUBKEY(key, nullptr);
   if (len <= 0)
      return false;

   BYTE *der = MemAllocArrayNoInit<BYTE>(len);
   BYTE *p = der;
   i2d_PUBKEY(key, &p);

   BYTE hash[SHA256_DIGEST_SIZE];
   CalculateSHA256Hash(der, len, hash);
   MemFree(der);

   BinToStr(hash, SHA256_DIGEST_SIZE, buffer);
   return true;
}

/**
 * Decode DER encoded public key. Accepts SubjectPublicKeyInfo structure or PKCS#1 RSA public key.
 */
static EVP_PKEY *DecodePublicKey(const BYTE *der, size_t size)
{
   const BYTE *p = der;
   EVP_PKEY *key = d2i_PUBKEY(nullptr, &p, static_cast<long>(size));
   if (key == nullptr)
   {
      p = der;
      key = d2i_PublicKey(EVP_PKEY_RSA, nullptr, &p, static_cast<long>(size));
   }
   return key;
}

/**
 * Decode PEM encoded public key or certificate. Line breaks and other whitespace within encoded block are ignored,
 * so block pasted into single line input field is accepted as well.
 */
static EVP_PKEY *DecodePEMPublicKey(const char *pem)
{
   const char *label = strstr(pem, "-----BEGIN ");
   if (label == nullptr)
      return nullptr;
   label += 11;

   const char *body = strstr(label, "-----");
   if (body == nullptr)
      return nullptr;
   size_t labelLen = body - label;
   body += 5;

   const char *end = strstr(body, "-----END ");
   if (end == nullptr)
      return nullptr;

   char *encoded = MemAllocStringA(end - body + 1);
   size_t encodedLen = 0;
   for(const char *s = body; s < end; s++)
      if (!isspace(static_cast<unsigned char>(*s)))
         encoded[encodedLen++] = *s;

   EVP_PKEY *key = nullptr;
   char *der;
   size_t derLen;
   if (base64_decode_alloc(encoded, encodedLen, &der, &derLen) && (der != nullptr))
   {
      const BYTE *p = reinterpret_cast<BYTE*>(der);
      if ((labelLen == 11) && !strncmp(label, "CERTIFICATE", 11))
      {
         X509 *cert = d2i_X509(nullptr, &p, static_cast<long>(derLen));
         if (cert != nullptr)
         {
            key = X509_get_pubkey(cert);
            X509_free(cert);
         }
      }
      else if (((labelLen == 10) && !strncmp(label, "PUBLIC KEY", 10)) || ((labelLen == 14) && !strncmp(label, "RSA PUBLIC KEY", 14)))
      {
         key = DecodePublicKey(p, derLen);
      }
      MemFree(der);
   }
   MemFree(encoded);
   return key;
}

/**
 * Convert public key mapping data to public key fingerprint. Accepted formats are public key fingerprint,
 * hex encoded DER public key, and PEM encoded public key or certificate. Buffer must be at least
 * SHA256_DIGEST_SIZE * 2 + 1 characters long.
 */
static bool PublicKeyMappingDataToFingerprint(const wchar_t *data, wchar_t *fingerprint)
{
   EVP_PKEY *key = nullptr;
   if (wcsstr(data, L"-----BEGIN ") != nullptr)
   {
      char *pem = UTF8StringFromWideString(data);
      key = DecodePEMPublicKey(pem);
      MemFree(pem);
   }
   else
   {
      // Hex string, bytes can be separated by whitespace or colons
      wchar_t *hex = MemAllocStringW(wcslen(data) + 1);
      size_t hexLen = 0;
      for(const wchar_t *s = data; *s != 0; s++)
      {
         if (((*s >= L'0') && (*s <= L'9')) || ((*s >= L'A') && (*s <= L'F')) || ((*s >= L'a') && (*s <= L'f')))
         {
            hex[hexLen++] = towupper(*s);
         }
         else if (!iswspace(*s) && (*s != L':'))
         {
            hexLen = 0;
            break;
         }
      }
      hex[hexLen] = 0;

      bool isFingerprint = (hexLen == SHA256_DIGEST_SIZE * 2);
      if (isFingerprint)
      {
         wcscpy(fingerprint, hex);
      }
      else if ((hexLen > 0) && (hexLen % 2 == 0))
      {
         size_t size = hexLen / 2;
         BYTE *der = MemAllocArrayNoInit<BYTE>(size);
         StrToBin(hex, der, size);
         key = DecodePublicKey(der, size);
         MemFree(der);
      }
      MemFree(hex);

      if (isFingerprint)
         return true;
   }

   if (key == nullptr)
      return false;

   bool success = GetPublicKeyFingerprint(key, fingerprint);
   EVP_PKEY_free(key);
   return success;
}

/**
 * Check public key
 */
static bool CheckPublicKey(EVP_PKEY *key, const wchar_t *mappingData)
{
   wchar_t fingerprint[SHA256_DIGEST_SIZE * 2 + 1];
   return GetPublicKeyFingerprint(key, fingerprint) && !wcsicmp(fingerprint, mappingData);
}

/**
 * Validate certificate mapping data and convert it to canonical form. Leading and trailing whitespace is removed
 * and empty data is converted to nullptr. Data for public key mapping is converted to public key fingerprint
 * (see GetPublicKeyFingerprint). On success, dynamically allocated canonical form (or nullptr) is returned via
 * normalizedData and caller is responsible for freeing it. Returns false if data is not valid for given method.
 */
bool NormalizeCertificateMappingData(CertificateMappingMethod method, const wchar_t *data, wchar_t **normalizedData)
{
   *normalizedData = nullptr;
   if (data == nullptr)
      return true;

   wchar_t *text = Trim(MemCopyStringW(data));
   if (*text == 0)
   {
      MemFree(text);
      return true;
   }

   if (method == MAP_CERTIFICATE_BY_PUBKEY)
   {
      wchar_t fingerprint[SHA256_DIGEST_SIZE * 2 + 1];
      bool success = PublicKeyMappingDataToFingerprint(text, fingerprint);
      MemFree(text);
      if (!success)
         return false;
      *normalizedData = MemCopyStringW(fingerprint);
      return true;
   }

   if (wcslen(text) > MAX_CERT_MAPPING_DATA_LENGTH)
   {
      MemFree(text);
      return false;
   }

   *normalizedData = text;
   return true;
}

/**
 * Check certificate's CN
 */
static bool CheckCommonName(X509 *cert, const TCHAR *cn)
{
   TCHAR certCn[256];
   if (!GetCertificateCN(cert, certCn, 256))
      return false;

   nxlog_debug_tag(DEBUG_TAG, 3, _T("Certificate CN=\"%s\", user CN=\"%s\""), certCn, cn);
   return _tcsicmp(certCn, cn) == 0;
}

/**
 * Check certificate's template ID
 */
static bool CheckTemplateId(X509 *cert, const TCHAR *userTemplateId)
{
   String certTemplateId = GetCertificateTemplateId(cert);
   if (certTemplateId.isEmpty())
      return false;
   nxlog_debug_tag(DEBUG_TAG, 3, _T("Certificate templateId=\"%s\", user templateId=\"%s\""), certTemplateId.cstr(), userTemplateId);
   return _tcscmp(certTemplateId, userTemplateId) == 0;
}

/**
 * Validate user's certificate
 */
bool ValidateUserCertificate(X509 *cert, const TCHAR *login, const BYTE *challenge, const BYTE *signature, size_t sigLen, CertificateMappingMethod mappingMethod, const TCHAR *mappingData)
{
   String certSubject = GetCertificateSubjectString(cert);

   nxlog_debug_tag(DEBUG_TAG, 3, _T("Validating certificate \"%s\" for user %s"), certSubject.cstr(), login);
	s_certificateStoreLock.lock();

	if (s_trustedCertificateStore == nullptr)
	{
	   nxlog_debug_tag(DEBUG_TAG, 3, _T("Cannot validate user certificate because certificate store is not initialized"));
		s_certificateStoreLock.unlock();
		return false;
	}

	// Validate signature
   bool isValid = false;
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
   EVP_PKEY *pKey = X509_get0_pubkey(cert);
#else
	EVP_PKEY *pKey = X509_get_pubkey(cert);
#endif
   if (pKey != nullptr)
   {
      // Login protocol defines challenge signature as RSA PKCS#1 v1.5 only
      if (EVP_PKEY_base_id(pKey) == EVP_PKEY_RSA)
      {
         BYTE hash[SHA1_DIGEST_SIZE];
         CalculateSHA1Hash(challenge, CLIENT_CHALLENGE_SIZE, hash);
#if OPENSSL_VERSION_NUMBER >= 0x30000000L
         EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new(pKey, nullptr);
         if (ctx != nullptr)
         {
            // EVP_PKEY_verify returns 1 only for valid signature, 0 for invalid, and negative value on error
            if ((EVP_PKEY_verify_init(ctx) == 1) &&
                (EVP_PKEY_CTX_set_rsa_padding(ctx, RSA_PKCS1_PADDING) == 1) &&
                (EVP_PKEY_CTX_set_signature_md(ctx, EVP_sha1()) == 1))
            {
               isValid = (EVP_PKEY_verify(ctx, signature, sigLen, hash, SHA1_DIGEST_SIZE) == 1);
            }
            else
            {
               wchar_t buffer[256];
               nxlog_debug_tag(DEBUG_TAG, 3, L"Cannot initialize signature verification for certificate \"%s\" for user %s (%s)",
                  certSubject.cstr(), login, _ERR_error_tstring(ERR_get_error(), buffer));
            }
            EVP_PKEY_CTX_free(ctx);
         }
#else
         RSA *rsa = EVP_PKEY_get1_RSA(pKey);
         isValid = (RSA_verify(NID_sha1, hash, SHA1_DIGEST_SIZE, const_cast<unsigned char*>(signature), static_cast<unsigned int>(sigLen), rsa) == 1);
         RSA_free(rsa);
#endif
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 3, L"Unsupported key type %d in certificate \"%s\" for user %s", EVP_PKEY_base_id(pKey), certSubject.cstr(), login);
      }
   }

	// Validate certificate
	if (isValid)
	{
		X509_STORE_CTX *pStore = X509_STORE_CTX_new();
		if (pStore != nullptr)
		{
			X509_STORE_CTX_init(pStore, s_trustedCertificateStore, cert, nullptr);
			isValid = (X509_verify_cert(pStore) != 0);
			X509_STORE_CTX_free(pStore);
			nxlog_debug_tag(DEBUG_TAG, 3, _T("Certificate \"%s\" for user %s - validation %s"), certSubject.cstr(), login, isValid ? _T("successful") : _T("failed"));
		}
		else
		{
			TCHAR szBuffer[256];
			nxlog_debug_tag(DEBUG_TAG, 3, _T("X509_STORE_CTX_new() failed: %s"), _ERR_error_tstring(ERR_get_error(), szBuffer));
			isValid = false;
		}
	}

	// Check user mapping
	if (isValid)
	{
		switch(mappingMethod)
		{
			case MAP_CERTIFICATE_BY_SUBJECT:
				isValid = (_tcsicmp(certSubject, CHECK_NULL_EX(mappingData)) == 0);
				break;
			case MAP_CERTIFICATE_BY_PUBKEY:
				isValid = CheckPublicKey(pKey, CHECK_NULL_EX(mappingData));
				break;
			case MAP_CERTIFICATE_BY_CN:
            isValid = CheckCommonName(cert, ((mappingData != nullptr) && (*mappingData != 0)) ? mappingData : login);
				break;
         case MAP_CERTIFICATE_BY_TEMPLATE_ID:
            isValid = CheckTemplateId(cert, CHECK_NULL_EX(mappingData));;
            break;
			default:
			   nxlog_debug_tag(DEBUG_TAG, 3, _T("Invalid certificate mapping method %d for user %s"), mappingMethod, login);
				isValid = false;
				break;
		}
	}

#if OPENSSL_VERSION_NUMBER < 0x10100000L
	if (pKey != nullptr)
	   EVP_PKEY_free(pKey);
#endif

	s_certificateStoreLock.unlock();
	return isValid;
}

/**
 * Reload certificates from database
 */
void ReloadCertificates()
{
   auto it = g_crlList.begin();
   while(it.hasNext())
   {
      const wchar_t *location = it.next();
      if (!wcsncmp(location, L"http://", 7) || !wcsncmp(location, L"https://", 8))
      {
         char *url = UTF8StringFromWideString(location);
         AddRemoteCRL(url, true);
         MemFree(url);
      }
      else
      {
         AddLocalCRL(location);
      }
   }

	s_certificateStoreLock.lock();

	if (s_trustedCertificateStore != nullptr)
		X509_STORE_free(s_trustedCertificateStore);

	s_trustedCertificateStore = CreateTrustedCertificatesStore(g_trustedCertificates, true);
	if (s_trustedCertificateStore != nullptr)
	{
	   // Add internal CA certificate as trusted
	   if (s_internalCACertificate != nullptr)
         X509_STORE_add_cert(s_trustedCertificateStore, s_internalCACertificate);
	}
	else
	{
	   wchar_t buffer[256];
		nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, L"Cannot initialize certificate store (%s)", ERR_error_string_W(ERR_get_error(), buffer));
	}

	s_certificateStoreLock.unlock();
}

/**
 * Certificate stuff initialization
 */
void InitCertificates()
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, _T("SELECT max(record_id) FROM certificate_action_log"));
   if (hResult != nullptr)
   {
      if (DBGetNumRows(hResult) > 0)
         s_logRecordId = DBGetFieldLong(hResult, 0, 0);
      DBFreeResult(hResult);
   }
   DBConnectionPoolReleaseConnection(hdb);

   ReloadCertificates();
}

/**
 * Re-read certificate action log record ID from the database. Called during
 * cluster activation: the value seeded at passive startup is stale by however
 * long this node was standing by.
 */
void ReseedCertificateActionLogRecordId()
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, _T("SELECT max(record_id) FROM certificate_action_log"));
   if (hResult != nullptr)
   {
      if (DBGetNumRows(hResult) > 0)
      {
         int32_t id = DBGetFieldLong(hResult, 0, 0);
         if (id > s_logRecordId)
            s_logRecordId = id;
      }
      DBFreeResult(hResult);
   }
   DBConnectionPoolReleaseConnection(hdb);
   s_logRecordId += static_cast<int32_t>(HAGetRecordIdGap());
}

/**
 * Load certificate
 */
static bool LoadCertificate(RSA_KEY *serverKey, const TCHAR *certificatePath, const TCHAR *certificateKeyPath, char *certificatePassword, X509 **certificate, EVP_PKEY **certificateKey, const TCHAR *certType)
{
   if (certificatePath[0] == 0)
   {
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG, _T("%s certificate not set"), certType);
      return false;
   }

   // Load server certificate and private key
   FILE *f = _tfopen(certificatePath, _T("r"));
   if (f == nullptr)
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Cannot load %s certificate from %s (%s)"), certType, certificatePath, _tcserror(errno));
      return false;
   }

   DecryptPasswordA("system", certificatePassword, certificatePassword, MAX_PASSWORD);
   *certificate = PEM_read_X509(f, nullptr, nullptr, certificatePassword);
   if (certificateKeyPath[0] != 0)
   {
      // Server key is in separate file
      fclose(f);
      f = _tfopen(certificateKeyPath, _T("r"));
      if (f == nullptr)
      {
         nxlog_write(NXLOG_ERROR, _T("Cannot load %s certificate key from %s (%s)"), certType, certificateKeyPath, _tcserror(errno));
         return false;
      }
   }
   *certificateKey = PEM_read_PrivateKey(f, nullptr, nullptr, certificatePassword);
   fclose(f);

   if ((*certificate == nullptr) || (*certificateKey == nullptr))
   {
      TCHAR buffer[1024];
      nxlog_write(NXLOG_ERROR, _T("Cannot load %s certificate from %s (%s)"), certType, certificatePath, _ERR_error_tstring(ERR_get_error(), buffer));
      return false;
   }
   nxlog_debug_tag(DEBUG_TAG, 3, _T("%s certificate: %s"), certType, static_cast<const TCHAR*>(GetCertificateSubjectString(*certificate)));

   if (serverKey != nullptr)
   {
#if OPENSSL_VERSION_NUMBER >= 0x30000000
      EVP_PKEY *publicKey = X509_get0_pubkey(*certificate);
      if (publicKey != nullptr)
      {
         // Combine into one key
         uint32_t keyLen = i2d_PublicKey(publicKey, nullptr);
         keyLen += i2d_PrivateKey(*certificateKey, nullptr);
         BYTE *keyBuffer = MemAllocArrayNoInit<BYTE>(keyLen);

         BYTE *p = keyBuffer;
         i2d_PublicKey(publicKey, &p);
         i2d_PrivateKey(*certificateKey, &p);

         *serverKey = RSAKeyFromData(keyBuffer, keyLen, true);
         MemFree(keyBuffer);
      }
#else
      RSA *privKey = EVP_PKEY_get1_RSA(*certificateKey);
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
      EVP_PKEY *certPubKey = X509_get0_pubkey(*certificate);
#else
      EVP_PKEY *certPubKey = X509_get_pubkey(*certificate);
#endif
      RSA *pubKey = EVP_PKEY_get1_RSA(certPubKey);
      if ((privKey != nullptr) && (pubKey != nullptr))
      {
         // Combine into one key
         int keyLen = i2d_RSAPublicKey(pubKey, nullptr);
         keyLen += i2d_RSAPrivateKey(privKey, nullptr);
         BYTE *keyBuffer = MemAllocArray<BYTE>(keyLen);

         BYTE *pos = keyBuffer;
         i2d_RSAPublicKey(pubKey, &pos);
         i2d_RSAPrivateKey(privKey, &pos);

         *serverKey = RSAKeyFromData(keyBuffer, keyLen, true);
         MemFree(keyBuffer);
      }
      RSA_free(privKey);
      RSA_free(pubKey);
#if OPENSSL_VERSION_NUMBER < 0x10100000L
      if (certPubKey != nullptr)
         EVP_PKEY_free(certPubKey);
#endif
#endif
   }

   return true;
}

/**
 * Load server certificate
 */
bool LoadServerCertificate(RSA_KEY *serverKey)
{
   return LoadCertificate(serverKey, g_serverCertificatePath, g_serverCertificateKeyPath, g_serverCertificatePassword, &s_serverCertificate, &s_serverCertificateKey, _T("Server"));
}

/**
 * Load CA certificate
 */
bool LoadInternalCACertificate()
{
   return LoadCertificate(nullptr, g_internalCACertificatePath, g_internalCACertificateKeyPath, g_internalCACertificatePassword, &s_internalCACertificate, &s_internalCACertificateKey, _T("Internal CA"));
}

/**
 * Cleanup server certificates
 */
void CleanupServerCertificates()
{
   if (s_serverCertificate != nullptr)
      X509_free(s_serverCertificate);
   if (s_serverCertificateKey != nullptr)
      EVP_PKEY_free(s_serverCertificateKey);
   if (s_internalCACertificate != nullptr)
      X509_free(s_internalCACertificate);
   if (s_internalCACertificateKey != nullptr)
      EVP_PKEY_free(s_internalCACertificateKey);
}

#if HAVE_X509_STORE_SET_VERIFY_CB

/**
 * Certificate verification callback
 */
static int CertVerifyCallback(int success, X509_STORE_CTX *ctx)
{
   if (!success)
   {
      X509 *cert = X509_STORE_CTX_get_current_cert(ctx);
      int error = X509_STORE_CTX_get_error(ctx);
      int depth = X509_STORE_CTX_get_error_depth(ctx);
      char subjectName[1024];
      X509_NAME_oneline(X509_get_subject_name(cert), subjectName, 1024);
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Certificate \"%hs\" verification error %d (%hs) at depth %d"),
             subjectName, error, X509_verify_cert_error_string(error), depth);
   }
   return success;
}

#endif /* HAVE_X509_STORE_SET_VERIFY_CB */

/**
 * Setup server-side TLS context
 */
bool SetupServerTlsContext(SSL_CTX *context)
{
   if ((s_serverCertificate == nullptr) || (s_serverCertificateKey == nullptr))
   {
      nxlog_debug_tag(DEBUG_TAG, 3, _T("SetupServerTlsContext: server certificate not loaded"));
      return false;
   }

   X509_STORE *store = CreateTrustedCertificatesStore(g_trustedCertificates, true);
   if (store == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 3, _T("SetupServerTlsContext: cannot create certificate store"));
      return false;
   }
#if HAVE_X509_STORE_SET_VERIFY_CB
   X509_STORE_set_verify_cb(store, CertVerifyCallback);
#endif
   if (s_internalCACertificate != nullptr)
      X509_STORE_add_cert(store, s_internalCACertificate);

   SSL_CTX_set_cert_store(context, store);
   SSL_CTX_use_certificate(context, s_serverCertificate);
   SSL_CTX_use_PrivateKey(context, s_serverCertificateKey);
   SSL_CTX_set_verify(context, SSL_VERIFY_PEER | SSL_VERIFY_CLIENT_ONCE, nullptr);
   return true;
}

/**
 * Setup TLS context for outbound agent tunnel. Presents server certificate for optional validation
 * by agent; agent certificate is verified by fingerprint pinning, not against trusted roots.
 */
bool SetupAgentTunnelTlsContext(SSL_CTX *context)
{
   if ((s_serverCertificate == nullptr) || (s_serverCertificateKey == nullptr))
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("SetupAgentTunnelTlsContext: server certificate not loaded, connecting without client certificate"));
      return true;
   }

   if ((SSL_CTX_use_certificate(context, s_serverCertificate) != 1) || (SSL_CTX_use_PrivateKey(context, s_serverCertificateKey) != 1))
   {
      nxlog_debug_tag(DEBUG_TAG, 3, _T("SetupAgentTunnelTlsContext: cannot set server certificate"));
      return false;
   }
   return true;
}

/**
 * Scheduled task for CRL reloading
 */
void ReloadCRLs(const shared_ptr<ScheduledTaskParameters>& parameters)
{
   nxlog_debug_tag(DEBUG_TAG, 2, _T("Reloading all registered CRLs"));
   ReloadAllCRLs();
}

/**
 * Log certificate action
 */
void LogCertificateAction(CertificateOperation operation, uint32_t userId, uint32_t nodeId, const uuid& nodeGuid, CertificateType type, X509 *cert)
{
   ASN1_INTEGER *serial = X509_get_serialNumber(cert);
   LogCertificateAction(operation, userId, nodeId, nodeGuid, type, GetCertificateSubjectString(cert), ASN1_INTEGER_get(serial));
}

/**
 * Get expiration date for server certificate
 */
String GetServerCertificateExpirationDate()
{
   if (s_serverCertificate == nullptr)
      return String();

   time_t e = GetCertificateExpirationTime(s_serverCertificate);
   TCHAR buffer[64];
   _tcsftime(buffer, 64, _T("%Y-%m-%d"), localtime(&e));
   return String(buffer);
}

/**
 * Get number of days until server certificate expiration
 */
int GetServerCertificateDaysUntilExpiration()
{
   if (s_serverCertificate == nullptr)
      return -1;

   time_t e = GetCertificateExpirationTime(s_serverCertificate);
   time_t now = time(nullptr);
   return static_cast<int>((e - now) / 86400);
}

/**
 * Get server certificate expiration time
 */
time_t GetServerCertificateExpirationTime()
{
   if (s_serverCertificate == nullptr)
      return 0;

   return GetCertificateExpirationTime(s_serverCertificate);
}

/**
 * Check if server certificate is loaded
 */
bool IsServerCertificateLoaded()
{
   return (s_serverCertificate != nullptr) && (s_serverCertificateKey != nullptr);
}

/**
 * Generate self-signed certificate with a new RSA key
 */
static bool GenerateSelfSignedCertificate(X509 **cert, EVP_PKEY **key, bool isCA)
{
   nxlog_debug_tag(DEBUG_TAG, 3, _T("GenerateSelfSignedCertificate: generating %s certificate"), isCA ? _T("CA") : _T("server"));

#if OPENSSL_VERSION_NUMBER >= 0x30000000L
   EVP_PKEY *pkey = EVP_RSA_gen(NETXMS_RSA_KEYLEN);
#else
   RSA_KEY rsaKey = RSAGenerateKey(NETXMS_RSA_KEYLEN);
   EVP_PKEY *pkey = (rsaKey != nullptr) ? EVP_PKEY_from_RSA_KEY(rsaKey) : nullptr;
#endif
   if (pkey == nullptr)
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("GenerateSelfSignedCertificate: failed to generate RSA key"));
      return false;
   }

   X509 *x509 = X509_new();
   if (x509 == nullptr)
   {
      EVP_PKEY_free(pkey);
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("GenerateSelfSignedCertificate: call to X509_new() failed"));
      return false;
   }

   X509_set_version(x509, 2);

#if OPENSSL_VERSION_NUMBER >= 0x10100000L
   ASN1_INTEGER *serial = ASN1_INTEGER_new();
#else
   ASN1_INTEGER *serial = M_ASN1_INTEGER_new();
#endif
   ASN1_INTEGER_set(serial, 1);
   X509_set_serialNumber(x509, serial);
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
   ASN1_INTEGER_free(serial);
#else
   M_ASN1_INTEGER_free(serial);
#endif

   X509_NAME *name = X509_NAME_new();
   TCHAR hostname[256];
   GetLocalHostName(hostname, 256, false);
#ifdef UNICODE
   char hostnameA[256];
   wchar_to_utf8(hostname, -1, hostnameA, 256);
#else
   const char *hostnameA = hostname;
#endif
   X509_NAME_add_entry_by_txt(name, "O", MBSTRING_UTF8, (const BYTE *)"NetXMS", -1, -1, 0);
   if (isCA)
      X509_NAME_add_entry_by_txt(name, "OU", MBSTRING_UTF8, (const BYTE *)"Auto-generated CA", -1, -1, 0);
   X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_UTF8, (const BYTE *)hostnameA, -1, -1, 0);
   X509_set_subject_name(x509, name);
   X509_set_issuer_name(x509, name);
   X509_NAME_free(name);

   X509_set_pubkey(x509, pkey);
   X509_gmtime_adj(X509_getm_notBefore(x509), 0);
   X509_gmtime_adj(X509_getm_notAfter(x509), 3650L * 86400L);

   if (isCA)
   {
      X509V3_CTX ctx;
      X509V3_set_ctx_nodb(&ctx);
      X509V3_set_ctx(&ctx, x509, x509, nullptr, nullptr, 0);
      X509_EXTENSION *ext = X509V3_EXT_conf_nid(nullptr, &ctx, NID_basic_constraints, const_cast<char*>("critical,CA:TRUE"));
      if (ext != nullptr)
      {
         X509_add_ext(x509, ext, -1);
         X509_EXTENSION_free(ext);
      }
   }

   if (X509_sign(x509, pkey, EVP_sha256()) == 0)
   {
      TCHAR buffer[1024];
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("GenerateSelfSignedCertificate: X509_sign() failed (%s)"), _ERR_error_tstring(ERR_get_error(), buffer));
      X509_free(x509);
      EVP_PKEY_free(pkey);
      return false;
   }

   *cert = x509;
   *key = pkey;

   char subjectName[1024];
   X509_NAME_oneline(X509_get_subject_name(x509), subjectName, 1024);
   nxlog_debug_tag(DEBUG_TAG, 3, _T("GenerateSelfSignedCertificate: generated %s certificate with subject \"%hs\""), isCA ? _T("CA") : _T("server"), subjectName);
   return true;
}

/**
 * Save certificate and key to PEM files
 */
static bool SaveCertificateAndKey(X509 *cert, EVP_PKEY *key, const TCHAR *certSuffix, const TCHAR *keySuffix)
{
   TCHAR certPath[MAX_PATH], keyPath[MAX_PATH];
   _tcscpy(certPath, g_netxmsdDataDir);
   _tcscat(certPath, certSuffix);
   _tcscpy(keyPath, g_netxmsdDataDir);
   _tcscat(keyPath, keySuffix);

   int fd = _topen(certPath, O_CREAT | O_TRUNC | O_WRONLY, S_IRUSR | S_IWUSR);
   if (fd == -1)
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Cannot write certificate to %s (%s)"), certPath, _tcserror(errno));
      return false;
   }
   FILE *f = fdopen(fd, "w");
   if (f == nullptr)
   {
      _close(fd);
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Cannot write certificate to %s (%s)"), certPath, _tcserror(errno));
      return false;
   }
   bool success = (PEM_write_X509(f, cert) == 1);
   fclose(f);
   if (!success)
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Failed to write certificate to %s"), certPath);
      return false;
   }

   fd = _topen(keyPath, O_CREAT | O_TRUNC | O_WRONLY, S_IRUSR | S_IWUSR);
   if (fd == -1)
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Cannot write private key to %s (%s)"), keyPath, _tcserror(errno));
      return false;
   }
   f = fdopen(fd, "w");
   if (f == nullptr)
   {
      _close(fd);
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Cannot write private key to %s (%s)"), keyPath, _tcserror(errno));
      return false;
   }
   success = (PEM_write_PrivateKey(f, key, nullptr, nullptr, 0, nullptr, nullptr) == 1);
   fclose(f);
   if (!success)
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Failed to write private key to %s"), keyPath);
      return false;
   }

   nxlog_debug_tag(DEBUG_TAG, 3, _T("Certificate and key saved to %s and %s"), certPath, keyPath);
   return true;
}

/**
 * Load auto-generated certificate from PEM files, returns false if files don't exist or cert is near expiry
 */
static bool LoadAutoGeneratedCertificate(const TCHAR *certSuffix, const TCHAR *keySuffix, X509 **cert, EVP_PKEY **key)
{
   TCHAR certPath[MAX_PATH], keyPath[MAX_PATH];
   _tcscpy(certPath, g_netxmsdDataDir);
   _tcscat(certPath, certSuffix);
   _tcscpy(keyPath, g_netxmsdDataDir);
   _tcscat(keyPath, keySuffix);

   if (_taccess(certPath, R_OK) != 0 || _taccess(keyPath, R_OK) != 0)
      return false;

   FILE *f = _tfopen(certPath, _T("r"));
   if (f == nullptr)
      return false;
   *cert = PEM_read_X509(f, nullptr, nullptr, nullptr);
   fclose(f);
   if (*cert == nullptr)
      return false;

   f = _tfopen(keyPath, _T("r"));
   if (f == nullptr)
   {
      X509_free(*cert);
      *cert = nullptr;
      return false;
   }
   *key = PEM_read_PrivateKey(f, nullptr, nullptr, nullptr);
   fclose(f);
   if (*key == nullptr)
   {
      X509_free(*cert);
      *cert = nullptr;
      return false;
   }

   // Check if certificate is near expiry (within 30 days)
   time_t expiry = GetCertificateExpirationTime(*cert);
   time_t now = time(nullptr);
   if ((expiry - now) < 30 * 86400)
   {
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG, _T("Auto-generated certificate %s expires within 30 days, will regenerate"), certPath);
      X509_free(*cert);
      EVP_PKEY_free(*key);
      *cert = nullptr;
      *key = nullptr;
      return false;
   }

   nxlog_debug_tag(DEBUG_TAG, 3, _T("Loaded auto-generated certificate from %s"), certPath);
   return true;
}

/**
 * Generate or load auto-signed certificates for agent tunnels when no certificates are configured
 */
bool GenerateAutoSignedCertificates(RSA_KEY *serverKey)
{
   // Load or generate internal CA certificate
   if (!LoadAutoGeneratedCertificate(DFILE_AUTO_CA_CERT, DFILE_AUTO_CA_KEY, &s_internalCACertificate, &s_internalCACertificateKey))
   {
      if (!GenerateSelfSignedCertificate(&s_internalCACertificate, &s_internalCACertificateKey, true))
         return false;
      if (!SaveCertificateAndKey(s_internalCACertificate, s_internalCACertificateKey, DFILE_AUTO_CA_CERT, DFILE_AUTO_CA_KEY))
      {
         X509_free(s_internalCACertificate);
         EVP_PKEY_free(s_internalCACertificateKey);
         s_internalCACertificate = nullptr;
         s_internalCACertificateKey = nullptr;
         return false;
      }
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG, _T("Auto-generated internal CA certificate"));
   }

   // Load or generate server certificate
   if (!LoadAutoGeneratedCertificate(DFILE_AUTO_SERVER_CERT, DFILE_AUTO_SERVER_KEY, &s_serverCertificate, &s_serverCertificateKey))
   {
      if (!GenerateSelfSignedCertificate(&s_serverCertificate, &s_serverCertificateKey, false))
      {
         X509_free(s_internalCACertificate);
         EVP_PKEY_free(s_internalCACertificateKey);
         s_internalCACertificate = nullptr;
         s_internalCACertificateKey = nullptr;
         return false;
      }
      if (!SaveCertificateAndKey(s_serverCertificate, s_serverCertificateKey, DFILE_AUTO_SERVER_CERT, DFILE_AUTO_SERVER_KEY))
      {
         X509_free(s_serverCertificate);
         EVP_PKEY_free(s_serverCertificateKey);
         s_serverCertificate = nullptr;
         s_serverCertificateKey = nullptr;
         X509_free(s_internalCACertificate);
         EVP_PKEY_free(s_internalCACertificateKey);
         s_internalCACertificate = nullptr;
         s_internalCACertificateKey = nullptr;
         return false;
      }
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG, _T("Auto-generated server certificate"));
   }

   // Extract RSA_KEY from server certificate for NXCP encryption
   if (serverKey != nullptr)
   {
#if OPENSSL_VERSION_NUMBER >= 0x30000000L
      EVP_PKEY *publicKey = X509_get0_pubkey(s_serverCertificate);
      if (publicKey != nullptr)
      {
         uint32_t keyLen = i2d_PublicKey(publicKey, nullptr);
         keyLen += i2d_PrivateKey(s_serverCertificateKey, nullptr);
         BYTE *keyBuffer = MemAllocArrayNoInit<BYTE>(keyLen);
         BYTE *p = keyBuffer;
         i2d_PublicKey(publicKey, &p);
         i2d_PrivateKey(s_serverCertificateKey, &p);
         *serverKey = RSAKeyFromData(keyBuffer, keyLen, true);
         MemFree(keyBuffer);
      }
#else
      RSA *privKey = EVP_PKEY_get1_RSA(s_serverCertificateKey);
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
      EVP_PKEY *certPubKey = X509_get0_pubkey(s_serverCertificate);
#else
      EVP_PKEY *certPubKey = X509_get_pubkey(s_serverCertificate);
#endif
      RSA *pubKey = EVP_PKEY_get1_RSA(certPubKey);
      if ((privKey != nullptr) && (pubKey != nullptr))
      {
         int keyLen = i2d_RSAPublicKey(pubKey, nullptr);
         keyLen += i2d_RSAPrivateKey(privKey, nullptr);
         BYTE *keyBuffer = MemAllocArray<BYTE>(keyLen);
         BYTE *pos = keyBuffer;
         i2d_RSAPublicKey(pubKey, &pos);
         i2d_RSAPrivateKey(privKey, &pos);
         *serverKey = RSAKeyFromData(keyBuffer, keyLen, true);
         MemFree(keyBuffer);
      }
      RSA_free(privKey);
      RSA_free(pubKey);
#if OPENSSL_VERSION_NUMBER < 0x10100000L
      if (certPubKey != nullptr)
         EVP_PKEY_free(certPubKey);
#endif
#endif
   }

   return true;
}

/**
 * Log certificate action
 */
void LogCertificateAction(CertificateOperation operation, uint32_t userId, uint32_t nodeId, const uuid& nodeGuid, CertificateType type, const TCHAR *subject, int32_t serial)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb,
      (g_dbSyntax == DB_SYNTAX_TSDB) ?
         _T("INSERT INTO certificate_action_log (record_id,operation_timestamp,operation,user_id,node_id,node_guid,cert_type,subject,serial) VALUES (?,to_timestamp(?),?,?,?,?,?,?,?)") :
         _T("INSERT INTO certificate_action_log (record_id,operation_timestamp,operation,user_id,node_id,node_guid,cert_type,subject,serial) VALUES (?,?,?,?,?,?,?,?,?)"));
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, static_cast<int32_t>(InterlockedIncrement(&s_logRecordId)));
      DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(time(nullptr)));
      DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, static_cast<int32_t>(operation));
      DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, userId);
      DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, nodeId);
      DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, nodeGuid);
      DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, static_cast<int32_t>(type));
      DBBind(hStmt, 8, DB_SQLTYPE_VARCHAR, subject, DB_BIND_STATIC);
      DBBind(hStmt, 9, DB_SQLTYPE_INTEGER, serial);
      DBExecute(hStmt);
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
}
