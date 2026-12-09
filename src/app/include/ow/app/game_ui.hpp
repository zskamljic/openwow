#pragma once
// The game's UI as FrameXML draws it (T-0326): Interface\FrameXML\FrameXML.toc loaded and run by
// ow::ui::Interface with the in-game API (docs/re/ui.md "The in-game API"), the login events fired
// (Interface::enterWorld), then laid out and drawn over the world each frame by ow::ui::GlueRenderer, in the
// window's size, as GlueScreen does for the glue screens.
//
// Input goes the client's way (docs/re/ui.md "The world's input"): every event goes to the frames first
// (CSimpleTop, top strata down), and the world - WorldFrame, at the bottom - gets only what no frame took.
// handle() says which; the world's polled keys and buttons are filtered through uiHolds().

#include "ow/app/auras.hpp"
#include "ow/app/companions.hpp"
#include "ow/app/icons.hpp"
#include "ow/app/item_push_events.hpp"
#include "ow/app/minimap_map.hpp"
#include "ow/app/tracking.hpp"
#include "ow/app/ui_input.hpp"
#include "ow/app/ui_model.hpp"
#include "ow/core/function_ref.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/db/dbc_store.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/net/logs.hpp"
#include "ow/sound/sound_kits.hpp"
#include "ow/ui/actions.hpp"
#include "ow/ui/draw2d.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/glue_renderer.hpp"
#include "ow/ui/input.hpp"
#include "ow/ui/interface.hpp"
#include "ow/ui/inventory.hpp"
#include "ow/ui/reputation_state.hpp"
#include "ow/ui/script_vm.hpp"

#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_scancode.h>

#include <bitset>
#include <cstddef>
#include <expected>
#include <flat_map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

struct SDL_Window;
union SDL_Event; // NOLINT(readability-identifier-naming) SDL's type

namespace ow::client {
class Session;
}
namespace ow::db {
class Database;
}
namespace ow::net {
struct CharacterInfo;
}
namespace ow::vfs {
class FileSystem;
}

namespace ow::app {

class Hud;

// The world as the unit functions see it (ui::GameWorld): the session's objects and name caches, the HUD's
// target, mouseover and reactions (the HUD still does the targeting, T-0122). Both must outlive it.
class HudWorld final : public ui::GameWorld {
public:
    // `db` gives the item icons (ItemDisplayInfo); null: none.
    HudWorld(client::Session& session, Hud& hud, const db::Database* db);
    ~HudWorld() override; // takes its Spell.dbc lookup back from the session
    HudWorld(const HudWorld&) = delete;
    HudWorld& operator=(const HudWorld&) = delete;
    HudWorld(HudWorld&&) = delete;
    HudWorld& operator=(HudWorld&&) = delete;

