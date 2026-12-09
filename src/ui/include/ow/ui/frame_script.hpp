#pragma once
/// @file frame_script.hpp
/// The Lua side of the frame tree (the client's FrameScript and CScriptObject, T-0113): a table per
/// frame and region with the object at [0], per-type method tables, script handlers compiled the
/// client's way and run with its `this`/`event`/`argN` globals. docs/re/ui.md "Frame scripts".

#include "ow/core/strings.hpp"
#include "ow/ui/achievement_state.hpp"
#include "ow/ui/chat.hpp"
#include "ow/ui/combat_log.hpp"
#include "ow/ui/currency_list.hpp"
#include "ow/ui/friends_api.hpp"
#include "ow/ui/gossip_frame.hpp"
#include "ow/ui/help_state.hpp"
#include "ow/ui/input.hpp"
#include "ow/ui/input_control.hpp"
#include "ow/ui/inventory.hpp"
#include "ow/ui/loot_frame.hpp"
#include "ow/ui/merchant_frame.hpp"
#include "ow/ui/quest_frame.hpp"
#include "ow/ui/quest_log.hpp"
#include "ow/ui/script_vm.hpp"
#include "ow/ui/skill_lines.hpp"
#include "ow/ui/trainer_frame.hpp"
#include "ow/ui/widget.hpp"

#include <array>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

struct lua_State;

namespace ow::core {
class CVarRegistry;
}
namespace ow::sound {
class SoundSystem;
}

namespace ow::ui {

class AddOnCatalog;

class Bindings;
class GameWorld;
class LoadLog;
struct StatTables;

/// Makes the objects Lua creates with CreateFrame/CreateTexture/CreateFontString: the XML loader, which
/// knows how to apply templates (the client's own creation path for all three, T-0480).
class FrameFactory {
public:
    virtual Frame* createFrameFromLua(std::string_view type, std::string_view name, Frame* parent,
                                      std::string_view inherits) = 0;
    /// A region from CreateTexture/CreateFontString with an XML template (never called for a plain
    /// region, whose Create* does not run the region's PostLoadXML). `inherits` is non-empty.
    virtual Region* createRegionFromLua(std::string_view type, std::string name, Frame& parent, DrawLayer layer,
                                        std::string_view inherits) = 0;

protected:
    FrameFactory() = default;
    ~FrameFactory() = default;
    FrameFactory(const FrameFactory&) = default;
    FrameFactory& operator=(const FrameFactory&) = default;
    FrameFactory(FrameFactory&&) = default;
    FrameFactory& operator=(FrameFactory&&) = default;
};

class FrameScript {
public:
    /// Installs the method tables in `vm`. Both must outlive the FrameScript; the Lua methods keep a
    /// pointer to it, which is why it lives behind a unique_ptr and never moves.
    [[nodiscard]] static std::unique_ptr<FrameScript> create(ScriptVm& vm, FrameRegistry& registry);
    ~FrameScript();
    FrameScript(const FrameScript&) = delete;
    FrameScript& operator=(const FrameScript&) = delete;
    FrameScript(FrameScript&&) = delete;
    FrameScript& operator=(FrameScript&&) = delete;

    [[nodiscard]] ScriptVm& vm() const noexcept { return m_vm; }
    [[nodiscard]] FrameRegistry& registry() const noexcept { return m_registry; }
    [[nodiscard]] lua_State* state() const noexcept { return m_vm.state(); }

