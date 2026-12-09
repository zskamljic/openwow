#pragma once
/// @file widget.hpp
/// The frame tree and the registries the XML loader fills: frame types, virtual templates, named
/// frames, plus the script side every frame and region carries (FrameScript, T-0113), their layout
/// (T-0114) and what drawing them needs: strata, levels, layers, texture coordinates and colours (T-0218).

#include "ow/core/strings.hpp"
#include "ow/ui/edit_history.hpp"
#include "ow/ui/font.hpp"
#include "ow/ui/layout.hpp"
#include "ow/ui/xml.hpp"

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ow::ui {

/// Frame types every UI can create (orig: 0x00813DF0, in this order).
inline constexpr std::array<std::string_view, 13> kBaseFrameTypes{
    "Button",      "CheckButton",           "EditBox", "Frame",      "MessageFrame", "Model",
    "ScrollFrame", "ScrollingMessageFrame", "Slider",  "SimpleHTML", "StatusBar",    "ColorSelect",
    "MovieFrame",
};
/// Added by the glue screens (orig: 0x004DB9F0).
inline constexpr std::array<std::string_view, 1> kGlueFrameTypes{"ModelFFX"};
/// Added in the game (orig: 0x00521040).
inline constexpr std::array<std::string_view, 8> kGameFrameTypes{
    "WorldFrame", "GameTooltip", "Cooldown", "Minimap", "PlayerModel", "DressUpModel", "TabardModel", "QuestPOIFrame",
};

class Frame;
class FrameRegistry;

/// The strata frames draw in, bottom first (orig: the table at 0x00A43F38; WORLD is the game's world
/// frame and cannot be set by name).
enum class FrameStrata : std::uint8_t {
    World,
    Background,
    Low,
    Medium,
    High,
    Dialog,
    Fullscreen,
    FullscreenDialog,
    Tooltip,
};
/// "BACKGROUND" ... "TOOLTIP", case-insensitive (orig: FUN_00814E40); nullopt for anything else.
[[nodiscard]] std::optional<FrameStrata> parseFrameStrata(std::string_view name);
[[nodiscard]] std::string_view frameStrataName(FrameStrata strata);

/// A frame's layers for its regions, bottom first (orig: the table at 0x00A43FC0).
enum class DrawLayer : std::uint8_t { Background, Border, Artwork, Overlay, Highlight };
inline constexpr std::size_t kDrawLayerCount = 5;
[[nodiscard]] std::optional<DrawLayer> parseDrawLayer(std::string_view name);
[[nodiscard]] std::string_view drawLayerName(DrawLayer layer);

/// How a texture is blended (alphaMode=, SetBlendMode).
enum class BlendMode : std::uint8_t { Disable, Blend, AlphaKey, Add, Mod };
[[nodiscard]] std::optional<BlendMode> parseBlendMode(std::string_view name);
[[nodiscard]] std::string_view blendModeName(BlendMode mode);

/// A colour as the client keeps it, a byte a channel: clamped to 0..1 and rounded to 1/255 (GetTextColor
/// answers 0.7804 for 0.78).
[[nodiscard]] glm::vec4 quantizeColor(glm::vec4 color);

/// What Lua sees: a frame or a region (Texture, FontString). The client's CScriptObject: its Lua table
/// holds a pointer back to it at [0] and is created on first use (orig: 0x00819880).
class ScriptObject {
public:
    ScriptObject(std::string type, std::string name, Frame* parent)
        : m_type(std::move(type)), m_name(std::move(name)), m_parent(parent) {}
    /// Drops its own anchors and every anchor relative to it, so none is left dangling.
    virtual ~ScriptObject();
    ScriptObject(const ScriptObject&) = delete;
    ScriptObject& operator=(const ScriptObject&) = delete;
    ScriptObject(ScriptObject&&) = delete;
    ScriptObject& operator=(ScriptObject&&) = delete;

    [[nodiscard]] const std::string& type() const noexcept { return m_type; }
    [[nodiscard]] const std::string& name() const noexcept { return m_name; }
    [[nodiscard]] Frame* parent() const noexcept { return m_parent; }
    [[nodiscard]] virtual bool isFrame() const noexcept { return false; }

    /// The Lua table's registry reference; 0 until FrameScript created it.
    [[nodiscard]] int luaRef() const noexcept { return m_luaRef; }
    void setLuaRef(int ref) noexcept { m_luaRef = ref; }
    /// Show()/Hide(); `hidden="true"` at load. The flag only: FrameScript::setShown also runs OnShow/OnHide.
    [[nodiscard]] bool shown() const noexcept { return m_shown; }
    void setShown(bool shown) noexcept { m_shown = shown; }
    [[nodiscard]] float alpha() const noexcept { return m_alpha; }
    void setAlpha(float alpha) noexcept { m_alpha = alpha; }
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) script state, beside shown and alpha
    Layout layout; ///< anchors, size and scale (layoutRect places it)

    /// Sets one anchor (SetPoint), replacing what that point had. The anchors are set only through these
    /// three, which keep each object's list of the objects anchored relative to it.
    void setPoint(FramePoint point, const Anchor& anchor);
    /// Moves every own anchor by (x, y) in this object's scale, leaving the relatives and points alone
    /// (the client's MoveFrame through CLayoutFrame_SetPoint, 0x0048A5F0).
    void translate(float x, float y);
    void clearPoint(FramePoint point);
    void clearPoints();
    [[nodiscard]] const std::optional<Anchor>& point(FramePoint p) const { return m_points[std::to_underlying(p)]; }
    [[nodiscard]] const AnchorPoints& points() const noexcept { return m_points; }
    [[nodiscard]] int pointCount() const;
    /// The objects with an anchor relative to this one, once per such anchor, in no particular order.
    [[nodiscard]] std::span<ScriptObject* const> dependents() const noexcept { return m_dependents; }

    /// Script handlers by name ("OnLoad"): Lua registry references, 0 = none. A frame's OnUpdate is
    /// mirrored into the registry's update lists by FrameScript::setHandler; animations use the same store.
    [[nodiscard]] int script(std::string_view name) const;
    void setScript(std::string_view name, int ref);
    [[nodiscard]] std::span<const std::pair<std::string, int>> scripts() const noexcept { return m_scripts; }

protected:
    void setParent(Frame* parent) noexcept { m_parent = parent; }

private:
    int m_luaRef = 0;
    bool m_shown = true;
    float m_alpha = 1.0f;
    std::string m_type; ///< canonical type name ("Button", "FontString")
    std::string m_name; ///< resolved ("$parent" substituted); empty when unnamed
    Frame* m_parent;
    AnchorPoints m_points;
    std::vector<ScriptObject*> m_dependents;
    std::vector<std::pair<std::string, int>> m_scripts;
};

