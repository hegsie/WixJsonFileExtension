#include "stdafx.h"
#include "JsonFile.h"

void ApplyJsonMergePatch(json& target, const json& patch)
{
    if (!patch.is_object())
    {
        target = patch;
        return;
    }

    if (!target.is_object())
    {
        target = json(jsoncons::json_object_arg);
    }

    for (const auto& member : patch.object_range())
    {
        const std::string& key = member.key();
        const json& value = member.value();
        if (value.is_null())
        {
            target.erase(key);
        }
        else if (target.contains(key))
        {
            ApplyJsonMergePatch(target[key], value);
        }
        else
        {
            json empty(jsoncons::json_object_arg);
            ApplyJsonMergePatch(empty, value);
            target.insert_or_assign(key, std::move(empty));
        }
    }
}

static HRESULT ApplyMergeAtElementPath(const std::wstring& filePath, const std::string& elementPath, const json& patch, bool fAllowComments, bool fSensitive)
{
    HRESULT hr = S_OK;

    try
    {
        json doc;
        hr = ReadJsonDocument(filePath.c_str(), doc, fAllowComments);
        if (FAILED(hr))
        {
            return hr;
        }

        if (elementPath.empty() || elementPath == "$" || elementPath == "/")
        {
            ApplyJsonMergePatch(doc, patch);
        }
        else if (elementPath[0] == '/')
        {
            if (jsoncons::jsonpointer::contains(doc, elementPath))
            {
                json existing = jsoncons::jsonpointer::get(doc, elementPath);
                ApplyJsonMergePatch(existing, patch);
                jsoncons::jsonpointer::replace(doc, elementPath, existing);
            }
            else
            {
                json created(jsoncons::json_object_arg);
                ApplyJsonMergePatch(created, patch);
                jsoncons::jsonpointer::add(doc, elementPath, created, true);
            }
        }
        else
        {
            bool matched = false;
            auto mergeCallback = [&patch, &matched](const std::string& /*path*/, json& val)
            {
                ApplyJsonMergePatch(val, patch);
                matched = true;
            };
            jsonpath::json_replace(doc, elementPath, mergeCallback);
            if (!matched)
            {
                WcaLog(LOGMSG_STANDARD, "WixJsonFile: MergeJsonPath matched no nodes for path '%hs'", elementPath.c_str());
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            }
        }

        hr = WriteJsonOutput(filePath.c_str(), doc);
        ExitOnFailure(hr, "Failed to write merged JSON output");
    }
    catch (const std::exception& e)
    {
        hr = E_INVALIDARG;
        WcaLog(LOGMSG_STANDARD, "WixJsonFile: Exception in ApplyMergeAtElementPath: %hs",
            fSensitive ? JSON_SENSITIVE_MASK : e.what());
    }

LExit:
    return hr;
}

HRESULT MergeJsonPath(const std::wstring& filePath, const std::string& elementPath, const std::string& patchJsonText, bool fAllowComments, bool fSensitive)
{
    try
    {
        std::string text = fAllowComments ? StripJsonCommentsAndTrailingCommas(patchJsonText) : patchJsonText;
        json patch = json::parse(text);
        return ApplyMergeAtElementPath(filePath, elementPath, patch, fAllowComments, fSensitive);
    }
    catch (const std::exception& e)
    {
        WcaLog(LOGMSG_STANDARD, "WixJsonFile: Failed to parse mergeJson patch: %hs",
            fSensitive ? JSON_SENSITIVE_MASK : e.what());
        return E_INVALIDARG;
    }
}

HRESULT MergeJsonFile(const std::wstring& filePath, const std::string& elementPath, const std::wstring& overlayFilePath, bool fAllowComments, bool fSensitive)
{
    try
    {
        json patch;
        HRESULT hr = ReadJsonDocument(overlayFilePath.c_str(), patch, fAllowComments);
        if (FAILED(hr))
        {
            WcaLog(LOGMSG_STANDARD, "WixJsonFile: Failed to read mergeFile overlay '%ls' (hr=0x%08X)",
                fSensitive ? JSON_SENSITIVE_MASK_W : overlayFilePath.c_str(), hr);
            return hr;
        }
        return ApplyMergeAtElementPath(filePath, elementPath, patch, fAllowComments, fSensitive);
    }
    catch (const std::exception& e)
    {
        WcaLog(LOGMSG_STANDARD, "WixJsonFile: Failed to parse mergeFile overlay '%ls': %hs",
            fSensitive ? JSON_SENSITIVE_MASK_W : overlayFilePath.c_str(),
            fSensitive ? JSON_SENSITIVE_MASK : e.what());
        return E_INVALIDARG;
    }
}
