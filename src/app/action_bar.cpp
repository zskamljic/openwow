#include "ow/app/action_bar.hpp"

#include "ow/net/spell.hpp"

namespace ow::app {

std::size_t actionSlot(int page, int bonusOffset, std::size_t button) {
    if (page < 1 || page > kActionBarPages) {
        page = 1;
    }
    // The bonus bars fit the 144 slots up to offset 6 (pages 7..12); the DBC's BonusActionBar holds 0..4 and the
    // possess bar is 5. A larger offset (a bad row) would index past the slots: the main bar then (T-0229).
    constexpr int kBonusPages = static_cast<int>(net::kActionButtons / net::kSlotsPerBar) - kActionBarPages;
    if (page == 1 && bonusOffset > 0 && bonusOffset <= kBonusPages) {
        page = kActionBarPages + bonusOffset;
    }
    return button + static_cast<std::size_t>(page - 1) * net::kSlotsPerBar;
}

int bonusBarOffset(std::uint8_t form, const db::DbcStore<db::schema::SpellShapeshiftForm>* forms) {
    using Form = db::schema::SpellShapeshiftForm;
    if (form == 0 || forms == nullptr) {
        return 0;
    }
    const auto row = forms->find(form);
    if (!row) {
        return 0;
    }
    // orig: 0x005A7C50 - any preset spell makes it the possess bar.
    for (std::uint32_t i = 0; i < Form::kPresetSpells; ++i) {
        if (row->getUInt32(Form::kPresetSpell + 4 * i) != 0) {
            return kPossessBar;
        }
    }
    return static_cast<int>(row->getUInt32(Form::kBonusActionBar));
}

int nextActionPage(int page) { return page >= kActionBarPages ? 1 : page + 1; }

int previousActionPage(int page) { return page <= 1 ? kActionBarPages : page - 1; }

} // namespace ow::app
