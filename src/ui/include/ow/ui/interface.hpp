#pragma once
// One interface the way the client runs it - the glue screens or the game's: the frame registry, the Lua
// VM, the script side, the fonts its text is measured with and the XML loader, wired to the game data
// (a texture's size from its BLP header, fonts from the archives). owtool's `ui load` and the app's
// glue screen both start here.
//
//   auto ui = Interface::create(fs, {.screenWidth = 1228.8f, .screenHeight = 768.0f, .pixelHeight = 1200});
//   LoadLog log;
//   (*ui)->load("Interface\\GlueXML\\GlueXML.toc", log);
//   (*ui)->startGlue("login");                  // FRAMES_LOADED, then SET_GLUE_SCREEN login
//   const DrawList& list = (*ui)->layout();     // what to draw this frame

#include "ow/core/cvar.hpp"
#include "ow/ui/addons.hpp"
#include "ow/ui/bindings.hpp"
#include "ow/ui/font.hpp"
#include "ow/ui/frame_draw.hpp"
#include "ow/ui/frame_script.hpp"
#include "ow/ui/frame_xml.hpp"
#include "ow/ui/script_vm.hpp"
#include "ow/ui/widget.hpp"

#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ow::vfs {
class FileSystem;
}

namespace ow::ui {

// Where the game UI keeps the character's add-on states (AddOns.txt) and the add-ons' saved variables: the client's
// WTF\Account\<ACCOUNT>\[<realm>\<character>\] files, under `wtf` (openwow's own WTF directory, never the client's).
// No `wtf`: nothing is read or written, every add-on starts in its DefaultState (tests, automated runs).
// `installed`: the add-ons on disk beside the client (Interface\AddOns) are scanned too, as the client always does;
// off, only the archives' (the stock UI tests and test scripts run on, whatever the player installed).
struct AddOnFiles {
    std::filesystem::path wtf;
    std::string account, realm, character;
    bool installed = false;
};

struct InterfaceOptions {
    bool game = false;           // the game's frame types (FrameXML), else the glue screens' (GlueXML)
    float screenWidth = 1024.0f; // UI units (GetScreenWidth); the height is 768 at any window size
    float screenHeight = 768.0f;
    std::optional<float> pixelHeight; // the window's height in pixels, which fonts are measured at; none: one
                                      // pixel per UI unit
    int debugLevel = 0;               // FrameXML_Debug
    // The client's one CVar registry, shared by the glue and game UIs and saved to WTF/Config.wtf; must outlive
    // the interface. None: the interface keeps its own, the client's CVars at their defaults (tests, tools).
    core::CVarRegistry* cvars = nullptr;
    AddOnFiles addOnFiles{}; // the game UI's
};

// The game UI's scale, which the client gives UIParent (orig: 0x005240E0, at CGGameUI::Initialize and on every
// window resize). `useUiScale` on: the `uiScale` CVar, narrowed on a window taller than 4:3, used when it is at
// least 0.64; otherwise (and with it off, 0x0051FB80) 1 up to 768 pixels high, 768 / height above, narrowed
// alike and never below 0.9. `aspect`: the window's width over its height with the `widescreen` CVar on
// (gxResolution's, 0x0050F7C0), else 4:3. docs/re/ui.md "The UI's scale".
struct UiScale {
    float scale = 1.0f;
    bool fromCVar = false; // uiScale was used (the client then skips DISPLAY_SIZE_CHANGED)
};
[[nodiscard]] UiScale gameUiScale(bool useUiScale, float uiScale, float aspect, float pixelHeight);

class Interface {
    struct Token { // only create() makes one
        explicit Token() = default;
    };

public:
    // `fs` is a non-owning observer and must outlive the interface.
    static std::expected<std::unique_ptr<Interface>, std::string> create(const vfs::FileSystem& fs,
                                                                         InterfaceOptions options);
    Interface(Token token, const vfs::FileSystem& fs, InterfaceOptions options, ScriptVm vm);
    ~Interface();
    Interface(const Interface&) = delete;
    Interface& operator=(const Interface&) = delete;
    Interface(Interface&&) = delete;
    Interface& operator=(Interface&&) = delete;

    // Loads a TOC and everything it lists (FrameXmlLoader::loadToc).
    bool load(std::string_view toc, LoadLog& log);
    // What the client does once the glue screens are loaded: FRAMES_LOADED (glue event 22; GlueParent
    // localises its frames then), then SET_GLUE_SCREEN with the first screen ("login").
    void startGlue(std::string_view screen);

