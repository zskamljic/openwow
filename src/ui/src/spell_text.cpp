/// @file spell_text.cpp
/// Spell description tokens (spell_text.hpp, T-0333).

#include "ow/ui/spell_text.hpp"

#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <format>
#include <optional>

namespace ow::ui {

namespace {

using db::schema::Spell;

// A value a token stands for: one number, or a range when the effect rolls.
struct Value {
    double min = 0.0, max = 0.0;
    bool text = false; // a duration and the like: `words` instead of a number
    std::string words;

    static Value num(double v) { return Value{.min = v, .max = v, .text = false, .words = {}}; }
    static Value range(double mn, double mx) { return Value{.min = mn, .max = mx, .text = false, .words = {}}; }
    static Value str(std::string s) { return Value{.min = 0.0, .max = 0.0, .text = true, .words = std::move(s)}; }
};

std::string number(double v) {
    const double rounded = std::round(v);
    if (std::abs(v - rounded) < 1e-6) {
        return std::format("{}", static_cast<long long>(rounded));
    }
    std::string s = std::format("{:.2f}", v);
    while (s.back() == '0') {
        s.pop_back();
    }
    if (s.back() == '.') {
        s.pop_back();
    }
    return s;
}

std::string show(const Value& v) {
    if (v.text) {
        return v.words;
    }
    const double lo = std::abs(v.min);
    const double hi = std::abs(v.max);
    if (std::abs(lo - hi) < 1e-6) {
        return number(lo);
    }
    return std::format("{} to {}", number(std::min(lo, hi)), number(std::max(lo, hi)));
}

class Formatter {
public:
    Formatter(const db::Database& db, SpellTextContext context) : m_db(&db), m_context(std::move(context)) {
        if (auto t = db.table<Spell>()) {
            m_spells = &t->get();
        }
    }

    // NOLINTNEXTLINE(misc-no-recursion) through $?[...] and $<var>: each level consumes text, variables stop at 16
    std::string run(std::uint32_t spellId, std::string_view text) {
        std::string out;
        std::size_t i = 0;
        while (i < text.size()) {
            const char c = text[i];
            if (c != '$' || i + 1 >= text.size()) {
                out += c;
                ++i;
                continue;
            }
            std::size_t at = i + 1;
            if (auto piece = token(spellId, text, at)) {
                out += *piece;
                i = at;
            } else {
                out += c; // not a token: as written
                ++i;
            }
        }
        return out;
    }

private:
    [[nodiscard]] std::optional<db::RecordView> row(std::uint32_t id) const {
        return m_spells != nullptr ? m_spells->find(id) : std::nullopt;
    }

    // An effect's points at the caster's level (orig: base + 1 .. base + die sides, plus points per level above the
    // spell's level, up to its max level).
    [[nodiscard]] Value effectPoints(std::uint32_t id, int effect) const {
        const auto r = row(id);
        if (!r || effect < 0 || effect > 2) {
            return {};
        }
        const auto e = static_cast<std::size_t>(effect) * 4;
        const int base = r->getInt32(Spell::kEffectBasePoints0 + e);
        const int die = r->getInt32(Spell::kEffectDieSides0 + e);
        const float perLevel = r->getFloat(Spell::kEffectRealPointsPerLevel0 + e);
        int level = m_context.level;
        const int maxLevel = r->getInt32(Spell::kMaxLevel);
        if (maxLevel > 0) {
            level = std::min(level, maxLevel);
        }
        const int over = std::max(level - r->getInt32(Spell::kSpellLevel), 0);
        const double bonus = std::floor(perLevel * static_cast<float>(over));
        const double lo = base + (die > 0 ? 1 : 0) + bonus;
        const double hi = base + std::max(die, die > 0 ? 1 : 0) + bonus;
        return Value::range(lo, hi);
    }

