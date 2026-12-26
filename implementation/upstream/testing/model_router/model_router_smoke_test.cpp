#include "model_router.hpp"
#include "test_require.hpp"

#include <algorithm>
#include <cassert>
#include <atomic>
#include <cctype>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace sovereign::model_router;

namespace
{
std::string ReadHttpRequest(int client)
{
    std::string request;
    char buffer[4096];
    std::size_t header_end = std::string::npos;
    std::size_t content_length = 0;

    while ((header_end = request.find("\r\n\r\n")) == std::string::npos)
    {
        const auto received = ::recv(client, buffer, sizeof(buffer), 0);
        if (received <= 0)
            return {};
        request.append(buffer, static_cast<std::size_t>(received));
    }

    std::string headers = request.substr(0, header_end);
    std::transform(headers.begin(), headers.end(), headers.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto length_position = headers.find("content-length:");
    if (length_position != std::string::npos)
    {
        const auto value_start = headers.find(':', length_position) + 1;
        const auto value_end = headers.find("\r\n", value_start);
        try
        {
            content_length = static_cast<std::size_t>(
                std::stoull(headers.substr(value_start, value_end - value_start)));
        }
        catch (...)
        {
            return {};
        }
    }

    const std::size_t body_start = header_end + 4;
    while (request.size() < body_start + content_length)
    {
        const auto received = ::recv(client, buffer, sizeof(buffer), 0);
        if (received <= 0)
            return {};
        request.append(buffer, static_cast<std::size_t>(received));
    }
    return request;
}

void SendHttpResponse(int client, const std::string& body)
{
    const std::string response =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: " + std::to_string(body.size()) + "\r\n"
        "Connection: close\r\n\r\n" + body;
    std::size_t sent = 0;
    while (sent < response.size())
    {
        const auto count = ::send(client, response.data() + sent,
            response.size() - sent, 0);
        if (count <= 0)
            return;
        sent += static_cast<std::size_t>(count);
    }
}
}

int main()
{
    ModelRouter offline_router;
    ChatRequest bad;
    auto invalid = offline_router.Chat(bad);
    REQUIRE(invalid.error == RouterError::InvalidArgument);

    const int server = ::socket(AF_INET, SOCK_STREAM, 0);
    REQUIRE(server >= 0);
    int reuse = 1;
    REQUIRE(::setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) == 0);

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    REQUIRE(::bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
    REQUIRE(::listen(server, 4) == 0);
    socklen_t address_size = sizeof(address);
    REQUIRE(::getsockname(server, reinterpret_cast<sockaddr*>(&address), &address_size) == 0);

    std::vector<std::string> captured_requests;
    std::thread mock_server([&] {
        const std::string tool_response =
            R"({"model":"test-model","message":{"role":"assistant","content":"","tool_calls":[{"id":"call_1","function":{"name":"lookup","arguments":{"city":"Paris","filters":{"days":2}}}}]},"done":true})";
        const std::string final_response =
            R"({"model":"test-model","message":{"role":"assistant","content":"Paris is sunny.\nStatus: OK. \u263A"},"done":true})";

        const std::string thinking_only_response =
            R"({"model":"test-model","message":{"role":"assistant","content":"","thinking":"PRIVATE_REASONING_MUST_NOT_LEAK","tool_calls":[{"id":"call_thinking","function":{"name":"lookup","arguments":{"content":"NESTED_ARGUMENT_MUST_NOT_LEAK"}}}]},"done":true,"done_reason":"length"})";
        const std::string final_with_thinking_response =
            R"({"model":"test-model","message":{"role":"assistant","content":"Final answer.","thinking":"PRIVATE_REASONING_MUST_NOT_LEAK"},"done":true,"done_reason":"stop"})";
        const std::vector<std::string> responses{
            tool_response, final_response, thinking_only_response, final_with_thinking_response};

        for (std::size_t i = 0; i < responses.size(); ++i)
        {
            const int client = ::accept(server, nullptr, nullptr);
            if (client < 0)
                break;
            captured_requests.push_back(ReadHttpRequest(client));
            SendHttpResponse(client, responses[i]);
            ::close(client);
        }
        ::close(server);
    });

    const std::string base_url =
        "http://127.0.0.1:" + std::to_string(ntohs(address.sin_port));
    auto metrics = std::make_shared<sovereign::observability::MetricStore>();
    ModelRouter router(base_url, metrics, "test_host");

    ToolDefinition lookup;
    lookup.name = "lookup";
    lookup.description = "Look up a city";
    lookup.parameters_json =
        R"({"type":"object","properties":{"city":{"type":"string"}}})";

    ChatRequest first;
    first.model = "test-model";
    first.messages.push_back({"user", "Look up Paris.", {}, {}});
    first.tools.push_back(lookup);
    const auto first_result = router.Chat(first);
    ChatRequest second;
    second.model = "test-model";
    second.messages.push_back({"user", "Look up Paris.", {}, {}});
    ChatMessage assistant{"assistant", "", {}, {}};
    if (first_result.Ok())
        assistant.tool_calls = first_result.value.tool_calls;
    second.messages.push_back(assistant);
    second.messages.push_back({"tool", "sunny", "lookup", "call_1"});
    second.messages.push_back({"user", "Summarize the result.", {}, {}});
    second.tools.push_back(lookup);
    const auto second_result = router.Chat(second);
    ChatRequest third;
    third.model = "test-model";
    third.messages.push_back({"user", "Return a concise answer.", {}, {}});
    third.think = false;
    const auto third_result = router.Chat(third);
    ChatRequest fourth;
    fourth.model = "test-model";
    fourth.think = true;
    fourth.messages.push_back({"user", "Return the final answer only.", {}, {}});
    const auto fourth_result = router.Chat(fourth);
    mock_server.join();
    REQUIRE(first_result.Ok());
    REQUIRE(first_result.value.ok);
    REQUIRE(first_result.value.tool_calls.size() == 1);
    REQUIRE(first_result.value.tool_calls[0].id == "call_1");
    REQUIRE(first_result.value.tool_calls[0].name == "lookup");
    REQUIRE(first_result.value.tool_calls[0].arguments_json ==
        R"({"city":"Paris","filters":{"days":2}})");
    REQUIRE(second_result.Ok());
    REQUIRE(second_result.value.ok);
    REQUIRE(second_result.value.content == "Paris is sunny.\nStatus: OK. \xE2\x98\xBA");
    REQUIRE(third_result.Ok());
    REQUIRE(third_result.value.ok);
    REQUIRE(third_result.value.content.empty());
    REQUIRE(third_result.value.tool_calls.size() == 1);
    REQUIRE(fourth_result.Ok());
    REQUIRE(fourth_result.value.ok);
    REQUIRE(fourth_result.value.content == "Final answer.");
    REQUIRE(captured_requests.size() == 4);
    REQUIRE(captured_requests[2].find(R"("think":false)") != std::string::npos);
    REQUIRE(captured_requests[3].find(R"("think":true)") != std::string::npos);
    REQUIRE(captured_requests[1].find(
        R"("tool_calls":[{"id":"call_1","function":{"name":"lookup","arguments":{"city":"Paris","filters":{"days":2}}}}])")
        != std::string::npos);
    REQUIRE(captured_requests[1].find(R"("tool_name":"lookup")") != std::string::npos);
    REQUIRE(captured_requests[1].find(R"("content":"sunny")") != std::string::npos);

    const auto metric_records = metrics->Snapshot();
    REQUIRE(metric_records.size() == 10);
    std::size_t request_metrics = 0;
    std::size_t latency_metrics = 0;
    std::size_t tool_call_metrics = 0;
    for (const auto& metric : metric_records)
    {
        REQUIRE(metric.source_id == "model_router.ollama");
        REQUIRE(metric.scope_type == sovereign::observability::MetricScopeType::Model);
        REQUIRE(metric.scope_id == "test-model");
        REQUIRE(metric.retention == sovereign::observability::MetricRetentionClass::Transient);
        REQUIRE(metric.provenance_ref == "ollama.chat");
        REQUIRE(metric.metric_id.find("Look up Paris") == std::string::npos);
        REQUIRE(metric.metric_id.find("sunny") == std::string::npos);
        if (metric.metric_id == "model.chat.requests")
            ++request_metrics;
        else if (metric.metric_id == "model.chat.latency_ms")
        {
            ++latency_metrics;
            REQUIRE(metric.value >= 0.0);
        }
        else if (metric.metric_id == "model.chat.tool_calls")
            ++tool_call_metrics;
    }
    REQUIRE(request_metrics == 4);
    REQUIRE(latency_metrics == 4);
    REQUIRE(tool_call_metrics == 2);

    std::cout << "model_router_smoke_test: OK (structured tool calls, metadata-only metrics, and reasoning isolation)\\n";
    return 0;
}