/// How an AnimationGroup repeats (orig: the "NONE"/"REPEAT"/"BOUNCE" parsing at 0x008152A0).
enum class AnimationLoop : std::uint8_t { None, Repeat, Bounce };
[[nodiscard]] std::optional<AnimationLoop> parseAnimationLoop(std::string_view name);
[[nodiscard]] std::string_view animationLoopName(AnimationLoop loop);

/// The animation subclass, fixed when the object is created (the client's CSimpleAnimScript subclasses;
/// T-0337). Only Alpha and Scale change a region; the rest are layout-time effects in the client.
enum class AnimationKind : std::uint8_t { None, Alpha, Scale, Rotation, Translation };
[[nodiscard]] std::optional<AnimationKind> parseAnimationKind(std::string_view type);

/// The nonzero duration used by progress and end tests (T-0534).
[[nodiscard]] constexpr float effectiveDuration(float duration) noexcept { return std::max(duration, 0.000001f); }

class AnimationGroup;

/// One Animation inside an AnimationGroup (the client's CSimpleAnimScript, tables at 0x00ac1ab8). The
/// properties the XML and the Lua methods set; playback advances `elapsed` and fires the handlers through
/// FrameScript. The changed value is applied to the group's parent object (T-0337).
class Animation : public ScriptObject {
public:
    Animation(std::string_view type, std::string name, Frame* parent);

    AnimationKind kind = AnimationKind::None; ///< from the creation type, never re-parsed while playing
    float duration = 0.0f;                    ///< seconds, GetDuration/SetDuration
    float startDelay = 0.0f;                  ///< seconds before the first update, GetStartDelay/SetStartDelay
    float change = 0.0f;                      ///< Alpha: the added alpha; Translation: x/y; Scale: the added scale
    float offsetX = 0.0f, offsetY = 0.0f;
    int order = 0;                   ///< the order animations run in, GetMaxOrder reports the group's highest
    AnimationGroup* group = nullptr; ///< the group that steps it, null when played directly

    // Playback state (the client's +0x34/+0x88/+0x8d/+0x94 ...; only what Lua can observe).
    float elapsed = 0.0f;   ///< seconds into the animation, excluding the start delay
    float delayLeft = 0.0f; ///< remaining start delay
    float from = 0.0f;      ///< the parent's value when Play began (Alpha/Scale)
    bool playing = false;   ///< the client's start flag +0x34: Play/its order starting; stays set at natural end
    bool paused = false;    ///< Pause/Resume
    bool reversing = false; ///< BOUNCE: running backwards after a loop
    bool finished = false;  ///< the end was reached (IsDone), so the group's step skips it

    /// The parent value an Alpha/Scale animation starts from (the client's CSimpleAnimScript::Play).
    [[nodiscard]] float parentStartValue() const;
    /// Resets the playback fields for Play (the client's start of a child, 0x0049AD80; T-0534).
    void begin();
};

/// A named group of Animations (the client's CScriptRegionScript, tables at 0x00ac1ab8). Owns no animations:
/// they live in FrameRegistry alongside it and are kept here as non-owning pointers in creation order.
class AnimationGroup : public ScriptObject {
public:
    using ScriptObject::ScriptObject;

    AnimationLoop loop = AnimationLoop::None;
    std::vector<Animation*> animations; ///< in run order; the ones CreateAnimation/XML made on this group

    bool playing = false;
    bool paused = false;
    bool pendingFinish = false; ///< set while Stop's handlers run (the client's +0x88 flag 0x20)
    float elapsed = 0.0f;       ///< seconds since Play
    /// The order being stepped (the client's +0x90 index into its order buckets, -1 before Play).
    std::optional<int> currentOrder;
    bool reverseOrder = false; ///< BOUNCE walks the orders back (the client's +0x8d == 2)

    /// Keeps `animations` in the client's run order (the order XML/SetOrder gives) and records the
    /// back-pointer the update uses to tell a group-owned animation from one played directly.
    void addAnimation(Animation& animation);
    void removeAnimation(Animation& animation);
};

/// The first order a group steps (the client's +0x90 starting at order bucket 0, or the last in BOUNCE).
[[nodiscard]] std::optional<int> firstAnimationOrder(const AnimationGroup& group, bool reverse = false);
/// The next distinct order after `current`; null when the group is at its last one.
[[nodiscard]] std::optional<int> nextAnimationOrder(const AnimationGroup& group, int current, bool reverse = false);

