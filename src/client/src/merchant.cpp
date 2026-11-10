// Session: the vendor and trainer packets. Layouts: ow/net/merchant.hpp; what the client does with them:
// ui::MerchantFrame, ui::TrainerFrame and docs/protocol/merchant.md.

#include "ow/client/session.hpp"
#include "ow/core/log.hpp"
#include "ow/net/opcodes.hpp"

namespace ow::client {

namespace opcode = net::opcode;

void Session::addMerchantHandlers(std::flat_map<std::uint32_t, Handler>& handlers) {
    using namespace opcode;
    for (const auto op : {SMSG_LIST_INVENTORY, SMSG_SELL_ITEM, SMSG_BUY_ITEM, SMSG_BUY_FAILED}) {
        handlers.emplace(op, &Session::onMerchantPacket);
    }
    handlers.emplace(SMSG_TRAINER_LIST, &Session::onTrainerPacket);
    handlers.emplace(SMSG_TRAINER_BUY_FAILED, &Session::onTrainerPacket);
    // What a trainer (or anything else) teaches: the known spells the spellbook is built from.
    for (const auto op : {SMSG_LEARNED_SPELL, SMSG_SUPERCEDED_SPELL, SMSG_REMOVED_SPELL}) {
        handlers.emplace(op, &Session::onSpellChange);
    }
}

// orig: 0x006E7D60, 0x006E7E00, 0x006E7840.
void Session::onSpellChange(const net::WorldPacket& p, std::uint32_t) {
    using namespace opcode;
    const auto apply = [&](const std::expected<net::SpellChange, std::string>& change, auto method) {
        if (!change) {
            parseError(p, "spell change", change.error());
            return;
        }
        (m_spells.*method)(*change);
    };
    if (p.opcode == SMSG_LEARNED_SPELL) {
        apply(net::parseLearnedSpell(p.payload), &SpellState::learnSpell);
    } else if (p.opcode == SMSG_SUPERCEDED_SPELL) {
        apply(net::parseSupercededSpell(p.payload), &SpellState::supersedeSpell);
    } else {
        apply(net::parseRemovedSpell(p.payload), &SpellState::removeSpell);
    }
}

namespace {

template <class Packet> struct Wrap {
    template <class Parsed> std::expected<Packet, std::string> operator()(Parsed parsed) const {
        if (!parsed) {
            return std::unexpected(parsed.error());
        }
        return Packet{std::move(*parsed)};
    }
};

std::expected<net::MerchantPacket, std::string> parseMerchantPacket(const net::WorldPacket& p) {
    using namespace opcode;
    constexpr Wrap<net::MerchantPacket> kWrap;
    switch (p.opcode) {
    case SMSG_LIST_INVENTORY: return kWrap(net::parseListInventory(p.payload));
    case SMSG_SELL_ITEM: return kWrap(net::parseSellItem(p.payload));
    case SMSG_BUY_ITEM: return kWrap(net::parseBuyItem(p.payload));
    default: return kWrap(net::parseBuyFailed(p.payload));
    }
}

} // namespace

// orig: 0x006DEFA0 and the handlers it calls (the player must exist); the window's state is ui::MerchantFrame's.
void Session::onMerchantPacket(const net::WorldPacket& p, std::uint32_t) {
    if (m_objects.find(playerGuid()) == nullptr) {
        return;
    }
    auto packet = parseMerchantPacket(p);
    if (!packet) {
        parseError(p, "vendor packet", packet.error());
        return;
    }
    log::debug("session: vendor packet {:#x}", p.opcode);
    m_merchant.push_back(std::move(*packet));
}

// orig: 0x006D8410 (the player must exist); the trainer's state is ui::TrainerFrame's.
void Session::onTrainerPacket(const net::WorldPacket& p, std::uint32_t) {
    if (m_objects.find(playerGuid()) == nullptr) {
        return;
    }
    constexpr Wrap<net::TrainerPacket> kWrap;
    auto packet = p.opcode == opcode::SMSG_TRAINER_LIST ? kWrap(net::parseTrainerList(p.payload))
                                                        : kWrap(net::parseTrainerBuyFailed(p.payload));
    if (!packet) {
        parseError(p, "trainer packet", packet.error());
        return;
    }
    log::debug("session: trainer packet {:#x}", p.opcode);
    m_trainer.push_back(std::move(*packet));
}

void Session::listInventory(std::uint64_t vendor) { send(opcode::CMSG_LIST_INVENTORY, net::buildNpcGuid(vendor)); }

void Session::buyItem(std::uint64_t vendor, std::uint32_t item, std::uint32_t slot, std::uint32_t count) {
    send(opcode::CMSG_BUY_ITEM, net::buildBuyItem(vendor, item, slot, count));
}

void Session::sellItem(std::uint64_t vendor, std::uint64_t item, std::uint32_t count) {
    send(opcode::CMSG_SELL_ITEM, net::buildSellItem(vendor, item, count));
}

void Session::buybackItem(std::uint64_t vendor, std::uint32_t slot) {
    send(opcode::CMSG_BUYBACK_ITEM, net::buildBuybackItem(vendor, slot));
}

void Session::repairItem(std::uint64_t vendor, std::uint64_t item, bool guildBank) {
    send(opcode::CMSG_REPAIR_ITEM, net::buildRepairItem(vendor, item, guildBank));
}

void Session::trainerList(std::uint64_t trainer) {
    m_trainerAsked = trainer;
    ++m_trainerAsks;
    send(opcode::CMSG_TRAINER_LIST, net::buildNpcGuid(trainer));
}

void Session::trainerBuySpell(std::uint64_t trainer, std::uint32_t spell) {
    send(opcode::CMSG_TRAINER_BUY_SPELL, net::buildTrainerBuySpell(trainer, spell));
}

} // namespace ow::client