    // $<name> (orig data: SpellDescriptionVariables.dbc, "$name=definition" lines): the definition formatted for
    // the spell, a number when it is one.
    // NOLINTNEXTLINE(misc-no-recursion) nested variables bounded by depth check
    [[nodiscard]] std::optional<Value> variable(std::uint32_t id, std::string_view name) const {
        const auto r = row(id);
        const auto table = m_db->table<db::schema::SpellDescriptionVariables>();
        const auto vars =
            r && table ? table->get().find(r->getUInt32(Spell::kSpellDescriptionVariableId)) : std::nullopt;
        if (!vars || m_depth > 16) { // the variables name each other (arctic5 -> arctic4 -> ...)
            return std::nullopt;
        }
        // One definition a line; the lines end in CR LF, written either as the characters or as "\\r\\n".
        std::string all(vars->getString(db::schema::SpellDescriptionVariables::kVariables));
        for (const std::string_view escaped : {"\\r", "\\n"}) {
            for (std::size_t at = all.find(escaped); at != std::string::npos; at = all.find(escaped, at)) {
                all.replace(at, 2, "\n");
            }
        }
        std::ranges::replace(all, '\r', '\n');
        const std::string key = std::format("${}=", name);
        std::string_view definition;
        for (std::size_t start = 0; start < all.size();) {
            const std::size_t end = std::min(all.find('\n', start), all.size());
            const std::string_view line = std::string_view(all).substr(start, end - start);
            if (line.starts_with(key)) {
                definition = line.substr(key.size());
                break;
            }
            start = end + 1;
        }
        if (definition.empty()) {
            return std::nullopt;
        }
        Formatter inner(*m_db, m_context);
        inner.m_depth = m_depth + 1;
        const std::string text = inner.run(id, definition);
        char* stop = nullptr;
        const double v = std::strtod(text.c_str(), &stop);
        if (stop == text.c_str()) {
            return Value::str(text);
        }
        return Value::num(v);
    }

    [[nodiscard]] Value duration(std::uint32_t id) const {
        const int ms = spellDurationMs(*m_db, id, m_context.level);
        const double seconds = std::max(ms, 0) / 1000.0;
        return {.min = seconds, .max = seconds, .text = true, .words = spellDurationText(ms)};
    }

    [[nodiscard]] double durationMs(std::uint32_t id) const {
        return static_cast<double>(std::max(spellDurationMs(*m_db, id, m_context.level), 0));
    }

    [[nodiscard]] double amplitudeMs(std::uint32_t id, int effect) const {
        const auto r = row(id);
        return r && effect >= 0 && effect <= 2
                   ? r->getInt32(Spell::kEffectAmplitude0 + static_cast<std::size_t>(effect) * 4)
                   : 0.0;
    }

    [[nodiscard]] double radius(std::uint32_t id, int effect) const {
        const auto r = row(id);
        if (!r || effect < 0 || effect > 2) {
            return 0.0;
        }
        const auto table = m_db->table<db::schema::SpellRadius>();
        const auto rad =
            table ? table->get().find(r->getUInt32(Spell::kEffectRadiusIndex0 + static_cast<std::size_t>(effect) * 4))
                  : std::nullopt;
        return rad ? rad->getFloat(db::schema::SpellRadius::kRadius) : 0.0;
    }

    [[nodiscard]] double rangeMax(std::uint32_t id) const {
        const auto r = row(id);
        const auto table = m_db->table<db::schema::SpellRange>();
        const auto range = r && table ? table->get().find(r->getUInt32(Spell::kRangeIndex)) : std::nullopt;
        return range ? range->getFloat(db::schema::SpellRange::kRangeMax0) : 0.0;
    }

    [[nodiscard]] double field(std::uint32_t id, std::size_t offset, int effect = -1) const {
        const auto r = row(id);
        if (!r) {
            return 0.0;
        }
        return r->getInt32(offset + (effect > 0 ? static_cast<std::size_t>(effect) * 4 : 0));
    }

    // The caster's value a reference names ($AP, $SPFR, $pl, $z, ...), `text` at `at` (past the '$'); nullopt when it
    // names none of them.
    std::optional<Value> casterValue(std::string_view text, std::size_t& at) const {
        // Longest name first.
        const std::array<std::pair<std::string_view, double>, 16> stats{
            {
                {"SPFR", m_context.spellPower}, // the schools' spell power: frost, fire, holy, nature, shadow, arcane
                {"SPFI", m_context.spellPower},
                {"SPH", m_context.spellPower},
                {"SPN", m_context.spellPower},
                {"SPS", m_context.spellPower},
                {"SPA", m_context.spellPower},
                {"SPI", m_context.spellPower},
                {"RAP", m_context.rangedAttackPower},
                {"MWB", m_context.weaponMax},
                {"mwb", m_context.weaponMin},
                {"MWS", m_context.weaponSpeed},
                {"mws", m_context.weaponSpeed},
                {"AP", m_context.attackPower},
                {"SP", m_context.spellPower},
                {"AR", m_context.armor},
                {"PL", static_cast<double>(m_context.level)},
            },
        };
        for (const auto& [name, value] : stats) {
            if (text.substr(at).starts_with(name)) {
                at += name.size();
                return Value::num(value);
            }
        }
        if (text.substr(at).starts_with("pl")) {
            at += 2;
            return Value::num(static_cast<double>(m_context.level));
        }
        if (text[at] == 'z') {
            ++at;
            return Value::str(m_context.home);
        }
        return std::nullopt;
    }

