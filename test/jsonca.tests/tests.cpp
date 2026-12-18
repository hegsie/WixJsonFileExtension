// Self-contained unit tests for the JSON custom-action transform logic.
//
// These compile the production transform sources (see jsonca.tests.vcxproj) and call the real
// file-based functions against temp files, then assert on the resulting JSON. No external test
// framework is used. Results are written as JUnit XML (path from argv[1], default "cpp-tests.xml")
// so CI can publish them as a PR check; the process exit code is the number of failed tests.

#include "JsonFile.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <atomic>
#include <chrono>
#include <iterator>
#include <thread>

struct TestResult
{
    std::string name;
    bool failed = false;
    std::string message;
};

static std::vector<TestResult> g_results;
static size_t g_currentIndex = 0;
static int g_pass = 0;
static int g_fail = 0;

static void RecordFailure(const char* file, int line, const std::string& expr)
{
    ++g_fail;
    std::printf("FAIL %s:%d: %s\n", file, line, expr.c_str());
    if (g_currentIndex < g_results.size())
    {
        g_results[g_currentIndex].failed = true;
        g_results[g_currentIndex].message += expr + " (" + file + ":" + std::to_string(line) + ")\n";
    }
}

#define CHECK(cond)                                                                            \
    do {                                                                                       \
        if (cond) { ++g_pass; }                                                                \
        else { RecordFailure(__FILE__, __LINE__, #cond); }                                     \
    } while (0)

#define CHECK_HR(expr)                                                                         \
    do {                                                                                       \
        HRESULT _hr = (expr);                                                                  \
        if (SUCCEEDED(_hr)) { ++g_pass; }                                                      \
        else {                                                                                 \
            char _buf[300];                                                                    \
            std::snprintf(_buf, sizeof(_buf), "%s -> HRESULT 0x%08X", #expr, (unsigned)_hr);   \
            RecordFailure(__FILE__, __LINE__, _buf);                                           \
        }                                                                                      \
    } while (0)

static std::atomic<int> g_counter{ 0 };

static std::wstring WriteTempJson(const std::string& content)
{
    long long ticks = static_cast<long long>(std::chrono::steady_clock::now().time_since_epoch().count());
    std::wstring name = L"jsonca_test_" + std::to_wstring(ticks) +
                        L"_" + std::to_wstring(g_counter.fetch_add(1)) + L".json";
    fs::path p = fs::temp_directory_path() / name;
    std::ofstream os(p, std::ios::binary | std::ios::trunc);
    os << content;
    os.close();
    return p.wstring();
}

static json ReadJson(const std::wstring& path)
{
    std::ifstream is{ fs::path(path) };
    return json::parse(is);
}

static void RemoveFile(const std::wstring& path)
{
    std::error_code ec;
    fs::remove(fs::path(path), ec);
}

static std::string ReadText(const std::wstring& path);

static int FlagFor(int bitPosition) { return 1 << bitPosition; }

static void Test_SetValue_UpdatesExisting()
{
    auto path = WriteTempJson(R"({"config":{"value":"old"}})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.config.value", L"new", FlagFor(FLAG_SETVALUE), -1, L""));
    auto j = ReadJson(path);
    CHECK(j["config"]["value"].as<std::string>() == "new");
    RemoveFile(path);
}

static void Test_CreatePointer_CreatesNestedPath()
{
    auto path = WriteTempJson(R"({})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"/a/b/c", L"v", FlagFor(FLAG_CREATEVALUE), -1, L""));
    auto j = ReadJson(path);
    CHECK(j.contains("a") && j["a"].contains("b") && j["a"]["b"]["c"].as<std::string>() == "v");
    RemoveFile(path);
}

static void Test_DeleteValue_RemovesKey()
{
    auto path = WriteTempJson(R"({"a":1,"b":2})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.a", L"", FlagFor(FLAG_DELETEVALUE), -1, L""));
    auto j = ReadJson(path);
    CHECK(!j.contains("a"));
    CHECK(j.contains("b"));
    RemoveFile(path);
}

static void Test_AppendArray_AddsElement()
{
    auto path = WriteTempJson(R"({"items":[1,2]})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.items", L"3", FlagFor(FLAG_APPENDARRAY), -1, L""));
    auto j = ReadJson(path);
    CHECK(j["items"].size() == 3);
    RemoveFile(path);
}

static void Test_InsertArray_AtIndex()
{
    auto path = WriteTempJson(R"({"items":[1,3]})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.items", L"2", FlagFor(FLAG_INSERTARRAY), 1, L""));
    auto j = ReadJson(path);
    CHECK(j["items"].size() == 3);
    CHECK(j["items"][1].as<int>() == 2);
    RemoveFile(path);
}

static void Test_OnlyIfExists_SkipsMissingPath()
{
    auto path = WriteTempJson(R"({"config":{"value":"old"}})");
    int flags = FlagFor(FLAG_SETVALUE) | FlagFor(FLAG_ONLYIFEXISTS);
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.config.missing", L"x", flags, -1, L""));
    auto j = ReadJson(path);
    CHECK(!j["config"].contains("missing"));
    RemoveFile(path);
}

static void Test_OnlyIfExists_AppliesWhenPresent()
{
    auto path = WriteTempJson(R"({"config":{"value":"old"}})");
    int flags = FlagFor(FLAG_SETVALUE) | FlagFor(FLAG_ONLYIFEXISTS);
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.config.value", L"new", flags, -1, L""));
    auto j = ReadJson(path);
    CHECK(j["config"]["value"].as<std::string>() == "new");
    RemoveFile(path);
}

static void Test_SetValue_PreservesStringType()
{
    // Replacing an existing string with something that parses as JSON must stay a string.
    auto path = WriteTempJson(R"({"version":"1.0"})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.version", L"2.5", FlagFor(FLAG_SETVALUE), -1, L""));
    auto j = ReadJson(path);
    CHECK(j["version"].is_string());
    CHECK(j["version"].as<std::string>() == "2.5");
    RemoveFile(path);
}

static void Test_SetValue_EscapesBackslashesInPaths()
{
    // Windows paths are the common case: the authored value is the literal path, and the file
    // must hold it as an escaped JSON string ("C:\\Program Files\\...") that reads back unchanged.
    auto path = WriteTempJson(R"({"ConfigFilePath":"old"})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.ConfigFilePath",
                            L"C:\\Program Files\\MyApp\\Configuration\\ActualConfig.json",
                            FlagFor(FLAG_SETVALUE), -1, L""));
    auto j = ReadJson(path);
    CHECK(j["ConfigFilePath"].is_string());
    CHECK(j["ConfigFilePath"].as<std::string>() == R"(C:\Program Files\MyApp\Configuration\ActualConfig.json)");
    CHECK(ReadText(path).find(R"(C:\\Program Files\\MyApp\\Configuration\\ActualConfig.json)") != std::string::npos);
    RemoveFile(path);
}

static void Test_CreatePointer_BackslashSequencesStayLiteral()
{
    // On a new key the value is type-detected; a path whose segments look like JSON escapes
    // (\n, \t) must still be written as that literal text, not as a newline or tab.
    auto path = WriteTempJson(R"({})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"/Logging/Path", L"C:\\new\\temp\\logs",
                            FlagFor(FLAG_CREATEVALUE), -1, L""));
    auto j = ReadJson(path);
    CHECK(j["Logging"]["Path"].is_string());
    CHECK(j["Logging"]["Path"].as<std::string>() == R"(C:\new\temp\logs)");
    CHECK(ReadText(path).find(R"(C:\\new\\temp\\logs)") != std::string::npos);
    RemoveFile(path);
}

static void Test_SetValue_WritesTypedValueForNonStrings()
{
    // Replacing a number/boolean takes the parsed (typed) form of the authored value.
    auto path = WriteTempJson(R"({"port":8080,"enabled":false})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.port", L"9090", FlagFor(FLAG_SETVALUE), -1, L""));
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.enabled", L"true", FlagFor(FLAG_SETVALUE), -1, L""));
    auto j = ReadJson(path);
    CHECK(j["port"].is_number());
    CHECK(j["port"].as<int>() == 9090);
    CHECK(j["enabled"].is_bool());
    CHECK(j["enabled"].as<bool>() == true);
    RemoveFile(path);
}

static void Test_CreatePointer_UpdatesExistingValue()
{
    // createJsonPointerValue is set-or-create: an existing value is replaced, not left as-is.
    auto path = WriteTempJson(R"({"a":{"b":"old"}})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"/a/b", L"new", FlagFor(FLAG_CREATEVALUE), -1, L""));
    auto j = ReadJson(path);
    CHECK(j["a"]["b"].as<std::string>() == "new");
    RemoveFile(path);
}

static void Test_CreatePointer_TypedValueForNewPath()
{
    // A newly created value has no existing type to preserve, so JSON-parseable text is typed.
    auto path = WriteTempJson(R"({})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"/timeout", L"30", FlagFor(FLAG_CREATEVALUE), -1, L""));
    auto j = ReadJson(path);
    CHECK(j["timeout"].is_number());
    CHECK(j["timeout"].as<int>() == 30);
    RemoveFile(path);
}

static void Test_OnlyIfExists_SkipsMissingFile()
{
    // A missing file with OnlyIfExists is a successful no-op, not a failed install.
    fs::path missing = fs::temp_directory_path() / L"jsonca_test_missing_file.json";
    RemoveFile(missing.wstring());
    int flags = FlagFor(FLAG_SETVALUE) | FlagFor(FLAG_ONLYIFEXISTS);
    CHECK_HR(UpdateJsonFile(missing.wstring().c_str(), L"$.config.value", L"x", flags, -1, L""));
    CHECK(!fs::exists(missing));
}

static void Test_RemoveArrayElement_ByValue()
{
    auto path = WriteTempJson(R"({"items":["a","b","a"]})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.items", L"a", FlagFor(FLAG_REMOVEARRAYELEMENT), -1, L""));
    auto j = ReadJson(path);
    CHECK(j["items"].size() == 1);
    CHECK(j["items"][0].as<std::string>() == "b");
    RemoveFile(path);
}

static void Test_DistinctArray_RemovesDuplicates()
{
    auto path = WriteTempJson(R"({"items":[1,2,1,3,2]})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.items", L"", FlagFor(FLAG_DISTINCTVALUES), -1, L""));
    auto j = ReadJson(path);
    CHECK(j["items"].size() == 3);
    RemoveFile(path);
}

static void Test_Write_LeavesNoTempFile()
{
    auto path = WriteTempJson(R"({"config":{"value":"old"}})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.config.value", L"new", FlagFor(FLAG_SETVALUE), -1, L""));
    fs::path tempPath(path);
    tempPath += L".wixjson.tmp";
    CHECK(!fs::exists(tempPath));
    RemoveFile(path);
}

