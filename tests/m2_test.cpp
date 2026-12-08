#include "test_env.hpp"

#include "ow/formats/adt.hpp"
#include "ow/formats/m2.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/m2.hpp" // detail::passOf
#include "ow/world/m2_animation.hpp"
#include "ow/world/model_prep.hpp" // skinVertices
#include "ow/world/unit_animator.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <set>

using namespace ow::formats;

TEST_CASE("m2: anim paths") {
    CHECK(m2AnimPath("Character\\Human\\Male\\HumanMale.mdx", 4, 0) == "Character\\Human\\Male\\HumanMale0004-00.anim");
    CHECK(m2AnimPath("Foo.m2", 143, 12) == "Foo0143-12.anim");
}

TEST_CASE("m2: two-texture Mod_Mod2x selection (T-0299)") {
    M2Model m;
    m.globalFlags = 0x18; // global flag 0x8: the blend map at 0x130 replaces material[+1]
    m.materials.push_back({.flags = 0x11, .blendMode = 4});
    m.textures.resize(22); // the login model's first two layers point at slots 20 and 21
    m.textureLookup = {20, 21};
    m.texCoordLookup = {0, 1};
    m.textureTransformLookup = {-1, -1};
    m.textureCombinerCombos = {1, 1, 1, 4}; // signed-off login batch: raw shader 2 -> Mod, Mod2x
    M2Batch b;
    b.shaderId = 2;
    b.materialIndex = 0;
    b.textureCount = 2;
    b.textureComboIndex = 0;
    b.textureCoordComboIndex = 0;
    b.textureTransformComboIndex = 0;

    const auto selected = ow::world::detail::selectTwoTexture(m, b);
    REQUIRE(selected.has_value());
    CHECK(selected->firstTexture == 20);
    CHECK(selected->secondTexture == 21);
    CHECK(selected->combiner == ow::world::detail::TwoTextureCombiner::ModMod2x);

    // Neither env mapping nor a second-layer animation is part of the implemented case.
    m.textureTransformLookup = {-1, 2};
    CHECK_FALSE(ow::world::detail::selectTwoTexture(m, b).has_value());
    m.textureTransformLookup = {-1, -1};
    m.texCoordLookup = {0, -1};
    CHECK_FALSE(ow::world::detail::selectTwoTexture(m, b).has_value());
    m.texCoordLookup = {0, 3}; // a mapping above 2 is env (0x00836980 bit 0x8): Diffuse_T1_Env, not drawn here
    CHECK_FALSE(ow::world::detail::selectTwoTexture(m, b).has_value());
    // Without env 0x00836600 always picks Diffuse_T1_T2, which reads uv0 for texcoord[0] and uv1 for texcoord[1]
    // whatever the mapping 0..2 (its arbvp1 program: vertex.attrib[6] and [7]), so these are selected (T-0629).
    m.texCoordLookup = {1, 0};
    CHECK(ow::world::detail::selectTwoTexture(m, b).has_value());
    m.texCoordLookup = {0, 2};
    CHECK(ow::world::detail::selectTwoTexture(m, b).has_value());
    m.texCoordLookup = {0, 1};
    m.materials[0].blendMode = 0; // the client forces layer 0 to Opaque here
    REQUIRE(ow::world::detail::selectTwoTexture(m, b).has_value());
    CHECK(ow::world::detail::selectTwoTexture(m, b)->combiner == ow::world::detail::TwoTextureCombiner::OpaqueMod2x);
    m.materials[0].blendMode = 4;
    m.globalFlags = 0x10;
    CHECK_FALSE(ow::world::detail::selectTwoTexture(m, b).has_value());
}

TEST_CASE("m2: common two-texture shader pairs from client models (T-0552)" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto selectedBatch = [&](std::string_view path, std::size_t batch) {
        const auto model = parseM2(*fs.read(path));
        REQUIRE_MESSAGE(model.has_value(), path, ": ", (model ? "" : model.error()));
        const auto skin = parseM2Skin(*fs.read(m2SkinPath(path, 0)));
        REQUIRE(skin.has_value());
        REQUIRE(batch < skin->batches.size());
        return ow::world::detail::selectTwoTexture(*model, skin->batches[batch]);
    };

    const auto modMod = selectedBatch(R"(Interface\GLUES\MODELS\UI_MAINMENU_NORTHREND\UI_MainMenu_Northrend.m2)", 40);
    REQUIRE(modMod.has_value());
    CHECK(modMod->combiner == ow::world::detail::TwoTextureCombiner::ModMod);

    const auto opaqueMod2x = selectedBatch(R"(Environments\Stars\NexusRaid_RuneEffects_Starry.M2)", 16);
    REQUIRE(opaqueMod2x.has_value());
    CHECK(opaqueMod2x->combiner == ow::world::detail::TwoTextureCombiner::OpaqueMod2x);

    const auto mod2xMod2x =
        selectedBatch(R"(World\Expansion01\Doodads\TheExodar\PassiveDoodads\Crystals\Exodar_Crystal_Chandelier.M2)", 6);
    REQUIRE(mod2xMod2x.has_value());
    CHECK(mod2xMod2x->combiner == ow::world::detail::TwoTextureCombiner::Mod2xMod2x);

    // Batch 4 of the same chandelier has mappings (0, 2): still uv0/uv1, and the original draws it blown out to
    // white over the crystals (T-0629, live comparison in the Exodar's Vault of Lights).
    const auto mod2xMapped =
        selectedBatch(R"(World\Expansion01\Doodads\TheExodar\PassiveDoodads\Crystals\Exodar_Crystal_Chandelier.M2)", 4);
    REQUIRE(mod2xMapped.has_value());
    CHECK(mod2xMapped->combiner == ow::world::detail::TwoTextureCombiner::Mod2xMod2x);

    const auto modOpaque = selectedBatch(R"(World\Expansion02\Doodads\Nexus\nexus_octoroom04_conduit.M2)", 0);
    REQUIRE(modOpaque.has_value());
    CHECK(modOpaque->combiner == ow::world::detail::TwoTextureCombiner::ModOpaque);
}

TEST_CASE("m2: Northrend login sky's two layers" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    constexpr auto kPath = R"(Interface\Glues\Models\UI_MainMenu_Northrend\UI_MainMenu_Northrend.m2)";
    const auto m = parseM2(*fs.read(kPath));
    REQUIRE_MESSAGE(m.has_value(), kPath, ": ", (m ? "" : m.error()));
    const auto skin = parseM2Skin(*fs.read(m2SkinPath(kPath, 0)));
    REQUIRE(skin.has_value());
    REQUIRE(skin->batches.size() > 33);
    const auto selected = ow::world::detail::selectTwoTexture(*m, skin->batches[33]);
    REQUIRE(selected.has_value());
    CHECK(selected->combiner == ow::world::detail::TwoTextureCombiner::ModMod2x);
}

