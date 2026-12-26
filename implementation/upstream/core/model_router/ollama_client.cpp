#include "ollama_client.hpp"

#include "http_client.hpp"

#include <chrono>
#include <cctype>
#include <cstdlib>
#include <string>
#include <sstream>

namespace sovereign::model_router
{
namespace
{

Result<std::string> RunHttp(const std::string& url, const std::string* body) {
    Result<std::string> result;
    int max_time = 120;
    if (const char* env = std::getenv("SOVEREIGN_OLLAMA_TIMEOUT_S")) {
        try {
            const int value = std::stoi(env);
            if (value >= 5 && value <= 600) max_time = value;
        } catch (...) {
        }
    }
    common::HttpRequestOptions options;
    options.timeout = std::chrono::seconds(max_time);
    options.connect_timeout = std::chrono::seconds(5);
    options.max_response_bytes = 32 * 1024 * 1024;
    options.fail_on_http_error = true;
    options.no_proxy = true;
    const auto response = body == nullptr
        ? common::HttpGet(url, options)
        : common::HttpPostJson(url, *body, options);
    if (!response.ok) {
        result.error = RouterError::TransportFailure;
        return result;
    }
    result.value = response.body;
    return result;
}


// Small JSON string decoder for the bounded fields used by the Ollama adapter.
int JsonHexDigit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

bool ParseJsonHex4(const std::string& value, std::size_t position, std::uint32_t& codepoint)
{
    if (position + 4 > value.size())
        return false;
    codepoint = 0;
    for (std::size_t i = 0; i < 4; ++i)
    {
        const int digit = JsonHexDigit(value[position + i]);
        if (digit < 0)
            return false;
        codepoint = (codepoint << 4) | static_cast<std::uint32_t>(digit);
    }
    return true;
}

void AppendUtf8(std::string& out, std::uint32_t codepoint)
{
    if (codepoint <= 0x7f)
        out.push_back(static_cast<char>(codepoint));
    else if (codepoint <= 0x7ff)
    {
        out.push_back(static_cast<char>(0xc0 | (codepoint >> 6)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
    }
    else if (codepoint <= 0xffff)
    {
        out.push_back(static_cast<char>(0xe0 | (codepoint >> 12)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
    }
    else
    {
        out.push_back(static_cast<char>(0xf0 | (codepoint >> 18)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
    }
}

std::string ExtractStringField(const std::string& json, const std::string& key)
{
    const std::string pattern = "\"" + key + "\"";
    auto position = json.find(pattern);
    if (position == std::string::npos)
        return {};
    position = json.find(':', position + pattern.size());
    if (position == std::string::npos)
        return {};
    position = json.find('"', position + 1);
    if (position == std::string::npos)
        return {};

    std::string out;
    for (std::size_t i = position + 1; i < json.size(); ++i)
    {
        const char c = json[i];
        if (c == '"')
            return out;
        if (c != '\\')
        {
            out.push_back(c);
            continue;
        }
        if (++i >= json.size())
            return {};
        const char escaped = json[i];
        switch (escaped)
        {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u':
        {
            std::uint32_t codepoint = 0;
            if (!ParseJsonHex4(json, i + 1, codepoint))
                return {};
            i += 4;
            if (codepoint >= 0xd800 && codepoint <= 0xdbff &&
                i + 6 < json.size() && json[i + 1] == '\\' && json[i + 2] == 'u')
            {
                std::uint32_t low = 0;
                if (ParseJsonHex4(json, i + 3, low) && low >= 0xdc00 && low <= 0xdfff)
                {
                    codepoint = 0x10000 + ((codepoint - 0xd800) << 10) + (low - 0xdc00);
                    i += 6;
                }
                else
                    codepoint = 0xfffd;
            }
            else if (codepoint >= 0xd800 && codepoint <= 0xdfff)
                codepoint = 0xfffd;
            AppendUtf8(out, codepoint);
            break;
        }
        default:
            return {};
        }
    }
    return {};
}

// /api/chat has a distinct assistant message.content field. Never substitute
// message.thinking (private reasoning) or /api/generate response/text fields.
std::string ExtractJsonValue(const std::string& json, const std::string& key);

std::string ExtractChatText(const std::string& json)
{
    const auto message_json = ExtractJsonValue(json, "message");
    if (message_json.empty())
        return {};
    return ExtractStringField(message_json, "content");
}



std::string JsonQuote(const std::string& value)
{
    static constexpr char hex[] = "0123456789abcdef";
    std::string out;
    out.reserve(value.size() + 2);
    out.push_back('"');
    for (const unsigned char c : value)
    {
        switch (c)
        {
        case '"': out.push_back('\\'); out.push_back('"'); break;
        case '\\': out.push_back('\\'); out.push_back('\\'); break;
        case '\b': out.push_back('\\'); out.push_back('b'); break;
        case '\f': out.push_back('\\'); out.push_back('f'); break;
        case '\n': out.push_back('\\'); out.push_back('n'); break;
        case '\r': out.push_back('\\'); out.push_back('r'); break;
        case '\t': out.push_back('\\'); out.push_back('t'); break;
        default:
            if (c < 0x20)
            {
                out.push_back('\\');
                out.push_back('u');
                out.push_back('0');
                out.push_back('0');
                out.push_back(hex[(c >> 4) & 0x0f]);
                out.push_back(hex[c & 0x0f]);
            }
            else
                out.push_back(static_cast<char>(c));
            break;
        }
    }
    out.push_back('"');
    return out;
}

std::string ExtractJsonValueAt(
    const std::string& json,
    std::size_t start,
    std::size_t* end_position = nullptr)
{
    while (start < json.size() &&
           std::isspace(static_cast<unsigned char>(json[start])))
        ++start;
    if (start >= json.size())
        return {};

    const std::size_t value_start = start;
    const char first = json[start];
    if (first == '{' || first == '[')
    {
        std::vector<char> closing;
        closing.push_back(first == '{' ? '}' : ']');
        bool in_string = false;
        bool escaped = false;
        for (std::size_t i = start + 1; i < json.size(); ++i)
        {
            const char c = json[i];
            if (in_string)
            {
                if (escaped)
                    escaped = false;
                else if (c == '\\')
                    escaped = true;
                else if (c == '"')
                    in_string = false;
                continue;
            }
            if (c == '"')
                in_string = true;
            else if (c == '{')
                closing.push_back('}');
            else if (c == '[')
                closing.push_back(']');
            else if (c == '}' || c == ']')
            {
                if (closing.empty() || closing.back() != c)
                    return {};
                closing.pop_back();
                if (closing.empty())
                {
                    if (end_position)
                        *end_position = i + 1;
                    return json.substr(value_start, i + 1 - value_start);
                }
            }
        }
        return {};
    }

    if (first == '"')
    {
        bool escaped = false;
        for (std::size_t i = start + 1; i < json.size(); ++i)
        {
            if (escaped)
                escaped = false;
            else if (json[i] == '\\')
                escaped = true;
            else if (json[i] == '"')
            {
                if (end_position)
                    *end_position = i + 1;
                return json.substr(value_start, i + 1 - value_start);
            }
        }
        return {};
    }

    std::size_t end = start;
    while (end < json.size() && json[end] != ',' &&
           json[end] != '}' && json[end] != ']' &&
           !std::isspace(static_cast<unsigned char>(json[end])))
        ++end;
    if (end_position)
        *end_position = end;
    return json.substr(value_start, end - value_start);
}

std::string ExtractJsonValue(const std::string& json, const std::string& key)
{
    const std::string pattern = "\"" + key + "\"";
    const auto key_position = json.find(pattern);
    if (key_position == std::string::npos)
        return {};
    const auto colon = json.find(':', key_position + pattern.size());
    if (colon == std::string::npos)
        return {};
    return ExtractJsonValueAt(json, colon + 1);
}

std::string BuildToolsJson(const std::vector<ToolDefinition>& tools)
{
    if (tools.empty())
        return "[]";

    std::ostringstream oss;
    oss << '[';
    for (std::size_t i = 0; i < tools.size(); ++i)
    {
        if (i)
            oss << ',';
        const auto& tool = tools[i];
        oss << "{\"type\":\"function\",\"function\":{"
            << "\"name\":" << JsonQuote(tool.name) << ','
            << "\"description\":" << JsonQuote(tool.description) << ','
            << "\"parameters\":"
            << (tool.parameters_json.empty() ? "{}" : tool.parameters_json)
            << "}}";
    }
    oss << ']';
    return oss.str();
}

std::string BuildMessagesJson(const std::vector<ChatMessage>& messages)
{
    std::ostringstream oss;
    oss << '[';
    for (std::size_t i = 0; i < messages.size(); ++i)
    {
        if (i)
            oss << ',';
        const auto& message = messages[i];
        oss << "{\"role\":" << JsonQuote(message.role)
            << ",\"content\":" << JsonQuote(message.content);

        if (message.role == "tool" && !message.tool_name.empty())
            oss << ",\"tool_name\":" << JsonQuote(message.tool_name);

        if (!message.tool_calls.empty())
        {
            oss << ",\"tool_calls\":[";
            for (std::size_t j = 0; j < message.tool_calls.size(); ++j)
            {
                if (j)
                    oss << ',';
                const auto& call = message.tool_calls[j];
                oss << '{';
                if (!call.id.empty())
                    oss << "\"id\":" << JsonQuote(call.id) << ',';
                oss << "\"function\":{\"name\":" << JsonQuote(call.name)
                    << ",\"arguments\":"
                    << (call.arguments_json.empty() ? "{}" : call.arguments_json)
                    << "}}";
            }
            oss << ']';
        }
        oss << '}';
    }
    oss << ']';
    return oss.str();
}

} // namespace

OllamaClient::OllamaClient(std::string base_url)
    : base_url_(std::move(base_url))
{
    while (!base_url_.empty() && base_url_.back() == '/')
    {
        base_url_.pop_back();
    }
}

Result<std::string> OllamaClient::HttpGet(const std::string& path) const
{
    return RunHttp(base_url_ + path, nullptr);
}

Result<std::string> OllamaClient::HttpPost(
    const std::string& path,
    const std::string& body) const
{
    return RunHttp(base_url_ + path, &body);
}

Result<bool> OllamaClient::Health() const
{
    Result<bool> result;
    auto tags = HttpGet("/api/tags");
    if (!tags.Ok())
    {
        result.error = tags.error;
        result.value = false;
        return result;
    }
    result.value = !tags.value.empty();
    return result;
}

Result<std::vector<ModelInfo>> OllamaClient::ListModels() const
{
    Result<std::vector<ModelInfo>> result;
    auto body = HttpGet("/api/tags");
    if (!body.Ok())
    {
        result.error = body.error;
        return result;
    }
    // Best-effort: find "name":"..." occurrences
    std::string json = body.value;
    std::size_t pos = 0;
    while ((pos = json.find("\"name\"", pos)) != std::string::npos)
    {
        ModelInfo info;
        info.name = ExtractStringField(json.substr(pos), "name");
        if (!info.name.empty())
        {
            result.value.push_back(info);
        }
        pos += 6;
    }
    return result;
}

Result<ChatResponse> OllamaClient::Chat(const ChatRequest& request) const
{
    Result<ChatResponse> result;
    if (request.model.empty() || request.messages.empty())
    {
        result.error = RouterError::InvalidArgument;
        return result;
    }

    std::ostringstream body;
    body << "{\"model\":\"" << request.model << "\","
         << "\"stream\":false,"
         << "\"messages\":" << BuildMessagesJson(request.messages);
    if (request.think.has_value())
        body << ",\"think\":" << (*request.think ? "true" : "false");
    if (!request.tools.empty())
    {
        body << ",\"tools\":" << BuildToolsJson(request.tools);
    }
    if (request.temperature >= 0.0 || request.num_predict >= 0)
    {
        body << ",\"options\":{";
        bool first = true;
        if (request.temperature >= 0.0)
        {
            body << "\"temperature\":" << request.temperature;
            first = false;
        }
        if (request.num_predict >= 0)
        {
            if (!first)
                body << ',';
            body << "\"num_predict\":" << request.num_predict;
        }
        body << '}';
    }
    body << '}';

    auto raw = HttpPost("/api/chat", body.str());
    if (!raw.Ok())
    {
        result.error = raw.error;
        result.value.error = "transport failure";
        return result;
    }

    ChatResponse response;
    response.model = request.model;
    response.content = ExtractChatText(raw.value);
    response.finish_reason = ExtractStringField(raw.value, "done_reason");
    // Preserve structured tool-call arguments as JSON objects, not a string
    // extracted from the first nested key. This is required for tool dispatch.
    const auto tool_calls_key = raw.value.find("\"tool_calls\"");
    if (tool_calls_key != std::string::npos)
    {
        const auto array_start = raw.value.find('[', tool_calls_key);
        if (array_start != std::string::npos)
        {
            const auto array_json = ExtractJsonValueAt(raw.value, array_start);
            std::size_t item_position = 1;
            while (!array_json.empty() && item_position < array_json.size())
            {
                while (item_position < array_json.size() &&
                       (std::isspace(static_cast<unsigned char>(array_json[item_position])) ||
                        array_json[item_position] == ','))
                    ++item_position;
                if (item_position >= array_json.size() || array_json[item_position] == ']')
                    break;
                std::size_t item_end = item_position;
                const auto item_json = ExtractJsonValueAt(array_json, item_position, &item_end);
                if (item_json.empty() || item_end <= item_position)
                    break;
                ToolCall call;
                call.id = ExtractStringField(item_json, "id");
                call.name = ExtractStringField(item_json, "name");
                call.arguments_json = ExtractJsonValue(item_json, "arguments");
                if (!call.name.empty())
                    response.tool_calls.push_back(std::move(call));
                item_position = item_end;
            }
        }
    }
    response.ok = true;
    result.value = response;
    return result;
}

} // namespace sovereign::model_router