static void Test_Schema_EnforcesNestedKeywords()
{
    // The hand-rolled validator only checked the root type, root required and top-level property
    // types; the jsoncons validator enforces the whole schema.
    auto schemaPath = WriteTempJson(R"({
        "$schema": "http://json-schema.org/draft-07/schema#",
        "type": "object",
        "properties": {
            "items": { "type": "array", "items": { "type": "object", "required": ["name"],
                       "properties": { "name": { "type": "string", "pattern": "^[a-z]+$" } } } },
            "mode": { "enum": ["fast", "safe"] },
            "port": { "type": "integer", "minimum": 1, "maximum": 65535 }
        }
    })");

    auto good = WriteTempJson(R"({"items":[{"name":"abc"}],"mode":"fast","port":80})");
    CHECK_HR(ValidateJsonSchema(good.c_str(), schemaPath.c_str()));

    auto missingNested = WriteTempJson(R"({"items":[{"title":"abc"}]})");
    CHECK(FAILED(ValidateJsonSchema(missingNested.c_str(), schemaPath.c_str())));

    auto badEnum = WriteTempJson(R"({"mode":"slow"})");
    CHECK(FAILED(ValidateJsonSchema(badEnum.c_str(), schemaPath.c_str())));

    auto badPattern = WriteTempJson(R"({"items":[{"name":"ABC"}]})");
    CHECK(FAILED(ValidateJsonSchema(badPattern.c_str(), schemaPath.c_str())));

    auto badRange = WriteTempJson(R"({"port":70000})");
    CHECK(FAILED(ValidateJsonSchema(badRange.c_str(), schemaPath.c_str())));

    auto notInteger = WriteTempJson(R"({"port":80.5})");
    CHECK(FAILED(ValidateJsonSchema(notInteger.c_str(), schemaPath.c_str())));

    for (auto& p : { schemaPath, good, missingNested, badEnum, badPattern, badRange, notInteger }) RemoveFile(p);
}

static void Test_Schema_BadSchemaFails()
{
    auto schemaPath = WriteTempJson(R"({"$schema":"http://json-schema.org/draft-07/schema#","type":"object","properties":{"a":{"$ref":"#/definitions/missing"}}})");
    auto data = WriteTempJson(R"({"a":1})");
    CHECK(FAILED(ValidateJsonSchema(data.c_str(), schemaPath.c_str())));
    RemoveFile(schemaPath);
    RemoveFile(data);
}

static void Test_Schema_ValidPasses_InvalidFails()
{
    auto schemaPath = WriteTempJson(
        R"({"type":"object","required":["name"],"properties":{"name":{"type":"string"}}})");

    auto goodPath = WriteTempJson(R"({"name":"abc"})");
    CHECK_HR(ValidateJsonSchema(goodPath.c_str(), schemaPath.c_str()));

    auto badPath = WriteTempJson(R"({"name":123})");
    CHECK(FAILED(ValidateJsonSchema(badPath.c_str(), schemaPath.c_str())));

    RemoveFile(schemaPath);
    RemoveFile(goodPath);
    RemoveFile(badPath);
}

// Diagnostics: dry run, before/after trace and the transform log (JSONEXT_DRYRUN, JSONEXT_LOGLEVEL,
// JSONEXT_TRANSFORMLOG).
static void Test_DryRun_LeavesFileUntouched()
{
    auto path = WriteTempJson(R"({"config":{"value":"old"}})");
    JSON_OPERATION_TRACE trace;
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.config.value", L"new", FlagFor(FLAG_SETVALUE), -1, L"", JSON_OPTION_DRYRUN, &trace));
    auto j = ReadJson(path);
    CHECK(j["config"]["value"].as<std::string>() == "old");
    CHECK(trace.outcome == "dry-run");
    CHECK(trace.before == R"(["old"])");
    CHECK(trace.after.empty());
    RemoveFile(path);
}

static void Test_DryRun_ReportsMissingFile()
{
    // A dry run still reports (and fails on) a missing file the way the real run would.
    std::wstring missing = fs::temp_directory_path().wstring() + L"\\jsonca_missing_dryrun.json";
    JSON_OPERATION_TRACE trace;
    HRESULT hr = UpdateJsonFile(missing.c_str(), L"$.a", L"1", FlagFor(FLAG_SETVALUE), -1, L"", JSON_OPTION_DRYRUN, &trace);
    CHECK(FAILED(hr));
    CHECK(trace.outcome == "failed");
    CHECK(trace.before == "<file not found>");
}

static void Test_Trace_CapturesBeforeAndAfter()
{
    auto path = WriteTempJson(R"({"config":{"value":"old","n":1}})");
    JSON_OPERATION_TRACE trace;
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.config.value", L"new", FlagFor(FLAG_SETVALUE), -1, L"", 0, &trace));
    CHECK(trace.outcome == "applied");
    CHECK(trace.before == R"(["old"])");
    CHECK(trace.after == R"(["new"])");

    // JSON Pointer actions describe the single value rather than a match array.
    JSON_OPERATION_TRACE ptr;
    CHECK_HR(UpdateJsonFile(path.c_str(), L"/config/n", L"2", FlagFor(FLAG_CREATEVALUE), -1, L"", 0, &ptr));
    CHECK(ptr.before == "1");
    CHECK(ptr.after == "2");

    // A skipped OnlyIfExists operation says so and captures no "after".
    JSON_OPERATION_TRACE skipped;
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.config.missing", L"x", FlagFor(FLAG_SETVALUE) | FlagFor(FLAG_ONLYIFEXISTS), -1, L"", 0, &skipped));
    CHECK(skipped.outcome == "skipped");
    CHECK(skipped.before == "<no match>");
    CHECK(skipped.after.empty());
    RemoveFile(path);
}

static void Test_DescribeJsonAtPath_Markers()
{
    auto path = WriteTempJson(R"({"a":[1,2]})");
    CHECK(DescribeJsonAtPath(path.c_str(), "$.a", false) == "[[1,2]]");
    CHECK(DescribeJsonAtPath(path.c_str(), "/a/1", true) == "2");
    CHECK(DescribeJsonAtPath(path.c_str(), "$.zzz", false) == "<no match>");
    CHECK(DescribeJsonAtPath(path.c_str(), "/zzz", true) == "<no match>");
    CHECK(DescribeJsonAtPath(L"C:\\does\\not\\exist\\x.json", "$.a", false) == "<file not found>");
    RemoveFile(path);

    auto bad = WriteTempJson("{ not json");
    CHECK(DescribeJsonAtPath(bad.c_str(), "$.a", false) == "<not valid JSON>");
    RemoveFile(bad);
}

static void Test_TransformLog_AppendsEntries()
{
    std::wstring logPath = fs::temp_directory_path().wstring() + L"\\jsonca_transform_" +
        std::to_wstring(g_counter.fetch_add(1)) + L".json";
    RemoveFile(logPath);

    json first; first["action"] = "setValue"; first["outcome"] = "applied";
    json second; second["action"] = "deleteValue"; second["outcome"] = "skipped";
    CHECK_HR(AppendTransformLogEntry(logPath.c_str(), first));
    CHECK_HR(AppendTransformLogEntry(logPath.c_str(), second));

    auto log = ReadJson(logPath);
    CHECK(log.is_array());
    CHECK(log.size() == 2);
    CHECK(log[0]["action"].as<std::string>() == "setValue");
    CHECK(log[1]["outcome"].as<std::string>() == "skipped");

    // A log that is not an array is replaced rather than corrupted.
    {
        std::ofstream os(fs::path(logPath), std::ios::binary | std::ios::trunc);
        os << R"({"not":"an array"})";
    }
    CHECK_HR(AppendTransformLogEntry(logPath.c_str(), first));
    log = ReadJson(logPath);
    CHECK(log.is_array() && log.size() == 1);
    RemoveFile(logPath);
}

static void Test_ActionName_FromFlags()
{
    CHECK(std::string(JsonActionName(FlagFor(FLAG_SETVALUE))) == "setValue");
    CHECK(std::string(JsonActionName(FlagFor(FLAG_SETVALUE) | FlagFor(FLAG_ONLYIFEXISTS))) == "setValue");
    CHECK(std::string(JsonActionName(FlagFor(FLAG_CREATEVALUE))) == "createJsonPointerValue");
    CHECK(std::string(JsonActionName(FlagFor(FLAG_DISTINCTVALUES))) == "distinctValues");
    CHECK(std::string(JsonActionName(FlagFor(FLAG_VALIDATESCHEMA))) == "unknown");
}

// CreateBackup / RestoreOnUninstall helpers (JsonBackup.cpp).
static std::string ReadText(const std::wstring& path)
{
    std::ifstream is(fs::path(path), std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(is)), std::istreambuf_iterator<char>());
}

static void Test_Backup_CreatesOnceAndKeepsOriginal()
{
    auto path = WriteTempJson(R"({"v":1})");
    std::wstring backup = JsonBackupPath(path.c_str(), L".bak");
    RemoveFile(backup);

    bool created = false;
    CHECK_HR(BackupJsonFile(path.c_str(), L".bak", &created));
    CHECK(created);
    CHECK(fs::exists(fs::path(backup)));
    CHECK(ReadText(backup) == R"({"v":1})");

    // Modify the file, then ask again: the existing backup is kept, not overwritten.
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.v", L"2", FlagFor(FLAG_SETVALUE), -1, L""));
    created = true;
    HRESULT hr = BackupJsonFile(path.c_str(), L".bak", &created);
    CHECK(S_FALSE == hr);
    CHECK(!created);
    CHECK(ReadText(backup) == R"({"v":1})");

    RemoveFile(backup);
    RemoveFile(path);
}

static void Test_Backup_DefaultSuffixAndMissingFile()
{
    CHECK(JsonBackupPath(L"C:\\x\\a.json", NULL) == L"C:\\x\\a.json.wixbak");
    CHECK(JsonBackupPath(L"C:\\x\\a.json", L"") == L"C:\\x\\a.json.wixbak");
    CHECK(JsonBackupPath(L"C:\\x\\a.json", L".orig") == L"C:\\x\\a.json.orig");

    std::wstring missing = fs::temp_directory_path().wstring() + L"\\jsonca_missing_backup.json";
    bool created = true;
    CHECK(S_FALSE == BackupJsonFile(missing.c_str(), NULL, &created));
    CHECK(!created);
}

