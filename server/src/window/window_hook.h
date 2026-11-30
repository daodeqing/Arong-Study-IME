#pragma once

#include <Windows.h>

inline HHOOK g_hHook = NULL;
inline HHOOK g_mouseHook = NULL;

constexpr UINT WM_APP_REQUEST_SHUTDOWN = WM_APP + 10;
constexpr UINT WM_APP_REQUEST_RESTART = WM_APP + 11;
constexpr UINT WM_APP_OPEN_KEYBOARD_PANEL = WM_APP + 12;
constexpr UINT WM_APP_DISMISS_TRAY_MENU = WM_APP + 13;

void InitServerCapsLockState();
int GetServerCapsLockState();
// Adopts a Caps Lock state observed by a TSF client, which reads it on the
// foreground thread. Corrects drift the hook cannot see.
void SyncServerCapsLockState(bool enabled);

// Requests a graceful exit with the Watchdog's restart code so the Server comes back immediately.
void RestartServerProcess();
void UninstallMouseHook();

LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam);

void CALLBACK WinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD);
