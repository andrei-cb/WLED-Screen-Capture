#pragma once

#include <windows.h>

// Creates the UI, tray icon and capture pipeline and runs the event loop until the user exits.
// Kept separate from controller.h so only one translation unit includes the (large) generated UI header.
int run_application(HINSTANCE instance, bool start_hidden);
