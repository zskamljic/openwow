#include "ow/ui/item_state.hpp"

namespace ow::ui {

using Kind = ItemState::Event::Kind;

void ItemState::lockItem(std::uint64_t guid, LocationLookup location) {
    if (guid == 0 || !m_lockedItems.insert(guid).second) {
        return;
    }
    m_lockedAt[guid] = location(guid);
    m_itemEvents.push_back({.kind = Kind::LockChanged, .guid = guid});
    m_itemEvents.push_back({.kind = Kind::Locked, .guid = guid});
}

void ItemState::finishUnlock(std::uint64_t guid) {
    m_lockedAt.erase(guid);
    m_itemEvents.push_back({.kind = Kind::LockChanged, .guid = guid});
    m_itemEvents.push_back({.kind = Kind::Unlocked, .guid = guid});
}

void ItemState::unlockItem(std::uint64_t guid) {
    if (guid != 0 && m_lockedItems.erase(guid) != 0) {
        finishUnlock(guid);
    }
}

void ItemState::unlockMovedItems(LocationLookup location) {
    for (auto it = m_lockedItems.begin(); it != m_lockedItems.end();) {
        const std::uint64_t guid = *it;
        const auto at = m_lockedAt.find(guid);
        if (at != m_lockedAt.end() && location(guid) != at->second) {
            it = m_lockedItems.erase(it);
            finishUnlock(guid);
        } else {
            ++it;
        }
    }
}

void ItemState::setBanker(std::uint64_t guid) {
    if (m_banker == guid) {
        return;
    }
    m_banker = guid;
    m_itemEvents.push_back({.kind = guid != 0 ? Kind::BankOpened : Kind::BankClosed, .guid = guid});
}

void ItemState::queryItemText(std::uint64_t guid, std::uint32_t entry, std::uint32_t material) {
    if (guid == 0) {
        return;
    }
    m_itemText = {};
    m_itemText.guid = guid;
    m_itemText.entry = entry;
    m_itemText.material = material;
    m_itemEvents.push_back({.kind = Kind::TextBegin, .guid = guid});
}

void ItemState::receiveItemText(std::uint64_t guid, std::string text) {
    if (guid != m_itemText.guid) {
        return;
    }
    m_itemText.text = std::move(text);
    m_itemEvents.push_back({.kind = Kind::TextReady, .guid = guid});
}

void ItemState::closeItemText() {
    if (m_itemText.guid == 0) {
        return;
    }
    m_itemText = {};
    m_itemEvents.push_back({.kind = Kind::TextClosed, .guid = 0});
}

} // namespace ow::ui
