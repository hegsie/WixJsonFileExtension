#include "stdafx.h"
#include "JsonFile.h"
#include "jsoncons_ext/jsonschema/jsonschema.hpp"

namespace jsonschema = jsoncons::jsonschema;

// Validates a JSON file against a JSON Schema with jsoncons' validator: drafts 4, 6, 7, 2019-09
// and 2020-12 (chosen by the schema's "$schema", 2020-12 when absent), including nested
// properties, items, required, enum, pattern, min/max, format, $ref within the document, and
// the conditional/combinator keywords. Every violation is logged with its instance location
// before the validation is reported as failed, so a log shows what to fix rather than only
// that something is wrong.
HRESULT ValidateJsonSchema(__in_z LPCWSTR wzFile, __in_z LPCWSTR wzSchemaFile, bool fSensitive, __out_opt std::vector<std::string>* pViolationLogs)
{
    try
    {
        // Input validation
        if (NULL == wzFile || L'\0' == *wzFile)
        {
            WcaLog(LOGMSG_STANDARD, "Invalid file path parameter");
            return E_INVALIDARG;
        }

        if (NULL == wzSchemaFile || L'\0' == *wzSchemaFile)
        {
            WcaLog(LOGMSG_STANDARD, "Invalid schema file path parameter");
            return E_INVALIDARG;
        }

        // Check if both files exist
        std::wstring normFile = NormalizeWindowsPath(wzFile);
        std::wstring normSchema = NormalizeWindowsPath(wzSchemaFile);
        if (!fs::exists(fs::path(normFile)))
        {
            WcaLog(LOGMSG_STANDARD, "JSON file not found: %ls", wzFile);
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        }

        if (!fs::exists(fs::path(normSchema)))
        {
            WcaLog(LOGMSG_STANDARD, "Schema file not found: %ls", wzSchemaFile);
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        }

        WcaLog(LOGMSG_STANDARD, "Loading JSON file: %ls", wzFile);
        json jsonData;
        HRESULT hrRead = ReadJsonDocument(wzFile, jsonData);
        if (FAILED(hrRead))
        {
            WcaLog(LOGMSG_STANDARD, "Failed to open JSON file: %ls (hr=0x%08X)", wzFile, static_cast<unsigned int>(hrRead));
            return hrRead;
        }

        WcaLog(LOGMSG_STANDARD, "Loading schema file: %ls", wzSchemaFile);
        json schemaData;
        hrRead = ReadJsonDocument(wzSchemaFile, schemaData);
        if (FAILED(hrRead))
        {
            WcaLog(LOGMSG_STANDARD, "Failed to open schema file: %ls (hr=0x%08X)", wzSchemaFile, static_cast<unsigned int>(hrRead));
            return hrRead;
        }

        WcaLog(LOGMSG_STANDARD, "Validating JSON against schema");

        jsonschema::json_schema<json> compiled = jsonschema::make_json_schema(std::move(schemaData));

        const size_t cMaxLogged = 25;
        size_t cErrors = 0;
        auto reporter = [&](const jsonschema::validation_message& msg) -> jsonschema::walk_result
        {
            ++cErrors;
            if (cErrors <= cMaxLogged)
            {
                std::string where = msg.instance_location().string();
                const char* szLoc = fSensitive ? JSON_SENSITIVE_MASK : (where.empty() ? "/" : where.c_str());
                const char* szMsg = fSensitive ? JSON_SENSITIVE_MASK : msg.message().c_str();
                std::string line = std::string("Schema violation at '") + szLoc + "' (" + msg.keyword() + "): " + szMsg;
                WcaLog(LOGMSG_STANDARD, "%s", line.c_str());
                if (pViolationLogs)
                {
                    pViolationLogs->push_back(std::move(line));
                }
            }
            return jsonschema::walk_result::advance;
        };
        compiled.validate(jsonData, reporter);

        if (0 != cErrors)
        {
            if (cErrors > cMaxLogged)
            {
                WcaLog(LOGMSG_STANDARD, "... and %u more schema violation(s)", static_cast<unsigned int>(cErrors - cMaxLogged));
            }
            WcaLog(LOGMSG_STANDARD, "JSON schema validation failed with %u violation(s)", static_cast<unsigned int>(cErrors));
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }

        WcaLog(LOGMSG_STANDARD, "JSON schema validation successful");
        return S_OK;
    }
    catch (_com_error& e)
    {
        WcaLog(LOGMSG_STANDARD, "encountered COM error: %ls", e.ErrorMessage());
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    catch (std::exception& e)
    {
        // Also reached for a schema that does not compile (unknown draft, bad $ref, ...).
        WcaLog(LOGMSG_STANDARD, "Schema validation error: %s", e.what());
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    catch (...)
    {
        WcaLog(LOGMSG_STANDARD, "encountered unknown error during schema validation");
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
}
