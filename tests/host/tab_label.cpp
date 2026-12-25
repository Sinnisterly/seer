// Two menu tabs may share a name. ImGui must still see two tabs.
#include "tab_label.hpp"

#include <cstdio>

int main()
{
    const auto a = loathe::overlay::tab_label("Tab", 0), b = loathe::overlay::tab_label("Tab", 1);
    // What follows "###" is the whole ImGui ID, and what precedes it is drawn.
    if (a.substr(a.find("###")) == b.substr(b.find("###")) || a.rfind("Tab###", 0) != 0) {
        std::puts("tabs with one name share an ID");
        return 1;
    }
    return 0;
}
