#include "plist_mini.hpp"
#include "util.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <sstream>

namespace ng {

static std::string xml_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

static std::string xml_unescape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '&') {
            if (s.compare(i, 4, "&lt;") == 0) { out.push_back('<'); i += 3; continue; }
            if (s.compare(i, 4, "&gt;") == 0) { out.push_back('>'); i += 3; continue; }
            if (s.compare(i, 5, "&amp;") == 0) { out.push_back('&'); i += 4; continue; }
            if (s.compare(i, 6, "&apos;") == 0) { out.push_back('\''); i += 5; continue; }
            if (s.compare(i, 6, "&quot;") == 0) { out.push_back('"'); i += 5; continue; }
        }
        out.push_back(s[i]);
    }
    return out;
}

static void indent(std::string& out, int depth) {
    for (int i = 0; i < depth; ++i) out.push_back('\t');
}

static void write_xml_node(const PlistNode& node, std::string& out, int depth) {
    switch (node.type) {
        case PlistType::Boolean:
            indent(out, depth);
            out += node.bool_val ? "<true/>\n" : "<false/>\n";
            break;
        case PlistType::Integer:
            indent(out, depth);
            out += "<integer>" + std::to_string(node.int_val) + "</integer>\n";
            break;
        case PlistType::Real: {
            indent(out, depth);
            char buf[64]{};
            std::snprintf(buf, sizeof(buf), "%.17g", node.real_val);
            out += "<real>" + std::string(buf) + "</real>\n";
            break;
        }
        case PlistType::String:
            indent(out, depth);
            out += "<string>" + xml_escape(node.str_val) + "</string>\n";
            break;
        case PlistType::Date:
            indent(out, depth);
            out += "<date>" + xml_escape(node.str_val) + "</date>\n";
            break;
        case PlistType::Data:
            indent(out, depth);
            out += "<data>" + base64_encode(node.data_val.data(), node.data_val.size()) + "</data>\n";
            break;
        case PlistType::Array:
            indent(out, depth);
            if (node.arr_val.empty()) {
                out += "<array/>\n";
            } else {
                out += "<array>\n";
                for (const auto& item : node.arr_val) {
                    write_xml_node(item, out, depth + 1);
                }
                indent(out, depth);
                out += "</array>\n";
            }
            break;
        case PlistType::Dict:
            indent(out, depth);
            if (node.dict_val.empty()) {
                out += "<dict/>\n";
            } else {
                out += "<dict>\n";
                for (const auto& kv : node.dict_val) {
                    indent(out, depth + 1);
                    out += "<key>" + xml_escape(kv.first) + "</key>\n";
                    write_xml_node(kv.second, out, depth + 1);
                }
                indent(out, depth);
                out += "</dict>\n";
            }
            break;
        default:
            break;
    }
}

std::string plist_to_xml(const PlistNode& root) {
    std::string out =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\">\n";
    write_xml_node(root, out, 0);
    out += "</plist>\n";
    return out;
}