static void Test_Restore_PutsBackupBackAndRemovesIt()
{
    auto path = WriteTempJson(R"({"v":1})");
    std::wstring backup = JsonBackupPath(path.c_str(), NULL);
    RemoveFile(backup);
    CHECK_HR(BackupJsonFile(path.c_str(), NULL, NULL));
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.v", L"2", FlagFor(FLAG_SETVALUE), -1, L""));
    CHECK(ReadJson(path)["v"].as<int>() == 2);

    bool restored = false;
    CHECK_HR(RestoreJsonFileBackup(path.c_str(), NULL, &restored));
    CHECK(restored);
    CHECK(ReadText(path) == R"({"v":1})");
    CHECK(!fs::exists(fs::path(backup)));

    // No backup left: restoring again is a no-op that reports S_FALSE.
    restored = true;
    CHECK(S_FALSE == RestoreJsonFileBackup(path.c_str(), NULL, &restored));
    CHECK(!restored);
    RemoveFile(path);
}

// ValueType / Culture conversion (JsonValue.cpp) and Formatted="no" plumbing.
static void Test_ValueType_StringKeepsDigitsAsString()
{
    auto path = WriteTempJson(R"({"port":8080})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.port", L"9090", FlagFor(FLAG_SETVALUE), -1, L"", 0, NULL, jvtString, NULL));
    auto j = ReadJson(path);
    CHECK(j["port"].is_string() && j["port"].as<std::string>() == "9090");
    RemoveFile(path);
}

static void Test_ValueType_NumberWithCulture()
{
    auto path = WriteTempJson(R"({"a":"x","b":"x","c":"x"})");
    // de-DE: '.' groups, ',' is the decimal separator.
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.a", L"1.234,5", FlagFor(FLAG_SETVALUE), -1, L"", 0, NULL, jvtNumber, L"de-DE"));
    // Invariant: plain integer becomes an integer, not a double.
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.b", L" 42 ", FlagFor(FLAG_SETVALUE), -1, L"", 0, NULL, jvtNumber, NULL));
    // en-US grouping.
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.c", L"1,234.5", FlagFor(FLAG_SETVALUE), -1, L"", 0, NULL, jvtNumber, L"en-US"));
    auto j = ReadJson(path);
    CHECK(j["a"].is_number() && j["a"].as<double>() == 1234.5);
    CHECK(j["b"].is_int64() && j["b"].as<int64_t>() == 42);
    CHECK(j["c"].is_number() && j["c"].as<double>() == 1234.5);

    // Not a number in that culture (or any): the operation fails and the file is untouched.
    // (An unknown but well-formed culture name is not an error: Windows 10+ treats any BCP-47
    // tag as a custom locale with default conventions.)
    CHECK(FAILED(UpdateJsonFile(path.c_str(), L"$.a", L"abc", FlagFor(FLAG_SETVALUE), -1, L"", 0, NULL, jvtNumber, L"de-DE")));
    CHECK(ReadJson(path)["a"].as<double>() == 1234.5);
    RemoveFile(path);
}

static void Test_ValueType_BooleanNullJson()
{
    auto path = WriteTempJson(R"({"b":"x","n":"x","j":"x"})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.b", L"Yes", FlagFor(FLAG_SETVALUE), -1, L"", 0, NULL, jvtBoolean, NULL));
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.n", L"whatever", FlagFor(FLAG_SETVALUE), -1, L"", 0, NULL, jvtNull, NULL));
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.j", L"[\"a\",{\"k\":1}]", FlagFor(FLAG_SETVALUE), -1, L"", 0, NULL, jvtJson, NULL));
    auto j = ReadJson(path);
    CHECK(j["b"].is_bool() && j["b"].as<bool>() == true);
    CHECK(j["n"].is_null());
    CHECK(j["j"].is_array() && j["j"].size() == 2 && j["j"][1]["k"].as<int>() == 1);
    CHECK(FAILED(UpdateJsonFile(path.c_str(), L"$.b", L"maybe", FlagFor(FLAG_SETVALUE), -1, L"", 0, NULL, jvtBoolean, NULL)));
    CHECK(FAILED(UpdateJsonFile(path.c_str(), L"$.j", L"{not json", FlagFor(FLAG_SETVALUE), -1, L"", 0, NULL, jvtJson, NULL)));
    RemoveFile(path);
}

static void Test_ValueType_DateWithCulture()
{
    auto path = WriteTempJson(R"({"gb":"x","us":"x","iso":"x"})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.gb", L"31/12/2024 14:30", FlagFor(FLAG_SETVALUE), -1, L"", 0, NULL, jvtDate, L"en-GB"));
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.us", L"12/31/2024", FlagFor(FLAG_SETVALUE), -1, L"", 0, NULL, jvtDate, L"en-US"));
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.iso", L"2024-12-31", FlagFor(FLAG_SETVALUE), -1, L"", 0, NULL, jvtDate, NULL));
    auto j = ReadJson(path);
    CHECK(j["gb"].as<std::string>() == "2024-12-31T14:30:00");
    CHECK(j["us"].as<std::string>() == "2024-12-31T00:00:00");
    CHECK(j["iso"].as<std::string>() == "2024-12-31T00:00:00");
    CHECK(FAILED(UpdateJsonFile(path.c_str(), L"$.gb", L"not a date", FlagFor(FLAG_SETVALUE), -1, L"", 0, NULL, jvtDate, L"en-GB")));
    RemoveFile(path);
}

static void Test_ValueType_AppliesToArrayActions()
{
    auto path = WriteTempJson(R"({"items":["1"]})");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.items", L"2", FlagFor(FLAG_APPENDARRAY), -1, L"", 0, NULL, jvtString, NULL));
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.items", L"3", FlagFor(FLAG_INSERTARRAY), 0, L"", 0, NULL, jvtNumber, NULL));
    auto j = ReadJson(path);
    CHECK(j["items"].size() == 3);
    CHECK(j["items"][0].is_int64() && j["items"][0].as<int>() == 3);
    CHECK(j["items"][2].is_string() && j["items"][2].as<std::string>() == "2");
    // removeArrayElement matches the typed value: the string "1", not the number 1.
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.items", L"1", FlagFor(FLAG_REMOVEARRAYELEMENT), -1, L"", 0, NULL, jvtNumber, NULL));
    CHECK(ReadJson(path)["items"].size() == 3);
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.items", L"1", FlagFor(FLAG_REMOVEARRAYELEMENT), -1, L"", 0, NULL, jvtString, NULL));
    CHECK(ReadJson(path)["items"].size() == 2);
    RemoveFile(path);
}

// Order and formatting preservation (ojson + DetectJsonFileFormat/SerializeJson).
static void Test_Write_PreservesKeyOrder()
{
    auto path = WriteTempJson("{\"zeta\": 1, \"alpha\": 2, \"mid\": {\"y\": 1, \"x\": 2}}");
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.alpha", L"3", FlagFor(FLAG_SETVALUE), -1, L""));
    CHECK_HR(UpdateJsonFile(path.c_str(), L"/mid/w", L"0", FlagFor(FLAG_CREATEVALUE), -1, L""));
    std::string text = ReadText(path);
    CHECK(text.find("\"zeta\"") < text.find("\"alpha\""));
    CHECK(text.find("\"alpha\"") < text.find("\"mid\""));
    CHECK(text.find("\"y\"") < text.find("\"x\""));
    CHECK(text.find("\"x\"") < text.find("\"w\""));   // appended member goes last
    RemoveFile(path);
}

static void Test_Write_PreservesIndentAndLineEndings()
{
    // Tabs + CRLF + trailing newline (the fixture style)
    auto tabs = WriteTempJson("{\r\n\t\"a\": {\r\n\t\t\"b\": 1\r\n\t}\r\n}\r\n");
    CHECK_HR(UpdateJsonFile(tabs.c_str(), L"$.a.b", L"2", FlagFor(FLAG_SETVALUE), -1, L""));
    std::string text = ReadText(tabs);
    CHECK(text.find("\r\n\t\"a\"") != std::string::npos);
    CHECK(text.find("\r\n\t\t\"b\": 2") != std::string::npos);
    CHECK(text.find("  ") == std::string::npos);        // no space indentation crept in
    CHECK(text.size() >= 2 && text.substr(text.size() - 2) == "\r\n");
    RemoveFile(tabs);

    // Two spaces + LF + no trailing newline
    auto two = WriteTempJson("{\n  \"a\": {\n    \"b\": 1\n  }\n}");
    CHECK_HR(UpdateJsonFile(two.c_str(), L"$.a.b", L"2", FlagFor(FLAG_SETVALUE), -1, L""));
    text = ReadText(two);
    CHECK(text.find("\n  \"a\"") != std::string::npos);
    CHECK(text.find("\n    \"b\": 2") != std::string::npos);
    CHECK(text.find('\r') == std::string::npos);
    CHECK(text.find('\t') == std::string::npos);
    CHECK(text.back() == '}');
    RemoveFile(two);

    // Nothing to detect (minified): the historical 4-space CRLF output
    auto minified = WriteTempJson("{\"a\":{\"b\":1}}");
    CHECK_HR(UpdateJsonFile(minified.c_str(), L"$.a.b", L"2", FlagFor(FLAG_SETVALUE), -1, L""));
    text = ReadText(minified);
    CHECK(text.find("\r\n    \"a\"") != std::string::npos);
    RemoveFile(minified);
}

// Timing (On column) gating shared by the scheduling and readValue custom actions. The component
// state pairs mirror what MsiGetComponentState reports: fresh install (absent -> local), repair
// (local -> local), uninstall (local -> absent) and a component that is not part of the transaction
// (local -> unknown, i.e. no change requested).
static void Test_Timing_InstallRow_RunsOnlyInInstallPhase()
{
    CHECK(JsonRowRunsInPhase(TIMING_INSTALL, INSTALLSTATE_ABSENT, INSTALLSTATE_LOCAL, jpInstall));
    CHECK(JsonRowRunsInPhase(TIMING_INSTALL, INSTALLSTATE_LOCAL, INSTALLSTATE_LOCAL, jpInstall));   // repair
    CHECK(!JsonRowRunsInPhase(TIMING_INSTALL, INSTALLSTATE_LOCAL, INSTALLSTATE_ABSENT, jpInstall)); // uninstalling
    CHECK(!JsonRowRunsInPhase(TIMING_INSTALL, INSTALLSTATE_ABSENT, INSTALLSTATE_LOCAL, jpUninstall));
    CHECK(!JsonRowRunsInPhase(TIMING_INSTALL, INSTALLSTATE_LOCAL, INSTALLSTATE_ABSENT, jpUninstall));
}