TEST_CASE("m2: animation data of Elwynn doodads" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    auto adt = parseAdt(*fs.read(adtPath("Azeroth", 32, 48)), false);
    REQUIRE(adt.has_value());
    std::set<std::string> models;
    for (const auto& d : adt->doodads) {
        models.insert(m2Path(d.model));
    }
    for (const auto& path : models) {
        auto m = parseM2(*fs.read(path));
        REQUIRE_MESSAGE(m.has_value(), path, ": ", (m ? "" : m.error()));
        CHECK_MESSAGE(m->findSequence(0).has_value(), path); // every doodad has a Stand
        for (const auto& v : m->vertices) {
            for (int k = 0; k < 4; ++k) {
                if (v.boneWeights[k] != 0) {
                    CHECK(v.boneIndices[k] < m->bones.size());
                }
            }
        }
        for (std::size_t i = 0; i < m->bones.size(); ++i) {
            CHECK(m->bones[i].parent < static_cast<int>(i));
        }
        for (const auto& b : m->bones) {
            for (const auto& keys : b.rotation.sequences) {
                CHECK(std::ranges::is_sorted(keys.times));
                for (const auto& q : keys.values) {
                    CHECK(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3] == doctest::Approx(1.0).epsilon(0.01));
                }
            }
        }
    }

    // The lamp post: two billboarded bones (one spherical, one cylindrical) and a global loop.
    auto lamp = parseM2(*fs.read(R"(World\Azeroth\Elwynn\PassiveDoodads\LampPost\LampPost.m2)"));
    REQUIRE(lamp.has_value());
    CHECK(lamp->bones.size() == 6);
    CHECK(std::ranges::count_if(lamp->bones, [](const M2Bone& b) { return (b.flags & 0x78) != 0; }) == 2);
    CHECK(lamp->globalLoops.size() == 1);
    // The waterfall scrolls its texture with two texture transforms.
    auto fall = parseM2(*fs.read(R"(World\Azeroth\Elwynn\PassiveDoodads\Waterfall\ElwynnTallWaterfall01.m2)"));
    REQUIRE(fall.has_value());
    CHECK(fall->textureTransforms.size() == 2);
    CHECK_FALSE(fall->textureTransforms[0].translation.empty());
}

TEST_CASE("m2: external .anim sequences of HumanMale" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const std::string path = R"(Character\Human\Male\HumanMale.m2)";
    const auto bytes = fs.read(path);
    REQUIRE(bytes.has_value());
    auto m = parseM2(*bytes);
    REQUIRE(m.has_value());
    CHECK(m->bones.size() == 138);
    CHECK(m->sequences.size() == 156);
    const auto stand = m->findSequence(0);
    REQUIRE(stand.has_value());
    CHECK_FALSE(m->isExternal(*stand));
    // Stand's own box is the man (2.13 yards tall); the header's covers every animation (3.38).
    CHECK(m->sequences[*stand].bounds[5] == doctest::Approx(2.1292f));
    CHECK(m->sequences[*stand].bounds[2] == doctest::Approx(-0.0007f).epsilon(0.01));
    CHECK(m->bounds[5] == doctest::Approx(3.3836f));
    // Its cameras by type through the lookup (0x00827960): the portrait's and the character info one the
    // PlayerModel frames look through (T-0348).
    REQUIRE(m->findCamera(0) != nullptr);
    CHECK(m->findCamera(0)->type == 0);
    REQUIRE(m->findCamera(1) != nullptr);
    CHECK(m->findCamera(1)->type == 1);
    CHECK(m->findCamera(7) == nullptr);

    // The model events' key times (T-0150): SpellCastDirected (53, sequence 76, 1000 ms) fires $CSL at 200 ms, where
    // the missile leaves the left hand (decoded by hand with struct.unpack from the event's M2TrackBase at +24).
    const auto* csl = m->findEvent(0x4C534324);
    REQUIRE(csl != nullptr);
    CHECK(csl->globalSequence == -1);
    REQUIRE(csl->times.size() == m->sequences.size());
    CHECK(m->sequences[76].id == 53);
    CHECK(csl->times[76] == std::vector<std::uint32_t>{200});
    {
        ow::world::UnitAnimator animator(*m);
        REQUIRE(animator.setAnimation(53, false));
        animator.advance(150.0);
        CHECK(animator.firedEvents().empty());
        animator.advance(100.0);
        CHECK(std::ranges::contains(animator.firedEvents(), 0x4C534324u));
        animator.advance(100.0);
        CHECK_FALSE(std::ranges::contains(animator.firedEvents(), 0x4C534324u));
    }

    // Walk (4) is in the .m2; EmoteBow (66) lives in HumanMale0066-00.anim: no keys until it is loaded.
    REQUIRE(m->findSequence(4).has_value());
    CHECK_FALSE(m->isExternal(*m->findSequence(4)));
    const auto bow = m->findSequence(66);
    REQUIRE(bow.has_value());
    REQUIRE(m->isExternal(*bow));
    const auto keyed = [&](std::size_t s) {
        return std::ranges::count_if(m->bones, [&](const M2Bone& b) {
            return s < b.rotation.sequences.size() && !b.rotation.sequences[s].values.empty();
        });
    };
    CHECK(keyed(*stand) > 0);
    CHECK(keyed(*bow) == 0);
    const auto& seq = m->sequences[*bow];
    const auto anim = fs.read(m2AnimPath(path, seq.id, seq.variation));
    REQUIRE(anim.has_value());
    auto loaded = loadM2Anim(*m, *bytes, *bow, *anim);
    REQUIRE_MESSAGE(loaded.has_value(), (loaded ? "" : loaded.error()));
    CHECK(keyed(*bow) > 20);
    for (const auto& b : m->bones) {
        if (*bow < b.rotation.sequences.size()) {
            for (const auto t : b.rotation.sequences[*bow].times) {
                CHECK(t <= seq.duration);
            }
        }
    }
}

