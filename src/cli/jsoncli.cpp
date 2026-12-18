// jsoncli - command-line harness for the WixJsonFileExtension JSON operations.
//
// Runs the same transform code the deferred custom action runs, against a JSON file on disk,
// outside of any MSI. Use it to check an ElementPath, preview what an action does to a sample
// configuration file, or reproduce a failing operation from an install log. Values are taken
// literally: nothing is MSI-formatted here, so pass the already-expanded value ([PROPERTY]
// references are not resolved) and unescaped brackets (write $.a[0], not $.a[\[]0[\]]).
//
// The custom action's own WcaLog messages are not visible outside an MSI session; the harness
// prints the before/after snapshot and the HRESULT of the operation instead.

#include "stdafx.h"
#include "JsonFile.h"

#include <cstdio>
#include <cwchar>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

static int Usage()
{
    std::fputws(
        L"Usage:\n"
        L"  jsoncli <action> <jsonFile> <elementPath> [value] [options]\n"
        L"  jsoncli readValue <jsonFile> <elementPath> [--default <value>]\n"
        L"  jsoncli validateSchema <jsonFile> <schemaFile>\n"
        L"  jsoncli --wxs <file.wxs> [--file <override.json>] [--prop NAME=VALUE ...] [--apply] [--quiet]\n"
        L"\n"
        L"Actions (as authored in JsonFile/@Action):\n"
        L"  setValue, createJsonPointerValue, replaceJsonValue, deleteValue,\n"
        L"  appendArray, insertArray, removeArrayElement, distinctValues,\n"
        L"  mergeJson, mergeFile, readValue, validateSchema\n"
        L"\n"
        L"Options:\n"
        L"  --type <t>         ValueType: auto (default), string, number, boolean, null, json, date\n"
        L"  --culture <name>   culture for --type number/date, e.g. de-DE (default: invariant)\n"
        L"  --index <n>        insertArray position (-1 appends)\n"
        L"  --schema <file>    validate the file against this JSON schema after the operation\n"
        L"  --only-if-exists      skip the operation when elementPath does not exist (OnlyIfExists=\"yes\")\n"
        L"  --only-if-not-exists  skip the operation when elementPath already exists (OnlyIfNotExists=\"yes\")\n"
        L"  --allow-comments      accept //, /* */ comments and trailing commas when parsing (AllowComments=\"yes\")\n"
        L"  --create-file         create the target JSON file if missing before applying (CreateFile=\"yes\")\n"
        L"  --create-if-missing   create missing intermediate objects on setValue JSONPath (CreateIfMissing=\"yes\")\n"
        L"  --sensitive           mask value and before/after snapshots as '******' (Sensitive=\"yes\")\n"
        L"  --dry-run          report what would be done, write nothing (JSONEXT_DRYRUN=1)\n"
        L"  --quiet            print nothing but errors; rely on the exit code\n"
        L"\n"
        L"Exit code 0 on success, 1 when the operation fails, 2 for a usage error.\n"
        L"ElementPath is a JSONPath, except for createJsonPointerValue which takes a JSON Pointer.\n",
        stdout);
    return 2;
}

static bool ActionFlags(const std::wstring& action, int& flags)
{
    struct { const wchar_t* name; int flag; } table[] =
    {
        { L"setValue", 1 << FLAG_SETVALUE },
        { L"createJsonPointerValue", 1 << FLAG_CREATEVALUE },
        { L"replaceJsonValue", 1 << FLAG_REPLACEJSONVALUE },
        { L"deleteValue", 1 << FLAG_DELETEVALUE },
        { L"appendArray", 1 << FLAG_APPENDARRAY },
        { L"insertArray", 1 << FLAG_INSERTARRAY },
        { L"removeArrayElement", 1 << FLAG_REMOVEARRAYELEMENT },
        { L"distinctValues", 1 << FLAG_DISTINCTVALUES },
        { L"mergeJson", 1 << FLAG_MERGEJSON },
        { L"mergeFile", 1 << FLAG_MERGEFILE },
    };
    for (const auto& entry : table)
    {
        if (action == entry.name)
        {
            flags = entry.flag;
            return true;
        }
    }
    return false;
}