static void Test_Timing_UninstallRow_RunsOnlyInUninstallPhase()
{
    CHECK(JsonRowRunsInPhase(TIMING_UNINSTALL, INSTALLSTATE_LOCAL, INSTALLSTATE_ABSENT, jpUninstall));
    CHECK(JsonRowRunsInPhase(TIMING_UNINSTALL, INSTALLSTATE_SOURCE, INSTALLSTATE_REMOVED, jpUninstall));
    CHECK(!JsonRowRunsInPhase(TIMING_UNINSTALL, INSTALLSTATE_ABSENT, INSTALLSTATE_LOCAL, jpUninstall)); // installing
    CHECK(!JsonRowRunsInPhase(TIMING_UNINSTALL, INSTALLSTATE_LOCAL, INSTALLSTATE_LOCAL, jpUninstall));  // repair
    CHECK(!JsonRowRunsInPhase(TIMING_UNINSTALL, INSTALLSTATE_ABSENT, INSTALLSTATE_LOCAL, jpInstall));
    CHECK(!JsonRowRunsInPhase(TIMING_UNINSTALL, INSTALLSTATE_LOCAL, INSTALLSTATE_ABSENT, jpInstall));
}

static void Test_Timing_BothRow_RunsInEachMatchingPhase()
{
    const int both = TIMING_INSTALL | TIMING_UNINSTALL;
    CHECK(JsonRowRunsInPhase(both, INSTALLSTATE_ABSENT, INSTALLSTATE_LOCAL, jpInstall));
    CHECK(JsonRowRunsInPhase(both, INSTALLSTATE_LOCAL, INSTALLSTATE_LOCAL, jpInstall));
    CHECK(JsonRowRunsInPhase(both, INSTALLSTATE_LOCAL, INSTALLSTATE_ABSENT, jpUninstall));
    // The phase still has to match the component transition: an install-phase scheduler never
    // runs a row of a component being removed, and vice versa.
    CHECK(!JsonRowRunsInPhase(both, INSTALLSTATE_LOCAL, INSTALLSTATE_ABSENT, jpInstall));
    CHECK(!JsonRowRunsInPhase(both, INSTALLSTATE_ABSENT, INSTALLSTATE_LOCAL, jpUninstall));
}

static void Test_Timing_NullColumn_MeansInstall()
{
    CHECK(JsonRowRunsInPhase(MSI_NULL_INTEGER, INSTALLSTATE_ABSENT, INSTALLSTATE_LOCAL, jpInstall));
    CHECK(!JsonRowRunsInPhase(MSI_NULL_INTEGER, INSTALLSTATE_LOCAL, INSTALLSTATE_ABSENT, jpUninstall));
}

static void Test_Timing_UnchangedComponent_NeverRuns()
{
    // INSTALLSTATE_UNKNOWN action means the component is not touched by this transaction.
    const int both = TIMING_INSTALL | TIMING_UNINSTALL;
    CHECK(!JsonRowRunsInPhase(both, INSTALLSTATE_LOCAL, INSTALLSTATE_UNKNOWN, jpInstall));
    CHECK(!JsonRowRunsInPhase(both, INSTALLSTATE_LOCAL, INSTALLSTATE_UNKNOWN, jpUninstall));
    CHECK(!JsonRowRunsInPhase(both, INSTALLSTATE_ABSENT, INSTALLSTATE_UNKNOWN, jpInstall));
    CHECK(!JsonRowRunsInPhase(both, INSTALLSTATE_ABSENT, INSTALLSTATE_ABSENT, jpUninstall)); // never installed
}

static void Test_Sensitive_MasksTraceAndWritesUnmaskedValue()
{
    auto path = WriteTempJson(R"({"Authentication":{"ApiKey":"old-secret-key"}})");
    JSON_OPERATION_TRACE trace;
    std::vector<std::string> capturedLogs;
    JsonLogRawSink() = &capturedLogs;
    int flags = FlagFor(FLAG_SETVALUE) | FlagFor(FLAG_SENSITIVE);
    HRESULT hr = UpdateJsonFile(path.c_str(), L"$.Authentication.ApiKey", L"new-secret-key", flags, -1, L"", JSON_OPTION_VERBOSE, &trace);
    JsonLogRawSink() = NULL;
    CHECK_HR(hr);

    // The JSON file must receive the real, unmasked value.
    auto j = ReadJson(path);
    CHECK(j["Authentication"]["ApiKey"].as<std::string>() == "new-secret-key");

    // Trace snapshots must mask both the old and new secret values.
    CHECK(trace.before == JSON_SENSITIVE_MASK);
    CHECK(trace.after == JSON_SENSITIVE_MASK);
    CHECK(trace.outcome == "applied");
    CHECK(IsSensitiveFlags(flags));
    CHECK(!IsSensitiveFlags(FlagFor(FLAG_SETVALUE)));

    // Captured verbose log lines must mask both old and new secrets and never contain them.
    CHECK(capturedLogs.size() == 2);
    CHECK(capturedLogs[0].find("before: ******") != std::string::npos);
    CHECK(capturedLogs[1].find("after: ******") != std::string::npos);
    for (const auto& line : capturedLogs)
    {
        CHECK(line.find("old-secret-key") == std::string::npos);
        CHECK(line.find("new-secret-key") == std::string::npos);
    }
    RemoveFile(path);
}

static void Test_Sensitive_DryRunMasksTraceAndLeavesFileUntouched()
{
    auto path = WriteTempJson(R"({"Authentication":{"ApiKey":"old-secret-key"}})");
    JSON_OPERATION_TRACE trace;
    int flags = FlagFor(FLAG_SETVALUE) | FlagFor(FLAG_SENSITIVE);
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.Authentication.ApiKey", L"new-secret-key", flags, -1, L"", JSON_OPTION_DRYRUN | JSON_OPTION_VERBOSE, &trace));

    auto j = ReadJson(path);
    CHECK(j["Authentication"]["ApiKey"].as<std::string>() == "old-secret-key");
    CHECK(trace.before == JSON_SENSITIVE_MASK);
    CHECK(trace.after.empty());
    CHECK(trace.outcome == "dry-run");
    RemoveFile(path);
}

static void Test_Sensitive_WorksAcrossActions()
{
    auto path = WriteTempJson(R"({"tokens":["old-token"],"obj":{"secret":"s1"}})");
    JSON_OPERATION_TRACE trace;

    // createJsonPointerValue
    CHECK_HR(UpdateJsonFile(path.c_str(), L"/created/secret", L"created-secret", FlagFor(FLAG_CREATEVALUE) | FlagFor(FLAG_SENSITIVE), -1, L"", 0, &trace));
    CHECK(trace.before == JSON_SENSITIVE_MASK && trace.after == JSON_SENSITIVE_MASK);

    // appendArray, insertArray, removeArrayElement
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.tokens", L"appended-token", FlagFor(FLAG_APPENDARRAY) | FlagFor(FLAG_SENSITIVE), -1, L"", 0, &trace));
    CHECK(trace.before == JSON_SENSITIVE_MASK && trace.after == JSON_SENSITIVE_MASK);
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.tokens", L"inserted-token", FlagFor(FLAG_INSERTARRAY) | FlagFor(FLAG_SENSITIVE), 0, L"", 0, &trace));
    CHECK(trace.before == JSON_SENSITIVE_MASK && trace.after == JSON_SENSITIVE_MASK);
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.tokens", L"old-token", FlagFor(FLAG_REMOVEARRAYELEMENT) | FlagFor(FLAG_SENSITIVE), -1, L"", 0, &trace));
    CHECK(trace.before == JSON_SENSITIVE_MASK && trace.after == JSON_SENSITIVE_MASK);

    // replaceJsonValue
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.obj", L"{\"secret\":\"s2\"}", FlagFor(FLAG_REPLACEJSONVALUE) | FlagFor(FLAG_SENSITIVE), -1, L"", 0, &trace));
    CHECK(trace.before == JSON_SENSITIVE_MASK && trace.after == JSON_SENSITIVE_MASK);

    // Invalid ValueType conversion still fails with E_INVALIDARG
    HRESULT hrBad = UpdateJsonFile(path.c_str(), L"/created/secret", L"not-a-number-secret", FlagFor(FLAG_CREATEVALUE) | FlagFor(FLAG_SENSITIVE), -1, L"", 0, &trace, jvtNumber);
    CHECK(hrBad == E_INVALIDARG);
    CHECK(trace.outcome == "failed");

    auto j = ReadJson(path);
    CHECK(j["created"]["secret"].as<std::string>() == "created-secret");
    CHECK(j["tokens"].size() == 2 && j["tokens"][0].as<std::string>() == "inserted-token" && j["tokens"][1].as<std::string>() == "appended-token");
    CHECK(j["obj"]["secret"].as<std::string>() == "s2");
    RemoveFile(path);
}

static void Test_Sensitive_MasksErrorAndValidationPaths()
{
    auto path = WriteTempJson(R"({"secret":"s1","tokens":["t1"],"obj":{"k":"v"}})");
    auto schemaPath = WriteTempJson(R"({"type":"object","properties":{"secret":{"type":"integer"}}})");
    JSON_OPERATION_TRACE trace;

    // SetJsonPathValue conversion failure
    CHECK(UpdateJsonFile(path.c_str(), L"$.secret", L"bad-secret-num", FlagFor(FLAG_SETVALUE) | FlagFor(FLAG_SENSITIVE), -1, L"", 0, &trace, jvtNumber) == E_INVALIDARG);
    CHECK(trace.outcome == "failed" && trace.before == JSON_SENSITIVE_MASK && trace.after == JSON_SENSITIVE_MASK);

    // SetJsonPathObject invalid JSON failure
    CHECK(FAILED(UpdateJsonFile(path.c_str(), L"$.obj", L"{invalid-secret-json", FlagFor(FLAG_REPLACEJSONVALUE) | FlagFor(FLAG_SENSITIVE), -1, L"", 0, &trace)));
    CHECK(trace.outcome == "failed" && trace.before == JSON_SENSITIVE_MASK && trace.after == JSON_SENSITIVE_MASK);

    // Array actions conversion failures (append, insert, remove)
    CHECK(UpdateJsonFile(path.c_str(), L"$.tokens", L"bad-append-secret", FlagFor(FLAG_APPENDARRAY) | FlagFor(FLAG_SENSITIVE), -1, L"", 0, &trace, jvtNumber) == E_INVALIDARG);
    CHECK(UpdateJsonFile(path.c_str(), L"$.tokens", L"bad-insert-secret", FlagFor(FLAG_INSERTARRAY) | FlagFor(FLAG_SENSITIVE), 0, L"", 0, &trace, jvtNumber) == E_INVALIDARG);
    CHECK(UpdateJsonFile(path.c_str(), L"$.tokens", L"bad-remove-secret", FlagFor(FLAG_REMOVEARRAYELEMENT) | FlagFor(FLAG_SENSITIVE), -1, L"", 0, &trace, jvtNumber) == E_INVALIDARG);

    // Schema validation failure with Sensitive flag
    CHECK(FAILED(UpdateJsonFile(path.c_str(), L"$.secret", L"still-not-an-integer-secret", FlagFor(FLAG_SETVALUE) | FlagFor(FLAG_VALIDATESCHEMA) | FlagFor(FLAG_SENSITIVE), -1, schemaPath.c_str(), 0, &trace)));
    CHECK(trace.outcome == "failed" && trace.before == JSON_SENSITIVE_MASK && trace.after == JSON_SENSITIVE_MASK);

    RemoveFile(path);
    RemoveFile(schemaPath);
}

