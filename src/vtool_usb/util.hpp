#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ng {

using LogCallback = std::function<void(const std::string&)>;

void set_log_callback(LogCallback cb);
void log(const std::string& msg);
std::string vformat(const char* fmt, ...);
void logf(const char* fmt, ...);

std::string sha1_hex(const void* data, size_t len);
std::vector<uint8_t> sha1_raw(const void* data, size_t len);
std::string sha256_hex(const void* data, size_t len);
std::vector<uint8_t> base64_decode(const std::string& b64);
std::string base64_encode(const void* data, size_t len);

bool write_file(const std::string& path, const void* data, size_t len);
bool read_file(const std::string& path, std::vector<uint8_t>& out);
bool file_exists(const std::string& path);
bool ensure_dir(const std::string& path);
std::string path_join(const std::string& a, const std::string& b);
std::string make_temp_dir(const std::string& prefix = "thp_");

std::wstring utf8_to_w(const std::string& s);
std::string w_to_utf8(const std::wstring& w);

} // namespace ng