TEST_CASE("m2: track sampling and bone matrices") {
    using namespace ow::world;
    M2Model m;
    m.globalLoops = {1000};
    m.sequences.resize(1);
    m.sequences[0].duration = 2000;

    // Bone 0: rotates 90 degrees about z between 0 and 1000 ms, around pivot (1, 0, 0).
    M2Bone root;
    root.pivot = {1.0f, 0.0f, 0.0f};
    root.rotation.interpolation = 1;
    const float h = std::sqrt(0.5f);
    root.rotation.sequences = {{.times = {0, 1000}, .values = {M2Quat{0, 0, 0, 1}, M2Quat{0, 0, h, h}}}};
    // Bone 1: child, translates +2 z on a global loop (step), pivot at the origin.
    M2Bone child;
    child.parent = 0;
    child.translation.interpolation = 0;
    child.translation.globalSequence = 0;
    child.translation.sequences = {{.times = {0, 500}, .values = {M2Vec3{0, 0, 0}, M2Vec3{0, 0, 2}}}};
    m.bones = {root, child};

    CHECK(hasAnimatedBones(m, 0));
    CHECK_FALSE(hasBillboards(m));

    std::array<glm::mat4, 2> out{};
    computeBoneMatrices(m, {.sequence = 0, .time = 1000, .global = 250}, out);
    // (2, 0, 0) is 1 from the pivot along x; after 90 degrees it is at (2 - s^2, s^2, 0), where s is the length the
    // client's approximate normalize (0x00982570) leaves a unit quaternion: 1.02143 - 0.53252 * (1 - 0.95906)
    // = 0.999637 (constants 0x3F82BE62, 0x3F0852F8, 0x3F758559), so s^2 = 0.999274.
    const glm::vec3 p = glm::vec3(out[0] * glm::vec4(2, 0, 0, 1));
    CHECK(p.x == doctest::Approx(1.000726f).epsilon(1e-6f));
    CHECK(p.y == doctest::Approx(0.999274f).epsilon(1e-6f));
    // Halfway the client lerps the keys (0x00982630): (0, 0, h/2, (1+h)/2), len2 0.853553 <= 0.91521 so one Newton
    // step gives s = 1.082278 (a unit quaternion would need 1.082392); 45 degrees at that length rotates (1, 0, 0)
    // to (1 - 2 z^2, 2 w z) = (0.707169, 0.706957).
    computeBoneMatrices(m, {.sequence = 0, .time = 500, .global = 250}, out);
    const glm::vec3 q = glm::vec3(out[0] * glm::vec4(2, 0, 0, 1));
    CHECK(q.x == doctest::Approx(1.707169f).epsilon(1e-6f));
    CHECK(q.y == doctest::Approx(0.706957f).epsilon(1e-6f));
    // The child steps (no interpolation) on the global clock: 250 -> 0, 750 -> 2, 1750 (looped) -> 2.
    computeBoneMatrices(m, {.sequence = 0, .time = 0, .global = 250}, out);
    CHECK(glm::vec3(out[1][3]).z == doctest::Approx(0.0f));
    computeBoneMatrices(m, {.sequence = 0, .time = 0, .global = 1750}, out);
    CHECK(glm::vec3(out[1][3]).z == doctest::Approx(2.0f));

    // Spherical billboard: the bone's x axis points towards the camera.
    m.bones[0].flags = 0x8;
    CHECK(hasBillboards(m));
    const glm::mat3 cameraToModel(glm::vec3(0, 1, 0), glm::vec3(-1, 0, 0), glm::vec3(0, 0, 1));
    computeBoneMatrices(m, {.sequence = 0, .time = 0, .global = 0}, out, &cameraToModel);
    const glm::vec3 x = glm::vec3(out[0] * glm::vec4(2, 0, 0, 1)) - glm::vec3(out[0] * glm::vec4(1, 0, 0, 1));
    CHECK(x.x == doctest::Approx(0.0f));
    CHECK(x.y == doctest::Approx(1.0f));
    CHECK(glm::vec3(out[0] * glm::vec4(1, 0, 0, 1)).x == doctest::Approx(1.0f)); // pivot stays put

    // Texture transform: translation scrolls uv.
    M2TextureTransform tt;
    tt.translation.interpolation = 1;
    tt.translation.sequences = {{.times = {0, 2000}, .values = {M2Vec3{0, 0, 0}, M2Vec3{1, 0, 0}}}};
    const glm::mat4 uv = textureMatrix(tt, {.sequence = 0, .time = 1000, .global = 0}, m.globalLoops);
    CHECK((uv * glm::vec4(0.25f, 0.5f, 0, 1)).x == doctest::Approx(0.75f));
}

TEST_CASE("m2: the client's track evaluator (0x008284D0, 0x00982630, 0x0082B460)") {
    using namespace ow::world;
    const AnimTime at0{.sequence = 0, .time = 0};
    // Step quaternion keys are taken as stored, unnormalized (0x00828680 returns the key).
    M2Track<M2Quat> stepped;
    stepped.sequences = {{.times = {0}, .values = {M2Quat{0, 0, 0, 2}}}};
    CHECK(sampleTrack(stepped, at0, {}, glm::quat(1, 0, 0, 0)).w == 2.0f);
    // A linear track's lone key still goes through the lerp and the approximate normalize: 1.02143 - 0.53252 *
    // (1 - 0.95906) = 0.999637.
    M2Track<M2Quat> lone;
    lone.interpolation = 1;
    lone.sequences = {{.times = {0}, .values = {M2Quat{0, 0, 0, 1}}}};
    CHECK(sampleTrack(lone, at0, {}, glm::quat(1, 0, 0, 0)).w == doctest::Approx(0.999637f).epsilon(1e-6f));
    // A sequence past the track's count reads sequence 0's keys, not the default.
    M2Track<float> one;
    one.interpolation = 1;
    one.sequences = {{.times = {0}, .values = {5.0f}}};
    CHECK(sampleTrack(one, AnimTime{.sequence = 3, .time = 0}, {}, -1.0f) == 5.0f);
    // Bezier: the tangents are control points. P0 0, P0.out 1, P1.in 1, P1 0: at f 1/4 the weights are
    // 27/64, 27/64, 9/64, 1/64 -> 27/64 + 9/64 = 0.5625; at f 1/2, 3/8 + 3/8 = 0.75.
    M2Track<float> bezier;
    bezier.interpolation = 2;
    bezier.sequences = {
        {.times = {0, 1000}, .values = {0.0f, 0.0f}, .inTangents = {0.0f, 1.0f}, .outTangents = {1.0f, 0.0f}},
    };
    CHECK(sampleTrack(bezier, AnimTime{.sequence = 0, .time = 250}, {}, 0.0f) == doctest::Approx(0.5625f));
    CHECK(sampleTrack(bezier, AnimTime{.sequence = 0, .time = 500}, {}, 0.0f) == doctest::Approx(0.75f));
    // Hermite: tangents as slopes, unscaled by the span. P0 0, P0.out 1, P1.in 0, P1 1 at f 1/2:
    // h00 1/2 * 0 + h10 1/8 * 1 + h11 -1/8 * 0 + h01 1/2 * 1 = 0.625.
    M2Track<float> hermite = bezier;
    hermite.interpolation = 3;
    hermite.sequences = {
        {.times = {0, 1000}, .values = {0.0f, 1.0f}, .inTangents = {0.0f, 0.0f}, .outTangents = {1.0f, 0.0f}},
    };
    CHECK(sampleTrack(hermite, AnimTime{.sequence = 0, .time = 500}, {}, 0.0f) == doctest::Approx(0.625f));
}