    /// The glue screens' global API (GlueXML: the realm list, the character screens, ...).
    void registerGlueApi();
    /// The game's global API (FrameXML: units, action bars, chat, ...; orig 0x005120E0), as far as
    /// FrameXML's load and its first events need it (game_api.cpp).
    void registerGameApi();
    /// The unit functions (UnitName, UnitHealth, ...; unit_api.cpp), answered from environment.world.
    void registerUnitApi();
    /// The loot functions (GetLootSlotInfo, LootSlot, ...; loot_api.cpp), over environment.loot.
    void registerLootApi();
    /// The gossip functions (GetGossipText, SelectGossipOption, ...; gossip_api.cpp), over environment.gossip.
    void registerGossipApi();
    /// The quest dialog's and the quest log's functions (quest_api.cpp, quest_log_api.cpp, T-0335).
    void registerQuestApi();
    void registerQuestLogApi();
    /// The vendor and trainer functions (merchant_api.cpp, trainer_api.cpp), over environment.merchant/.trainer.
    void registerMerchantApi();
    void registerTrainerApi();
    /// The container, inventory and cursor functions (inventory_api.cpp), over the objects and environment.cursor.
    void registerInventoryApi();
    /// The action bar, spellbook and casting functions (action_api.cpp, T-0328).
    void registerActionApi();
    void registerEquipmentSetApi();
    void registerCompanionApi();
    void registerHelpApi();
    void registerAchievementApi();
    void registerTalentApi();
    void registerVehicleApi();
    /// The character stats (stat_api.cpp, T-0348).
    void registerStatApi();
    /// The chat functions (chat_api.cpp, T-0329): the chat windows and colours, sending, channels, languages.
    void registerChatApi();
    /// The movement functions the bindings call (movement_api.cpp, T-0341): MoveForwardStart, ToggleRun, ...
    void registerMovementApi();
    /// The PVP functions (pvp_api.cpp): CloseBattlefield, GetArenaTeamRosterInfo, ...
    void registerPvpApi();

    /// Creates the object's table if it has none yet and names it: the global `name` is set only
    /// when it is still nil (orig: 0x00819880).
    void bind(ScriptObject& object) const;
    /// Pushes the object's table (creating it first).
    void push(ScriptObject& object) const;
    /// parent[key] = object (orig: the region's LoadXML 0x00488670).
    void setParentKey(ScriptObject& object, std::string_view key) const;
    /// The same `parentKey=` assignment onto an arbitrary parent, for an animation nested in an animation group.
    void setParentKey(ScriptObject& parent, ScriptObject& child, std::string_view key) const;
    /// The object behind the table at `index`, or nullptr when it is not one.
    [[nodiscard]] static ScriptObject* toObject(lua_State* L, int index);

    /// The argument list a frame of `frameType` compiles handler `script` with (the client's
    /// GetScriptByName and its "return function(self,...) %s end" formats); nullopt when the type
    /// has no such handler.
    [[nodiscard]] static std::optional<std::string_view> handlerFormat(std::string_view frameType,
                                                                       std::string_view script);
    /// Compiles a handler's text into a function: the chunk "*:<script>" (orig: 0x008190C0). Returns
    /// its registry reference, or the compile error.
    std::expected<int, std::string> compileHandler(std::string_view script, std::string_view format,
                                                   std::string_view code);
    /// A registry reference to the global function `name`, or 0 when there is none.
    int globalFunction(std::string_view name) const;
    /// A new registry reference to the value `ref` refers to (0 stays 0): every frame owns the
    /// references in its handler list, even when one XML node made the function for many frames.
    int copyRef(int ref) const;
    /// Sets `object`'s handler `script` to the reference `ref` (0 = none), which the object takes
    /// over, and releases the one it had. A frame's OnUpdate is mirrored into the registry's update lists.
    void setHandler(ScriptObject& object, std::string_view script, int ref) const;

    /// Runs `object`'s handler `script` with the `nargs` values on top of the stack (popped either way),
    /// as the client's FrameScript_RunScript (0x00819EA0): `this`, `event` (for OnEvent) and
    /// `arg1`..`argN` are set as globals for the call and restored after it. False on a Lua error
    /// (recorded in vm().errors()); true when the object has no such handler.
    bool run(ScriptObject& object, std::string_view script, int nargs = 0);
    /// The `requested` boolean of a group's OnStop/OnFinished (the client's 0x00497800 script formats).
    void runGroupScript(AnimationGroup& group, std::string_view script, bool value);
    /// An animation's OnStop takes `requested` too; OnFinished does not.
    void runAnimationScript(Animation& animation, std::string_view script, bool value);
    /// Starts every animation of one order, as the client's group Play does for its first order
    /// (0x0049A8F0 -> 0x0049AD80; T-0534).
    void beginGroupOrder(AnimationGroup& group, int order);
    /// The value an animation writes to its parent (Alpha, Scale; T-0337).
    static void applyAnimation(Animation& animation, float progress);
    /// OnEvent for every frame that registered `event`, in registration order, with the string
    /// arguments. The frames are the ones registered when the event fires: a handler that registers or
    /// unregisters frames changes the next event, not this one.
    void fireEvent(std::string_view event, std::span<const std::string> args = {});
    /// The same with typed arguments: the client's events format theirs ("%d" a Lua number, "%s" a string).
    void fireEvent(std::string_view event, std::span<const EventArg> args);
    /// Once a frame: OnUpdate(elapsed) on every visible frame that has one, in the order they were made.
    /// Frames a handler creates get theirs from the next frame on. Then the shown Cooldown frames' step.
    void update(float elapsed);
    /// Room in fireEvent's snapshot buffer, in frames: it stops growing once warm (tests).
    [[nodiscard]] std::size_t dispatchCapacity() const { return m_dispatch.capacity(); }
    /// RegisterEvent and friends: the frame's own list (Frame::events) and the index fireEvent uses.
    void registerEvent(Frame& frame, std::string_view event);
    void unregisterEvent(Frame& frame, std::string_view event);
    void unregisterAllEvents(Frame& frame);

