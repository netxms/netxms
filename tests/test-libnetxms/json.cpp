#include <nms_common.h>
#include <nms_util.h>
#include <testtools.h>

/**
 * Apply merge patch to given document and compare result with expected document
 */
static bool CheckMergePatch(const char *document, const char *patch, const char *expected)
{
   json_t *object = json_loads(document, 0, nullptr);
   json_t *changes = json_loads(patch, 0, nullptr);
   json_t *changesCopy = json_deep_copy(changes);
   json_t *result = json_loads(expected, 0, nullptr);

   json_object_merge_patch(object, changes);
   bool success = (json_equal(object, result) != 0) && (json_equal(changes, changesCopy) != 0);

   json_decref(object);
   json_decref(changes);
   json_decref(changesCopy);
   json_decref(result);
   return success;
}

/**
 * Test JSON merge patch
 */
void TestJsonMergePatch()
{
   StartTest(_T("JSON merge patch"));

   AssertTrue(CheckMergePatch("{\"a\":1,\"b\":\"x\"}", "{}", "{\"a\":1,\"b\":\"x\"}"));
   AssertTrue(CheckMergePatch("{\"a\":1,\"b\":\"x\"}", "{\"a\":2}", "{\"a\":2,\"b\":\"x\"}"));
   AssertTrue(CheckMergePatch("{\"a\":1}", "{\"b\":false}", "{\"a\":1,\"b\":false}"));
   AssertTrue(CheckMergePatch("{\"a\":1,\"b\":2}", "{\"a\":null,\"c\":null}", "{\"b\":2}"));
   AssertTrue(CheckMergePatch("{\"a\":[1,2,3]}", "{\"a\":[4]}", "{\"a\":[4]}"));
   AssertTrue(CheckMergePatch("{\"a\":{\"b\":1,\"c\":2}}", "{\"a\":{\"b\":null,\"d\":3}}", "{\"a\":{\"c\":2,\"d\":3}}"));
   AssertTrue(CheckMergePatch("{\"a\":1}", "{\"a\":{\"b\":{\"c\":null,\"d\":1}}}", "{\"a\":{\"b\":{\"d\":1}}}"));

   // Resulting document should not share elements with the patch
   json_t *object = json_object();
   json_t *patch = json_loads("{\"a\":[1]}", 0, nullptr);
   json_object_merge_patch(object, patch);
   AssertTrue(json_object_get(object, "a") != json_object_get(patch, "a"));
   json_decref(patch);
   AssertEquals(static_cast<int32_t>(json_integer_value(json_array_get(json_object_get(object, "a"), 0))), 1);
   json_decref(object);

   EndTest();
}