TEST_CASE("m2: the human fly-by camera is a Bezier spline" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto bytes = fs.read(R"(Cameras\FlyByHuman.m2)");
    REQUIRE(bytes.has_value());
    const auto m = parseM2(*bytes);
    REQUIRE(m.has_value());
    REQUIRE_FALSE(m->cameras.empty());
    const auto& track = m->cameras[0].position;
    CHECK(track.interpolation == 2);
    REQUIRE_FALSE(track.sequences.empty());
    const auto& k = track.sequences[0];
    REQUIRE(k.values.size() == 20);
    REQUIRE(k.inTangents.size() == 20);
    REQUIRE(k.outTangents.size() == 20);
    // The curve passes through its keys; inside the first segment it is the cubic Bezier
    // (1-f)^3 P0 + 3 f (1-f)^2 P0.out + 3 f^2 (1-f) P1.in + f^3 P1.
    const auto at = [&](std::uint32_t ms) {
        return ow::world::sampleTrack(track, ow::world::AnimTime{.sequence = 0, .time = ms}, m->globalLoops,
                                      glm::vec3(0.0f));
    };
    CHECK(at(k.times[1]).x == doctest::Approx(k.values[1][0]));
    const std::uint32_t mid = k.times[0] + ((k.times[1] - k.times[0]) / 2);
    const float f = static_cast<float>(mid - k.times[0]) / static_cast<float>(k.times[1] - k.times[0]);
    const float g = 1.0f - f;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float expect = (g * g * g * k.values[0][axis]) + (3.0f * f * g * g * k.outTangents[0][axis]) +
                             (3.0f * f * f * g * k.inTangents[1][axis]) + (f * f * f * k.values[1][axis]);
        CHECK(at(mid)[static_cast<glm::length_t>(axis)] == doctest::Approx(expect).epsilon(1e-4f));
    }
}

TEST_CASE("m2: blending two poses") {
    using namespace ow::world;
    M2Model m;
    m.sequences.resize(2);
    m.sequences[0].duration = m.sequences[1].duration = 1000;
    M2Bone b;
    b.translation.interpolation = 1;
    b.translation.sequences = {
        {.times = {0}, .values = {M2Vec3{0, 0, 0}}},
        {.times = {0}, .values = {M2Vec3{0, 0, 4}}},
    };
    m.bones = {b};
    std::array<glm::mat4, 1> out{};
    const AnimBlend half{.from = {.sequence = 1, .time = 0, .global = 0}, .weight = 0.5f};
    computeBoneMatrices(m, {.sequence = 0, .time = 0, .global = 0}, out, nullptr, &half);
    CHECK(out[0][3].z == doctest::Approx(2.0f));
    const AnimBlend none{.from = {.sequence = 1, .time = 0, .global = 0}, .weight = 0.0f};
    computeBoneMatrices(m, {.sequence = 0, .time = 0, .global = 0}, out, nullptr, &none);
    CHECK(out[0][3].z == doctest::Approx(0.0f));
}

