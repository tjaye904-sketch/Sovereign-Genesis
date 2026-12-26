#pragma once

#include <string>
#include <sys/types.h>

namespace sovereign::product { class SovereignHost; }

namespace sovereign::daemon
{
class PresenceChatService;

[[nodiscard]] std::string HandleMissionControlControlRequest(
    const std::string& request, uid_t peer_uid, gid_t peer_gid,
    sovereign::product::SovereignHost& host, PresenceChatService* presence_chat = nullptr,
    uid_t allowed_face_uid = static_cast<uid_t>(-1),
    uid_t allowed_trusted_device_uid = static_cast<uid_t>(-1));
} // namespace sovereign::daemon
