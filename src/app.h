// SPDX-FileCopyrightText: 2026 dhlife09
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#define APP_VERSION "0.5.10"
#define APP_FILE_VERSION 0,5,10,0

#ifndef RC_INVOKED
#include <windows.h>

namespace app {
inline constexpr wchar_t name[] = L"KakaoTalkAdBlocker";
inline constexpr UINT updateMessage = WM_APP + 3;
inline constexpr UINT versionMessage = WM_APP + 4;
inline constexpr unsigned versionParts[] = {APP_FILE_VERSION};
inline constexpr ULONGLONG versionNumber = (ULONGLONG{versionParts[0]} << 32) |
    (ULONGLONG{versionParts[1]} << 16) | versionParts[2];
bool replaceOlderInstance();
bool blockingEnabled();
bool setBlocking(bool enabled);
bool startupEnabled();
bool setStartup(bool enabled);
bool initializeStartup();
bool uninstall();
void finishStartupCleanup();
bool updateCheckEnabled();
bool setUpdateCheck(bool enabled);
void checkForUpdate(HWND recipient);
void openGitHub(HWND owner, bool releases);
}
#endif
