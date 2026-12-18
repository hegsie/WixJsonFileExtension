#include "stdafx.h"
#include "JsonFile.h"
#include <iterator>

// Not defined when _WIN32_WINNT targets pre-Vista (see targetver.h); the flag is simply
// ignored by ReplaceFileW on systems that do not support it.
#ifndef REPLACEFILE_IGNORE_ACL_ERRORS
#define REPLACEFILE_IGNORE_ACL_ERRORS 0x00000004
#endif

static const int FILE_LOCK_MAX_ATTEMPTS = 5;
static const DWORD FILE_LOCK_INITIAL_DELAY_MS = 25;

bool IsTransientFileLockError(DWORD dwError)
{
    return dwError == ERROR_SHARING_VIOLATION ||
           dwError == ERROR_LOCK_VIOLATION ||
           dwError == ERROR_ACCESS_DENIED;
}

// Adds the Windows extended-length prefix (\\?\ or \\?\UNC\) when an absolute path approaches
// or exceeds MAX_PATH (leaving headroom for temporary suffixes such as ".wixjson.tmp").
std::wstring NormalizeWindowsPath(__in_z LPCWSTR wzPath)
{
    if (NULL == wzPath || L'\0' == *wzPath)
    {
        return L"";
    }

    std::wstring path(wzPath);
    if (path.rfind(L"\\\\?\\", 0) == 0 || path.rfind(L"\\\\.\\", 0) == 0)
    {
        return path;
    }

    if (path.size() < static_cast<size_t>(MAX_PATH - 16))
    {
        return path;
    }

    // Extended-length paths require backslashes.
    for (wchar_t& ch : path)
    {
        if (ch == L'/')
        {
            ch = L'\\';
        }
    }

    if (path.size() >= 2 && path[0] == L'\\' && path[1] == L'\\')
    {
        return L"\\\\?\\UNC\\" + path.substr(2);
    }

    if (path.size() >= 3 && path[1] == L':' && path[2] == L'\\')
    {
        return L"\\\\?\\" + path;
    }

    return path;
}

// Canonical case- and separator-insensitive key for comparing Windows file paths across
// scheduler and deferred-execution maps/sets (e.g. C:\Config\a.json == c:/config/./a.json).
std::wstring NormalizePathKey(__in_z LPCWSTR wzPath)
{
    if (NULL == wzPath || L'\0' == *wzPath)
    {
        return L"";
    }

    std::wstring path(wzPath);
    for (wchar_t& ch : path)
    {
        if (ch == L'/')
        {
            ch = L'\\';
        }
    }

    if (path.size() >= 8 && 0 == _wcsnicmp(path.c_str(), L"\\\\?\\UNC\\", 8))
    {
        path = L"\\\\" + path.substr(8);
    }
    else if (path.rfind(L"\\\\?\\", 0) == 0)
    {
        path = path.substr(4);
    }

    std::wstring normalized = fs::path(path).lexically_normal().wstring();
    if (!normalized.empty())
    {
        int cch = ::LCMapStringEx(
            LOCALE_NAME_INVARIANT,
            LCMAP_UPPERCASE,
            normalized.c_str(),
            static_cast<int>(normalized.size()),
            nullptr,
            0,
            nullptr,
            nullptr,
            0);
        if (cch > 0)
        {
            std::wstring folded(static_cast<size_t>(cch), L'\0');
            if (::LCMapStringEx(
                    LOCALE_NAME_INVARIANT,
                    LCMAP_UPPERCASE,
                    normalized.c_str(),
                    static_cast<int>(normalized.size()),
                    &folded[0],
                    cch,
                    nullptr,
                    nullptr,
                    0) > 0)
            {
                return folded;
            }
        }
    }
    return normalized;
}

