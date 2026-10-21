#pragma once

// Which action slot a main-bar button shows: the page the player chose (1..6) and the bonus bar the
// player's form brings (a warrior's stances, a druid's cat and bear, a rogue's stealth), as the client
// works it out. The slot layout is the server's (SMSG_ACTION_BUTTONS, 144 slots): pages 1..6 are slots
// 0..71, the bonus bars 1..4 are pages 7..10 (slots 72..119), and 5 is the possess bar.

#include "ow/db/dbc_schemas.hpp"
#include "ow/db/dbc_store.hpp"

#include <cstddef>
#include <cstdint>

namespace ow::app {

inline constexpr int kActionBarPages = 6; // NUM_ACTIONBAR_PAGES (ActionButton.lua)
inline constexpr int kPossessBar = 5;     // the bonus offset of a form with preset spells

// The 0-based action slot behind main-bar button `button` (0..11) on page `page` (1..6). On page 1 a
// bonus bar replaces the main bar (BonusActionBarFrame is shown over it); on any other page the page wins.
// orig: ActionButton_CalculateAction (Interface\\FrameXML\\ActionButton.lua): id + (page - 1) * 12, with
// page = NUM_ACTIONBAR_PAGES + GetBonusBarOffset() for the bonus buttons when the page is 1.
std::size_t actionSlot(int page, int bonusOffset, std::size_t button);

// GetBonusBarOffset() for our form (UNIT_FIELD_BYTES_2 byte 3): the form's SpellShapeshiftForm.dbc
// BonusActionBar, or the possess bar for a form with preset spells; 0 without a form or a table.
// orig: 0x005A83C0 (sets 0x00C1E59C, which Script_GetBonusBarOffset 0x005A7F20 returns, and fires
// UPDATE_BONUS_ACTIONBAR). Not done: the possess/vehicle case (0x00C1E5A0 set: always 5).
int bonusBarOffset(std::uint8_t form, const db::DbcStore<db::schema::SpellShapeshiftForm>* forms);

// Shift+Down / Shift+Up (NEXTACTIONPAGE / PREVIOUSACTIONPAGE): the next page, wrapping 6 -> 1, and the
// previous one, wrapping 1 -> 6. orig: ActionBar_PageUp / ActionBar_PageDown, with every page viewable
// (VIEWABLE_ACTION_BAR_PAGES; the multi-bars that hide pages are not drawn here).
int nextActionPage(int page);
int previousActionPage(int page);

} // namespace ow::app
