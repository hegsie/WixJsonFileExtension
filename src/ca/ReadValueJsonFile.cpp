#include "stdafx.h"
#include "JsonFile.h"

/******************************************************************
 * ReadValueJsonFile - entry point for JsonFile Custom Action
 *****************************************************************/
extern "C" UINT WINAPI ReadValueJsonFile(
    __in MSIHANDLE hInstall
)
{
    HRESULT hr = S_OK;
    UINT er = ERROR_SUCCESS;

    PMSIHANDLE hView = NULL;
    PMSIHANDLE hRec = NULL;

    JSON_FILE_CHANGE* pxfcHead = NULL;
    JSON_FILE_CHANGE* pxfcTail = NULL;
    JSON_FILE_CHANGE* pxfc = NULL;

    LPWSTR pwzCustomActionData = NULL;

    DWORD cFiles = 0;

    // initialize
    hr = WcaInitialize(hInstall, "ReadValueJsonFile");
    ExitOnFailure(hr, "failed to initialize")

    hr = ReadJsonFileTable(&pxfcHead, &pxfcTail);
    if (S_FALSE == hr)
    {
        WcaLog(LOGMSG_VERBOSE, "Skipping ReadValueJsonFile because WixJsonFile table not present");
        ExitFunction1(hr = S_OK)
    }

    MessageExitOnFailure(hr, msierrJsonFileFailedRead, "failed to read WixJsonFile table")

    WcaLog(LOGMSG_STANDARD, "Finished Reading WixJsonFile");
    // loop through all the json configurations. This immediate action runs after CostFinalize in
    // every transaction, so a row is honoured when its On timing matches what is happening to its
    // component: install-timed rows while it is being installed or repaired, uninstall-timed rows
    // while it is being uninstalled.
    for (pxfc = pxfcHead; pxfc; pxfc = pxfc->pxfcNext)
    {
        if ((JsonRowRunsInPhase(pxfc->iOn, pxfc->isInstalled, pxfc->isAction, jpInstall) ||
             JsonRowRunsInPhase(pxfc->iOn, pxfc->isInstalled, pxfc->isAction, jpUninstall)) &&
            (NULL == pxfc->pwzCondition || L'\0' == *pxfc->pwzCondition ||
             MSICONDITION_TRUE == ::MsiEvaluateConditionW(hInstall, pxfc->pwzCondition) ||
             MSICONDITION_NONE == ::MsiEvaluateConditionW(hInstall, pxfc->pwzCondition)))
        {
            std::bitset<32> flags(pxfc->iJsonFlags);
            if (flags.test(FLAG_DELETEVALUE) ||
                flags.test(FLAG_SETVALUE) ||
                flags.test(FLAG_REPLACEJSONVALUE) ||
                flags.test(FLAG_CREATEVALUE))
            {
                continue;
            }
            else if (flags.test(FLAG_READVALUE))
            {
                const bool fSensitive = flags.test(FLAG_SENSITIVE);
                WcaLog(LOGMSG_STANDARD, "Updating property %ls from file %ls with path %ls%s",
                    pxfc->pwzProperty, pxfc->pwzFile, pxfc->pwzElementPath,
                    fSensitive ? " (sensitive)" : "");

                std::wstring normFile = NormalizeWindowsPath(pxfc->pwzFile);
                if (fs::exists(fs::path(normFile)))
                {
                    try
                    {
                        json fileJson;
                        HRESULT hrRead = ReadJsonDocument(pxfc->pwzFile, fileJson, flags.test(FLAG_ALLOWCOMMENTS));
                        if (FAILED(hrRead))
                        {
                            WcaLog(LOGMSG_STANDARD, "Failed to read file %ls (hr=0x%08X), setting default",
                                pxfc->pwzFile, static_cast<unsigned int>(hrRead));
                            WcaSetProperty(pxfc->pwzProperty, pxfc->pwzDefaultValue);
                            ++cFiles;
                            continue;
                        }

                        WcaLog(LOGMSG_STANDARD, "Parsed File");

                        std::string elementPath;
                        HRESULT hrPath = WideToUtf8(pxfc->pwzElementPath, elementPath);
                        if (FAILED(hrPath))
                        {
                            WcaLog(LOGMSG_STANDARD, "Failed to convert element path to UTF-8 for property %ls (hr=0x%08X), setting default",
                                pxfc->pwzProperty, static_cast<unsigned int>(hrPath));
                            WcaSetProperty(pxfc->pwzProperty, pxfc->pwzDefaultValue);
                        }
                        else
                        {
                            json result = jsonpath::json_query(fileJson, elementPath);

                            WcaLog(LOGMSG_STANDARD, "Completed query of json file");

                            if (result.empty()) {
                                WcaLog(LOGMSG_STANDARD, "No results found for %s, setting default", elementPath.c_str());
                                WcaSetProperty(pxfc->pwzProperty, pxfc->pwzDefaultValue);
                            }
                            else {
                                WcaLog(LOGMSG_STANDARD, "Found %d results for %s", static_cast<int>(result.size()), elementPath.c_str());

                                // json_query returns an array of matches; use the first match.
                                // Return strings unquoted (for MSI property consumers) and serialize
                                // objects, arrays, numbers, booleans, and null as JSON text so
                                // subtrees round-trip cleanly into mergeJson (e.g. PreserveSettings).
                                json match = (result.is_array() && !result.empty()) ? result.at(0) : result;
                                std::string valueUtf8 = match.is_string() ? match.as<std::string>() : match.to_string();

                                // jsoncons stores strings as UTF-8; convert back to UTF-16 so the MSI
                                // property preserves non-ASCII characters (CA2W would assume ANSI).
                                std::wstring wideValue;
                                HRESULT hrValue = Utf8ToWide(valueUtf8.c_str(), wideValue);
                                if (SUCCEEDED(hrValue))
                                {
                                    WcaSetProperty(pxfc->pwzProperty, wideValue.c_str());
                                }
                                else
                                {
                                    WcaLog(LOGMSG_STANDARD, "Failed to convert value to UTF-16 for property %ls (hr=0x%08X), setting default",
                                        pxfc->pwzProperty, static_cast<unsigned int>(hrValue));
                                    WcaSetProperty(pxfc->pwzProperty, pxfc->pwzDefaultValue);
                                }
                            }
                        }
                    }
                    catch (const std::exception& e)
                    {
                        WcaLog(LOGMSG_STANDARD, "Failed to read value for property %ls: %s. Setting default.",
                            pxfc->pwzProperty, fSensitive ? JSON_SENSITIVE_MASK : e.what());
                        WcaSetProperty(pxfc->pwzProperty, pxfc->pwzDefaultValue);
                    }
                }
                else
                {
                    // A missing file means the value cannot be located, so the property gets
                    // the default - consistent with parse failures and missing paths.
                    WcaLog(LOGMSG_STANDARD, "File %ls not found, setting property %ls to default value",
                        pxfc->pwzFile, pxfc->pwzProperty);
                    WcaSetProperty(pxfc->pwzProperty, pxfc->pwzDefaultValue);
                }

                ++cFiles;
            }
        }
    }

    WcaLog(LOGMSG_VERBOSE, "Processed %d readValue entries", cFiles);

LExit:
    // Free the linked list to prevent memory leak
    if (pxfcHead)
    {
        FreeJsonFileChangeList(pxfcHead);
    }

    return WcaFinalize(FAILED(hr) ? ERROR_INSTALL_FAILURE : er);
}
