#pragma once

#include <string>
#include <windows.h>

namespace VToolDialog {
void Ok(HWND owner, const wchar_t* title, const wchar_t* body);
bool Confirm(HWND owner, const wchar_t* title, const wchar_t* body);
void ShowSuccessForm(HWND owner, const std::wstring& model, const std::wstring& iosVersion,
                     const std::wstring& serial, const std::wstring& heading, const std::wstring& body);
bool ShowUpdatePrompt(HWND owner, const std::wstring& currentVersion, const std::wstring& latestVersion,
                      bool hasDownloadUrl);
} // namespace VToolDialog