    // What the client does once the game UI is loaded and the player is in the world: VARIABLES_LOADED,
    // UIParent's scale (gameUiScale; GetScreenWidth/Height answer in UIParent's units from then on),
    // PLAYER_LOGIN, PLAYER_ENTERING_WORLD (orig: CGGameUI::Initialize 0x0052A980).
    void enterWorld();
    // The window was resized (orig: CSimpleTop's resize handler 0x004955E0): the screen is `screenWidth` UI units
    // wide (still 768 high) and `pixelHeight` pixels high. The game UI, once in the world, sets UIParent's scale
    // again and fires its events as enterWorld does (CGGameUI_UpdateUiScale 0x005240E0); the glue screens only
    // give GlueParent scale 1 again (0x004D8860), which it has, and fire nothing. The host rasterises the fonts
    // again at the new pixelsPerUnit (GlueRenderer::clearFonts).
    void resize(float screenWidth, float pixelHeight);
    // The add-ons that load at start (orig 0x005F84A0): enterWorld's first step for the game UI.
    void loadStartupAddOns();
    // LoadAddOn: loads Interface\AddOns\<name>\<name>.toc into addOnLog(); "" or why it did not ("DISABLED",
    // "DEP_MISSING", ...; addOnReasonText).
    std::string loadAddOn(std::string_view name);
    // The add-ons the game UI found (the client's disk, then the archives) and their states.
    [[nodiscard]] AddOnCatalog& addOns() { return m_addOns; }
    // What the client writes as the game UI shuts down (orig: CGGameUI_Shutdown 0x00528F00): each loaded add-on's
    // saved variables (0x005F5620) and the character's AddOns.txt when it changed (0x005F76A0). Nothing without
    // AddOnFiles::wtf. Call once, before the interface goes.
    void saveAddOns();
    // What the add-ons loaded since the UI was (LoadAddOn) wrote to FrameXML.log, after the load's own block.
    [[nodiscard]] const LoadLog& addOnLog() const { return m_addOnLog; }
    // The key bindings (bindings.hpp): Bindings.xml's commands and WTF\DefaultBindings.wtf's keys, as
    // CGGameUI::Initialize loads them after FrameXML.toc. False when Bindings.xml is missing or no XML.
    bool loadBindings();
    // A key (named as bindings.hpp says) went down or up and no frame took it: runs the command it is bound to
    // with `keystate` "down" or "up" (the up only for a runOnUp command), when `wanted` accepts the command's name.
    // True when a command ran. orig: the WorldFrame's key handler -> the binding's script (RunBinding 0x0055FAD0).
    bool runBinding(std::string_view key, bool down, bool (*wanted)(std::string_view command));
    [[nodiscard]] const Bindings& bindings() const { return m_bindings; }
    // The client's CVars: the host's (InterfaceOptions::cvars), else the interface's own at their defaults.
    [[nodiscard]] core::CVarRegistry& cvars() { return *m_cvars; }

    // Lays the shown frames out for drawing (DrawList::collect) and returns what to draw.
    const DrawList& layout(const Frame* highlighted = nullptr);

    [[nodiscard]] FrameRegistry& registry() { return m_registry; }
    [[nodiscard]] FrameScript& script() { return *m_script; }
    [[nodiscard]] ScriptVm& vm() { return m_vm; }
    [[nodiscard]] FontMeasure& fonts() { return m_fonts; }
    [[nodiscard]] const FontMeasure::FileReader& reader() const { return m_reader; }
    [[nodiscard]] Screen screen() const;
    [[nodiscard]] float pixelsPerUnit() const { return m_pixelsPerUnit; }

private:
    const vfs::FileSystem* m_fs;   // never null
    core::CVarRegistry m_ownCVars; // when the host has none; before the script, which points at it
    core::CVarRegistry* m_cvars;   // never null: the host's or m_ownCVars
    FontMeasure::FileReader m_reader;
    FrameRegistry m_registry;
    ScriptVm m_vm;
    FontMeasure m_fonts;
    // After the registry and the VM it points into, so it goes first.
    std::unique_ptr<FrameScript> m_script;
    std::unique_ptr<FrameXmlLoader> m_loader;
    DrawList m_drawList;
    Bindings m_bindings;
    LoadLog m_addOnLog;
    AddOnCatalog m_addOns;
    AddOnFiles m_addOnFiles;
    // orig: 0x005F8F50, the add-ons on disk and in the archives; then the character's AddOns.txt (0x005F91E0).
    void scanAddOns();
    void loadAddOnStates(); // AddOns.txt (orig: 0x005F91E0); ResetDisabledAddOns too
    // orig: 0x005F80B0. True when it is loaded (now or before).
    bool loadAddOnNow(std::string_view name, bool ignoreLoadOnDemand, LoadLog& log);
    // orig: 0x00818C40. Runs a saved-variables file in a table of its own and copies its string keys to _G.
    void loadSavedVariables(const std::filesystem::path& file, std::string_view chunkName, LoadLog& log);
    [[nodiscard]] std::filesystem::path accountDir() const;   // WTF\Account\<ACCOUNT>
    [[nodiscard]] std::filesystem::path characterDir() const; // ...\<realm>\<character>
    // UIParent's scale from the window and the CVars, and its events (orig: 0x005240E0).
    void applyUiScale();

    int m_debugLevel = 0;
    float m_pixelsPerUnit = 1.0f;
    bool m_inWorld = false; // enterWorld() ran: a resize sets UIParent's scale again
};

} // namespace ow::ui
