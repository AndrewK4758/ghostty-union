#pragma once

#include "ghostty_union_net_ws/WsCrypto.h"

namespace ghostty_union::relay {

using net_ws::encodeBase64;
using net_ws::isValidWsKeyBase64;
using net_ws::sha1ForWsAccept;

} // namespace ghostty_union::relay
