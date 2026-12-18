#pragma once
#include "stdafx.h"

#include <vector>

// Order-preserving JSON so a rewritten file keeps its keys where they were (jsoncons' default
// `json` sorts object members, which reorders every file it touches). The jsonpath, jsonpointer
// and jsonschema extensions are all templated on the document type, so they work unchanged.
using json = jsoncons::ojson;
namespace jsonpath = jsoncons::jsonpath;
namespace jsonpointer = jsoncons::jsonpointer;
using jsoncons::pretty_print;
using jsoncons::json_options;
namespace fs = std::filesystem;

// Custom action decoration for multi-architecture support (following WiX Toolset pattern)
#if defined(_M_AMD64)
#define JSON_CUSTOM_ACTION_DECORATION(f) L"Wix" f L"_X64"
#elif defined(_M_IX86)
#define JSON_CUSTOM_ACTION_DECORATION(f) L"Wix" f L"_X86"
#elif defined(_M_ARM64)
#define JSON_CUSTOM_ACTION_DECORATION(f) L"Wix" f L"_A64"
#else
#define JSON_CUSTOM_ACTION_DECORATION(f) f
#endif

// Cost for progress bar calculations
#define COST_JSONFILE 1000

enum eJsonFileQuery { jfqId = 1, jfqFile, jfqElementPath, jfqValue, jfqDefaultValue, jfqFlags, jfqComponent, jfqProperty, jfqCompAttributes, jfqIndex, jfqSchemaFile, jfqOn, jfqBackupSuffix, jfqValueType, jfqCulture, jfqCondition };

// Values of the WixJsonFile.On column (bits, so both = install | uninstall). A null column is
// treated as install, matching the compiler's default.
const int TIMING_INSTALL = 1;
const int TIMING_UNINSTALL = 2;

// The phase a scheduling custom action runs in.
enum eJsonPhase
{
    jpInstall,    // WixSchedJsonFile: after InstallFiles, rows of components being installed/repaired
    jpUninstall   // WixSchedJsonFileUninstall: before RemoveFiles, rows of components being uninstalled
};

// Decides whether a row runs in the given phase: its On column must include the phase and the
// component's state transition must match it. Pure (no MSI calls) so the unit tests cover it.
inline bool JsonRowRunsInPhase(int iOn, INSTALLSTATE isInstalled, INSTALLSTATE isAction, eJsonPhase phase)
{
    if (MSI_NULL_INTEGER == iOn)
    {
        iOn = TIMING_INSTALL;
    }

    if (jpUninstall == phase)
    {
        // WcaIsUninstalling: installed (local/source) and going absent/removed.
        bool fUninstalling = (INSTALLSTATE_ABSENT == isAction || INSTALLSTATE_REMOVED == isAction) &&
                             (INSTALLSTATE_LOCAL == isInstalled || INSTALLSTATE_SOURCE == isInstalled);
        return (iOn & TIMING_UNINSTALL) && fUninstalling;
    }

    // WcaIsInstalling: going local/source, or already local/source with no change requested (repair).
    bool fInstalling = INSTALLSTATE_LOCAL == isAction || INSTALLSTATE_SOURCE == isAction ||
                       (INSTALLSTATE_DEFAULT == isAction && (INSTALLSTATE_LOCAL == isInstalled || INSTALLSTATE_SOURCE == isInstalled));
    return (iOn & TIMING_INSTALL) && fInstalling;
}


// These are bit positions
const int FLAG_DELETEVALUE = 0;
const int FLAG_SETVALUE = 1;
const int FLAG_REPLACEJSONVALUE = 2;
const int FLAG_CREATEVALUE = 3;
const int FLAG_READVALUE = 4;
const int FLAG_APPENDARRAY = 5;
const int FLAG_INSERTARRAY = 6;
const int FLAG_REMOVEARRAYELEMENT = 7;
const int FLAG_VALIDATESCHEMA = 8;
const int FLAG_DISTINCTVALUES = 9;
const int FLAG_ONLYIFEXISTS = 10;
const int FLAG_CREATEBACKUP = 11;       // modifier: back the file up before its first modification
const int FLAG_RESTOREBACKUP = 12;      // modifier on authored rows: restore that backup on uninstall.
                                        // Alone, it marks a synthesized restore record in the deferred data.
