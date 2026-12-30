// Updates from the releases on GitHub.
//   1. At the start a short-lived helper process (--check-update) looks for a newer version, downloads it to
//      <data dir>\update and compares its checksum. The background process itself never uses the network.
//   2. The window then shows "Restart to update".
//   3. A click swaps the .exe and starts it. The old version only quits once the new one is running;
//      if anything goes wrong, the old .exe is put back.
#pragma once
#include "util.h"

// Versions are packed into one number, so they can be compared: 1.7.0 = 1 << 20 | 7 << 10 | 0.
uint32_t ownVersion();
std::wstring versionText(uint32_t v);

// false for copies installed with winget, which are updated by winget.
bool updatesSupported();

// Starts the helper process.
void startUpdateCheck(const std::wstring& dataDir);

// The helper process. Posts `msg` with the version to the main window when an update is ready.
void runUpdateCheck(const std::wstring& dataDir, UINT msg);

// Swaps the .exe and starts it with `args`. true = the caller has to quit now.
bool installUpdate(const std::wstring& dataDir, const std::wstring& args);

// First thing in the new version: waits until the old one has quit and removes what is left of it.
void finishUpdate(const std::wstring& dataDir, DWORD oldProcess);
