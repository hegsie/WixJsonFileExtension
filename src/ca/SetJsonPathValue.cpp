#include "stdafx.h"
#include "JsonFile.h"

static void AppendJsonPointerToken(std::string& pointer, const std::string& token)
{
    pointer.push_back('/');
    for (char c : token)
    {
        if (c == '~')
        {
            pointer.append("~0");
        }
        else if (c == '/')
        {
            pointer.append("~1");
        }
        else
        {
            pointer.push_back(c);
        }
    }
}

namespace
{
struct DeterministicPathSegment
{
    std::string key;
    bool isIndex = false;
    size_t index = 0;
};

static bool ParseDeterministicJsonPath(const std::string& jsonPath, std::vector<DeterministicPathSegment>& segments)
{
    segments.clear();
    if (jsonPath.empty() || jsonPath[0] != '$')
    {
        return false;
    }

    size_t i = 1;
    if (i == jsonPath.size())
    {
        return false;
    }

    while (i < jsonPath.size())
    {
        if (jsonPath[i] == '.')
        {
            ++i;
            if (i >= jsonPath.size() || jsonPath[i] == '.' || jsonPath[i] == '*')
            {
                return false;
            }
            size_t start = i;
            while (i < jsonPath.size() && jsonPath[i] != '.' && jsonPath[i] != '[')
            {
                if (jsonPath[i] == '*' || jsonPath[i] == '?' || jsonPath[i] == ',')
                {
                    return false;
                }
                ++i;
            }
            if (i == start)
            {
                return false;
            }
            segments.push_back({ jsonPath.substr(start, i - start), false, 0 });
        }
        else if (jsonPath[i] == '[')
        {
            ++i;
            if (i >= jsonPath.size())
            {
                return false;
            }
            if (jsonPath[i] == '\'' || jsonPath[i] == '"')
            {
                char quote = jsonPath[i++];
                std::string token;
                bool closed = false;
                while (i < jsonPath.size())
                {
                    char c = jsonPath[i++];
                    if (c == '\\' && i < jsonPath.size())
                    {
                        token.push_back(jsonPath[i++]);
                    }
                    else if (c == quote)
                    {
                        closed = true;
                        break;
                    }
                    else
                    {
                        token.push_back(c);
                    }
                }
                if (!closed || i >= jsonPath.size() || jsonPath[i] != ']')
                {
                    return false;
                }
                ++i;
                segments.push_back({ token, false, 0 });
            }
            else
            {
                size_t start = i;
                while (i < jsonPath.size() && jsonPath[i] != ']')
                {
                    if (jsonPath[i] < '0' || jsonPath[i] > '9')
                    {
                        return false;
                    }
                    ++i;
                }
                if (i == start || i >= jsonPath.size() || jsonPath[i] != ']')
                {
                    return false;
                }
                std::string indexToken = jsonPath.substr(start, i - start);
                ++i;
                size_t idx = 0;
                try
                {
                    unsigned long long parsed = std::stoull(indexToken);
                    if (parsed > (std::numeric_limits<size_t>::max)())
                    {
                        return false;
                    }
                    idx = static_cast<size_t>(parsed);
                }
                catch (const std::exception&)
                {
                    return false;
                }
                segments.push_back({ indexToken, true, idx });
            }
        }
        else
        {
            return false;
        }
    }

    return !segments.empty();
}

static HRESULT UpsertDeterministicJsonPath(json& doc, const std::vector<DeterministicPathSegment>& segments, const json& newValue)
{
    json* curr = &doc;
    for (size_t k = 0; k + 1 < segments.size(); ++k)
    {
        const auto& seg = segments[k];
        const bool nextIsIndex = segments[k + 1].isIndex;
        if (seg.isIndex)
        {
            if (!curr->is_array() || seg.index > curr->size())
            {
                return E_INVALIDARG;
            }
            if (seg.index == curr->size())
            {
                curr->push_back(nextIsIndex ? json(jsoncons::json_array_arg) : json(jsoncons::json_object_arg));
            }
            curr = &((*curr)[seg.index]);
        }
        else
        {
            if (!curr->is_object())
            {
                return E_INVALIDARG;
            }
            if (!curr->contains(seg.key))
            {
                (*curr)[seg.key] = nextIsIndex ? json(jsoncons::json_array_arg) : json(jsoncons::json_object_arg);
            }
            curr = &((*curr)[seg.key]);
        }
    }

    const auto& last = segments.back();
    if (last.isIndex)
    {
        if (!curr->is_array() || last.index > curr->size())
        {
            return E_INVALIDARG;
        }
        if (last.index == curr->size())
        {
            curr->push_back(newValue);
        }
        else
        {
            (*curr)[last.index] = newValue;
        }
    }
    else
    {
        if (!curr->is_object())
        {
            return E_INVALIDARG;
        }
        (*curr)[last.key] = newValue;
    }

    return S_OK;
}
}