/// A Texture showing a unit's portrait (SetPortraitTexture, orig: 0x006113E0). The client renders the
/// unit's model head into a 64x64 texture ("Portrait1", 0x00619580) and gives that texture to the region.
/// We have no render-to-texture, so the host draws the model straight into the region's rectangle; the
/// serial changes on each SetPortraitTexture so a new unit is copied from the world.
struct PortraitScene {
    std::uint64_t unit = 0;
    std::uint32_t serial = 0;
    float facing = 0.0f;
};

/// A Texture or FontString in a frame's <Layers> (or a button's NormalTexture, ButtonText, ...).
class Region : public ScriptObject {
public:
    using ScriptObject::ScriptObject;
    /// SetParent on a FontString or Texture (orig: Script_SetParent 0x0049CBD0's virtual +0x20): the region moves to
    /// `to`'s regions, drawn and shown with it from now on, in the layer it had. The frame it leaves keeps it as a
    /// named part (GetNormalTexture and the like) if it was one.
    void reparent(Frame& to);
    std::string text;    ///< FontString:SetText
    std::string texture; ///< Texture:SetTexture (a path), or empty
    /// SetPortraitTexture's live model, drawn by the host in place of `texture` while it is set.
    std::optional<PortraitScene> portrait;
    FontSpec font;                        ///< FontString: its font (from the font object it inherits, then its own XML)
    std::string fontObject;               ///< FontString: the font object it was set up from (GetFontObject), or empty
    DrawLayer layer = DrawLayer::Artwork; ///< <Layer level=>, SetDrawLayer
    /// Texture coordinates of the corners, as GetTexCoord answers them: upper left, lower left,
    /// upper right, lower right, each (u, v).
    std::array<float, 8> texCoord{0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f};
    /// SetVertexColor. Its alpha is the texture's alpha: the client keeps one byte for both (a texture's
    /// alpha= and the alpha of its <Color> read back from GetAlpha and GetVertexColor alike, T-0218), so
    /// set them together with setVertexColor.
    glm::vec4 vertexColor{1.0f};
    void setVertexColor(glm::vec4 color) {
        vertexColor = color;
        setAlpha(color.a);
    }
    BlendMode blend = BlendMode::Blend;
    /// A texture of one colour (a <Texture>'s <Color>, SetTexture(r, g, b, a)): GetTexture says "SolidTexture".
    std::optional<glm::vec4> solidColor;
    bool horizTile = false;
    bool vertTile = false;
    float rotation = 0.0f; ///< Texture:SetRotation, radians; kept, not drawn yet
    /// FontString:SetAlphaGradient(start, length) (orig: 0x0048D0F0, kept as shorts at +0x11C/+0x11E): the
    /// glyphs before `start` are drawn whole, the next ones fade out over the gradient (textAlphaGradient,
    /// font.hpp), the rest are hidden. A length of 0 draws the whole text.
    std::int16_t gradientStart = 0;
    std::int16_t gradientLength = 0;
    /// The client's text object as far as SetAlphaGradient sees it (CSimpleFontString +0xFC): made when the string
    /// is drawn (GlueRenderer::drawText) and dropped by SetText; `applied` is the (start, length) it took last
    /// (+0x68/+0x6C). Without it SetAlphaGradient answers 1 (measured: a hidden or not yet drawn string).
    struct GradientText {
        bool built = false;
        std::optional<std::pair<int, int>> applied;
    };
    mutable GradientText gradientText; // NOLINT(*-non-private-member-variables-in-classes) the renderer's to set
};

/// A <Font> object (CSimpleFont): a named font that FontStrings inherit or SetFontObject.
class FontObject : public ScriptObject {
public:
    explicit FontObject(std::string name) : ScriptObject("Font", std::move(name), nullptr) {}
    FontSpec spec;
};

/// A frame's backdrop (<Backdrop>, SetBackdrop): a tiled background and an edge cut from one file of eight
/// pieces (left, right, top, bottom, then the four corners), drawn as nine textures the frame owns
/// (orig: the backdrop object at frame +0x208; its regions: 0x004A2E00).
struct Backdrop {
    /// The client's default edge size, 0.1 of the normalised height (orig: 0x009ED23C), in UI units.
    static constexpr float kDefaultEdgeSize = 76.8f;
    std::string bgFile;
    std::string edgeFile;
    bool tile = false;
    float tileSize = 0.0f;
    float edgeSize = kDefaultEdgeSize;
    float insetLeft = 0.0f, insetRight = 0.0f, insetTop = 0.0f, insetBottom = 0.0f;
    BlendMode blend = BlendMode::Blend;
    glm::vec4 color{1.0f};       ///< SetBackdropColor: the background's vertex colour
    glm::vec4 borderColor{1.0f}; ///< SetBackdropBorderColor: the edge's
    /// The background, then the edges (left, right, top, bottom) and corners (top left, top right,
    /// bottom left, bottom right); null when the file is missing. Non-owning: the registry owns them.
    std::array<Region*, 9> pieces{};
};

class Frame : public ScriptObject {
public:
    Frame(std::string type, std::string name, Frame* parent) : ScriptObject(std::move(type), std::move(name), parent) {}

