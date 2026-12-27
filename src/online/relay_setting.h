#pragma once

// The relay server of the Online battle menu (`config.ini` [online] `server`): the one offered, and how a saved one is read.

#include <string>

namespace gt3r {
class IniDocument;
}

namespace tt::online {

// The relay server used until the player chooses another (or none) in Settings or on the lobby's first page.
inline constexpr const char* kOfferedServer = "relay.gtmods.site:47631";
// A relay offered by default before: in config.ini only because it was the default then, so it stands for kOfferedServer.
bool former_offered_server(const std::string& server);
// The relay server of `config.ini` [online] `server`: kOfferedServer while the key is absent or holds a former default,
// "" when the player chose none. With TTR_NET_LOOPBACK (tests) nothing is offered.
std::string relay_server(const gt3r::IniDocument& cfg);

} // namespace tt::online
