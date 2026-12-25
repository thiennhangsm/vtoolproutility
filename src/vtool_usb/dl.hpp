#pragma once

#include "device.hpp"
#include "plist_mini.hpp"
#include <cstdint>
#include <string>

namespace ng {

struct Dl {
    SocketStream stream;
    double protocol_version = 0.0;
};

bool dl_open(Device& dev, uint16_t port, Dl& dl, std::string& err);
bool dl_open_service(Device& dev, const std::string& service, Dl& dl, std::string& err);
void dl_close(Dl& dl);
bool dl_send_plist(Dl& dl, const PlistNode& msg);
bool dl_recv_message(Dl& dl, PlistNode& out, std::string& out_cmd);
bool dl_handshake(Dl& dl, std::string& err);
bool dl_hello(Dl& dl, double& out_proto_ver, std::string& err);
bool dl_send_status(Dl& dl, int code, const std::string& status_msg, const PlistNode& info);
bool dl_send_disconnect(Dl& dl);
bool dl_send_raw(Dl& dl, const void* data, size_t len);
bool dl_recv_some(Dl& dl, void* buf, size_t max_len, size_t& out_len);

} // namespace ng