static void Test_OnlyIfNotExists_SkipsExistingPath()
{
    auto path = WriteTempJson(R"({"a": "user-custom", "nested": {"k": 42}})");

    // JSON Pointer createJsonPointerValue with FLAG_ONLYIFNOTEXISTS skips when key exists
    int flags = FlagFor(FLAG_CREATEVALUE) | FlagFor(FLAG_ONLYIFNOTEXISTS);
    JSON_OPERATION_TRACE trace;
    CHECK_HR(UpdateJsonFile(path.c_str(), L"/a", L"installer-default", flags, -1, L"", 0, &trace));
    CHECK(trace.outcome == "skipped");
    CHECK(ReadJson(path)["a"].as<std::string>() == "user-custom");

    // JSONPath setValue with FLAG_ONLYIFNOTEXISTS skips when key exists
    int flags2 = FlagFor(FLAG_SETVALUE) | FlagFor(FLAG_ONLYIFNOTEXISTS);
    JSON_OPERATION_TRACE trace2;
    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.nested.k", L"99", flags2, -1, L"", 0, &trace2));
    CHECK(trace2.outcome == "skipped");
    CHECK(ReadJson(path)["nested"]["k"].as<int>() == 42);

    RemoveFile(path);
}

static void Test_OnlyIfNotExists_AppliesWhenMissing()
{
    auto path = WriteTempJson(R"({"a": "existing"})");
    int flags = FlagFor(FLAG_CREATEVALUE) | FlagFor(FLAG_ONLYIFNOTEXISTS);
    JSON_OPERATION_TRACE trace;
    CHECK_HR(UpdateJsonFile(path.c_str(), L"/nested/defaultKey", L"default-val", flags, -1, L"", 0, &trace));
    CHECK(trace.outcome == "applied");
    auto doc = ReadJson(path);
    CHECK(doc["a"].as<std::string>() == "existing");
    CHECK(doc["nested"]["defaultKey"].as<std::string>() == "default-val");
    RemoveFile(path);
}

static void Test_Encoding_PreservesUtf8Bom()
{
    std::string bom("\xEF\xBB\xBF", 3);
    auto path = WriteTempJson(bom + "{\n  \"name\": \"old\"\n}\n");
    JSON_FILE_FORMAT fmt = DetectJsonFileFormat(path.c_str());
    CHECK(fmt.encoding == jeUtf8Bom);

    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.name", L"new", FlagFor(FLAG_SETVALUE), -1, L""));

    std::string raw = ReadText(path);
    CHECK(raw.size() >= 3 && (unsigned char)raw[0] == 0xEF && (unsigned char)raw[1] == 0xBB && (unsigned char)raw[2] == 0xBF);
    json doc = json::parse(raw.substr(3));
    CHECK(doc["name"].as<std::string>() == "new");
    RemoveFile(path);
}

static void Test_Encoding_PreservesUtf16LeBom()
{
    std::string utf8 = "{\r\n  \"greeting\": \"old\"\r\n}\r\n";
    std::string utf16le = EncodeJsonBytes(utf8, jeUtf16Le);
    auto path = WriteTempJson(utf16le);

    JSON_FILE_FORMAT fmt = DetectJsonFileFormat(path.c_str());
    CHECK(fmt.encoding == jeUtf16Le);
    CHECK(fmt.crlf);

    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.greeting", L"hello", FlagFor(FLAG_SETVALUE), -1, L""));

    std::string raw = ReadText(path);
    CHECK(raw.size() >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE);

    std::string decoded;
    eJsonEncoding detected = jeUtf8;
    CHECK_HR(ReadJsonTextUtf8(path.c_str(), decoded, &detected));
    CHECK(detected == jeUtf16Le);
    json doc = json::parse(decoded);
    CHECK(doc["greeting"].as<std::string>() == "hello");
    RemoveFile(path);
}

static void Test_Encoding_PreservesUtf16BeBom()
{
    std::string utf8 = "{\n  \"greeting\": \"old\"\n}\n";
    std::string utf16be = EncodeJsonBytes(utf8, jeUtf16Be);
    auto path = WriteTempJson(utf16be);

    JSON_FILE_FORMAT fmt = DetectJsonFileFormat(path.c_str());
    CHECK(fmt.encoding == jeUtf16Be);

    CHECK_HR(UpdateJsonFile(path.c_str(), L"$.greeting", L"world", FlagFor(FLAG_SETVALUE), -1, L""));

    std::string raw = ReadText(path);
    CHECK(raw.size() >= 2 && (unsigned char)raw[0] == 0xFE && (unsigned char)raw[1] == 0xFF);

    std::string decoded;
    eJsonEncoding detected = jeUtf8;
    CHECK_HR(ReadJsonTextUtf8(path.c_str(), decoded, &detected));
    CHECK(detected == jeUtf16Be);
    json doc = json::parse(decoded);
    CHECK(doc["greeting"].as<std::string>() == "world");
    RemoveFile(path);
}

static void Test_LongPath_NormalizeAndModify()
{
    // Short paths stay unchanged
    CHECK(NormalizeWindowsPath(L"C:\\short\\file.json") == L"C:\\short\\file.json");
    // Already-prefixed paths stay unchanged
    std::wstring alreadyPrefixed = L"\\\\?\\C:\\" + std::wstring(260, L'a') + L"\\config.json";
    CHECK(NormalizeWindowsPath(alreadyPrefixed.c_str()) == alreadyPrefixed);
    // Long drive path gets \\?\ prefix
    std::wstring longDrive = L"C:\\" + std::wstring(260, L'a') + L"\\config.json";
    CHECK(NormalizeWindowsPath(longDrive.c_str()) == L"\\\\?\\" + longDrive);
    // Long UNC path gets \\?\UNC\ prefix
    std::wstring longUnc = L"\\\\server\\share\\" + std::wstring(260, L'b') + L"\\config.json";
    CHECK(NormalizeWindowsPath(longUnc.c_str()) == L"\\\\?\\UNC\\server\\share\\" + std::wstring(260, L'b') + L"\\config.json");

    // End-to-end file read/write on an actual >260 char directory path
    wchar_t tempDir[MAX_PATH] = {};
    ::GetTempPathW(MAX_PATH, tempDir);
    std::wstring baseDir = std::wstring(tempDir) + L"jsonca_lp_" + std::to_wstring(::GetCurrentProcessId());
    std::wstring deepDir = baseDir;
    for (int i = 0; i < 6; ++i)
    {
        deepDir += L"\\segment_0123456789_0123456789_0123456789_" + std::to_wstring(i);
    }
    std::wstring longFile = deepDir + L"\\appsettings.json";
    CHECK(longFile.size() > MAX_PATH);

    std::wstring normDir = NormalizeWindowsPath(deepDir.c_str());
    std::wstring normFile = NormalizeWindowsPath(longFile.c_str());
    std::error_code ec;
    fs::create_directories(fs::path(normDir), ec);
    CHECK(!ec);

    {
        std::ofstream os(fs::path(normFile), std::ios::binary | std::ios::trunc);
        os << "{\"status\":\"before\"}";
    }

    CHECK_HR(UpdateJsonFile(longFile.c_str(), L"$.status", L"after", FlagFor(FLAG_SETVALUE), -1, L""));

    json doc;
    CHECK_HR(ReadJsonDocument(longFile.c_str(), doc));
    CHECK(doc["status"].as<std::string>() == "after");

    fs::remove_all(fs::path(NormalizeWindowsPath(baseDir.c_str())), ec);
}

static void Test_TransientFileLockError_Classification()
{
    CHECK(IsTransientFileLockError(ERROR_SHARING_VIOLATION));
    CHECK(IsTransientFileLockError(ERROR_LOCK_VIOLATION));
    CHECK(IsTransientFileLockError(ERROR_ACCESS_DENIED));
    CHECK(!IsTransientFileLockError(ERROR_FILE_NOT_FOUND));
    CHECK(!IsTransientFileLockError(ERROR_SUCCESS));
}

static void RunTest(const char* name, void (*fn)())
{
    g_results.push_back(TestResult{ name });
    g_currentIndex = g_results.size() - 1;
    fn();
}

static std::string XmlEscape(const std::string& s)
{
    std::string out;
    for (char c : s)
    {
        switch (c)
        {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default: out += c; break;
        }
    }
    return out;
}

static void Test_WriteJsonOutput_RetriesTransientFileLock()
{
    auto path = WriteTempJson("{\"a\":1}\n");

    HANDLE hLock = ::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(hLock != INVALID_HANDLE_VALUE);
    if (hLock != INVALID_HANDLE_VALUE)
    {
        std::thread releaser([hLock]() {
            ::Sleep(90);
            ::CloseHandle(hLock);
        });

        HRESULT hr = UpdateJsonFile(path.c_str(), L"$.a", L"2", FlagFor(FLAG_SETVALUE), -1, L"");
        releaser.join();
        CHECK_HR(hr);

        auto j = ReadJson(path);
        CHECK(j["a"].as<int>() == 2);
    }

    RemoveFile(path);
}