static int ReadValue(const std::wstring& file, const std::wstring& elementPath, const std::wstring& defaultValue, bool allowComments, bool quiet)
{
    try
    {
        std::string pathUtf8;
        if (FAILED(WideToUtf8(elementPath.c_str(), pathUtf8)))
        {
            std::fwprintf(stderr, L"error: element path is not valid UTF-16\n");
            return 1;
        }

        std::wstring normFile = NormalizeWindowsPath(file.c_str());
        if (!fs::exists(fs::path(normFile)))
        {
            if (!quiet) std::fwprintf(stderr, L"file not found, default applies: %ls\n", file.c_str());
            std::fwprintf(stdout, L"%ls\n", defaultValue.c_str());
            return 0;
        }

        json j;
        HRESULT hrRead = ReadJsonDocument(file.c_str(), j, allowComments);
        if (FAILED(hrRead))
        {
            std::fwprintf(stderr, L"error: failed to read %ls (hr=0x%08X)\n", file.c_str(), static_cast<unsigned int>(hrRead));
            return 1;
        }
        json result = jsonpath::json_query(j, pathUtf8);
        if (result.empty())
        {
            if (!quiet) std::fwprintf(stderr, L"no match, default applies\n");
            std::fwprintf(stdout, L"%ls\n", defaultValue.c_str());
            return 0;
        }

        json match = (result.is_array() && !result.empty()) ? result.at(0) : result;
        std::string valueUtf8 = match.is_string() ? match.as<std::string>() : match.to_string();
        std::wstring value;
        if (FAILED(Utf8ToWide(valueUtf8.c_str(), value)))
        {
            std::fwprintf(stderr, L"error: value is not valid UTF-8\n");
            return 1;
        }
        std::fwprintf(stdout, L"%ls\n", value.c_str());
        return 0;
    }
    catch (const std::exception& e)
    {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}

static std::wstring UnescapeXmlEntities(const std::wstring& s)
{
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == L'&')
        {
            if (s.compare(i, 5, L"&amp;") == 0) { out.push_back(L'&'); i += 4; continue; }
            if (s.compare(i, 4, L"&lt;") == 0) { out.push_back(L'<'); i += 3; continue; }
            if (s.compare(i, 4, L"&gt;") == 0) { out.push_back(L'>'); i += 3; continue; }
            if (s.compare(i, 6, L"&quot;") == 0) { out.push_back(L'"'); i += 5; continue; }
            if (s.compare(i, 6, L"&apos;") == 0) { out.push_back(L'\''); i += 5; continue; }
        }
        out.push_back(s[i]);
    }
    return out;
}

static std::wstring ResolveMsiFormatting(const std::wstring& text, const std::map<std::wstring, std::wstring>& props)
{
    std::wstring out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text.compare(i, 4, L"[\\[]") == 0) { out.push_back(L'['); i += 3; continue; }
        if (text.compare(i, 4, L"[\\]]") == 0) { out.push_back(L']'); i += 3; continue; }
        if (text[i] == L'[')
        {
            size_t close = text.find(L']', i + 1);
            if (close != std::wstring::npos)
            {
                std::wstring key = text.substr(i + 1, close - i - 1);
                auto it = props.find(key);
                if (it != props.end())
                {
                    out.append(it->second);
                    i = close;
                    continue;
                }
            }
        }
        out.push_back(text[i]);
    }
    return out;
}

static std::map<std::wstring, std::wstring> ParseXmlAttributes(const std::wstring& tagBody)
{
    std::map<std::wstring, std::wstring> attrs;
    size_t i = 0;
    while (i < tagBody.size())
    {
        while (i < tagBody.size() && (tagBody[i] == L' ' || tagBody[i] == L'\t' || tagBody[i] == L'\r' || tagBody[i] == L'\n')) ++i;
        size_t nameStart = i;
        while (i < tagBody.size() && tagBody[i] != L'=' && tagBody[i] != L' ' && tagBody[i] != L'/' && tagBody[i] != L'>') ++i;
        if (i == nameStart || i >= tagBody.size()) break;
        std::wstring name = tagBody.substr(nameStart, i - nameStart);
        while (i < tagBody.size() && (tagBody[i] == L' ' || tagBody[i] == L'\t')) ++i;
        if (i >= tagBody.size() || tagBody[i] != L'=') continue;
        ++i;
        while (i < tagBody.size() && (tagBody[i] == L' ' || tagBody[i] == L'\t')) ++i;
        if (i >= tagBody.size() || (tagBody[i] != L'"' && tagBody[i] != L'\'')) continue;
        wchar_t quote = tagBody[i++];
        size_t valStart = i;
        while (i < tagBody.size() && tagBody[i] != quote) ++i;
        std::wstring val = UnescapeXmlEntities(tagBody.substr(valStart, i - valStart));
        if (i < tagBody.size()) ++i;
        attrs[name] = val;
    }
    return attrs;
}

