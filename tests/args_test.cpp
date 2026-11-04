#include "test_env.hpp"

#include "ow/core/args.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <vector>

using namespace ow;

// Builds an argv the way main receives it. ArgParser only needs `const char* const*`.
struct Argv {
    explicit Argv(std::vector<std::string> v) : owned(std::move(v)) {
        cstr.reserve(owned.size());
        for (const auto& s : owned) cstr.push_back(s.c_str());
    }
    std::vector<std::string> owned;
    std::vector<const char*> cstr;
    operator const char* const*() const { return cstr.data(); }
};

TEST_CASE("args: walks flags and consumes their values") {
    Argv const v({"prog", "--name", "world", "--count", "3", "--flag"});
    core::ArgParser args(static_cast<int>(v.owned.size()), v);

    std::string name;
    std::uint64_t count = 0;
    bool flag = false;
    while (args.next()) {
        if (args.is("--name"))
            name = args.text();
        else if (args.is("--count"))
            count = args.asUInt();
        else if (args.is("--flag"))
            flag = true;
        else
            args.fail("unknown option");
    }

    CHECK_FALSE(args.failed());
    CHECK(name == "world");
    CHECK(count == 3);
    CHECK(flag);
}

TEST_CASE("args: a value is never seen as a flag") {
    // The point of consuming values as you go: "--port" 3724 and a following flag both work,
    // and 3724 must not be visited as an option.
    Argv const v({"prog", "--host", "example", "--port", "3724", "-v"});
    core::ArgParser args(static_cast<int>(v.owned.size()), v);
    std::string host;
    std::uint16_t port = 0;
    bool verbose = false;
    while (args.next()) {
        if (args.is("--host"))
            host = args.text();
        else if (args.is("--port"))
            port = args.asPort(port);
        else if (args.is("-v"))
            verbose = true;
        else
            args.fail("unknown option '" + std::string(args.flag()) + "'");
    }
    CHECK_FALSE(args.failed());
    CHECK(host == "example");
    CHECK(port == 3724);
    CHECK(verbose);
}

TEST_CASE("args: malformed numbers report instead of throwing") {
    // std::stoi threw std::invalid_argument on the first and std::out_of_range on the second.
    Argv const v({"prog", "--count", "abc"});
    core::ArgParser args(static_cast<int>(v.owned.size()), v);
    CHECK(args.next());
    CHECK(args.is("--count"));
    CHECK(args.asUInt() == 0); // fallback
    CHECK(args.failed());
    CHECK(args.what() == "--count: expected a number, got 'abc'");
}

TEST_CASE("args: an out-of-range number is an error, not UB") {
    Argv const v({"prog", "--port", "99999999999999999999"});
    core::ArgParser args(static_cast<int>(v.owned.size()), v);
    CHECK(args.next());
    CHECK(args.asPort(1234) == 1234);
    CHECK(args.failed());

    Argv const p({"prog", "--port", "70000"});
    core::ArgParser args2(static_cast<int>(p.owned.size()), p);
    CHECK(args2.next());
    CHECK(args2.asPort(3724) == 3724);
    CHECK(args2.failed());
    CHECK(args2.error() == std::string("port out of range (maximum 65535)"));

    // Port 0 is no port at all: parsePort rejects it for asPort exactly as it does for the PORT
    // half of asHostPort (the two used to disagree - asHostPort rejected 0, asPort accepted it).
    Argv const zero({"prog", "--port", "0"});
    core::ArgParser args3(static_cast<int>(zero.owned.size()), zero);
    CHECK(args3.next());
    CHECK(args3.asPort(3724) == 3724);
    CHECK(args3.failed());
    CHECK(args3.error() == std::string("port must not be 0 (expected 1..65535)"));
}

TEST_CASE("args: a missing value is reported like a malformed one") {
    Argv const v({"prog", "--frames"});
    core::ArgParser args(static_cast<int>(v.owned.size()), v);
    CHECK(args.next());
    CHECK_FALSE(args.hasValue());
    CHECK(args.asUInt() == 0);
    CHECK(args.failed());
    CHECK(args.error() == std::string("missing value (expected a number)"));
}

TEST_CASE("args: trailing junk in a number is rejected") {
    Argv const v({"prog", "--count", "12abc"});
    core::ArgParser args(static_cast<int>(v.owned.size()), v);
    CHECK(args.next());
    CHECK(args.asUInt() == 0);
    CHECK(args.failed());
}

TEST_CASE("args: a leading plus is accepted, as std::stoi did") {
    Argv const v({"prog", "--count", "+42"});
    core::ArgParser args(static_cast<int>(v.owned.size()), v);
    CHECK(args.next());
    CHECK(args.asInt() == 42);
    CHECK_FALSE(args.failed());
}

