#include "stdafx.h"
#include "JsonFile.h"

/******************************************************************
 * ExecJsonFileRollback - entry point for JsonFile rollback Custom Action
 *****************************************************************/
extern "C" UINT WINAPI ExecJsonFileRollback(
    __in MSIHANDLE hInstall
    )
{
    HRESULT hr = S_OK;
    UINT er = ERROR_SUCCESS;

    LPWSTR pwzCustomActionData = NULL;
    LPWSTR pwz = NULL;
    LPWSTR pwzFileName = NULL;
    LPBYTE pbData = NULL;
    DWORD_PTR cbData = 0;

    FILETIME ft;

    HANDLE hFile = INVALID_HANDLE_VALUE;

    // initialize
    hr = WcaInitialize(hInstall, "ExecJsonFileRollback");
    ExitOnFailure(hr, "failed to initialize");

    hr = WcaGetProperty(L"CustomActionData", &pwzCustomActionData);
    ExitOnFailure(hr, "failed to get CustomActionData");

    WcaLog(LOGMSG_TRACEONLY, "CustomActionData: <redacted> (%u chars)",
        pwzCustomActionData ? static_cast<unsigned int>(::wcslen(pwzCustomActionData)) : 0u);

    pwz = pwzCustomActionData;

    // Loop through all files that need to be rolled back
    while (pwz && *pwz)
    {
        int iRollbackAction = JSON_ROLLBACK_RESTORE;
        hr = WcaReadIntegerFromCaData(&pwz, &iRollbackAction);
        ExitOnFailure(hr, "failed to read rollback action from custom action data");

        hr = WcaReadStringFromCaData(&pwz, &pwzFileName);
        ExitOnFailure(hr, "failed to read file name from custom action data");

        if (JSON_ROLLBACK_DELETE == iRollbackAction)
        {
            WcaLog(LOGMSG_VERBOSE, "Rolling back created JSON file (deleting): %ls", pwzFileName);
            std::wstring normTarget = NormalizeWindowsPath(pwzFileName);
            if (!::DeleteFileW(normTarget.c_str()))
            {
                DWORD err = ::GetLastError();
                if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND)
                {
                    WcaLog(LOGMSG_STANDARD, "Warning: failed to delete file %ls during rollback (err=%lu)", pwzFileName, err);
                }
            }
        }
        else
        {
            if (JSON_ROLLBACK_RESTORE == iRollbackAction)
            {
                hr = WcaReadStreamFromCaData(&pwz, &pbData, &cbData);
                ExitOnFailure(hr, "failed to read file contents from custom action data");
            }

            WcaLog(LOGMSG_VERBOSE, "Rolling back JSON file: %ls", pwzFileName);

            std::wstring normFile = NormalizeWindowsPath(pwzFileName);

            // Preserve the modified date on rollback. A failure here is non-fatal: still restore
            // the file contents, just without preserving the timestamp.
            BOOL fPreserveTime = SUCCEEDED(FileGetTime(normFile.c_str(), NULL, NULL, &ft));
            if (!fPreserveTime)
            {
                WcaLog(LOGMSG_STANDARD, "Warning: failed to get modified date of file %ls; rollback will not preserve its timestamp", pwzFileName);
            }

            // Open the file. CREATE_ALWAYS (rather than TRUNCATE_EXISTING) so the captured contents
            // are restored even if the file was deleted between scheduling and rollback.
            hFile = ::CreateFileW(normFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            ExitOnInvalidHandleWithLastError(hFile, hr, "failed to open file for rollback: %ls", pwzFileName);

            if (cbData > 0)
            {
                hr = FileWriteHandle(hFile, pbData, cbData);
                ExitOnFailure(hr, "failed to write to file during rollback: %ls", pwzFileName);
            }

            ReleaseFile(hFile);
            hFile = INVALID_HANDLE_VALUE;

            // Restore the modified date if we managed to capture it.
            if (fPreserveTime)
            {
                hr = FileSetTime(normFile.c_str(), NULL, NULL, &ft);
                ExitOnFailure(hr, "Failed to set modified date of file %ls", pwzFileName);
            }
        }

        // Clean up for next iteration
        ReleaseStr(pwzFileName);
        pwzFileName = NULL;
        ReleaseMem(pbData);
        pbData = NULL;
        cbData = 0;
    }

    // Reaching the end of the list is actually a good thing, not an error
    if (E_NOMOREITEMS == hr)
    {
        hr = S_OK;
    }

LExit:
    ReleaseStr(pwzCustomActionData);
    ReleaseStr(pwzFileName);
    ReleaseFile(hFile);
    ReleaseMem(pbData);

    return WcaFinalize(FAILED(hr) ? ERROR_INSTALL_FAILURE : er);
}