    [[nodiscard]] const object::ObjectManager& objects() const override;
    [[nodiscard]] std::uint64_t player() const override;
    [[nodiscard]] std::uint64_t target() const override;
    // The TargetNearest*/TargetLast* Lua globals reach the same cycle and target slots as the Tab key.
    void targetNearest(int mode, bool reverse) override;
    void targetLastTarget() override;
    void targetLastEnemy() override;
    void targetLastFriend() override;
    [[nodiscard]] std::uint64_t focus() const override { return 0; } // FocusUnit is not wired yet
    [[nodiscard]] std::uint64_t mouseover() const override;
    [[nodiscard]] ui::ZoneTexts zoneTexts() const override;
    // The area the client just found under the player (orig: the id FUN_0077FA00 @ 0x0077FA00 returns to
    // FUN_0078F020 @ 0x0078F020, on the tenth-frame tick). Until one is sampled, zoneTexts() uses the
    // SMSG_INIT_WORLD_STATES area id. Null clears it back to the packet's id.
    void setAreaUnderPlayer(std::optional<std::uint32_t> area) { m_areaUnderPlayer = area; }
    [[nodiscard]] std::optional<std::pair<int, int>> gameTime() const override;
    [[nodiscard]] std::string_view name(const object::Object& unit) const override;
    [[nodiscard]] std::string_view petName() const override;
    [[nodiscard]] int reaction(const object::Object& unit, const object::Object& other) const override;
    // CGUnit_C::CanAttack from either side (0x00729740): the unit asking need not be the player.
    [[nodiscard]] bool canAttack(const object::Object& unit, const object::Object& other) const override;
    [[nodiscard]] const net::CreatureName* creature(const object::Object& unit) const override;
    [[nodiscard]] const net::GuildInfo* guild(std::uint32_t id) const override;
    [[nodiscard]] std::optional<std::uint32_t> factionGroup(std::uint32_t id) const override;
    [[nodiscard]] std::optional<std::int32_t> predictedPower(std::uint64_t unit, int type) const override;
    [[nodiscard]] bool predictedPowerEnabled() const override;
    void syncPredictedPowerCVar(const core::CVarRegistry& cvars);
    // Reputation frame (T-0466): the session's standings and Faction.dbc, rebuilt when they change.
    // Called once at the start of each world-event frame (T-0498), before any standing notice is consumed.
    void syncReputation() override;
    [[nodiscard]] int numFactions() const override;
    [[nodiscard]] std::optional<ui::FactionInfo> factionInfo(int index) const override;
    [[nodiscard]] std::optional<ui::FactionInfo> factionInfoById(std::uint32_t id) const override;
    [[nodiscard]] std::optional<ui::WatchedFactionInfo> watchedFactionInfo() const override;
    [[nodiscard]] bool factionInactive(int index) const override;
    [[nodiscard]] int selectedFaction() const override;
    [[nodiscard]] ui::ReputationRewardRows reputationRewardRows(std::span<const ui::QuestRewardReputation> rewards,
                                                                std::uint32_t mask) const override;
    void selectFaction(int index) override;
    void setWatchedFactionIndex(int index) override;
    void toggleFactionAtWar(int index) override;
    void setFactionInactive(int index, bool inactive) override;
    void collapseFactionHeader(int index) override;
    void expandFactionHeader(int index) override;
    void collapseAllFactionHeaders() override;
    void expandAllFactionHeaders() override;
    [[nodiscard]] bool takeFactionUpdate() override;
    [[nodiscard]] bool takeTrackingUpdate() override;
    [[nodiscard]] std::vector<ui::FactionStandingEventView> takeFactionStandingEvents() override;
    [[nodiscard]] std::optional<Loot> loot() const override;
    [[nodiscard]] bool autoLoot() const override;
    [[nodiscard]] const net::ItemStats* item(std::uint32_t entry) const override;
    [[nodiscard]] std::string itemIcon(std::uint32_t displayId) const override;
    [[nodiscard]] std::string_view itemRandomSuffix(std::uint32_t propertyId, std::uint32_t suffixId) const override;
    bool lootMoney() override;
    bool lootItem(std::uint8_t slot) override;
    void closeLoot() override;
    // Group loot (T-0338): the session's pending rolls, master looter list and looters.
    [[nodiscard]] std::optional<LootRollView> lootRoll(std::int32_t id) const override;
    RollAnswer rollOnLoot(std::int32_t id, std::int32_t type, bool confirmed) override;
    [[nodiscard]] std::uint64_t masterLootCandidate(std::size_t index) const override;
    std::string_view masterLootCandidateName(std::size_t index) override;
    bool giveMasterLoot(std::uint8_t slot, std::uint64_t target) override;
    [[nodiscard]] std::vector<LootRollEventView> takeLootRollEvents() override;
    [[nodiscard]] std::vector<ui::LootRollNoticeView> takeLootRollNotices() override;
    [[nodiscard]] bool takeMasterLootListUpdated() override;
    [[nodiscard]] std::optional<LootListView> lootList(std::uint64_t unit) const override;
    [[nodiscard]] std::vector<LogoutEvent> takeLogoutEvents() override;
    void requestLogout(bool quit) override;
    [[nodiscard]] std::vector<GmEvent> takeGmEvents() override;
    [[nodiscard]] std::uint32_t gmTicketId() const override;
    [[nodiscard]] std::uint32_t gmResponseId() const override;
    void requestGmTicket() override;
    void createGmTicket(std::string_view text, bool needResponse, bool needMoreHelp,
                        std::span<const net::TicketChatLine> lines) override;
    void updateGmTicketText(std::string_view text) override;
    void deleteGmTicket() override;
    void resolveGmResponse() override;
    void requestGmStatus() override;
    void reportGmLag(std::int32_t type) override;
    [[nodiscard]] std::uint32_t stuckSpell() const override;
    [[nodiscard]] std::vector<net::AchievementPacket> takeAchievementPackets() override;
    void queryInspectAchievements(std::uint64_t guid) override;
    void forceLogout() override;
    void cancelLogout() override;
    void forceQuit() override { m_quit = true; }
    [[nodiscard]] bool quitAsked() const override { return m_quit; }
    void inviteToGroup(std::string_view name, std::uint32_t flags) override;
    void acceptGroup(std::uint32_t flags) override;
    [[nodiscard]] std::span<const net::PartyMember> partyMembers() const override;
    [[nodiscard]] bool isGroupMember(std::uint64_t guid) const override;
    [[nodiscard]] bool partyIsRaid() const override;
    [[nodiscard]] std::uint64_t partyLeader() const override;
    [[nodiscard]] std::uint8_t partyLootMethod() const override;
    [[nodiscard]] std::uint64_t partyLootMaster() const override;
    [[nodiscard]] std::uint8_t partyLootThreshold() const override;
    [[nodiscard]] std::vector<net::GroupEvent> takeGroupEvents() override;
    [[nodiscard]] std::vector<std::uint64_t> takeGroupTargetClears() override;
    [[nodiscard]] std::vector<ui::EventArg> itemLocation(std::uint64_t guid) const override;
    // Gossip (T-0334): the session's packets, npccache and sends; the "npc" unit; the reach check of 0x0051FDE0.
    [[nodiscard]] std::vector<std::optional<net::GossipMessage>> takeGossip() override;
    [[nodiscard]] NpcTextLookup npcText(std::uint32_t id, std::uint64_t npc) override;
    void selectGossipOption(std::uint64_t npc, std::uint32_t menuId, std::uint32_t optionId,
                            const std::optional<std::string>& code) override;
    void questGiverQueryQuest(std::uint64_t npc, std::uint32_t quest) override;
    void questGiverCompleteQuest(std::uint64_t npc, std::uint32_t quest) override;
    void questGiverStatusMultipleQuery() override;
    [[nodiscard]] std::uint64_t npcUnit() const override { return m_npcUnit; }
    void setNpcUnit(std::uint64_t guid) override { m_npcUnit = guid; }
    [[nodiscard]] bool npcInteractionHolds(std::uint64_t npc) const override;
    // Quests (T-0335): the session's packets, questcache and sends; the "questnpc" unit; game errors made here.
    [[nodiscard]] std::vector<net::QuestGiverPacket> takeQuestGiver() override;
    [[nodiscard]] std::vector<net::QuestUpdate> takeQuestUpdates() override;
    [[nodiscard]] QuestLookup quest(std::uint32_t id) override;
    void questGiverAcceptQuest(std::uint64_t guid, std::uint32_t quest, std::uint32_t autoAccept) override;
    void questGiverRequestReward(std::uint64_t npc, std::uint32_t quest) override;
    void questGiverChooseReward(std::uint64_t npc, std::uint32_t quest, std::uint32_t choice) override;
    void questLogRemoveQuest(std::uint8_t slot) override;
    void questGiverHello(std::uint64_t npc) override;
    void gossipHello(std::uint64_t npc) override;
    [[nodiscard]] std::vector<net::MerchantPacket> takeMerchant() override;
    void listInventory(std::uint64_t vendor) override;
    void buyItem(std::uint64_t vendor, std::uint32_t item, std::uint32_t slot, std::uint32_t count) override;
    void sellItem(std::uint64_t vendor, std::uint64_t item, std::uint32_t count) override;
    void buybackItem(std::uint64_t vendor, std::uint32_t slot) override;
    void repairItem(std::uint64_t vendor, std::uint64_t item, bool guildBank) override;
    [[nodiscard]] std::vector<net::TrainerPacket> takeTrainer() override;
    void trainerList(std::uint64_t trainer) override;
    [[nodiscard]] std::uint64_t trainerAsked() const override;
    [[nodiscard]] std::uint32_t trainerAsks() const override;
    void trainerBuySpell(std::uint64_t trainer, std::uint32_t spell) override;
    [[nodiscard]] bool knowsSpell(std::uint32_t spell, bool orHigherRank) const override;
    [[nodiscard]] std::uint32_t spellSkillLine(std::uint32_t spell) const override;
    [[nodiscard]] std::string tradeLink(std::uint32_t spell) const override;
    [[nodiscard]] std::uint32_t itemCount(std::uint32_t entry) const override;
    [[nodiscard]] std::string_view creatureName(std::uint32_t entry) const override;
    [[nodiscard]] std::string_view gameObjectName(std::uint32_t entry) const override;
    void postChatLine(const ui::ChatLineView& line) override { m_postedLines.push_back(line); }
    [[nodiscard]] std::vector<ui::ItemPushEffects> takeItemPushEffects() override;
    /// Whether a resolved stacked self push needs the captured second BAG_UPDATE round (T-0519).
    [[nodiscard]] bool takeItemPushBagRefresh() override;
    bool triggerTutorial(std::uint8_t index, bool showTutorials) override;
    void confirmTutorial(std::uint8_t index) override;
    [[nodiscard]] bool tutorialSet(std::uint8_t index) const override;
    [[nodiscard]] std::int64_t unixTime() const override;
    [[nodiscard]] std::uint64_t questNpcUnit() const override { return m_questNpcUnit; }
    void setQuestNpcUnit(std::uint64_t guid) override { m_questNpcUnit = guid; }
    void swapInvItem(std::uint8_t dstSlot, std::uint8_t srcSlot) override;
    void swapItem(std::uint8_t dstBag, std::uint8_t dstSlot, std::uint8_t srcBag, std::uint8_t srcSlot) override;
    void autoEquipItem(std::uint8_t bag, std::uint8_t slot) override;
    void autoStoreBagItem(std::uint8_t srcBag, std::uint8_t srcSlot, std::uint8_t dstBag) override;
    void setAmmo(std::uint32_t entry) override;
    void unlearnSkill(std::uint32_t skill) override;
    void buySkillStep(std::uint32_t skill) override;
    void buySkillRanks(std::span<const std::pair<std::uint32_t, std::uint32_t>> ups) override;
    void useItem(std::uint64_t item, std::uint8_t bag, std::uint8_t slot) override;
    [[nodiscard]] ui::SpellCooldown itemCooldown(std::uint32_t entry) const override;
    [[nodiscard]] std::uint32_t enchantTimeLeft(std::uint64_t item, std::uint32_t slot) const override;
    [[nodiscard]] std::uint32_t cooldownChanges() const override;
    [[nodiscard]] std::uint32_t proficiency(std::uint8_t itemClass) const override;
    [[nodiscard]] const net::ItemStats* cachedItem(std::uint32_t entry) const override;
    [[nodiscard]] std::string_view itemClassName(std::uint32_t itemClass) const override;
    [[nodiscard]] std::string_view itemSubClassName(std::uint32_t itemClass, std::uint32_t subClass) const override;
    // Spells and action bars (T-0328): the HUD's SpellBar (its checks, cooldowns and spellbook) and the session.
    [[nodiscard]] double seconds(std::uint32_t clockMs) const override;
    [[nodiscard]] double combatLogTime(std::uint32_t clockMs) const override;
    [[nodiscard]] std::optional<ui::SpellView> spell(std::uint32_t id) const override;
    [[nodiscard]] const ui::SpellBook* spellBook() const override;
    [[nodiscard]] ui::ShapeshiftFormState shapeshiftFormState(std::size_t index) const override;
    [[nodiscard]] std::uint32_t action(std::size_t slot) const override;
    [[nodiscard]] ui::ActionState actionState(std::size_t slot) const override;
    [[nodiscard]] ui::SpellCooldown spellCooldown(std::uint32_t spellId) const override;
    [[nodiscard]] ui::SpellCooldown petActionCooldown(std::size_t index) const override;
    [[nodiscard]] std::optional<ui::PetActionView> petAction(std::size_t index) const override;
    [[nodiscard]] std::uint32_t petActionWord(std::size_t index) const override;
    [[nodiscard]] bool petActionsUsable() const override;
    [[nodiscard]] bool petActionSlotUsable(std::size_t index) const override;
    [[nodiscard]] bool petHasActionBar() const override;
    [[nodiscard]] int actionPage() const override;
    [[nodiscard]] int bonusBarOffset() const override;
    [[nodiscard]] std::uint32_t movementFlags() const override;
    [[nodiscard]] std::uint32_t autoRepeatSpell() const override;
    [[nodiscard]] std::uint32_t autoRangedPending() const override;
    [[nodiscard]] std::optional<ui::MacroView> macro(std::uint32_t id) const override;
    void setActionPage(int page) override;
    [[nodiscard]] std::span<const net::EquipmentSetRecord> equipmentSets() const override;
    [[nodiscard]] bool equipmentSetsReceived() const override;
    [[nodiscard]] bool equipmentSetUsePending() const override;
    void setEquipmentManager(bool on) override { m_equipmentManager = on; }
    // Minimap tracking (T-0531) is implemented out of line.
    ui::EquipmentSetSave saveEquipmentSet(std::string_view name, std::string_view icon,
                                          const std::array<std::uint64_t, net::kEquipmentSetSlots>& items) override;
    std::optional<ui::EquipmentSetSave>
    renameEquipmentSet(std::string_view oldName, std::string_view newName,
                       const std::array<std::uint64_t, net::kEquipmentSetSlots>& items) override;
    bool deleteEquipmentSet(std::string_view name) override;
    void useEquipmentSet(std::uint32_t index,
                         const std::array<net::EquipmentSetUseSlot, net::kEquipmentSetSlots>& slots) override;
    [[nodiscard]] std::vector<ui::EquipmentSwapResult> takeEquipmentSwapResults() override;
    // Companions (T-0435): the lists, brought up to the known spells by takeCompanionEvents once a frame.
    [[nodiscard]] std::span<const std::uint32_t> companions(ui::CompanionType type) const override;
    [[nodiscard]] bool spellOn(std::uint32_t spellId) const override;
    void turnSpellOff(std::uint32_t spellId, int slot, bool tainted) override;
    void cancelShapeshiftForm(bool tainted) override;
    // Minimap tracking (T-0531).
    [[nodiscard]] int numTrackingTypes() const override;
    [[nodiscard]] std::optional<ui::GameWorld::TrackingInfoView> trackingInfo(int index) const override;
    void setTracking(int index) override;
    [[nodiscard]] std::string trackingTexture() const override;
    [[nodiscard]] std::optional<ui::GameWorld::TrackingSelection> trackingSelection() const override;
    // Rebuilds the tracking list once a frame when the known spells changed, before Lua reads it (T-0571).
    void syncTracking() override;
    [[nodiscard]] std::optional<VehicleSeatState> vehicleSeat(std::uint64_t unit) const override;
    [[nodiscard]] bool possessBarVisible() const override;
    [[nodiscard]] std::uint64_t activeMover() const override;
    void exitVehicle(std::uint32_t seatFlags) override;
    [[nodiscard]] std::vector<VehicleEvent> takeVehicleEvents() override;
    [[nodiscard]] std::vector<ui::CompanionEvent> takeCompanionEvents() override;
    void useAction(std::size_t slot) override;
    void castSpell(std::uint32_t spellId) override;
    bool stopCasting() override;
    bool stopTargeting() override;
    [[nodiscard]] bool hasAuraSpell(std::uint64_t unit, std::uint32_t spellId) const override;
    [[nodiscard]] bool mounted() const override;
    void turnCamera(float radians) override { m_cameraTurn += radians; }
    // The camera turn FlipCameraYaw asked for since the last call (the scene's camera applies it).
    float takeCameraTurn() { return std::exchange(m_cameraTurn, 0.0f); }
    void dismount() override;
    [[nodiscard]] bool spellTargeting() const override;
    [[nodiscard]] bool spellCanTargetItem() const override;
    void spellTargetItem(std::uint64_t item) override;
    void replaceEnchant() override;
    void confirmItemTarget() override;
    void castSpellEnchant() override;
    [[nodiscard]] std::optional<ItemPrompt> takeItemPrompt() override;
    bool clearTarget() override;
    void setTarget(std::uint64_t guid) override;
    void clearTargetGuid(std::uint64_t guid) override;
    void followUnit(std::string_view text, std::optional<std::uint64_t> token) override;
    [[nodiscard]] std::vector<ui::FollowEvent>
    takeFollowEvents() override; // the HUD's target (it still does the targeting)
    void requestStandState(std::uint8_t state) override;
    void toggleSheath() override;
    void playEmoteChain(std::uint64_t unit, std::span<const net::QuestEmote> pairs) override;
    void setAction(std::size_t slot, std::uint32_t value) override;
    [[nodiscard]] std::optional<ui::UnitCastView> cast(std::uint64_t caster) const override;
    [[nodiscard]] std::optional<ui::UnitCastView> channel(std::uint64_t caster) const override;
    // Rebuilds the known-spells-derived aura lists once a frame, before any aura query (T-0536).
    void syncAuraLists() override;
    // The session's spell events of this frame; call once a frame (the watcher does).
    [[nodiscard]] std::span<const ui::CastEvent> castEvents() const override;
    [[nodiscard]] bool hasCancelableAura(std::uint64_t unit, std::uint32_t spellId) const override;
    [[nodiscard]] std::optional<ui::AuraView> aura(const object::Object& unit,
                                                   const ui::AuraQuery& query) const override;
    [[nodiscard]] std::optional<ui::AuraView> partyAura(std::uint64_t guid, const ui::AuraQuery& query) const override;
    [[nodiscard]] std::optional<std::uint16_t> partyMemberStatus(std::uint64_t guid) const override;
    [[nodiscard]] std::span<const std::uint64_t> auraUpdates() const override;
    // Chat (T-0329): the session's lines and channel table, its name cache, and Languages.dbc / ChrRaces.dbc.
    [[nodiscard]] std::vector<ui::ChatLineView> takeChatLines() override;
    [[nodiscard]] std::vector<ui::EnchantmentLogView> takeEnchantmentLogs() override;
    [[nodiscard]] std::vector<ui::CombatLogEntry> takeCastLogEntries() override;
    [[nodiscard]] std::vector<ui::ChatChannelView> chatChannels() const override;
    [[nodiscard]] std::string_view playerName(std::uint64_t guid) const override;
    [[nodiscard]] std::string languageName(std::uint32_t id) const override;
    [[nodiscard]] std::uint32_t defaultLanguage() const override;
    [[nodiscard]] std::vector<std::uint32_t> languages() const override;
    void sendChat(std::uint8_t type, std::uint32_t language, std::string_view target, std::string_view text) override;
    void doEmote(std::uint32_t emoteId, std::optional<std::uint64_t> target) override;
    bool joinChannel(std::string_view name, std::string_view password) override;
    void leaveChannel(std::string_view name) override;
    // Tooltips (T-0333): the database, the spell rules' numbers and the player's stats.
    [[nodiscard]] const db::Database* database() const override { return m_db; }
    [[nodiscard]] float questXpRate() const override;
    [[nodiscard]] std::optional<ui::SpellNumbers> spellNumbers(std::uint32_t id) const override;
    [[nodiscard]] std::optional<bool> spellInRange(std::uint32_t spell, std::uint64_t unit) const override;
    [[nodiscard]] ui::SpellTextContext spellTextContext() const override;
    [[nodiscard]] bool wearsItemFor(std::int32_t itemClass, std::uint32_t subClassMask) const override;
    void sendItemTextQuery(std::uint64_t item) override;
    void confirmBindOnUse() override;
    void cancelBindOnUse() override;
    void activateBanker(std::uint64_t guid) override;
    [[nodiscard]] std::uint32_t itemEntryOf(std::uint64_t guid) const override;
    void syncPacketState() override;

private:
    /// Resolves the pending item pushes and stages their chat lines in m_postedLines (0x00512B60's callback).
    void resolveItemPushes();

