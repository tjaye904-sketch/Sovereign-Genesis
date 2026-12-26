#include "runtime.hpp"
#include "event_bus.hpp"
#include "runtime_message_bus.hpp"
#include "runtime_service_capability_invoker.hpp"
#include "runtime_service_capability_negotiator.hpp"
#include "runtime_service_dispatcher.hpp"
#include "runtime_service_endpoint.hpp"
#include "runtime_service_invoker.hpp"
#include "runtime_service_route.hpp"
#include "service_registry.hpp"
#include "uuid.hpp"
#include "test_require.hpp"

#include <iostream>

namespace
{
int FailEntropy(unsigned char*, int)
{
    return 0;
}
}

int main()
{
    using namespace sovereign;

    const auto uuid = Uuid::Generate(&FailEntropy);
    REQUIRE(!uuid);
    REQUIRE(uuid.error() == UuidError::EntropyUnavailable);

    const auto runtime_id = RuntimeId::Generate(&FailEntropy);
    REQUIRE(!runtime_id);
    REQUIRE(runtime_id.error() == UuidError::EntropyUnavailable);

    EventBus failing_bus(8U, &FailEntropy);

    Event event;
    event.topic = "entropy.event";
    const auto event_result = failing_bus.TryPublish(event);
    REQUIRE(!event_result);
    REQUIRE(event_result.error() == EventPublishError::EntropyUnavailable);
    REQUIRE(failing_bus.PendingCount() == 0U);

    EventSubscription subscription;
    subscription.topic = "entropy.subscription";
    subscription.handler = [](const Event&) {};
    const auto subscription_result = failing_bus.TrySubscribe(subscription);
    REQUIRE(!subscription_result);
    REQUIRE(subscription_result.error() == EventSubscriptionError::EntropyUnavailable);
    REQUIRE(failing_bus.SubscriptionCount() == 0U);

    RuntimeMessageBus failing_messages(failing_bus, &FailEntropy);
    const auto publish = failing_messages.Publish("entropy.message", "payload");
    REQUIRE(publish.status == RuntimeMessagePublishStatus::EntropyUnavailable);
    REQUIRE(failing_bus.PendingCount() == 0U);

    RuntimeMessageRequest request;
    request.request_topic = "entropy.request";
    request.response_topic = "entropy.response";
    const auto request_result = failing_messages.Request(request);
    REQUIRE(request_result.status == RuntimeMessageRequestStatus::EntropyUnavailable);
    REQUIRE(failing_bus.SubscriptionCount() == 0U);
    REQUIRE(failing_bus.PendingCount() == 0U);

    ServiceRegistry registry;
    RuntimeServiceInvoker service_invoker(registry);
    RuntimeServiceRouteRegistry routes;
    RuntimeServiceDispatcher dispatcher(routes, service_invoker);

    RuntimeMessageBus endpoint_messages(failing_bus);
    RuntimeServiceEndpoint endpoint(
        endpoint_messages, service_invoker, dispatcher);
    const auto endpoint_start = endpoint.TryStart();
    REQUIRE(!endpoint_start);
    REQUIRE(endpoint_start.error() ==
            RuntimeServiceStartError::EntropyUnavailable);
    REQUIRE(!endpoint.Running());
    REQUIRE(failing_bus.SubscriptionCount() == 0U);

    Runtime failing_runtime(&FailEntropy);
    const auto runtime_start = failing_runtime.TryStart();
    REQUIRE(!runtime_start);
    REQUIRE(runtime_start.error() == RuntimeStartError::EntropyUnavailable);
    REQUIRE(failing_runtime.State() == RuntimeState::Faulted);
    REQUIRE(!failing_runtime.ServiceEndpoint().Running());

    Runtime healthy_runtime;
    REQUIRE(healthy_runtime.TryStart().has_value());
    REQUIRE(healthy_runtime.State() == RuntimeState::Running);
    REQUIRE(healthy_runtime.Stop());

    RuntimeServiceCapabilityNegotiator negotiator(registry);
    RuntimeServiceCapabilityInvoker capability_invoker(
        negotiator, service_invoker, &FailEntropy);
    RuntimeServiceCapabilityInvocationRequest capability_request;
    capability_request.capability = "test.capability";
    capability_request.operation = "test";
    const auto capability_result =
        capability_invoker.Invoke(capability_request);
    REQUIRE(capability_result.status ==
            RuntimeServiceCapabilityInvocationStatus::EntropyUnavailable);
    REQUIRE(capability_invoker.TraceCount() == 0U);
    REQUIRE(negotiator.NegotiationCount() == 0U);
    REQUIRE(service_invoker.InvocationCount() == 0U);

    EventBus healthy_bus;
    Event healthy_event;
    healthy_event.topic = "healthy.event";
    const auto healthy_publish = healthy_bus.TryPublish(healthy_event);
    REQUIRE(healthy_publish.has_value());
    REQUIRE(!healthy_publish->IsNil());
    REQUIRE(healthy_bus.PendingCount() == 1U);

    RuntimeMessageBus healthy_messages(healthy_bus);
    const auto healthy_message = healthy_messages.Publish("healthy.message", "payload");
    REQUIRE(healthy_message.Accepted());
    REQUIRE(!healthy_message.event_id.IsNil());
    REQUIRE(!healthy_messages.RuntimeIdentity().IsNil());
    REQUIRE(!healthy_messages.NodeIdentity().IsNil());

    std::cout << "runtime_uuid_entropy_smoke_test: OK\n";
    return 0;
}
