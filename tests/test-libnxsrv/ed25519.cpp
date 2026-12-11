#include <nms_common.h>
#include <nms_util.h>
#include <nxsrvapi.h>
#include <testtools.h>

/**
 * Test vector from RFC 8032, section 7.1
 */
struct Ed25519Vector
{
   const char *privateKey;
   const char *publicKey;
   const char *message;
   const char *signature;
};

static Ed25519Vector s_vectors[] =
{
   {
      "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
      "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
      "",
      "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"
   },
   {
      "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
      "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c",
      "72",
      "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"
   },
   {
      "c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
      "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025",
      "af82",
      "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a"
   }
};

/**
 * Test Ed25519 signatures
 */
void TestEd25519()
{
   StartTest(_T("Ed25519 - RFC 8032 test vectors"));
   for(size_t i = 0; i < sizeof(s_vectors) / sizeof(Ed25519Vector); i++)
   {
      BYTE privateKey[ED25519_KEY_SIZE], publicKey[ED25519_KEY_SIZE], message[16], expected[ED25519_SIGNATURE_SIZE], signature[ED25519_SIGNATURE_SIZE];
      AssertEquals(StrToBinA(s_vectors[i].privateKey, privateKey, sizeof(privateKey)), static_cast<size_t>(ED25519_KEY_SIZE));
      AssertEquals(StrToBinA(s_vectors[i].publicKey, publicKey, sizeof(publicKey)), static_cast<size_t>(ED25519_KEY_SIZE));
      size_t messageSize = StrToBinA(s_vectors[i].message, message, sizeof(message));
      AssertEquals(StrToBinA(s_vectors[i].signature, expected, sizeof(expected)), static_cast<size_t>(ED25519_SIGNATURE_SIZE));

      AssertTrue(Ed25519Sign(privateKey, message, messageSize, signature));
      AssertTrue(memcmp(signature, expected, ED25519_SIGNATURE_SIZE) == 0);
      AssertTrue(Ed25519Verify(publicKey, message, messageSize, expected));
   }
   EndTest();

   StartTest(_T("Ed25519 - generate, sign and verify"));
   BYTE privateKey[ED25519_KEY_SIZE], publicKey[ED25519_KEY_SIZE], otherPrivateKey[ED25519_KEY_SIZE], otherPublicKey[ED25519_KEY_SIZE];
   AssertTrue(Ed25519GenerateKey(privateKey, publicKey));
   AssertTrue(Ed25519GenerateKey(otherPrivateKey, otherPublicKey));
   AssertTrue(memcmp(privateKey, otherPrivateKey, ED25519_KEY_SIZE) != 0);

   char message[] = "{\"format\":\"netxms-assessment-bundle\",\"format_version\":1}";
   size_t messageSize = strlen(message);
   BYTE signature[ED25519_SIGNATURE_SIZE];
   AssertTrue(Ed25519Sign(privateKey, message, messageSize, signature));
   AssertTrue(Ed25519Verify(publicKey, message, messageSize, signature));

   AssertFalse(Ed25519Verify(otherPublicKey, message, messageSize, signature));
   AssertFalse(Ed25519Verify(publicKey, message, messageSize - 1, signature));
   message[2] = 'F';
   AssertFalse(Ed25519Verify(publicKey, message, messageSize, signature));
   message[2] = 'f';
   signature[10] ^= 0x01;
   AssertFalse(Ed25519Verify(publicKey, message, messageSize, signature));
   signature[10] ^= 0x01;
   AssertTrue(Ed25519Verify(publicKey, message, messageSize, signature));
   EndTest();
}