std::vector<uint8_t> plist_to_bplist(const PlistNode& root) {
    std::vector<const PlistNode*> objs;
    std::deque<PlistNode> key_nodes;
    std::vector<std::vector<uint32_t>> children_refs;

    std::function<uint32_t(const PlistNode&)> flatten = [&](const PlistNode& n) -> uint32_t {
        uint32_t my_idx = static_cast<uint32_t>(objs.size());
        objs.push_back(&n);
        children_refs.emplace_back();
        if (n.type == PlistType::Array) {
            std::vector<uint32_t> refs;
            refs.reserve(n.arr_val.size());
            for (const auto& c : n.arr_val) refs.push_back(flatten(c));
            children_refs[my_idx] = std::move(refs);
        } else if (n.type == PlistType::Dict) {
            std::vector<uint32_t> krefs, vrefs;
            krefs.reserve(n.dict_val.size());
            vrefs.reserve(n.dict_val.size());
            for (const auto& kv : n.dict_val) {
                uint32_t kidx = static_cast<uint32_t>(objs.size());
                key_nodes.push_back(PlistNode::make_string(kv.first));
                objs.push_back(&key_nodes.back());
                children_refs.emplace_back();
                krefs.push_back(kidx);
            }
            for (const auto& kv : n.dict_val) {
                vrefs.push_back(flatten(kv.second));
            }
            krefs.insert(krefs.end(), vrefs.begin(), vrefs.end());
            children_refs[my_idx] = std::move(krefs);
        }
        return my_idx;
    };
    flatten(root);

    uint8_t ref_size = (objs.size() <= 255) ? 1 : (objs.size() <= 65535 ? 2 : 4);
    std::vector<uint8_t> out = {'b', 'p', 'l', 'i', 's', 't', '0', '0'};
    std::vector<uint64_t> offsets;
    offsets.reserve(objs.size());

    auto write_be = [&](uint64_t v, size_t nbytes) {
        for (int s = static_cast<int>(nbytes - 1) * 8; s >= 0; s -= 8) {
            out.push_back(static_cast<uint8_t>((v >> s) & 0xFF));
        }
    };
    auto write_marker_len = [&](uint8_t hi, uint64_t len) {
        if (len < 15) {
            out.push_back(static_cast<uint8_t>((hi << 4) | len));
        } else {
            out.push_back(static_cast<uint8_t>((hi << 4) | 0x0F));
            if (len <= 0xFF) { out.push_back(0x10); write_be(len, 1); }
            else if (len <= 0xFFFF) { out.push_back(0x11); write_be(len, 2); }
            else { out.push_back(0x12); write_be(len, 4); }
        }
    };

    for (size_t i = 0; i < objs.size(); ++i) {
        offsets.push_back(out.size());
        const PlistNode& n = *objs[i];
        switch (n.type) {
            case PlistType::Boolean:
                out.push_back(n.bool_val ? 0x09 : 0x08);
                break;
            case PlistType::Integer: {
                uint64_t u = static_cast<uint64_t>(n.int_val);
                if (n.int_val >= 0 && u <= 0xFF) { out.push_back(0x10); write_be(u, 1); }
                else if (n.int_val >= 0 && u <= 0xFFFF) { out.push_back(0x11); write_be(u, 2); }
                else if (n.int_val >= 0 && u <= 0xFFFFFFFFULL) { out.push_back(0x12); write_be(u, 4); }
                else { out.push_back(0x13); write_be(u, 8); }
                break;
            }
            case PlistType::Real: {
                out.push_back(0x23);
                uint64_t u = 0;
                std::memcpy(&u, &n.real_val, 8);
                write_be(u, 8);
                break;
            }
            case PlistType::String: {
                write_marker_len(0x5, n.str_val.size());
                out.insert(out.end(), n.str_val.begin(), n.str_val.end());
                break;
            }
            case PlistType::Data: {
                write_marker_len(0x4, n.data_val.size());
                out.insert(out.end(), n.data_val.begin(), n.data_val.end());
                break;
            }
            case PlistType::Date: {
                out.push_back(0x33);
                uint64_t u = 0;
                write_be(u, 8);
                break;
            }
            case PlistType::Array: {
                write_marker_len(0xA, n.arr_val.size());
                for (uint32_t r : children_refs[i]) write_be(r, ref_size);
                break;
            }
            case PlistType::Dict: {
                write_marker_len(0xD, n.dict_val.size());
                for (uint32_t r : children_refs[i]) write_be(r, ref_size);
                break;
            }
            default:
                out.push_back(0x00);
                break;
        }
    }

    uint64_t off_table_pos = out.size();
    uint8_t off_size = (off_table_pos <= 0xFF) ? 1 : (off_table_pos <= 0xFFFF ? 2 : (off_table_pos <= 0xFFFFFFFFULL ? 4 : 8));
    for (uint64_t o : offsets) write_be(o, off_size);

    // 32-byte trailer
    for (int z = 0; z < 6; ++z) out.push_back(0);
    out.push_back(off_size);
    out.push_back(ref_size);
    write_be(objs.size(), 8);
    write_be(0, 8); // top object
    write_be(off_table_pos, 8);
    return out;
}