const int FLAG_RAWVALUE = 13;           // modifier: Formatted="no" - Value is taken literally, not MSI-formatted
const int FLAG_SENSITIVE = 14;          // modifier: Sensitive="yes" - mask Value and before/after snapshots in logs
const int FLAG_ONLYIFNOTEXISTS = 15;    // modifier: OnlyIfNotExists="yes" - skip write when path already exists
const int FLAG_MERGEJSON = 16;          // action: mergeJson (RFC 7396 JSON Merge Patch from Value)
const int FLAG_MERGEFILE = 17;          // action: mergeFile (RFC 7396 JSON Merge Patch from file path in Value)
const int FLAG_ALLOWCOMMENTS = 18;      // modifier: AllowComments="yes" - strip // and /* */ comments and trailing commas on parse
const int FLAG_CREATEFILE = 19;         // modifier: CreateFile="yes" - initialize missing target file with {} (or []) before transform
const int FLAG_CREATEIFMISSING = 20;    // modifier: CreateIfMissing="yes" - create missing intermediate objects on deterministic setValue JSONPath
const int FLAG_FILESENSITIVE = 21;      // internal deferred flag: target file has a Sensitive="yes" row (including readValue/other phase), mask snapshots

const char* const JSON_SENSITIVE_MASK = "******";
const wchar_t* const JSON_SENSITIVE_MASK_W = L"******";

inline bool IsSensitiveFlags(__in int iFlags)
{
    return 0 != (iFlags & (1 << FLAG_SENSITIVE));
}

// Values of the WixJsonFile.ValueType column (JsonFile/@ValueType).
enum eJsonValueType { jvtAuto = 0, jvtString = 1, jvtNumber = 2, jvtBoolean = 3, jvtNull = 4, jvtJson = 5, jvtDate = 6 };

// These are bits
enum eXmlAction
{
    jaDeleteValue = 1,
    jaSetValue = 2,
    jaReplaceJsonValue = 4,
    jaCreateJsonPointerValue = 8,
    jaReadValue = 16,
    jaAppendArray = 32,
    jaInsertArray = 64,
    jaRemoveArrayElement = 128,
    jaDistinctValues = 512,
    jaMergeJson = 65536,
    jaMergeFile = 131072
    // Note: ValidateSchema (256), OnlyIfExists (1024), CreateBackup (2048), RestoreOnUninstall (4096),
    // RawValue (8192), Sensitive (16384), OnlyIfNotExists (32768), AllowComments (262144), CreateFile (524288) are modifiers.
};

#define msierrJsonFileFailedRead         25530
#define msierrJsonFileNotFound           25531
#define msierrJsonFileInvalidJson        25532
#define msierrJsonFilePathNotFound       25533
#define msierrJsonFileSchemaFailed       25534

template<typename T>
std::string ToString(const T& v)
{
    std::ostringstream ss;
    ss << v;
    return ss.str();
}

template<typename T>
T FromString(const std::string& str)
{
    std::istringstream ss(str);
    T ret;
    ss >> ret;
    return ret;
}

#define MAX_DARWIN_KEY 73
#define MAX_DARWIN_COLUMN 255

struct JSON_FILE_CHANGE
{
    WCHAR wzId[MAX_DARWIN_KEY];

    INSTALLSTATE isInstalled;
    INSTALLSTATE isAction;

    LPWSTR pwzFile;
    LPWSTR pwzElementPath;
    LPWSTR pwzValue;
    LPWSTR pwzDefaultValue;

    int iJsonFlags;
    int iCompAttributes;

    LPWSTR pwzProperty;
    int iIndex;
    LPWSTR pwzSchemaFile;
    int iOn;
    LPWSTR pwzBackupSuffix;
    int iValueType;
    LPWSTR pwzCulture;
    LPWSTR pwzCondition;

    JSON_FILE_CHANGE* pxfcPrev;
    JSON_FILE_CHANGE* pxfcNext;
};

HRESULT ReadJsonFileTable(
    __inout JSON_FILE_CHANGE** ppxfcHead,
    __inout JSON_FILE_CHANGE** ppxfcTail
);
void FreeJsonFileChangeList(
    __in JSON_FILE_CHANGE* pxfcHead
);
// Execution options, set from the JSONEXT_LOGLEVEL / JSONEXT_DRYRUN properties by the immediate
// scheduler and carried to the deferred action at the head of its CustomActionData.
const int JSON_OPTION_VERBOSE = 1;        // log the matched value before and after every operation
const int JSON_OPTION_DRYRUN = 2;         // log what would be done, write nothing
const int JSON_OPTION_HAS_SENSITIVE = 4;  // at least one scheduled record has FLAG_SENSITIVE
const int JSON_OPTION_MASK_SNAPSHOTS = 8; // mask before/after snapshots (file touched by a sensitive row)
const int JSON_OPTION_DEFER_SCHEMA = 16;  // caller will run schema validation once at end of file batch