static void Test_MergeJson_RootAndNestedAndDeleteKey()
{
    auto path = WriteTempJson("{\"a\":1,\"nested\":{\"keep\":\"yes\",\"change\":\"old\",\"drop\":\"bye\"}}");

    HRESULT hr = UpdateJsonFile(path.c_str(), L"$",
        L"{\"nested\":{\"change\":\"new\",\"drop\":null,\"added\":42},\"top\":\"ok\"}",
        1 << FLAG_MERGEJSON, -1, L"", 0, NULL);
    CHECK(SUCCEEDED(hr));
    json j = ReadJson(path);
    CHECK(j["a"].as<int>() == 1);
    CHECK(j["top"].as<std::string>() == "ok");
    CHECK(j["nested"]["keep"].as<std::string>() == "yes");
    CHECK(j["nested"]["change"].as<std::string>() == "new");
    CHECK(j["nested"]["added"].as<int>() == 42);
    CHECK(!j["nested"].contains("drop"));

    // JSON Pointer target path
    hr = UpdateJsonFile(path.c_str(), L"/nested",
        L"{\"ptrKey\":true}",
        1 << FLAG_MERGEJSON, -1, L"", 0, NULL);
    CHECK(SUCCEEDED(hr));
    j = ReadJson(path);
    CHECK(j["nested"]["ptrKey"].as<bool>() == true);
    CHECK(j["nested"]["keep"].as<std::string>() == "yes");

    // JSONPath nested target
    hr = UpdateJsonFile(path.c_str(), L"$.nested",
        L"{\"jpKey\":\"hello\"}",
        1 << FLAG_MERGEJSON, -1, L"", 0, NULL);
    CHECK(SUCCEEDED(hr));
    j = ReadJson(path);
    CHECK(j["nested"]["jpKey"].as<std::string>() == "hello");

    // Invalid patch JSON fails cleanly
    hr = UpdateJsonFile(path.c_str(), L"$", L"{not valid json", 1 << FLAG_MERGEJSON, -1, L"", 0, NULL);
    CHECK(FAILED(hr));
    RemoveFile(path);
}

static void Test_MergeFile_AppliesOverlayAndHandlesMissingOverlay()
{
    auto target = WriteTempJson("{\"Service\":{\"Host\":\"localhost\",\"Port\":8080}}");
    auto overlay = WriteTempJson("{\n  // overlay comment\n  \"Service\": { \"Port\": 9090, \"Tls\": true, },\n}\n");

    HRESULT hr = UpdateJsonFile(target.c_str(), L"$", overlay.c_str(),
        (1 << FLAG_MERGEFILE) | (1 << FLAG_ALLOWCOMMENTS), -1, L"", 0, NULL);
    CHECK(SUCCEEDED(hr));
    json j = ReadJson(target);
    CHECK(j["Service"]["Host"].as<std::string>() == "localhost");
    CHECK(j["Service"]["Port"].as<int>() == 9090);
    CHECK(j["Service"]["Tls"].as<bool>() == true);

    // Missing overlay file fails cleanly
    hr = UpdateJsonFile(target.c_str(), L"$", L"C:\\nonexistent_overlay_file_v74.json",
        1 << FLAG_MERGEFILE, -1, L"", 0, NULL);
    CHECK(FAILED(hr));
    RemoveFile(target);
    RemoveFile(overlay);
}

static void Test_AllowComments_StripsJsoncAndPreservesStrings()
{
    const char* jsonc =
        "{\n"
        "  // line comment\n"
        "  \"url\": \"https://example.com/*not-a-comment*/\",\n"
        "  /* block\n"
        "     comment */\n"
        "  \"items\": [1, 2, ],\n"
        "  \"name\": \"old\",\n"
        "}\n";
    auto path = WriteTempJson(jsonc);

    // Without AllowComments, strict parse fails
    HRESULT hrStrict = UpdateJsonFile(path.c_str(), L"$.name", L"new", 1 << FLAG_SETVALUE, -1, L"", 0, NULL);
    CHECK(FAILED(hrStrict));

    // With AllowComments, parse succeeds and preserves string URL content
    HRESULT hrJsonc = UpdateJsonFile(path.c_str(), L"$.name", L"new",
        (1 << FLAG_SETVALUE) | (1 << FLAG_ALLOWCOMMENTS), -1, L"", 0, NULL);
    CHECK(SUCCEEDED(hrJsonc));
    json j = ReadJson(path);
    CHECK(j["name"].as<std::string>() == "new");
    CHECK(j["url"].as<std::string>() == "https://example.com/*not-a-comment*/");
    CHECK(j["items"].size() == 2);
    RemoveFile(path);
}

static void Test_CreateFile_InitializesMissingFileAndDryRunLeavesAbsent()
{
    wchar_t tempDir[MAX_PATH];
    ::GetTempPathW(MAX_PATH, tempDir);
    std::wstring baseDir = std::wstring(tempDir) + L"wixjson_createfile_test_" + std::to_wstring(::GetTickCount64());
    std::wstring newFile = baseDir + L"\\sub\\created.json";
    std::wstring dryFile = baseDir + L"\\sub\\dry.json";
    std::wstring arrFile = baseDir + L"\\sub\\arr.json";

    // Dry run must NOT create the file
    JSON_OPERATION_TRACE dryTrace;
    HRESULT hrDry = UpdateJsonFile(dryFile.c_str(), L"/App/Mode", L"Prod",
        (1 << FLAG_CREATEVALUE) | (1 << FLAG_CREATEFILE), -1, L"", JSON_OPTION_DRYRUN, &dryTrace);
    CHECK(SUCCEEDED(hrDry));
    CHECK(dryTrace.outcome == "dry-run");
    CHECK(!fs::exists(fs::path(dryFile)));

    // Real run creates parent directories + {} + applies createJsonPointerValue
    HRESULT hr = UpdateJsonFile(newFile.c_str(), L"/App/Mode", L"Prod",
        (1 << FLAG_CREATEVALUE) | (1 << FLAG_CREATEFILE), -1, L"", 0, NULL);
    CHECK(SUCCEEDED(hr));
    CHECK(fs::exists(fs::path(newFile)));
    json j = ReadJson(newFile);
    CHECK(j["App"]["Mode"].as<std::string>() == "Prod");

    // Root array CreateFile initializes with [] and appends
    hr = UpdateJsonFile(arrFile.c_str(), L"$", L"first",
        (1 << FLAG_APPENDARRAY) | (1 << FLAG_CREATEFILE), -1, L"", 0, NULL);
    CHECK(SUCCEEDED(hr));
    json arr = ReadJson(arrFile);
    CHECK(arr.is_array());
    CHECK(arr.size() == 1);
    CHECK(arr[0].as<std::string>() == "first");

    // Action names for new actions
    CHECK(std::string(JsonActionName(1 << FLAG_MERGEJSON)) == "mergeJson");
    CHECK(std::string(JsonActionName(1 << FLAG_MERGEFILE)) == "mergeFile");

    std::error_code ec;
    fs::remove_all(fs::path(baseDir), ec);
}

static void Test_MergeFile_MalformedOverlay_ReturnsInvalidArg()
{
    auto target = WriteTempJson("{\"a\":1}\n");
    auto badOverlay = WriteTempJson("{ not valid json !!!");
    HRESULT hr = MergeJsonFile(target, "$", badOverlay, false, true);
    CHECK(hr == E_INVALIDARG);
    CHECK(ReadJson(target)["a"].as<int>() == 1);
}

static void Test_ScopedJsonFileBatch_MultipleOpsSingleCommit_AndDiscard()
{
    auto f = WriteTempJson("{\n  \"a\": 1,\n  \"b\": 2\n}\n");
    {
        ScopedJsonFileBatch batch(f.c_str());
        CHECK(SUCCEEDED(UpdateJsonFile(f.c_str(), L"$.a", L"10", 1 << FLAG_SETVALUE, -1, NULL, JSON_OPTION_DEFER_SCHEMA)));
        CHECK(SUCCEEDED(UpdateJsonFile(f.c_str(), L"$.b", L"20", 1 << FLAG_SETVALUE, -1, NULL, JSON_OPTION_DEFER_SCHEMA)));
        CHECK(batch.IsDirty());
        // Before Commit(), disk still holds original values
        {
            std::string raw;
            CHECK(SUCCEEDED(ReadJsonTextUtf8(f.c_str(), raw, NULL)));
            CHECK(raw.find("\"a\": 1") != std::string::npos);
        }
        CHECK(SUCCEEDED(batch.Commit()));
        CHECK(!batch.IsDirty());
    }
    json committed = ReadJson(f);
    CHECK(committed["a"].as<int>() == 10);
    CHECK(committed["b"].as<int>() == 20);

    // Uncommitted batch discards changes (atomicity on failure)
    {
        ScopedJsonFileBatch batch(f.c_str());
        CHECK(SUCCEEDED(UpdateJsonFile(f.c_str(), L"$.a", L"999", 1 << FLAG_SETVALUE, -1, NULL, JSON_OPTION_DEFER_SCHEMA)));
        CHECK(batch.IsDirty());
    }
    CHECK(ReadJson(f)["a"].as<int>() == 10);
}

static void Test_MapJsonHresultToMsiError_AndSchemaInvalidData()
{
    CHECK(MapJsonHresultToMsiError(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) == msierrJsonFileNotFound);
    CHECK(MapJsonHresultToMsiError(HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND)) == msierrJsonFileNotFound);
    CHECK(MapJsonHresultToMsiError(E_INVALIDARG) == msierrJsonFileInvalidJson);
    CHECK(MapJsonHresultToMsiError(HRESULT_FROM_WIN32(ERROR_BAD_FORMAT)) == msierrJsonFileInvalidJson);
    CHECK(MapJsonHresultToMsiError(HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) == msierrJsonFilePathNotFound);
    CHECK(MapJsonHresultToMsiError(HRESULT_FROM_WIN32(ERROR_INVALID_DATA)) == msierrJsonFileSchemaFailed);
    CHECK(MapJsonHresultToMsiError(E_FAIL) == 0);

    auto doc = WriteTempJson("{\"port\":\"not-a-number\"}\n");
    auto schema = WriteTempJson("{\"type\":\"object\",\"properties\":{\"port\":{\"type\":\"integer\"}}}\n");
    HRESULT hr = ValidateJsonSchema(doc.c_str(), schema.c_str(), false);
    CHECK(hr == HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
}

