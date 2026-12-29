// Built-in pictures, used while no folder is chosen. They are drawn by code, so the .exe stays small.
#pragma once
#include "util.h"
#include <atomic>

// Draws the pictures that are missing in `dir` (3840x2160, JPEG). Takes a few seconds -> never on the UI thread.
void createStarterPictures(const std::wstring& dir, const std::atomic<bool>& stop);
