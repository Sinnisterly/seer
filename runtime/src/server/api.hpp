#pragma once
// The dashboard protocol. Requests are {"id":1,"op":"targets.list","args":{}} and
// answers are {"id":1,"ok":true,"result":...} or {"id":1,"ok":false,"error":"..."}.
// Events from the game are {"event":"log","data":{...}}.
#include "loathe/json.hpp"

namespace loathe::api {

json handle(const json& request);
void start_watches();
void stop_watches();

}
