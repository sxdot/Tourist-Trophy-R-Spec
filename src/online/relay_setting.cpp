#include "online/relay_setting.h"

#include "base/config.h"

#include <cstdlib>
#include <optional>

namespace tt::online {

bool former_offered_server(const std::string& server) {
    const std::string s = gt3r::to_lower(gt3r::trim(server));
    return s == "gt3r.gameversions.com" || s == "gt3r.gameversions.com:47631";
}

std::string relay_server(const gt3r::IniDocument& cfg) {
    const std::optional<std::string> s = cfg.get("online", "server");
    if (!s || former_offered_server(*s)) return std::getenv("TTR_NET_LOOPBACK") ? "" : kOfferedServer;
    return std::string(gt3r::trim(*s));
}

} // namespace tt::online
