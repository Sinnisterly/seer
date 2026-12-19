#pragma once
// The embedded web dashboard. It starts with the game and stops on its own when the
// game closes, crashes or nothing has happened for a while (10 minutes by default).
// Call open() from your menu's "Open dashboard" button.
#include <string>

namespace loathe::dashboard {

bool start();          // safe to call when already running
void stop();
bool running();
bool open();           // starts it if needed, then opens the default browser
std::string url();     // http://127.0.0.1:7777/?t=<token>, empty when stopped
int port();
void touch();          // counts as activity for the idle timer

}