    /// Creates a frame from Lua (CreateFrame). A non-owning observer: the XML loader sets it and
    /// clears it again before it dies, so CreateFrame works while a loader lives. Null until then.
    [[nodiscard]] FrameFactory* frameFactory() const noexcept { return m_frameFactory; }
    void setFrameFactory(FrameFactory* factory) noexcept { m_frameFactory = factory; }

    /// The edit box with the keyboard focus (SetFocus/ClearFocus); a non-owning observer. Change it with
    /// setFocus.
    [[nodiscard]] Frame* focus() const noexcept { return m_focus; }
    /// Show/Hide: OnShow/OnHide on the frame and its children whose visibility changes.
    void setShown(Frame& frame, bool shown);

    /// GameTooltip (tooltip.cpp, T-0333; docs/re/tooltip.md): its TextLeftN/TextRightN lines, found once.
    static void bindTooltipLines(Frame& tooltip);
    /// ClearLines: every line emptied and hidden, OnTooltipCleared when there were any.
    void clearTooltip(Frame& tooltip);
    /// AddLine/AddDoubleLine: the next line (made when the spare one is taken); nothing when both texts are empty.
    void addTooltipLine(Frame& tooltip, std::string_view left, std::string_view right, glm::vec4 leftColor,
                        glm::vec4 rightColor, bool wrap);
    /// The tooltip's size for its lines and its place on its owner (Show runs it).
    void layoutTooltip(Frame& tooltip);
    /// Show: laid out and shown with an owner and a line, else hidden.
    void showTooltip(Frame& tooltip);
    /// SetOwner: hidden, emptied, then placed on `owner` by `anchor` ("ANCHOR_LEFT", ...) and the offsets.
    void setTooltipOwner(Frame& tooltip, Frame* owner, std::string_view anchor, float x, float y);
    /// The tooltip's point on its owner for its anchor; `owning` from SetOwner (ANCHOR_NONE clears the points then).
    static void anchorTooltip(Frame& tooltip, bool owning);
    /// SetFocus (`edit`) or ClearFocus (null): OnEditFocusLost on the edit box that had it, then
    /// OnEditFocusGained on the new one; both show or hide their cursor.
    void setFocus(Frame* edit);
    /// An edit box's text changed (typed, SetText, Insert): its FontString shows it (a password as one '*'
    /// a character), the cursor stays in it, then OnTextChanged(userInput).
    void editTextChanged(Frame& edit, bool userInput);
    /// The first half of editTextChanged, without the handler: the box shows its text (the loader, at the end).
    void showEditText(Frame& edit) const;
    /// Places an edit box's text in the box less its text insets (the loader; SetTextInsets, which ChatFrame's
    /// edit box calls to make room for its "Say:" header).
    void placeEditText(Frame& edit) const;
    /// Inserts `text` at the edit box's cursor, as far as its letters, bytes and numeric= allow, and moves
    /// the cursor past it; editTextChanged when anything went in.
    void insertEditText(Frame& edit, std::string_view text, bool userInput);
    /// Replaces an edit box's text (orig: CSimpleEditBox_SetTextFromHistory 0x00966580, behind SetText and the
    /// history keys): the same text (case and all) does nothing; else the text goes and `text` goes in as typed (the
    /// numeric filter skipped, the length limits kept), the cursor after it, OnTextChanged(userInput).
    void replaceEditText(Frame& edit, std::string_view text, bool userInput);
    /// The caret moved (orig: CSimpleEditBox_FireCursorChanged @ 0x009627E0): runs OnCursorChanged with x,
    /// y, width and height in the box's UI units, after the client processes the caret-moved layer flag.
    void editCursorChanged(Frame& edit);
    /// Places an edit box's cursor after the text before it and shows it while the box has the focus and
    /// the blink is on (half a second each way).
    [[nodiscard]] float editPrefixWidth(const Frame& edit, const Region& shown, std::size_t at) const;
    void updateEditLook(Frame& edit) const;
    /// 0x00965D70: split a selection across the box's three highlight textures.
    void updateEditSelection(Frame& edit, Region& shown, const std::array<Region*, 3>& parts, float height,
                             float step) const;