// Explicit rollback operation types serialized in ExecJsonFileRollback CustomActionData.
const int JSON_ROLLBACK_RESTORE = 0;       // restore non-empty captured byte stream to file
const int JSON_ROLLBACK_DELETE = 1;        // delete newly-created file on rollback
const int JSON_ROLLBACK_RESTORE_EMPTY = 2; // restore 0-byte file on rollback (no stream)

// Maps an operation failure HRESULT to its localized MSI Error table ID (25531-25534), or 0 if generic.
inline UINT MapJsonHresultToMsiError(__in HRESULT hr)
{
    if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND))
    {
        return msierrJsonFileNotFound;
    }
    if (hr == E_INVALIDARG || hr == HRESULT_FROM_WIN32(ERROR_BAD_FORMAT))
    {
        return msierrJsonFileInvalidJson;
    }
    if (hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_OBJECT_NOT_FOUND))
    {
        return msierrJsonFilePathNotFound;
    }
    if (hr == HRESULT_FROM_WIN32(ERROR_INVALID_DATA))
    {
        return msierrJsonFileSchemaFailed;
    }
    return 0;
}

// What one operation did, for the verbose log and the transform log (JSONEXT_TRANSFORMLOG).
struct JSON_OPERATION_TRACE
{
    std::string before;   // serialized value(s) at ElementPath before the operation (see DescribeJsonAtPath)
    std::string after;    // ... and after it; empty when nothing was written
    std::string outcome;  // "applied", "skipped" (OnlyIfExists), "dry-run" or "failed"
    std::vector<std::string> schemaViolations; // formatted schema validation log lines, if any
};

HRESULT UpdateJsonFile(
    __in_z LPCWSTR wzFile,
    __in_z LPCWSTR wzElementPath,
    __in_z LPCWSTR wzValue,
    __in int iFlags,
    __in int iIndex,
    __in_z LPCWSTR wzSchemaFile,
    __in int iOptions = 0,
    __inout_opt JSON_OPERATION_TRACE* pTrace = NULL,
    __in int iValueType = jvtAuto,
    __in_z_opt LPCWSTR wzCulture = NULL
);

// Name of the action selected by the flags ("setValue", ...), or "unknown".
const char* JsonActionName(__in int iFlags);

// Serializes the value(s) currently at elementPath in wzFile (JSON Pointer when fPointer, else
// JSONPath): the JSON text of the match (an array of matches for JSONPath), or a bracketed marker
// such as "<file not found>", "<no match>" or "<not valid JSON>". Truncated to a log-friendly size.
std::string DescribeJsonAtPath(__in_z LPCWSTR wzFile, const std::string& elementPath, bool fPointer);

// Appends one entry to the JSON transform log (a JSON array file), creating the file if needed.
HRESULT AppendTransformLogEntry(__in_z LPCWSTR wzLogFile, const json& entry);