    client::Session* m_session;      // never null; the name caches ask the server, so not const
    bool m_equipmentManager = false; // the equipmentManager CVar (setEquipmentManager)
    Companions m_companions;
    Hud* m_hud;                                      // never null; UseAction presses its spell bar
    mutable std::vector<ui::CastEvent> m_castEvents; // castEvents()'s answer, rebuilt at each call
    // What the known spells say about auras (auras.hpp), rebuilt by syncAuraLists when they change.
    PlayerAuraLists m_auraLists;
    std::uint64_t m_auraListsGeneration = 0;
    bool m_auraListsBuilt = false;
    std::uint64_t m_npcUnit = 0;                        // g_npcGuid 0x00BD07A8
    std::uint64_t m_questNpcUnit = 0;                   // the quest dialog's giver 0x00C0D648
    std::vector<ui::ChatLineView> m_postedLines;        // postChatLine's, out with the next takeChatLines
    std::vector<net::ItemPushResult> m_waitingPushes;   // item pushes whose item's record has not come yet
    std::vector<ui::ItemPushEffects> m_itemPushEffects; // their effects, out with the next takeItemPushEffects
    bool m_itemPushBagRefresh = false;                  // a stacked self push's second BAG_UPDATE round
    const db::DbcStore<db::schema::ItemDisplayInfo>* m_itemDisplays = nullptr;      // null without the table
    const db::DbcStore<db::schema::SpellItemEnchantment>* m_enchantments = nullptr; // an item's use-spell enchant
    const db::DbcStore<db::schema::Languages>* m_languages = nullptr;               // likewise
    const db::DbcStore<db::schema::ChrRaces>* m_races = nullptr;                    // likewise
    const db::Database* m_db = nullptr;                                             // null: none
    // doEmote's emoteNum: the emote sound kits (read at the first text emote) and their file picks (0x004CEB70).
    std::unique_ptr<sound::SoundKits> m_emoteSounds;
    std::mt19937 m_emoteSoundRandom{std::random_device{}()};
    [[nodiscard]] std::uint32_t emoteNum(std::uint32_t textEmoteId, const object::Object& self);
    // The combat log's clock base (orig: 0x007538A0 keeps time() at 0x00CA138C and the client clock at 0x00CA1388).
    double m_combatLogEpoch = 0.0;
    float m_cameraTurn = 0.0f; // turnCamera, not yet applied
    std::uint32_t m_combatLogClock = 0;
    ui::ReputationState m_reputation; // rebuilt by syncReputation when the standings change
    std::uint64_t m_reputationVersion = 0;
    bool m_reputationLoaded = false;
    bool m_factionUpdate = false; // UPDATE_FACTION since the last fireWorldEvents
    TrackingState m_tracking;     // rebuilt by syncTracking when the known spells change
    std::uint64_t m_trackingKnownGeneration = 0;
    bool m_trackingBuilt = false;
    bool m_trackingUpdate = false;                  // MINIMAP_UPDATE_TRACKING since the last fireWorldEvents
    std::optional<std::uint32_t> m_areaUnderPlayer; // the tenth-frame area id, before one is sampled: init's
    bool m_quit = false;                            // forceQuit
};

class GameUi {
    struct Token { // only create() makes one
        explicit Token() = default;
    };

public:
    // The UI for `window`'s size in pixels (768 UI units high, as the client's), for `character` (what
    // "player" answers before its object exists), with the client's CVars `cvars` (the glue screens' too).
    // `window`, `device`, `fs` and `cvars` are non-owning observers and must outlive the UI. `world` is
    // setWorld's, given before the login events fire (null: none).
    static std::expected<std::unique_ptr<GameUi>, std::string>
    // `loadVariables` runs after FrameXML is loaded and before VARIABLES_LOADED (the account data's callback
    // 0x00518BF0 parses the config caches there).
    create(SDL_Window* window, const gx::Device& device, vk::Format colorFormat, const vfs::FileSystem& fs,
           core::CVarRegistry& cvars, const net::CharacterInfo& character, ui::GameWorld* world,
           core::FunctionRef<void()> loadVariables, ui::AddOnFiles addOnFiles = {}); // addOnFiles: AddOns.txt and the
    // add-ons' saved variables (none: neither read nor written)
    GameUi(Token token, SDL_Window* window, const gx::Device& device, vk::Format colorFormat, const vfs::FileSystem& fs,
           std::unique_ptr<ui::Draw2d> draw, std::unique_ptr<ui::Interface> ui);
    ~GameUi();
    GameUi(const GameUi&) = delete;
    GameUi& operator=(const GameUi&) = delete;
    GameUi(GameUi&&) = delete;
    GameUi& operator=(GameUi&&) = delete;