    /// The global string `name` names when there is one ("LOGIN" -> _G.LOGIN, how a text attribute is read),
    /// else `name` itself.
    [[nodiscard]] std::string globalText(std::string_view name) const;

    /// DefaultServerLogin(account, password): the host logs in (the glue screens' login button). Unset,
    /// nothing happens.
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) the host sets it, like imageSize
    std::function<void(std::string account, std::string password)> serverLogin;
    /// CancelLogin and the status dialog's button (StatusDialogClick) while a login is in flight.
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) the host sets it, like imageSize
    std::function<void()> cancelLogin;
    /// QuitGame: the host closes the client (the login screen's Quit button and Escape).
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) the host sets it, like imageSize
    std::function<void()> quitGame;
    /// The character screen's requests to the host: EnterWorld with the selected character (index into
    /// environment.glue.characters, already checked as the client checks it), DisconnectFromServer, and
    /// GetCharacterListUpdate (the list asked for again; the host answers with setGlueCharacters).
    // NOLINTBEGIN(*-non-private-member-variables-in-classes) the host sets them, like imageSize
    std::function<void(std::size_t index)> enterWorld;
    std::function<void()> disconnectFromServer;
    std::function<void()> characterListUpdate;
    // NOLINTEND(*-non-private-member-variables-in-classes)

    /// The size of the image at an interface path (no extension: ".blp"), or nullopt when there is
    /// none. A Texture without a size takes its image's (T-0114); the host reads the file. Unset, no
    /// texture has an image size.
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) the host sets it, like frameFactory
    std::function<std::optional<std::pair<float, float>>(std::string_view path)> imageSize;
    /// SetTexture: the region's path and the image size that comes with it.
    void setTexture(Region& region, std::string path) const;

    /// SimpleHTML's SetText (orig: 0x0096D890): the old content goes and the text becomes FontStrings, one per
    /// block of <HTML><BODY> (P, H1..H3, BR; IMG a texture), or one for text that is not such a document.
    void setHtml(Frame& frame, std::string_view text) const;

    /// ScrollingMessageFrame (message_frame.cpp): AddMessage's numbers beside the text and colour.
    struct MessageTags {
        int typeId = 0, accessId = 0, extraData = 0;
    };
    /// AddMessage: `text` in `color` after the newest message (before the oldest with `backFill`), then a layout.
    void addMessage(Frame& frame, std::string text, glm::vec4 color, MessageTags tags, bool backFill = false);
    /// Places the FontStrings that show the frame's messages for its size, scroll and fading (orig: 0x00969FA0).
    void layoutMessageLog(Frame& frame);
    /// layoutMessageLog for every shown frame that has had a message, once a frame before drawing.
    void layoutMessageLogs();

    /// What a model file holds that the UI asks about: its M2 header box, its number of cameras and its animation
    /// ids with their first sequence's length in ms (Frame::ModelScene::sequences).
    struct ModelInfo {
        std::array<float, 6> box{};
        std::size_t cameras = 0;
        std::vector<std::pair<std::uint16_t, std::uint32_t>> sequences;
    };
    /// Loads a model file's header, or nullopt when it is no model (SetModel's "Invalid model file", the
    /// XML's "Bad model file"); the host reads the file. Unset, every model is invalid.
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) the host sets it, like imageSize
    std::function<std::optional<ModelInfo>(std::string_view path)> modelInfo;
    /// SetModel / file=: the frame's model and its box; false (the model cleared) when the file is no model.
    /// A camera asked for before the model was there is chosen now (orig: 0x00960190).
    bool setModel(Frame& frame, std::string path) const;

    /// The size of `text` in `font`, in the caller's UI units, wrapped to `wrapWidth` when that is above
    /// 0, or nullopt when the font cannot be measured. `scale` is the region's effective scale: the host
    /// rasterises the font at that scale (orig: 0x00483750) and reports the width divided by it (orig:
    /// 0x00483E80). A FontString without a size takes its text's (T-0217); the host provides the fonts.
    /// Unset, text has no size. T-0478.
    using TextSizeFn = std::function<std::optional<std::pair<float, float>>(const FontSpec& font, std::string_view text,
                                                                            float wrapWidth, float scale)>;
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) the host sets it, like imageSize
    TextSizeFn textSize;
    /// FontMeasure::caretX for a FontString's text at its effective scale (an edit box's caret and selection);
    /// unset: the prefix's textSize width. T-0395.
    using TextCaretFn =
        std::function<std::optional<float>(const FontSpec& font, std::string_view text, std::size_t at, float scale)>;
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) the host sets it, like textSize
    TextCaretFn textCaret;
    /// A FontString's layout in UI units, for an edit box's wrapped lines and selection (T-0504). Unset:
    /// the edit box falls back to its '\n' bytes.
    using TextLayoutFn =
        std::function<bool(const FontSpec& font, std::string_view text, float wrapWidth, float scale, TextLayout& out)>;
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) the host sets it, like textSize
    TextLayoutFn textLayout;
    /// A visual line's byte span in an edit box's text and its width in UI units (T-0504).
    struct EditLineSpan {
        std::size_t firstByte = 0, endByte = 0;
        float width = 0.0f;
    };
    /// Where a byte offset draws: its visual line and its x from that line's left, in UI units.
    struct EditPoint {
        std::size_t line = 0;
        float x = 0.0f;
    };
    [[nodiscard]] std::vector<EditLineSpan> editLines(const Frame& edit) const;
    [[nodiscard]] EditPoint editPointAt(const Frame& edit, std::size_t at) const;
    /// StartMoving/StopMovingOrSizing (0x004A0A40/0x004A0C20): the frame the top's capture moves, or none.
    /// Changing it does not run scripts; the drag handler does that (T-0504). The origin is the mouse the
    /// router last reported, as Script_StartMoving reads the top's mouse (0x004883C0).
    void startMoving(Frame& frame) {
        m_moving = &frame;
        m_moveX = environment().mouseX;
        m_moveY = environment().mouseY;
    }
    void stopMoving() { m_moving = nullptr; }
    [[nodiscard]] Frame* moving() const noexcept { return m_moving; }
    [[nodiscard]] float moveOriginX() const noexcept { return m_moveX; }
    [[nodiscard]] float moveOriginY() const noexcept { return m_moveY; }
    void advanceMoveOrigin(float x, float y) noexcept {
        m_moveX = x;
        m_moveY = y;
    }
    /// The FontString's text size after its text or font changed (SetText, SetFont, the XML load).
    void updateTextSize(Region& region) const;
    /// Shows the button's texture for its state (normal, pushed, disabled) and a check button's check for
    /// whether it is checked and enabled; hides the others. Nothing for a frame without them.
    void updateButtonLook(Frame& button) const;
    /// SetBackdrop / <Backdrop>: replaces the frame's backdrop and its nine textures (none: no backdrop).
    void setBackdrop(Frame& frame, std::optional<Backdrop> backdrop) const;
    /// Invalidates retained Lua tables and destroys a region that is no longer in use.
    void destroyRegion(Region& region) const;
    /// A button's ButtonText takes the font of its NormalFont (orig: CSimpleButton's font string).
    void applyButtonFont(Frame& button) const;

    /// What the global API reports about the client around it. The host fills it in.
    /// A ChrClasses row as the UI reads it (orig: the in-memory row's name, female and male names at
    /// +0x10/+0x14/+0x18, the file name at +0x1C and the expansion it needs at +0x2C).
    struct ClassInfo {
        int id = 0;
        std::string name, female, male, file;
        int expansion = 0;
    };
    /// A ChrRaces row as the UI reads it, with the faction group its faction template belongs to (the
    /// first FactionGroup whose bit the template's group mask has and that has a name; orig 0x0060D0A0).
    struct RaceInfo {
        int id = 0;
        std::string name, female, male, file;
        std::string factionGroup, factionName; ///< "Alliance", "Horde"; empty when none
        int expansion = 0;                     ///< the expansion the race needs (the in-memory row's +0x50)
    };
    /// A character of the account's list as the character screen reads it (orig: the 0x198-byte entries at
    /// 0x00B6B240: the name at +8, the zone +0x3C, the flags +0x170, the customize flags +0x174, race, class and
    /// sex +0x178..+0x17A, the level +0x180). The host fills them from SMSG_CHAR_ENUM.
    struct GlueCharacter {
        std::string name;
        int race = 0, classId = 0, sex = 0, level = 0;
        std::optional<std::string> zone; ///< the AreaTable name; none when the area is not in the table
        std::uint32_t flags = 0, customizeFlags = 0;
    };
    /// The character screen's state: the list, the selection and the connection to the realm.
    struct GlueCharacters {
        std::vector<GlueCharacter> characters;
        int selected = 0;       ///< 0-based (orig: 0x00AC436C), always 0 or a listed index
        bool connected = false; ///< at a realm (IsConnectedToServer)
        float facing = 0.0f;    ///< the character's facing in radians (orig: 0x00B6B204)
        std::string modelFrame; ///< SetCharSelectModelFrame's frame, whose model SetCharSelectBackground sets
    };
    /// The character list arrived (orig: 0x004E4610): the list replaced, the selection the lastCharacterIndex
    /// CVar's (0 when it is not a listed index), then UPDATE_SELECTED_CHARACTER and CHARACTER_LIST_UPDATE.
    void setGlueCharacters(std::vector<GlueCharacter> characters);
    /// A PaperDollItemFrame row: the slot's frame name, its empty-slot texture, its inventory slot.
    struct InventorySlot {
        std::string name, texture;
        int id = 0;
    };
    struct Environment {
        core::CVarRegistry* cvars = nullptr; ///< GetCVar/SetCVar; a non-owning observer, none = no CVars
        /// The system clipboard an edit box copies to and pastes from (Ctrl-C/X/V; orig: 0x008722A0, 0x00872280);
        /// the host sets both, tests a fake. Unset: copying does nothing and pasting finds nothing.
        std::function<std::string()> clipboardText;
        std::function<void(std::string_view)> setClipboardText;
        std::string locale = "enUS";                        ///< GetLocale
        float screenWidth = 1024.0f, screenHeight = 768.0f; ///< in UI units (768 high)
        float uiParentScale = 1.0f; ///< UIParent's scale (gameUiScale): the game's GetScreenWidth/Height divide by it
        int pixelWidth = 1280, pixelHeight = 720; ///< the window's own size: GetScreenResolutions and
                                                  ///< GetCurrentResolution answer in pixels, not UI units
        int refreshRate = 60;                     ///< Hz, the window's display (GetRefreshRates)
        int expansion = 2;                        ///< the client's expansion: 2 = Wrath of the Lich King
        std::string currentScreen;      ///< SetCurrentScreen("login"): the glue screen the host shows the background of
        std::vector<ClassInfo> classes; ///< ChrClasses.dbc (FillLocalizedClassList, UnitClass)
        std::vector<RaceInfo> races;    ///< ChrRaces.dbc (UnitRace, UnitFactionGroup)
        std::vector<InventorySlot> inventorySlots; ///< PaperDollItemFrame.dbc (GetInventorySlotInfo)
        int maxTitleId = 0;                        ///< CharTitles.dbc's highest id (GetNumTitles)
        /// The character the glue screens selected, which "player" answers with before its object exists
        /// (UnitName("player") and friends; orig 0x006B1060 and the getters after it). None: empty.
        struct Character {
            std::string name;
            int race = 0, classId = 0, sex = 0, level = 0;
        } character;
        /// The glue character screen's list and selection (glue_characters.cpp).
        GlueCharacters glue;
        /// The chat windows' settings and the chat types' colours (chat.hpp).
        ChatState chat;
        /// The combat log's entries, cursor and filters (combat_log.hpp, T-0363).
        CombatLog combatLog;
        /// The world the unit functions read (game_world.hpp); a non-owning observer, null before the game
        /// has one (FrameXML's load) or in tests: every unit is then missing.
        GameWorld* world = nullptr;
        /// The client's sound (PlaySound and friends, sound_api.cpp); a non-owning observer, null in tests and
        /// before the host makes it: they then play nothing.
        sound::SoundSystem* sound = nullptr;
        /// The key bindings GetBindingKey reads (bindings.hpp); a non-owning observer, null until the host loads
        /// them (the glue screens and tests have none: every command is then unbound).
        const Bindings* bindings = nullptr;
        /// The loot window LootFrame reads (loot_frame.hpp), kept in step with `world` by the host.
        LootFrame loot;
        /// The gossip state GossipFrame reads (gossip_frame.hpp), kept in step with `world` by the host.
        GossipFrame gossip;
        /// The quest dialog QuestFrame reads and the quest log QuestLogFrame and WatchFrame read (quest_frame.hpp,
        /// quest_log.hpp), kept in step with `world` by the host.
        QuestFrame quest;
        QuestLog questLog;
        /// The help frame's knowledge-base loaders and GM ticket events (help_state.hpp).
        HelpState help;
        /// The achievement lists, the comparison unit and the tracked ids (achievement_state.hpp).
        AchievementState achievements;
        /// The friends state FriendsFrame reads (friends_api.hpp), kept in step with the game session.
        FriendsState friends;
        /// The vendor window MerchantFrame reads and the trainer Blizzard_TrainerUI reads (merchant_frame.hpp,
        /// trainer_frame.hpp), kept in step with `world` by the host.
        MerchantFrame merchant;
        TrainerFrame trainer;
        /// The skill frame's list and the currency tab's (skill_lines.hpp, currency_list.hpp), synced from
        /// `world` once a frame by the host.
        SkillLines skillLines;
        CurrencyList currencies;
        /// The item on the cursor (inventory.hpp).
        Cursor cursor;
        /// The equipment slots SaveEquipmentSet leaves out of a set (EquipmentManagerIgnoreSlotForSave; orig:
        /// 0x00C1E908, 19 dwords): a set saved with one ignored keeps it as it is (net::kIgnoredSlot).
        std::array<bool, 19> ignoredForSave{};
        /// The equips waiting for a bind-on-equip answer, by the index their events carry (inventory.hpp).
        std::vector<PendingEquip> pendingEquips;
        /// The movement keys the bindings press (input_control.hpp, movement_api.cpp); the host's player reads them.
        InputControl input;
        /// The modifier keys currently held (0x005EF040's keyboard state) and the last mouse button pressed
        /// (0x005EF0D0's g_simpleTop +0x1234 / DAT_00BEAF48), read by the macro conditions.
        KeyModifiers modifiers;
        MouseButton lastButton = MouseButton::Left;
        /// The minimap's settings (minimap.hpp, docs/re/minimap.md): the outdoor and indoor zooms (orig: 0x00AF4E4C,
        /// 0x00AF4E50, the minimapZoom and minimapInsideZoom CVars' at world load), whether we are indoors (orig:
        /// 0x00D39434, set by the host each frame) and the mask every Minimap draws through (orig: 0x00BEBA30,
        /// SetMaskTexture).
        struct Minimap {
            int zoom = 3;
            int insideZoom = 3;
            bool indoors = false;
            std::string mask = R"(Textures\MinimapMask)";
            // The minimapPlayerTexture CVar, else the client's default (orig: 0x0057BEA0).
            std::string playerTexture = R"(Interface\Minimap\MinimapArrow.tga)";
        } minimap;
        /// The game tables and spells the stat functions read (stat_api.cpp), built from `world`'s database on
        /// first use.
        std::shared_ptr<const StatTables> statTables;
        /// Where the mouse is, in UI units from the bottom left (InputRouter::mouseMove); IsMouseOver tests it.
        float mouseX = -1.0f, mouseY = -1.0f;
    };
    [[nodiscard]] Environment& environment() noexcept { return m_environment; }
    [[nodiscard]] const Environment& environment() const noexcept { return m_environment; }

    /// LoadAddOn("name"): loads Interface\AddOns\<name>\<name>.toc and answers "" or why it could not
    /// ("MISSING", ...; orig 0x00ad17b4). The add-on functions read `addOns`. The host (Interface) sets both.
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) the host sets it, like imageSize
    std::function<std::string(std::string_view name)> loadAddOn;
    /// ResetDisabledAddOns: the character's AddOns.txt read again (the host's, like loadAddOn).
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) the host sets it, like imageSize
    std::function<void()> resetAddOnStates;
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) the host's (the game UI's); null in the glue UI
    AddOnCatalog* addOns = nullptr;

