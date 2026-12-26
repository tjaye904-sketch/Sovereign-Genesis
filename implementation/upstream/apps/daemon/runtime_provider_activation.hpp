#pragma once

#include "runtime_provider_bootstrap.hpp"
#include "sovereign_host.hpp"

#include <string>
#include <sys/types.h>

namespace sovereign::daemon
{

// Called only by the daemon-owned local control socket after SO_PEERCRED checks.
// The supplied bearer session and governance decision are revalidated by Core.
[[nodiscard]] std::string HandleRuntimeProviderControlRequest(
    const std::string& request,
    uid_t peer_uid,
    gid_t peer_gid,
    product::SovereignHost& host,
    const RuntimeProviderActivationResources& resources);

} // namespace sovereign::daemon
