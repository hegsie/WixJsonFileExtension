#include "stdafx.h"
#include "JsonFile.h"

LPCWSTR vcsJsonFileQuery = L"SELECT `WixJsonFile`.`JsonConfig`, `WixJsonFile`.`File`, `WixJsonFile`.`ElementPath`, "
                           L"`WixJsonFile`.`Value`, `WixJsonFile`.`DefaultValue`, `WixJsonFile`.`Flags`, `WixJsonFile`.`Component_`, `WixJsonFile`.`Property`, `Component`.`Attributes`, `WixJsonFile`.`Index`, `WixJsonFile`.`SchemaFile`, `WixJsonFile`.`On`, `WixJsonFile`.`BackupSuffix`, `WixJsonFile`.`ValueType`, `WixJsonFile`.`Culture`, `WixJsonFile`.`Condition` FROM `WixJsonFile`,`Component` "
                           L"WHERE `WixJsonFile`.`Component_`=`Component`.`Component` ORDER BY `File`, `Sequence`";

// Legacy query for MSIs built before v8.0 that lack the optional Condition column.
LPCWSTR vcsJsonFileQueryLegacy = L"SELECT `WixJsonFile`.`JsonConfig`, `WixJsonFile`.`File`, `WixJsonFile`.`ElementPath`, "
                                 L"`WixJsonFile`.`Value`, `WixJsonFile`.`DefaultValue`, `WixJsonFile`.`Flags`, `WixJsonFile`.`Component_`, `WixJsonFile`.`Property`, `Component`.`Attributes`, `WixJsonFile`.`Index`, `WixJsonFile`.`SchemaFile`, `WixJsonFile`.`On`, `WixJsonFile`.`BackupSuffix`, `WixJsonFile`.`ValueType`, `WixJsonFile`.`Culture` FROM `WixJsonFile`,`Component` "
                                 L"WHERE `WixJsonFile`.`Component_`=`Component`.`Component` ORDER BY `File`, `Sequence`";

static HRESULT AddJsonFileChangeToList(
    __inout JSON_FILE_CHANGE **ppxfcHead,
    __inout JSON_FILE_CHANGE **ppxfcTail)
{
    Assert(ppxfcHead && ppxfcTail);

    HRESULT hr = S_OK;

    JSON_FILE_CHANGE *pxfc = static_cast<JSON_FILE_CHANGE *>(MemAlloc(sizeof(JSON_FILE_CHANGE), TRUE));
    ExitOnNull(pxfc, hr, E_OUTOFMEMORY, "failed to allocate memory for new xml file change list element")

    // Add it to the end of the list
    if (NULL == *ppxfcHead)
    {
        *ppxfcHead = pxfc;
        *ppxfcTail = pxfc;
    }
    else
    {
        Assert(*ppxfcTail && (*ppxfcTail)->pxfcNext == NULL);
        (*ppxfcTail)->pxfcNext = pxfc;
        pxfc->pxfcPrev = *ppxfcTail;
        *ppxfcTail = pxfc;
    }

LExit:
    return hr;
}

