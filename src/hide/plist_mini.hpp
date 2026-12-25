#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ng {

enum class PlistType {
    None,
    Boolean,
    Integer,
    Real,
    String,
    Data,
    Date,
    Array,
    Dict
};

struct PlistNode {
    PlistType type = PlistType::None;
    bool bool_val = false;
    int64_t int_val = 0;
    double real_val = 0.0;
    std::string str_val;
    std::vector<uint8_t> data_val;
    std::vector<PlistNode> arr_val;
    std::map<std::string, PlistNode> dict_val;

    static PlistNode make_bool(bool v) {
        PlistNode n; n.type = PlistType::Boolean; n.bool_val = v; return n;
    }
    static PlistNode make_int(int64_t v) {
        PlistNode n; n.type = PlistType::Integer; n.int_val = v; return n;
    }
    static PlistNode make_real(double v) {
        PlistNode n; n.type = PlistType::Real; n.real_val = v; return n;
    }
    static PlistNode make_string(std::string v) {
        PlistNode n; n.type = PlistType::String; n.str_val = std::move(v); return n;
    }
    static PlistNode make_data(std::vector<uint8_t> v) {
        PlistNode n; n.type = PlistType::Data; n.data_val = std::move(v); return n;
    }
    static PlistNode make_date(std::string iso) {
        PlistNode n; n.type = PlistType::Date; n.str_val = std::move(iso); return n;
    }
    static PlistNode make_array() {
        PlistNode n; n.type = PlistType::Array; return n;
    }
    static PlistNode make_dict() {
        PlistNode n; n.type = PlistType::Dict; return n;
    }

    bool is_dict() const { return type == PlistType::Dict; }
    bool is_array() const { return type == PlistType::Array; }
    const PlistNode* get(const std::string& key) const {
        if (type != PlistType::Dict) return nullptr;
        auto it = dict_val.find(key);
        return it == dict_val.end() ? nullptr : &it->second;
    }
    void set(const std::string& key, PlistNode val) {
        if (type != PlistType::Dict) {
            type = PlistType::Dict;
            dict_val.clear();
        }
        dict_val[key] = std::move(val);
    }
    std::string as_string(const std::string& def = {}) const {
        return (type == PlistType::String || type == PlistType::Date) ? str_val : def;
    }
    bool as_bool(bool def = false) const {
        if (type == PlistType::Boolean) return bool_val;
        if (type == PlistType::Integer) return int_val != 0;
        return def;
    }
    int64_t as_int(int64_t def = 0) const {
        if (type == PlistType::Integer) return int_val;
        if (type == PlistType::Boolean) return bool_val ? 1 : 0;
        return def;
    }
};

std::string plist_to_xml(const PlistNode& root);
std::vector<uint8_t> plist_to_bplist(const PlistNode& root);
bool plist_from_xml(const std::string& xml, PlistNode& out);
bool plist_from_memory(const uint8_t* data, size_t len, PlistNode& out);
PlistNode plist_sorted_copy(const PlistNode& node);

} // namespace ng