    // $o: an effect's points over the whole duration, one share a tick.
    [[nodiscard]] Value overTime(std::uint32_t id, int effect) const {
        const auto e = effectPoints(id, effect);
        // Health and power regeneration auras (84 MOD_REGEN, 85 MOD_POWER_REGEN) count per 5 seconds (measured:
        // spell 433's 17 a tick over 18 sec is "61").
        double amplitude = amplitudeMs(id, effect);
        const auto r = row(id);
        const auto aura = r ? r->getUInt32(Spell::kEffectApplyAuraName0 + static_cast<std::size_t>(effect) * 4) : 0U;
        if (amplitude <= 0.0 && (aura == 84 || aura == 85)) {
            amplitude = 5000.0;
        }
        const double ticks = amplitude > 0.0 ? durationMs(id) / amplitude : 0.0;
        return Value::range(std::round(e.min * ticks), std::round(e.max * ticks));
    }

    // The value of one letter (s, m, M, o, t, d, ...) for spell `id`'s effect; nullopt for a letter that is none.
    [[nodiscard]] std::optional<Value> letterValue(char letter, std::uint32_t id, int effect) const {
        switch (letter) {
        case 's':
        case 'S': return effectPoints(id, effect);
        case 'm': return Value::num(effectPoints(id, effect).min);
        case 'M': return Value::num(effectPoints(id, effect).max);
        case 'o':
        case 'O': return overTime(id, effect);
        case 't':
        case 'T': return Value::num(amplitudeMs(id, effect) / 1000.0);
        case 'd':
        case 'D': return duration(id);
        case 'a':
        case 'A': return Value::num(radius(id, effect));
        case 'r':
        case 'R': return Value::num(rangeMax(id));
        case 'n':
        case 'N': return Value::num(field(id, Spell::kProcCharges));
        case 'u':
        case 'U': return Value::num(field(id, Spell::kStackAmount));
        case 'h':
        case 'H': return Value::num(field(id, Spell::kProcChance));
        case 'x':
        case 'X': return Value::num(field(id, Spell::kEffectChainTarget0, effect));
        case 'q':
        case 'Q': return Value::num(field(id, Spell::kEffectMiscValue0, effect));
        case 'b':
        case 'B': { // points per combo point
            const auto r = row(id);
            return Value::num(r ? r->getFloat(Spell::kEffectPointsPerComboPoint0 + static_cast<std::size_t>(effect) * 4)
                                : 0.0);
        }
        case 'i':
        case 'I': return Value::num(field(id, Spell::kMaxAffectedTargets));
        default: return std::nullopt;
        }
    }

    // The value of one reference: [spell id] letter [effect digit], `text` at `at` (past the '$').
    // NOLINTNEXTLINE(misc-no-recursion) through $<var>, which stops at 16 levels
    std::optional<Value> reference(std::uint32_t spellId, std::string_view text, std::size_t& at) const {
        if (auto v = casterValue(text, at)) {
            return v;
        }
        if (text[at] == '<') { // $<name>: the spell's description variable
            const std::size_t close = text.find('>', at);
            if (close == std::string_view::npos) {
                return std::nullopt;
            }
            auto v = variable(spellId, text.substr(at + 1, close - at - 1));
            if (v) {
                at = close + 1;
            }
            return v;
        }
        std::uint32_t id = spellId;
        std::size_t p = at;
        if (p < text.size() && std::isdigit(static_cast<unsigned char>(text[p])) != 0) {
            std::uint32_t n = 0;
            while (p < text.size() && std::isdigit(static_cast<unsigned char>(text[p])) != 0) {
                n = n * 10 + static_cast<std::uint32_t>(text[p] - '0');
                ++p;
            }
            id = n;
        }
        if (p >= text.size()) {
            return std::nullopt;
        }
        const char letter = text[p];
        ++p;
        int effect = 0;
        if (p < text.size() && text[p] >= '1' && text[p] <= '3') {
            effect = text[p] - '1';
            ++p;
        }
        auto v = letterValue(letter, id, effect);
        if (v) {
            at = p;
        }
        return v;
    }

