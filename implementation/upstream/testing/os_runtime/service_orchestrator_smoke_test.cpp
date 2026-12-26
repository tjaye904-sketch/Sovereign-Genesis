#include "service_orchestrator.hpp"
#include "test_require.hpp"
#include <iostream>
#include <string>

int main()
{
    using namespace sovereign::os_runtime;
    ServiceOrchestrator orch;
    int started = 0;
    int stopped = 0;

    ServiceSpec a;
    a.name = "host";
    a.start = [&] {
        ++started;
        return true;
    };
    a.stop = [&] { ++stopped; };
    a.health = [] { return true; };
    a.restart = RestartPolicy::OnFailure;

    ServiceSpec b;
    b.name = "agent-tick";
    b.after = {"host"};
    b.start = [&] {
        ++started;
        return true;
    };
    b.stop = [&] { ++stopped; };
    b.health = [] { return true; };

    orch.Register(std::move(a));
    orch.Register(std::move(b));
    REQUIRE(orch.StartAll());
    REQUIRE(started == 2);
    auto list = orch.List();
    REQUIRE(list.size() == 2);
    orch.WatchdogTick();
    orch.StopAll();
    REQUIRE(stopped == 2);
    const auto topo = ServiceOrchestrator::DefaultSessionTopology();
    REQUIRE(topo.size() == 5);
    const auto partial = ServiceOrchestrator::EvaluateSessionReadiness([](const SessionServiceEndpoint& ep) { return ep.name == "daemon" || ep.name == "caps"; });
    REQUIRE(!partial.all_ready);
    REQUIRE(partial.ready_count == 2);
    const auto full = ServiceOrchestrator::EvaluateSessionReadiness([](const SessionServiceEndpoint&) { return true; });
    REQUIRE(full.all_ready);
    REQUIRE(full.ready_count == 5);

    // Failed prerequisites must prevent dependent start callbacks.
    {
        ServiceOrchestrator failed_prerequisite;
        int dependent_starts = 0;
        ServiceSpec base;
        base.name = "host";
        base.start = [] { return false; };
        ServiceSpec dependent;
        dependent.name = "agent";
        dependent.after = {"host"};
        dependent.start = [&] { ++dependent_starts; return true; };
        failed_prerequisite.Register(std::move(base));
        failed_prerequisite.Register(std::move(dependent));
        REQUIRE(!failed_prerequisite.StartAll());
        REQUIRE(dependent_starts == 0);
        REQUIRE(failed_prerequisite.Get("agent").state == ServiceState::Failed);
        REQUIRE(failed_prerequisite.Get("agent").last_error.find("dependency not running") != std::string::npos);
    }

    // Unknown dependencies and cycles are rejected before any service starts.
    {
        ServiceOrchestrator unknown_dependency;
        int starts = 0;
        ServiceSpec worker;
        worker.name = "worker";
        worker.after = {"missing"};
        worker.start = [&] { ++starts; return true; };
        unknown_dependency.Register(std::move(worker));
        REQUIRE(!unknown_dependency.StartAll());
        REQUIRE(starts == 0);
        REQUIRE(unknown_dependency.Get("worker").last_error.find("unknown dependency") != std::string::npos);
    }
    {
        ServiceOrchestrator cyclic;
        int starts = 0;
        ServiceSpec first;
        first.name = "first";
        first.after = {"second"};
        first.start = [&] { ++starts; return true; };
        ServiceSpec second;
        second.name = "second";
        second.after = {"first"};
        second.start = [&] { ++starts; return true; };
        cyclic.Register(std::move(first));
        cyclic.Register(std::move(second));
        REQUIRE(!cyclic.StartAll());
        REQUIRE(starts == 0);
        REQUIRE(cyclic.Get("first").last_error == "dependency cycle detected");
    }

    // Manual starts and watchdog restarts must respect dependency state.
    {
        ServiceOrchestrator manual;
        ServiceSpec base;
        base.name = "host";
        base.start = [] { return true; };
        ServiceSpec dependent;
        dependent.name = "agent";
        dependent.after = {"host"};
        dependent.start = [] { return true; };
        manual.Register(std::move(base));
        manual.Register(std::move(dependent));
        REQUIRE(!manual.StartOne("agent"));
        REQUIRE(manual.StartOne("host"));
        REQUIRE(manual.StartOne("agent"));
    }
    {
        ServiceOrchestrator watchdog;
        bool host_available = true;
        int dependent_starts = 0;
        ServiceSpec base;
        base.name = "host";
        base.restart = RestartPolicy::OnFailure;
        base.max_restarts = 2;
        base.start = [&] { return host_available; };
        base.health = [&] { return host_available; };
        ServiceSpec dependent;
        dependent.name = "agent";
        dependent.after = {"host"};
        dependent.restart = RestartPolicy::OnFailure;
        dependent.start = [&] { ++dependent_starts; return true; };
        dependent.health = [] { return true; };
        watchdog.Register(std::move(base));
        watchdog.Register(std::move(dependent));
        REQUIRE(watchdog.StartAll());
        REQUIRE(dependent_starts == 1);
        host_available = false;
        watchdog.WatchdogTick();
        REQUIRE(watchdog.Get("host").state == ServiceState::Failed);
        REQUIRE(watchdog.Get("agent").state == ServiceState::Degraded);
        REQUIRE(dependent_starts == 1);
        host_available = true;
        watchdog.WatchdogTick();
        REQUIRE(watchdog.Get("host").state == ServiceState::Running);
        REQUIRE(watchdog.Get("agent").state == ServiceState::Running);
        REQUIRE(dependent_starts == 1);
    }

    std::cout << "service_orchestrator_smoke_test: OK\n";
    return 0;
}
