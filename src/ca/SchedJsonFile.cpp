#include "stdafx.h"
#include "JsonFile.h"
#include <algorithm>
#include <cwctype>
#include <map>
#include <set>

static std::wstring NormalizeSchedulerPathKey(LPCWSTR wzPath)
{
    std::wstring key = NormalizeWindowsPath(wzPath ? wzPath : L"");
    std::transform(key.begin(), key.end(), key.begin(), [](wchar_t ch) { return static_cast<wchar_t>(::towlower(ch)); });
    return key;
}

static bool EvaluateJsonRowCondition(
    __in MSIHANDLE hInstall,
    __in_z_opt LPCWSTR wzCondition,
    __in_z LPCWSTR wzId
    )
{
    if (NULL == wzCondition || L'\0' == *wzCondition)
    {
        return true;
    }

    MSICONDITION cond = ::MsiEvaluateConditionW(hInstall, wzCondition);
    if (MSICONDITION_FALSE == cond)
    {
        WcaLog(LOGMSG_VERBOSE, "WixJsonFile: Skipping row '%ls' because Condition '%ls' evaluated to false", wzId, wzCondition);
        return false;
    }
    if (MSICONDITION_ERROR == cond)
    {
        WcaLog(LOGMSG_STANDARD, "WixJsonFile: Warning - Condition '%ls' on row '%ls' failed to evaluate; skipping row", wzCondition, wzId);
        return false;
    }
    return true;
}

// Schedules rollback for a file using explicit action types (JSON_ROLLBACK_RESTORE,
// JSON_ROLLBACK_DELETE, JSON_ROLLBACK_RESTORE_EMPTY). Never passes NULL/0 to WcaWriteStreamToCaData.
static HRESULT ScheduleFileRollback(
    __in LPCWSTR wzFile,
    __inout LPWSTR* ppwzRollbackCustomActionData,
    __in bool fDeleteIfMissing = false
    )
{
    HRESULT hr = S_OK;
    LPBYTE pbData = NULL;
    SIZE_T cbData = 0;

    std::wstring normFile = NormalizeWindowsPath(wzFile);
    if (FileExistsEx(normFile.c_str(), NULL))
    {
        hr = FileRead(&pbData, &cbData, normFile.c_str());
        ExitOnFailure(hr, "failed to read file for rollback: %ls", wzFile);

        if (cbData > 0)
        {
            hr = WcaWriteIntegerToCaData(JSON_ROLLBACK_RESTORE, ppwzRollbackCustomActionData);
            ExitOnFailure(hr, "failed to write rollback restore action to custom action data: %ls", wzFile);

            hr = WcaWriteStringToCaData(wzFile, ppwzRollbackCustomActionData);
            ExitOnFailure(hr, "failed to write file name to rollback custom action data: %ls", wzFile);

            hr = WcaWriteStreamToCaData(pbData, cbData, ppwzRollbackCustomActionData);
            ExitOnFailure(hr, "failed to write file contents to rollback custom action data");
        }
        else
        {
            hr = WcaWriteIntegerToCaData(JSON_ROLLBACK_RESTORE_EMPTY, ppwzRollbackCustomActionData);
            ExitOnFailure(hr, "failed to write rollback empty-restore action to custom action data: %ls", wzFile);

            hr = WcaWriteStringToCaData(wzFile, ppwzRollbackCustomActionData);
            ExitOnFailure(hr, "failed to write file name to rollback custom action data: %ls", wzFile);
        }

        WcaLog(LOGMSG_VERBOSE, "Scheduled rollback for file: %ls", wzFile);
    }
    else if (fDeleteIfMissing)
    {
        hr = WcaWriteIntegerToCaData(JSON_ROLLBACK_DELETE, ppwzRollbackCustomActionData);
        ExitOnFailure(hr, "failed to write rollback delete action to custom action data: %ls", wzFile);

        hr = WcaWriteStringToCaData(wzFile, ppwzRollbackCustomActionData);
        ExitOnFailure(hr, "failed to write file name for delete-on-rollback: %ls", wzFile);

        WcaLog(LOGMSG_VERBOSE, "Scheduled delete-on-rollback for file: %ls", wzFile);
    }

LExit:
    ReleaseMem(pbData);
    return hr;
}