// Converts a deterministic JSONPath (e.g. $.a.b, $['a.b']['c/d'], $.items[0].name) into an
// RFC 6901 JSON Pointer. Returns false for wildcards, recursive descent, filters, slices, or unions.
bool TryJsonPathToJsonPointer(const std::string& jsonPath, std::string& pointerOut)
{
    pointerOut.clear();
    std::vector<DeterministicPathSegment> segments;
    if (!ParseDeterministicJsonPath(jsonPath, segments))
    {
        return false;
    }
    for (const auto& seg : segments)
    {
        AppendJsonPointerToken(pointerOut, seg.key);
    }
    return !pointerOut.empty();
}

HRESULT SetJsonPathValue(__in_z LPCWSTR wzFile, const std::string& sElementPath, __in_z LPCWSTR wzValue, bool createValue, int iValueType, __in_z_opt LPCWSTR wzCulture, bool fSensitive, bool createIfMissing) {

    try
    {
        // Input validation
        if (NULL == wzFile || L'\0' == *wzFile)
        {
            WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - Invalid file path parameter");
            return E_INVALIDARG;
        }

        if (sElementPath.empty())
        {
            WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - Invalid element path parameter for file '%ls'", wzFile);
            return E_INVALIDARG;
        }

        HRESULT hr = S_OK;
        std::string valueUtf8;

        // A NULL value is treated as an empty string (preserves prior behavior); a non-NULL
        // value is converted from UTF-16 to UTF-8 so non-ASCII characters survive the JSON write.
        if (NULL != wzValue)
        {
            hr = WideToUtf8(wzValue, valueUtf8);
            if (FAILED(hr))
            {
                WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - Failed to convert value to UTF-8 for path '%s' in file '%ls' (hr=0x%08X)", sElementPath.c_str(), wzFile, static_cast<unsigned int>(hr));
                return hr;
            }
        }

        WcaLog(LOGMSG_STANDARD, "WixJsonFile: Checking if file '%ls' exists", wzFile);
        std::wstring normFile = NormalizeWindowsPath(wzFile);
        if (fs::exists(fs::path(normFile))) {

            json j;
            hr = ReadJsonDocument(wzFile, j);
            if (FAILED(hr))
            {
                WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - Failed to open file stream for '%ls' (hr=0x%08X)", wzFile, static_cast<unsigned int>(hr));
                return hr;
            }
            WcaLog(LOGMSG_VERBOSE, "WixJsonFile: Successfully parsed JSON file '%ls'", wzFile);

            if (createValue) {
                std::error_code ec;

                // Preserve the string type when overwriting an existing string value; otherwise
                // parse the authored value so numbers/booleans/objects become typed JSON.
                const json* pExisting = NULL;
                std::error_code ecGet;
                const json& existing = jsonpointer::get(j, sElementPath, ecGet);
                if (!ecGet)
                {
                    pExisting = &existing;
                }

                json newValue;
                std::string convError;
                if (!ConvertAuthoredValue(valueUtf8, iValueType, wzCulture, pExisting, newValue, convError))
                {
                    WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - Value for path '%s' in file '%ls' does not convert to ValueType %s: %s",
                           sElementPath.c_str(), wzFile, JsonValueTypeName(iValueType), fSensitive ? JSON_SENSITIVE_MASK : convError.c_str());
                    return E_INVALIDARG;
                }

                // jsonpointer::add sets the value whether or not the path exists (insert_or_assign),
                // with create_if_missing=true so intermediate objects are created, allowing a nested
                // pointer (e.g. /Application/Name) to be built from an empty/partial document.
                jsonpointer::add(j, sElementPath, newValue, true, ec);

                if (ec) {
                    WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - JSONPointer add failed for path '%s' in file '%ls': %s",
                           sElementPath.c_str(), wzFile, ec.message().c_str());
                    return E_FAIL;
                }

                hr = WriteJsonOutput(wzFile, j);
                if (FAILED(hr))
                {
                    return hr;
                }
                WcaLog(LOGMSG_VERBOSE, "WixJsonFile: Successfully set path '%s' in file '%ls'", sElementPath.c_str(), wzFile);
            }
            else {

                json query = jsonpath::json_query(j, sElementPath);

                WcaLog(LOGMSG_VERBOSE, "WixJsonFile: JSONPath query '%s' found %d element(s) in file '%ls'",
                       sElementPath.c_str(), query.size(), wzFile);

                if (!query.empty()) {
                    // Type-preserving update (ValueType=auto): existing string values stay strings;
                    // anything else takes the parsed (typed) form of the authored value with string
                    // fallback. An explicit ValueType converts strictly and is the same for every match.
                    std::string convError;
                    bool convFailed = false;
                    auto f = [&](const std::string& /*path*/, json& value)
                        {
                            json converted;
                            if (ConvertAuthoredValue(valueUtf8, iValueType, wzCulture, &value, converted, convError))
                            {
                                value = converted;
                            }
                            else
                            {
                                convFailed = true;
                            }
                        };

                    jsonpath::json_replace(j, sElementPath, f);

                    if (convFailed)
                    {
                        WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - Value for path '%s' in file '%ls' does not convert to ValueType %s: %s",
                               sElementPath.c_str(), wzFile, JsonValueTypeName(iValueType), fSensitive ? JSON_SENSITIVE_MASK : convError.c_str());
                        return E_INVALIDARG;
                    }

                    WcaLog(LOGMSG_STANDARD, "WixJsonFile: Successfully updated path '%s' in file '%ls' with value '%s'",
                           sElementPath.c_str(), wzFile, fSensitive ? JSON_SENSITIVE_MASK : valueUtf8.c_str());

                    hr = WriteJsonOutput(wzFile, j);
                    if (FAILED(hr))
                    {
                        return hr;
                    }
                }
                else if (createIfMissing) {
                    std::vector<DeterministicPathSegment> segments;
                    if (!ParseDeterministicJsonPath(sElementPath, segments))
                    {
                        WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - CreateIfMissing=\"yes\" requires a deterministic JSONPath (no wildcards/filters/recursive descent): '%s'",
                               sElementPath.c_str());
                        return E_INVALIDARG;
                    }

                    json newValue;
                    std::string convError;
                    if (!ConvertAuthoredValue(valueUtf8, iValueType, wzCulture, NULL, newValue, convError))
                    {
                        WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - Value for path '%s' in file '%ls' does not convert to ValueType %s: %s",
                               sElementPath.c_str(), wzFile, JsonValueTypeName(iValueType), fSensitive ? JSON_SENSITIVE_MASK : convError.c_str());
                        return E_INVALIDARG;
                    }

                    hr = UpsertDeterministicJsonPath(j, segments, newValue);
                    if (FAILED(hr))
                    {
                        WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - CreateIfMissing failed for path '%s' in file '%ls' (hr=0x%08X)",
                               sElementPath.c_str(), wzFile, static_cast<unsigned int>(hr));
                        return hr;
                    }

                    hr = WriteJsonOutput(wzFile, j);
                    if (FAILED(hr))
                    {
                        return hr;
                    }
                    WcaLog(LOGMSG_VERBOSE, "WixJsonFile: Created missing path '%s' in file '%ls'",
                           sElementPath.c_str(), wzFile);
                }
                else {
                    WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - No elements found at path '%s' in file '%ls'. Ensure the path exists or use CreateIfMissing=\"yes\" / createJsonPointerValue action to create it.",
                           sElementPath.c_str(), wzFile);

                    return HRESULT_FROM_WIN32(ERROR_OBJECT_NOT_FOUND);
                }
            }
        }
        else {
            WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - Unable to locate file '%ls'. Verify the file exists and the path is correct.", wzFile);
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        }
        return S_OK;
    }
    catch (_com_error& e)
    {
        WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - Encountered COM error while processing file '%ls': %ls", wzFile, e.ErrorMessage());
        return E_FAIL;
    }
    catch (std::exception& e)
    {
        WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - Encountered exception while processing file '%ls': %s", wzFile, e.what());
        return E_FAIL;
    }
    catch (...)
    {
        WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - Encountered unknown error while processing file '%ls'", wzFile);
        return E_FAIL;
    }
}