// Reads a JSON file's raw bytes with bounded retry on transient sharing violations, detects its
// BOM/encoding (UTF-8, UTF-8 with BOM, UTF-16LE, UTF-16BE), and decodes the content to UTF-8.
HRESULT ReadJsonTextUtf8(__in_z LPCWSTR wzFile, std::string& utf8Out, __out_opt eJsonEncoding* pEncoding)
{
    utf8Out.clear();
    if (pEncoding)
    {
        *pEncoding = jeUtf8;
    }

    if (NULL == wzFile || L'\0' == *wzFile)
    {
        return E_INVALIDARG;
    }

    std::wstring normPath = NormalizeWindowsPath(wzFile);
    HANDLE hFile = INVALID_HANDLE_VALUE;
    DWORD dwLastError = ERROR_SUCCESS;

    for (int attempt = 0; attempt < FILE_LOCK_MAX_ATTEMPTS; ++attempt)
    {
        hFile = ::CreateFileW(normPath.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hFile != INVALID_HANDLE_VALUE)
        {
            break;
        }

        dwLastError = ::GetLastError();
        if (!IsTransientFileLockError(dwLastError) || attempt + 1 >= FILE_LOCK_MAX_ATTEMPTS)
        {
            return HRESULT_FROM_WIN32(dwLastError ? dwLastError : ERROR_OPEN_FAILED);
        }

        ::Sleep(FILE_LOCK_INITIAL_DELAY_MS << attempt);
    }

    std::string raw;
    LARGE_INTEGER fileSize{};
    if (::GetFileSizeEx(hFile, &fileSize) && fileSize.QuadPart > 0)
    {
        raw.reserve(static_cast<size_t>(fileSize.QuadPart));
    }

    char buffer[8192];
    DWORD cbRead = 0;
    BOOL fReadOk = TRUE;
    while ((fReadOk = ::ReadFile(hFile, buffer, sizeof(buffer), &cbRead, NULL)) != FALSE && cbRead > 0)
    {
        raw.append(buffer, cbRead);
    }
    DWORD dwReadError = fReadOk ? ERROR_SUCCESS : ::GetLastError();
    ::CloseHandle(hFile);

    if (!fReadOk)
    {
        return HRESULT_FROM_WIN32(dwReadError ? dwReadError : ERROR_READ_FAULT);
    }

    eJsonEncoding encoding = jeUtf8;
    if (raw.size() >= 3 &&
        static_cast<unsigned char>(raw[0]) == 0xEF &&
        static_cast<unsigned char>(raw[1]) == 0xBB &&
        static_cast<unsigned char>(raw[2]) == 0xBF)
    {
        encoding = jeUtf8Bom;
        utf8Out.assign(raw.data() + 3, raw.size() - 3);
    }
    else if (raw.size() >= 2 &&
             static_cast<unsigned char>(raw[0]) == 0xFF &&
             static_cast<unsigned char>(raw[1]) == 0xFE)
    {
        encoding = jeUtf16Le;
        size_t cch = (raw.size() - 2) / 2;
        std::wstring wide(cch, L'\0');
        for (size_t i = 0; i < cch; ++i)
        {
            unsigned char lo = static_cast<unsigned char>(raw[2 + i * 2]);
            unsigned char hi = static_cast<unsigned char>(raw[2 + i * 2 + 1]);
            wide[i] = static_cast<wchar_t>(lo | (hi << 8));
        }
        HRESULT hr = WideToUtf8(wide.c_str(), utf8Out);
        if (FAILED(hr))
        {
            return hr;
        }
    }
    else if (raw.size() >= 2 &&
             static_cast<unsigned char>(raw[0]) == 0xFE &&
             static_cast<unsigned char>(raw[1]) == 0xFF)
    {
        encoding = jeUtf16Be;
        size_t cch = (raw.size() - 2) / 2;
        std::wstring wide(cch, L'\0');
        for (size_t i = 0; i < cch; ++i)
        {
            unsigned char hi = static_cast<unsigned char>(raw[2 + i * 2]);
            unsigned char lo = static_cast<unsigned char>(raw[2 + i * 2 + 1]);
            wide[i] = static_cast<wchar_t>(lo | (hi << 8));
        }
        HRESULT hr = WideToUtf8(wide.c_str(), utf8Out);
        if (FAILED(hr))
        {
            return hr;
        }
    }
    else
    {
        utf8Out.swap(raw);
    }

    if (pEncoding)
    {
        *pEncoding = encoding;
    }
    return S_OK;
}