static bool IsYes(const std::wstring& v)
{
    return 0 == _wcsicmp(v.c_str(), L"yes") || 0 == _wcsicmp(v.c_str(), L"true") || v == L"1";
}

static int RunWxsPreview(const std::wstring& wxsPath, const std::wstring& fileOverride,
                         const std::map<std::wstring, std::wstring>& props, bool apply, bool quiet)
{
    std::string utf8;
    HRESULT hrRead = ReadJsonTextUtf8(wxsPath.c_str(), utf8, NULL);
    if (FAILED(hrRead))
    {
        std::fwprintf(stderr, L"error: failed to read %ls (hr=0x%08X)\n", wxsPath.c_str(), static_cast<unsigned int>(hrRead));
        return 1;
    }

    std::wstring content;
    if (FAILED(Utf8ToWide(utf8.c_str(), content)))
    {
        std::fwprintf(stderr, L"error: failed to decode %ls as UTF-8\n", wxsPath.c_str());
        return 1;
    }

    std::map<std::wstring, std::wstring> txDefaults;
    int opsRun = 0;
    int opsFailed = 0;
    size_t pos = 0;

    while ((pos = content.find(L'<', pos)) != std::wstring::npos)
    {
        if (content.compare(pos, 4, L"<!--") == 0)
        {
            size_t endComment = content.find(L"-->", pos + 4);
            pos = (endComment == std::wstring::npos) ? content.size() : endComment + 3;
            continue;
        }
        size_t endTag = content.find(L'>', pos + 1);
        if (endTag == std::wstring::npos) break;

        std::wstring tag = content.substr(pos + 1, endTag - pos - 1);
        pos = endTag + 1;

        if (tag.empty() || tag[0] == L'?' || tag[0] == L'!') continue;
        bool isClosing = tag[0] == L'/';
        size_t nameStart = isClosing ? 1 : 0;
        size_t nameEnd = nameStart;
        while (nameEnd < tag.size() && tag[nameEnd] != L' ' && tag[nameEnd] != L'\t' &&
               tag[nameEnd] != L'\r' && tag[nameEnd] != L'\n' && tag[nameEnd] != L'/')
        {
            ++nameEnd;
        }
        std::wstring fullName = tag.substr(nameStart, nameEnd - nameStart);
        size_t colon = fullName.find(L':');
        std::wstring localName = (colon == std::wstring::npos) ? fullName : fullName.substr(colon + 1);

        if (isClosing)
        {
            if (localName == L"JsonTransaction") txDefaults.clear();
            continue;
        }

        std::wstring attrPart = tag.substr(nameEnd);
        bool selfClosing = !tag.empty() && tag.back() == L'/';
        auto attrs = ParseXmlAttributes(attrPart);

        if (localName == L"JsonTransaction")
        {
            txDefaults = selfClosing ? std::map<std::wstring, std::wstring>{} : attrs;
            continue;
        }
        if (localName != L"JsonFile") continue;

        auto getAttr = [&](const wchar_t* name) -> std::wstring
        {
            auto it = attrs.find(name);
            if (it != attrs.end()) return it->second;
            auto tx = txDefaults.find(name);
            return (tx != txDefaults.end()) ? tx->second : L"";
        };

        std::wstring action = getAttr(L"Action");
        if (action.empty()) action = L"setValue";
        std::wstring file = !fileOverride.empty() ? fileOverride : ResolveMsiFormatting(getAttr(L"File"), props);
        std::wstring elementPath = ResolveMsiFormatting(getAttr(L"ElementPath"), props);
        std::wstring value = ResolveMsiFormatting(getAttr(L"Value"), props);
        std::wstring schema = ResolveMsiFormatting(getAttr(L"SchemaFile"), props);
        std::wstring culture = getAttr(L"Culture");
        int index = getAttr(L"Index").empty() ? -1 : _wtoi(getAttr(L"Index").c_str());

        if (action == L"readValue")
        {
            if (!quiet)
            {
                std::fwprintf(stdout, L"[%ls] readValue %ls in %ls -> [%ls]\n",
                    getAttr(L"Id").c_str(), elementPath.c_str(), file.c_str(), getAttr(L"Property").c_str());
            }
            ++opsRun;
            continue;
        }

        int flags = 0;
        if (!ActionFlags(action, flags))
        {
            std::fwprintf(stderr, L"error: unknown Action '%ls' on JsonFile Id='%ls'\n", action.c_str(), getAttr(L"Id").c_str());
            ++opsFailed;
            continue;
        }

        if (IsYes(getAttr(L"OnlyIfExists"))) flags |= 1 << FLAG_ONLYIFEXISTS;
        if (IsYes(getAttr(L"OnlyIfNotExists"))) flags |= 1 << FLAG_ONLYIFNOTEXISTS;
        if (IsYes(getAttr(L"AllowComments"))) flags |= 1 << FLAG_ALLOWCOMMENTS;
        if (IsYes(getAttr(L"CreateFile"))) flags |= 1 << FLAG_CREATEFILE;
        if (IsYes(getAttr(L"CreateIfMissing"))) flags |= 1 << FLAG_CREATEIFMISSING;
        if (IsYes(getAttr(L"Sensitive"))) flags |= 1 << FLAG_SENSITIVE;
        if (!schema.empty()) flags |= 1 << FLAG_VALIDATESCHEMA;

        int valueType = jvtAuto;
        std::wstring vt = getAttr(L"ValueType");
        if (!vt.empty())
        {
            const wchar_t* names[] = { L"auto", L"string", L"number", L"boolean", L"null", L"json", L"date" };
            for (int i = 0; i < 7; ++i) { if (vt == names[i]) valueType = i; }
        }

        int options = apply ? 0 : JSON_OPTION_DRYRUN;
        JSON_OPERATION_TRACE trace;
        HRESULT hr = UpdateJsonFile(file.c_str(), elementPath.c_str(), value.c_str(), flags, index,
            schema.c_str(), options, &trace, valueType, culture.empty() ? NULL : culture.c_str());
        ++opsRun;
        if (FAILED(hr)) ++opsFailed;

        if (!quiet || FAILED(hr))
        {
            FILE* out = FAILED(hr) ? stderr : stdout;
            std::fwprintf(out, L"[%ls] %ls %ls in %ls -> %hs (hr=0x%08X)\n",
                getAttr(L"Id").c_str(), action.c_str(), elementPath.c_str(), file.c_str(),
                trace.outcome.c_str(), static_cast<unsigned int>(hr));
        }
    }

    if (!quiet)
    {
        std::fwprintf(stdout, L"WXS %ls complete: %d operation(s), %d failed\n",
            apply ? L"apply" : L"dry-run preview", opsRun, opsFailed);
    }
    return opsFailed == 0 ? 0 : 1;
}