TEST_CASE("m2: unkeyed bones keep the parent's pose") {
    using namespace ow::world;
    M2Model m;
    m.sequences.resize(1);
    m.sequences[0].duration = 1000;

    M2Bone root;
    root.pivot = {3.0f, 4.0f, 5.0f}; // an unkeyed pivot cancels itself: the root stays in bind pose
    M2Bone animated;
    animated.rotation.interpolation = 1;
    const float h = std::sqrt(0.5f);
    animated.rotation.sequences = {{.times = {0, 1000}, .values = {M2Quat{0, 0, 0, 1}, M2Quat{0, 0, h, h}}}};
    M2Bone child; // unkeyed, parented to the animated bone
    child.parent = 1;
    child.pivot = {7.0f, 8.0f, 9.0f};
    M2Bone twisted; // unkeyed, but an override rotates it (T-0387)
    twisted.parent = 1;
    m.bones = {root, animated, child, twisted};

    std::array<glm::mat4, 4> out{};
    computeBoneMatrices(m, {.sequence = 0, .time = 1000, .global = 0}, out);
    CHECK(out[0] == glm::mat4(1.0f));
    CHECK(out[2] == out[1]);
    CHECK(out[3] == out[1]);

    const std::array<BoneRotation, 1> extra{
        BoneRotation{
            .bone = 3,
            .rotation = glm::angleAxis(glm::half_pi<float>(), glm::vec3(0.0f, 0.0f, 1.0f)),
        },
    };
    computeBoneMatrices(m, {.sequence = 0, .time = 1000, .global = 0}, out, nullptr, nullptr, extra);
    CHECK(out[2] == out[1]); // the override only names bone 3
    CHECK(out[3] != out[1]);
    const glm::vec3 at = glm::vec3(out[3] * glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
    // The override's exact 90 degrees, then the parent's key-end 90 degrees at the client's normalized length
    // s^2 = 0.999274 (see "track sampling and bone matrices"): (0, 1, 0) -> (-s^2, 1 - s^2).
    CHECK(at.x == doctest::Approx(-0.999274f).epsilon(1e-6f));
    CHECK(at.y == doctest::Approx(0.000726f).epsilon(1e-3f));
}

TEST_CASE("m2: attachment points of HumanFemale" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto bytes = fs.read(R"(Character\Human\Female\HumanFemale.m2)");
    REQUIRE(bytes.has_value());
    const auto m = parseM2(*bytes);
    REQUIRE(m.has_value());
    REQUIRE_FALSE(m->attachments.empty());
    // The lookup table and the records agree, and every bone exists: the 40-byte layout is right.
    for (std::size_t id = 0; id < m->attachmentLookup.size(); ++id) {
        if (m->attachmentLookup[id] < 0) {
            continue;
        }
        const auto* a = m->findAttachment(static_cast<std::uint32_t>(id));
        REQUIRE(a != nullptr);
        CHECK(a->id == id);
        CHECK(a->bone < m->bones.size());
    }
    // Hands at about hip height and to the sides, the helm point on top of the head.
    const auto* right = m->findAttachment(1);
    const auto* left = m->findAttachment(2);
    const auto* helm = m->findAttachment(11);
    REQUIRE(right != nullptr);
    REQUIRE(left != nullptr);
    REQUIRE(helm != nullptr);
    CHECK(right->position[2] > 0.5f);
    CHECK(right->position[2] < 1.3f);
    CHECK(right->position[1] * left->position[1] < 0.0f); // opposite sides
    CHECK(helm->position[2] > 1.5f);
}

TEST_CASE("m2: particle emitters of the Stormwind brazier" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto bytes = fs.read(R"(World\GENERIC\DWARF\PASSIVE DOODADS\Braziers\StormwindDwarfBrazier.m2)");
    REQUIRE(bytes.has_value());
    const auto m = parseM2(*bytes);
    REQUIRE(m.has_value());
    REQUIRE(m->particleEmitters.size() >= 2);
    // Smoke: a plane emitter on an 8x8 sprite sheet, alpha-blended, 6 per second for 3.77 s.
    const auto& smoke = m->particleEmitters[0];
    CHECK(smoke.emitterType == 1);
    CHECK(smoke.blendMode == 2);
    CHECK(smoke.tileRows == 8);
    CHECK(smoke.tileColumns == 8);
    REQUIRE(smoke.texture < m->textures.size());
    CHECK(m->textures[smoke.texture].filename == "SPELLS\\TOONSMOKE16.BLP");
    REQUIRE_FALSE(smoke.emissionRate.sequences.empty());
    REQUIRE_FALSE(smoke.emissionRate.sequences[0].values.empty());
    CHECK(smoke.emissionRate.sequences[0].values[0] == doctest::Approx(6.0f));
    CHECK(smoke.lifespan.sequences[0].values[0] == doctest::Approx(3.77f));
    // Life curves: three keys at 0, 0.5 and 1; the smoke fades out at the end.
    REQUIRE(smoke.alpha.times.size() == 3);
    CHECK(smoke.alpha.times[1] == doctest::Approx(0.5f).epsilon(0.001));
    CHECK(smoke.alpha.values[2] == doctest::Approx(0.0f));
    // Embers: additive, with drag.
    const auto& embers = m->particleEmitters[1];
    CHECK(embers.blendMode == 4);
    CHECK(embers.drag == doctest::Approx(0.25f));
}

// Ribbons (M2Ribbon, 176 bytes). The client indexes them with that stride and reads the materials
// M2Array's pointer at +0x20 (FUN_00820F40, the "Ribbon: model=%s index=%d" setup), so stride and
// the 0x1C materials array are the client's; the other offsets follow wowdev.wiki's M2Ribbon. A
// shifted offset turns these round numbers into garbage.
TEST_CASE("m2: the ribbon of the rocket missile" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto bytes = fs.read("SPELLS\\Missle_rocket02.M2");
    REQUIRE(bytes.has_value());
    const auto m = parseM2(*bytes);
    REQUIRE(m.has_value());
    REQUIRE(m->ribbons.size() == 1);
    const auto& r = m->ribbons[0];
    CHECK(r.id == -1);
    CHECK(r.bone == 7);
    REQUIRE(r.textures.size() == 1);
    REQUIRE(r.materials.size() == 1);
    CHECK(r.textures[0] < m->textures.size());
    CHECK(r.materials[0] < m->materials.size());
    CHECK(r.edgesPerSecond == doctest::Approx(15.0f));
    CHECK(r.edgeLifetime == doctest::Approx(0.43f));
    CHECK(r.gravity == 0.0f);
    CHECK(r.tileRows == 1);
    CHECK(r.tileColumns == 1);
    REQUIRE_FALSE(r.heightAbove.empty());
    REQUIRE_FALSE(r.alpha.empty());
    CHECK(r.heightAbove.sequences[0].values[0] == doctest::Approx(2.0f / 9.0f));
    CHECK(r.heightBelow.sequences[0].values[0] == doctest::Approx(2.0f / 9.0f));
    CHECK(r.alpha.sequences[0].values[0] == doctest::Approx(0.5f).epsilon(0.001)); // fixed16 0x4000
}

// The login screen's background: its camera and light, decoded by hand from the file's bytes (python
// struct over the 0x110 and 0x108 records). The camera's keys are spline triples although it interpolates
// linearly; read with the value-only stride, every second key would be a tangent.
TEST_CASE("m2: the login background's camera and light" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto bytes = fs.read(R"(Interface\Glues\Models\UI_MainMenu_Northrend\UI_MainMenu_Northrend.m2)");
    REQUIRE(bytes.has_value());
    const auto m = parseM2(*bytes);
    REQUIRE(m.has_value());
    REQUIRE(m->cameras.size() == 1);
    const auto& c = m->cameras[0];
    CHECK(c.type == -1);
    CHECK(c.fov == doctest::Approx(2.0943952f)); // 120 degrees, diagonal
    CHECK(c.farClip == doctest::Approx(2777.7778f));
    CHECK(c.nearClip == doctest::Approx(0.2222222f));
    CHECK(c.positionBase[0] == doctest::Approx(11.117126f));
    CHECK(c.targetBase[0] == doctest::Approx(-10.284618f));
    CHECK(c.targetBase[2] == doctest::Approx(2.441488f));
    CHECK(c.position.interpolation == 1);
    REQUIRE(c.position.sequences.size() == 1);
    const auto& keys = c.position.sequences[0];
    REQUIRE(keys.times.size() == 93);
    REQUIRE(keys.values.size() == 93);
    CHECK(keys.times[1] == 6133);
    CHECK(keys.times.back() == 66667);
    CHECK(keys.values[2][2] == doctest::Approx(-0.0025912f)); // a shake in z
    CHECK(keys.values[3][2] == doctest::Approx(0.0010262f));
    REQUIRE(c.roll.sequences.size() == 1);
    REQUIRE(c.roll.sequences[0].values.size() == 2);
    CHECK(c.roll.sequences[0].values[1] == doctest::Approx(6.2831855f));

    REQUIRE(m->lights.size() == 1);
    const auto& l = m->lights[0];
    CHECK(l.type == 0);
    CHECK(l.bone == 230);
    REQUIRE_FALSE(l.ambientColor.empty());
    CHECK(l.ambientColor.sequences[0].values[0][2] == doctest::Approx(0.9294118f));
    CHECK(l.ambientIntensity.sequences[0].values[0] == doctest::Approx(1.3f));
    CHECK(l.diffuseIntensity.sequences[0].values[0] == 0.0f);
    CHECK(l.attenuationEnd.sequences[0].values[0] == doctest::Approx(277.77777f));
}

// Every ribbon the spell models ship: the fields must be in range, which they are not when an
// offset slips (the static floats would read neighbouring arrays' counts and offsets).
TEST_CASE("m2: every spell model's ribbons are in range" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    std::vector<std::string> names;
    fs.list("Spells\\*.m2", [&](std::string_view name) { names.emplace_back(name); });
    REQUIRE(names.size() > 100);
    std::size_t ribbons = 0;
    std::size_t bad = 0;
    for (const auto& name : names) {
        const auto bytes = fs.read(name);
        if (!bytes) {
            continue;
        }
        const auto m = parseM2(*bytes);
        if (!m) {
            continue;
        }
        for (const auto& r : m->ribbons) {
            ++ribbons;
            const auto inUnit = [](float v) { return v >= 0.0f && v <= 1.0f; };
            const auto trackIn = [](const auto& track, auto ok) {
                return std::ranges::all_of(track.sequences,
                                           [&](const auto& k) { return std::ranges::all_of(k.values, ok); });
            };
            const bool good =
                r.bone < m->bones.size() &&
                std::ranges::all_of(
                    r.textures, [&](auto t) { return t < m->textures.size(); }) &&
                std::ranges::all_of(
                    r.materials, [&](auto t) { return t < m->materials.size(); }) &&
                r.edgesPerSecond >= 0.0f && r.edgesPerSecond <= 1000.0f && r.edgeLifetime >= 0.0f &&
                r.edgeLifetime <= 100.0f && std::abs(r.gravity) <= 1000.0f && r.tileRows >= 1 && r.tileRows <= 64 &&
                r.tileColumns >= 1 && r.tileColumns <= 64 && trackIn(r.alpha, inUnit) &&
                trackIn(
                    r.color, [&](const M2Vec3& c) { return inUnit(c[0]) && inUnit(c[1]) && inUnit(c[2]); }) &&
                trackIn(
                    r.heightAbove, [](float v) { return std::abs(v) <= 100.0f; }) &&
                trackIn(
                    r.heightBelow, [](float v) { return std::abs(v) <= 100.0f; }) &&
                trackIn(r.visible, [](std::uint8_t v) { return v <= 1; });
            if (!good && ++bad <= 5) {
                FAIL_CHECK("ribbon out of range in ", name); // name the first few
            }
        }
    }
    CHECK(ribbons > 100);
    CHECK(bad == 0);
}

TEST_CASE("m2: a material's blend mode picks the pipeline pass") {
    using ow::world::detail::passOf;
    CHECK(passOf(0) == 0); // opaque
    CHECK(passOf(1) == 0); // alpha key
    CHECK(passOf(3) == 2); // additive
    CHECK(passOf(4) == 2); // the other additive mode
    CHECK(passOf(2) == 1); // alpha
    CHECK(passOf(5) == 1); // mod, approximated as alpha
    CHECK(passOf(6) == 1); // mod2x, approximated as alpha
}

TEST_CASE("m2: a blended batch's sort distance (CM2Scene 0x00821A20)") {
    using ow::world::detail::batchSortDistance;
    const glm::vec3 forward(1.0f, 0.0f, 0.0f);
    const glm::vec3 ahead(10.0f, 0.0f, 0.0f);
    CHECK(batchSortDistance(ahead, 4.0f, 0x10, forward) == doctest::Approx(100.0f)); // flags 0x10: the centre
    CHECK(batchSortDistance(ahead, 4.0f, 0x01, forward) == doctest::Approx(36.0f));  // near side: 10 - 4
    CHECK(batchSortDistance(ahead, 4.0f, 0x02, forward) == doctest::Approx(196.0f)); // far side: 10 + 4
    CHECK(batchSortDistance(ahead, 4.0f, 0x03, forward) == doctest::Approx(36.0f));  // flag 1 wins
    // A sphere around the camera: its near side is behind it and sorts negative (drawn last).
    CHECK(batchSortDistance(glm::vec3(2.0f, 0.0f, 0.0f), 5.0f, 0x01, forward) == doctest::Approx(-9.0f));
    // Without a flag a centre behind the camera keeps its plain distance.
    CHECK(batchSortDistance(glm::vec3(-3.0f, 0.0f, 0.0f), 5.0f, 0x00, forward) == doctest::Approx(9.0f));
}

TEST_CASE("m2: blended batches back to front, then priority plane, model, material layer (0x0081EF30)") {
    using ow::world::detail::BlendedKey;
    using ow::world::detail::drawsBefore;
    const BlendedKey far{.key = 100.0f, .batchKey = 100.0f};
    const BlendedKey near{.key = 4.0f, .batchKey = 4.0f};
    CHECK(drawsBefore(far, near));
    CHECK_FALSE(drawsBefore(near, far));
    // At one distance the lower priority plane first, before the batch's own distance.
    const BlendedKey plane0{.key = 50.0f, .batchKey = 1.0f, .priorityPlane = 0};
    const BlendedKey plane3{.key = 50.0f, .batchKey = 90.0f, .priorityPlane = 3};
    CHECK(drawsBefore(plane0, plane3));
    // A model's own batches at its distance (global flag 0x10): by their own distance, far first.
    const BlendedKey inner{.key = 50.0f, .batchKey = 10.0f, .order = 1};
    const BlendedKey outer{.key = 50.0f, .batchKey = 20.0f, .order = 1};
    CHECK(drawsBefore(outer, inner));
    // Then by model, then material layer: a layered material's base first.
    const BlendedKey base{.key = 50.0f, .batchKey = 10.0f, .order = 1, .materialLayer = 0, .batch = 3};
    const BlendedKey layer{.key = 50.0f, .batchKey = 10.0f, .order = 1, .materialLayer = 1, .batch = 2};
    CHECK(drawsBefore(base, layer));
    const BlendedKey firstModel{.key = 50.0f, .batchKey = 10.0f, .order = 0, .materialLayer = 1};
    CHECK(drawsBefore(firstModel, base));
    CHECK_FALSE(drawsBefore(base, base));
    // A zfill model's depth-only copies (element flag 1, B = FLT_MAX) at its distance come before its colour
    // batches, whatever their priority plane; a farther model still draws first.
    const BlendedKey depth{.key = 50.0f, .batchKey = 3.4e38f, .depthOnly = true, .order = 1, .priorityPlane = 2};
    const BlendedKey colour{.key = 50.0f, .batchKey = 10.0f, .order = 1, .priorityPlane = 0};
    CHECK(drawsBefore(depth, colour));
    CHECK_FALSE(drawsBefore(colour, depth));
    CHECK(drawsBefore(far, BlendedKey{.key = 4.0f, .depthOnly = true}));
}

TEST_CASE("m2: a doodad under 15 yards loses the zfill prepass (CMapEntity_ModelBounds 0x007BDB10)") {
    using ow::world::detail::keepsZFill;
    // The longest side of the placed box: 15 keeps it (size class 3), just under does not.
    CHECK(keepsZFill(glm::mat3(1.0f), glm::vec3(15.0f, 1.0f, 1.0f)));
    CHECK_FALSE(keepsZFill(glm::mat3(1.0f), glm::vec3(14.9f, 14.9f, 14.9f)));
    CHECK(keepsZFill(glm::mat3(2.0f), glm::vec3(8.0f, 1.0f, 1.0f))); // the placement's scale counts
    // Turned 45 degrees about z, a 12 x 12 box spans 12 * sqrt(2) = 16.97 along x and y.
    const float c = std::sqrt(0.5f);
    const glm::mat3 turned(glm::vec3(c, c, 0.0f), glm::vec3(-c, c, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    CHECK(keepsZFill(turned, glm::vec3(12.0f, 12.0f, 1.0f)));
    CHECK_FALSE(keepsZFill(glm::mat3(1.0f), glm::vec3(12.0f, 12.0f, 1.0f)));
}

TEST_CASE("m2: the login background's sort centres" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto bytes = fs.read(R"(Interface\Glues\Models\UI_MainMenu_Northrend\UI_MainMenu_Northrend00.skin)");
    REQUIRE(bytes.has_value());
    const auto skin = ow::formats::parseM2Skin(*bytes);
    REQUIRE(skin.has_value());
    // Decoded with Python's struct from the extracted file (sections at 0x1C, 48 bytes each; batches at 0x24).
    REQUIRE(skin->sections.size() == 61);
    const auto& sky = skin->sections[19]; // a sky bowl: a big sphere round the scene
    CHECK(sky.centreBone == 0);
    CHECK(sky.sortCentre[0] == doctest::Approx(3.5578f).epsilon(1e-4));
    CHECK(sky.sortCentre[1] == doctest::Approx(5.7746f).epsilon(1e-4));
    CHECK(sky.sortCentre[2] == doctest::Approx(12.0878f).epsilon(1e-4));
    CHECK(sky.sortRadius == doctest::Approx(78.5494f).epsilon(1e-4));
    CHECK(skin->sections[3].centreBone == 99);
    CHECK(skin->sections[3].sortRadius == doctest::Approx(1.6872f).epsilon(1e-4));
    REQUIRE(skin->batches.size() == 64);
    CHECK(skin->batches[57].flags == 10); // 8 | 2: sorted from the far side
    CHECK(skin->batches[57].priorityPlane == 10);
    CHECK(skin->batches[3].materialLayer == 1);
    CHECK(skin->batches[33].priorityPlane == 3);
}

TEST_CASE("m2: skin vertices in the skin's order, bones outside the skeleton dropped") {
    ow::formats::M2Model m2;
    m2.bones.resize(2);
    m2.vertices.resize(2);
    m2.vertices[0] = {
        .position = {0.0f, 1.0f, 2.0f},
        .boneWeights = {128, 127, 1, 0},
        .boneIndices = {0, 1, 2, 0}, // index 2 is past the two bones
        .normal = {0.0f, 1.0f, 0.0f},
        .uv0 = {0.25f, 0.5f},
    };
    m2.vertices[1] = {
        .position = {3.0f, 4.0f, 5.0f},
        .boneWeights = {255, 0, 0, 0},
        .boneIndices = {1, 0, 0, 0},
        .normal = {0.0f, 0.0f, 1.0f},
        .uv0 = {1.0f, 0.0f},
    };
    ow::formats::M2Skin skin;
    skin.vertices = {1, 0}; // the skin's order is the model's backwards

    const auto out = ow::world::skinVertices(m2, skin);
    REQUIRE(out.has_value());
    REQUIRE(out->size() == 2);
    const auto& first = (*out)[0];
    CHECK(first.pos[0] == 3.0f);
    CHECK(first.pos[1] == 4.0f);
    CHECK(first.pos[2] == 5.0f);
    CHECK(first.normal[2] == 1.0f);
    CHECK(first.uv[0] == 1.0f);
    CHECK(first.uv[1] == 0.0f);
    CHECK(first.bones[0] == 1);
    CHECK(first.weights[0] == 255);
    const auto& second = (*out)[1];
    CHECK(second.bones[0] == 0);
    CHECK(second.bones[1] == 1);
    CHECK(second.bones[2] == 0);
    CHECK(second.weights[0] == 128);
    CHECK(second.weights[1] == 127);
    CHECK(second.weights[2] == 0);
    CHECK(second.pos[0] == 0.0f);

    // A skin index past the model's vertices is an error, not a crash.
    skin.vertices = {0, 5};
    CHECK_FALSE(ow::world::skinVertices(m2, skin));
}

TEST_CASE("m2: resident keys keep a failed key apart and for good") {
    ow::world::ResidentKeys keys;
    keys.add("a.m2");
    keys.fail("broken.m2");
    CHECK(keys.contains("a.m2"));
    CHECK_FALSE(keys.failed("a.m2"));
    CHECK(keys.failed("broken.m2"));
    CHECK_FALSE(keys.contains("broken.m2"));
    keys.remove("broken.m2"); // freeing a model does not make a failed file loadable
    CHECK(keys.failed("broken.m2"));
    keys.remove("a.m2");
    CHECK_FALSE(keys.contains("a.m2"));
}

// The view through an M2 camera (T-0242): eye = base + track, looking at the target; the diagonal field of
// view becomes a vertical one for the frame's aspect. Numbers of the login background's camera.
TEST_CASE("m2: the view through a model's camera") {
    M2Camera c;
    c.fov = 2.0943952f;
    c.nearClip = 0.2222222f;
    c.farClip = 2777.7778f;
    c.positionBase = {11.117126f, -0.035033f, 2.441488f};
    c.targetBase = {-10.284618f, -0.035033f, 2.441488f};
    c.position.interpolation = 1;
    c.position.sequences.push_back({.times = {0, 1000}, .values = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 2.0f}}});
    const auto at = [&](std::uint32_t ms) {
        return ow::world::m2CameraView(c, ow::world::AnimTime{.sequence = 0, .time = ms}, {}, 1.6f);
    };
    const auto still = at(0);
    CHECK(still.position.x == doctest::Approx(11.117126));
    CHECK(std::abs(std::remainder(still.yaw - std::numbers::pi_v<float>, 2.0f * std::numbers::pi_v<float>)) <
          1e-5f); // looking down -x
    CHECK(still.pitch == doctest::Approx(0.0f));
    CHECK(still.fovY == doctest::Approx(2.0943952f / std::sqrt(1.0f + (1.6f * 1.6f)))); // 63.6 degrees
    CHECK(still.nearPlane == doctest::Approx(0.2222222f));
    CHECK(still.farPlane == doctest::Approx(2777.7778f));
    // Half way up its track the eye has risen 1 yard and looks down at the target.
    const auto risen = at(500);
    CHECK(risen.position.z == doctest::Approx(3.441488));
    CHECK(risen.pitch == doctest::Approx(-std::atan(1.0f / 21.401744f)).epsilon(1e-4));
}

TEST_CASE("m2: blended sort is a strict weak order with non-finite keys") {
    using ow::world::detail::BlendedKey;
    using ow::world::detail::drawsBefore;
    // Non-finite sort keys (NaN/inf from malformed file data) must not make the comparator inconsistent
    // for std::sort; finite-key order is unchanged (T-0429).
    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInf = std::numeric_limits<float>::infinity();
    const auto checkOrder = [](const std::vector<BlendedKey>& keys) {
        for (std::size_t i = 0; i < keys.size(); ++i) {
            CHECK_FALSE(drawsBefore(keys[i], keys[i])); // irreflexive
            for (std::size_t j = 0; j < keys.size(); ++j) {
                if (drawsBefore(keys[i], keys[j])) {
                    CHECK_FALSE(drawsBefore(keys[j], keys[i])); // asymmetric
                }
                for (std::size_t k = 0; k < keys.size(); ++k) {
                    if (drawsBefore(keys[i], keys[j]) && drawsBefore(keys[j], keys[k])) {
                        CHECK(drawsBefore(keys[i], keys[k])); // transitive
                    }
                }
            }
        }
        auto sorted = keys;
        std::ranges::sort(sorted, drawsBefore);
        CHECK(sorted.size() == keys.size());
    };
    checkOrder({
        {.key = 4.0f, .batchKey = 4.0f, .order = 0, .batch = 0},
        {.key = kNan, .batchKey = 2.0f, .order = 1, .batch = 1},
        {.key = 2.0f, .batchKey = kNan, .order = 2, .batch = 2},
        {.key = kNan, .batchKey = kNan, .order = 3, .batch = 3},
        {.key = kInf, .batchKey = 1.0f, .order = 4, .batch = 4},
        {.key = -kInf, .batchKey = 3.0f, .order = 5, .batch = 5},
    });
    // Finite keys keep their relative order.
    const BlendedKey far{.key = 6.0f, .batchKey = 6.0f};
    const BlendedKey near{.key = 2.0f, .batchKey = 2.0f};
    const BlendedKey nanKey{.key = kNan, .batchKey = 1.0f};
    CHECK(drawsBefore(far, near));
    CHECK_FALSE(drawsBefore(near, far));
    std::vector<BlendedKey> mixed{near, nanKey, far};
    std::ranges::sort(mixed, drawsBefore);
    REQUIRE(mixed.size() == 3);
    CHECK(mixed[0].key == 6.0f);
    CHECK(mixed[1].key == 2.0f);
    CHECK(std::isnan(mixed[2].key));
}

TEST_CASE("m2: a bone layer animates its root and the bones under it on its own sequence") {
    using namespace ow::world;
    // Root (0) -> spine (1) -> arm (2), and a leg (3) under the root: each translates +z by its sequence's index.
    M2Model m;
    m.sequences.resize(2);
    m.sequences[0].duration = m.sequences[1].duration = 1000;
    M2Bone bone;
    bone.translation.interpolation = 0;
    bone.translation.sequences = {
        {.times = {0}, .values = {M2Vec3{0, 0, 0}}},
        {.times = {0}, .values = {M2Vec3{0, 0, 1}}},
    };
    m.bones = {bone, bone, bone, bone};
    m.bones[1].parent = 0;
    m.bones[2].parent = 1;
    m.bones[3].parent = 0;
    std::array<glm::mat4, 4> out{};
    const BoneLayer upper{.time = {.sequence = 1, .time = 0, .global = 0}, .root = 1};
    computeBoneMatrices(m, {.sequence = 0, .time = 0, .global = 0}, out, nullptr, nullptr, {},
                        std::span<const BoneLayer>(&upper, 1));
    CHECK(glm::vec3(out[0][3]).z == doctest::Approx(0.0f)); // the root keeps sequence 0
    CHECK(glm::vec3(out[1][3]).z == doctest::Approx(1.0f)); // the layer's root
    CHECK(glm::vec3(out[2][3]).z == doctest::Approx(2.0f)); // under it, on top of its parent's +1
    CHECK(glm::vec3(out[3][3]).z == doctest::Approx(0.0f)); // the leg keeps sequence 0
}

TEST_CASE("m2: nested bone layers: each bone takes its nearest layer root's sequence") {
    using namespace ow::world;
    // Root (0) -> spine (1) -> arm (2): sequence s translates each bone +z by {0, 1, 5}[s].
    M2Model m;
    m.sequences.resize(3);
    m.sequences[0].duration = m.sequences[1].duration = m.sequences[2].duration = 1000;
    M2Bone bone;
    bone.translation.interpolation = 0;
    bone.translation.sequences = {
        {.times = {0}, .values = {M2Vec3{0, 0, 0}}},
        {.times = {0}, .values = {M2Vec3{0, 0, 1}}},
        {.times = {0}, .values = {M2Vec3{0, 0, 5}}},
    };
    m.bones = {bone, bone, bone};
    m.bones[1].parent = 0;
    m.bones[2].parent = 1;
    std::array<glm::mat4, 3> out{};
    // The upper body (spine, sequence 1) and the arm (sequence 2), as key bones 4 and 3 play at once.
    const std::array<BoneLayer, 2> layers{
        BoneLayer{.time = {.sequence = 1, .time = 0, .global = 0}, .root = 1},
        BoneLayer{.time = {.sequence = 2, .time = 0, .global = 0}, .root = 2},
    };
    computeBoneMatrices(m, {.sequence = 0, .time = 0, .global = 0}, out, nullptr, nullptr, {}, layers);
    CHECK(glm::vec3(out[0][3]).z == doctest::Approx(0.0f));
    CHECK(glm::vec3(out[1][3]).z == doctest::Approx(1.0f));
    CHECK(glm::vec3(out[2][3]).z == doctest::Approx(6.0f)); // its own +5 on the spine's +1
}