static thread_local bool g_allowJsonComments = false;

ScopedAllowJsonComments::ScopedAllowJsonComments(bool enable)
    : previous(g_allowJsonComments)
{
    g_allowJsonComments = enable;
}

ScopedAllowJsonComments::~ScopedAllowJsonComments()
{
    g_allowJsonComments = previous;
}

std::string StripJsonCommentsAndTrailingCommas(const std::string& input)
{
    std::string noComments;
    noComments.reserve(input.size());
    bool inString = false;
    bool escaped = false;

    for (size_t i = 0; i < input.size(); ++i)
    {
        char c = input[i];
        if (inString)
        {
            noComments.push_back(c);
            if (escaped)
            {
                escaped = false;
            }
            else if (c == '\\')
            {
                escaped = true;
            }
            else if (c == '"')
            {
                inString = false;
            }
            continue;
        }

        if (c == '"')
        {
            inString = true;
            noComments.push_back(c);
            continue;
        }

        // Single-line // comment
        if (c == '/' && i + 1 < input.size() && input[i + 1] == '/')
        {
            i += 2;
            while (i < input.size() && input[i] != '\n' && input[i] != '\r')
            {
                ++i;
            }
            if (i < input.size())
            {
                noComments.push_back(input[i]);
            }
            continue;
        }

        // Block /* ... */ comment
        if (c == '/' && i + 1 < input.size() && input[i + 1] == '*')
        {
            i += 2;
            while (i + 1 < input.size() && !(input[i] == '*' && input[i + 1] == '/'))
            {
                if (input[i] == '\n' || input[i] == '\r')
                {
                    noComments.push_back(input[i]);
                }
                ++i;
            }
            if (i + 1 < input.size())
            {
                ++i; // consume '/'
            }
            continue;
        }

        noComments.push_back(c);
    }

    // Second pass: remove trailing commas before '}' or ']' outside string literals.
    std::string out;
    out.reserve(noComments.size());
    inString = false;
    escaped = false;

    for (size_t i = 0; i < noComments.size(); ++i)
    {
        char c = noComments[i];
        if (inString)
        {
            out.push_back(c);
            if (escaped)
            {
                escaped = false;
            }
            else if (c == '\\')
            {
                escaped = true;
            }
            else if (c == '"')
            {
                inString = false;
            }
            continue;
        }

        if (c == '"')
        {
            inString = true;
            out.push_back(c);
            continue;
        }

        if (c == ',')
        {
            size_t j = i + 1;
            while (j < noComments.size() &&
                   (noComments[j] == ' ' || noComments[j] == '\t' || noComments[j] == '\r' || noComments[j] == '\n'))
            {
                ++j;
            }
            if (j < noComments.size() && (noComments[j] == '}' || noComments[j] == ']'))
            {
                continue; // skip trailing comma
            }
        }

        out.push_back(c);
    }

    return out;
}

struct JsonFileBatchState
{
    std::wstring rawPath;
    std::wstring normPath;
    bool loaded = false;
    bool dirty = false;
    json doc;
    JSON_FILE_FORMAT format;
    JsonFileBatchState* prev = nullptr;
};

static thread_local JsonFileBatchState* g_pActiveJsonBatch = nullptr;

static bool BatchMatchesFile(__in_z LPCWSTR wzFile)
{
    if (!g_pActiveJsonBatch || !wzFile || !*wzFile)
    {
        return false;
    }
    return NormalizePathKey(wzFile) == g_pActiveJsonBatch->normPath;
}

ScopedJsonFileBatch::ScopedJsonFileBatch(__in_z LPCWSTR wzFile)
    : m_pState(new JsonFileBatchState())
{
    m_pState->rawPath = wzFile ? wzFile : L"";
    m_pState->normPath = NormalizePathKey(wzFile);
    m_pState->prev = g_pActiveJsonBatch;
    g_pActiveJsonBatch = m_pState;
}

