#include "test_env.hpp"

#include "ow/core/bytes.hpp"
#include "ow/core/file.hpp"
#include "ow/ui/interface.hpp"
#include "ow/vfs/filesystem.hpp"

#include <StormLib.h>

#include <doctest/doctest.h>

#include <filesystem>
#include <memory>
#include <string>

// T-0413: the client's UI reads pass flags 1 to SFile_OpenFile (0x00424B50), and FUN_00424780 checks its
// scanned disk index before the MPQ chain (docs/re/vfs.md). A loose file must win over an archive entry.
TEST_CASE("ui: a loose file shadows the same path in an archive") {
    namespace fsys = std::filesystem;
    const auto root = ow::test::tempDir("ui-loose-shadow");
    std::error_code ec;
    fsys::remove_all(root, ec); // tempDir() persists between runs; SFileCreateArchive needs a fresh path
    const auto data = root / "Data";
    const auto loosePath = data / "enUS" / "Interface" / "GlueXML" / "Shadow.lua";
    fsys::create_directories(loosePath.parent_path());

    const std::string path = R"(Interface\GlueXML\Shadow.lua)";
    const std::string archived = "-- archived\n";
    const std::string loose = "-- loose\n";
    const auto source = root / "shadow-input.lua";
    REQUIRE(ow::core::writeFile(source, ow::core::asBytes(archived)).has_value());
    REQUIRE(ow::core::writeFile(loosePath, ow::core::asBytes(loose)).has_value());

    struct ArchiveCloser {
        void operator()(HANDLE h) const { SFileCloseArchive(h); }
    };
    HANDLE raw = nullptr;
    REQUIRE(SFileCreateArchive((data / "shadow.MPQ").c_str(), MPQ_CREATE_LISTFILE, 4, &raw));
    std::unique_ptr<void, ArchiveCloser> archive(raw);
    REQUIRE(SFileAddFile(archive.get(), source.c_str(), path.c_str(), MPQ_FILE_REPLACEEXISTING));
    archive.reset(); // flush before the read-only mount

    ow::vfs::FileSystem fs;
    REQUIRE(fs.mount(data / "shadow.MPQ"));
    CHECK(fs.mountClient(root) == 0); // no standard archives here; sets Data/<locale> and Data as loose roots
    const auto fromArchive = fs.read(path);
    REQUIRE(fromArchive.has_value());
    CHECK(std::string(ow::core::asChars(*fromArchive)) == archived);

    auto ui = ow::ui::Interface::create(fs, {});
    REQUIRE(ui.has_value());
    // The reader is the one FrameXML.toc, FrameScript::RunFile and SimpleHTML's file= use.
    const auto text = (*ui)->reader()(path);
    REQUIRE(text.has_value());
    CHECK(*text == loose);
    // The loose roots are case-insensitive and accept either separator, as in the client.
    CHECK((*ui)->reader()("interface/gluexml/shadow.LUA") == loose);
    fsys::remove_all(root, ec);
}