namespace {
struct XmlCursor {
    const std::string& s;
    size_t pos = 0;

    void skip_ws() {
        while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos]))) ++pos;
    }

    bool find_tag(std::string& tag, bool& is_close, bool& self_close) {
        while (true) {
            size_t lt = s.find('<', pos);
            if (lt == std::string::npos) return false;
            if (s.compare(lt, 2, "<?") == 0) {
                size_t end = s.find("?>", lt + 2);
                pos = (end == std::string::npos) ? s.size() : end + 2;
                continue;
            }
            if (s.compare(lt, 4, "<!--") == 0) {
                size_t end = s.find("-->", lt + 4);
                pos = (end == std::string::npos) ? s.size() : end + 3;
                continue;
            }
            if (s.compare(lt, 2, "<!") == 0) {
                size_t end = s.find('>', lt + 2);
                pos = (end == std::string::npos) ? s.size() : end + 1;
                continue;
            }
            size_t gt = s.find('>', lt + 1);
            if (gt == std::string::npos) return false;
            std::string raw = s.substr(lt + 1, gt - lt - 1);
            pos = gt + 1;
            is_close = !raw.empty() && raw[0] == '/';
            self_close = !raw.empty() && raw.back() == '/';
            if (is_close) raw.erase(raw.begin());
            if (self_close) raw.pop_back();
            size_t sp = raw.find_first_of(" \t\r\n");
            tag = (sp == std::string::npos) ? raw : raw.substr(0, sp);
            return true;
        }
    }

    std::string read_text_until(const std::string& end_tag) {
        std::string needle = "</" + end_tag + ">";
        size_t end = s.find(needle, pos);
        if (end == std::string::npos) return {};
        std::string text = s.substr(pos, end - pos);
        pos = end + needle.size();
        return xml_unescape(text);
    }
};

bool parse_xml_node(XmlCursor& c, PlistNode& out, const std::string& first_tag, bool self_close) {
    if (first_tag == "true") { out = PlistNode::make_bool(true); return true; }
    if (first_tag == "false") { out = PlistNode::make_bool(false); return true; }
    if (first_tag == "integer") {
        std::string t = self_close ? "0" : c.read_text_until("integer");
        out = PlistNode::make_int(std::strtoll(t.c_str(), nullptr, 10));
        return true;
    }
    if (first_tag == "real") {
        std::string t = self_close ? "0" : c.read_text_until("real");
        out = PlistNode::make_real(std::strtod(t.c_str(), nullptr));
        return true;
    }
    if (first_tag == "string") {
        std::string t = self_close ? "" : c.read_text_until("string");
        out = PlistNode::make_string(std::move(t));
        return true;
    }
    if (first_tag == "date") {
        std::string t = self_close ? "" : c.read_text_until("date");
        out = PlistNode::make_date(std::move(t));
        return true;
    }
    if (first_tag == "data") {
        std::string t = self_close ? "" : c.read_text_until("data");
        out = PlistNode::make_data(base64_decode(t));
        return true;
    }
    if (first_tag == "array") {
        out = PlistNode::make_array();
        if (self_close) return true;
        while (true) {
            std::string tag;
            bool is_close = false, sc = false;
            if (!c.find_tag(tag, is_close, sc)) return false;
            if (is_close && tag == "array") return true;
            if (is_close) continue;
            PlistNode item;
            if (!parse_xml_node(c, item, tag, sc)) return false;
            out.arr_val.push_back(std::move(item));
        }
    }
    if (first_tag == "dict") {
        out = PlistNode::make_dict();
        if (self_close) return true;
        while (true) {
            std::string tag;
            bool is_close = false, sc = false;
            if (!c.find_tag(tag, is_close, sc)) return false;
            if (is_close && tag == "dict") return true;
            if (is_close) continue;
            if (tag != "key") continue;
            std::string key = sc ? "" : c.read_text_until("key");
            std::string vtag;
            bool vclose = false, vsc = false;
            if (!c.find_tag(vtag, vclose, vsc) || vclose) return false;
            PlistNode val;
            if (!parse_xml_node(c, val, vtag, vsc)) return false;
            out.dict_val[key] = std::move(val);
        }
    }
    return false;
}
} // namespace