/******************************************************************
 SchedJsonFileCore - shared body of the two scheduling custom actions.

 Walks the WixJsonFile table and queues, for the deferred ExecJsonFile
 action, every write row whose On timing and component state match the
 phase this scheduler runs in (see JsonRowRunsInPhase), capturing each
 target file for ExecJsonFileRollback first.
********************************************************************/
static UINT SchedJsonFileCore(
    __in MSIHANDLE hInstall,
    __in_z LPCSTR szLogName,
    __in eJsonPhase phase
)
{
    HRESULT hr = S_OK;
    UINT er = ERROR_SUCCESS;

    // Files whose pre-transaction content has been captured for rollback (each once), the
    // files to back up before their first modification (file -> suffix), files with any
    // CreateFile="yes" row in this phase, files touched by any Sensitive="yes" row, and
    // rows whose optional MSI Condition evaluated to true.
    std::set<std::wstring> capturedFiles;
    std::map<std::wstring, std::wstring> backupFiles;
    std::set<std::wstring> createFiles;
    std::set<std::wstring> sensitiveFiles;
    std::set<const JSON_FILE_CHANGE*> activeRows;

    PMSIHANDLE hView = NULL;
    PMSIHANDLE hRec = NULL;

    JSON_FILE_CHANGE* pxfcHead = NULL;
    JSON_FILE_CHANGE* pxfcTail = NULL;
    JSON_FILE_CHANGE* pxfc = NULL;

    LPWSTR pwzCustomActionData = NULL;
    LPWSTR pwzRollbackCustomActionData = NULL;

    DWORD cFiles = 0;
    DWORD cUniqueFiles = 0;
    BOOL fScheduledRollback = FALSE;

    LPWSTR pwzProperty = NULL;
    LPWSTR pwzTransformLog = NULL;
    int iOptions = 0;

    // initialize
    hr = WcaInitialize(hInstall, szLogName);
    ExitOnFailure(hr, "failed to initialize")

    // Diagnostic switches, public properties so they can be set on the msiexec command line:
    //   JSONEXT_LOGLEVEL=verbose   log the value at every ElementPath before and after each operation
    //   JSONEXT_DRYRUN=1           log every operation but write nothing (no rollback is scheduled either)
    //   JSONEXT_TRANSFORMLOG=path  append a JSON record of every operation to this file
    // They are read here, in the immediate phase, and passed to the deferred action in the
    // CustomActionData header because deferred actions cannot read properties.
    hr = WcaGetProperty(L"JSONEXT_LOGLEVEL", &pwzProperty);
    ExitOnFailure(hr, "failed to get JSONEXT_LOGLEVEL property")
    if (pwzProperty && 0 == _wcsicmp(pwzProperty, L"verbose"))
    {
        iOptions |= JSON_OPTION_VERBOSE;
    }

    // A verbose MSI log (/l*v, or MsiLogging with 'v') gets the snapshots too. Decided here
    // because the deferred action cannot read properties.
    hr = WcaGetProperty(L"MsiLogging", &pwzProperty);
    ExitOnFailure(hr, "failed to get MsiLogging property")
    if (pwzProperty && (wcschr(pwzProperty, L'v') || wcschr(pwzProperty, L'V')))
    {
        iOptions |= JSON_OPTION_VERBOSE;
    }

    hr = WcaGetProperty(L"JSONEXT_DRYRUN", &pwzProperty);
    ExitOnFailure(hr, "failed to get JSONEXT_DRYRUN property")
    if (pwzProperty && *pwzProperty &&
        (0 == _wcsicmp(pwzProperty, L"1") || 0 == _wcsicmp(pwzProperty, L"yes") || 0 == _wcsicmp(pwzProperty, L"true")))
    {
        iOptions |= JSON_OPTION_DRYRUN;
        WcaLog(LOGMSG_STANDARD, "WixJsonFile: JSONEXT_DRYRUN is set - JSON operations will be logged but not applied");
    }

    hr = WcaGetProperty(L"JSONEXT_TRANSFORMLOG", &pwzTransformLog);
    ExitOnFailure(hr, "failed to get JSONEXT_TRANSFORMLOG property")
    if (pwzTransformLog && *pwzTransformLog)
    {
        WcaLog(LOGMSG_STANDARD, "WixJsonFile: Transform log: %ls", pwzTransformLog);
    }

    hr = ReadJsonFileTable(&pxfcHead, &pxfcTail);
    if (S_FALSE == hr)
    {
        WcaLog(LOGMSG_VERBOSE, "Skipping %s because WixJsonFile table not present", szLogName);
        ExitFunction1(hr = S_OK)
    }

    MessageExitOnFailure(hr, msierrJsonFileFailedRead, "failed to read WixJsonFile table")

    WcaLog(LOGMSG_VERBOSE, "Finished reading WixJsonFile table (%s phase)", jpUninstall == phase ? "uninstall" : "install");

    // Evaluate each row's optional MSI Condition once up front so every pass below (sensitive,
    // CreateFile, RestoreOnUninstall, CreateBackup, and scheduling) honours it consistently.
    for (pxfc = pxfcHead; pxfc; pxfc = pxfc->pxfcNext)
    {
        if (EvaluateJsonRowCondition(hInstall, pxfc->pwzCondition, pxfc->wzId))
        {
            activeRows.insert(pxfc);
        }
    }

    // Track files that have any sensitive row (including readValue or inactive/other-phase rows)
    // so RestoreOnUninstall and neighboring writes on that file mask before/after snapshots.
    for (pxfc = pxfcHead; pxfc; pxfc = pxfc->pxfcNext)
    {
        std::bitset<32> flags(pxfc->iJsonFlags);
        if (flags.test(FLAG_SENSITIVE))
        {
            sensitiveFiles.insert(NormalizeSchedulerPathKey(pxfc->pwzFile));
        }
    }

    for (pxfc = pxfcHead; pxfc; pxfc = pxfc->pxfcNext)
    {
        std::bitset<32> flags(pxfc->iJsonFlags);
        if (activeRows.count(pxfc) && !flags.test(FLAG_READVALUE) &&
            JsonRowRunsInPhase(pxfc->iOn, pxfc->isInstalled, pxfc->isAction, phase) &&
            sensitiveFiles.count(NormalizeSchedulerPathKey(pxfc->pwzFile)))
        {
            iOptions |= JSON_OPTION_HAS_SENSITIVE;
            break;
        }
    }

    // Collect every file where any active in-phase write row has CreateFile="yes" so rollback
    // deletes newly created files even when CreateFile="yes" is on a later row for that file.
    for (pxfc = pxfcHead; pxfc; pxfc = pxfc->pxfcNext)
    {
        std::bitset<32> flags(pxfc->iJsonFlags);
        if (activeRows.count(pxfc) && flags.test(FLAG_CREATEFILE) && !flags.test(FLAG_READVALUE) &&
            JsonRowRunsInPhase(pxfc->iOn, pxfc->isInstalled, pxfc->isAction, phase))
        {
            createFiles.insert(NormalizeSchedulerPathKey(pxfc->pwzFile));
        }
    }

    if (jpUninstall == phase && !(iOptions & JSON_OPTION_HAS_SENSITIVE))
    {
        for (pxfc = pxfcHead; pxfc; pxfc = pxfc->pxfcNext)
        {
            std::bitset<32> flags(pxfc->iJsonFlags);
            // Do not gate RestoreOnUninstall by activeRows: install-time Condition properties
            // (e.g. ENV=prod, NOT Installed) are often false at uninstall, and RestoreJsonFileBackup
            // safely returns S_FALSE when no backup was created.
            if (flags.test(FLAG_RESTOREBACKUP) &&
                JsonRowRunsInPhase(TIMING_UNINSTALL, pxfc->isInstalled, pxfc->isAction, jpUninstall) &&
                sensitiveFiles.count(NormalizeSchedulerPathKey(pxfc->pwzFile)))
            {
                iOptions |= JSON_OPTION_HAS_SENSITIVE;
                break;
            }
        }
    }

    // CustomActionData header: options, phase, transform log path. The records follow.
    hr = WcaWriteIntegerToCaData(iOptions, &pwzCustomActionData);
    ExitOnFailure(hr, "failed to write options to custom action data")
    hr = WcaWriteStringToCaData(jpUninstall == phase ? L"uninstall" : L"install", &pwzCustomActionData);
    ExitOnFailure(hr, "failed to write phase to custom action data")
    hr = WcaWriteStringToCaData(pwzTransformLog ? pwzTransformLog : L"", &pwzCustomActionData);
    ExitOnFailure(hr, "failed to write transform log path to custom action data")

    // Uninstall phase, first: RestoreOnUninstall. Every file that any row of a component being
    // uninstalled asks to restore gets one synthesized "restore" record, ahead of all other records,
    // so the file is back to its pre-product state before any On="uninstall" modifications of it
    // run. The restore is independent of the rows' own On timing and install-time Condition.
    if (jpUninstall == phase)
    {
        std::set<std::wstring> restoreFiles;
        for (pxfc = pxfcHead; pxfc; pxfc = pxfc->pxfcNext)
        {
            std::bitset<32> flags(pxfc->iJsonFlags);
            if (!flags.test(FLAG_RESTOREBACKUP) || !JsonRowRunsInPhase(TIMING_UNINSTALL, pxfc->isInstalled, pxfc->isAction, jpUninstall))
            {
                continue;
            }
            std::wstring fileKey = NormalizeSchedulerPathKey(pxfc->pwzFile);
            if (!restoreFiles.insert(fileKey).second)
            {
                continue;
            }

            WcaLog(LOGMSG_VERBOSE, "WixJsonFile: Scheduling restore of '%ls' from its backup", pxfc->pwzFile);

            if (!(iOptions & JSON_OPTION_DRYRUN))
            {
                if (capturedFiles.insert(fileKey).second)
                {
                    hr = ScheduleFileRollback(pxfc->pwzFile, &pwzRollbackCustomActionData, true);
                    ExitOnFailure(hr, "failed to schedule rollback for file: %ls", pxfc->pwzFile);
                    ++cUniqueFiles;
                    fScheduledRollback = TRUE;
                }

                // RestoreJsonFileBackup consumes (deletes) the backup file; capture it too so a
                // failed uninstall restores the backup file for a future uninstall.
                std::wstring backupPath = JsonBackupPath(pxfc->pwzFile, pxfc->pwzBackupSuffix);
                if (capturedFiles.insert(NormalizeSchedulerPathKey(backupPath.c_str())).second)
                {
                    hr = ScheduleFileRollback(backupPath.c_str(), &pwzRollbackCustomActionData, false);
                    ExitOnFailure(hr, "failed to schedule rollback for backup file: %ls", backupPath.c_str());
                    ++cUniqueFiles;
                    fScheduledRollback = TRUE;
                }
            }

            int iRestoreFlags = (1 << FLAG_RESTOREBACKUP) | (sensitiveFiles.count(fileKey) ? (1 << FLAG_SENSITIVE) : 0);
            hr = WcaWriteIntegerToCaData(iRestoreFlags, &pwzCustomActionData);
            ExitOnFailure(hr, "failed to write restore flags to custom action data")
            hr = WcaWriteStringToCaData(pxfc->pwzFile, &pwzCustomActionData);
            ExitOnFailure(hr, "failed to write restore file to custom action data")
            hr = WcaWriteStringToCaData(L"", &pwzCustomActionData);
            ExitOnFailure(hr, "failed to write restore element path to custom action data")
            hr = WcaWriteStringToCaData(L"", &pwzCustomActionData);
            ExitOnFailure(hr, "failed to write restore value to custom action data")
            hr = WcaWriteIntegerToCaData(-1, &pwzCustomActionData);
            ExitOnFailure(hr, "failed to write restore index to custom action data")
            hr = WcaWriteStringToCaData(L"", &pwzCustomActionData);
            ExitOnFailure(hr, "failed to write restore schema file to custom action data")
            hr = WcaWriteStringToCaData(pxfc->pwzBackupSuffix ? pxfc->pwzBackupSuffix : L"", &pwzCustomActionData);
            ExitOnFailure(hr, "failed to write restore backup suffix to custom action data")
            hr = WcaWriteIntegerToCaData(jvtAuto, &pwzCustomActionData);
            ExitOnFailure(hr, "failed to write restore value type to custom action data")
            hr = WcaWriteStringToCaData(L"", &pwzCustomActionData);
            ExitOnFailure(hr, "failed to write restore culture to custom action data")
            ++cFiles;
        }
    }

    // CreateBackup is a property of the file, not of one row: any row that asks for it makes the
    // deferred action back the file up before the first modification of that file in this phase,
    // whichever row that is. Collect the files (and the suffix of the first row asking) up front
    // and stamp the flag onto every record of those files.
    for (pxfc = pxfcHead; pxfc; pxfc = pxfc->pxfcNext)
    {
        std::bitset<32> flags(pxfc->iJsonFlags);
        if (activeRows.count(pxfc) && flags.test(FLAG_CREATEBACKUP) && !flags.test(FLAG_READVALUE) &&
            JsonRowRunsInPhase(pxfc->iOn, pxfc->isInstalled, pxfc->isAction, phase))
        {
            backupFiles.emplace(NormalizeSchedulerPathKey(pxfc->pwzFile), pxfc->pwzBackupSuffix ? pxfc->pwzBackupSuffix : L"");
        }
    }

    // loop through all the json configurations
    for (pxfc = pxfcHead; pxfc; pxfc = pxfc->pxfcNext)
    {
        // Only rows timed for this phase whose component is making the matching transition
        // and whose optional row-level Condition evaluated to true.
        if (activeRows.count(pxfc) && JsonRowRunsInPhase(pxfc->iOn, pxfc->isInstalled, pxfc->isAction, phase))
        {
            std::bitset<32> flags(pxfc->iJsonFlags);
            int iRecordFlags = pxfc->iJsonFlags;
            LPCWSTR wzBackupSuffix = pxfc->pwzBackupSuffix ? pxfc->pwzBackupSuffix : L"";
            std::wstring fileKey = NormalizeSchedulerPathKey(pxfc->pwzFile);
            auto backup = backupFiles.find(fileKey);
            if (backup != backupFiles.end())
            {
                iRecordFlags |= 1 << FLAG_CREATEBACKUP;
                wzBackupSuffix = backup->second.c_str();
            }
            if (sensitiveFiles.count(fileKey))
            {
                iRecordFlags |= 1 << FLAG_FILESENSITIVE;
            }

            // readValue is handled by the immediate ReadValueJsonFile action, not the deferred one.
            if (flags.test(FLAG_READVALUE))
            {
                continue;
            }

            // Skip entries that don't carry a deferred write action.
            if (!(flags.test(FLAG_DELETEVALUE) || flags.test(FLAG_SETVALUE) || flags.test(FLAG_REPLACEJSONVALUE) ||
                  flags.test(FLAG_CREATEVALUE) || flags.test(FLAG_APPENDARRAY) || flags.test(FLAG_INSERTARRAY) ||
                  flags.test(FLAG_REMOVEARRAYELEMENT) || flags.test(FLAG_DISTINCTVALUES) ||
                  flags.test(FLAG_MERGEJSON) || flags.test(FLAG_MERGEFILE)))
            {
                WcaLog(LOGMSG_VERBOSE, "Unknown or no action flag set, skipping entry for file: %ls", pxfc->pwzFile);
                continue;
            }

            // Pass the complete flag set (action plus modifiers such as OnlyIfExists and ValidateSchema)
            // so the deferred ExecJsonFile action sees exactly what was authored in the WixJsonFile table.
            hr = WcaWriteIntegerToCaData(iRecordFlags, &pwzCustomActionData);
            ExitOnFailure(hr, "failed to write flags to custom action data")
            WcaLog(LOGMSG_VERBOSE, "WixJsonFile: Scheduling %s-time operation (flags=%d, on=%d) for file: %ls",
                jpUninstall == phase ? "uninstall" : "install", iRecordFlags, pxfc->iOn, pxfc->pwzFile);

            // Schedule rollback for this file if we haven't already. A dry run writes nothing, so
            // there is nothing to roll back (and capturing every file would be wasted work).
            if (!(iOptions & JSON_OPTION_DRYRUN) && capturedFiles.insert(fileKey).second)
            {
                bool fDeleteIfMissing = createFiles.count(fileKey) > 0;
                hr = ScheduleFileRollback(pxfc->pwzFile, &pwzRollbackCustomActionData, fDeleteIfMissing);
                ExitOnFailure(hr, "failed to schedule rollback for file: %ls", pxfc->pwzFile);

                ++cUniqueFiles;
                fScheduledRollback = TRUE;

                // If CreateBackup will create a new backup file, remove it on rollback.
                if (backup != backupFiles.end())
                {
                    std::wstring backupPath = JsonBackupPath(pxfc->pwzFile, wzBackupSuffix);
                    if (capturedFiles.insert(NormalizeSchedulerPathKey(backupPath.c_str())).second)
                    {
                        hr = ScheduleFileRollback(backupPath.c_str(), &pwzRollbackCustomActionData, true);
                        ExitOnFailure(hr, "failed to schedule rollback for backup file: %ls", backupPath.c_str());
                        ++cUniqueFiles;
                    }
                }
            }

            hr = WcaWriteStringToCaData(pxfc->pwzFile, &pwzCustomActionData);
            ExitOnFailure(hr, "failed to write file to custom action data: %ls", pxfc->pwzFile)

            hr = WcaWriteStringToCaData(pxfc->pwzElementPath, &pwzCustomActionData);
            WcaLog(LOGMSG_VERBOSE, "Element path: %ls", pxfc->pwzElementPath);
            ExitOnFailure(hr, "failed to write ElementPath to custom action data: %ls", pxfc->pwzElementPath)

            hr = WcaWriteStringToCaData(pxfc->pwzValue, &pwzCustomActionData);
            LPCWSTR wzLoggedValue = flags.test(FLAG_SENSITIVE) ? JSON_SENSITIVE_MASK_W : pxfc->pwzValue;
            WcaLog(LOGMSG_VERBOSE, "Value: %ls", wzLoggedValue);
            ExitOnFailure(hr, "failed to write Value to custom action data: %ls", wzLoggedValue)

            hr = WcaWriteIntegerToCaData(pxfc->iIndex, &pwzCustomActionData);
            WcaLog(LOGMSG_VERBOSE, "Index: %d", pxfc->iIndex);
            ExitOnFailure(hr, "failed to write Index to custom action data")

            hr = WcaWriteStringToCaData(pxfc->pwzSchemaFile, &pwzCustomActionData);
            WcaLog(LOGMSG_VERBOSE, "Schema file: %ls", pxfc->pwzSchemaFile);
            ExitOnFailure(hr, "failed to write SchemaFile to custom action data: %ls", pxfc->pwzSchemaFile)

            hr = WcaWriteStringToCaData(wzBackupSuffix, &pwzCustomActionData);
            ExitOnFailure(hr, "failed to write BackupSuffix to custom action data")

            hr = WcaWriteIntegerToCaData(pxfc->iValueType, &pwzCustomActionData);
            ExitOnFailure(hr, "failed to write ValueType to custom action data")

            hr = WcaWriteStringToCaData(pxfc->pwzCulture ? pxfc->pwzCulture : L"", &pwzCustomActionData);
            ExitOnFailure(hr, "failed to write Culture to custom action data")

            ++cFiles;
        }
    }

    WcaLog(LOGMSG_VERBOSE, "Scheduled %d file operations", cFiles);

    // Schedule the rollback custom action first
    if (fScheduledRollback && pwzRollbackCustomActionData && *pwzRollbackCustomActionData)
    {
        Assert(0 < cUniqueFiles);
        WcaLog(LOGMSG_VERBOSE, "Scheduling rollback custom action for %d unique files", cUniqueFiles);
        hr = WcaDoDeferredAction(JSON_CUSTOM_ACTION_DECORATION(L"ExecJsonFileRollback"), pwzRollbackCustomActionData, cUniqueFiles * COST_JSONFILE);
        ExitOnFailure(hr, "failed to schedule ExecJsonFileRollback action")
    }

    // Schedule the deferred custom action and add to progress bar (the data always carries the
    // header, so check the record count rather than the string).
    if (0 < cFiles)
    {
        WcaLog(LOGMSG_VERBOSE, "Scheduling deferred custom action");
        hr = WcaDoDeferredAction(JSON_CUSTOM_ACTION_DECORATION(L"ExecJsonFile"), pwzCustomActionData, cFiles * COST_JSONFILE);
        ExitOnFailure(hr, "failed to schedule ExecJsonFile action")
    }

LExit:
    ReleaseStr(pwzProperty)
    ReleaseStr(pwzTransformLog)
    ReleaseStr(pwzCustomActionData)
    ReleaseStr(pwzRollbackCustomActionData)

    // Free the linked list to prevent memory leak
    if (pxfcHead)
    {
        FreeJsonFileChangeList(pxfcHead);
    }

    return WcaFinalize(FAILED(hr) ? ERROR_INSTALL_FAILURE : er);
}

/******************************************************************
 SchedJsonFile - install-time scheduler, sequenced after InstallFiles.
 Queues the rows with On=install/both of components being installed or
 repaired.
********************************************************************/
extern "C" UINT __stdcall SchedJsonFile(
    __in MSIHANDLE hInstall
)
{
    return SchedJsonFileCore(hInstall, "SchedJsonFile", jpInstall);
}

/******************************************************************
 SchedJsonFileUninstall - uninstall-time scheduler, sequenced before
 RemoveFiles so the target files still exist when the deferred action
 runs. Queues the rows with On=uninstall/both of components being
 uninstalled.
********************************************************************/
extern "C" UINT __stdcall SchedJsonFileUninstall(
    __in MSIHANDLE hInstall
)
{
    return SchedJsonFileCore(hInstall, "SchedJsonFileUninstall", jpUninstall);
}