    // One SDL event: true when a frame took it, so the world must not see it.
    bool handle(const SDL_Event& event);
    // A left click at fractions of the window (--click-after): moved there, pressed and released, as SDL would
    // deliver them. True when a frame took it.
    bool clickAt(float x, float y);
    // The mouse moved to fractions (0..1) of the window, as a motion event (a test script's hover()): the frames'
    // hover and GetCursorPosition follow it.
    void hoverAt(float x, float y);
    // A key pressed and released (--press-key-after), named as the bindings name it ("1", "SHIFT-2"): the events SDL
    // would deliver, through handle(). True when the frames or a binding took it; false for a name we cannot type.
    bool pressKey(std::string_view name);
    // Text typed (--type-after): the SDL text input event, through handle(). False when no edit box has the focus.
    bool typeText(const std::string& text);
    // The world the unit functions read and the unit events come from (null: none, every unit missing); a
    // non-owning observer that must outlive the UI or be replaced first.
    void setWorld(ui::GameWorld* world);
    // Leaving the world, before the character config is written (orig: CGGameUI_Shutdown 0x00528F00 ->
    // 0x005B1FA0): the tracked achievements into their cvar.
    void saveCharacterState();
    // Once a frame, before draw(): the unit events (PLAYER_TARGET_CHANGED, the field events of
    // ui::UnitEventWatch), OnUpdate and the input's frame. Text input is synced by handle() as well:
    // a key can change the focus while an event is dispatched (T-0394).
    void update(float elapsed);
    // Where the Minimap frame's map is seen from this frame (MinimapMap::setView), before draw(); nullopt: no map.
    // This frame's minimap view; going in or out of doors changes the zoom GetZoom answers and fires
    // MINIMAP_UPDATE_ZOOM (orig: 0x007F5BA0 signals 0xA9 when 0x00D39434 changes).
    void setMinimapView(const MinimapView* view);
    // minimapInsideZoom's level (orig: 0x00AF4E50), for the host's indoor radius.
    [[nodiscard]] int minimapInsideZoom() const;
    // The 2D layer, after the world was drawn into `frame`.
    void draw(const gx::FrameContext& frame);