private:
    void stepCooldowns();
    /// Advances the shown Model frames' animations by `elapsed` and runs OnAnimFinished at a sequence's end.
    void stepModels(float elapsed);
    /// Advances the playing AnimationGroups by `elapsed`, applies their animations to the parent object
    /// and fires their scripts (orig: CScriptRegionScript::OnUpdate 0x0049C350, T-0337/T-0534).
    void stepAnimations(float elapsed);
    /// Drains the world's item/bank/text events into the client's Lua events (T-0368).
    void stepItemEvents();
    void stepAnimationGroup(AnimationGroup& group, float elapsed);
    /// Steps the children of the group's current order; false while one of them still has time left.
    bool stepCurrentAnimationOrder(AnimationGroup& group, int order, float elapsed, float& spent);
    /// Resets all children and starts the first order again; false when the group has no children.
    bool loopAnimationGroup(AnimationGroup& group);
    void finishAnimationGroup(AnimationGroup& group);
    /// Returns false while the animation is waiting on its start delay; `spent` is the part of `elapsed`
    /// consumed by its delay and duration, which a group carries into its next order (T-0534).
    bool stepAnimation(Animation& animation, float elapsed, float& spent);
    void completeAnimation(Animation& animation);
    Environment m_environment;
    FrameFactory* m_frameFactory = nullptr;
    Frame* m_focus = nullptr;
    Frame* m_moving = nullptr;
    float m_moveX = 0.0f, m_moveY = 0.0f;
    /// CreateFrame and the other globals every UI has (orig table 0x00AF5848).
    void registerFrameGlobals();
    /// The video options and sound drivers both UIs register (orig: 0x0054EC00, 0x00985EA0).
    void registerOptionsApi();
    /// The character screen's functions (orig: the table at 0x00AC4378 and EnterWorld & co in 0x00AC3E00).
    void registerGlueCharacterApi();
    /// The friends list API (T-0619).
    void registerFriendsApi();
    FrameScript(ScriptVm& vm, FrameRegistry& registry) : m_vm(vm), m_registry(registry) {}
    void installMethods();

    ScriptVm& m_vm;
    FrameRegistry& m_registry;
    /// Event name -> the frames registered for it, in registration order. Non-owning: the registry owns
    /// the frames and never destroys one while the UI lives.
    std::unordered_map<std::string, std::vector<Frame*>, core::CaseInsensitiveHash, core::CaseInsensitiveEqual>
        m_eventFrames;
    /// The ScrollingMessageFrames that have had a message, for layoutMessageLogs (non-owning, as above).
    std::vector<Frame*> m_messageFrames;
    /// fireEvent's snapshots of the frames to call, one slice per nested event (see fireEvent).
    std::vector<Frame*> m_dispatch;
    /// One strata level's frames, copied before its walk so a Show/SetFrameLevel mid-handler cannot shuffle
    /// the frames still to come (T-0401); reused, so a steady update does not allocate. The parallel serials
    /// identify a frame unlinked or re-linked by a handler (0x00493E90): the old node is not called.
    std::vector<Frame*> m_updateSnapshot;
    std::vector<std::uint64_t> m_updateSerials;
};

/// IsObjectType: a frame is also a "Frame" (a CheckButton also a "Button", the model types a "Model"),
/// a Texture or FontString also a "Region".
[[nodiscard]] bool isObjectType(std::string_view type, std::string_view query);

/// The player as the gossip and quest texts' codes name it ($N, $C, $R, $G): the character's name, and its class and
/// race in its sex (ChrClasses/ChrRaces through the environment, as UnitClass("player") answers).
[[nodiscard]] QuestTextSubject questTextSubject(const FrameScript::Environment& env);

} // namespace ow::ui
