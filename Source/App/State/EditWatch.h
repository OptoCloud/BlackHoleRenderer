#pragma once

// App/State/EditWatch.h - the last seen value of one scene entity's change key, so an edit
// to it restarts the trace. Generic over the key: each entity that can be edited owns one
// (a black hole watches its SceneChangeKey, see BlackHole/BlackHoleParams.h). The key must
// be trivially copyable: it is compared bytewise, so padding must be zeroed.

#include <cstring>
#include <type_traits>

namespace bhr {

template <class Key>
struct EditWatch
{
    static_assert(std::is_trivially_copyable_v<Key>, "EditWatch compares its key bytewise");
    Key  prev{};
    bool have = false;
};

// True when `key` differs from the last one seen (and on the first call); remembers it.
template <class Key>
bool Edited(EditWatch<Key>& w, const Key& key)
{
    if (w.have && std::memcmp(&key, &w.prev, sizeof(Key)) == 0)
        return false;
    w.prev = key;
    w.have = true;
    return true;
}

} // namespace bhr
