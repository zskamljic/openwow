#pragma once
/// @file item_state.hpp
/// The concrete item state behind GameWorld's Lua-visible item API (T-0535): the client's in-flight item
/// guids, the frame's item text, the current banker and the two event queues. GameWorld owns one of these
/// and forwards its item methods here; the app supplies the location lookup and the packet callbacks.
///
/// Page text is deliberately not paged here: the client's next-page test reads PageText.dbc's page-id
/// chain (0x00589D70, 0x00589E90), which SMSG_ITEM_TEXT_QUERY_RESPONSE does not carry (docs/re/ui.md
/// "Item text pages"). We keep only the text the packet answers, with no counter.

#include "ow/core/function_ref.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace ow::ui {

/// One argument of an event: a string, a number, a boolean or nil (orig: FrameScript_SignalEvent's "%s",
/// "%d"/"%u"/"%f" and "%b" formats; a null `%s` pushed no value in the client, which Lua reads as nil).
using EventArg = std::variant<std::monostate, std::string, double, bool>;

/// The nil event argument (event payloads whose client formatter pushed a null string).
inline constexpr std::monostate kEventNil{};

/// ItemTextFrame's text (0x00BFAA00) and the item it belongs to (0x00BFC948/4C). `page` is always 0 and
/// `hasNext` always false in our client: the packet has no page ids, so no page state is kept (T-0535).
struct ItemTextState {
    std::uint64_t guid = 0;
    std::uint32_t entry = 0;
    std::string text;
    std::uint8_t page = 0;
    bool hasNext = false;
    std::uint32_t material = 0;
};

class ItemState {
public:
    struct Event {
        enum class Kind : std::uint8_t {
            LockChanged,
            Locked,
            Unlocked,
            TextBegin,
            TextReady,
            TextClosed,
            BankOpened,
            BankClosed,
        };
        Kind kind = Kind::LockChanged;
        std::uint64_t guid = 0;
    };

    /// The bag and 1-based slot the itemEventArgs would name now; called only while the enclosing method runs.
    using LocationLookup = core::FunctionRef<std::vector<EventArg>(std::uint64_t)>;

    [[nodiscard]] bool itemLocked(std::uint64_t guid) const { return m_lockedItems.contains(guid); }
    [[nodiscard]] std::vector<std::uint64_t> lockedItems() const {
        return {m_lockedItems.begin(), m_lockedItems.end()};
    }
    void lockItem(std::uint64_t guid, LocationLookup location);
    void unlockItem(std::uint64_t guid);
    /// A bag update releases only the items that actually moved (Player_OnInventorySlotChanged 0x006DEDD0).
    /// Iterates the lock set directly, erasing through the iterator; the unlock events therefore come out in
    /// unordered_set hash order, not the order items were locked in.
    void unlockMovedItems(LocationLookup location);

    [[nodiscard]] std::vector<Event> takeItemEvents() { return std::exchange(m_itemEvents, {}); }
    void queueGenericEvent(std::string name) { m_genericEvents.push_back(std::move(name)); }
    [[nodiscard]] std::vector<std::string> takeGenericEvents() { return std::exchange(m_genericEvents, {}); }

    [[nodiscard]] std::uint64_t banker() const { return m_banker; }
    void setBanker(std::uint64_t guid);

    [[nodiscard]] const ItemTextState& itemText() const { return m_itemText; }
    /// ITEM_TEXT_BEGIN and the text query; the caller sends the packet with the item's guid.
    void queryItemText(std::uint64_t guid, std::uint32_t entry, std::uint32_t material);
    /// The server's answer: ITEM_TEXT_READY (0x00635A40's packet fills 0x00BFAA00).
    void receiveItemText(std::uint64_t guid, std::string text);
    /// No-ops in our client: the client advances a page only when the PageText.dbc chain has a next id,
    /// and re-reads that page's text from PageTextCache (0x0058A110, 0x0058A150, 0x00589E90).
    void nextItemTextPage() {}
    void prevItemTextPage() {}
    void closeItemText();

private:
    void finishUnlock(std::uint64_t guid);

    std::unordered_set<std::uint64_t> m_lockedItems;
    std::unordered_map<std::uint64_t, std::vector<EventArg>> m_lockedAt;
    std::vector<Event> m_itemEvents;
    std::vector<std::string> m_genericEvents;
    ItemTextState m_itemText;
    std::uint64_t m_banker = 0;
};

} // namespace ow::ui
