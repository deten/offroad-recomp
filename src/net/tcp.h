#pragma once
#include <cstddef>
#include <functional>
#include <string>

#include "net/udp.h"

namespace offroad::net {

// One request over TCP to an address on the home network, and its answer. `done` is shown
// what has come so far (and whether the other side has closed) and says when that is all.
// False when it never did, when more than `most` bytes came, or when `give_up`, asked every
// 20 ms or so, said yes.
bool tcp_ask(const Address& to, const std::string& request, std::size_t most,
             const std::function<bool(const std::string& got, bool closed)>& done, const std::function<bool()>& give_up);

} // namespace offroad::net