// CreateBackup / RestoreOnUninstall (JsonBackup.cpp). A null or empty suffix means ".wixbak".
std::wstring JsonBackupPath(__in_z LPCWSTR wzFile, __in_z_opt LPCWSTR wzSuffix);
// Copies the file to its backup unless the backup already exists (S_FALSE) or the file is missing (S_FALSE).
HRESULT BackupJsonFile(__in_z LPCWSTR wzFile, __in_z_opt LPCWSTR wzSuffix, __out_opt bool* pfCreated);
// Copies the backup back over the file and removes the backup; S_FALSE when there is no backup.
HRESULT RestoreJsonFileBackup(__in_z LPCWSTR wzFile, __in_z_opt LPCWSTR wzSuffix, __out_opt bool* pfRestored);
bool TryJsonPathToJsonPointer(const std::string& jsonPath, std::string& pointerOut);
HRESULT SetJsonPathValue(__in_z LPCWSTR wzFile, const std::string& sElementPath, __in_z LPCWSTR wzValue, bool createValue, int iValueType = jvtAuto, __in_z_opt LPCWSTR wzCulture = NULL, bool fSensitive = false, bool createIfMissing = false);
HRESULT SetJsonPathObject(__in_z LPCWSTR wzFile, const std::string& sElementPath, __in_z LPCWSTR wzValue, bool fSensitive = false);
HRESULT DeleteJsonPath(__in_z LPCWSTR wzFile, const std::string& sElementPath);
HRESULT AppendJsonArray(__in_z LPCWSTR wzFile, const std::string& sElementPath, __in_z LPCWSTR wzValue, int iValueType = jvtAuto, __in_z_opt LPCWSTR wzCulture = NULL, bool fSensitive = false);
HRESULT InsertJsonArray(__in_z LPCWSTR wzFile, const std::string& sElementPath, __in_z LPCWSTR wzValue, int iIndex, int iValueType = jvtAuto, __in_z_opt LPCWSTR wzCulture = NULL, bool fSensitive = false);
HRESULT RemoveJsonArrayElement(__in_z LPCWSTR wzFile, const std::string& sElementPath, __in_z LPCWSTR wzValue, int iValueType = jvtAuto, __in_z_opt LPCWSTR wzCulture = NULL, bool fSensitive = false);
HRESULT DistinctJsonArray(__in_z LPCWSTR wzFile, const std::string& sElementPath);
HRESULT ValidateJsonSchema(__in_z LPCWSTR wzFile, __in_z LPCWSTR wzSchemaFile, bool fSensitive = false, __out_opt std::vector<std::string>* pViolationLogs = NULL);

std::string GetLastErrorAsString();
HRESULT ReturnLastError(const std::string& action);

// Text encoding detected from a JSON file's BOM (JsonWrite.cpp).
enum eJsonEncoding
{
    jeUtf8 = 0,
    jeUtf8Bom = 1,
    jeUtf16Le = 2,
    jeUtf16Be = 3
};

// Formatting conventions of a JSON file, detected from its current content (JsonWrite.cpp).
struct JSON_FILE_FORMAT
{
    std::string indent;      // indentation unit: e.g. "\t", "  " or "    "
    bool crlf;               // CRLF line endings (else LF)
    bool trailingNewline;    // file ends with a newline
    eJsonEncoding encoding;  // original text encoding / BOM
};
std::wstring NormalizeWindowsPath(__in_z LPCWSTR wzPath);
std::wstring NormalizePathKey(__in_z LPCWSTR wzPath);
bool IsTransientFileLockError(DWORD dwError);
HRESULT ReadJsonTextUtf8(__in_z LPCWSTR wzFile, std::string& utf8Out, __out_opt eJsonEncoding* pEncoding = NULL);
std::string StripJsonCommentsAndTrailingCommas(const std::string& input);
HRESULT ReadJsonDocument(__in_z LPCWSTR wzFile, json& out, bool fAllowComments = false);

// Thread-local scope guard enabling JSONC comment/trailing-comma stripping inside ReadJsonDocument.
struct ScopedAllowJsonComments
{
    bool previous;
    explicit ScopedAllowJsonComments(bool enable);
    ~ScopedAllowJsonComments();
};

// RFC 7396 JSON Merge Patch (MergeJsonPath.cpp).
void ApplyJsonMergePatch(json& target, const json& patch);
HRESULT MergeJsonPath(const std::wstring& filePath, const std::string& elementPath, const std::string& patchJsonText, bool fAllowComments = false, bool fSensitive = false);
HRESULT MergeJsonFile(const std::wstring& filePath, const std::string& elementPath, const std::wstring& overlayFilePath, bool fAllowComments = false, bool fSensitive = false);

struct JsonFileBatchState;

// RAII per-file batching scope (JsonWrite.cpp): buffers reads/writes for a single target file in
// memory so multiple consecutive operations perform one parse and one atomic file replacement.
class ScopedJsonFileBatch
{
public:
    explicit ScopedJsonFileBatch(__in_z LPCWSTR wzFile);
    ~ScopedJsonFileBatch();
    ScopedJsonFileBatch(const ScopedJsonFileBatch&) = delete;
    ScopedJsonFileBatch& operator=(const ScopedJsonFileBatch&) = delete;

    HRESULT Commit();
    bool IsDirty() const;

private:
    JsonFileBatchState* m_pState;
};
JSON_FILE_FORMAT DetectJsonFileFormat(__in_z LPCWSTR wzFile);
std::string SerializeJson(const json& j, const JSON_FILE_FORMAT& format);
std::string EncodeJsonBytes(const std::string& utf8Text, eJsonEncoding encoding);

