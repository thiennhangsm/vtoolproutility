#include "backup.hpp"
#include "util.hpp"

#include <algorithm>
#include <ctime>

namespace ng {

static void put_u16_be(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(v & 0xFF));
}

static void put_u32_be(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(v & 0xFF));
}

static void put_u64_be(std::vector<uint8_t>& buf, uint64_t v) {
    for (int s = 56; s >= 0; s -= 8) {
        buf.push_back(static_cast<uint8_t>((v >> s) & 0xFF));
    }
}

static void put_mbdb_str(std::vector<uint8_t>& buf, const std::string& s) {
    if (s.empty()) {
        put_u16_be(buf, 0x0000);
        return;
    }
    put_u16_be(buf, static_cast<uint16_t>(s.size()));
    buf.insert(buf.end(), s.begin(), s.end());
}

static std::string iso_utc_now() {
    std::time_t now = std::time(nullptr);
    std::tm gmt{};
    gmtime_s(&gmt, &now);
    char buf[32]{};
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &gmt);
    return buf;
}

bool write_backup(const std::vector<TweakFile>& files,
                  const std::string& backup_root,
                  const DeviceInfoForBackup& dev,
                  std::string& out_backup_dir) {
    if (dev.udid.empty() || files.empty()) {
        log("[!] write_backup: empty UDID or no files");
        return false;
    }
    out_backup_dir = path_join(backup_root, dev.udid);
    if (!ensure_dir(out_backup_dir)) {
        log("[!] cannot create backup dir " + out_backup_dir);
        return false;
    }

    std::vector<TweakFile> sorted = files;
    std::sort(sorted.begin(), sorted.end(), [](const TweakFile& a, const TweakFile& b) {
        if (a.domain != b.domain) return a.domain < b.domain;
        return a.rel_path < b.rel_path;
    });

    // Write each payload file by SHA1(domain + "-" + rel_path) and build Manifest.mbdb
    // Include domain root ("") and all intermediate parent directories (mode 040755)
    std::vector<TweakFile> all_entries;
    auto has_entry = [&](const std::string& dom, const std::string& rel) {
        for (const auto& e : all_entries) {
            if (e.domain == dom && e.rel_path == rel) return true;
        }
        return false;
    };
    for (const auto& tf : sorted) {
        if (!has_entry(tf.domain, "")) {
            TweakFile d;
            d.domain = tf.domain;
            d.rel_path = "";
            d.mode = 040755;
            d.uid = tf.uid;
            d.gid = tf.gid;
            all_entries.push_back(std::move(d));
        }
        size_t pos = 0;
        while ((pos = tf.rel_path.find('/', pos)) != std::string::npos) {
            std::string parent = tf.rel_path.substr(0, pos);
            if (!has_entry(tf.domain, parent)) {
                TweakFile d;
                d.domain = tf.domain;
                d.rel_path = parent;
                d.mode = 040755;
                d.uid = tf.uid;
                d.gid = tf.gid;
                all_entries.push_back(std::move(d));
            }
            ++pos;
        }
        all_entries.push_back(tf);
    }
    std::sort(all_entries.begin(), all_entries.end(), [](const TweakFile& a, const TweakFile& b) {
        if (a.domain != b.domain) return a.domain < b.domain;
        return a.rel_path < b.rel_path;
    });

    std::vector<uint8_t> mbdb = {'m', 'b', 'd', 'b', 0x05, 0x00};
    uint32_t now_ts = static_cast<uint32_t>(std::time(nullptr));

    for (const auto& tf : all_entries) {
        if ((tf.mode & 040000) == 0) {
            std::string key = tf.domain + "-" + tf.rel_path;
            std::string file_id = sha1_hex(key.data(), key.size());
            std::string out_path = path_join(out_backup_dir, file_id);
            if (!write_file(out_path, tf.data.data(), tf.data.size())) {
                log("[!] cannot write backup file " + out_path);
                return false;
            }
        }

        put_mbdb_str(mbdb, tf.domain);
        put_mbdb_str(mbdb, tf.rel_path);
        put_mbdb_str(mbdb, tf.is_symlink ? tf.link_target : "");
        if ((tf.mode & 040000) == 0 && !tf.is_symlink) {
            auto h = sha1_raw(tf.data.data(), tf.data.size());
            put_u16_be(mbdb, static_cast<uint16_t>(h.size()));
            mbdb.insert(mbdb.end(), h.begin(), h.end());
        } else {
            put_mbdb_str(mbdb, ""); // datahash
        }
        put_mbdb_str(mbdb, ""); // encryption key
        put_u16_be(mbdb, tf.mode);
        put_u32_be(mbdb, 0); // unknown1
        put_u32_be(mbdb, 0); // unknown2
        put_u32_be(mbdb, tf.uid);
        put_u32_be(mbdb, tf.gid);
        put_u32_be(mbdb, now_ts);
        put_u32_be(mbdb, now_ts);
        put_u32_be(mbdb, now_ts);
        put_u64_be(mbdb, (tf.mode & 040000) ? 0ULL : static_cast<uint64_t>(tf.data.size()));
        mbdb.push_back(tf.is_symlink ? 0x00 : 0x04); // flag
        mbdb.push_back(0x00); // property count
    }

    if (!write_file(path_join(out_backup_dir, "Manifest.mbdb"), mbdb.data(), mbdb.size())) {
        log("[!] cannot write Manifest.mbdb");
        return false;
    }

    // Status.plist
    PlistNode status = PlistNode::make_dict();
    status.set("BackupState", PlistNode::make_string("new"));
    status.set("Date", PlistNode::make_date("1970-01-01T00:00:00Z"));
    status.set("IsFullBackup", PlistNode::make_bool(false));
    status.set("SnapshotState", PlistNode::make_string("finished"));
    status.set("UUID", PlistNode::make_string("00000000-0000-0000-0000-000000000000"));
    status.set("Version", PlistNode::make_string("2.4"));
    std::string statusXml = plist_to_xml(plist_sorted_copy(status));
    if (!write_file(path_join(out_backup_dir, "Status.plist"), statusXml.data(), statusXml.size())) {
        log("[!] cannot write Status.plist");
        return false;
    }

    // Manifest.plist (BackupKeyBag provided by server)
    PlistNode manifest = PlistNode::make_dict();
    manifest.set("BackupKeyBag", PlistNode::make_data(base64_decode(dev.keybag_b64)));
    manifest.set("Lockdown", PlistNode::make_dict());
    manifest.set("SystemDomainsVersion", PlistNode::make_string("20.0"));
    manifest.set("Version", PlistNode::make_string("9.1"));
    std::string manifestXml = plist_to_xml(plist_sorted_copy(manifest));
    if (!write_file(path_join(out_backup_dir, "Manifest.plist"), manifestXml.data(), manifestXml.size())) {
        log("[!] cannot write Manifest.plist");
        return false;
    }

    // Info.plist
    PlistNode info = PlistNode::make_dict();
    info.set("Build Version", PlistNode::make_string(dev.build_version));
    info.set("Device Name", PlistNode::make_string(dev.device_name));
    info.set("Display Name", PlistNode::make_string(dev.device_name));
    if (!dev.imei.empty()) info.set("IMEI", PlistNode::make_string(dev.imei));
    info.set("Last Backup Date", PlistNode::make_date(iso_utc_now()));
    info.set("Product Type", PlistNode::make_string(dev.product_type));
    info.set("Product Version", PlistNode::make_string(dev.product_version));
    info.set("Serial Number", PlistNode::make_string(dev.serial_number));
    info.set("Target Identifier", PlistNode::make_string(dev.udid));
    info.set("Target Type", PlistNode::make_string("Device"));
    info.set("Unique Identifier", PlistNode::make_string(dev.udid));
    std::string infoXml = plist_to_xml(plist_sorted_copy(info));
    if (!write_file(path_join(out_backup_dir, "Info.plist"), infoXml.data(), infoXml.size())) {
        log("[!] cannot write Info.plist");
        return false;
    }

    log("[i] backup created at: " + out_backup_dir);
    return true;
}

} // namespace ng