    [[nodiscard]] bool isFrame() const noexcept override { return true; }
    [[nodiscard]] std::span<Frame* const> children() const noexcept { return m_children; }
    [[nodiscard]] std::span<Region* const> regions() const noexcept { return m_regions; }
    void addChild(Frame& child) { m_children.push_back(&child); }
    void removeChild(Frame& child) { std::erase(m_children, &child); }
    void addRegion(Region& region) { m_regions.push_back(&region); }
    /// Takes the region out of GetRegions (and drawing); the registry still owns it.
    void removeRegion(Region& region) { std::erase(m_regions, &region); }
    /// SetParent: moves the frame under `parent` (or to the top level). False, and nothing changes,
    /// when `parent` is the frame itself or one of its descendants.
    [[nodiscard]] bool reparent(Frame* parent);

    /// Shown here and in every ancestor (the client's IsVisible).
    [[nodiscard]] bool visible() const noexcept;

    /// Its index in FrameRegistry::frames(): the order frames were made.
    [[nodiscard]] std::size_t order() const noexcept { return m_order; }
    /// The OnUpdate ref cached by FrameRegistry::setUpdating (0 = none, T-0399).
    [[nodiscard]] int onUpdateRef() const noexcept { return m_onUpdateRef; }
    /// When the frame last joined a strata level's list (0 = not linked, T-0401).
    [[nodiscard]] std::uint64_t linkSerial() const noexcept { return m_linkSerial; }