    // A ${...} expression: numbers, references, + - * / and parentheses; its value (a range's first number).
    // NOLINTNEXTLINE(misc-no-recursion) the parser's descent; each level consumes text
    std::optional<double> expression(std::uint32_t spellId, std::string_view text, std::size_t& p) const {
        auto lhs = term(spellId, text, p);
        while (lhs && p < text.size() && (text[p] == '+' || text[p] == '-')) {
            const char op = text[p++];
            const auto rhs = term(spellId, text, p);
            if (!rhs) {
                return std::nullopt;
            }
            *lhs = op == '+' ? *lhs + *rhs : *lhs - *rhs;
        }
        return lhs;
    }
    // NOLINTNEXTLINE(misc-no-recursion) see expression
    std::optional<double> term(std::uint32_t spellId, std::string_view text, std::size_t& p) const {
        auto lhs = factor(spellId, text, p);
        while (lhs && p < text.size() && (text[p] == '*' || text[p] == '/')) {
            const char op = text[p++];
            const auto rhs = factor(spellId, text, p);
            if (!rhs) {
                return std::nullopt;
            }
            if (op == '*') {
                *lhs *= *rhs;
            } else if (*rhs != 0.0) {
                *lhs /= *rhs;
            }
        }
        return lhs;
    }
    // NOLINTNEXTLINE(misc-no-recursion) see expression
    std::optional<double> factor(std::uint32_t spellId, std::string_view text, std::size_t& p) const {
        while (p < text.size() && text[p] == ' ') {
            ++p;
        }
        if (p >= text.size()) {
            return std::nullopt;
        }
        if (text[p] == '-') {
            ++p;
            const auto v = factor(spellId, text, p);
            return v ? std::optional(-*v) : std::nullopt;
        }
        if (text[p] == '(') {
            ++p;
            auto v = expression(spellId, text, p);
            if (p < text.size() && text[p] == ')') {
                ++p;
            }
            return v;
        }
        if (text[p] == '$' && p + 1 < text.size() && text[p + 1] == '{') { // a nested ${...}
            p += 2;
            auto v = expression(spellId, text, p);
            if (!v || p >= text.size() || text[p] != '}') {
                return std::nullopt;
            }
            ++p;
            if (p + 1 < text.size() && text[p] == '.' && std::isdigit(static_cast<unsigned char>(text[p + 1])) != 0) {
                p += 2; // its decimals only matter for its text
            }
            return v;
        }
        if (text[p] == '$') {
            ++p;
            const auto v = reference(spellId, text, p);
            return v ? std::optional(v->min) : std::nullopt; // a duration counts its seconds
        }
        std::size_t q = p;
        while (q < text.size() && (std::isdigit(static_cast<unsigned char>(text[q])) != 0 || text[q] == '.')) {
            ++q;
        }
        if (q == p) {
            return std::nullopt;
        }
        const double v = std::strtod(std::string(text.substr(p, q - p)).c_str(), nullptr);
        p = q;
        return v;
    }

    // ${expression}[.decimals], `at` on the '{'.
    // NOLINTNEXTLINE(misc-no-recursion) see expression
    std::optional<std::string> expressionToken(std::uint32_t spellId, std::string_view text, std::size_t& at) {
        std::size_t p = at + 1;
        const auto v = expression(spellId, text, p);
        if (!v || p >= text.size() || text[p] != '}') {
            return std::nullopt;
        }
        ++p;
        int decimals = 0;
        if (p + 1 < text.size() && text[p] == '.' && std::isdigit(static_cast<unsigned char>(text[p + 1])) != 0) {
            decimals = text[p + 1] - '0';
            p += 2;
        }
        at = p;
        m_last = std::abs(*v);
        return decimals > 0 ? std::format("{:.{}f}", std::abs(*v), decimals) : number(std::floor(std::abs(*v) + 0.5));
    }

    // $/1000;S1 and $*2;s1: a reference divided or multiplied, `at` on the '/' or '*'.
    // NOLINTNEXTLINE(misc-no-recursion) see reference
    std::optional<std::string> scaledToken(std::uint32_t spellId, std::string_view text, std::size_t& at) {
        const std::size_t semi = text.find(';', at);
        if (semi == std::string_view::npos) {
            return std::nullopt;
        }
        const double factorValue = std::strtod(std::string(text.substr(at + 1, semi - at - 1)).c_str(), nullptr);
        std::size_t p = semi + 1;
        if (p < text.size() && text[p] == '$') {
            ++p;
        }
        const auto v = reference(spellId, text, p);
        if (!v || v->text || factorValue == 0.0) {
            return std::nullopt;
        }
        const double k = text[at] == '/' ? 1.0 / factorValue : factorValue;
        at = p;
        m_last = std::abs(v->min * k);
        return show(Value::range(v->min * k, v->max * k));
    }

