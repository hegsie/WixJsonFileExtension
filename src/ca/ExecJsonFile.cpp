#include "stdafx.h"
#include "JsonFile.h"
#include <algorithm>
#include <cwctype>
#include <set>
#include <vector>

namespace
{
struct DeferredJsonRecord
{
    int flags = 0;
    std::wstring file;
    std::wstring elementPath;
    std::wstring value;
    int index = -1;
    std::wstring schemaFile;
    std::wstring backupSuffix;
    int valueType = jvtAuto;
    std::wstring culture;
    bool isRestore = false;
};

static std::wstring NormalizeKey(const std::wstring& path)
{
    std::wstring key = NormalizeWindowsPath(path.c_str());
    std::transform(key.begin(), key.end(), key.begin(), [](wchar_t ch) { return static_cast<wchar_t>(::towlower(ch)); });
    return key;
}

static void EmitLocalizedMsiError(HRESULT hr, const std::wstring& file, const std::wstring& elementPath)
{
    UINT errId = MapJsonHresultToMsiError(hr);
    if (errId != 0)
    {
        WcaErrorMessage(errId, hr, INSTALLMESSAGE_ERROR | MB_OK, 2, file.c_str(), elementPath.c_str());
    }
}

static void WriteTransformLogRecord(
    LPCWSTR wzTransformLog,
    LPCWSTR wzPhase,
    const DeferredJsonRecord& rec,
    const JSON_OPERATION_TRACE& trace,
    const std::string& backupNote,
    HRESULT hr)
{
    try
    {
        std::string fileUtf8, pathUtf8, valueUtf8, schemaUtf8, phaseUtf8;
        WideToUtf8(rec.file.c_str(), fileUtf8);
        WideToUtf8(rec.elementPath.c_str(), pathUtf8);
        WideToUtf8(rec.value.c_str(), valueUtf8);
        WideToUtf8(rec.schemaFile.c_str(), schemaUtf8);
        WideToUtf8(wzPhase ? wzPhase : L"", phaseUtf8);

        auto snapshot = [](const std::string& text) -> json
        {
            try { return json::parse(text); }
            catch (const std::exception&) { return json(text); }
        };

        SYSTEMTIME st;
        ::GetSystemTime(&st);
        char szTime[32];
        ::StringCchPrintfA(szTime, std::size(szTime), "%04u-%02u-%02uT%02u:%02u:%02uZ",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

        char szHr[16];
        ::StringCchPrintfA(szHr, std::size(szHr), "0x%08X", static_cast<unsigned int>(hr));

        json entry;
        entry["timestamp"] = std::string(szTime);
        entry["phase"] = phaseUtf8;
        entry["file"] = fileUtf8;
        entry["action"] = rec.isRestore ? "restoreBackup" : JsonActionName(rec.flags);
        entry["elementPath"] = pathUtf8;
        entry["value"] = IsSensitiveFlags(rec.flags) ? std::string(JSON_SENSITIVE_MASK) : valueUtf8;
        entry["index"] = rec.index;
        entry["flags"] = rec.flags;
        if (jvtAuto != rec.valueType) { entry["valueType"] = JsonValueTypeName(rec.valueType); }
        if (!rec.culture.empty()) { std::string cultureUtf8; WideToUtf8(rec.culture.c_str(), cultureUtf8); entry["culture"] = cultureUtf8; }
        if (!schemaUtf8.empty()) { entry["schemaFile"] = schemaUtf8; }
        if (!backupNote.empty()) { entry["backup"] = backupNote; }
        entry["outcome"] = trace.outcome;
        entry["hresult"] = std::string(szHr);
        entry["before"] = snapshot(trace.before);
        if (!trace.after.empty()) { entry["after"] = snapshot(trace.after); }

        HRESULT hrLog = AppendTransformLogEntry(wzTransformLog, entry);
        if (FAILED(hrLog))
        {
            WcaLog(LOGMSG_STANDARD, "WixJsonFile: Warning - could not write transform log '%ls' (hr=0x%08X); continuing", wzTransformLog, static_cast<unsigned int>(hrLog));
        }
    }
    catch (const std::exception& e)
    {
        WcaLog(LOGMSG_STANDARD, "WixJsonFile: Warning - transform log entry failed: %s; continuing", e.what());
    }
}
}

/******************************************************************
 * ExecJsonFile - entry point for JsonFile Custom Action
 *****************************************************************/
extern "C" UINT WINAPI ExecJsonFile(
    __in MSIHANDLE hInstall)
{
    HRESULT hr = S_OK;

    LPWSTR pwzCustomActionData = NULL;
    LPWSTR pwz = NULL;

    LPWSTR sczFile = NULL;
    LPWSTR sczElementPath = NULL;
    LPWSTR sczValue = NULL;
    LPWSTR sczSchemaFile = NULL;
    LPWSTR sczPhase = NULL;
    LPWSTR sczTransformLog = NULL;
    LPWSTR sczBackupSuffix = NULL;
    LPWSTR sczCulture = NULL;
    int iValueType = jvtAuto;

    // Files backed up in this action (CreateBackup applies once per file per transaction),
    // buffered deferred records for per-file batching, and files touched by sensitive rows.
    std::set<std::wstring> backedUp;
    std::set<std::wstring> sensitiveFiles;
    std::vector<DeferredJsonRecord> records;

    int iFlags = 0;
    int iIndex = -1;
    int iOptions = 0;
    bool fTransformLog = false;   // declared before the first ExitOnFailure: LExit is in its scope

    hr = WcaInitialize(hInstall, "ExecJsonFile");
    ExitOnFailure(hr, "WixJsonFile: Failed to initialize ExecJsonFile")

    hr = WcaGetProperty(L"CustomActionData", &pwzCustomActionData);
    ExitOnFailure(hr, "WixJsonFile: Failed to get CustomActionData")

    pwz = pwzCustomActionData;

    // Header written by the scheduler: options, phase, transform log path.
    hr = WcaReadIntegerFromCaData(&pwz, &iOptions);
    ExitOnFailure(hr, "WixJsonFile: Failed to read options from custom action data")
    if (iOptions & JSON_OPTION_HAS_SENSITIVE)
    {
        WcaLog(LOGMSG_TRACEONLY, "WixJsonFile: CustomActionData: <redacted>");
    }
    else
    {
        WcaLog(LOGMSG_TRACEONLY, "WixJsonFile: CustomActionData: %ls", pwzCustomActionData);
    }
    hr = WcaReadStringFromCaData(&pwz, &sczPhase);
    ExitOnFailure(hr, "WixJsonFile: Failed to read phase from custom action data")
    hr = WcaReadStringFromCaData(&pwz, &sczTransformLog);
    ExitOnFailure(hr, "WixJsonFile: Failed to read transform log path from custom action data")

    fTransformLog = sczTransformLog && *sczTransformLog;
    if (iOptions & JSON_OPTION_DRYRUN)
    {
        WcaLog(LOGMSG_STANDARD, "WixJsonFile: DRY RUN (%ls phase) - no JSON file will be modified", sczPhase);
    }

    // Parse all deferred records upfront so consecutive write operations on the same file can be
    // batched into one parse, one unique-schema validation pass, and one atomic write.
    while (pwz && *pwz)
    {
        hr = WcaReadIntegerFromCaData(&pwz, &iFlags);
        ExitOnFailure(hr, "WixJsonFile: Failed to get Flags for WixJsonFile")

        hr = WcaReadStringFromCaData(&pwz, &sczFile);
        ExitOnFailure(hr, "WixJsonFile: Failed to read file name from custom action data")

        hr = WcaReadStringFromCaData(&pwz, &sczElementPath);
        ExitOnFailure(hr, "WixJsonFile: Failed to get ElementPath for file '%ls'", sczFile)

        hr = WcaReadStringFromCaData(&pwz, &sczValue);
        ExitOnFailure(hr, "WixJsonFile: Failed to process CustomActionData for file '%ls'", sczFile)

        hr = WcaReadIntegerFromCaData(&pwz, &iIndex);
        ExitOnFailure(hr, "WixJsonFile: Failed to get Index for WixJsonFile")

        hr = WcaReadStringFromCaData(&pwz, &sczSchemaFile);
        ExitOnFailure(hr, "WixJsonFile: Failed to get SchemaFile for WixJsonFile")

        hr = WcaReadStringFromCaData(&pwz, &sczBackupSuffix);
        ExitOnFailure(hr, "WixJsonFile: Failed to get BackupSuffix for WixJsonFile")

        hr = WcaReadIntegerFromCaData(&pwz, &iValueType);
        ExitOnFailure(hr, "WixJsonFile: Failed to get ValueType for WixJsonFile")

        hr = WcaReadStringFromCaData(&pwz, &sczCulture);
        ExitOnFailure(hr, "WixJsonFile: Failed to get Culture for WixJsonFile")

        DeferredJsonRecord rec;
        rec.flags = iFlags;
        rec.file = sczFile ? sczFile : L"";
        rec.elementPath = sczElementPath ? sczElementPath : L"";
        rec.value = sczValue ? sczValue : L"";
        rec.index = iIndex;
        rec.schemaFile = sczSchemaFile ? sczSchemaFile : L"";
        rec.backupSuffix = sczBackupSuffix ? sczBackupSuffix : L"";
        rec.valueType = iValueType;
        rec.culture = sczCulture ? sczCulture : L"";
        rec.isRestore = 0 != (iFlags & (1 << FLAG_RESTOREBACKUP)) && 0 == (iFlags & ((1 << FLAG_RESTOREBACKUP) - 1));

        if ((IsSensitiveFlags(rec.flags) || 0 != (rec.flags & (1 << FLAG_FILESENSITIVE))) && !rec.file.empty())
        {
            sensitiveFiles.insert(NormalizeKey(rec.file));
        }
        records.push_back(std::move(rec));
    }

    for (size_t i = 0; i < records.size(); )
    {
        const DeferredJsonRecord& first = records[i];
        std::wstring firstKey = NormalizeKey(first.file);
        const bool fFileSensitive = sensitiveFiles.count(firstKey) > 0;

        if (first.isRestore)
        {
            WcaLog(LOGMSG_STANDARD, "WixJsonFile: Configuring JSON file: %ls (flags=%d)", first.file.c_str(), first.flags);
            JSON_OPERATION_TRACE trace;
            const bool fSensitiveRestore = IsSensitiveFlags(first.flags) || fFileSensitive;
            trace.before = fSensitiveRestore ? std::string(JSON_SENSITIVE_MASK) : DescribeJsonAtPath(first.file.c_str(), "$", false);
            if (iOptions & JSON_OPTION_DRYRUN)
            {
                WcaLog(LOGMSG_STANDARD, "WixJsonFile: DRY RUN - would restore '%ls' from '%ls'",
                    first.file.c_str(), JsonBackupPath(first.file.c_str(), first.backupSuffix.c_str()).c_str());
                trace.outcome = "dry-run";
                hr = S_OK;
            }
            else
            {
                bool fRestored = false;
                hr = RestoreJsonFileBackup(first.file.c_str(), first.backupSuffix.c_str(), &fRestored);
                trace.outcome = FAILED(hr) ? "failed" : (fRestored ? "applied" : "skipped");
                trace.after = fSensitiveRestore ? std::string(JSON_SENSITIVE_MASK) : DescribeJsonAtPath(first.file.c_str(), "$", false);
            }

            if (fTransformLog)
            {
                WriteTransformLogRecord(sczTransformLog, sczPhase, first, trace, "", hr);
            }
            if (FAILED(hr))
            {
                EmitLocalizedMsiError(hr, first.file, first.elementPath);
                ExitOnFailure(hr, "WixJsonFile: Failed while restoring file '%ls' from its backup", first.file.c_str())
            }
            ++i;
            continue;
        }

        // Find maximal consecutive run of non-restore write records targeting the same file.
        size_t runEnd = i + 1;
        if (!(iOptions & JSON_OPTION_DRYRUN))
        {
            while (runEnd < records.size() && !records[runEnd].isRestore && NormalizeKey(records[runEnd].file) == firstKey)
            {
                ++runEnd;
            }
        }

        const bool fBatched = (runEnd - i) > 1;
        const int baseRecOptions = iOptions | (fFileSensitive ? JSON_OPTION_MASK_SNAPSHOTS : 0);

        if (!fBatched)
        {
            WcaLog(LOGMSG_STANDARD, "WixJsonFile: Configuring JSON file: %ls (flags=%d)", first.file.c_str(), first.flags);
            JSON_OPERATION_TRACE trace;
            std::string backupNote;

            if ((first.flags & (1 << FLAG_CREATEBACKUP)) && !(iOptions & JSON_OPTION_DRYRUN) && backedUp.insert(firstKey).second)
            {
                bool fCreated = false;
                hr = BackupJsonFile(first.file.c_str(), first.backupSuffix.c_str(), &fCreated);
                if (SUCCEEDED(hr))
                {
                    std::string backupUtf8;
                    WideToUtf8(JsonBackupPath(first.file.c_str(), first.backupSuffix.c_str()).c_str(), backupUtf8);
                    backupNote = fCreated ? backupUtf8 : "";
                    hr = S_OK;
                }
            }

            if (SUCCEEDED(hr))
            {
                hr = UpdateJsonFile(first.file.c_str(), first.elementPath.c_str(), first.value.c_str(),
                    first.flags, first.index, first.schemaFile.c_str(), baseRecOptions,
                    fTransformLog ? &trace : NULL, first.valueType, first.culture.c_str());
            }
            else
            {
                trace.outcome = "failed";
            }

            if (fTransformLog)
            {
                WriteTransformLogRecord(sczTransformLog, sczPhase, first, trace, backupNote, hr);
            }
            if (FAILED(hr))
            {
                EmitLocalizedMsiError(hr, first.file, first.elementPath);
                ExitOnFailure(hr, "WixJsonFile: Failed while updating file '%ls' at path '%ls'", first.file.c_str(), first.elementPath.c_str())
            }
            ++i;
            continue;
        }

        // Batched execution: read once, apply all consecutive rows for this file in memory,
        // validate each unique schema once, and commit once atomically.
        WcaLog(LOGMSG_VERBOSE, "WixJsonFile: Batching %u consecutive operations for file '%ls'",
            static_cast<unsigned int>(runEnd - i), first.file.c_str());

        std::string batchBackupNote;
        for (size_t j = i; j < runEnd; ++j)
        {
            if ((records[j].flags & (1 << FLAG_CREATEBACKUP)) && backedUp.insert(firstKey).second)
            {
                bool fCreated = false;
                hr = BackupJsonFile(first.file.c_str(), records[j].backupSuffix.c_str(), &fCreated);
                if (FAILED(hr))
                {
                    if (fTransformLog)
                    {
                        JSON_OPERATION_TRACE trace;
                        trace.outcome = "failed";
                        WriteTransformLogRecord(sczTransformLog, sczPhase, records[j], trace, "", hr);
                    }
                    EmitLocalizedMsiError(hr, first.file, records[j].elementPath);
                    ExitOnFailure(hr, "WixJsonFile: Failed while backing up file '%ls'", first.file.c_str())
                }
                if (fCreated)
                {
                    WideToUtf8(JsonBackupPath(first.file.c_str(), records[j].backupSuffix.c_str()).c_str(), batchBackupNote);
                }
                break;
            }
        }

        {
            ScopedJsonFileBatch batch(first.file.c_str());
            std::vector<std::wstring> uniqueSchemas;
            std::set<std::wstring> seenSchemas;
            std::wstring failedPath;

            for (size_t j = i; j < runEnd; ++j)
            {
                const DeferredJsonRecord& rec = records[j];
                WcaLog(LOGMSG_STANDARD, "WixJsonFile: Configuring JSON file: %ls (flags=%d)", rec.file.c_str(), rec.flags);
                JSON_OPERATION_TRACE trace;

                hr = UpdateJsonFile(rec.file.c_str(), rec.elementPath.c_str(), rec.value.c_str(),
                    rec.flags, rec.index, rec.schemaFile.c_str(), baseRecOptions | JSON_OPTION_DEFER_SCHEMA,
                    fTransformLog ? &trace : NULL, rec.valueType, rec.culture.c_str());

                if (fTransformLog)
                {
                    WriteTransformLogRecord(sczTransformLog, sczPhase, rec, trace, (j == i) ? batchBackupNote : "", hr);
                }

                if (FAILED(hr))
                {
                    failedPath = rec.elementPath;
                    break;
                }

                if ((rec.flags & (1 << FLAG_VALIDATESCHEMA)) && !rec.schemaFile.empty())
                {
                    std::wstring schemaKey = NormalizeKey(rec.schemaFile);
                    if (seenSchemas.insert(schemaKey).second)
                    {
                        uniqueSchemas.push_back(rec.schemaFile);
                    }
                }
            }

            if (SUCCEEDED(hr) && batch.IsDirty())
            {
                for (const std::wstring& schema : uniqueSchemas)
                {
                    WcaLog(LOGMSG_VERBOSE, "Validating batched JSON against schema: %ls", schema.c_str());
                    hr = ValidateJsonSchema(first.file.c_str(), schema.c_str(), fFileSensitive);
                    if (FAILED(hr))
                    {
                        WcaLog(LOGMSG_STANDARD, "Schema validation failed");
                        failedPath = schema;
                        break;
                    }
                }
            }

            if (SUCCEEDED(hr))
            {
                hr = batch.Commit();
            }

            if (FAILED(hr))
            {
                EmitLocalizedMsiError(hr, first.file, failedPath);
                ExitOnFailure(hr, "WixJsonFile: Failed while updating file '%ls' at path '%ls'", first.file.c_str(), failedPath.c_str())
            }
        }

        i = runEnd;
    }

LExit:
    ReleaseStr(pwzCustomActionData)
    ReleaseStr(sczFile)
    ReleaseStr(sczElementPath)
    ReleaseStr(sczValue)
    ReleaseStr(sczSchemaFile)
    ReleaseStr(sczPhase)
    ReleaseStr(sczTransformLog)
    ReleaseStr(sczBackupSuffix)
    ReleaseStr(sczCulture)

    DWORD er = SUCCEEDED(hr) ? ERROR_SUCCESS : ERROR_INSTALL_FAILURE;
    return WcaFinalize(er);
}