    /// RegisterEvent, in registration order; changed only through FrameScript, which keeps its event index in step.
    [[nodiscard]] const std::vector<std::string>& events() const noexcept { return m_events; }
    [[nodiscard]] std::vector<std::string>& events() noexcept { return m_events; }
    [[nodiscard]] int id() const noexcept { return m_id; }
    void setId(int id) noexcept { m_id = id; }
    /// The registry reference of the SetAttribute table; 0 = none yet.
    [[nodiscard]] int attributes() const noexcept { return m_attributes; }
    void setAttributes(int ref) noexcept { m_attributes = ref; }
    /// Buttons, edit boxes: Enable/Disable.
    [[nodiscard]] bool enabled() const noexcept { return m_enabled; }
    void setEnabled(bool enabled) noexcept { m_enabled = enabled; }
    /// Buttons and edit boxes: SetText (their own FontString is T-0114).
    [[nodiscard]] const std::string& text() const noexcept { return m_text; }
    [[nodiscard]] std::string& text() noexcept { return m_text; }
    /// Sliders, status bars.
    [[nodiscard]] float minValue() const noexcept { return m_minValue; }
    [[nodiscard]] float maxValue() const noexcept { return m_maxValue; }
    [[nodiscard]] float value() const noexcept { return m_value; }
    void setMinValue(float v) noexcept { m_minValue = v; }
    void setMaxValue(float v) noexcept { m_maxValue = v; }
    void setValue(float v) noexcept { m_value = v; }
    /// A Cooldown frame's (orig: CGCooldown, SetCooldown 0x005ECD70): when it started and how long it is, in GetTime's
    /// whole milliseconds (+0x29C, +0x2A0), how much of it each frame's step has seen gone (+0x2A4), whether that step
    /// is in the finishing star's second (+0x2A8), SetReverse (+0x2AC) and SetDrawEdge (+0x3D8). `set`: SetCooldown
    /// has been called, which loads the star and edge textures (+0x2B0, +0x3D4): nothing is drawn before.
    struct CooldownState {
        std::uint32_t startMs = 0, durationMs = 0, elapsedMs = 0;
        bool finishing = false, reverse = false, drawEdge = false, set = false;
    };
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) script state, like value
    CooldownState cooldown;
    /// A status bar's colour (<BarColor>, SetStatusBarColor): its bar texture's vertex colour, kept for a
    /// texture set after it. None: the texture's own.
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) loader and script state, like parts
    std::optional<glm::vec4> barColor;
    /// The regions a button, slider or status bar keeps by role ("NormalTexture", "ButtonText",
    /// "ThumbTexture", ...), as the XML element named them. Non-owning: the registry owns regions.
    [[nodiscard]] const std::vector<std::pair<std::string, Region*>>& parts() const noexcept { return m_parts; }
    [[nodiscard]] std::vector<std::pair<std::string, Region*>>& parts() noexcept { return m_parts; }
    [[nodiscard]] Region* part(std::string_view role) const;
    /// A button's <NormalFont style=> (or SetNormalFontObject): the font object its ButtonText uses.
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) loader and script state, like parts
    std::string normalFont;
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) loader and script state, like parts
    std::string disabledFont; ///< <DisabledFont style=> (SetDisabledFontObject): the text's font while disabled
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) loader and script state, like parts
    std::string highlightFont; ///< <HighlightFont style=>: under the mouse (not used yet)

    // NOLINTBEGIN(*-non-private-member-variables-in-classes) loader and script state, like parts
    FrameStrata strata = FrameStrata::Medium; ///< change it with setStrata, which its children follow
    int level = 0;                            ///< change it with setLevel, likewise
    bool toplevel = false;                    ///< raised over its strata when clicked
    bool clampedToScreen = false;
    /// The client's frame flags (orig: +0xB4 bit 0x100/0x200, Script_IsMovable 0x004A0850 /
    /// Script_IsResizable 0x004A09D0); XML `movable=`/`resizable=` and SetMovable/SetResizable set them.
    bool movable = false;
    bool resizable = false;
    /// XML `protected="true"` (orig: 0x00489690 sets the object flag bit 0x10000 that
    /// Script_IsProtected 0x0049CAD0 reads through FUN_00489BB0).
    bool protectedState = false;
    std::array<float, 4> hitRectInsets{}; ///< left, right, top, bottom
    std::optional<Backdrop> backdrop;     ///< set through FrameScript::setBackdrop, which makes its pieces
    bool pushed = false;                  ///< a button's SetButtonState("PUSHED")
    bool highlightLocked = false;         ///< LockHighlight: its HIGHLIGHT layer shows without the mouse
    bool mouseEnabled = false;            ///< enableMouse=, EnableMouse; buttons and edit boxes start with it
    bool keyboardEnabled = false;         ///< enableKeyboard=, EnableKeyboard: OnKeyDown without an edit box's focus
    bool hovered = false;                 ///< the frame under the mouse (InputRouter): a button's HighlightFont
    /// RegisterForClicks: the mouse buttons (bit 0 left, 1 right, 2 middle, 3 Button4, 4 Button5) whose
    /// release (clickUp) or press (clickDown) clicks a button; "LeftButtonUp" by default.
    std::uint8_t clickUp = 1;
    std::uint8_t clickDown = 0;
    /// RegisterForDrag: the buttons (same bit order as RegisterForClicks) whose press arms a drag
    /// (orig: CSimpleFrame +0x118, 0x0048FC30). The press is remembered at dragX/dragY (+0x128/+0x12C);
    /// 0x0048F950 starts the drag once the mouse has moved more than 0.01 UI units from it.
    std::uint8_t dragMask = 0;
    bool dragArmed = false, dragging = false;
    float dragX = 0.0f, dragY = 0.0f;
    /// An edit box's own state (orig: CSimpleEditBox). `text` is its text; its FontString shows it.
    struct EditBox {
        std::size_t cursor = 0; ///< a byte offset into the text, at a character's start
        /// The selected bytes [selStart, selEnd), none when equal (orig: +0x2E4, +0x2E8; the client keeps 0, 0 for
        /// none). The cursor sits at one end; Shift with a move extends it (0x009631A0), HighlightText sets it.
        std::size_t selStart = 0, selEnd = 0;
        bool password = false;             ///< password=, SetPassword: shown as one '*' per character
        bool numeric = false;              ///< numeric=, SetNumeric: digits only
        bool autoFocus = true;             ///< autoFocus=, SetAutoFocus
        int maxLetters = 0;                ///< letters=, SetMaxLetters: characters, 0 = no limit
        int maxBytes = 0;                  ///< SetMaxBytes: bytes, 0 = no limit
        std::array<float, 4> textInsets{}; ///< <TextInsets>, SetTextInsets: left, right, top, bottom
        float blink = 0.0f;                ///< seconds into the cursor's blink
        /// Pixels the shown text is scrolled left so the cursor stays inside the box (orig: the visible range
        /// at CSimpleEditBox+0x2D0/+0x2D4, 0x009649d0). The renderer sets it, and the text rect it belongs to,
        /// when it knows the resolved width; the caret is clipped to that rect.
        float scrollPixels = 0.0f;
        float visibleLeft = 0.0f, visibleRight = 0.0f;
        bool multiLine = false; ///< multiLine=, SetMultiLine: Up and Down move between lines (flag 2)
        /// ignoreArrows=, SetAltArrowKeyMode (flag 0x10): the arrow keys work in the box only with Alt held;
        /// without, they go on to the key bindings (orig: the edit box's key handler 0x00967760).
        bool ignoreArrows = false;
        EditHistory history; ///< historyLines=, SetHistoryLines, AddHistoryLine
    } edit;
    /// A SimpleHTML frame's own state (orig: CSimpleHTML, constructor 0x0096C820). Its text becomes one FontString
    /// per block (FrameScript::setHtml).
    struct Html {
        /// The styles' fonts: P (and plain text), H1, H2, H3. <FontString>, <FontStringHeader1..3> and font= set
        /// them; a style without a font file takes P's.
        std::array<FontSpec, 4> fonts{};
        std::array<std::string, 4> fontObjects{};   ///< the font object each style's font came from, or empty
        std::string hyperlinkFormat = "|H%s|h%s|h"; ///< hyperlinkFormat=, SetHyperlinkFormat: <A href> -> text
        std::vector<Region*> content;               ///< the regions the text made, in order (the registry owns them)
    } html;
    /// A Model frame's scene (orig: CSimpleModel; its XML 0x0095F800, its Lua 0x00960530..0x009614B0). The
    /// host draws the model through its camera in the frame's rectangle (the glue screens' backgrounds).
    struct ModelScene {
        std::string file;            ///< file=, SetModel: the M2 path as given; empty: no model
        std::array<float, 6> box{};  ///< the model's M2 header box (min xyz, max xyz)
        std::size_t cameraCount = 0; ///< the cameras the model has
        int camera = -1;             ///< SetCamera: the model's camera to look through; -1 none
        int sequence = 0;            ///< SetSequence: an animation id, 0..505 (SetSequenceTime: any)
        /// Where the sequence is, in ms: SetSequence starts it at 0, SetSequenceTime at its time; FrameScript::update
        /// advances it while the frame is shown (orig: CSimpleModel's OnLayerUpdate 0x00960280 -> 0x0081C9C0).
        double timeMs = 0.0;
        /// Bumped by each SetSequence/SetSequenceTime: the client starts the animation again even when the id is
        /// the same (CM2Model_SetAnimation), so the host restarts it on a new serial.
        std::uint32_t sequenceSerial = 0;
        /// The model's animation ids, each with its first sequence's length in ms (FrameScript::ModelInfo).
        std::vector<std::pair<std::uint16_t, std::uint32_t>> sequences;
        /// ReplaceIconTexture: the image the model's texture type 14 (the item icon) shows; empty: the model's
        /// own (orig: 0x00960320 -> CM2Model_ReplaceTexture 0x00825260). A new model starts without it.
        std::string iconTexture;
        /// The length of the sequence playing, in ms: its id's first sequence; 0 when the model has none.
        [[nodiscard]] std::uint32_t sequenceDuration() const noexcept {
            for (const auto& [id, duration] : sequences) {
                if (std::cmp_equal(id, sequence)) {
                    return duration;
                }
            }
            return 0;
        }
        float scale = 1.0f;                ///< scale=, SetModelScale
        bool fog = false;                  ///< <FogColor>, SetFogColor; ClearFog clears it (orig: flag 1 at +0x330)
        glm::vec4 fogColor{0, 0, 0, 1.0f}; ///< a byte a channel
        float fogNear = 0.0f, fogFar = 0.0f;
        float glow = 0.0f;   ///< glow=, SetGlow
        float facing = 0.0f; ///< PlayerModel:SetRotation, radians
        /// PlayerModel:SetUnit's unit (orig: +0x368; 0 none). The client copies the unit's model when SetUnit or
        /// RefreshUnit finds the unit (0x005977E0 -> 0x005975E0) and shows that copy until the next one: each copy
        /// is a new `unitSerial`, which the host takes as the moment to look at the unit again.
        std::uint64_t unit = 0;
        std::uint32_t unitSerial = 0;
        /// DressUpModel's own TryOn/Dress/Undress change only this copy's worn items (orig: Script_TryOn
        /// 0x00598830 -> 0x005980D0, Script_Dress 0x00597ED0, Script_Undress 0x00597E90 -> 0x00597BA0). Indexed
        /// by equipment slot (PLAYER_VISIBLE_ITEM_n order): no value keeps the item the copied unit has, 0 removes
        /// it, another is the item entry to wear. Dress clears them; Undress sets the component and hand slots
        /// to 0. `dressSerial` tells the host to copy the unit again with this override.
        std::array<std::optional<std::uint32_t>, 19> dressItems{};
        std::uint32_t dressSerial = 0;
        /// A light of a ModelFFX light set (orig: a CGxLight; AddLight's parse 0x00960A10). Colours are times
        /// their intensity, each channel first clamped to 0..1 and kept as a byte.
        struct Light {
            bool enabled = false;
            bool omni = false;         ///< a point light; openwow lights with directional ones only
            glm::vec3 direction{0.0f}; ///< the way it shines (an omni light's numbers kept here too)
            glm::vec3 ambient{0.0f};
            glm::vec3 diffuse{0.0f};
        };
        /// One of the six sets (orig: 0x1C0 bytes from frame +0x368): up to four lights; `added` once one was,
        /// and then the set replaces the model's own lights (GlueParent.lua's SetLighting).
        struct LightSet {
            std::array<Light, 4> lights{};
            std::size_t count = 0;
            bool added = false;
        };
        /// Background, character, pet; each live then ghost (AddLight's index 0 or not).
        enum class LightSetId : std::uint8_t { Background, BackgroundGhost, Character, CharacterGhost, Pet, PetGhost };
        std::array<LightSet, 6> lights{};
        [[nodiscard]] const LightSet& lightSet(LightSetId which) const { return lights.at(std::to_underlying(which)); }
    } model;
    /// GameTooltip (orig: CGTooltip, docs/re/tooltip.md): SetOwner's frame (a non-owning observer), its anchor
    /// and offsets, SetPadding, and its lines: the TextLeftN/TextRightN FontStrings it found after its XML (orig:
    /// 0x0061FB30) or made since, the first numLines in use.
    struct Tooltip {
        Frame* owner = nullptr;
        std::string anchor = "ANCHOR_LEFT";
        float offsetX = 0.0f, offsetY = 0.0f;
        float padding = 0.0f;
        float minWidth = 0.0f; ///< SetMinimumWidth
        struct Line {
            Region* left = nullptr; ///< the registry owns both
            Region* right = nullptr;
            bool wrap = false; ///< wraps at the tooltip's width (AddLine's wrap; a double line never does)
        };
        std::vector<Line> lines;
        bool linesBound = false;
        std::size_t numLines = 0;
        /// What the content setters showed, for GetUnit/GetItem/GetSpell: none is 0 / empty.
        std::uint64_t unit = 0;
        std::string unitToken;
        std::string itemName, itemLink;
        std::uint32_t spellId = 0;
    } tooltip;
    /// A ScrollingMessageFrame's own state (orig: CSimpleMessageScrollFrame; its XML 0x0096AC50, its Lua table
    /// 0x00B2CEE0, AddMessage 0x0096A9F0, the line layout 0x00969FA0). The defaults are the original's (measured,
    /// T-0329): 8 lines kept, fading after 10 s over 3 s, new lines at the bottom, CENTER, no font.
    struct MessageLog {
        struct Message {
            std::string text;
            glm::vec4 color{1.0f};
            int typeId = 0, accessId = 0, extraData = 0;
            double added = 0.0;          ///< the steady clock's seconds when it came
            float height = 0.0f;         ///< its text's height wrapped to `measuredWidth` (a line spacing apart)
            float measuredWidth = -1.0f; ///< the width `height` is for; < 0: not measured yet
        };
        std::deque<Message> messages; ///< oldest first, at most maxLines
        std::size_t maxLines = 8;
        float timeVisible = 10.0f, fadeDuration = 3.0f;
        bool fading = true;
        bool insertTop = false; ///< insertMode="TOP" (orig: +0x324 0): the newest at the top
        bool indented = false;  ///< indented=, SetIndentedWordWrap (kept; wrapped lines are not indented yet)
        bool hyperlinks = true; ///< SetHyperlinksEnabled
        std::size_t scroll = 0; ///< messages scrolled up from the newest, 0..size-1
        std::size_t shown = 0;  ///< GetNumLinesDisplayed: the messages the last layout placed
        int currentLine = -1;   ///< GetCurrentLine: the newest message's slot in the client's ring of maxLines
        bool atBottom = true;   ///< the last layout of a drawn frame showed the newest: AddMessage follows it
        bool drawn = false;     ///< laid out for drawing once (layoutMessageLogs); before it counts as at the bottom
        FontSpec font;          ///< <FontString>, SetFont, SetFontObject: every line's font
        std::string fontObject; ///< the font object it came from, or empty
        std::array<float, 4> insets{}; ///< <TextInsets>: left, right, top, bottom
        std::vector<Region*> lines;    ///< the FontStrings showing the messages, the bottom one first (the registry
                                       ///< owns them; orig: +0x324, count +0x320)
    } messageLog;
    Frame* scrollChild = nullptr; ///< ScrollFrame: <ScrollChild>, SetScrollChild (non-owning)
    /// A ScrollFrame's own state (orig: CSimpleScrollFrame; child +0x2A0, ranges +0x2A4/+0x2A8, offsets
    /// +0x2AC/+0x2B0, dirty flag +0x29C). Ranges and offsets are in UI units, as the Lua getters answer them
    /// (the client divides its screen units by 0x009E300C = 1024 and the frame scale +0x7C).
    struct ScrollFrame {
        float horizontalRange = 0.0f;
        float verticalRange = 0.0f;
        float horizontalOffset = 0.0f;
        float verticalOffset = 0.0f;
        bool rangeDirty = true; ///< UpdateScrollChildRect (0x009727B0) sets this; the layer update consumes it
    };
    // NOLINTNEXTLINE(*-non-private-member-variables-in-classes) script state, like messageLog
    ScrollFrame scrollFrame;
    std::array<float, 4> clampInsets{}; ///< SetClampRectInsets: left, right, top, bottom
    bool ignoreDepth = false;           ///< IgnoreDepth: stereo depth (not drawn)
    float depth = 0.0f;                 ///< SetDepth
    // NOLINTEND(*-non-private-member-variables-in-classes)

    /// Show/Hide on a frame (the Lua method goes through FrameScript::setShown, which fires the scripts).
    /// Keeps the frame's place in the strata level's update list in step with its visibility (T-0401).
    /// Named differently from ScriptObject::setShown, which only changes the flag.
    void setShownAndLink(bool shown) noexcept;
    /// SetFrameStrata: this frame and every child (orig: 0x00491020).
    void setStrata(FrameStrata to);
    /// SetFrameLevel (orig: 0x004910A0): below 0 is 0 and a rise is at most 128 at a time; with
    /// `children`, the children in the same strata move by as much, and theirs in turn.
    void setLevel(int to, bool children = true);