    // $lone:many; (by the last number written) and $gmale:female; (by the caster), `at` on the letter.
    std::optional<std::string> choiceToken(std::string_view text, std::size_t& at) const {
        const char c = text[at];
        const std::size_t colon = text.find(':', at);
        const std::size_t semi = text.find(';', at);
        if (colon == std::string_view::npos || semi == std::string_view::npos || colon > semi) {
            return std::nullopt;
        }
        const std::string_view first = text.substr(at + 1, colon - at - 1);
        const std::string_view second = text.substr(colon + 1, semi - colon - 1);
        at = semi + 1;
        const bool other = (c == 'l' || c == 'L') ? m_last != 1.0 : m_context.female;
        return std::string(other ? second : first);
    }

    // One token from `at` (past the '$'); `at` moves past it. Nullopt: not a token.
    // NOLINTNEXTLINE(misc-no-recursion) see run
    std::optional<std::string> token(std::uint32_t spellId, std::string_view text, std::size_t& at) {
        switch (text[at]) {
        case '?': return conditional(spellId, text, at);
        case '{': return expressionToken(spellId, text, at);
        case '/':
        case '*': return scaledToken(spellId, text, at);
        case 'l':
        case 'L':
        case 'g':
        case 'G': return choiceToken(text, at);
        default: break;
        }
        const auto v = reference(spellId, text, at);
        if (!v) {
            return std::nullopt;
        }
        if (!v->text) {
            m_last = std::abs(v->max);
        }
        return show(*v);
    }

    // $?cond[a]?cond[b][else]: the conditions ask for the caster's spells and auras (glyphs, talents), which we do
    // not follow yet: the last bracket, the one for none of them, is taken.
    // NOLINTNEXTLINE(misc-no-recursion) see run
    std::optional<std::string> conditional(std::uint32_t spellId, std::string_view text, std::size_t& at) {
        // One balanced [...] from `p`; its inside, or nullopt.
        const auto bracket = [&](std::size_t& p) -> std::optional<std::string_view> {
            if (p >= text.size() || text[p] != '[') {
                return std::nullopt;
            }
            int depth = 0;
            for (std::size_t q = p; q < text.size(); ++q) {
                if (text[q] == '[') {
                    ++depth;
                } else if (text[q] == ']') {
                    --depth;
                }
                if (depth == 0) {
                    const std::string_view inside = text.substr(p + 1, q - p - 1);
                    p = q + 1;
                    return inside;
                }
            }
            return std::nullopt;
        };
        std::size_t p = at + 1;
        while (true) {
            p = text.find('[', p); // past the condition
            if (p == std::string_view::npos || !bracket(p)) {
                return std::nullopt;
            }
            if (p < text.size() && text[p] == '?') {
                ++p;
                continue;
            }
            std::string_view otherwise;
            if (const auto last = bracket(p)) {
                otherwise = *last;
            }
            at = p;
            return run(spellId, otherwise);
        }
    }

    const db::Database* m_db; // never null: a pointer so the class stays assignable
    SpellTextContext m_context;
    int m_depth = 0; // nested description variables
    const db::DbcStore<Spell>* m_spells = nullptr;
    double m_last = 0.0; // the last number written, for $l
};

} // namespace

int spellDurationMs(const db::Database& db, std::uint32_t spellId, int level) {
    const auto spells = db.table<Spell>();
    const auto durations = db.table<db::schema::SpellDuration>();
    const auto spell = spells ? spells->get().find(spellId) : std::nullopt;
    const auto row = spell && durations ? durations->get().find(spell->getUInt32(Spell::kDurationIndex)) : std::nullopt;
    if (!row) {
        return -1;
    }
    using D = db::schema::SpellDuration;
    const int base = row->getInt32(D::kDuration);
    if (base < 0) {
        return -1;
    }
    const int withLevel = base + row->getInt32(D::kDurationPerLevel) * std::max(level, 0);
    const int max = row->getInt32(D::kMaxDuration);
    return max > 0 ? std::min(withLevel, max) : withLevel;
}

std::string spellDurationText(int ms) {
    if (ms < 0) {
        return "until cancelled";
    }
    constexpr std::array<std::pair<int, const char*>, 3> kUnits{
        {
            {86'400'000, "days"},
            {3'600'000, "hrs"},
            {60'000, "min"},
        },
    };
    for (const auto& [unit, name] : kUnits) {
        if (ms >= unit) {
            return std::format("{} {}", number(static_cast<double>(ms) / unit), name);
        }
    }
    // Whole seconds plain, others with two decimals (measured: Charge's stun "1.50 sec").
    return ms % 1000 == 0 ? std::format("{} sec", ms / 1000) : std::format("{:.2f} sec", ms / 1000.0);
}

std::string formatSpellText(const db::Database& db, std::uint32_t spellId, std::string_view text,
                            const SpellTextContext& context) {
    return Formatter(db, context).run(spellId, text);
}

} // namespace ow::ui
