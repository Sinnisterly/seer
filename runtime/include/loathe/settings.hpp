#pragma once
// loathe.ini next to the DLL. Missing keys use defaults; bad values are fixed and
// the file is rewritten clean (the bad copy is kept as loathe.broken.<date>.ini).
#include <string>

namespace loathe::settings {

struct Data
{
    std::string accent = "#FE0F24";   // dashboard accent color
    std::string theme = "dark";       // dark or light
    std::string repair_policy = "auto";  // auto or ask
    int port = 7777;
    bool dashboard = true;            // run the dashboard server
    int idle_minutes = 10;            // stop the server after this long with no activity
    bool console = false;             // show a console window with the log
    std::string log_level = "info";
    std::string key_dashboard = "Ctrl+F8";
    std::string key_repair = "Ctrl+F9";
};

void load();
bool save();
Data get();
void update(const Data& d);  // saves too

}