private:
    std::vector<std::string> m_events;
    int m_id = 0;
    int m_attributes = 0;
    bool m_enabled = true;
    std::string m_text;
    float m_minValue = 0, m_maxValue = 0, m_value = 0;
    std::vector<std::pair<std::string, Region*>> m_parts;
    std::vector<Frame*> m_children;
    std::vector<Region*> m_regions;
    std::size_t m_order = 0;
    // T-0401: the frame's place in the level list CSimpleTop's update walks. `m_linkSerial` is 0 while
    // hidden; each (re)link (show, SetFrameStrata, SetFrameLevel) takes a new one, as the client's tail
    // append (orig: 0x00495DE0 -> 0x006DED60).
    FrameRegistry* m_registry = nullptr;
    std::uint64_t m_linkSerial = 0;
    FrameStrata m_linkedStrata = FrameStrata::Medium;
    int m_linkedLevel = 0;
    int m_onUpdateRef = 0; ///< cached OnUpdate ref, so update never scans the script list (T-0399)

    friend class FrameRegistry; // sets m_order and the update-list state
};

// The frame an object is, or null: a downcast checked by isFrame (the UI objects carry no RTTI use).
[[nodiscard]] inline Frame* asFrame(ScriptObject* object) noexcept {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast) checked by isFrame just before
    return object != nullptr && object->isFrame() ? static_cast<Frame*>(object) : nullptr;
}