bool plist_from_xml(const std::string& xml, PlistNode& out) {
    XmlCursor c{xml, 0};
    std::string tag;
    bool is_close = false, sc = false;
    while (c.find_tag(tag, is_close, sc)) {
        if (is_close) continue;
        if (tag == "plist") continue;
        return parse_xml_node(c, out, tag, sc);
    }
    return false;
}

static bool parse_bplist(const uint8_t* data, size_t len, PlistNode& out) {
    if (len < 40 || std::memcmp(data, "bplist00", 8) != 0) return false;
    const uint8_t* trailer = data + len - 32;
    uint8_t offset_size = trailer[6];
    uint8_t ref_size = trailer[7];
    auto read_be = [](const uint8_t* p, size_t n) -> uint64_t {
        uint64_t v = 0;
        for (size_t i = 0; i < n; ++i) v = (v << 8) | p[i];
        return v;
    };
    if (offset_size == 0 || offset_size > 8 || ref_size == 0 || ref_size > 8) return false;
    uint64_t num_objects = read_be(trailer + 8, 8);
    uint64_t top_object = read_be(trailer + 16, 8);
    uint64_t offset_table_offset = read_be(trailer + 24, 8);
    if (num_objects == 0 || top_object >= num_objects) return false;
    if (offset_table_offset + num_objects * offset_size > len - 32) return false;

    auto obj_offset = [&](uint64_t idx) -> uint64_t {
        return read_be(data + offset_table_offset + idx * offset_size, offset_size);
    };

    auto read_len = [&](size_t& pos, uint8_t info) -> uint64_t {
        if (info != 0x0F) return info;
        if (pos >= len - 32) return 0;
        uint8_t tag = data[pos++];
        if ((tag & 0xF0) != 0x10) return 0;
        size_t nbytes = size_t(1) << (tag & 0x0F);
        if (pos + nbytes > len - 32) return 0;
        uint64_t v = read_be(data + pos, nbytes);
        pos += nbytes;
        return v;
    };

    std::function<bool(uint64_t, PlistNode&, int)> decode = [&](uint64_t idx, PlistNode& node, int depth) -> bool {
        if (depth > 64 || idx >= num_objects) return false;
        uint64_t off = obj_offset(idx);
        if (off >= offset_table_offset) return false;
        size_t pos = static_cast<size_t>(off);
        uint8_t marker = data[pos++];
        uint8_t hi = (marker >> 4) & 0x0F;
        uint8_t lo = marker & 0x0F;

        switch (hi) {
            case 0x0:
                if (lo == 0x08) { node = PlistNode::make_bool(false); return true; }
                if (lo == 0x09) { node = PlistNode::make_bool(true); return true; }
                node = PlistNode{};
                return true;
            case 0x1: {
                size_t n = size_t(1) << lo;
                if (pos + n > offset_table_offset) return false;
                uint64_t u = read_be(data + pos, n);
                int64_t sv = static_cast<int64_t>(u);
                if (n == 1 && (u & 0x80)) sv = static_cast<int8_t>(u);
                else if (n == 2 && (u & 0x8000)) sv = static_cast<int16_t>(u);
                else if (n == 4 && (u & 0x80000000ULL)) sv = static_cast<int32_t>(u);
                node = PlistNode::make_int(sv);
                return true;
            }
            case 0x2: {
                size_t n = size_t(1) << lo;
                if (pos + n > offset_table_offset) return false;
                if (n == 4) {
                    uint32_t u = static_cast<uint32_t>(read_be(data + pos, 4));
                    float f = 0; std::memcpy(&f, &u, 4);
                    node = PlistNode::make_real(f);
                } else if (n == 8) {
                    uint64_t u = read_be(data + pos, 8);
                    double d = 0; std::memcpy(&d, &u, 8);
                    node = PlistNode::make_real(d);
                } else return false;
                return true;
            }
            case 0x3: {
                if (pos + 8 > offset_table_offset) return false;
                uint64_t u = read_be(data + pos, 8);
                double d = 0; std::memcpy(&d, &u, 8);
                node = PlistNode::make_date(std::to_string(d));
                return true;
            }
            case 0x4: {
                uint64_t cnt = read_len(pos, lo);
                if (pos + cnt > offset_table_offset) return false;
                node = PlistNode::make_data(std::vector<uint8_t>(data + pos, data + pos + cnt));
                return true;
            }
            case 0x5: {
                uint64_t cnt = read_len(pos, lo);
                if (pos + cnt > offset_table_offset) return false;
                node = PlistNode::make_string(std::string(reinterpret_cast<const char*>(data + pos), static_cast<size_t>(cnt)));
                return true;
            }
            case 0x6: {
                uint64_t cnt = read_len(pos, lo);
                if (pos + cnt * 2 > offset_table_offset) return false;
                std::wstring w(static_cast<size_t>(cnt), L'\0');
                for (size_t i = 0; i < cnt; ++i) {
                    w[i] = static_cast<wchar_t>((data[pos + i * 2] << 8) | data[pos + i * 2 + 1]);
                }
                node = PlistNode::make_string(w_to_utf8(w));
                return true;
            }
            case 0x8: {
                size_t n = size_t(lo) + 1;
                if (pos + n > offset_table_offset) return false;
                node = PlistNode::make_int(static_cast<int64_t>(read_be(data + pos, n)));
                return true;
            }
            case 0xA: {
                uint64_t cnt = read_len(pos, lo);
                if (pos + cnt * ref_size > offset_table_offset) return false;
                node = PlistNode::make_array();
                node.arr_val.reserve(static_cast<size_t>(cnt));
                for (uint64_t i = 0; i < cnt; ++i) {
                    uint64_t ref = read_be(data + pos + i * ref_size, ref_size);
                    PlistNode child;
                    if (!decode(ref, child, depth + 1)) return false;
                    node.arr_val.push_back(std::move(child));
                }
                return true;
            }
            case 0xD: {
                uint64_t cnt = read_len(pos, lo);
                if (pos + cnt * 2 * ref_size > offset_table_offset) return false;
                node = PlistNode::make_dict();
                for (uint64_t i = 0; i < cnt; ++i) {
                    uint64_t kref = read_be(data + pos + i * ref_size, ref_size);
                    uint64_t vref = read_be(data + pos + (cnt + i) * ref_size, ref_size);
                    PlistNode kNode, vNode;
                    if (!decode(kref, kNode, depth + 1) || !decode(vref, vNode, depth + 1)) return false;
                    node.dict_val[kNode.as_string()] = std::move(vNode);
                }
                return true;
            }
            default:
                return false;
        }
    };

    return decode(top_object, out, 0);
}

bool plist_from_memory(const uint8_t* data, size_t len, PlistNode& out) {
    if (!data || len == 0) return false;
    if (len >= 8 && std::memcmp(data, "bplist00", 8) == 0) {
        return parse_bplist(data, len, out);
    }
    std::string s(reinterpret_cast<const char*>(data), len);
    return plist_from_xml(s, out);
}

PlistNode plist_sorted_copy(const PlistNode& node) {
    if (node.type == PlistType::Dict) {
        PlistNode copy = PlistNode::make_dict();
        for (const auto& kv : node.dict_val) {
            copy.dict_val[kv.first] = plist_sorted_copy(kv.second);
        }
        return copy;
    }
    if (node.type == PlistType::Array) {
        PlistNode copy = PlistNode::make_array();
        copy.arr_val.reserve(node.arr_val.size());
        for (const auto& item : node.arr_val) {
            copy.arr_val.push_back(plist_sorted_copy(item));
        }
        return copy;
    }
    return node;
}

} // namespace ng