ScopedJsonFileBatch::~ScopedJsonFileBatch()
{
    if (m_pState)
    {
        g_pActiveJsonBatch = m_pState->prev;
        delete m_pState;
        m_pState = nullptr;
    }
}

bool ScopedJsonFileBatch::IsDirty() const
{
    return m_pState && m_pState->dirty;
}

static HRESULT WriteJsonOutputDirect(__in_z LPCWSTR wzFile, const json& j, const JSON_FILE_FORMAT* pFormatOverride);

HRESULT ScopedJsonFileBatch::Commit()
{
    if (!m_pState || !m_pState->dirty)
    {
        return S_OK;
    }

    JsonFileBatchState* saved = g_pActiveJsonBatch;
    g_pActiveJsonBatch = m_pState->prev;
    HRESULT hr = WriteJsonOutputDirect(m_pState->rawPath.c_str(), m_pState->doc, &m_pState->format);
    g_pActiveJsonBatch = saved;
    if (SUCCEEDED(hr))
    {
        m_pState->dirty = false;
    }
    return hr;
}

HRESULT ReadJsonDocument(__in_z LPCWSTR wzFile, json& out, bool fAllowComments)
{
    if (BatchMatchesFile(wzFile))
    {
        if (!g_pActiveJsonBatch->loaded)
        {
            std::string utf8;
            HRESULT hr = ReadJsonTextUtf8(wzFile, utf8, NULL);
            if (FAILED(hr))
            {
                return hr;
            }
            g_pActiveJsonBatch->format = DetectJsonFileFormat(wzFile);
            if (fAllowComments || g_allowJsonComments)
            {
                utf8 = StripJsonCommentsAndTrailingCommas(utf8);
            }
            g_pActiveJsonBatch->doc = json::parse(utf8);
            g_pActiveJsonBatch->loaded = true;
        }
        out = g_pActiveJsonBatch->doc;
        return S_OK;
    }

    std::string utf8;
    HRESULT hr = ReadJsonTextUtf8(wzFile, utf8, NULL);
    if (FAILED(hr))
    {
        return hr;
    }

    if (fAllowComments || g_allowJsonComments)
    {
        utf8 = StripJsonCommentsAndTrailingCommas(utf8);
    }

    out = json::parse(utf8);
    return S_OK;
}

std::string EncodeJsonBytes(const std::string& utf8Text, eJsonEncoding encoding)
{
    if (encoding == jeUtf8)
    {
        return utf8Text;
    }

    if (encoding == jeUtf8Bom)
    {
        std::string out;
        out.reserve(3 + utf8Text.size());
        out.push_back(static_cast<char>(0xEF));
        out.push_back(static_cast<char>(0xBB));
        out.push_back(static_cast<char>(0xBF));
        out.append(utf8Text);
        return out;
    }

    std::wstring wide;
    if (FAILED(Utf8ToWide(utf8Text.c_str(), wide)))
    {
        return utf8Text;
    }

    std::string out;
    out.reserve(2 + wide.size() * 2);
    if (encoding == jeUtf16Le)
    {
        out.push_back(static_cast<char>(0xFF));
        out.push_back(static_cast<char>(0xFE));
        for (wchar_t wc : wide)
        {
            out.push_back(static_cast<char>(wc & 0xFF));
            out.push_back(static_cast<char>((wc >> 8) & 0xFF));
        }
    }
    else
    {
        out.push_back(static_cast<char>(0xFE));
        out.push_back(static_cast<char>(0xFF));
        for (wchar_t wc : wide)
        {
            out.push_back(static_cast<char>((wc >> 8) & 0xFF));
            out.push_back(static_cast<char>(wc & 0xFF));
        }
    }
    return out;
}