/// A `virtual="true"` node, kept for `inherits`.
struct Template {
    const XmlNode* node = nullptr;
    bool inUse = false; ///< recursion guard while being applied (the client's entry+0x20)
};

class FrameRegistry {
public:
    explicit FrameRegistry(std::span<const std::string_view> extraTypes = {});

    /// The registered spelling of a frame type (case-insensitive), or empty if unknown.
    [[nodiscard]] std::string_view frameType(std::string_view type) const;

    Frame& createFrame(std::string_view type, std::string name, Frame* parent);
    [[nodiscard]] Frame* findFrame(std::string_view name) const;
    [[nodiscard]] std::span<const std::unique_ptr<Frame>> frames() const noexcept { return m_frames; }
    /// The frames with an OnUpdate handler, in the order they were made (Frame::order()). T-0401 keeps it
    /// for script bookkeeping; the update itself walks the strata/level lists below.
    [[nodiscard]] std::span<Frame* const> updating() const noexcept { return m_updating; }
    /// `ref` is the OnUpdate Lua ref, 0 when the handler was cleared; cached on the frame and mirrored into
    /// its level's list. FrameScript::setHandler keeps it.
    void setUpdating(Frame& frame, int ref);
    /// The frames with a cached OnUpdate ref, by strata and level, in the order they joined that level. This
    /// is the client's CSimpleTop walk (orig: 0x00495320 -> 0x00494A10; T-0401). Vectors grow with the level.
    using UpdateLevels = std::array<std::vector<std::vector<Frame*>>, 9>;
    [[nodiscard]] const UpdateLevels& updateLevels() const noexcept { return m_updateLevels; }
    /// Assigns join serials from the initial state once; later changes maintain the lists where they happen.
    void prepareUpdateLists();
    /// Re-evaluates a frame's visibility and strata/level after a Show/Hide/SetFrameStrata/SetFrameLevel.
    void updateFrameLink(Frame& frame);
    /// Snapshot one level before walking it. A frame linked while the walk runs goes to the list's tail and
    /// waits for the next update; a handler set on an already-linked frame later in the level joins this walk.
    /// The parallel serials let the walker skip a frame unlinked or re-linked mid-walk (0x00493E90).
    void beginUpdateWalk(std::size_t strata, std::size_t level, std::vector<Frame*>& snapshot,
                         std::vector<std::uint64_t>& serials);
    void setUpdateWalkPosition(std::uint64_t serial) noexcept;
    void endUpdateWalk() noexcept;
    /// The Cooldown frames, in the order they were made: FrameScript::update steps the shown ones each frame.
    [[nodiscard]] std::span<Frame* const> cooldowns() const noexcept { return m_cooldowns; }
    /// The Model frames (Model, ModelFFX, PlayerModel, DressUpModel, TabardModel), in the order they were made:
    /// FrameScript::update advances the shown ones' animations.
    [[nodiscard]] std::span<Frame* const> models() const noexcept { return m_models; }

