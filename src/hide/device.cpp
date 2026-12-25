#include "device.hpp"
#include "dl.hpp"
#include "util.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincrypt.h>
#include <ncrypt.h>
#include <security.h>
#include <schannel.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <cstring>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "secur32.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ncrypt.lib")

namespace ng {

struct SslState {
    CredHandle cred{};
    CtxtHandle ctx{};
    bool has_cred = false;
    bool has_ctx = false;
    SecPkgContext_StreamSizes sizes{};
    std::vector<uint8_t> enc_buf;
    std::vector<uint8_t> dec_buf;
    PCCERT_CONTEXT client_cert = nullptr;
    HCRYPTPROV h_prov = 0;
    HCRYPTKEY h_key = 0;
    std::wstring container_name;

    ~SslState() {
        if (has_ctx) DeleteSecurityContext(&ctx);
        if (has_cred) FreeCredentialsHandle(&cred);
        if (client_cert) CertFreeCertificateContext(client_cert);
        if (h_key) CryptDestroyKey(h_key);
        if (h_prov) CryptReleaseContext(h_prov, 0);
        if (!container_name.empty()) {
            HCRYPTPROV tmp = 0;
            CryptAcquireContextW(&tmp, container_name.c_str(), MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET);
        }
    }
};

static void ensure_wsa() {
    static bool init = false;
    if (!init) {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
        init = true;
    }
}

static uint32_t read_u32_le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

static uint32_t read_u32_be(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

SocketStream::SocketStream() = default;
SocketStream::~SocketStream() { close(); }

SocketStream::SocketStream(SocketStream&& o) noexcept : sock_(o.sock_), ssl_(std::move(o.ssl_)) {
    o.sock_ = ~0ULL;
}

SocketStream& SocketStream::operator=(SocketStream&& o) noexcept {
    if (this != &o) {
        close();
        sock_ = o.sock_;
        ssl_ = std::move(o.ssl_);
        o.sock_ = ~0ULL;
    }
    return *this;
}

void SocketStream::close() {
    ssl_.reset();
    if (sock_ != ~0ULL) {
        closesocket(static_cast<SOCKET>(sock_));
        sock_ = ~0ULL;
    }
}

bool SocketStream::connect_usbmux() {
    ensure_wsa();
    close();
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
    DWORD tv = 120000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(27015);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        closesocket(s);
        return false;
    }
    sock_ = static_cast<uintptr_t>(s);
    return true;
}

static bool raw_send_all(SOCKET s, const void* data, size_t len) {
    const char* p = reinterpret_cast<const char*>(data);
    size_t sent = 0;
    while (sent < len) {
        int n = send(s, p + sent, static_cast<int>(len - sent), 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

static std::atomic<uint64_t> g_sslContainerSeq{0};

static bool load_pem_cert_and_key(const std::string& cert_pem, const std::string& key_pem,
                                  PCCERT_CONTEXT& out_cert, HCRYPTPROV& out_prov, HCRYPTKEY& out_key,
                                  std::wstring& out_container) {
    out_cert = nullptr;
    out_prov = 0;
    out_key = 0;
    out_container.clear();
    if (cert_pem.empty() || key_pem.empty()) return false;

    DWORD derCertLen = 0;
    if (!CryptStringToBinaryA(cert_pem.c_str(), static_cast<DWORD>(cert_pem.size()),
                              CRYPT_STRING_BASE64HEADER, nullptr, &derCertLen, nullptr, nullptr)) {
        return false;
    }
    std::vector<uint8_t> derCert(derCertLen);
    if (!CryptStringToBinaryA(cert_pem.c_str(), static_cast<DWORD>(cert_pem.size()),
                              CRYPT_STRING_BASE64HEADER, derCert.data(), &derCertLen, nullptr, nullptr)) {
        return false;
    }

    PCCERT_CONTEXT cert = CertCreateCertificateContext(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, derCert.data(), derCertLen);
    if (!cert) return false;

    DWORD derKeyLen = 0;
    if (!CryptStringToBinaryA(key_pem.c_str(), static_cast<DWORD>(key_pem.size()),
                              CRYPT_STRING_BASE64HEADER, nullptr, &derKeyLen, nullptr, nullptr)) {
        CertFreeCertificateContext(cert);
        return false;
    }
    std::vector<uint8_t> derKey(derKeyLen);
    if (!CryptStringToBinaryA(key_pem.c_str(), static_cast<DWORD>(key_pem.size()),
                              CRYPT_STRING_BASE64HEADER, derKey.data(), &derKeyLen, nullptr, nullptr)) {
        CertFreeCertificateContext(cert);
        return false;
    }

    DWORD rsaBufLen = 0;
    BYTE* rsaBuf = nullptr;
    if (!CryptDecodeObjectEx(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, PKCS_RSA_PRIVATE_KEY,
                             derKey.data(), derKeyLen, CRYPT_DECODE_ALLOC_FLAG, nullptr, &rsaBuf, &rsaBufLen)) {
        // Try PKCS#8 PrivateKeyInfo wrapper -> inner PKCS#1 RSA private key
        DWORD pkiLen = 0;
        CRYPT_PRIVATE_KEY_INFO* pki = nullptr;
        if (CryptDecodeObjectEx(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, PKCS_PRIVATE_KEY_INFO,
                                derKey.data(), derKeyLen, CRYPT_DECODE_ALLOC_FLAG, nullptr, &pki, &pkiLen)) {
            CryptDecodeObjectEx(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, PKCS_RSA_PRIVATE_KEY,
                                pki->PrivateKey.pbData, pki->PrivateKey.cbData,
                                CRYPT_DECODE_ALLOC_FLAG, nullptr, &rsaBuf, &rsaBufLen);
            LocalFree(pki);
        }
        if (!rsaBuf) {
            CertFreeCertificateContext(cert);
            return false;
        }
    }

    HCRYPTPROV hProv = 0;
    HCRYPTKEY hKey = 0;
    bool ok = false;
    uint64_t seq = ++g_sslContainerSeq;
    std::wstring cont = L"thp_SSL_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(seq);
    CryptAcquireContextW(&hProv, cont.c_str(), MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET);
    if (CryptAcquireContextW(&hProv, cont.c_str(), MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET)) {
        if (CryptImportKey(hProv, rsaBuf, rsaBufLen, 0, CRYPT_EXPORTABLE, &hKey)) {
            CRYPT_KEY_PROV_INFO kpi{};
            kpi.pwszContainerName = const_cast<LPWSTR>(cont.c_str());
            kpi.pwszProvName = const_cast<LPWSTR>(MS_ENH_RSA_AES_PROV_W);
            kpi.dwProvType = PROV_RSA_AES;
            kpi.dwKeySpec = AT_KEYEXCHANGE;
            if (CertSetCertificateContextProperty(cert, CERT_KEY_PROV_INFO_PROP_ID, 0, &kpi)) {
                ok = true;
            } else {
                CryptDestroyKey(hKey);
                hKey = 0;
            }
        }
        if (!ok) {
            CryptReleaseContext(hProv, 0);
            hProv = 0;
            CryptAcquireContextW(&hProv, cont.c_str(), MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET);
            hProv = 0;
        }
    }
    LocalFree(rsaBuf);
    if (!ok) {
        CertFreeCertificateContext(cert);
        return false;
    }
    out_cert = cert;
    out_prov = hProv;
    out_key = hKey;
    out_container = cont;
    return true;
}

static bool looks_like_der(const std::string& s) {
    return s.size() > 8 && static_cast<unsigned char>(s[0]) == 0x30;
}

static std::string der_to_pem(const std::string& der, const char* type) {
    DWORD n = 0;
    if (!CryptBinaryToStringA(reinterpret_cast<const BYTE*>(der.data()), static_cast<DWORD>(der.size()),
                              CRYPT_STRING_BASE64, nullptr, &n) || n == 0) {
        return {};
    }
    std::string b64(n, '\0');
    if (!CryptBinaryToStringA(reinterpret_cast<const BYTE*>(der.data()), static_cast<DWORD>(der.size()),
                              CRYPT_STRING_BASE64, b64.data(), &n)) {
        return {};
    }
    b64.resize(n);
    while (!b64.empty() && (b64.back() == '\0' || b64.back() == '\r')) b64.pop_back();
    std::string pem = std::string("-----BEGIN ") + type + "-----\n" + b64;
    if (pem.empty() || pem.back() != '\n') pem += '\n';
    pem += std::string("-----END ") + type + "-----\n";
    return pem;
}

bool SocketStream::enable_ssl(const std::string& host_cert_pem, const std::string& host_key_pem) {
    if (!is_open()) return false;
    auto st = std::make_unique<SslState>();
    std::string certPem = host_cert_pem;
    std::string keyPem = host_key_pem;
    if (certPem.find("-----BEGIN") == std::string::npos && looks_like_der(certPem)) {
        std::string conv = der_to_pem(certPem, "CERTIFICATE");
        if (!conv.empty()) certPem = std::move(conv);
    }
    if (keyPem.find("-----BEGIN") == std::string::npos && looks_like_der(keyPem)) {
        std::string conv = der_to_pem(keyPem, "PRIVATE KEY");
        if (!conv.empty()) keyPem = std::move(conv);
    }
    bool loaded = load_pem_cert_and_key(certPem, keyPem, st->client_cert, st->h_prov, st->h_key, st->container_name);
    if (!loaded) {
        logf("[SSL] load_pem_cert_and_key failed! err=%lu", GetLastError());
    }

    SCHANNEL_CRED scred{};
    scred.dwVersion = SCHANNEL_CRED_VERSION;
    scred.dwFlags = SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS | SCH_CRED_IGNORE_NO_REVOCATION_CHECK;
    if (st->client_cert) {
        scred.cCreds = 1;
        scred.paCred = &st->client_cert;
    }

    SECURITY_STATUS ss = AcquireCredentialsHandleW(
        nullptr, const_cast<LPWSTR>(UNISP_NAME_W), SECPKG_CRED_OUTBOUND,
        nullptr, &scred, nullptr, nullptr, &st->cred, nullptr);
    if (ss != SEC_E_OK) {
        logf("[SSL] AcquireCredentialsHandleW failed: 0x%08lX (cert=%p)", ss, st->client_cert);
        return false;
    }
    st->has_cred = true;

    DWORD flags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY |
                  ISC_REQ_EXTENDED_ERROR | ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM |
                  ISC_REQ_MANUAL_CRED_VALIDATION | ISC_REQ_USE_SUPPLIED_CREDS;

    SecBuffer outBuf{0, SECBUFFER_TOKEN, nullptr};
    SecBufferDesc outDesc{SECBUFFER_VERSION, 1, &outBuf};
    DWORD outFlags = 0;

    ss = InitializeSecurityContextW(
        &st->cred, nullptr, nullptr, flags, 0, SECURITY_NATIVE_DREP,
        nullptr, 0, &st->ctx, &outDesc, &outFlags, nullptr);
    if (ss != SEC_I_CONTINUE_NEEDED && ss != SEC_E_OK) return false;
    st->has_ctx = true;

    if (outBuf.cbBuffer > 0 && outBuf.pvBuffer) {
        bool sent = raw_send_all(static_cast<SOCKET>(sock_), outBuf.pvBuffer, outBuf.cbBuffer);
        FreeContextBuffer(outBuf.pvBuffer);
        if (!sent) return false;
    }

    std::vector<uint8_t> inRaw;
    while (ss == SEC_I_CONTINUE_NEEDED || ss == SEC_E_INCOMPLETE_MESSAGE || ss == SEC_I_INCOMPLETE_CREDENTIALS) {
        if (ss != SEC_I_INCOMPLETE_CREDENTIALS && (inRaw.empty() || ss == SEC_E_INCOMPLETE_MESSAGE)) {
            uint8_t tmp[8192];
            int n = recv(static_cast<SOCKET>(sock_), reinterpret_cast<char*>(tmp), sizeof(tmp), 0);
            if (n <= 0) return false;
            inRaw.insert(inRaw.end(), tmp, tmp + n);
        }

        SecBuffer inBufs[2]{
            {static_cast<ULONG>(inRaw.size()), SECBUFFER_TOKEN, inRaw.data()},
            {0, SECBUFFER_EMPTY, nullptr}
        };
        SecBufferDesc inDesc{SECBUFFER_VERSION, 2, inBufs};
        SecBuffer outB{0, SECBUFFER_TOKEN, nullptr};
        SecBufferDesc outD{SECBUFFER_VERSION, 1, &outB};

        ss = InitializeSecurityContextW(
            &st->cred, &st->ctx, nullptr, flags, 0, SECURITY_NATIVE_DREP,
            &inDesc, 0, nullptr, &outD, &outFlags, nullptr);

        if (outB.cbBuffer > 0 && outB.pvBuffer) {
            bool sent = raw_send_all(static_cast<SOCKET>(sock_), outB.pvBuffer, outB.cbBuffer);
            FreeContextBuffer(outB.pvBuffer);
            if (!sent) return false;
        }

        if (ss == SEC_E_OK || ss == SEC_I_CONTINUE_NEEDED || ss == SEC_I_INCOMPLETE_CREDENTIALS) {
            if (inBufs[1].BufferType == SECBUFFER_EXTRA && inBufs[1].cbBuffer > 0) {
                size_t keep = inBufs[1].cbBuffer;
                std::memmove(inRaw.data(), inRaw.data() + inRaw.size() - keep, keep);
                inRaw.resize(keep);
            } else {
                inRaw.clear();
            }
        } else if (ss != SEC_E_INCOMPLETE_MESSAGE) {
            logf("[SSL] InitializeSecurityContextW failed: 0x%08lX", ss);
            return false;
        }
    }

    if (QueryContextAttributesW(&st->ctx, SECPKG_ATTR_STREAM_SIZES, &st->sizes) != SEC_E_OK) {
        return false;
    }
    st->enc_buf = std::move(inRaw);
    ssl_ = std::move(st);
    return true;
}

bool SocketStream::send_all(const void* data, size_t len) {
    if (!is_open()) return false;
    if (!ssl_) return raw_send_all(static_cast<SOCKET>(sock_), data, len);

    const uint8_t* p = reinterpret_cast<const uint8_t*>(data);
    size_t off = 0;
    while (off < len) {
        size_t chunk = (len - off > ssl_->sizes.cbMaximumMessage) ? ssl_->sizes.cbMaximumMessage : (len - off);
        std::vector<uint8_t> pkt(ssl_->sizes.cbHeader + chunk + ssl_->sizes.cbTrailer);
        std::memcpy(pkt.data() + ssl_->sizes.cbHeader, p + off, chunk);

        SecBuffer bufs[4]{
            {ssl_->sizes.cbHeader, SECBUFFER_STREAM_HEADER, pkt.data()},
            {static_cast<ULONG>(chunk), SECBUFFER_DATA, pkt.data() + ssl_->sizes.cbHeader},
            {ssl_->sizes.cbTrailer, SECBUFFER_STREAM_TRAILER, pkt.data() + ssl_->sizes.cbHeader + chunk},
            {0, SECBUFFER_EMPTY, nullptr}
        };
        SecBufferDesc desc{SECBUFFER_VERSION, 4, bufs};
        if (EncryptMessage(&ssl_->ctx, 0, &desc, 0) != SEC_E_OK) return false;
        size_t total = bufs[0].cbBuffer + bufs[1].cbBuffer + bufs[2].cbBuffer;
        if (!raw_send_all(static_cast<SOCKET>(sock_), pkt.data(), total)) return false;
        off += chunk;
    }
    return true;
}

bool SocketStream::recv_some(void* data, size_t max_len, size_t& out_len) {
    out_len = 0;
    if (!is_open()) return false;
    if (!ssl_) {
        int n = recv(static_cast<SOCKET>(sock_), reinterpret_cast<char*>(data), static_cast<int>(max_len), 0);
        if (n <= 0) return false;
        out_len = static_cast<size_t>(n);
        return true;
    }

    while (ssl_->dec_buf.empty()) {
        if (ssl_->enc_buf.empty()) {
            uint8_t tmp[16384];
            int n = recv(static_cast<SOCKET>(sock_), reinterpret_cast<char*>(tmp), sizeof(tmp), 0);
            if (n <= 0) return false;
            ssl_->enc_buf.insert(ssl_->enc_buf.end(), tmp, tmp + n);
        }
        SecBuffer bufs[4]{
            {static_cast<ULONG>(ssl_->enc_buf.size()), SECBUFFER_DATA, ssl_->enc_buf.data()},
            {0, SECBUFFER_EMPTY, nullptr},
            {0, SECBUFFER_EMPTY, nullptr},
            {0, SECBUFFER_EMPTY, nullptr}
        };
        SecBufferDesc desc{SECBUFFER_VERSION, 4, bufs};
        SECURITY_STATUS ss = DecryptMessage(&ssl_->ctx, &desc, 0, nullptr);
        if (ss == SEC_E_INCOMPLETE_MESSAGE) {
            uint8_t tmp[16384];
            int n = recv(static_cast<SOCKET>(sock_), reinterpret_cast<char*>(tmp), sizeof(tmp), 0);
            if (n <= 0) return false;
            ssl_->enc_buf.insert(ssl_->enc_buf.end(), tmp, tmp + n);
            continue;
        }
        if (ss != SEC_E_OK && ss != SEC_I_CONTEXT_EXPIRED) return false;

        std::vector<uint8_t> extra;
        for (int i = 0; i < 4; ++i) {
            if (bufs[i].BufferType == SECBUFFER_DATA && bufs[i].cbBuffer > 0) {
                const uint8_t* ptr = reinterpret_cast<const uint8_t*>(bufs[i].pvBuffer);
                ssl_->dec_buf.insert(ssl_->dec_buf.end(), ptr, ptr + bufs[i].cbBuffer);
            } else if (bufs[i].BufferType == SECBUFFER_EXTRA && bufs[i].cbBuffer > 0) {
                const uint8_t* ptr = reinterpret_cast<const uint8_t*>(bufs[i].pvBuffer);
                extra.assign(ptr, ptr + bufs[i].cbBuffer);
            }
        }
        ssl_->enc_buf = std::move(extra);
        if (ss == SEC_I_CONTEXT_EXPIRED && ssl_->dec_buf.empty()) return false;
    }

    size_t take = (ssl_->dec_buf.size() > max_len) ? max_len : ssl_->dec_buf.size();
    std::memcpy(data, ssl_->dec_buf.data(), take);
    ssl_->dec_buf.erase(ssl_->dec_buf.begin(), ssl_->dec_buf.begin() + take);
    out_len = take;
    return true;
}

bool SocketStream::recv_all(void* data, size_t len) {
    uint8_t* p = reinterpret_cast<uint8_t*>(data);
    size_t got = 0;
    while (got < len) {
        size_t chunk = 0;
        if (!recv_some(p + got, len - got, chunk) || chunk == 0) return false;
        got += chunk;
    }
    return true;
}

bool SocketStream::send_plist(const PlistNode& node) {
    std::string xml = plist_to_xml(node);
    uint32_t len = static_cast<uint32_t>(xml.size());
    uint8_t hdr[4] = {
        static_cast<uint8_t>((len >> 24) & 0xFF),
        static_cast<uint8_t>((len >> 16) & 0xFF),
        static_cast<uint8_t>((len >> 8) & 0xFF),
        static_cast<uint8_t>(len & 0xFF)
    };
    return send_all(hdr, 4) && send_all(xml.data(), xml.size());
}

bool SocketStream::recv_plist(PlistNode& out) {
    uint8_t hdr[4]{};
    if (!recv_all(hdr, 4)) {
        logf("[plist] recv_all(hdr) failed");
        return false;
    }
    uint32_t len = read_u32_be(hdr);
    if (len == 0 || len > 16 * 1024 * 1024) {
        logf("[plist] invalid len=%u", len);
        return false;
    }
    std::vector<uint8_t> buf(len);
    if (!recv_all(buf.data(), len)) {
        logf("[plist] recv_all(body %u) failed", len);
        return false;
    }
    if (!plist_from_memory(buf.data(), buf.size(), out)) {
        logf("[plist] plist_from_memory failed len=%u magic=%02X%02X%02X%02X",
             len, len>0?buf[0]:0, len>1?buf[1]:0, len>2?buf[2]:0, len>3?buf[3]:0);
        return false;
    }
    return true;
}

static bool usbmux_request(SocketStream& s, const PlistNode& req, PlistNode& resp) {
    std::string xml = plist_to_xml(req);
    uint32_t total_len = static_cast<uint32_t>(16 + xml.size());
    uint8_t hdr[16]{};
    auto put32 = [](uint8_t* dst, uint32_t v) {
        dst[0] = static_cast<uint8_t>(v & 0xFF);
        dst[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
        dst[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
        dst[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
    };
    put32(hdr + 0, total_len);
    put32(hdr + 4, 1);
    put32(hdr + 8, 8);
    put32(hdr + 12, 1);
    if (!s.send_all(hdr, 16) || !s.send_all(xml.data(), xml.size())) return false;

    uint8_t rhdr[16]{};
    if (!s.recv_all(rhdr, 16)) return false;
    uint32_t rlen = read_u32_le(rhdr);
    if (rlen < 16 || rlen > 4 * 1024 * 1024) return false;
    std::vector<uint8_t> rbuf(rlen - 16);
    if (!rbuf.empty() && !s.recv_all(rbuf.data(), rbuf.size())) return false;
    return plist_from_memory(rbuf.data(), rbuf.size(), resp);
}

bool SocketStream::connect_device_port(uint32_t device_id, uint16_t port_host_order) {
    if (!connect_usbmux()) return false;
    PlistNode req = PlistNode::make_dict();
    req.set("MessageType", PlistNode::make_string("Connect"));
    req.set("ClientVersionString", PlistNode::make_string("ThaiHiddenPro"));
    req.set("ProgName", PlistNode::make_string("ThaiHiddenPro"));
    req.set("DeviceID", PlistNode::make_int(device_id));
    req.set("PortNumber", PlistNode::make_int(htons(port_host_order)));

    PlistNode resp;
    if (!usbmux_request(*this, req, resp)) {
        close();
        return false;
    }
    const PlistNode* num = resp.get("Number");
    if (!num || num->as_int(-1) != 0) {
        close();
        return false;
    }
    return true;
}

std::vector<UsbmuxDevice> Device::list_devices() {
    std::vector<UsbmuxDevice> out;
    SocketStream s;
    if (!s.connect_usbmux()) return out;

    PlistNode req = PlistNode::make_dict();
    req.set("MessageType", PlistNode::make_string("ListDevices"));
    req.set("ClientVersionString", PlistNode::make_string("ThaiHiddenPro"));
    req.set("ProgName", PlistNode::make_string("ThaiHiddenPro"));

    PlistNode resp;
    if (!usbmux_request(s, req, resp)) return out;
    const PlistNode* list = resp.get("DeviceList");
    if (!list || !list->is_array()) return out;

    for (const auto& item : list->arr_val) {
        const PlistNode* props = item.get("Properties");
        if (!props) continue;
        UsbmuxDevice d;
        if (auto* p = props->get("DeviceID")) d.device_id = static_cast<uint32_t>(p->as_int());
        if (auto* p = props->get("ProductID")) d.product_id = static_cast<uint16_t>(p->as_int());
        if (auto* p = props->get("SerialNumber")) d.udid = p->as_string();
        if (auto* p = props->get("ConnectionType")) d.connection_type = p->as_string();
        if (!d.udid.empty()) out.push_back(std::move(d));
    }
    return out;
}

bool Device::read_pair_record(const std::string& udid, PairRecord& out) {
    out = PairRecord{};
    SocketStream s;
    if (!s.connect_usbmux()) return false;

    PlistNode req = PlistNode::make_dict();
    req.set("MessageType", PlistNode::make_string("ReadPairRecord"));
    req.set("ClientVersionString", PlistNode::make_string("ThaiHiddenPro"));
    req.set("ProgName", PlistNode::make_string("ThaiHiddenPro"));
    req.set("PairRecordID", PlistNode::make_string(udid));

    PlistNode resp;
    if (!usbmux_request(s, req, resp)) return false;
    auto* dataNode = resp.get("PairRecordData");
    if (!dataNode || dataNode->data_val.empty()) return false;

    PlistNode pr;
    if (!plist_from_memory(dataNode->data_val.data(), dataNode->data_val.size(), pr)) return false;
    if (auto* p = pr.get("HostID")) out.host_id = p->as_string();
    if (auto* p = pr.get("SystemBUID")) out.system_buid = p->as_string();
    auto takePem = [](const PlistNode* p) -> std::string {
        if (!p) return {};
        if (!p->data_val.empty()) return std::string(p->data_val.begin(), p->data_val.end());
        return p->as_string();
    };
    out.host_cert_pem = takePem(pr.get("HostCertificate"));
    out.host_key_pem = takePem(pr.get("HostPrivateKey"));
    if (auto* p = pr.get("EscrowBag")) {
        out.escrow_bag = p->data_val;
    }
    out.valid = !out.host_id.empty();
    return out.valid;
}

bool Device::open(const std::string& target_udid) {
    close();
    auto devs = list_devices();
    if (devs.empty()) return false;

    const UsbmuxDevice* chosen = nullptr;
    const UsbmuxDevice* wifiFallback = nullptr;
    for (const auto& d : devs) {
        if (!target_udid.empty() && d.udid != target_udid) continue;
        std::string ct = d.connection_type;
        for (char& c : ct) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const bool isUsb = ct.empty() || ct == "usb";
        if (isUsb) {
            chosen = &d;
            break;
        }
        if (!wifiFallback) wifiFallback = &d;
    }
    if (!chosen) chosen = wifiFallback;
    if (!chosen) return false;
    device_id = chosen->device_id;
    udid = chosen->udid;
    read_pair_record(udid, pair_record);

    PlistNode v;
    if (get_lockdown_value("", "SerialNumber", v)) serial_number = v.as_string();
    if (get_lockdown_value("", "DeviceName", v)) device_name = v.as_string();
    if (get_lockdown_value("", "ProductType", v)) product_type = v.as_string();
    if (get_lockdown_value("", "ProductVersion", v)) product_version = v.as_string();
    if (get_lockdown_value("", "BuildVersion", v)) build_version = v.as_string();
    if (get_lockdown_value("", "InternationalMobileEquipmentIdentity", v)) imei = v.as_string();
    if (get_lockdown_value("", "ActivationState", v)) activation_state = v.as_string();
    if (get_lockdown_value("", "PasswordProtected", v)) passcode_enabled = v.as_bool();
    if (get_lockdown_value("com.apple.fmip", "IsAssociated", v)) fmip_associated = v.as_bool();
    if (get_lockdown_value("com.apple.mobile.backup", "WillEncrypt", v)) backup_encrypted = v.as_bool();
    return true;
}

void Device::close() {
    device_id = 0;
    udid.clear();
    serial_number.clear();
    device_name.clear();
    product_type.clear();
    product_version.clear();
    build_version.clear();
    imei.clear();
    activation_state.clear();
    passcode_enabled = false;
    fmip_associated = false;
    backup_encrypted = false;
    pair_record = PairRecord{};
}

std::string Device::describe() const {
    return vformat("%s (%s, iOS %s) SN=%s UDID=%s",
                   device_name.empty() ? "iDevice" : device_name.c_str(),
                   product_type.empty() ? "?" : product_type.c_str(),
                   product_version.empty() ? "?" : product_version.c_str(),
                   serial_number.empty() ? "?" : serial_number.c_str(),
                   udid.empty() ? "?" : udid.c_str());
}

bool Device::start_lockdown_session(SocketStream& s, std::string& out_session_id) {
    if (!pair_record.valid) read_pair_record(udid, pair_record);

    for (int attempt = 0; attempt < 3; ++attempt) {
        s.close();
        if (!s.connect_device_port(device_id, 62078)) {
            Sleep(200 * (attempt + 1));
            continue;
        }
        if (!pair_record.valid) return true; // unpaired fallback for GetValue

        PlistNode req = PlistNode::make_dict();
        req.set("Label", PlistNode::make_string("ThaiHiddenPro"));
        req.set("Request", PlistNode::make_string("StartSession"));
        req.set("HostID", PlistNode::make_string(pair_record.host_id));
        if (!pair_record.system_buid.empty()) {
            req.set("SystemBUID", PlistNode::make_string(pair_record.system_buid));
        }
        PlistNode resp;
        if (!s.send_plist(req) || !s.recv_plist(resp)) {
            Sleep(250 * (attempt + 1));
            continue;
        }
        if (auto* err = resp.get("Error")) {
            const std::string e = err->as_string();
            if (e.find("Password") != std::string::npos || e.find("Protected") != std::string::npos) {
                return false;
            }
            Sleep(250 * (attempt + 1));
            continue;
        }
        if (auto* sid = resp.get("SessionID")) out_session_id = sid->as_string();
        if (auto* ssl = resp.get("EnableSessionSSL"); ssl && ssl->as_bool()) {
            if (s.enable_ssl(pair_record.host_cert_pem, pair_record.host_key_pem)) return true;
            Sleep(250 * (attempt + 1));
            continue;
        }
        return true;
    }
    return false;
}

bool Device::get_lockdown_value(const std::string& domain, const std::string& key, PlistNode& out) {
    SocketStream s;
    std::string sid;
    if (!start_lockdown_session(s, sid)) {
        if (!s.connect_device_port(device_id, 62078)) return false;
    }

    PlistNode req = PlistNode::make_dict();
    req.set("Label", PlistNode::make_string("ThaiHiddenPro"));
    req.set("Request", PlistNode::make_string("GetValue"));
    if (!domain.empty()) req.set("Domain", PlistNode::make_string(domain));
    if (!key.empty()) req.set("Key", PlistNode::make_string(key));

    PlistNode resp;
    if (!s.send_plist(req) || !s.recv_plist(resp)) return false;
    if (auto* val = resp.get("Value")) {
        out = *val;
        return true;
    }
    return false;
}

bool Device::start_service(const std::string& service_name, uint16_t& out_port, bool& out_ssl) {
    out_port = 0;
    out_ssl = false;
    SocketStream s;
    std::string sid;
    if (!start_lockdown_session(s, sid)) return false;

    PlistNode req = PlistNode::make_dict();
    req.set("Label", PlistNode::make_string("ThaiHiddenPro"));
    req.set("Request", PlistNode::make_string("StartService"));
    req.set("Service", PlistNode::make_string(service_name));
    if (service_name == "com.apple.mobilebackup2" && !pair_record.escrow_bag.empty()) {
        req.set("EscrowBag", PlistNode::make_data(pair_record.escrow_bag));
    }

    PlistNode resp;
    if (!s.send_plist(req) || !s.recv_plist(resp)) return false;
    if (auto* p = resp.get("Port")) out_port = static_cast<uint16_t>(p->as_int());
    if (auto* ssl = resp.get("EnableServiceSSL")) out_ssl = ssl->as_bool();
    return out_port != 0;
}

bool Device::connect_service(const std::string& service_name, SocketStream& out_stream) {
    uint16_t port = 0;
    bool ssl = false;
    if (!start_service(service_name, port, ssl)) return false;
    if (!out_stream.connect_device_port(device_id, port)) return false;
    if (ssl) {
        return out_stream.enable_ssl(pair_record.host_cert_pem, pair_record.host_key_pem);
    }
    return true;
}

bool get_cloud_config(Device& dev, PlistNode& out) {
    SocketStream s;
    if (!dev.connect_service("com.apple.mobile.MCInstall", s)) {
        log("[!] could not start service com.apple.mobile.MCInstall");
        return false;
    }
    PlistNode req = PlistNode::make_dict();
    req.set("RequestType", PlistNode::make_string("GetCloudConfiguration"));
    PlistNode resp;
    if (!s.send_plist(req) || !s.recv_plist(resp)) return false;
    if (auto* cc = resp.get("CloudConfiguration")) {
        out = *cc;
        return true;
    }
    return false;
}

bool set_cloud_config(Device& dev, const PlistNode& cfg) {
    SocketStream s;
    if (!dev.connect_service("com.apple.mobile.MCInstall", s)) return false;
    PlistNode req = PlistNode::make_dict();
    req.set("RequestType", PlistNode::make_string("SetCloudConfiguration"));
    req.set("CloudConfiguration", cfg);
    PlistNode resp;
    if (!s.send_plist(req) || !s.recv_plist(resp)) return false;
    auto* st = resp.get("Status");
    return st && st->as_string() == "Acknowledged";
}

bool restart_device(Device& dev) {
    SocketStream s;
    if (!dev.connect_service("com.apple.mobile.diagnostics_relay", s)) {
        log("[!] could not start com.apple.mobile.diagnostics_relay");
        return false;
    }
    PlistNode req = PlistNode::make_dict();
    req.set("Request", PlistNode::make_string("Restart"));
    PlistNode resp;
    return s.send_plist(req) && s.recv_plist(resp);
}

bool shutdown_device(Device& dev) {
    SocketStream s;
    if (!dev.connect_service("com.apple.mobile.diagnostics_relay", s)) {
        log("[!] could not start com.apple.mobile.diagnostics_relay");
        return false;
    }
    PlistNode req = PlistNode::make_dict();
    req.set("Request", PlistNode::make_string("Shutdown"));
    PlistNode resp;
    return s.send_plist(req) && s.recv_plist(resp);
}

SupportCheckResult check_device_support(Device& dev, bool probe_backup2) {
    SupportCheckResult res;
    std::string lowerProd = dev.product_type;
    for (char& c : lowerProd) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    if (!lowerProd.empty()) {
        bool isPad = (lowerProd.find("ipad") != std::string::npos);
        if (!isPad) {
            size_t ipPos = lowerProd.find("iphone");
            if (ipPos == std::string::npos) {
                res.block_kind = SupportBlockKind::Hardware;
                res.reason = "This tool does not support " + dev.product_type + ". Requires iPhone XR / XS or newer, or iPad.";
                return res;
            }
            int family = 0;
            for (size_t i = ipPos + 6; i < lowerProd.size(); ++i) {
                char ch = lowerProd[i];
                if (ch >= '0' && ch <= '9') family = family * 10 + (ch - '0');
                else break;
            }
            if (family > 0 && family < 11) {
                res.block_kind = SupportBlockKind::Hardware;
                res.reason = "This tool does not support " + dev.product_type + ". Requires iPhone XR / XS or newer, or iPad.";
                return res;
            }
        }
    }

    int iosMajor = dev.product_version.empty() ? 0 : std::atoi(dev.product_version.c_str());
    if (iosMajor < 13 || iosMajor > 30) {
        res.block_kind = SupportBlockKind::IosVersion;
        res.reason = "This tool does not support iOS " + (dev.product_version.empty() ? std::string("unknown") : dev.product_version) + ". Requires iOS 13 - 30.";
        return res;
    }

    if (dev.activation_state == "Unactivated") {
        res.block_kind = SupportBlockKind::Activation;
        res.reason = "This device is not activated. Please activate to Home Screen first.";
        return res;
    }

    if (!dev.pair_record.valid) {
        res.need_trust = true;
        res.block_kind = SupportBlockKind::Trust;
        res.reason = "Device is not trusted. Unlock the screen and tap Trust This Computer, then click Check again.";
        return res;
    }

    if (dev.passcode_enabled) {
        res.block_kind = SupportBlockKind::Passcode;
        res.reason = "Passcode is ON. Turn off Passcode in Settings before continuing.";
        return res;
    }

    if (dev.backup_encrypted) {
        res.block_kind = SupportBlockKind::BackupEncryption;
        res.reason = "Backup encryption is ON. Turn it off in Finder / iTunes.";
        return res;
    }

    if (probe_backup2) {
        Dl dl;
        std::string err;
        if (!dl_open_service(dev, "com.apple.mobilebackup2", dl, err)) {
            res.block_kind = SupportBlockKind::UsbService;
            res.reason = "USB service unavailable. Unlock device, tap Trust, and reconnect.";
            return res;
        }
        double protoVer = 0.0;
        bool ok = dl_handshake(dl, err) && dl_hello(dl, protoVer, err);
        dl_send_disconnect(dl);
        dl_close(dl);
        if (!ok) {
            res.block_kind = SupportBlockKind::UsbService;
            res.reason = "USB handshake failed. Unlock device, tap Trust, and retry.";
            return res;
        }
    }

    res.supported = true;
    res.block_kind = SupportBlockKind::None;
    res.reason = "Device is supported (" + dev.product_type + ", iOS " + dev.product_version + ").";
    return res;
}

std::wstring support_block_alert_title(SupportBlockKind kind) {
    switch (kind) {
    case SupportBlockKind::Passcode:
        return L"Passcode ON";
    case SupportBlockKind::Trust:
        return L"Trust Required";
    case SupportBlockKind::BackupEncryption:
        return L"Backup Encryption ON";
    case SupportBlockKind::UsbService:
        return L"USB Connection Issue";
    case SupportBlockKind::Activation:
        return L"Activation Required";
    case SupportBlockKind::Hardware:
    case SupportBlockKind::IosVersion:
        return L"Device Not Supported";
    default:
        return L"Action Required";
    }
}

std::wstring support_block_status_line(SupportBlockKind kind, const std::string& reason) {
    switch (kind) {
    case SupportBlockKind::Passcode:
        return L"Passcode is ON — turn it off in Settings to continue.";
    case SupportBlockKind::Trust:
        return L"Unlock iPhone and tap Trust This Computer.";
    case SupportBlockKind::BackupEncryption:
        return L"Turn off encrypted backup in Finder / iTunes.";
    case SupportBlockKind::UsbService:
        return L"USB not ready — unlock device, Trust, and retry.";
    case SupportBlockKind::Activation:
        return L"Activate device to Home Screen first.";
    case SupportBlockKind::Hardware:
    case SupportBlockKind::IosVersion:
        return reason.empty() ? L"This device or iOS version is not supported."
                              : utf8_to_w(reason);
    default:
        return reason.empty() ? L"Complete device checks to continue." : utf8_to_w(reason);
    }
}

bool support_block_notify_dialog(SupportBlockKind kind) {
    switch (kind) {
    case SupportBlockKind::Hardware:
    case SupportBlockKind::IosVersion:
    case SupportBlockKind::Activation:
        return true;
    default:
        return false;
    }
}

bool repair_usb_driver() {
    log("[i] Repairing Apple Mobile Device Service & USB connection...");
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"cmd.exe /c net start \"Apple Mobile Device Service\"";
    if (CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 15000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    auto devs = Device::list_devices();
    logf("[i] Repair check complete: %zu USB device(s) visible via usbmuxd", devs.size());
    return !devs.empty();
}

} // namespace ng