TEST_CASE("args: the first error wins, and is attributed to the option that caused it") {
    // The user should be told about the option they actually got wrong, not a later casualty -
    // and not the flag the loop is looking at when the error is finally inspected.
    Argv const v({"prog", "--count", "abc", "--port", "70000"});
    core::ArgParser args(static_cast<int>(v.owned.size()), v);
    while (args.next()) {
        if (args.is("--count"))
            (void)args.asUInt();
        else if (args.is("--port"))
            (void)args.asPort(0);
    }
    CHECK(args.what() == "--count: expected a number, got 'abc'");
}

TEST_CASE("args: WxH sizes") {
    Argv const v({"prog", "--size", "1280x720"});
    core::ArgParser args(static_cast<int>(v.owned.size()), v);
    CHECK(args.next());
    const auto size = args.asSize();
    REQUIRE(size.has_value());
    CHECK(size->first == 1280); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 152.
    CHECK(size->second == 720); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 152.

    Argv const bad({"prog", "--size", "1280*"});
    core::ArgParser b(static_cast<int>(bad.owned.size()), bad);
    CHECK(b.next());
    CHECK_FALSE(b.asSize().has_value());
    CHECK(b.failed());
}

TEST_CASE("args: HH:MM clocks, range-checked") {
    Argv const v({"prog", "--time", "19:30"});
    core::ArgParser args(static_cast<int>(v.owned.size()), v);
    CHECK(args.next());
    const auto clock = args.asClock();
    REQUIRE(clock.has_value());
    CHECK(clock->first == 19);  // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 168.
    CHECK(clock->second == 30); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 168.

    // sscanf("%d:%d") accepted 99:99 silently and produced a nonsense time-of-day.
    Argv const bad({"prog", "--time", "99:99"});
    core::ArgParser b(static_cast<int>(bad.owned.size()), bad);
    CHECK(b.next());
    CHECK_FALSE(b.asClock().has_value());
    CHECK(b.error() == std::string("time out of range (expected 00:00-23:59)"));

    const Argv shortOption({"prog", "--time", "7"});
    core::ArgParser c(static_cast<int>(shortOption.owned.size()), shortOption);
    CHECK(c.next());
    CHECK_FALSE(c.asClock().has_value());
}

TEST_CASE("args: HOST[:PORT] in one argument") {
    // The port used to be read from the *next* argument, so "--server h:3724 --char X" failed on
    // "--char" (T-0092).
    Argv const v({"prog", "--server", "127.0.0.1:8086", "--char", "Owtwo"});
    core::ArgParser args(static_cast<int>(v.owned.size()), v);
    CHECK(args.next());
    const auto server = args.asHostPort(3724);
    REQUIRE(server.has_value());
    CHECK(server->first == "127.0.0.1"); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 192.
    CHECK(server->second == 8086);       // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 192.
    CHECK(args.next());
    CHECK(args.flag() == "--char"); // the next option is untouched
    CHECK_FALSE(args.failed());

    Argv const plain({"prog", "--server", "example.org"});
    core::ArgParser p(static_cast<int>(plain.owned.size()), plain);
    CHECK(p.next());
    CHECK(p.asHostPort(3724) == std::pair<std::string, std::uint16_t>{"example.org", 3724});

    // IPv6: brackets delimit the address so its colons cannot be mistaken for a port, and the
    // bracketed form works without a port too. A bare "::1" (no brackets, several colons) is one
    // host as well - the last colon belongs to the address, not to a port.
    Argv const v6({"prog", "--server", "[::1]:8086"});
    core::ArgParser a6(static_cast<int>(v6.owned.size()), v6);
    CHECK(a6.next());
    CHECK(a6.asHostPort(3724) == std::pair<std::string, std::uint16_t>{"::1", 8086});
    CHECK_FALSE(a6.failed());

    for (const char* host6 : {"[::1]", "::1"}) {
        Argv const b6({"prog", "--server", host6});
        core::ArgParser c6(static_cast<int>(b6.owned.size()), b6);
        CHECK(c6.next());
        CHECK(c6.asHostPort(3724) == std::pair<std::string, std::uint16_t>{"::1", 3724});
        CHECK_FALSE(c6.failed());
    }

    for (const char* bad :
         {"host:", "host:0", "host:70000", "host:x", ":3724", "[::1", "[::1]x", "[::1]:", "[::1]:0", "[::1]:70000"}) {
        Argv const b({"prog", "--server", bad});
        core::ArgParser parser(static_cast<int>(b.owned.size()), b);
        CHECK(parser.next());
        CHECK_FALSE(parser.asHostPort(3724).has_value());
        CHECK(parser.failed());
    }
}

