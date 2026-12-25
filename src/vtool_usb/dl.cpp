#include "dl.hpp"

namespace ng {

bool dl_open(Device& dev, uint16_t port, Dl& dl, std::string& err) {
    if (!dl.stream.connect_device_port(dev.device_id, port)) {
        err = "Could not connect to mobilebackup2 port";
        return false;
    }
    return true;
}

bool dl_open_service(Device& dev, const std::string& service, Dl& dl, std::string& err) {
    if (!dev.connect_service(service, dl.stream)) {
        err = "Could not connect to " + service;
        return false;
    }
    return true;
}

void dl_close(Dl& dl) {
    dl.stream.close();
}

bool dl_send_plist(Dl& dl, const PlistNode& msg) {
    auto bp = plist_to_bplist(msg);
    uint32_t len = static_cast<uint32_t>(bp.size());
    uint8_t hdr[4] = {
        static_cast<uint8_t>((len >> 24) & 0xFF),
        static_cast<uint8_t>((len >> 16) & 0xFF),
        static_cast<uint8_t>((len >> 8) & 0xFF),
        static_cast<uint8_t>(len & 0xFF)
    };
    return dl.stream.send_all(hdr, 4) && dl.stream.send_all(bp.data(), bp.size());
}

bool dl_recv_message(Dl& dl, PlistNode& out, std::string& out_cmd) {
    out_cmd.clear();
    if (!dl.stream.recv_plist(out)) return false;
    if (out.is_array() && !out.arr_val.empty()) {
        out_cmd = out.arr_val[0].as_string();
    }
    return true;
}

bool dl_handshake(Dl& dl, std::string& err) {
    PlistNode msg;
    std::string cmd;
    if (!dl_recv_message(dl, msg, cmd) || cmd != "DLMessageVersionExchange") {
        err = "Expected DLMessageVersionExchange";
        return false;
    }
    PlistNode ack = PlistNode::make_array();
    ack.arr_val.push_back(PlistNode::make_string("DLMessageVersionExchange"));
    ack.arr_val.push_back(PlistNode::make_string("DLVersionsOk"));
    ack.arr_val.push_back(PlistNode::make_int(300));
    ack.arr_val.push_back(PlistNode::make_int(0));
    if (!dl_send_plist(dl, ack)) {
        err = "Failed to send DLVersionsOk";
        return false;
    }
    if (!dl_recv_message(dl, msg, cmd) || cmd != "DLMessageDeviceReady") {
        err = "Expected DLMessageDeviceReady";
        return false;
    }
    return true;
}

bool dl_hello(Dl& dl, double& out_proto_ver, std::string& err) {
    PlistNode versions = PlistNode::make_array();
    versions.arr_val.push_back(PlistNode::make_real(2.0));
    versions.arr_val.push_back(PlistNode::make_real(2.1));

    PlistNode hello = PlistNode::make_dict();
    hello.set("MessageName", PlistNode::make_string("Hello"));
    hello.set("SupportedProtocolVersions", std::move(versions));

    PlistNode proc = PlistNode::make_array();
    proc.arr_val.push_back(PlistNode::make_string("DLMessageProcessMessage"));
    proc.arr_val.push_back(std::move(hello));
    if (!dl_send_plist(dl, proc)) {
        err = "Failed to send Hello";
        return false;
    }
    PlistNode resp;
    std::string cmd;
    if (!dl_recv_message(dl, resp, cmd)) {
        err = "No response to Hello";
        return false;
    }
    out_proto_ver = 2.1;
    if (resp.is_array() && resp.arr_val.size() >= 2 && resp.arr_val[1].is_dict()) {
        if (auto* pv = resp.arr_val[1].get("ProtocolVersion")) {
            if (pv->type == PlistType::Real) out_proto_ver = pv->real_val;
        }
    }
    dl.protocol_version = out_proto_ver;
    return true;
}

bool dl_send_status(Dl& dl, int code, const std::string& status_msg, const PlistNode& info) {
    PlistNode status = PlistNode::make_array();
    status.arr_val.push_back(PlistNode::make_string("DLMessageStatusResponse"));
    status.arr_val.push_back(PlistNode::make_int(code));
    status.arr_val.push_back(PlistNode::make_string(status_msg));
    status.arr_val.push_back(info);
    return dl_send_plist(dl, status);
}

bool dl_send_disconnect(Dl& dl) {
    PlistNode msg = PlistNode::make_array();
    msg.arr_val.push_back(PlistNode::make_string("DLMessageDisconnect"));
    return dl_send_plist(dl, msg);
}

bool dl_send_raw(Dl& dl, const void* data, size_t len) {
    return dl.stream.send_all(data, len);
}

bool dl_recv_some(Dl& dl, void* buf, size_t max_len, size_t& out_len) {
    return dl.stream.recv_some(buf, max_len, out_len);
}

} // namespace ng