// The formatting conventions of an existing file, so a rewrite changes only the values and not
// every line of a source-controlled configuration file: the indentation unit (tabs, or a number
// of spaces), the line ending, whether the file ends with a newline, and the original encoding/BOM.
// Defaults (4 spaces, CRLF, no trailing newline, UTF-8 without BOM) match what was always written
// when nothing can be detected.
JSON_FILE_FORMAT DetectJsonFileFormat(__in_z LPCWSTR wzFile)
{
    JSON_FILE_FORMAT format;
    format.indent = "    ";
    format.crlf = true;
    format.trailingNewline = false;
    format.encoding = jeUtf8;

    try
    {
        if (NULL == wzFile || L'\0' == *wzFile)
        {
            return format;
        }

        std::string text;
        if (FAILED(ReadJsonTextUtf8(wzFile, text, &format.encoding)) || text.empty())
        {
            return format;
        }

        size_t nl = text.find('\n');
        if (nl != std::string::npos)
        {
            format.crlf = nl > 0 && text[nl - 1] == '\r';
        }
        format.trailingNewline = text.back() == '\n';

        // The first indented line gives the indentation unit (a top-level member sits one level in).
        size_t pos = 0;
        while (pos < text.size())
        {
            size_t end = text.find('\n', pos);
            if (end == std::string::npos) end = text.size();
            size_t ws = pos;
            while (ws < end && (text[ws] == ' ' || text[ws] == '\t')) ++ws;
            if (ws > pos && ws < end && text[ws] != '\r')
            {
                format.indent = text.substr(pos, ws - pos);
                break;
            }
            pos = end + 1;
        }
    }
    catch (...)
    {
        // Fall back to the defaults.
    }
    return format;
}

std::string SerializeJson(const json& j, const JSON_FILE_FORMAT& format)
{
    const bool tabs = !format.indent.empty() && format.indent.find_first_not_of('\t') == std::string::npos;

    json_options options;
    options.indent_size(tabs ? static_cast<uint8_t>(format.indent.size()) : static_cast<uint8_t>(format.indent.empty() ? 4 : format.indent.size()));
    options.new_line_chars(format.crlf ? "\r\n" : "\n");

    std::ostringstream serialized;
    serialized << pretty_print(j, options);
    std::string text = serialized.str();

    if (tabs)
    {
        // jsoncons indents with spaces only; with indent_size = number of tabs per level, each
        // level is that many leading spaces, which map one-to-one onto tabs. Only leading spaces
        // are touched, and pretty-printed JSON never starts a line inside a string.
        std::string converted;
        converted.reserve(text.size());
        size_t pos = 0;
        while (pos < text.size())
        {
            size_t end = text.find('\n', pos);
            if (end == std::string::npos) end = text.size(); else ++end;
            size_t ws = pos;
            while (ws < end && text[ws] == ' ') ++ws;
            converted.append(ws - pos, '\t');
            converted.append(text, ws, end - ws);
            pos = end;
        }
        text.swap(converted);
    }

    if (format.trailingNewline)
    {
        text += format.crlf ? "\r\n" : "\n";
    }
    return text;
}

