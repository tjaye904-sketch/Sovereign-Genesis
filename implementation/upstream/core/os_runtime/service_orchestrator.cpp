#include "service_orchestrator.hpp"

#include <algorithm>
#include <queue>
#include <set>

namespace sovereign::os_runtime
{

void ServiceOrchestrator::Register(ServiceSpec spec)
{
    std::lock_guard lock(mutex_);
    ServiceStatus st;
    st.name = spec.name;
    status_[spec.name] = st;
    specs_[spec.name] = std::move(spec);
}

std::vector<std::string> ServiceOrchestrator::TopoOrder() const
{
    std::map<std::string, int> indeg;
    std::map<std::string, std::vector<std::string>> adj;
    for (const auto& [name, spec] : specs_)
    {
        static_cast<void>(spec);
        indeg[name] = 0;
    }
    for (const auto& [name, spec] : specs_)
    {
        for (const auto& dep : spec.after)
        {
            if (specs_.count(dep))
            {
                adj[dep].push_back(name);
                indeg[name]++;
            }
        }
    }

    std::queue<std::string> ready;
    for (const auto& [name, degree] : indeg)
    {
        if (degree == 0)
        {
            ready.push(name);
        }
    }

    std::vector<std::string> order;
    while (!ready.empty())
    {
        auto name = ready.front();
        ready.pop();
        order.push_back(name);
        for (const auto& dependent : adj[name])
        {
            if (--indeg[dependent] == 0)
            {
                ready.push(dependent);
            }
        }
    }

    // A partial order means the dependency graph contains a cycle. Never
    // invent a start order for a graph that cannot be topologically sorted.
    if (order.size() != specs_.size())
    {
        return {};
    }
    return order;
}

bool ServiceOrchestrator::StartAll()
{
    std::lock_guard lock(mutex_);

    for (const auto& [name, spec] : specs_)
    {
        for (const auto& dep : spec.after)
        {
            if (!specs_.count(dep))
            {
                auto& status = status_[name];
                status.state = ServiceState::Failed;
                status.last_error = "unknown dependency: " + dep;
                return false;
            }
        }
    }

    const auto order = TopoOrder();
    if (order.size() != specs_.size())
    {
        for (auto& [name, status] : status_)
        {
            static_cast<void>(name);
            status.state = ServiceState::Failed;
            status.last_error = "dependency cycle detected";
        }
        return false;
    }

    bool ok = true;
    for (const auto& name : order)
    {
        auto& spec = specs_[name];
        auto& status = status_[name];

        bool dependencies_ready = true;
        for (const auto& dep : spec.after)
        {
            const auto dependency = status_.find(dep);
            if (dependency == status_.end() ||
                dependency->second.state != ServiceState::Running)
            {
                status.state = ServiceState::Failed;
                status.last_error = "dependency not running: " + dep;
                dependencies_ready = false;
                ok = false;
                break;
            }
        }
        if (!dependencies_ready)
        {
            continue;
        }

        status.state = ServiceState::Starting;
        if (!spec.start)
        {
            status.state = ServiceState::Failed;
            status.last_error = "no start handler";
            ok = false;
            continue;
        }
        try
        {
            if (spec.start())
            {
                status.state = ServiceState::Running;
                status.last_error.clear();
            }
            else
            {
                status.state = ServiceState::Failed;
                status.last_error = "start returned false";
                ok = false;
            }
        }
        catch (const std::exception& error)
        {
            status.state = ServiceState::Failed;
            status.last_error = error.what();
            ok = false;
        }
    }
    return ok;
}

void ServiceOrchestrator::StopAll() noexcept
{
    std::lock_guard lock(mutex_);
    auto order = TopoOrder();
    for (auto it = order.rbegin(); it != order.rend(); ++it)
    {
        auto& sp = specs_[*it];
        auto& st = status_[*it];
        st.state = ServiceState::Stopping;
        if (sp.stop)
        {
            try
            {
                sp.stop();
            }
            catch (...)
            {
            }
        }
        st.state = ServiceState::Stopped;
    }
}

bool ServiceOrchestrator::StartOne(const std::string& name)
{
    std::lock_guard lock(mutex_);
    auto it = specs_.find(name);
    if (it == specs_.end())
    {
        return false;
    }

    auto& status = status_[name];
    for (const auto& dep : it->second.after)
    {
        const auto dependency_spec = specs_.find(dep);
        const auto dependency_status = status_.find(dep);
        if (dependency_spec == specs_.end())
        {
            status.state = ServiceState::Failed;
            status.last_error = "unknown dependency: " + dep;
            return false;
        }
        if (dependency_status == status_.end() ||
            dependency_status->second.state != ServiceState::Running)
        {
            status.state = ServiceState::Failed;
            status.last_error = "dependency not running: " + dep;
            return false;
        }
    }

    status.state = ServiceState::Starting;
    try
    {
        if (!it->second.start || !it->second.start())
        {
            status.state = ServiceState::Failed;
            status.last_error = "start failed";
            return false;
        }
    }
    catch (const std::exception& error)
    {
        status.state = ServiceState::Failed;
        status.last_error = error.what();
        return false;
    }
    status.state = ServiceState::Running;
    status.last_error.clear();
    return true;
}

void ServiceOrchestrator::StopOne(const std::string& name) noexcept
{
    std::lock_guard lock(mutex_);
    auto it = specs_.find(name);
    if (it == specs_.end())
        return;
    if (it->second.stop)
    {
        try
        {
            it->second.stop();
        }
        catch (...)
        {
        }
    }
    status_[name].state = ServiceState::Stopped;
}

void ServiceOrchestrator::WatchdogTick()
{
    std::lock_guard lock(mutex_);
    const auto order = TopoOrder();
    if (order.size() != specs_.size())
    {
        return;
    }

    // Process dependencies before dependents so a recovered prerequisite can
    // make its downstream services eligible in the same watchdog cycle.
    for (const auto& name : order)
    {
        auto& spec = specs_[name];
        auto& status = status_[name];
        const bool failed_pending_restart =
            status.state == ServiceState::Failed &&
            spec.restart != RestartPolicy::No &&
            status.restarts < spec.max_restarts;
        if (status.state != ServiceState::Running &&
            status.state != ServiceState::Degraded &&
            !failed_pending_restart)
        {
            continue;
        }

        bool dependencies_ready = true;
        for (const auto& dep : spec.after)
        {
            const auto dependency = status_.find(dep);
            if (dependency == status_.end() ||
                dependency->second.state != ServiceState::Running)
            {
                if (!failed_pending_restart)
                {
                    status.state = ServiceState::Degraded;
                }
                status.last_error = "dependency not running: " + dep;
                dependencies_ready = false;
                break;
            }
        }
        if (!dependencies_ready)
        {
            continue;
        }

        if (failed_pending_restart)
        {
            status.state = ServiceState::Starting;
            ++status.restarts;
            try
            {
                if (spec.start && spec.start())
                {
                    status.state = ServiceState::Running;
                    status.last_error.clear();
                }
                else
                {
                    status.state = ServiceState::Failed;
                    status.last_error = "restart failed";
                }
            }
            catch (const std::exception& error)
            {
                status.state = ServiceState::Failed;
                status.last_error = error.what();
            }
            continue;
        }

        bool healthy = true;
        if (spec.health)
        {
            try
            {
                healthy = spec.health();
            }
            catch (...)
            {
                healthy = false;
            }
        }
        if (healthy)
        {
            status.state = ServiceState::Running;
            status.last_error.clear();
            continue;
        }

        status.state = ServiceState::Degraded;
        if (spec.restart == RestartPolicy::No)
        {
            continue;
        }
        if (status.restarts >= spec.max_restarts)
        {
            status.state = ServiceState::Failed;
            status.last_error = "max restarts exceeded";
            continue;
        }
        if (spec.stop)
        {
            try
            {
                spec.stop();
            }
            catch (...)
            {
            }
        }
        ++status.restarts;
        status.state = ServiceState::Starting;
        try
        {
            if (spec.start && spec.start())
            {
                status.state = ServiceState::Running;
                status.last_error.clear();
            }
            else
            {
                status.state = ServiceState::Failed;
                status.last_error = "restart failed";
            }
        }
        catch (const std::exception& error)
        {
            status.state = ServiceState::Failed;
            status.last_error = error.what();
        }
    }
}

std::vector<ServiceStatus> ServiceOrchestrator::List() const
{
    std::lock_guard lock(mutex_);
    std::vector<ServiceStatus> out;
    for (const auto& [_, st] : status_)
        out.push_back(st);
    return out;
}

ServiceStatus ServiceOrchestrator::Get(const std::string& name) const
{
    std::lock_guard lock(mutex_);
    auto it = status_.find(name);
    if (it == status_.end())
        return ServiceStatus{.name = name, .state = ServiceState::Failed, .last_error = "unknown"};
    return it->second;
}

std::vector<SessionServiceEndpoint> ServiceOrchestrator::DefaultSessionTopology()
{
    return {
        SessionServiceEndpoint{.name = "daemon", .unit_or_bin = "sovereign-daemon", .health_url = "", .port = 0, .ready = false},
        SessionServiceEndpoint{.name = "computer_use", .unit_or_bin = "sovereign-cu-server", .health_url = "http://localhost:8765/health", .port = 8765, .ready = false},
        SessionServiceEndpoint{.name = "sys", .unit_or_bin = "sovereign-sys-server", .health_url = "http://localhost:8767/health", .port = 8767, .ready = false},
        SessionServiceEndpoint{.name = "hub", .unit_or_bin = "sovereign-hub-server", .health_url = "http://localhost:8766/api/status", .port = 8766, .ready = false},
        SessionServiceEndpoint{.name = "caps", .unit_or_bin = "caps_sidecar.py", .health_url = "http://localhost:8769/health", .port = 8769, .ready = false},
    };
}

SessionReadinessReport ServiceOrchestrator::EvaluateSessionReadiness(
    const std::function<bool(const SessionServiceEndpoint&)>& probe)
{
    SessionReadinessReport report;
    report.services = DefaultSessionTopology();
    for (auto& svc : report.services)
    {
        svc.ready = probe ? probe(svc) : false;
        if (svc.ready)
        {
            ++report.ready_count;
        }
    }
    report.all_ready = !report.services.empty() && report.ready_count == report.services.size();
    return report;
}
} // namespace sovereign::os_runtime