TEST_CASE("args: comma-separated lists of an exact length") {
    Argv const v({"prog", "--character", "1,0,2,3,4,2,3"});
    core::ArgParser args(static_cast<int>(v.owned.size()), v);
    CHECK(args.next());
    const auto list = args.asUIntList(7);
    REQUIRE(list.has_value());
    CHECK(list->size() == 7); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 236.
    CHECK((*list)[0] == 1);   // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 236.
    CHECK((*list)[6] == 3);   // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 236.

    // sscanf("%u,%u,%u,%u,%u,%u,%u") leaves the missing ones untouched, so
    // "--character 1,0" used to silently produce race=1, gender=0 and six stale defaults.
    Argv const bad({"prog", "--character", "1,0"});
    core::ArgParser b(static_cast<int>(bad.owned.size()), bad);
    CHECK(b.next());
    CHECK_FALSE(b.asUIntList(7).has_value());
    CHECK(b.error() == std::string("expected 7 values, got 2"));
}

TEST_CASE("args: floats are parsed locale-independently") {
    Argv const v({"prog", "--pos", "-8950.5", "-132.5", "95.25"});
    core::ArgParser args(static_cast<int>(v.owned.size()), v);
    CHECK(args.next());
    CHECK(args.asDouble() == doctest::Approx(-8950.5));
    CHECK(args.asDouble() == doctest::Approx(-132.5));
    CHECK(args.asFloat() == doctest::Approx(95.25f));
    CHECK_FALSE(args.failed());
}

TEST_CASE("args: an empty argument list is simply empty") {
    Argv const v({"prog"});
    core::ArgParser args(static_cast<int>(v.owned.size()), v);
    CHECK_FALSE(args.next());
    CHECK_FALSE(args.failed());
    CHECK(args.what().empty());
}

// owtool's per-command dispatch passes a vector of strings; the old hand-rolled loops in
// blp_cmd/ui_cmd re-implemented number parsing and lost the "which flag failed" attribution.
TEST_CASE("args: a span of strings walks flags and consumes values like argv does") {
    const std::vector<std::string> args{"--limit", "12", "--name", "world", "--flag"};
    core::ArgParser p{std::span{args}, "owtool scan"};

    std::size_t limit = 0;
    std::string name;
    bool flag = false;
    while (p.next()) {
        if (p.is("--limit"))
            limit = static_cast<std::size_t>(p.asUInt(limit));
        else if (p.is("--name"))
            name = p.text();
        else if (p.is("--flag"))
            flag = true;
        else
            p.fail("unknown option");
    }

    CHECK_FALSE(p.failed());
    CHECK(limit == 12);
    CHECK(name == "world");
    CHECK(flag);
}

TEST_CASE("args: span entry point records the first error and attributes it to its flag") {
    // The old blp_cmd loop parsed args[i+1] before knowing args[i] was --limit, so "--level junk"
    // could be reported against the wrong token and "--limit" as the last argument slipped through
    // unreported (bounds by accident).
    const std::vector<std::string> args{"--limit", "junk", "--bogus"};
    core::ArgParser p{std::span{args}, "owtool scan"};
    CHECK(p.next());
    CHECK(p.asUInt() == 0);
    CHECK(p.error() == std::string("expected a number, got 'junk'"));
    while (p.next()) p.fail("unknown option"); // first error wins: later failures do not overwrite
    CHECK(p.error() == std::string("expected a number, got 'junk'"));
    CHECK(p.what() == std::string("--limit: expected a number, got 'junk'"));
}

TEST_CASE("args: span entry point reports a flag with no value") {
    const std::vector<std::string> args{"--limit"};
    core::ArgParser p{std::span{args}, "owtool scan"};
    CHECK(p.next());
    CHECK(p.asUInt() == 0);
    CHECK(p.error() == std::string("missing value (expected a number)"));
}

TEST_CASE("args: an empty span finds no flags") {
    const std::vector<std::string> args;
    core::ArgParser p{std::span{args}, "prog"};
    CHECK_FALSE(p.next());
    CHECK_FALSE(p.failed());
    CHECK(p.what().empty());
}

// The strings are copied, so a vector that dies with the call is safe: the parser owns its argv.
TEST_CASE("args: span entry point owns the copied strings") {
    core::ArgParser p{std::vector<std::string>{"--name", "world"}, "prog"};
    CHECK(p.next());
    CHECK(p.text() == "world");
    CHECK_FALSE(p.failed());
}
