// The samples from docs/menu-integration.md and docs/use-in-your-menu.md, with a do-nothing UI.
#include <loathe/sdk.hpp>
#include <string>
namespace MyUi { inline void Disabled(const std::string&,const std::string&){} inline bool Button(const std::string&){return false;} inline bool Toggle(const std::string&,bool*){return false;} inline bool Slider(const std::string&,double*,double,double){return false;} }
#include <loathe/features.hpp>

static uint64_t seen = 0;
static std::vector<loathe::features::View> rows;

void draw_self_found()
{
    if (loathe::features::revision() != seen) {
        seen = loathe::features::revision();
        rows = loathe::features::snapshot();
    }
    for (auto& f : rows) {
        if (!f.available) { MyUi::Disabled(f.name, f.reason); continue; }
        if (f.is_action) { if (MyUi::Button(f.name)) loathe::features::trigger(f.id); continue; }
        bool on = f.enabled;
        if (MyUi::Toggle(f.name, &on)) loathe::features::set_enabled(f.id, on);
        if (f.has_value && MyUi::Slider(f.name, &f.value, f.min, f.max)) loathe::features::set_value(f.id, f.value);
    }
}

void open_dashboard() { loathe::dashboard::open(); }
