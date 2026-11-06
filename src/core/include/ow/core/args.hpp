#pragma once

// Command-line argument parsing that cannot throw.
//
// The tools used to reach for std::stoi/std::stof/std::stod/std::stoul and std::sscanf. All of
// those throw on malformed input (std::stoi("abc") throws std::invalid_argument,
// std::stoi("99999999999") throws std::out_of_range), and an uncaught exception out of main is
// std::abort. So `openwow --pos x y z`, or a mistyped port number, aborted the process instead of
// printing usage.
//
// Usage:
//
//   core::ArgParser args(argc, argv);
//   while (args.next()) {
//       if (args.is("--frames"))
//           frames = args.asUInt();               // records an error, returns 0
//       else if (args.is("--size"))
//           width = args.asSize().value_or(width);
//       else
//           args.fail("unknown option");
//   }
//   if (args.failed()) return usage(args.what());
//
// A failing value records the *first* error and yields a fallback, so the loop runs to the end and
// the caller reports once, instead of testing every branch. A missing value (`--frames` as the last
// argument) is reported the same way as a malformed one. Note std::from_chars is used throughout:
// unlike std::stod it is locale-independent, so a decimal comma in the user's locale cannot change
// what `--pos 1.5` means.

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::core {

class ArgParser {
public:
    ArgParser(int argc, const char* const* argv) noexcept : m_argc(argc), m_argv(argv) {}

    // For callers that already have the arguments split into a vector (owtool's per-command
    // dispatch): the strings are copied (owned storage below) and a pointer array is built from
    // them, so the (argc, argv) parser below sees pointers that stay valid for this parser's
    // lifetime.
    explicit ArgParser(std::span<const std::string> args, std::string_view program)
        : m_argc(static_cast<int>(args.size()) + 1), m_i(1) {
        m_stringArgv.reserve(args.size() + 1);
        m_stringArgv.emplace_back(program);
        for (const auto& a : args) {
            m_stringArgv.emplace_back(a);
        }
        m_stringPtrs.reserve(m_stringArgv.size());
        for (const auto& s : m_stringArgv) {
            m_stringPtrs.push_back(s.c_str());
        }
        m_argv = m_stringPtrs.data();
    }

    ArgParser(const ArgParser&) = delete; // the argv views alias m_stringArgv
    ArgParser& operator=(const ArgParser&) = delete;
    ArgParser(ArgParser&&) = delete;
    ArgParser& operator=(ArgParser&&) = delete;

    // Advances to the next option. False once the arguments are exhausted. Options consumed as
    // values by text()/asUInt()/... are stepped over, so the loop only ever sees flags.
    bool next() noexcept {
        if (m_i >= m_argc) {
            return false;
        }
        m_flag = m_argv[m_i++];
        return true;
    }

    [[nodiscard]] std::string_view flag() const noexcept { return m_flag; }
    [[nodiscard]] bool is(std::string_view name) const noexcept { return m_flag == name; }
    [[nodiscard]] bool hasValue() const noexcept { return m_i < m_argc; }

    // --- values. Each records the first error and returns a fallback on failure. ---

    [[nodiscard]] std::string text(std::string_view fallback = {}) {
        if (!hasValue()) {
            return recordValueMissing("a value"), std::string(fallback);
        }
        return m_argv[m_i++];
    }

    [[nodiscard]] std::int64_t asInt(std::int64_t fallback = 0) { return integral<std::int64_t>(fallback); }
    [[nodiscard]] std::uint64_t asUInt(std::uint64_t fallback = 0) { return integral<std::uint64_t>(fallback); }
    [[nodiscard]] std::int32_t asInt32(std::int32_t fallback = 0) {
        return static_cast<std::int32_t>(integral<std::int32_t>(fallback));
    }
    // A destination port: all digits, 1..65535 - the same policy as the PORT half of asHostPort,
    // because both come from parsePort. `fallback` comes back when the value is missing or wrong
    // (which is also recorded as an error).
    [[nodiscard]] std::uint16_t asPort(std::uint16_t fallback = 0) {
        if (!hasValue()) {
            recordValueMissing("a number");
            return fallback;
        }
        auto port = parsePort(m_argv[m_i++]);
        if (!port) {
            record(std::move(port.error()));
            return fallback;
        }
        return *port;
    }
    [[nodiscard]] double asDouble(double fallback = 0.0) { return realImpl(fallback); }
    [[nodiscard]] float asFloat(float fallback = 0.0f) {
        return static_cast<float>(realImpl(static_cast<double>(fallback)));
    }

    // "WIDTHxHEIGHT", e.g. --size 1280x720.
    [[nodiscard]] std::optional<std::pair<int, int>> asSize() {
        const std::string s = text();
        const auto x = s.find_first_of("xX");
        std::pair<int, int> out{};
        if (x == std::string::npos || !parse(s.substr(0, x), out.first) || !parse(s.substr(x + 1), out.second)) {
            record("expected WIDTHxHEIGHT, e.g. 1280x720");
            return std::nullopt;
        }
        return out;
    }

    // "HOST", "HOST:PORT" or "[IPv6]" / "[IPv6]:PORT" in one argument, e.g. --server
    // 127.0.0.1:3724 or --server [::1]:3724; the port defaults to `defaultPort`.
    [[nodiscard]] std::optional<std::pair<std::string, std::uint16_t>> asHostPort(std::uint16_t defaultPort) {
        auto parsed = parseHostPort(text(), defaultPort);
        if (!parsed) {
            record("expected HOST or HOST:PORT (port 1..65535)");
        }
        return parsed;
    }
    // The same rule for text that is not an argument (the login screen's server field).
    [[nodiscard]] static std::optional<std::pair<std::string, std::uint16_t>> parseHostPort(std::string_view sv,
                                                                                            std::uint16_t defaultPort) {
        std::string host;
        std::string_view portText;
        if (!sv.empty() && sv.front() == '[') {
            const auto close = sv.find(']');
            if (close == std::string_view::npos) {
                return std::nullopt;
            }
            host = sv.substr(1, close - 1);
            if (close + 1 == sv.size()) {
                return std::pair{std::move(host), defaultPort}; // wrapped, no port
            }
            if (sv[close + 1] != ':') {
                return std::nullopt;
            }
            portText = sv.substr(close + 2);
        } else {
            if (sv.empty()) {
                return std::nullopt;
            }
            const auto colon = sv.rfind(':');
            if (colon == std::string_view::npos) {
                return std::pair{std::string(sv), defaultPort};
            }
            if (colon == 0) {
                return std::nullopt;
            }
            // Several colons without brackets: a bare IPv6 literal such as "::1", where the last
            // colon belongs to the address rather than to a port.
            if (sv.find(':') != colon) {
                return std::pair{std::string(sv), defaultPort};
            }
            host = sv.substr(0, colon);
            portText = sv.substr(colon + 1);
        }
        const auto port = parsePort(portText);
        if (!port) {
            return std::nullopt;
        }
        return std::pair{std::move(host), *port};
    }

    // "HH:MM", e.g. --time 19:30.
    [[nodiscard]] std::optional<std::pair<int, int>> asClock() {
        const std::string s = text();
        const auto colon = s.find(':');
        std::pair<int, int> out{};
        if (colon == std::string::npos || !parse(s.substr(0, colon), out.first) ||
            !parse(s.substr(colon + 1), out.second)) {
            record("expected HH:MM, e.g. 19:30");
            return std::nullopt;
        }
        if (out.first < 0 || out.first > 23 || out.second < 0 || out.second > 59) {
            record("time out of range (expected 00:00-23:59)");
            return std::nullopt;
        }
        return out;
    }

    // A comma-separated list of exactly `count` unsigned values, e.g. --character 1,0,2,3,4,2,3.
    [[nodiscard]] std::optional<std::vector<std::uint32_t>> asUIntList(std::size_t count) {
        const std::string s = text();
        std::vector<std::uint32_t> out;
        std::size_t start = 0;
        for (;;) {
            const auto comma = s.find(',', start);
            const auto field = s.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
            std::uint32_t v = 0;
            if (field.empty() || !parse(field, v)) {
                record("expected " + std::to_string(count) + " comma-separated numbers");
                return std::nullopt;
            }
            out.push_back(v);
            if (comma == std::string::npos) {
                break;
            }
            start = comma + 1;
        }
        if (out.size() != count) {
            record("expected " + std::to_string(count) + " values, got " + std::to_string(out.size()));
            return std::nullopt;
        }
        return out;
    }

    // --- error handling ---

    // Records `message` unless an earlier error was already recorded: the first one wins, so the
    // report names the option the user actually got wrong rather than a later casualty.
    void fail(std::string message) { record(std::move(message)); }

    [[nodiscard]] bool failed() const noexcept { return m_error.has_value(); }
    [[nodiscard]] const std::optional<std::string>& error() const noexcept { return m_error; }

    // "<flag>: <message>", ready to print. The flag is the one that *caused* the error, not
    // whatever the loop happens to be looking at now.
    [[nodiscard]] std::string what() const {
        if (!m_error) {
            return {};
        }
        return m_errorFlag.empty() ? *m_error : std::string(m_errorFlag) + ": " + *m_error;
    }

private:
    // The one port parser: all digits, 1..65535. asPort and the PORT half of asHostPort both
    // come through here, so the two cannot drift into different policies again (asHostPort used
    // to reject 0 while asPort accepted it).
    [[nodiscard]] static std::expected<std::uint16_t, std::string> parsePort(std::string_view s) {
        std::uint32_t port = 0;
        if (s.empty() || !parse(s, port)) {
            return std::unexpected("expected a number, got '" + std::string(s) + "'");
        }
        if (port == 0) {
            return std::unexpected("port must not be 0 (expected 1..65535)");
        }
        if (port > 65535) {
            return std::unexpected("port out of range (maximum 65535)");
        }
        return static_cast<std::uint16_t>(port);
    }

    template <typename T> static bool parse(std::string_view s, T& out) noexcept {
        if (s.empty()) {
            return false;
        }
        if (s.front() == '+') {
            s.remove_prefix(1); // from_chars rejects a leading '+'; std::stoi took it
        }
        T value{};
        const auto r = std::from_chars(s.data(), s.data() + s.size(), value);
        if (r.ec != std::errc{} || r.ptr != s.data() + s.size()) {
            return false; // reject trailing junk
        }
        out = value;
        return true;
    }

    template <typename T> [[nodiscard]] T integral(T fallback) {
        if (!hasValue()) {
            recordValueMissing("a number");
            return fallback;
        }
        const std::string_view s = m_argv[m_i++];
        T value{};
        if (!parse(s, value)) {
            record("expected a number, got '" + std::string(s) + "'");
            return fallback;
        }
        return value;
    }

    [[nodiscard]] double realImpl(double fallback) {
        if (!hasValue()) {
            recordValueMissing("a number");
            return fallback;
        }
        const std::string_view s = m_argv[m_i++];
        double value = 0.0;
        const auto r = std::from_chars(s.data(), s.data() + s.size(), value);
        if (r.ec != std::errc{} || r.ptr != s.data() + s.size()) {
            record("expected a number, got '" + std::string(s) + "'");
            return fallback;
        }
        return value;
    }

    void recordValueMissing(const char* expected) { record(std::string("missing value (expected ") + expected + ")"); }

    void record(std::string message) {
        if (m_error) {
            return;
        }
        m_errorFlag = m_flag; // snapshot: the loop moves on, the message must not
        m_error = std::move(message);
    }

    int m_argc;
    const char* const* m_argv;
    int m_i = 1;
    std::string_view m_flag;
    std::string_view m_errorFlag;
    std::optional<std::string> m_error;

    // Storage for the span constructor: owned copies of `program` and `args`, plus the pointer
    // array built from them (argv[0] is `program`).
    std::vector<std::string> m_stringArgv;
    std::vector<const char*> m_stringPtrs;
};

} // namespace ow::core
