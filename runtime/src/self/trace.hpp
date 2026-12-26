#pragma once
// Call tracing: which functions run, how often, with what and from where. A small generated
// thunk records each entry and jumps on to the original.
#include "loathe/engine.hpp"

namespace loathe::trace {

// {mode:"watch", functions:[..<=20]} or {mode:"find", limit<=200, id | search}. Throws a plain reason.
json start(Engine& engine, const json& args);
void phase(int number);
json status();
void stop();
json crashed();                    // titles from a trace the game never came back from
void shutdown(bool process_exit);

}
