#pragma once

// App/State/EditWatch.h - the last seen value of one scene entity's change key, so an edit
// to it restarts the trace. Generic over the key: each entity that can be edited owns one
// (a black hole watches its SceneChangeKey, see BlackHole/BlackHoleParams.h). The key must
// be trivially copyable: it is compared bytewise, so padding must be zeroed.

#include <type_traits>

namespace bhr {

template <class Key>
struct EditWatch
{
    static_assert(std::is_trivially_copyable_v<Key>, "EditWatch compares its key bytewise");
    Key  prev{};
    bool have = false;
};

} // namespace bhr