int wmain(int argc, wchar_t* argv[])
{
    if (argc < 3)
    {
        return Usage();
    }

    std::wstring action = argv[1];
    if (action == L"--wxs")
    {
        std::wstring wxsPath = argv[2];
        std::wstring fileOverride;
        std::map<std::wstring, std::wstring> props;
        bool apply = false;
        bool quiet = false;
        for (int i = 3; i < argc; ++i)
        {
            std::wstring opt = argv[i];
            if (opt == L"--file" && i + 1 < argc) { fileOverride = argv[++i]; }
            else if (opt == L"--prop" && i + 1 < argc)
            {
                std::wstring kv = argv[++i];
                size_t eq = kv.find(L'=');
                if (eq != std::wstring::npos) props[kv.substr(0, eq)] = kv.substr(eq + 1);
            }
            else if (opt == L"--apply") { apply = true; }
            else if (opt == L"--dry-run") { apply = false; }
            else if (opt == L"--quiet") { quiet = true; }
            else { std::fwprintf(stderr, L"unknown option: %ls\n", opt.c_str()); return Usage(); }
        }
        return RunWxsPreview(wxsPath, fileOverride, props, apply, quiet);
    }

    std::wstring file = argv[2];
    std::wstring elementPath;
    std::wstring value;
    std::wstring schema;
    std::wstring defaultValue;
    std::wstring culture;
    int valueType = jvtAuto;
    int index = -1;
    int options = 0;
    int flags = 0;
    bool onlyIfExists = false;
    bool onlyIfNotExists = false;
    bool allowComments = false;
    bool createFile = false;
    bool createIfMissing = false;
    bool sensitive = false;
    bool quiet = false;

    if (action == L"--help" || action == L"-h" || action == L"/?")
    {
        return Usage();
    }

    if (action == L"validateSchema")
    {
        if (argc < 4) return Usage();
        schema = argv[3];
        HRESULT hr = ValidateJsonSchema(file.c_str(), schema.c_str());
        std::fwprintf(SUCCEEDED(hr) ? stdout : stderr, L"validateSchema %ls against %ls: %ls (hr=0x%08X)\n",
            file.c_str(), schema.c_str(), SUCCEEDED(hr) ? L"valid" : L"INVALID", static_cast<unsigned int>(hr));
        return SUCCEEDED(hr) ? 0 : 1;
    }

    if (argc < 4) return Usage();
    elementPath = argv[3];

    int next = 4;
    if (next < argc && std::wcsncmp(argv[next], L"--", 2) != 0)
    {
        value = argv[next++];
    }

    for (; next < argc; ++next)
    {
        std::wstring opt = argv[next];
        if (opt == L"--index" && next + 1 < argc) { index = _wtoi(argv[++next]); }
        else if (opt == L"--type" && next + 1 < argc)
        {
            std::wstring t = argv[++next];
            const wchar_t* names[] = { L"auto", L"string", L"number", L"boolean", L"null", L"json", L"date" };
            valueType = -1;
            for (int i = 0; i < 7; ++i) { if (t == names[i]) valueType = i; }
            if (valueType < 0) { std::fwprintf(stderr, L"unknown --type: %ls\n", t.c_str()); return Usage(); }
        }
        else if (opt == L"--culture" && next + 1 < argc) { culture = argv[++next]; }
        else if (opt == L"--schema" && next + 1 < argc) { schema = argv[++next]; }
        else if (opt == L"--default" && next + 1 < argc) { defaultValue = argv[++next]; }
        else if (opt == L"--only-if-exists") { onlyIfExists = true; }
        else if (opt == L"--only-if-not-exists") { onlyIfNotExists = true; }
        else if (opt == L"--allow-comments") { allowComments = true; }
        else if (opt == L"--create-file") { createFile = true; }
        else if (opt == L"--create-if-missing") { createIfMissing = true; }
        else if (opt == L"--sensitive") { sensitive = true; }
        else if (opt == L"--dry-run") { options |= JSON_OPTION_DRYRUN; }
        else if (opt == L"--quiet") { quiet = true; }
        else
        {
            std::fwprintf(stderr, L"unknown option: %ls\n", opt.c_str());
            return Usage();
        }
    }

    if (action == L"readValue")
    {
        if (sensitive)
        {
            std::fwprintf(stderr, L"--sensitive is not supported with readValue (readValue writes the matched value to stdout)\n");
            return 2;
        }
        return ReadValue(file, elementPath, defaultValue, allowComments, quiet);
    }

    if (!ActionFlags(action, flags))
    {
        std::fwprintf(stderr, L"unknown action: %ls\n", action.c_str());
        return Usage();
    }
    if (onlyIfExists && onlyIfNotExists)
    {
        std::fwprintf(stderr, L"--only-if-exists and --only-if-not-exists cannot be used together\n");
        return 2;
    }
    if (onlyIfExists) flags |= 1 << FLAG_ONLYIFEXISTS;
    if (onlyIfNotExists) flags |= 1 << FLAG_ONLYIFNOTEXISTS;
    if (allowComments) flags |= 1 << FLAG_ALLOWCOMMENTS;
    if (createFile) flags |= 1 << FLAG_CREATEFILE;
    if (createIfMissing) flags |= 1 << FLAG_CREATEIFMISSING;
    if (sensitive) flags |= 1 << FLAG_SENSITIVE;
    if (!schema.empty()) flags |= 1 << FLAG_VALIDATESCHEMA;

    JSON_OPERATION_TRACE trace;
    HRESULT hr = UpdateJsonFile(file.c_str(), elementPath.c_str(), value.c_str(), flags, index, schema.c_str(), options, &trace,
                                valueType, culture.empty() ? NULL : culture.c_str());

    if (!quiet)
    {
        std::fwprintf(stdout, L"%ls %ls in %ls\n", action.c_str(), elementPath.c_str(), file.c_str());
        std::fprintf(stdout, "  before:  %s\n", trace.before.c_str());
        if (!trace.after.empty())
        {
            std::fprintf(stdout, "  after:   %s\n", trace.after.c_str());
        }
        std::fprintf(stdout, "  outcome: %s (hr=0x%08X)\n", trace.outcome.c_str(), static_cast<unsigned int>(hr));
    }
    else if (FAILED(hr))
    {
        std::fwprintf(stderr, L"%ls failed (hr=0x%08X)\n", action.c_str(), static_cast<unsigned int>(hr));
    }

    return SUCCEEDED(hr) ? 0 : 1;
}