static void Test_UpdateJsonFile_MaskSnapshotsOption()
{
    auto f = WriteTempJson("{\"secret\":\"s3cr3t\",\"public\":\"ok\"}\n");
    JSON_OPERATION_TRACE trace;
    HRESULT hr = UpdateJsonFile(f.c_str(), L"$.public", L"changed", 1 << FLAG_SETVALUE, -1, NULL,
                                JSON_OPTION_MASK_SNAPSHOTS, &trace);
    CHECK(SUCCEEDED(hr));
    CHECK(trace.before == JSON_SENSITIVE_MASK);
    CHECK(trace.after == JSON_SENSITIVE_MASK);
    CHECK(ReadJson(f)["public"].as<std::string>() == "changed");

    // Failing schema validation with JSON_OPTION_MASK_SNAPSHOTS (without FLAG_SENSITIVE)
    // must mask instance locations and violation messages in logged diagnostics.
    auto schema = WriteTempJson("{\"type\":\"object\",\"properties\":{\"secret\":{\"type\":\"integer\"}}}\n");
    JSON_OPERATION_TRACE maskedTrace;
    HRESULT hrMasked = UpdateJsonFile(f.c_str(), L"$.public", L"changed2",
        (1 << FLAG_SETVALUE) | (1 << FLAG_VALIDATESCHEMA), -1, schema.c_str(),
        JSON_OPTION_MASK_SNAPSHOTS, &maskedTrace);
    CHECK(hrMasked == HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
    CHECK(!maskedTrace.schemaViolations.empty());
    for (const auto& line : maskedTrace.schemaViolations)
    {
        CHECK(line.find(JSON_SENSITIVE_MASK) != std::string::npos);
        CHECK(line.find("/secret") == std::string::npos);
        CHECK(line.find("s3cr3t") == std::string::npos);
    }

    // Without JSON_OPTION_MASK_SNAPSHOTS, the failing instance location is logged unmasked.
    JSON_OPERATION_TRACE unmaskedTrace;
    HRESULT hrUnmasked = UpdateJsonFile(f.c_str(), L"$.public", L"changed3",
        (1 << FLAG_SETVALUE) | (1 << FLAG_VALIDATESCHEMA), -1, schema.c_str(),
        0, &unmaskedTrace);
    CHECK(hrUnmasked == HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
    CHECK(!unmaskedTrace.schemaViolations.empty());
    CHECK(unmaskedTrace.schemaViolations[0].find("/secret") != std::string::npos);
}

static void Test_NormalizePathKey_CanonicalizesCaseSeparatorsAndPrefixes()
{
    std::wstring canonical = NormalizePathKey(L"C:\\Config\\App\\settings.json");
    CHECK(NormalizePathKey(L"c:/config/app/settings.json") == canonical);
    CHECK(NormalizePathKey(L"C:\\Config\\.\\sub\\..\\App\\SETTINGS.JSON") == canonical);
    CHECK(NormalizePathKey(L"\\\\?\\C:\\Config\\App\\settings.json") == canonical);

    std::wstring uncCanonical = NormalizePathKey(L"//server/share/CFG.JSON");
    CHECK(NormalizePathKey(L"\\\\?\\UNC\\Server\\Share\\cfg.json") == uncCanonical);
    CHECK(NormalizePathKey(L"\\\\?\\unc\\Server\\Share\\cfg.json") == uncCanonical);
    CHECK(NormalizePathKey(L"\\\\?\\uNc\\Server\\Share\\cfg.json") == uncCanonical);

    // Non-ASCII Windows case-folding (U+00C4 'Ä' == U+00E4 'ä')
    CHECK(NormalizePathKey(L"C:\\Konfig\\\u00C4nderung\\settings.json") ==
          NormalizePathKey(L"c:/konfig/\u00E4nderung/SETTINGS.JSON"));

    CHECK(NormalizePathKey(NULL).empty());
    CHECK(NormalizePathKey(L"").empty());
}

static void Test_ScopedJsonFileBatch_PathAliasesSurviveCommit()
{
    auto f = WriteTempJson("{\"a\":\"init\",\"b\":\"init\",\"c\":\"init\"}");
    std::wstring dir = fs::path(f).parent_path().wstring();
    std::wstring name = fs::path(f).filename().wstring();

    std::wstring slashAlias = dir + L"/" + name;
    for (wchar_t& ch : slashAlias) { if (ch == L'\\') ch = L'/'; }
    std::wstring lexicalAlias = dir + L"\\.\\" + name;

    {
        ScopedJsonFileBatch batch(f.c_str());
        CHECK(SUCCEEDED(UpdateJsonFile(f.c_str(), L"$.a", L"one", 1 << FLAG_SETVALUE, -1, NULL, JSON_OPTION_DEFER_SCHEMA)));
        CHECK(SUCCEEDED(UpdateJsonFile(slashAlias.c_str(), L"$.b", L"two", 1 << FLAG_SETVALUE, -1, NULL, JSON_OPTION_DEFER_SCHEMA)));
        CHECK(SUCCEEDED(UpdateJsonFile(lexicalAlias.c_str(), L"$.c", L"three", 1 << FLAG_SETVALUE, -1, NULL, JSON_OPTION_DEFER_SCHEMA)));
        CHECK(SUCCEEDED(batch.Commit()));
    }

    json j = ReadJson(f);
    CHECK(j["a"].as<std::string>() == "one");
    CHECK(j["b"].as<std::string>() == "two");
    CHECK(j["c"].as<std::string>() == "three");
}

static void Test_TryJsonPathToJsonPointer_DeterministicAndNonDeterministic()
{
    std::string ptr;

    CHECK(TryJsonPathToJsonPointer("$.a.b.c", ptr) && ptr == "/a/b/c");
    CHECK(TryJsonPathToJsonPointer("$['a.b']['c/d']['e~f']", ptr) && ptr == "/a.b/c~1d/e~0f");
    CHECK(TryJsonPathToJsonPointer("$.items[0].name", ptr) && ptr == "/items/0/name");
    CHECK(TryJsonPathToJsonPointer("$[\"escaped\\\"key\"]", ptr) && ptr == "/escaped\"key");

    // Non-deterministic / unsupported paths must be rejected
    CHECK(!TryJsonPathToJsonPointer("$", ptr));
    CHECK(!TryJsonPathToJsonPointer("a.b", ptr));
    CHECK(!TryJsonPathToJsonPointer("$.a.*", ptr));
    CHECK(!TryJsonPathToJsonPointer("$..b", ptr));
    CHECK(!TryJsonPathToJsonPointer("$.items[?(@.id==1)].name", ptr));
    CHECK(!TryJsonPathToJsonPointer("$.items[0:2]", ptr));
    CHECK(!TryJsonPathToJsonPointer("$.items[0,1]", ptr));
    CHECK(!TryJsonPathToJsonPointer("$.items[-1]", ptr));
}

static void Test_SetValue_CreateIfMissing_UpsertsNestedAndRejectsWildcard()
{
    std::wstring path = WriteTempJson("{\"existing\": 1}");

    // Without CreateIfMissing, missing nested path fails
    HRESULT hr = UpdateJsonFile(path.c_str(), L"$.nested.deep.key", L"hello",
        (1 << FLAG_SETVALUE), -1, L"", 0, NULL);
    CHECK(FAILED(hr));

    // With CreateIfMissing, deterministic JSONPath creates intermediate objects and sets value
    hr = UpdateJsonFile(path.c_str(), L"$.nested.deep.key", L"hello",
        (1 << FLAG_SETVALUE) | (1 << FLAG_CREATEIFMISSING), -1, L"", 0, NULL);
    CHECK(SUCCEEDED(hr));

    // Bracket-quoted key with dot and slash also upserts cleanly
    hr = UpdateJsonFile(path.c_str(), L"$['a.b']['c/d']", L"42",
        (1 << FLAG_SETVALUE) | (1 << FLAG_CREATEIFMISSING), -1, L"", 0, NULL);
    CHECK(SUCCEEDED(hr));

    json out = ReadJson(path);
    CHECK(out["existing"].as<int>() == 1);
    CHECK(out["nested"]["deep"]["key"].as<std::string>() == "hello");
    CHECK(out["a.b"]["c/d"].as<int>() == 42);

    // Updating an existing path still works normally with CreateIfMissing set
    hr = UpdateJsonFile(path.c_str(), L"$.nested.deep.key", L"updated",
        (1 << FLAG_SETVALUE) | (1 << FLAG_CREATEIFMISSING), -1, L"", 0, NULL);
    CHECK(SUCCEEDED(hr));
    out = ReadJson(path);
    CHECK(out["nested"]["deep"]["key"].as<std::string>() == "updated");

    // Non-deterministic wildcard path still fails even with CreateIfMissing
    hr = UpdateJsonFile(path.c_str(), L"$.missing.*.key", L"nope",
        (1 << FLAG_SETVALUE) | (1 << FLAG_CREATEIFMISSING), -1, L"", 0, NULL);
    CHECK(FAILED(hr));

    RemoveFile(path);
}

static void Test_SetValue_CreateIfMissing_CreatesArraysAndRejectsOutOfBounds()
{
    std::wstring path = WriteTempJson("{\"scalar\":123}");

    // Creating $.items[0].name creates an actual JSON array (not {"0": ...})
    HRESULT hr = UpdateJsonFile(path.c_str(), L"$.items[0].name", L"first",
        (1 << FLAG_SETVALUE) | (1 << FLAG_CREATEIFMISSING), -1, L"", 0, NULL);
    CHECK(SUCCEEDED(hr));
    json j = ReadJson(path);
    CHECK(j["items"].is_array());
    CHECK(j["items"].size() == 1);
    CHECK(j["items"][0]["name"].as<std::string>() == "first");

    // Appending at index == size succeeds
    hr = UpdateJsonFile(path.c_str(), L"$.items[1].name", L"second",
        (1 << FLAG_SETVALUE) | (1 << FLAG_CREATEIFMISSING), -1, L"", 0, NULL);
    CHECK(SUCCEEDED(hr));
    j = ReadJson(path);
    CHECK(j["items"].size() == 2);
    CHECK(j["items"][1]["name"].as<std::string>() == "second");

    // Quoted numeric key stays an object key
    hr = UpdateJsonFile(path.c_str(), L"$['0']", L"zero-key",
        (1 << FLAG_SETVALUE) | (1 << FLAG_CREATEIFMISSING), -1, L"", 0, NULL);
    CHECK(SUCCEEDED(hr));
    j = ReadJson(path);
    CHECK(j["0"].as<std::string>() == "zero-key");

    // Out-of-bounds array index fails with E_INVALIDARG
    hr = UpdateJsonFile(path.c_str(), L"$.items[5].name", L"bad",
        (1 << FLAG_SETVALUE) | (1 << FLAG_CREATEIFMISSING), -1, L"", 0, NULL);
    CHECK(hr == E_INVALIDARG);

    // Traversing through a scalar fails with E_INVALIDARG
    hr = UpdateJsonFile(path.c_str(), L"$.scalar.child", L"bad",
        (1 << FLAG_SETVALUE) | (1 << FLAG_CREATEIFMISSING), -1, L"", 0, NULL);
    CHECK(hr == E_INVALIDARG);

    RemoveFile(path);
}

static void Test_MergeJson_RootPointer_WithExistenceGuards()
{
    std::wstring path = WriteTempJson("{\"a\":1}");
    JSON_OPERATION_TRACE trace;

    // OnlyIfExists on root pointer "/" must recognize the document root and apply the merge
    HRESULT hr = UpdateJsonFile(path.c_str(), L"/", L"{\"b\":2}",
        (1 << FLAG_MERGEJSON) | (1 << FLAG_ONLYIFEXISTS), -1, L"", 0, &trace);
    CHECK(SUCCEEDED(hr));
    CHECK(trace.outcome == "applied");
    json j = ReadJson(path);
    CHECK(j["a"].as<int>() == 1);
    CHECK(j["b"].as<int>() == 2);

    // OnlyIfNotExists on root pointer "/" must skip because the root exists
    hr = UpdateJsonFile(path.c_str(), L"/", L"{\"c\":3}",
        (1 << FLAG_MERGEJSON) | (1 << FLAG_ONLYIFNOTEXISTS), -1, L"", 0, &trace);
    CHECK(SUCCEEDED(hr));
    CHECK(trace.outcome == "skipped");
    CHECK(!ReadJson(path).contains("c"));

    RemoveFile(path);
}

static void WriteJUnit(const std::string& path)
{
    int failures = 0;
    for (const auto& r : g_results)
    {
        if (r.failed) ++failures;
    }

    std::ofstream os(path, std::ios::binary | std::ios::trunc);
    if (!os.is_open())
    {
        std::printf("WARN: could not write JUnit results to %s\n", path.c_str());
        return;
    }

    os << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    os << "<testsuites>\n";
    os << "  <testsuite name=\"jsonca\" tests=\"" << g_results.size() << "\" failures=\"" << failures << "\">\n";
    for (const auto& r : g_results)
    {
        os << "    <testcase classname=\"jsonca\" name=\"" << XmlEscape(r.name) << "\">";
        if (r.failed)
        {
            os << "\n      <failure message=\"" << XmlEscape(r.message) << "\"></failure>\n    ";
        }
        os << "</testcase>\n";
    }
    os << "  </testsuite>\n";
    os << "</testsuites>\n";
    os.close();
}

int main(int argc, char** argv)
{
    RunTest("SetValue_UpdatesExisting", Test_SetValue_UpdatesExisting);
    RunTest("CreatePointer_CreatesNestedPath", Test_CreatePointer_CreatesNestedPath);
    RunTest("DeleteValue_RemovesKey", Test_DeleteValue_RemovesKey);
    RunTest("AppendArray_AddsElement", Test_AppendArray_AddsElement);
    RunTest("InsertArray_AtIndex", Test_InsertArray_AtIndex);
    RunTest("OnlyIfExists_SkipsMissingPath", Test_OnlyIfExists_SkipsMissingPath);
    RunTest("OnlyIfExists_AppliesWhenPresent", Test_OnlyIfExists_AppliesWhenPresent);
    RunTest("SetValue_PreservesStringType", Test_SetValue_PreservesStringType);
    RunTest("SetValue_EscapesBackslashesInPaths", Test_SetValue_EscapesBackslashesInPaths);
    RunTest("CreatePointer_BackslashSequencesStayLiteral", Test_CreatePointer_BackslashSequencesStayLiteral);
    RunTest("SetValue_WritesTypedValueForNonStrings", Test_SetValue_WritesTypedValueForNonStrings);
    RunTest("CreatePointer_UpdatesExistingValue", Test_CreatePointer_UpdatesExistingValue);
    RunTest("CreatePointer_TypedValueForNewPath", Test_CreatePointer_TypedValueForNewPath);
    RunTest("OnlyIfExists_SkipsMissingFile", Test_OnlyIfExists_SkipsMissingFile);
    RunTest("RemoveArrayElement_ByValue", Test_RemoveArrayElement_ByValue);
    RunTest("DistinctArray_RemovesDuplicates", Test_DistinctArray_RemovesDuplicates);
    RunTest("Write_LeavesNoTempFile", Test_Write_LeavesNoTempFile);
    RunTest("Schema_ValidPasses_InvalidFails", Test_Schema_ValidPasses_InvalidFails);
    RunTest("Schema_EnforcesNestedKeywords", Test_Schema_EnforcesNestedKeywords);
    RunTest("Schema_BadSchemaFails", Test_Schema_BadSchemaFails);
    RunTest("Timing_InstallRow_RunsOnlyInInstallPhase", Test_Timing_InstallRow_RunsOnlyInInstallPhase);
    RunTest("Timing_UninstallRow_RunsOnlyInUninstallPhase", Test_Timing_UninstallRow_RunsOnlyInUninstallPhase);
    RunTest("Timing_BothRow_RunsInEachMatchingPhase", Test_Timing_BothRow_RunsInEachMatchingPhase);
    RunTest("Timing_NullColumn_MeansInstall", Test_Timing_NullColumn_MeansInstall);
    RunTest("Timing_UnchangedComponent_NeverRuns", Test_Timing_UnchangedComponent_NeverRuns);
    RunTest("DryRun_LeavesFileUntouched", Test_DryRun_LeavesFileUntouched);
    RunTest("DryRun_ReportsMissingFile", Test_DryRun_ReportsMissingFile);
    RunTest("Trace_CapturesBeforeAndAfter", Test_Trace_CapturesBeforeAndAfter);
    RunTest("DescribeJsonAtPath_Markers", Test_DescribeJsonAtPath_Markers);
    RunTest("TransformLog_AppendsEntries", Test_TransformLog_AppendsEntries);
    RunTest("ActionName_FromFlags", Test_ActionName_FromFlags);
    RunTest("Backup_CreatesOnceAndKeepsOriginal", Test_Backup_CreatesOnceAndKeepsOriginal);
    RunTest("Backup_DefaultSuffixAndMissingFile", Test_Backup_DefaultSuffixAndMissingFile);
    RunTest("Restore_PutsBackupBackAndRemovesIt", Test_Restore_PutsBackupBackAndRemovesIt);
    RunTest("ValueType_StringKeepsDigitsAsString", Test_ValueType_StringKeepsDigitsAsString);
    RunTest("ValueType_NumberWithCulture", Test_ValueType_NumberWithCulture);
    RunTest("ValueType_BooleanNullJson", Test_ValueType_BooleanNullJson);
    RunTest("ValueType_DateWithCulture", Test_ValueType_DateWithCulture);
    RunTest("ValueType_AppliesToArrayActions", Test_ValueType_AppliesToArrayActions);
    RunTest("Write_PreservesKeyOrder", Test_Write_PreservesKeyOrder);
    RunTest("Write_PreservesIndentAndLineEndings", Test_Write_PreservesIndentAndLineEndings);
    RunTest("Sensitive_MasksTraceAndWritesUnmaskedValue", Test_Sensitive_MasksTraceAndWritesUnmaskedValue);
    RunTest("Sensitive_DryRunMasksTraceAndLeavesFileUntouched", Test_Sensitive_DryRunMasksTraceAndLeavesFileUntouched);
    RunTest("Sensitive_WorksAcrossActions", Test_Sensitive_WorksAcrossActions);
    RunTest("Sensitive_MasksErrorAndValidationPaths", Test_Sensitive_MasksErrorAndValidationPaths);
    RunTest("OnlyIfNotExists_SkipsExistingPath", Test_OnlyIfNotExists_SkipsExistingPath);
    RunTest("OnlyIfNotExists_AppliesWhenMissing", Test_OnlyIfNotExists_AppliesWhenMissing);
    RunTest("Encoding_PreservesUtf8Bom", Test_Encoding_PreservesUtf8Bom);
    RunTest("Encoding_PreservesUtf16LeBom", Test_Encoding_PreservesUtf16LeBom);
    RunTest("Encoding_PreservesUtf16BeBom", Test_Encoding_PreservesUtf16BeBom);
    RunTest("LongPath_NormalizeAndModify", Test_LongPath_NormalizeAndModify);
    RunTest("TransientFileLockError_Classification", Test_TransientFileLockError_Classification);
    RunTest("WriteJsonOutput_RetriesTransientFileLock", Test_WriteJsonOutput_RetriesTransientFileLock);
    RunTest("MergeJson_RootAndNestedAndDeleteKey", Test_MergeJson_RootAndNestedAndDeleteKey);
    RunTest("MergeFile_AppliesOverlayAndHandlesMissingOverlay", Test_MergeFile_AppliesOverlayAndHandlesMissingOverlay);
    RunTest("AllowComments_StripsJsoncAndPreservesStrings", Test_AllowComments_StripsJsoncAndPreservesStrings);
    RunTest("CreateFile_InitializesMissingFileAndDryRunLeavesAbsent", Test_CreateFile_InitializesMissingFileAndDryRunLeavesAbsent);
    RunTest("MergeFile_MalformedOverlay_ReturnsInvalidArg", Test_MergeFile_MalformedOverlay_ReturnsInvalidArg);
    RunTest("ScopedJsonFileBatch_MultipleOpsSingleCommit_AndDiscard", Test_ScopedJsonFileBatch_MultipleOpsSingleCommit_AndDiscard);
    RunTest("MapJsonHresultToMsiError_AndSchemaInvalidData", Test_MapJsonHresultToMsiError_AndSchemaInvalidData);
    RunTest("UpdateJsonFile_MaskSnapshotsOption", Test_UpdateJsonFile_MaskSnapshotsOption);
    RunTest("NormalizePathKey_CanonicalizesCaseSeparatorsAndPrefixes", Test_NormalizePathKey_CanonicalizesCaseSeparatorsAndPrefixes);
    RunTest("ScopedJsonFileBatch_PathAliasesSurviveCommit", Test_ScopedJsonFileBatch_PathAliasesSurviveCommit);
    RunTest("TryJsonPathToJsonPointer_DeterministicAndNonDeterministic", Test_TryJsonPathToJsonPointer_DeterministicAndNonDeterministic);
    RunTest("SetValue_CreateIfMissing_UpsertsNestedAndRejectsWildcard", Test_SetValue_CreateIfMissing_UpsertsNestedAndRejectsWildcard);
    RunTest("SetValue_CreateIfMissing_CreatesArraysAndRejectsOutOfBounds", Test_SetValue_CreateIfMissing_CreatesArraysAndRejectsOutOfBounds);
    RunTest("MergeJson_RootPointer_WithExistenceGuards", Test_MergeJson_RootPointer_WithExistenceGuards);

    std::string out = (argc > 1) ? argv[1] : "cpp-tests.xml";
    WriteJUnit(out);

    std::printf("\njsonca unit tests: %d passed, %d failed (results: %s)\n", g_pass, g_fail, out.c_str());
    return g_fail == 0 ? 0 : 1;
}