// Serializes the document and atomically replaces the target file: the JSON is written to a
// temporary file in the same directory, flushed, then swapped in with ReplaceFileW (which
// preserves the original file's attributes and ACLs). The original file is never truncated
// before the new content is safely on disk, so a serialization or write failure - or a crash
// mid-write - cannot corrupt the target. The existing file's formatting conventions are kept.
static HRESULT WriteJsonOutputDirect(__in_z LPCWSTR wzFile, const json& j, const JSON_FILE_FORMAT* pFormatOverride)
{
    try
    {
        if (NULL == wzFile || L'\0' == *wzFile)
        {
            return E_INVALIDARG;
        }

        JSON_FILE_FORMAT format = pFormatOverride ? *pFormatOverride : DetectJsonFileFormat(wzFile);
        std::string serialized = EncodeJsonBytes(SerializeJson(j, format), format.encoding);

        fs::path targetPath(NormalizeWindowsPath(wzFile));
        fs::path tempPath = targetPath;
        tempPath += L".wixjson.tmp";

        {
            // Binary mode: the line endings and encoding/BOM were chosen above to match the existing file.
            std::ofstream os;
            for (int attempt = 0; attempt < FILE_LOCK_MAX_ATTEMPTS; ++attempt)
            {
                os.open(tempPath, std::ios_base::out | std::ios_base::trunc | std::ios_base::binary);
                if (os.is_open())
                {
                    break;
                }
                DWORD dwOpenError = ::GetLastError();
                if (!IsTransientFileLockError(dwOpenError) || attempt + 1 >= FILE_LOCK_MAX_ATTEMPTS)
                {
                    break;
                }
                ::Sleep(FILE_LOCK_INITIAL_DELAY_MS << attempt);
            }

            if (!os.is_open())
            {
                WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - Failed to create temporary file for '%ls'", wzFile);
                return HRESULT_FROM_WIN32(ERROR_OPEN_FAILED);
            }

            os.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
            os.close();
            if (os.fail())
            {
                WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - Failed to write temporary file for '%ls'", wzFile);
                std::error_code ec;
                fs::remove(tempPath, ec);
                return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
            }
        }

        bool fReplaced = false;
        DWORD dwError = ERROR_SUCCESS;
        DWORD dwMoveError = ERROR_SUCCESS;
        for (int attempt = 0; attempt < FILE_LOCK_MAX_ATTEMPTS; ++attempt)
        {
            if (::ReplaceFileW(targetPath.c_str(), tempPath.c_str(), NULL,
                               REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS, NULL, NULL))
            {
                fReplaced = true;
                break;
            }

            dwError = ::GetLastError();

            // ReplaceFileW requires the target to exist; fall back to a move when it does not
            // (or when the volume rejects the replace for another transient reason).
            if (::MoveFileExW(tempPath.c_str(), targetPath.c_str(),
                              MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                fReplaced = true;
                break;
            }

            dwMoveError = ::GetLastError();
            if ((!IsTransientFileLockError(dwError) && !IsTransientFileLockError(dwMoveError)) ||
                attempt + 1 >= FILE_LOCK_MAX_ATTEMPTS)
            {
                break;
            }

            ::Sleep(FILE_LOCK_INITIAL_DELAY_MS << attempt);
        }

        if (!fReplaced)
        {
            WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - Failed to replace file '%ls' (replace error=%u, move error=%u)",
                   wzFile, dwError, dwMoveError);
            std::error_code ec;
            fs::remove(tempPath, ec);
            return HRESULT_FROM_WIN32(dwMoveError ? dwMoveError : ERROR_WRITE_FAULT);
        }

        return S_OK;
    }
    catch (const std::exception& e)
    {
        WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - Exception while writing file '%ls': %s", wzFile, e.what());
        return E_FAIL;
    }
    catch (...)
    {
        WcaLog(LOGMSG_STANDARD, "WixJsonFile: Error - Unknown error while writing file '%ls'", wzFile);
        return E_FAIL;
    }
}

HRESULT WriteJsonOutput(__in_z LPCWSTR wzFile, const json& j)
{
    if (BatchMatchesFile(wzFile))
    {
        if (!g_pActiveJsonBatch->loaded)
        {
            g_pActiveJsonBatch->format = DetectJsonFileFormat(wzFile);
            g_pActiveJsonBatch->loaded = true;
        }
        g_pActiveJsonBatch->doc = j;
        g_pActiveJsonBatch->dirty = true;
        return S_OK;
    }
    return WriteJsonOutputDirect(wzFile, j, nullptr);
}

// Parses an authored attribute value into a JSON value. Values that parse as JSON (numbers,
// booleans, null, objects, arrays, quoted strings) become that typed value; anything else is
// treated as a plain string. When the value replaces an existing string, the string type is
// preserved so values like "1.0" stay strings instead of silently becoming numbers.
json MakeJsonValue(const std::string& valueUtf8, const json* pExisting)
{
    if (pExisting != NULL && pExisting->is_string())
    {
        return json(valueUtf8);
    }

    try
    {
        return json::parse(valueUtf8);
    }
    catch (const std::exception&)
    {
        return json(valueUtf8);
    }
}
