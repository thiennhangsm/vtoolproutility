#pragma once

#include <functional>
#include <string>
#include <vector>

struct HttpResponse {
    int statusCode = 0;
    std::wstring body;
    bool ok = false;
};

class HttpClient {
public:
    explicit HttpClient(int timeoutSeconds = 30);
    HttpResponse Get(const std::wstring& url, const std::wstring& userAgent = L"");
    HttpResponse PostForm(const std::wstring& url, const std::wstring& body, const std::wstring& userAgent = L"");
    bool DownloadToFile(const std::wstring& url, const std::wstring& destPath, const std::wstring& userAgent,
                        int* outPercent, const wchar_t* progressLabel);
    bool DownloadToMemory(const std::wstring& url, std::vector<uint8_t>& out, const std::wstring& userAgent,
                          const std::function<void(int)>& onPercent = {});

private:
    int timeoutSeconds_;
};