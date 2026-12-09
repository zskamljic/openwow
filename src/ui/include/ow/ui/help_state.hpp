#pragma once
/// @file help_state.hpp
/// The help frame's state (T-0623; docs/re/help.md): the knowledge base's three loaders and the events the GM
/// ticket answers and the loaders give, fired once per frame.

#include "ow/ui/game_world.hpp"
#include "ow/ui/item_state.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ow::ui {

class HelpState {
public:
    struct Event {
        std::string name;
        std::vector<EventArg> args;
    };

    /// The knowledge base's loaders (orig: setup 0x00ACD538, query 0x00ACD5B0, article 0x00ACD600).
    enum class Loader : std::uint8_t { Setup, Query, Article };

    /// A BeginLoading (orig: 0x00550E10, 0x00552140, 0x00551430): a loader loading or queued ignores it, else it is
    /// queued as loading. openwow sends no HTTP request (the client's sites no longer serve the knowledge base), so
    /// the next sync() fails it, the client's outcome without the service.
    void beginLoading(Loader loader);
    /// State 2, the loaded one (KBSetup_IsLoaded and friends); never reached here.
    [[nodiscard]] bool loaded(Loader loader) const { return state(loader) == State::Loaded; }

    /// Once per frame in the world: the GM ticket answers (UI errors go to `world`'s chat lines, the rest become
    /// events), then the loaders' queue (orig: CGGameUI_UpdateTimers 0x0052AF40 -> 0x00550A80).
    [[nodiscard]] std::vector<Event> sync(GameWorld& world);

    /// Leaving the world (orig: 0x00552740): the loaders go back to idle.
    void reset() { m_loaders = {}; }

private:
    enum class State : std::uint8_t { Idle, Loading, Loaded, Failed }; // +4: 0, 1, 2, and 3..8 for the failures
    struct LoaderState {
        State state = State::Idle;
        bool queued = false; // +0x3C
    };
    [[nodiscard]] State state(Loader loader) const;
    std::array<LoaderState, 3> m_loaders{};
};

} // namespace ow::ui