// Atomically serializes and writes a JSON document to a file (temp file + replace), keeping the
// existing file's indentation, line endings, trailing newline and encoding/BOM.
HRESULT WriteJsonOutput(__in_z LPCWSTR wzFile, const json& j);
// Converts an authored value to a typed JSON value; preserves string type when replacing a string.
json MakeJsonValue(const std::string& valueUtf8, const json* pExisting);
// ValueType-aware conversion (JsonValue.cpp): jvtAuto defers to MakeJsonValue, the other types
// convert strictly and return false with a message when the value does not fit.
bool ConvertAuthoredValue(const std::string& valueUtf8, int iValueType, __in_z_opt LPCWSTR wzCulture, const json* pExisting, json& out, std::string& error);
const char* JsonValueTypeName(int iValueType);

// Logs text verbatim at the standard level. WcaLog places the message in record field 0, which
// MSI formats: "[10]" there is a reference to (empty) record field 10 and vanishes from the log,
// and the "[\[]" escape does not survive either. Passing the text as field 1 of a "[1]" template
// inserts it untouched. Outside an MSI session (unit tests, jsoncli) there is nothing to log to.
// Optional test hook so unit tests can inspect JsonLogRaw output without an active MSI session.
inline std::vector<std::string>*& JsonLogRawSink()
{
    static std::vector<std::string>* pSink = NULL;
    return pSink;
}

inline void JsonLogRaw(const std::string& text)
{
    if (auto* pSink = JsonLogRawSink())
    {
        pSink->push_back(text);
    }
    if (!WcaIsInitialized())
    {
        return;
    }
    PMSIHANDLE hRec = ::MsiCreateRecord(1);
    if (!hRec)
    {
        return;
    }
    std::string tmpl = std::string(WcaGetLogName()) + ":  [1]";
    ::MsiRecordSetStringA(hRec, 0, tmpl.c_str());
    ::MsiRecordSetStringA(hRec, 1, text.c_str());
    WcaProcessMessage(INSTALLMESSAGE_INFO, hRec);
}

inline HRESULT WideToUtf8(__in_z LPCWSTR wzInput, std::string& value)
{
    value.clear();

    if (NULL == wzInput)
    {
        return E_INVALIDARG;
    }

    DWORD dwFlags = 0;
#ifdef WC_ERR_INVALID_CHARS
    dwFlags = WC_ERR_INVALID_CHARS;
#endif

    int cchRequired = ::WideCharToMultiByte(CP_UTF8, dwFlags, wzInput, -1, NULL, 0, NULL, NULL);
    if (cchRequired <= 0)
    {
        return HRESULT_FROM_WIN32(::GetLastError());
    }

    std::vector<char> utf8Buffer(cchRequired);

    int cchWritten = ::WideCharToMultiByte(CP_UTF8, dwFlags, wzInput, -1, utf8Buffer.data(), cchRequired, NULL, NULL);
    if (cchWritten <= 0)
    {
        return HRESULT_FROM_WIN32(::GetLastError());
    }

    value.assign(utf8Buffer.data(), static_cast<size_t>(cchWritten - 1)); // exclude null terminator

    return S_OK;
}

inline HRESULT Utf8ToWide(__in_z LPCSTR szInput, std::wstring& value)
{
    value.clear();

    if (NULL == szInput)
    {
        return E_INVALIDARG;
    }

    DWORD dwFlags = 0;
#ifdef MB_ERR_INVALID_CHARS
    dwFlags = MB_ERR_INVALID_CHARS;
#endif

    int cchRequired = ::MultiByteToWideChar(CP_UTF8, dwFlags, szInput, -1, NULL, 0);
    if (cchRequired <= 0)
    {
        return HRESULT_FROM_WIN32(::GetLastError());
    }

    std::vector<wchar_t> wideBuffer(cchRequired);

    int cchWritten = ::MultiByteToWideChar(CP_UTF8, dwFlags, szInput, -1, wideBuffer.data(), cchRequired);
    if (cchWritten <= 0)
    {
        return HRESULT_FROM_WIN32(::GetLastError());
    }

    value.assign(wideBuffer.data(), static_cast<size_t>(cchWritten - 1)); // exclude null terminator

    return S_OK;
}