HRESULT ReadJsonFileTable(
    __inout JSON_FILE_CHANGE **ppxfcHead,
    __inout JSON_FILE_CHANGE **ppxfcTail)
{
    Assert(ppxfcHead && ppxfcTail);

    HRESULT hr = S_OK;
    UINT er = ERROR_SUCCESS;

    PMSIHANDLE hView = NULL;
    PMSIHANDLE hRec = NULL;

    LPWSTR pwzData = NULL;
    bool fHasConditionColumn = true;

    // check to see if necessary tables are specified
    if (S_FALSE == WcaTableExists(L"WixJsonFile"))
    {
        ExitFunction1(hr = S_FALSE)
    }

    // loop through all the xml configurations (fall back to legacy 15-column query if Condition column is absent)
    hr = WcaOpenExecuteView(vcsJsonFileQuery, &hView);
    if (FAILED(hr))
    {
        WcaLog(LOGMSG_VERBOSE, "WixJsonFile: Condition column not present, falling back to legacy WixJsonFile query (hr=0x%08X)", static_cast<unsigned int>(hr));
        fHasConditionColumn = false;
        hr = WcaOpenExecuteView(vcsJsonFileQueryLegacy, &hView);
    }
    ExitOnFailure(hr, "failed to open view on WixJsonFile table")

    while (S_OK == (hr = WcaFetchRecord(hView, &hRec)))
    {
        hr = AddJsonFileChangeToList(ppxfcHead, ppxfcTail);
        ExitOnFailure(hr, "failed to add xml file change to list")

        // Get record Id
        hr = WcaGetRecordString(hRec, jfqId, &pwzData);
        ExitOnFailure(hr, "failed to get WixJsonFile record Id")
        hr = StringCchCopyW((*ppxfcTail)->wzId, std::size((*ppxfcTail)->wzId), pwzData);
        ExitOnFailure(hr, "failed to copy WixJsonFile record Id")

        // Get component name
        hr = WcaGetRecordString(hRec, jfqComponent, &pwzData);
        ExitOnFailure(hr, "failed to get component name for WixJsonFile: %ls", (*ppxfcTail)->wzId)

        // Get the component's state
        er = ::MsiGetComponentStateW(WcaGetInstallHandle(), pwzData, &(*ppxfcTail)->isInstalled, &(*ppxfcTail)->isAction);
        ExitOnFailure(hr = HRESULT_FROM_WIN32(er), "failed to get install state for Component: %ls", pwzData)

        // Get the json file (first get raw value for debugging)
        hr = WcaGetRecordString(hRec, jfqFile, &pwzData);
        ExitOnFailure(hr, "failed to get raw file path for WixJsonFile: %ls", (*ppxfcTail)->wzId)
        WcaLog(LOGMSG_VERBOSE, "WixJsonFile: Raw file path: %ls", pwzData);

        // Now get the formatted (resolved) value
        hr = WcaGetRecordFormattedString(hRec, jfqFile, &pwzData);
        ExitOnFailure(hr, "failed to get formatted file path for WixJsonFile: %ls", (*ppxfcTail)->wzId)
        WcaLog(LOGMSG_STANDARD, "WixJsonFile: Resolved file path: %ls", pwzData);

        // Check for unresolved property references (indicates formatting failure)
        if (pwzData && wcsstr(pwzData, L"[") != NULL)
        {
            WcaLog(LOGMSG_STANDARD, "WixJsonFile: WARNING - Path may contain unresolved properties: %ls", pwzData);
        }

        hr = StrAllocString(&(*ppxfcTail)->pwzFile, pwzData, 0);
        ExitOnFailure(hr, "failed to allocate buffer for json file path")

        // Get the table flags
        hr = WcaGetRecordInteger(hRec, jfqFlags, &(*ppxfcTail)->iJsonFlags);
        ExitOnFailure(hr, "failed to get WixJsonFile flags for WixJsonFile: %ls", (*ppxfcTail)->wzId)

        // Get the element path
        hr = WcaGetRecordFormattedString(hRec, jfqElementPath, &(*ppxfcTail)->pwzElementPath);
        ExitOnFailure(hr, "failed to get XPath for WixJsonFile: %ls", (*ppxfcTail)->wzId)

        // Get the value. Formatted="no" (FLAG_RAWVALUE) takes it literally, so a JSON array or a
        // bracketed literal is not mangled by MSI property expansion. The compiler stored such a
        // value with the Formatted bracket escapes ([\[] and [\]]) to satisfy ICE03; undo them.
        if ((*ppxfcTail)->iJsonFlags & (1 << FLAG_RAWVALUE))
        {
            hr = WcaGetRecordString(hRec, jfqValue, &pwzData);
            ExitOnFailure(hr, "failed to get raw Value for WixJsonFile: %ls", (*ppxfcTail)->wzId)
            hr = StrReplaceStringAll(&pwzData, L"[\\[]", L"[");
            ExitOnFailure(hr, "failed to unescape raw Value for WixJsonFile: %ls", (*ppxfcTail)->wzId)
            hr = StrReplaceStringAll(&pwzData, L"[\\]]", L"]");
            ExitOnFailure(hr, "failed to unescape raw Value for WixJsonFile: %ls", (*ppxfcTail)->wzId)
        }
        else
        {
            hr = WcaGetRecordFormattedString(hRec, jfqValue, &pwzData);
            ExitOnFailure(hr, "failed to get Value for WixJsonFile: %ls", (*ppxfcTail)->wzId)
        }
        hr = StrAllocString(&(*ppxfcTail)->pwzValue, pwzData, 0);
        ExitOnFailure(hr, "failed to allocate buffer for value")

        // Get the default value
        hr = WcaGetRecordFormattedString(hRec, jfqDefaultValue, &pwzData);
        ExitOnFailure(hr, "failed to get Default Value for WixJsonFile: %ls", (*ppxfcTail)->wzId)
        hr = StrAllocString(&(*ppxfcTail)->pwzDefaultValue, pwzData, 0);
        ExitOnFailure(hr, "failed to allocate buffer for default value")

        // Get the component attributes
        hr = WcaGetRecordInteger(hRec, jfqCompAttributes, &(*ppxfcTail)->iCompAttributes);
        ExitOnFailure(hr, "failed to get component attributes for WixJsonFile: %ls", (*ppxfcTail)->wzId)

        // Get the default value
        hr = WcaGetRecordFormattedString(hRec, jfqProperty, &pwzData);
        ExitOnFailure(hr, "failed to get Property for WixJsonFile: %ls", (*ppxfcTail)->wzId)
        hr = StrAllocString(&(*ppxfcTail)->pwzProperty, pwzData, 0);
        ExitOnFailure(hr, "failed to allocate buffer for property")

        // Get the index. WcaGetRecordInteger returns S_FALSE (not a failure) and leaves
        // MSI_NULL_INTEGER in the output when the column is null, so check both.
        hr = WcaGetRecordInteger(hRec, jfqIndex, &(*ppxfcTail)->iIndex);
        if (FAILED(hr) || S_FALSE == hr || MSI_NULL_INTEGER == (*ppxfcTail)->iIndex)
        {
            // Index is optional, default to -1 (append to end)
            (*ppxfcTail)->iIndex = -1;
            hr = S_OK;
        }

        // Get the schema file
        hr = WcaGetRecordFormattedString(hRec, jfqSchemaFile, &pwzData);
        ExitOnFailure(hr, "failed to get SchemaFile for WixJsonFile: %ls", (*ppxfcTail)->wzId)
        hr = StrAllocString(&(*ppxfcTail)->pwzSchemaFile, pwzData, 0);
        ExitOnFailure(hr, "failed to allocate buffer for schema file")

        // Get the timing (On column). Null means install, like Index above.
        hr = WcaGetRecordInteger(hRec, jfqOn, &(*ppxfcTail)->iOn);
        if (FAILED(hr) || S_FALSE == hr || MSI_NULL_INTEGER == (*ppxfcTail)->iOn)
        {
            (*ppxfcTail)->iOn = TIMING_INSTALL;
            hr = S_OK;
        }

        // Get the backup suffix (formatted; empty unless CreateBackup was authored)
        hr = WcaGetRecordFormattedString(hRec, jfqBackupSuffix, &pwzData);
        ExitOnFailure(hr, "failed to get BackupSuffix for WixJsonFile: %ls", (*ppxfcTail)->wzId)
        hr = StrAllocString(&(*ppxfcTail)->pwzBackupSuffix, pwzData, 0);
        ExitOnFailure(hr, "failed to allocate buffer for backup suffix")

        // Get the value type (null means auto) and the culture (formatted, usually empty)
        hr = WcaGetRecordInteger(hRec, jfqValueType, &(*ppxfcTail)->iValueType);
        if (FAILED(hr) || S_FALSE == hr || MSI_NULL_INTEGER == (*ppxfcTail)->iValueType)
        {
            (*ppxfcTail)->iValueType = jvtAuto;
            hr = S_OK;
        }

        hr = WcaGetRecordFormattedString(hRec, jfqCulture, &pwzData);
        ExitOnFailure(hr, "failed to get Culture for WixJsonFile: %ls", (*ppxfcTail)->wzId)
        hr = StrAllocString(&(*ppxfcTail)->pwzCulture, pwzData, 0);
        ExitOnFailure(hr, "failed to allocate buffer for culture")

        // Get the optional row-level MSI condition (raw, evaluated by MsiEvaluateConditionW)
        if (fHasConditionColumn)
        {
            hr = WcaGetRecordString(hRec, jfqCondition, &pwzData);
            ExitOnFailure(hr, "failed to get Condition for WixJsonFile: %ls", (*ppxfcTail)->wzId)
            hr = StrAllocString(&(*ppxfcTail)->pwzCondition, pwzData, 0);
            ExitOnFailure(hr, "failed to allocate buffer for condition")
        }
        else
        {
            hr = StrAllocString(&(*ppxfcTail)->pwzCondition, L"", 0);
            ExitOnFailure(hr, "failed to allocate empty condition")
        }
    }

    // if we looped through all records all is well
    if (E_NOMOREITEMS == hr)
        hr = S_OK;
    ExitOnFailure(hr, "failed while looping through all objects to secure")

LExit:
    ReleaseStr(pwzData)

    return hr;
}

void FreeJsonFileChangeList(
    __in JSON_FILE_CHANGE* pxfcHead)
{
    JSON_FILE_CHANGE* pxfc = pxfcHead;
    JSON_FILE_CHANGE* pxfcNext = NULL;

    while (pxfc)
    {
        pxfcNext = pxfc->pxfcNext;

        // Free dynamically allocated strings
        ReleaseStr(pxfc->pwzFile);
        ReleaseStr(pxfc->pwzElementPath);
        ReleaseStr(pxfc->pwzValue);
        ReleaseStr(pxfc->pwzDefaultValue);
        ReleaseStr(pxfc->pwzProperty);
        ReleaseStr(pxfc->pwzSchemaFile);
        ReleaseStr(pxfc->pwzBackupSuffix);
        ReleaseStr(pxfc->pwzCulture);
        ReleaseStr(pxfc->pwzCondition);

        // Free the structure itself
        MemFree(pxfc);

        pxfc = pxfcNext;
    }
}