    // Whether the frames hold this key (they took its press and it is not released yet) or have the keyboard
    // (an edit box's focus); the world reads neither.
    [[nodiscard]] bool holdsKey(std::size_t key) const; // an SDL_Scancode
    // The mouse buttons whose press a frame took, until their release (SDL_BUTTON_*MASK).
    [[nodiscard]] SDL_MouseButtonFlags heldButtons() const { return m_uiButtons; }

    [[nodiscard]] ui::Interface& interface() { return *m_ui; }
    // Whether Bindings.xml loaded, so the bindings drive the movement keys; the movement keys' state they set
    // (MoveForwardStart, ...; ui::InputControl).
    [[nodiscard]] bool bindsKeys() const { return m_bindsKeys; }
    [[nodiscard]] ui::InputControl& inputControl() { return m_ui->script().environment().input; }
    [[nodiscard]] bool quitAsked() const { return m_quit; }

private:
    // update()'s part with a world: the events of what the world changed (target, units, items, NPC dialogs, chat).
    void postCombatLog(ui::FrameScript& script, ui::FrameScript::Environment& env);
    void fireWorldEvents();
    /// Fires the standing/target/group events and returns the bag then unit events for the item-push ordering.
    [[nodiscard]] std::pair<std::vector<app::UiEvent>, std::vector<app::UiEvent>>
    fireStandingPartyInventoryEvents(ui::FrameScript& script);
    // update()'s minimap mouse-over (T-0494; orig: CGMinimapFrame 0x0057C720): shows the hovered blip's name in
    // GameTooltip, anchored at the cursor, and hides it again once the mouse leaves that blip.
    void updateMinimapTooltip();
    // One SDL event, without the text-input sync handle() adds around it.
    bool dispatch(const SDL_Event& event);
    // Start/stop SDL text input as soon as an edit box gains/loses the keyboard focus, not at the end of the
    // frame: the next key events in the same SDL poll loop would otherwise be typed with text input still off.
    void syncTextInput();
    SDL_Window* m_window;       // never null
    const gx::Device* m_device; // never null: the 2D layer's GPU objects go back to it
    std::unique_ptr<ui::Draw2d> m_draw;
    IconCache m_images;
    MinimapMap m_minimap;
    UiModelScenes m_models; // the PlayerModel frames' units
    std::unique_ptr<ui::Interface> m_ui;
    ui::GlueRenderer m_renderer;
    ui::Screen m_screen; // the UI's size, which the input router reads
    UiPixels m_pixels;   // the window's pixels the UI is laid out for (followWindowSize)
    ui::InputRouter m_input;
    std::bitset<SDL_SCANCODE_COUNT> m_uiKeys;             // presses the frames took, until released
    SDL_MouseButtonFlags m_uiButtons = 0;                 // likewise for the mouse buttons
    std::flat_map<SDL_Scancode, std::string> m_boundKeys; // presses a binding ran, by key: the up goes there too
    SDL_MouseButtonFlags m_worldButtons = 0;              // the presses the world got: it has the mouse until released
    bool m_bindsKeys = false;                             // Bindings.xml loaded (create())
    bool m_textInput = false;                             // SDL text input is on (an edit box has the focus)
    ui::ScriptErrorLog m_errorLog;                        // logs the VM's Lua errors, each distinct one once
    ui::GameWorld* m_world = nullptr;                     // see setWorld
    ui::UnitEventWatch m_unitEvents;
    ui::InventoryWatch m_inventoryEvents;
    ui::ActionWatch m_actionEvents;
    std::uint64_t m_target = 0; // the target PLAYER_TARGET_CHANGED last told the frames about
    bool m_quit = false;        // ForceQuit
};

} // namespace ow::app
