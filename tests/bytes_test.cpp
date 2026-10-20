#include "test_env.hpp"

#include "ow/core/bytes.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

using namespace ow;

TEST_CASE("bytes: writer/reader round trip") {
    core::ByteWriter w;
    w.put(std::uint32_t{0xDEADBEEF}).put(std::uint16_t{0x1234}).put(std::int8_t{-1}).put(3.5f);
    w.chars("abc");       // no terminator
    w.cstring("openwow"); // with terminator
    const std::array<std::uint8_t, 4> tail{1, 2, 3, 4};
    w.bytes(tail);

    core::ByteReader r(w.data());
    CHECK(r.get<std::uint32_t>() == 0xDEADBEEF);
    CHECK(r.get<std::uint16_t>() == 0x1234);
    CHECK(r.get<std::int8_t>() == -1);
    CHECK(r.get<float>() == doctest::Approx(3.5f));
    CHECK(r.skip(3));
    CHECK(r.cstring() == std::string("openwow"));
    std::array<std::uint8_t, 4> got{};
    CHECK(r.copyTo(got));
    CHECK(got == tail);
    CHECK(r.remaining() == 0);
    CHECK(r.ok());
}

TEST_CASE("bytes: patch overwrites an already written size") {
    core::ByteWriter w;
    w.put(std::uint32_t{0}); // placeholder
    const auto second = w.size();
    w.put(std::uint32_t{0xABCD});
    w.patch<std::uint32_t>(second, 0x1234);
    CHECK(w.data()[second] == 0x34);
}

TEST_CASE("bytes: the reader poisons on overrun and stays poisoned") {
    const std::vector<std::uint8_t> data{1, 2, 3, 4};
    core::ByteReader r(data);
    CHECK(r.get<std::uint16_t>() == 0x0201);
    CHECK(r.get<std::uint16_t>() == 0x0403);
    CHECK(r.remaining() == 0);

    // Out of range: fails, and poisons.
    CHECK_FALSE(r.get<std::uint8_t>().has_value());
    CHECK_FALSE(r.ok());

    // Once poisoned, even an in-range read fails. That is the contract parsers rely on when
    // they read a whole block and check ok() once at the end.
    CHECK_FALSE(r.get<std::uint8_t>().has_value());
    CHECK(r.remaining() == 0);
    CHECK(r.position() == 4); // the failed read did not advance the cursor
}

TEST_CASE("bytes: getOr falls back and still poisons") {
    const std::vector<std::uint8_t> data{7};
    core::ByteReader r(data);
    CHECK(r.getOr<std::uint32_t>(0xAA) == 0xAA);
    CHECK_FALSE(r.ok());
}

TEST_CASE("bytes: cstring past the end fails instead of reading past the buffer") {
    const std::vector<std::uint8_t> noTerminator{'a', 'b'};
    core::ByteReader r(noTerminator);
    CHECK_FALSE(r.cstring().has_value());
    CHECK_FALSE(r.ok());
}

TEST_CASE("bytes: rest() hands a sub-parser its tail") {
    const std::vector<std::uint8_t> data{9, 9, 4, 0, 0, 0};
    core::ByteReader r(data);
    CHECK(r.skip(3));
    CHECK(r.remaining() == 3);
    CHECK(r.rest().size() == 3);
}