    /// A Texture or FontString owned by `parent`.
    Region& createRegion(std::string_view type, std::string name, Frame& parent);
    /// A named animation (Alpha, AnimationGroup, ...): an Animation/AnimationGroup with the client's type
    /// name, bound to Lua by FrameScript::bind (T-0362/T-0337).
    ScriptObject& createScriptObject(std::string_view type, std::string name, Frame& parent);
    /// All animations, in creation order: FrameScript::update steps the groups among them.
    [[nodiscard]] std::span<const std::unique_ptr<ScriptObject>> animations() const noexcept { return m_animations; }
    /// Destroys a region after its Lua table has been invalidated by FrameScript.
    void destroyRegion(Region& region);
    [[nodiscard]] std::span<const std::unique_ptr<Region>> regions() const noexcept { return m_regions; }

    /// A <Font> object; a later one of the same name replaces it in the name lookup.
    FontObject& createFont(std::string name);
    [[nodiscard]] FontObject* findFont(std::string_view name) const;

    /// False when a template of that name exists already.
    bool addTemplate(std::string_view name, const XmlNode& node);
    [[nodiscard]] Template* findTemplate(std::string_view name);
    [[nodiscard]] std::size_t templateCount() const noexcept { return m_templates.size(); }

    /// Keeps a parsed document alive for as long as templates point into it.
    const XmlNode& keep(XmlNode document);

private:
    template <typename T>
    using NameMap = std::unordered_map<std::string, T, core::CaseInsensitiveHash, core::CaseInsensitiveEqual>;

    void insertHandler(Frame& frame, bool includeActiveWalk);
    void removeHandler(const Frame& frame);

    std::vector<std::string_view> m_types;
    std::vector<std::unique_ptr<Frame>> m_frames;
    std::vector<Frame*> m_updating;  ///< sorted by Frame::order; non-owning (frames live as long as the registry)
    std::vector<Frame*> m_cooldowns; ///< sorted by Frame::order; non-owning
    std::vector<Frame*> m_models;    ///< sorted by Frame::order; non-owning
    UpdateLevels m_updateLevels;     ///< by strata/level; non-owning, sorted by Frame::linkSerial()
    std::uint64_t m_linkSerial = 0;
    bool m_updateListsReady = false;
    struct UpdateWalk {
        std::vector<Frame*>* snapshot = nullptr;
        std::vector<std::uint64_t>* serials = nullptr;
        FrameStrata strata = FrameStrata::World;
        int level = 0;
        std::uint64_t startSerial = 0, currentSerial = 0;
        bool active = false;
    } m_updateWalk;
    std::vector<std::unique_ptr<Region>> m_regions;
    std::vector<std::unique_ptr<ScriptObject>> m_animations;
    std::vector<std::unique_ptr<FontObject>> m_fonts;
    NameMap<FontObject*> m_namedFonts;
    NameMap<Frame*> m_named;
    NameMap<Template> m_templates;
    std::vector<std::unique_ptr<XmlNode>> m_documents;
};

/// Cuts a backdrop's background and edges for the frame's size in UI units, as the client does when a
/// shown frame is sized (the corners never change).
void updateBackdropCoords(Frame& frame, float width, float height);

/// `$parent` at the start of a name becomes the name of the nearest named ancestor (orig:
/// 0x0048B540): case-insensitive, prefix only, and an empty string when no ancestor has a name.
[[nodiscard]] std::string resolveParentName(std::string_view name, const Frame* parent);

} // namespace ow::ui