TEST_CASE("bytes: readAt reads by offset and is little-endian") {
    const std::vector<std::uint8_t> data{0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
    CHECK(core::readAt<std::uint32_t>(data, 0) == 0x04030201);
    CHECK(core::readAt<std::uint32_t>(data, 4) == 0x08070605);
    CHECK(core::readAt<std::uint16_t>(data, 2) == 0x0403);
    CHECK(core::readAt<std::uint8_t>(data, 7) == 8);
}

TEST_CASE("bytes: readAt counts an out-of-range read instead of silently returning zero") {
    const std::vector<std::uint8_t> four{1, 2, 3, 4};
    core::resetReadOverruns();

    CHECK(core::readAt<std::uint32_t>(four, 0) == 0x04030201); // exactly fits
    CHECK(core::readOverruns() == 0);

    const std::vector<std::uint8_t> three{1, 2, 3};
    CHECK(core::readAt<std::uint32_t>(three, 1) == 0); // 3 bytes left, wants 4
    CHECK(core::readOverruns() == 1);

    CHECK(core::readAt<std::uint32_t>(three, 3) == 0); // nothing left
    CHECK(core::readOverruns() == 2);

    CHECK(core::readAt<std::uint32_t>(three, 99) == 0); // past the end entirely
    CHECK(core::readOverruns() == 3);

    // An offset that would wrap when added to the size must not read out of bounds.
    CHECK(core::readAt<std::uint32_t>(three, ~std::size_t{0}) == 0);
    CHECK(core::readOverruns() == 4);

    // Reading a single byte at the last valid offset is still fine.
    CHECK(core::readAt<std::uint8_t>(three, 2) == 3);
    CHECK(core::readOverruns() == 4);

    core::resetReadOverruns();
    CHECK(core::readOverruns() == 0);
}

TEST_CASE("bytes: readVec2At") {
    const std::vector<std::uint8_t> data{0, 0, 0x80, 0x3F,  // 1.0f
                                         0, 0, 0,    0x40}; // 2.0f
    const auto v = core::readVec2At<std::array<float, 2>>(data, 0);
    CHECK(v[0] == doctest::Approx(1.0f));
    CHECK(v[1] == doctest::Approx(2.0f));
}

TEST_CASE("bytes: readVec3At") {
    const std::vector<std::uint8_t> data{0, 0, 0x80, 0x3F,  // 1.0f
                                         0, 0, 0,    0x40,  // 2.0f
                                         0, 0, 0x40, 0x40}; // 3.0f
    const auto v = core::readVec3At<std::array<float, 3>>(data, 0);
    CHECK(v[0] == doctest::Approx(1.0f));
    CHECK(v[1] == doctest::Approx(2.0f));
    CHECK(v[2] == doctest::Approx(3.0f));
}

TEST_CASE("bytes: sizedString - the u32 counts the terminator, and the terminator is on the wire") {
    // The wire convention of every name the protocols send (chat, resurrection, ...): the client's
    // GetUInt32 + length-limited read (orig: FUN_0047B6B0), AzerothCore writes size + 1.
    ow::core::ByteWriter w;
    w.put(std::uint32_t{6}); // "hello" plus its terminator
    w.cstring("hello");
    core::ByteReader r(std::move(w).data());
    CHECK(r.sizedString() == std::string("hello"));
    CHECK(r.sizedString() == std::nullopt); // nothing left
    CHECK_FALSE(r.ok());                    // that failed read poisons, like any other
}

TEST_CASE("bytes: sizedString - broken lengths fail and poison") {
    // The length may be missing, or longer than what follows.
    const std::vector<std::vector<std::uint8_t>> broken{
        {},
        {7, 0, 0, 0, 'h', 'i', 0}, // 7 > the bytes that follow
    };
    for (const auto& b : broken) {
        core::ByteReader r(b);
        CHECK(r.sizedString() == std::nullopt);
        CHECK_FALSE(r.ok());
    }

    // A stretched string in the middle of a longer payload still positions the cursor right, so the
    // field after it reads intact.
    ow::core::ByteWriter mid;
    mid.put(std::uint32_t{3}); // "ab" plus its terminator
    mid.cstring("ab");
    mid.put(std::uint8_t{0x2A});
    core::ByteReader m(std::move(mid).data());
    CHECK(m.sizedString() == std::string("ab"));
    CHECK(m.get<std::uint8_t>() == 0x2A);
}

TEST_CASE("bytes: sizedString - a zero length is an empty string, as the client reads it") {
    // CDataStore::GetDataInSitu (0x0047B6B0) bounds-checks 0 bytes, which always passes, so the
    // client takes such a name as empty and reads on. Failing here would drop the whole packet.
    const std::vector<std::uint8_t> zero{0, 0, 0, 0, 0x2A};
    core::ByteReader r(zero);
    CHECK(r.sizedString() == std::string());
    CHECK(r.ok());
    CHECK(r.get<std::uint8_t>() == 0x2A);
}
