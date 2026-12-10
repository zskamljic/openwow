#pragma once
/// @file dbc_schemas.hpp
/// Typed DBC schema descriptors for all 246 DBC files in WoW 3.3.5a (build 12340).
///
/// Every DBC file from build 12340 is covered with verified fieldCount and recordSize
/// extracted directly from client data (headers).
///
/// Reference: https://wowdev.wiki/DBC

#include <cstdint>
#include <string_view>

namespace ow::db::schema {

/// Descriptor entry in the schema catalog.
struct DbcSchemaEntry {
    std::string_view filename;
    std::uint32_t fieldCount;
    std::uint32_t recordSize;
};

/// Achievement.dbc — 1817 records, 62 fields, 248 bytes/record.
struct Achievement {
    static constexpr const char* kDbcFile = "Achievement.dbc";
    static constexpr const char* kDbcName = "Achievement.dbc";
    static constexpr std::uint32_t kFieldCount = 62;
    static constexpr std::uint32_t kRecordSize = 248;

    // Byte offsets (docs/re/achievements.md: the client's 0x38-byte record keeps one pointer per string column).
    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kFaction = 4; // -1 both, 0 Horde, 1 Alliance
    static constexpr std::uint32_t kMap = 8;
    static constexpr std::uint32_t kPrevious = 12; // the achievement before it in its chain
    static constexpr std::uint32_t kTitle = 16;    // localized (17 columns)
    static constexpr std::uint32_t kDescription = 84;
    static constexpr std::uint32_t kCategory = 152;
    static constexpr std::uint32_t kPoints = 156;
    static constexpr std::uint32_t kOrder = 160;
    static constexpr std::uint32_t kFlags = 164;
    static constexpr std::uint32_t kIcon = 168; // SpellIcon.dbc
    static constexpr std::uint32_t kReward = 172;
    static constexpr std::uint32_t kRequiredCount = 240;
    static constexpr std::uint32_t kSharesCriteria = 244; // reads the criteria of this achievement
};

/// Achievement_Category.dbc — 86 records, 20 fields, 80 bytes/record.
struct AchievementCategory {
    static constexpr const char* kDbcFile = "Achievement_Category.dbc";
    static constexpr const char* kDbcName = "Achievement_Category.dbc";
    static constexpr std::uint32_t kFieldCount = 20;
    static constexpr std::uint32_t kRecordSize = 80;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kParent = 4; // -1 for a top category
    static constexpr std::uint32_t kName = 8;   // localized
    static constexpr std::uint32_t kOrder = 76;
};

/// Achievement_Criteria.dbc — 7655 records, 31 fields, 124 bytes/record.
struct AchievementCriteria {
    static constexpr const char* kDbcFile = "Achievement_Criteria.dbc";
    static constexpr const char* kDbcName = "Achievement_Criteria.dbc";
    static constexpr std::uint32_t kFieldCount = 31;
    static constexpr std::uint32_t kRecordSize = 124;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kAchievement = 4;
    static constexpr std::uint32_t kType = 8;
    static constexpr std::uint32_t kAsset = 12;
    static constexpr std::uint32_t kQuantity = 16;
    static constexpr std::uint32_t kDescription = 36; // localized
    static constexpr std::uint32_t kFlags = 104;      // 0x1 progress bar, 0x2 hidden, 0x10 date, 0x20 money
    static constexpr std::uint32_t kTimerTime = 116;
    static constexpr std::uint32_t kOrder = 120;
};

/// AnimationData.dbc — 506 records, 8 fields, 32 bytes/record.
struct AnimationData {
    static constexpr const char* kDbcFile = "AnimationData.dbc";
    static constexpr const char* kDbcName = "AnimationData.dbc";
    static constexpr std::uint32_t kFieldCount = 8;
    static constexpr std::uint32_t kRecordSize = 32;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kWeaponFlags = 8;   // +8: 4/0x10 sheathe, 0x20 draw (FUN_00738180)
    static constexpr std::uint32_t kFallback = 20;     // the client's +0x14 (0x007176F0)
    static constexpr std::uint32_t kBehaviorId = 24;   // +0x18: the tier-0 animation this one stands for
    static constexpr std::uint32_t kBehaviorTier = 28; // +0x1C: 0 ground, 3 flying (UNIT_FIELD_BYTES_1 byte 3)
};

/// AreaGroup.dbc — 291 records, 8 fields, 32 bytes/record.
struct AreaGroup {
    static constexpr const char* kDbcFile = "AreaGroup.dbc";
    static constexpr const char* kDbcName = "AreaGroup.dbc";
    static constexpr std::uint32_t kFieldCount = 8;
    static constexpr std::uint32_t kRecordSize = 32;

    static constexpr std::uint32_t kId = 0;
};

/// AreaPOI.dbc — 738 records, 54 fields, 216 bytes/record.
struct AreaPOI {
    static constexpr const char* kDbcFile = "AreaPOI.dbc";
    static constexpr const char* kDbcName = "AreaPOI.dbc";
    static constexpr std::uint32_t kFieldCount = 54;
    static constexpr std::uint32_t kRecordSize = 216;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kImportance = 4; // the client's +0x04 (0x007F44A0)
    static constexpr std::uint32_t kIcon0 = 8;      // 9 POIIcons cells, by world state value (0x00581E80)
    static constexpr std::uint32_t kX = 48;
    static constexpr std::uint32_t kY = 52;
    static constexpr std::uint32_t kContinentId = 60;   // Map.dbc id (+0x3C)
    static constexpr std::uint32_t kFlags = 64;         // 0x1 listed, 0x2 a minimap blip, 0x100 an arrow indoors
    static constexpr std::uint32_t kName = 72;          // enUS of 17 locale strings
    static constexpr std::uint32_t kWorldStateId = 208; // 0: always; else shown while that world state is set (+0x50)
};

/// AreaTable.dbc — 2307 records, 36 fields, 144 bytes/record.
struct AreaTable {
    static constexpr const char* kDbcFile = "AreaTable.dbc";
    static constexpr const char* kDbcName = "AreaTable.dbc";
    static constexpr std::uint32_t kFieldCount = 36;
    static constexpr std::uint32_t kRecordSize = 144;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kContinentId = 4;
    static constexpr std::uint32_t kParentAreaId = 8;
    static constexpr std::uint32_t kAreaBit = 12;
    static constexpr std::uint32_t kFlags = 16;
    static constexpr std::uint32_t kSoundProviderPref = 20;
    static constexpr std::uint32_t kSoundProviderPrefUnderwater = 24;
    static constexpr std::uint32_t kAmbienceId = 28;
    static constexpr std::uint32_t kZoneMusic = 32;
    static constexpr std::uint32_t kIntroSound = 36;
    static constexpr std::uint32_t kExplorationLevel = 40;
    static constexpr std::uint32_t kAreaName = 44; // locstring (68 bytes)
    static constexpr std::uint32_t kFactionGroupMask = 112;
    static constexpr std::uint32_t kLiquidTypeId0 = 116;
    static constexpr std::uint32_t kLiquidTypeId1 = 120;
    static constexpr std::uint32_t kLiquidTypeId2 = 124;
    static constexpr std::uint32_t kLiquidTypeId3 = 128;
    static constexpr std::uint32_t kMinElevation = 132;      // float
    static constexpr std::uint32_t kAmbientMultiplier = 136; // float
    static constexpr std::uint32_t kLightId = 140;
};

/// AreaTrigger.dbc — 1220 records, 10 fields, 40 bytes/record.
struct AreaTrigger {
    static constexpr const char* kDbcFile = "AreaTrigger.dbc";
    static constexpr const char* kDbcName = "AreaTrigger.dbc";
    static constexpr std::uint32_t kFieldCount = 10;
    static constexpr std::uint32_t kRecordSize = 40;

    static constexpr std::uint32_t kId = 0;
};

/// AttackAnimKits.dbc — 26 records, 5 fields, 20 bytes/record.
struct AttackAnimKits {
    static constexpr const char* kDbcFile = "AttackAnimKits.dbc";
    static constexpr const char* kDbcName = "AttackAnimKits.dbc";
    static constexpr std::uint32_t kFieldCount = 5;
    static constexpr std::uint32_t kRecordSize = 20;

    static constexpr std::uint32_t kId = 0;
};

/// AttackAnimTypes.dbc — 7 records, 2 fields, 8 bytes/record.
struct AttackAnimTypes {
    static constexpr const char* kDbcFile = "AttackAnimTypes.dbc";
    static constexpr const char* kDbcName = "AttackAnimTypes.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// AuctionHouse.dbc — 7 records, 21 fields, 84 bytes/record.
struct AuctionHouse {
    static constexpr const char* kDbcFile = "AuctionHouse.dbc";
    static constexpr const char* kDbcName = "AuctionHouse.dbc";
    static constexpr std::uint32_t kFieldCount = 21;
    static constexpr std::uint32_t kRecordSize = 84;

    static constexpr std::uint32_t kId = 0;
};

/// BankBagSlotPrices.dbc — 12 records, 2 fields, 8 bytes/record.
struct BankBagSlotPrices {
    static constexpr const char* kDbcFile = "BankBagSlotPrices.dbc";
    static constexpr const char* kDbcName = "BankBagSlotPrices.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// BannedAddOns.dbc — 102 records, 11 fields, 44 bytes/record.
struct BannedAddOns {
    static constexpr const char* kDbcFile = "BannedAddOns.dbc";
    static constexpr const char* kDbcName = "BannedAddOns.dbc";
    static constexpr std::uint32_t kFieldCount = 11;
    static constexpr std::uint32_t kRecordSize = 44;

    static constexpr std::uint32_t kId = 0;
};

/// BarberShopStyle.dbc — 491 records, 40 fields, 160 bytes/record.
struct BarberShopStyle {
    static constexpr const char* kDbcFile = "BarberShopStyle.dbc";
    static constexpr const char* kDbcName = "BarberShopStyle.dbc";
    static constexpr std::uint32_t kFieldCount = 40;
    static constexpr std::uint32_t kRecordSize = 160;

    static constexpr std::uint32_t kId = 0;
};

/// BattlemasterList.dbc — 13 records, 32 fields, 128 bytes/record.
struct BattlemasterList {
    static constexpr const char* kDbcFile = "BattlemasterList.dbc";
    static constexpr const char* kDbcName = "BattlemasterList.dbc";
    static constexpr std::uint32_t kFieldCount = 32;
    static constexpr std::uint32_t kRecordSize = 128;

    static constexpr std::uint32_t kId = 0;
};

/// CameraShakes.dbc — 78 records, 8 fields, 32 bytes/record.
struct CameraShakes {
    static constexpr const char* kDbcFile = "CameraShakes.dbc";
    static constexpr const char* kDbcName = "CameraShakes.dbc";
    static constexpr std::uint32_t kFieldCount = 8;
    static constexpr std::uint32_t kRecordSize = 32;

    static constexpr std::uint32_t kId = 0;
    // orig: 0x00606410 hands these to 0x00606330 (docs/re/spell-visuals.md "Camera shakes").
    static constexpr std::uint32_t kShakeType = 4;    // 0 sine, 1 decaying sine
    static constexpr std::uint32_t kDirection = 8;    // 0 along the facing, 1 across it, 2 up
    static constexpr std::uint32_t kAmplitude = 12;   // float, x 1/36 (0x00A3F854)
    static constexpr std::uint32_t kFrequency = 16;   // float, Hz
    static constexpr std::uint32_t kDuration = 20;    // float, seconds
    static constexpr std::uint32_t kPhase = 24;       // float, seconds
    static constexpr std::uint32_t kCoefficient = 28; // float, the decay
};

/// Cfg_Categories.dbc — 37 records, 21 fields, 84 bytes/record.
struct CfgCategories {
    static constexpr const char* kDbcFile = "Cfg_Categories.dbc";
    static constexpr const char* kDbcName = "Cfg_Categories.dbc";
    static constexpr std::uint32_t kFieldCount = 21;
    static constexpr std::uint32_t kRecordSize = 84;

    static constexpr std::uint32_t kId = 0;
};

/// Cfg_Configs.dbc — 13 records, 4 fields, 16 bytes/record.
struct CfgConfigs {
    static constexpr const char* kDbcFile = "Cfg_Configs.dbc";
    static constexpr const char* kDbcName = "Cfg_Configs.dbc";
    static constexpr std::uint32_t kFieldCount = 4;
    static constexpr std::uint32_t kRecordSize = 16;

    static constexpr std::uint32_t kId = 0;
};

/// CharBaseInfo.dbc — 62 records, 2 fields, 2 bytes/record.
struct CharBaseInfo {
    static constexpr const char* kDbcFile = "CharBaseInfo.dbc";
    static constexpr const char* kDbcName = "CharBaseInfo.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 2;

    // 1-byte fields (non-32-bit DBC)
    static constexpr std::uint32_t kRaceId = 0;  // uint8
    static constexpr std::uint32_t kClassId = 1; // uint8
};

/// CharHairGeosets.dbc — 339 records, 6 fields, 24 bytes/record.
struct CharHairGeosets {
    static constexpr const char* kDbcFile = "CharHairGeosets.dbc";
    static constexpr const char* kDbcName = "CharHairGeosets.dbc";
    static constexpr std::uint32_t kFieldCount = 6;
    static constexpr std::uint32_t kRecordSize = 24;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kRaceId = 4;
    static constexpr std::uint32_t kSexId = 8;
    static constexpr std::uint32_t kVariationId = 12; // hair style
    static constexpr std::uint32_t kGeosetId = 16;    // group-0 geoset value (0 = bald)
    static constexpr std::uint32_t kShowscalp = 20;
};

/// CharHairTextures.dbc — 89 records, 8 fields, 32 bytes/record.
struct CharHairTextures {
    static constexpr const char* kDbcFile = "CharHairTextures.dbc";
    static constexpr const char* kDbcName = "CharHairTextures.dbc";
    static constexpr std::uint32_t kFieldCount = 8;
    static constexpr std::uint32_t kRecordSize = 32;

    static constexpr std::uint32_t kId = 0;
};

/// CharSections.dbc — 8958 records, 10 fields, 40 bytes/record.
struct CharSections {
    static constexpr const char* kDbcFile = "CharSections.dbc";
    static constexpr const char* kDbcName = "CharSections.dbc";
    static constexpr std::uint32_t kFieldCount = 10;
    static constexpr std::uint32_t kRecordSize = 40;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kRaceId = 4;
    static constexpr std::uint32_t kSexId = 8;
    static constexpr std::uint32_t kBaseSection = 12;  // 0 skin, 1 face, 2 facial hair, 3 hair, 4 underwear
    static constexpr std::uint32_t kTextureName0 = 16; // string
    static constexpr std::uint32_t kTextureName1 = 20; // string
    static constexpr std::uint32_t kTextureName2 = 24; // string
    static constexpr std::uint32_t kFlags = 28;
    static constexpr std::uint32_t kVariationIndex = 32; // face / hair style / facial hair style
    static constexpr std::uint32_t kColorIndex = 36;     // skin / hair colour
};

/// CharStartOutfit.dbc — 126 records, 77 fields, 296 bytes/record.
struct CharStartOutfit {
    static constexpr const char* kDbcFile = "CharStartOutfit.dbc";
    static constexpr const char* kDbcName = "CharStartOutfit.dbc";
    static constexpr std::uint32_t kFieldCount = 77;
    static constexpr std::uint32_t kRecordSize = 296;

    static constexpr std::uint32_t kId = 0;
};

/// CharTitles.dbc — 142 records, 37 fields, 148 bytes/record.
struct CharTitles {
    static constexpr const char* kDbcFile = "CharTitles.dbc";
    static constexpr const char* kDbcName = "CharTitles.dbc";
    static constexpr std::uint32_t kFieldCount = 37;
    static constexpr std::uint32_t kRecordSize = 148;

    static constexpr std::uint32_t kId = 0;
    // The title's format ("Private %s", "%s the Explorer"): 0x0072A290 takes the female one for a woman unless empty.
    static constexpr std::uint32_t kName = 8;        // locstring (68 bytes)
    static constexpr std::uint32_t kNameFemale = 76; // locstring (68 bytes)
    static constexpr std::uint32_t kMaskId = 144;    // the PLAYER_CHOSEN_TITLE / known-titles bit (0x00719900)
};

/// CharVariations.dbc — deleted in 3.3.5a: patch-enUS.MPQ holds an MPQ delete marker for it (superseded by
/// CharSections.dbc; the client names it nowhere).
struct CharVariations {
    static constexpr const char* kDbcFile = "CharVariations.dbc";
    static constexpr const char* kDbcName = "CharVariations.dbc";
    static constexpr std::uint32_t kFieldCount = 0;
    static constexpr std::uint32_t kRecordSize = 0;
};

/// CharacterFacialHairStyles.dbc — 222 records, 8 fields, 32 bytes/record.
struct CharacterFacialHairStyles {
    static constexpr const char* kDbcFile = "CharacterFacialHairStyles.dbc";
    static constexpr const char* kDbcName = "CharacterFacialHairStyles.dbc";
    static constexpr std::uint32_t kFieldCount = 8;
    static constexpr std::uint32_t kRecordSize = 32;

    static constexpr std::uint32_t kId = 0;
    // No id column: the key is (race, sex, variation).
    static constexpr std::uint32_t kRaceId = 0;
    static constexpr std::uint32_t kSexId = 4;
    static constexpr std::uint32_t kVariationId = 8;
    static constexpr std::uint32_t kGeoset0 = 12; // 5 values: geoset groups 1, 3, 2, 16, 17 (in that order)
};

/// ChatChannels.dbc — 6 records, 37 fields, 148 bytes/record.
struct ChatChannels {
    static constexpr const char* kDbcFile = "ChatChannels.dbc";
    static constexpr const char* kDbcName = "ChatChannels.dbc";
    static constexpr std::uint32_t kFieldCount = 37;
    static constexpr std::uint32_t kRecordSize = 148;

    static constexpr std::uint32_t kId = 0;
};

/// ChatProfanity.dbc — 5222 records, 3 fields, 12 bytes/record.
struct ChatProfanity {
    static constexpr const char* kDbcFile = "ChatProfanity.dbc";
    static constexpr const char* kDbcName = "ChatProfanity.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
};

/// ChrClasses.dbc — 10 records, 60 fields, 240 bytes/record.
/// NB: kNameFemale/kNameMale are **zero in the 3.3.5a data** (every language slot empty); kName is the
/// only string the client can use. Same for ChrRaces below. Found while drawing the front end (T-0117);
/// read kName and ignore the gendered ones.
struct ChrClasses {
    static constexpr const char* kDbcFile = "ChrClasses.dbc";
    static constexpr const char* kDbcName = "ChrClasses.dbc";
    static constexpr std::uint32_t kFieldCount = 60;
    static constexpr std::uint32_t kRecordSize = 240;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kDamageBonusStat = 4;
    static constexpr std::uint32_t kPowerType = 8;
    static constexpr std::uint32_t kPetNameToken = 12; // string
    static constexpr std::uint32_t kName = 16;         // locstring (68 bytes)
    static constexpr std::uint32_t kNameFemale = 84;   // locstring (68 bytes)
    static constexpr std::uint32_t kNameMale = 152;    // locstring (68 bytes)
    static constexpr std::uint32_t kFilename = 220;    // string
    static constexpr std::uint32_t kSpellClassSet = 224;
    static constexpr std::uint32_t kFlags = 228;
    static constexpr std::uint32_t kCameraId = 232;
    static constexpr std::uint32_t kRequiredExpansion = 236;
};

/// ChrRaces.dbc — 21 records, 69 fields, 276 bytes/record.
struct ChrRaces {
    static constexpr const char* kDbcFile = "ChrRaces.dbc";
    static constexpr const char* kDbcName = "ChrRaces.dbc";
    static constexpr std::uint32_t kFieldCount = 69;
    static constexpr std::uint32_t kRecordSize = 276;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kFlags = 4;
    static constexpr std::uint32_t kFactionId = 8;
    static constexpr std::uint32_t kExplorationSound = 12;
    static constexpr std::uint32_t kMaleDisplayId = 16;
    static constexpr std::uint32_t kFemaleDisplayId = 20;
    static constexpr std::uint32_t kClientPrefix = 24; // string
    static constexpr std::uint32_t kBaseLanguage = 28;
    static constexpr std::uint32_t kCreatureType = 32;
    static constexpr std::uint32_t kResSicknessSpellId = 36;
    static constexpr std::uint32_t kSplashSoundId = 40;
    static constexpr std::uint32_t kClientFileString = 44; // string
    static constexpr std::uint32_t kCinematicSequenceId = 48;
    static constexpr std::uint32_t kAlliance = 52;
    static constexpr std::uint32_t kName = 56;                      // locstring (68 bytes)
    static constexpr std::uint32_t kNameFemale = 124;               // locstring (68 bytes)
    static constexpr std::uint32_t kNameMale = 192;                 // locstring (68 bytes)
    static constexpr std::uint32_t kFacialHairCustomization0 = 260; // string
    static constexpr std::uint32_t kFacialHairCustomization1 = 264; // string
    static constexpr std::uint32_t kHairCustomization = 268;        // string
    static constexpr std::uint32_t kRequiredExpansion = 272;
};

/// CinematicCamera.dbc — 14 records, 7 fields, 28 bytes/record.
struct CinematicCamera {
    static constexpr const char* kDbcFile = "CinematicCamera.dbc";
    static constexpr const char* kDbcName = "CinematicCamera.dbc";
    static constexpr std::uint32_t kFieldCount = 7;
    static constexpr std::uint32_t kRecordSize = 28;

    static constexpr std::uint32_t kId = 0;
};

/// CinematicSequences.dbc — 14 records, 10 fields, 40 bytes/record.
struct CinematicSequences {
    static constexpr const char* kDbcFile = "CinematicSequences.dbc";
    static constexpr const char* kDbcName = "CinematicSequences.dbc";
    static constexpr std::uint32_t kFieldCount = 10;
    static constexpr std::uint32_t kRecordSize = 40;

    static constexpr std::uint32_t kId = 0;
};

/// CreatureDisplayInfo.dbc — 24262 records, 16 fields, 64 bytes/record.
struct CreatureDisplayInfo {
    static constexpr const char* kDbcFile = "CreatureDisplayInfo.dbc";
    static constexpr const char* kDbcName = "CreatureDisplayInfo.dbc";
    static constexpr std::uint32_t kFieldCount = 16;
    static constexpr std::uint32_t kRecordSize = 64;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kModelId = 4;
    static constexpr std::uint32_t kSoundId = 8;
    static constexpr std::uint32_t kExtendedDisplayId = 12;
    static constexpr std::uint32_t kCreatureModelScale = 16; // float
    static constexpr std::uint32_t kCreatureModelAlpha = 20;
    static constexpr std::uint32_t kTextureVariation0 = 24;   // string
    static constexpr std::uint32_t kTextureVariation1 = 28;   // string
    static constexpr std::uint32_t kTextureVariation2 = 32;   // string
    static constexpr std::uint32_t kPortraitTextureName = 36; // string
    static constexpr std::uint32_t kBloodLevelId = 40;
    static constexpr std::uint32_t kBloodId = 44;
    static constexpr std::uint32_t kNpcSoundId = 48;
    static constexpr std::uint32_t kParticleColorId = 52;
    static constexpr std::uint32_t kCreatureGeosetData = 56;
    static constexpr std::uint32_t kObjectEffectPackageId = 60;
};

/// CreatureDisplayInfoExtra.dbc — 15475 records, 21 fields, 84 bytes/record.
struct CreatureDisplayInfoExtra {
    static constexpr const char* kDbcFile = "CreatureDisplayInfoExtra.dbc";
    static constexpr const char* kDbcName = "CreatureDisplayInfoExtra.dbc";
    static constexpr std::uint32_t kFieldCount = 21;
    static constexpr std::uint32_t kRecordSize = 84;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kDisplayRaceId = 4;
    static constexpr std::uint32_t kDisplaySexId = 8;
    static constexpr std::uint32_t kSkinId = 12;
    static constexpr std::uint32_t kFaceId = 16;
    static constexpr std::uint32_t kHairStyleId = 20;
    static constexpr std::uint32_t kHairColorId = 24;
    static constexpr std::uint32_t kFacialHairId = 28;
    static constexpr std::uint32_t kNpcItemDisplay0 = 32; // 11 ItemDisplayInfo ids
    static constexpr std::uint32_t kFlags = 76;
    static constexpr std::uint32_t kBakeName = 80; // string
};

/// CreatureFamily.dbc — 40 records, 28 fields, 112 bytes/record.
struct CreatureFamily {
    static constexpr const char* kDbcFile = "CreatureFamily.dbc";
    static constexpr const char* kDbcName = "CreatureFamily.dbc";
    static constexpr std::uint32_t kFieldCount = 28;
    static constexpr std::uint32_t kRecordSize = 112;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kMinScale = 4;       // float (0x004E3CD0 +0x4)
    static constexpr std::uint32_t kMinScaleLevel = 8;  // uint32 (+0x8)
    static constexpr std::uint32_t kMaxScale = 12;      // float (+0xC)
    static constexpr std::uint32_t kMaxScaleLevel = 16; // uint32 (+0x10)
    static constexpr std::uint32_t kPetFoodMask = 28;   // a bit per ItemPetFood.dbc id - 1 (GetPetFoodTypes)
    static constexpr std::uint32_t kName = 40;          // enUS of 17 locale strings (UnitCreatureFamily)
};

/// CreatureModelData.dbc — 1331 records, 28 fields, 112 bytes/record.
struct CreatureModelData {
    static constexpr const char* kDbcFile = "CreatureModelData.dbc";
    static constexpr const char* kDbcName = "CreatureModelData.dbc";
    static constexpr std::uint32_t kFieldCount = 28;
    static constexpr std::uint32_t kRecordSize = 112;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kFlags = 4;
    static constexpr std::uint32_t kModelName = 8;        // string, .mdx path
    static constexpr std::uint32_t kModelScale = 16;      // float (0x004E3CD0 +0x10)
    static constexpr std::uint32_t kCollisionWidth = 56;  // float (CGUnit_C_UpdateCollisionBox reads +0x38)
    static constexpr std::uint32_t kCollisionHeight = 60; // float (+0x3C)
    // The model's box (floats; after MountHeight at 64): 0x00717AD0 takes the height MaxZ - MinZ (+0x58 - +0x4C).
    static constexpr std::uint32_t kGeoBoxMinZ = 76;
    static constexpr std::uint32_t kGeoBoxMaxZ = 88;
};

/// CreatureMovementInfo.dbc — 254 records, 2 fields, 8 bytes/record.
struct CreatureMovementInfo {
    static constexpr const char* kDbcFile = "CreatureMovementInfo.dbc";
    static constexpr const char* kDbcName = "CreatureMovementInfo.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// CreatureSoundData.dbc — 1306 records, 38 fields, 152 bytes/record.
struct CreatureSoundData {
    static constexpr const char* kDbcFile = "CreatureSoundData.dbc";
    static constexpr const char* kDbcName = "CreatureSoundData.dbc";
    static constexpr std::uint32_t kFieldCount = 38;
    static constexpr std::uint32_t kRecordSize = 152;

    static constexpr std::uint32_t kId = 0;
};

/// CreatureSpellData.dbc — 802 records, 9 fields, 36 bytes/record.
struct CreatureSpellData {
    static constexpr const char* kDbcFile = "CreatureSpellData.dbc";
    static constexpr const char* kDbcName = "CreatureSpellData.dbc";
    static constexpr std::uint32_t kFieldCount = 9;
    static constexpr std::uint32_t kRecordSize = 36;

    static constexpr std::uint32_t kId = 0;
};

/// CreatureType.dbc — 13 records, 19 fields, 76 bytes/record.
struct CreatureType {
    static constexpr const char* kDbcFile = "CreatureType.dbc";
    static constexpr const char* kDbcName = "CreatureType.dbc";
    static constexpr std::uint32_t kFieldCount = 19;
    static constexpr std::uint32_t kRecordSize = 76;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kName = 4; // locstring: "Beast", "Dragonkin", ...
};

/// CurrencyCategory.dbc — 8 records, 19 fields, 76 bytes/record.
struct CurrencyCategory {
    static constexpr const char* kDbcFile = "CurrencyCategory.dbc";
    static constexpr const char* kDbcName = "CurrencyCategory.dbc";
    static constexpr std::uint32_t kFieldCount = 19;
    static constexpr std::uint32_t kRecordSize = 76;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kFlags = 4; // bit 0: sorted last (0x005AFC40; "Unused" has it)
    static constexpr std::uint32_t kName = 8;  // enUS of 17 locale strings
};

/// CurrencyTypes.dbc — 26 records, 4 fields, 16 bytes/record.
struct CurrencyTypes {
    static constexpr const char* kDbcFile = "CurrencyTypes.dbc";
    static constexpr const char* kDbcName = "CurrencyTypes.dbc";
    static constexpr std::uint32_t kFieldCount = 4;
    static constexpr std::uint32_t kRecordSize = 16;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kItemId = 4;     ///< the token item (0x005B0A90 reads +4)
    static constexpr std::uint32_t kCategoryId = 8; ///< CurrencyCategory.dbc
    static constexpr std::uint32_t kBitIndex = 12;  ///< 1..64: its bit in PLAYER_FIELD_KNOWN_CURRENCIES (0x005B0340)
};

/// DanceMoves.dbc — 24 records, 24 fields, 96 bytes/record.
struct DanceMoves {
    static constexpr const char* kDbcFile = "DanceMoves.dbc";
    static constexpr const char* kDbcName = "DanceMoves.dbc";
    static constexpr std::uint32_t kFieldCount = 24;
    static constexpr std::uint32_t kRecordSize = 96;

    static constexpr std::uint32_t kId = 0;
};

/// DeathThudLookups.dbc — 45 records, 5 fields, 20 bytes/record.
struct DeathThudLookups {
    static constexpr const char* kDbcFile = "DeathThudLookups.dbc";
    static constexpr const char* kDbcName = "DeathThudLookups.dbc";
    static constexpr std::uint32_t kFieldCount = 5;
    static constexpr std::uint32_t kRecordSize = 20;

    static constexpr std::uint32_t kId = 0;
};

/// DeclinedWord.dbc — 29426 records, 2 fields, 8 bytes/record.
struct DeclinedWord {
    static constexpr const char* kDbcFile = "DeclinedWord.dbc";
    static constexpr const char* kDbcName = "DeclinedWord.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// DeclinedWordCases.dbc — 141956 records, 4 fields, 16 bytes/record.
struct DeclinedWordCases {
    static constexpr const char* kDbcFile = "DeclinedWordCases.dbc";
    static constexpr const char* kDbcName = "DeclinedWordCases.dbc";
    static constexpr std::uint32_t kFieldCount = 4;
    static constexpr std::uint32_t kRecordSize = 16;

    static constexpr std::uint32_t kId = 0;
};

/// DestructibleModelData.dbc — 41 records, 19 fields, 76 bytes/record.
struct DestructibleModelData {
    static constexpr const char* kDbcFile = "DestructibleModelData.dbc";
    static constexpr const char* kDbcName = "DestructibleModelData.dbc";
    static constexpr std::uint32_t kFieldCount = 19;
    static constexpr std::uint32_t kRecordSize = 76;

    static constexpr std::uint32_t kId = 0;
};

/// DungeonEncounter.dbc — 612 records, 23 fields, 92 bytes/record.
struct DungeonEncounter {
    static constexpr const char* kDbcFile = "DungeonEncounter.dbc";
    static constexpr const char* kDbcName = "DungeonEncounter.dbc";
    static constexpr std::uint32_t kFieldCount = 23;
    static constexpr std::uint32_t kRecordSize = 92;

    static constexpr std::uint32_t kId = 0;
};

/// DungeonMap.dbc — 55 records, 8 fields, 32 bytes/record.
struct DungeonMap {
    static constexpr const char* kDbcFile = "DungeonMap.dbc";
    static constexpr const char* kDbcName = "DungeonMap.dbc";
    static constexpr std::uint32_t kFieldCount = 8;
    static constexpr std::uint32_t kRecordSize = 32;

    static constexpr std::uint32_t kId = 0;
};

/// DungeonMapChunk.dbc — 622 records, 5 fields, 20 bytes/record.
struct DungeonMapChunk {
    static constexpr const char* kDbcFile = "DungeonMapChunk.dbc";
    static constexpr const char* kDbcName = "DungeonMapChunk.dbc";
    static constexpr std::uint32_t kFieldCount = 5;
    static constexpr std::uint32_t kRecordSize = 20;

    static constexpr std::uint32_t kId = 0;
};

/// DurabilityCosts.dbc — 300 records, 30 fields, 120 bytes/record.
struct DurabilityCosts {
    static constexpr const char* kDbcFile = "DurabilityCosts.dbc";
    static constexpr const char* kDbcName = "DurabilityCosts.dbc";
    static constexpr std::uint32_t kFieldCount = 30;
    static constexpr std::uint32_t kRecordSize = 120;

    static constexpr std::uint32_t kId = 0;      // the item level
    static constexpr std::uint32_t kWeapon0 = 4; // by weapon subclass 0..21 (0x00708540 reads +4 + 4 * subclass)
    static constexpr std::uint32_t kArmor0 = 88; // by armor subclass 0..8 (+0x58 + 4 * subclass; 8 is past the row)
};

/// DurabilityQuality.dbc — 16 records, 2 fields, 8 bytes/record.
struct DurabilityQuality {
    static constexpr const char* kDbcFile = "DurabilityQuality.dbc";
    static constexpr const char* kDbcName = "DurabilityQuality.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;         // (quality + 1) * 2 (the client takes row quality * 2 + 1)
    static constexpr std::uint32_t kMultiplier = 4; // float
};

/// Emotes.dbc — 175 records, 7 fields, 28 bytes/record.
struct Emotes {
    static constexpr const char* kDbcFile = "Emotes.dbc";
    static constexpr const char* kDbcName = "Emotes.dbc";
    static constexpr std::uint32_t kFieldCount = 7;
    static constexpr std::uint32_t kRecordSize = 28;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kSlashCommand = 4; // string
    static constexpr std::uint32_t kAnimId = 8;       // AnimationData.dbc (orig: 0x0073AB90 reads row +8)
    static constexpr std::uint32_t kFlags = 12;       // 0x004F5410's restrictions (CGPlayer_C_DoTextEmote 0x006DD9E0)
    static constexpr std::uint32_t kSpecProc = 16;    // EmoteType: 1 asks for the stand state kSpecProcParam
    static constexpr std::uint32_t kSpecProcParam = 20;
};

/// EmotesText.dbc — 252 records, 19 fields, 76 bytes/record.
struct EmotesText {
    static constexpr const char* kDbcFile = "EmotesText.dbc";
    static constexpr const char* kDbcName = "EmotesText.dbc";
    static constexpr std::uint32_t kFieldCount = 19;
    static constexpr std::uint32_t kRecordSize = 76;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kName = 4;      // string: "WAVE", matched by Script_DoEmote
    static constexpr std::uint32_t kTextEmote = 8; // Emotes.dbc id, for the animation and the sound
    static constexpr std::uint32_t kTextData = 12; // eight uint32 EmotesTextData ids, byte offsets +12..+44
    static constexpr std::uint32_t kTextDataCount = 8;
};

/// EmotesTextData.dbc — 1327 records, 18 fields, 72 bytes/record.
struct EmotesTextData {
    static constexpr const char* kDbcFile = "EmotesTextData.dbc";
    static constexpr const char* kDbcName = "EmotesTextData.dbc";
    static constexpr std::uint32_t kFieldCount = 18;
    static constexpr std::uint32_t kRecordSize = 72;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kText = 4; // string: "%s waves at %s." (filled by 0x00503660)
};

/// EmotesTextSound.dbc — 542 records, 5 fields, 20 bytes/record.
struct EmotesTextSound {
    static constexpr const char* kDbcFile = "EmotesTextSound.dbc";
    static constexpr const char* kDbcName = "EmotesTextSound.dbc";
    static constexpr std::uint32_t kFieldCount = 5;
    static constexpr std::uint32_t kRecordSize = 20;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kEmotesTextId = 4;
    static constexpr std::uint32_t kRaceId = 8;
    static constexpr std::uint32_t kSexId = 12;
    static constexpr std::uint32_t kSoundId = 16; // SoundEntries.dbc
};

/// EnvironmentalDamage.dbc — 6 records, 3 fields, 12 bytes/record.
struct EnvironmentalDamage {
    static constexpr const char* kDbcFile = "EnvironmentalDamage.dbc";
    static constexpr const char* kDbcName = "EnvironmentalDamage.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
};

/// Exhaustion.dbc — 6 records, 23 fields, 92 bytes/record.
struct Exhaustion {
    static constexpr const char* kDbcFile = "Exhaustion.dbc";
    static constexpr const char* kDbcName = "Exhaustion.dbc";
    static constexpr std::uint32_t kFieldCount = 23;
    static constexpr std::uint32_t kRecordSize = 92;

    // The rest states (PLAYER_BYTES_2's top byte): what Script_GetRestState 0x0051B8B0 and the xp line 0x0050B300
    // read of a row (+8 the factor, +0x14 the name).
    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kExperience = 4;
    static constexpr std::uint32_t kFactor = 8;
    static constexpr std::uint32_t kOutdoorHours = 12;
    static constexpr std::uint32_t kInnHours = 16;
    static constexpr std::uint32_t kName = 20; // locstring (68 bytes)
    static constexpr std::uint32_t kThreshold = 88;
};

/// Faction.dbc — 401 records, 57 fields, 228 bytes/record.
struct Faction {
    static constexpr const char* kDbcFile = "Faction.dbc";
    static constexpr const char* kDbcName = "Faction.dbc";
    static constexpr std::uint32_t kFieldCount = 57;
    static constexpr std::uint32_t kRecordSize = 228;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kReputationIndex = 4; // -1: no reputation with it
    // Four (race mask, class mask, base) triples: u32[4] each (0x005D2BC0 reads them as row +8, +0x18, +0x28).
    static constexpr std::uint32_t kReputationRaceMask = 8;
    static constexpr std::uint32_t kReputationClassMask = 24;
    static constexpr std::uint32_t kReputationBase = 40;
    // Four u32 reputation flags; bit 0x80 of an applicable pair is the "has a reputation bar" flag
    // (0x005D0CE0). The frame also reads the parent (row +0x48) and the name (row +0x5C).
    static constexpr std::uint32_t kReputationFlags = 56;
    static constexpr std::uint32_t kParent = 72;
    // Two floats then two rank caps: [0] for this faction as a parent's child, [1] towards its own parent
    // (0x0058C790 reads row +0x4C/+0x54 of a child, +0x50/+0x58 of the faction itself).
    static constexpr std::uint32_t kParentMod = 76;
    static constexpr std::uint32_t kParentCap = 84;
    static constexpr std::uint32_t kName = 92;
    static constexpr std::uint32_t kDescription = 160;
};

/// FactionGroup.dbc — 4 records, 20 fields, 80 bytes/record.
struct FactionGroup {
    static constexpr const char* kDbcFile = "FactionGroup.dbc";
    static constexpr const char* kDbcName = "FactionGroup.dbc";
    static constexpr std::uint32_t kFieldCount = 20;
    static constexpr std::uint32_t kRecordSize = 80;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kMask = 4;        // the group bit in a FactionTemplate's group mask
    static constexpr std::uint32_t kName = 8;        // string: "Player"/"Alliance"/"Horde"/"Monster"
    static constexpr std::uint32_t kNameFemale = 12; // locstring: the female name (flags at +76)
};

/// FactionTemplate.dbc — 841 records, 14 fields, 56 bytes/record.
struct FactionTemplate {
    static constexpr const char* kDbcFile = "FactionTemplate.dbc";
    static constexpr const char* kDbcName = "FactionTemplate.dbc";
    static constexpr std::uint32_t kFieldCount = 14;
    static constexpr std::uint32_t kRecordSize = 56;

    static constexpr std::uint32_t kId = 0;
    // The record as the client's reaction test reads it (orig: 0x00715440).
    static constexpr std::uint32_t kFaction = 4;       // Faction.dbc id
    static constexpr std::uint32_t kFlags = 8;         // 0x1000: hostile to everyone it isn't friends with
    static constexpr std::uint32_t kFactionGroup = 12; // the groups this template belongs to (mask)
    static constexpr std::uint32_t kFriendGroup = 16;  // groups it is friendly to
    static constexpr std::uint32_t kEnemyGroup = 20;   // groups it is hostile to
    static constexpr std::uint32_t kEnemies = 24;      // 4 Faction ids, 0-terminated
    static constexpr std::uint32_t kFriends = 40;      // 4 Faction ids, 0-terminated
};

/// FileData.dbc — 10 records, 3 fields, 12 bytes/record.
struct FileData {
    static constexpr const char* kDbcFile = "FileData.dbc";
    static constexpr const char* kDbcName = "FileData.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
};

/// FootprintTextures.dbc — 6 records, 2 fields, 8 bytes/record.
struct FootprintTextures {
    static constexpr const char* kDbcFile = "FootprintTextures.dbc";
    static constexpr const char* kDbcName = "FootprintTextures.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// FootstepTerrainLookup.dbc — 217 records, 5 fields, 20 bytes/record.
struct FootstepTerrainLookup {
    static constexpr const char* kDbcFile = "FootstepTerrainLookup.dbc";
    static constexpr const char* kDbcName = "FootstepTerrainLookup.dbc";
    static constexpr std::uint32_t kFieldCount = 5;
    static constexpr std::uint32_t kRecordSize = 20;

    static constexpr std::uint32_t kId = 0;
};

/// GMSurveyAnswers.dbc — 45 records, 20 fields, 80 bytes/record.
struct GmSurveyAnswers {
    static constexpr const char* kDbcFile = "GMSurveyAnswers.dbc";
    static constexpr const char* kDbcName = "GMSurveyAnswers.dbc";
    static constexpr std::uint32_t kFieldCount = 20;
    static constexpr std::uint32_t kRecordSize = 80;

    static constexpr std::uint32_t kId = 0;
};

/// GMSurveyCurrentSurvey.dbc — 9 records, 2 fields, 8 bytes/record.
struct GmSurveyCurrentSurvey {
    static constexpr const char* kDbcFile = "GMSurveyCurrentSurvey.dbc";
    static constexpr const char* kDbcName = "GMSurveyCurrentSurvey.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// GMSurveyQuestions.dbc — 13 records, 18 fields, 72 bytes/record.
struct GmSurveyQuestions {
    static constexpr const char* kDbcFile = "GMSurveyQuestions.dbc";
    static constexpr const char* kDbcName = "GMSurveyQuestions.dbc";
    static constexpr std::uint32_t kFieldCount = 18;
    static constexpr std::uint32_t kRecordSize = 72;

    static constexpr std::uint32_t kId = 0;
};

/// GMSurveySurveys.dbc — 2 records, 11 fields, 44 bytes/record.
struct GmSurveySurveys {
    static constexpr const char* kDbcFile = "GMSurveySurveys.dbc";
    static constexpr const char* kDbcName = "GMSurveySurveys.dbc";
    static constexpr std::uint32_t kFieldCount = 11;
    static constexpr std::uint32_t kRecordSize = 44;

    static constexpr std::uint32_t kId = 0;
};

/// GMTicketCategory.dbc — 38 records, 18 fields, 72 bytes/record.
struct GmTicketCategory {
    static constexpr const char* kDbcFile = "GMTicketCategory.dbc";
    static constexpr const char* kDbcName = "GMTicketCategory.dbc";
    static constexpr std::uint32_t kFieldCount = 18;
    static constexpr std::uint32_t kRecordSize = 72;

    static constexpr std::uint32_t kId = 0;
};

/// GameObjectArtKit.dbc — 17 records, 8 fields, 32 bytes/record.
struct GameObjectArtKit {
    static constexpr const char* kDbcFile = "GameObjectArtKit.dbc";
    static constexpr const char* kDbcName = "GameObjectArtKit.dbc";
    static constexpr std::uint32_t kFieldCount = 8;
    static constexpr std::uint32_t kRecordSize = 32;

    static constexpr std::uint32_t kId = 0;
};

/// GameObjectDisplayInfo.dbc — 3790 records, 19 fields, 76 bytes/record.
struct GameObjectDisplayInfo {
    static constexpr const char* kDbcFile = "GameObjectDisplayInfo.dbc";
    static constexpr const char* kDbcName = "GameObjectDisplayInfo.dbc";
    static constexpr std::uint32_t kFieldCount = 19;
    static constexpr std::uint32_t kRecordSize = 76;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kModel = 4;          // string: .mdx/.mdl (an .m2) or .wmo
    static constexpr std::uint32_t kSound0 = 8;         // 10 SoundEntries ids
    static constexpr std::uint32_t kGeoBoxMin = 48;     // 3 floats
    static constexpr std::uint32_t kGeoBoxMax = 60;     // 3 floats
    static constexpr std::uint32_t kEffectPackage = 72; // checked against the data (T-0059)
};

/// GameTables.dbc — 87 records, 3 fields, 12 bytes/record.
struct GameTables {
    static constexpr const char* kDbcFile = "GameTables.dbc";
    static constexpr const char* kDbcName = "GameTables.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
};

/// GameTips.dbc — 142 records, 18 fields, 72 bytes/record.
struct GameTips {
    static constexpr const char* kDbcFile = "GameTips.dbc";
    static constexpr const char* kDbcName = "GameTips.dbc";
    static constexpr std::uint32_t kFieldCount = 18;
    static constexpr std::uint32_t kRecordSize = 72;

    static constexpr std::uint32_t kId = 0;
};

/// GemProperties.dbc — 626 records, 5 fields, 20 bytes/record.
struct GemProperties {
    static constexpr const char* kDbcFile = "GemProperties.dbc";
    static constexpr const char* kDbcName = "GemProperties.dbc";
    static constexpr std::uint32_t kFieldCount = 5;
    static constexpr std::uint32_t kRecordSize = 20;

    static constexpr std::uint32_t kId = 0;
};

/// GlyphProperties.dbc — 362 records, 4 fields, 16 bytes/record.
struct GlyphProperties {
    static constexpr const char* kDbcFile = "GlyphProperties.dbc";
    static constexpr const char* kDbcName = "GlyphProperties.dbc";
    static constexpr std::uint32_t kFieldCount = 4;
    static constexpr std::uint32_t kRecordSize = 16;

    static constexpr std::uint32_t kId = 0;
};

/// GlyphSlot.dbc — 10 records, 3 fields, 12 bytes/record.
struct GlyphSlot {
    static constexpr const char* kDbcFile = "GlyphSlot.dbc";
    static constexpr const char* kDbcName = "GlyphSlot.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
};

/// GroundEffectDoodad.dbc — 580 records, 3 fields, 12 bytes/record.
struct GroundEffectDoodad {
    static constexpr const char* kDbcFile = "GroundEffectDoodad.dbc";
    static constexpr const char* kDbcName = "GroundEffectDoodad.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kModel = 4; // string: file under World\NoDXT\Detail\ (".mdl" = .m2)
    static constexpr std::uint32_t kFlags = 8; // 0x2: ignore terrain vertex colours (verified: 0x7D3390)
};

/// GroundEffectTexture.dbc — 24981 records, 11 fields, 44 bytes/record.
struct GroundEffectTexture {
    static constexpr const char* kDbcFile = "GroundEffectTexture.dbc";
    static constexpr const char* kDbcName = "GroundEffectTexture.dbc";
    static constexpr std::uint32_t kFieldCount = 11;
    static constexpr std::uint32_t kRecordSize = 44;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kDoodad0 = 4;  // 4 x GroundEffectDoodad id (0 = none)
    static constexpr std::uint32_t kWeight0 = 20; // 4 x weight (slots in a 16-entry pick table)
    static constexpr std::uint32_t kDensity = 36; // doodads per sampled cell; 0 means 8
    static constexpr std::uint32_t kSound = 40;
};

/// HelmetGeosetVisData.dbc — 21 records, 8 fields, 32 bytes/record.
struct HelmetGeosetVisData {
    static constexpr const char* kDbcFile = "HelmetGeosetVisData.dbc";
    static constexpr const char* kDbcName = "HelmetGeosetVisData.dbc";
    static constexpr std::uint32_t kFieldCount = 8;
    static constexpr std::uint32_t kRecordSize = 32;

    static constexpr std::uint32_t kId = 0;
    // Seven bitmasks by race id (bit = race): hide hair, facial 1, facial 2, facial 3, ears, group 16,
    // group 17 (orig: FUN_004EF0D0).
    static constexpr std::uint32_t kHide0 = 4;
};

/// HolidayDescriptions.dbc — 28 records, 18 fields, 72 bytes/record.
struct HolidayDescriptions {
    static constexpr const char* kDbcFile = "HolidayDescriptions.dbc";
    static constexpr const char* kDbcName = "HolidayDescriptions.dbc";
    static constexpr std::uint32_t kFieldCount = 18;
    static constexpr std::uint32_t kRecordSize = 72;

    static constexpr std::uint32_t kId = 0;
};

/// HolidayNames.dbc — 26 records, 18 fields, 72 bytes/record.
struct HolidayNames {
    static constexpr const char* kDbcFile = "HolidayNames.dbc";
    static constexpr const char* kDbcName = "HolidayNames.dbc";
    static constexpr std::uint32_t kFieldCount = 18;
    static constexpr std::uint32_t kRecordSize = 72;

    static constexpr std::uint32_t kId = 0;
};

/// Holidays.dbc — 26 records, 55 fields, 220 bytes/record.
struct Holidays {
    static constexpr const char* kDbcFile = "Holidays.dbc";
    static constexpr const char* kDbcName = "Holidays.dbc";
    static constexpr std::uint32_t kFieldCount = 55;
    static constexpr std::uint32_t kRecordSize = 220;

    static constexpr std::uint32_t kId = 0;
};

/// Item.dbc — 46096 records, 8 fields, 32 bytes/record.
struct Item {
    static constexpr const char* kDbcFile = "Item.dbc";
    static constexpr const char* kDbcName = "Item.dbc";
    static constexpr std::uint32_t kFieldCount = 8;
    static constexpr std::uint32_t kRecordSize = 32;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kClass = 4;
    static constexpr std::uint32_t kSubclass = 8;
    static constexpr std::uint32_t kDisplayInfoId = 20; // ItemDisplayInfo
    static constexpr std::uint32_t kInventoryType = 24;
    static constexpr std::uint32_t kSheatheType = 28;
};

/// ItemBagFamily.dbc — 16 records, 18 fields, 72 bytes/record.
struct ItemBagFamily {
    static constexpr const char* kDbcFile = "ItemBagFamily.dbc";
    static constexpr const char* kDbcName = "ItemBagFamily.dbc";
    static constexpr std::uint32_t kFieldCount = 18;
    static constexpr std::uint32_t kRecordSize = 72;

    static constexpr std::uint32_t kId = 0;
};

/// ItemClass.dbc — 17 records, 20 fields, 80 bytes/record.
struct ItemClass {
    static constexpr const char* kDbcFile = "ItemClass.dbc";
    static constexpr const char* kDbcName = "ItemClass.dbc";
    static constexpr std::uint32_t kFieldCount = 20;
    static constexpr std::uint32_t kRecordSize = 80;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kName = 4; ///< localised name (17 uint32 fields)
    // Row id 2 of ItemClass.dbc is "Weapon" (verified with `owtool dbc dump ItemClass`), the class the client's
    // weapon-skill and swing-animation checks compare against (0x006E0340, FUN_00755130).
    static constexpr std::uint32_t kWeaponId = 2;
};

/// ItemCondExtCosts.dbc — 1163 records, 4 fields, 16 bytes/record.
struct ItemCondExtCosts {
    static constexpr const char* kDbcFile = "ItemCondExtCosts.dbc";
    static constexpr const char* kDbcName = "ItemCondExtCosts.dbc";
    static constexpr std::uint32_t kFieldCount = 4;
    static constexpr std::uint32_t kRecordSize = 16;

    static constexpr std::uint32_t kId = 0;
};

/// ItemDisplayInfo.dbc — 57986 records, 25 fields, 100 bytes/record.
struct ItemDisplayInfo {
    static constexpr const char* kDbcFile = "ItemDisplayInfo.dbc";
    static constexpr const char* kDbcName = "ItemDisplayInfo.dbc";
    static constexpr std::uint32_t kFieldCount = 25;
    static constexpr std::uint32_t kRecordSize = 100;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kModelName0 = 4;      // string
    static constexpr std::uint32_t kModelName1 = 8;      // string
    static constexpr std::uint32_t kModelTexture0 = 12;  // string
    static constexpr std::uint32_t kModelTexture1 = 16;  // string
    static constexpr std::uint32_t kInventoryIcon0 = 20; // string
    static constexpr std::uint32_t kInventoryIcon1 = 24; // string
    static constexpr std::uint32_t kGeosetGroup0 = 28;
    static constexpr std::uint32_t kGeosetGroup1 = 32;
    static constexpr std::uint32_t kGeosetGroup2 = 36;
    static constexpr std::uint32_t kFlags = 40;
    static constexpr std::uint32_t kSpellVisualId = 44;
    static constexpr std::uint32_t kGroupSoundIndex = 48;
    static constexpr std::uint32_t kHelmetGeosetVis0 = 52;
    static constexpr std::uint32_t kHelmetGeosetVis1 = 56;
    static constexpr std::uint32_t kTexture0 = 60; // string
    static constexpr std::uint32_t kTexture1 = 64; // string
    static constexpr std::uint32_t kTexture2 = 68; // string
    static constexpr std::uint32_t kTexture3 = 72; // string
    static constexpr std::uint32_t kTexture4 = 76; // string
    static constexpr std::uint32_t kTexture5 = 80; // string
    static constexpr std::uint32_t kTexture6 = 84; // string
    static constexpr std::uint32_t kTexture7 = 88; // string
    static constexpr std::uint32_t kItemVisualId = 92;
    static constexpr std::uint32_t kParticleColorId = 96;
};

/// ItemExtendedCost.dbc — 972 records, 16 fields, 64 bytes/record.
struct ItemExtendedCost {
    static constexpr const char* kDbcFile = "ItemExtendedCost.dbc";
    static constexpr const char* kDbcName = "ItemExtendedCost.dbc";
    static constexpr std::uint32_t kFieldCount = 16;
    static constexpr std::uint32_t kRecordSize = 64;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kHonor = 4;
    static constexpr std::uint32_t kArenaPoints = 8;
    static constexpr std::uint32_t kArenaBracket = 12;
    static constexpr std::uint32_t kItem0 = 16;      // 5 items
    static constexpr std::uint32_t kItemCount0 = 36; // 5 counts
    static constexpr std::uint32_t kArenaRating = 56;
};

/// ItemGroupSounds.dbc — 24 records, 5 fields, 20 bytes/record.
struct ItemGroupSounds {
    static constexpr const char* kDbcFile = "ItemGroupSounds.dbc";
    static constexpr const char* kDbcName = "ItemGroupSounds.dbc";
    static constexpr std::uint32_t kFieldCount = 5;
    static constexpr std::uint32_t kRecordSize = 20;

    static constexpr std::uint32_t kId = 0;
};

/// ItemLimitCategory.dbc — 83 records, 20 fields, 80 bytes/record.
struct ItemLimitCategory {
    static constexpr const char* kDbcFile = "ItemLimitCategory.dbc";
    static constexpr const char* kDbcName = "ItemLimitCategory.dbc";
    static constexpr std::uint32_t kFieldCount = 20;
    static constexpr std::uint32_t kRecordSize = 80;

    static constexpr std::uint32_t kId = 0;
};

/// ItemPetFood.dbc — 8 records, 18 fields, 72 bytes/record.
struct ItemPetFood {
    static constexpr const char* kDbcFile = "ItemPetFood.dbc";
    static constexpr const char* kDbcName = "ItemPetFood.dbc";
    static constexpr std::uint32_t kFieldCount = 18;
    static constexpr std::uint32_t kRecordSize = 72;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kName = 4; // enUS of 17 locale strings
};

/// ItemPurchaseGroup.dbc — 1 records, 26 fields, 104 bytes/record.
struct ItemPurchaseGroup {
    static constexpr const char* kDbcFile = "ItemPurchaseGroup.dbc";
    static constexpr const char* kDbcName = "ItemPurchaseGroup.dbc";
    static constexpr std::uint32_t kFieldCount = 26;
    static constexpr std::uint32_t kRecordSize = 104;

    static constexpr std::uint32_t kId = 0;
};

/// ItemRandomProperties.dbc — 2012 records, 24 fields, 96 bytes/record.
struct ItemRandomProperties {
    static constexpr const char* kDbcFile = "ItemRandomProperties.dbc";
    static constexpr const char* kDbcName = "ItemRandomProperties.dbc";
    static constexpr std::uint32_t kFieldCount = 24;
    static constexpr std::uint32_t kRecordSize = 96;

    static constexpr std::uint32_t kId = 0;
    /// Byte offset: the localised suffix ("of the Bear"; the client's loaded record holds it at +0x1C,
    /// 0x00706D70). One localised string is 16 locale dwords plus a flags dword.
    static constexpr std::uint32_t kName = 4;
};

/// ItemRandomSuffix.dbc — 95 records, 29 fields, 116 bytes/record.
struct ItemRandomSuffix {
    static constexpr const char* kDbcFile = "ItemRandomSuffix.dbc";
    static constexpr const char* kDbcName = "ItemRandomSuffix.dbc";
    static constexpr std::uint32_t kFieldCount = 29;
    static constexpr std::uint32_t kRecordSize = 116;

    static constexpr std::uint32_t kId = 0;
    /// Byte offset: the localised suffix when the item has no random property (0x00706D70's negative id branch).
    static constexpr std::uint32_t kName = 4;
};

/// ItemSet.dbc — 509 records, 53 fields, 212 bytes/record.
struct ItemSet {
    static constexpr const char* kDbcFile = "ItemSet.dbc";
    static constexpr const char* kDbcName = "ItemSet.dbc";
    static constexpr std::uint32_t kFieldCount = 53;
    static constexpr std::uint32_t kRecordSize = 212;

    static constexpr std::uint32_t kId = 0;
};

/// ItemSubClass.dbc — 119 records, 44 fields, 176 bytes/record.
struct ItemSubClass {
    static constexpr const char* kDbcFile = "ItemSubClass.dbc";
    static constexpr const char* kDbcName = "ItemSubClass.dbc";
    static constexpr std::uint32_t kFieldCount = 44;
    static constexpr std::uint32_t kRecordSize = 176;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kClassId = 0;
    static constexpr std::uint32_t kSubClassId = 4;
    static constexpr std::uint32_t kName = 8;          ///< localised name (17 uint32 fields)
    static constexpr std::uint32_t kDisplayFlags = 20; ///< 0x4: a bag counting what it holds (soul bag, quiver, pouch)
    // GetItemInfo's two name columns (docs/re/ui.md): both locstrings, valid in all 119 rows; the
    // +8 column above is 0xFFFFFFFF in 114 rows and is not a name (T-0539).
    static constexpr std::uint32_t kDisplayName = 40;  ///< "Consumable", "Food & Drink", ... (flags at +104)
    static constexpr std::uint32_t kVerboseName = 108; ///< "One-Handed Melee Weapon", ... (flags at +172)
};

/// ItemSubClassMask.dbc — 4 records, 19 fields, 76 bytes/record.
struct ItemSubClassMask {
    static constexpr const char* kDbcFile = "ItemSubClassMask.dbc";
    static constexpr const char* kDbcName = "ItemSubClassMask.dbc";
    static constexpr std::uint32_t kFieldCount = 19;
    static constexpr std::uint32_t kRecordSize = 76;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kClass = 0; // signed item class (2, 4 in the shipped rows)
    static constexpr std::uint32_t kMask = 4;  // subclass bit mask
    static constexpr std::uint32_t kName = 8;  // locstring: "Melee Weapon", "Shield", ...
};

/// ItemVisualEffects.dbc — 93 records, 2 fields, 8 bytes/record.
struct ItemVisualEffects {
    static constexpr const char* kDbcFile = "ItemVisualEffects.dbc";
    static constexpr const char* kDbcName = "ItemVisualEffects.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// ItemVisuals.dbc — 80 records, 6 fields, 24 bytes/record.
struct ItemVisuals {
    static constexpr const char* kDbcFile = "ItemVisuals.dbc";
    static constexpr const char* kDbcName = "ItemVisuals.dbc";
    static constexpr std::uint32_t kFieldCount = 6;
    static constexpr std::uint32_t kRecordSize = 24;

    static constexpr std::uint32_t kId = 0;
};

/// LFGDungeonExpansion.dbc — 29 records, 8 fields, 32 bytes/record.
struct LfgDungeonExpansion {
    static constexpr const char* kDbcFile = "LFGDungeonExpansion.dbc";
    static constexpr const char* kDbcName = "LFGDungeonExpansion.dbc";
    static constexpr std::uint32_t kFieldCount = 8;
    static constexpr std::uint32_t kRecordSize = 32;

    static constexpr std::uint32_t kId = 0;
};

/// LFGDungeonGroup.dbc — 10 records, 21 fields, 84 bytes/record.
struct LfgDungeonGroup {
    static constexpr const char* kDbcFile = "LFGDungeonGroup.dbc";
    static constexpr const char* kDbcName = "LFGDungeonGroup.dbc";
    static constexpr std::uint32_t kFieldCount = 21;
    static constexpr std::uint32_t kRecordSize = 84;

    static constexpr std::uint32_t kId = 0;
};

/// LFGDungeons.dbc — 195 records, 49 fields, 196 bytes/record.
struct LfgDungeons {
    static constexpr const char* kDbcFile = "LFGDungeons.dbc";
    static constexpr const char* kDbcName = "LFGDungeons.dbc";
    static constexpr std::uint32_t kFieldCount = 49;
    static constexpr std::uint32_t kRecordSize = 196;

    static constexpr std::uint32_t kId = 0;
};

/// LanguageWords.dbc — 1663 records, 3 fields, 12 bytes/record.
struct LanguageWords {
    static constexpr const char* kDbcFile = "LanguageWords.dbc";
    static constexpr const char* kDbcName = "LanguageWords.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
};

/// Languages.dbc — 17 records, 18 fields, 72 bytes/record.
struct Languages {
    static constexpr const char* kDbcFile = "Languages.dbc";
    static constexpr const char* kDbcName = "Languages.dbc";
    static constexpr std::uint32_t kFieldCount = 18;
    static constexpr std::uint32_t kRecordSize = 72;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kName = 4; // locstring ("Common"; the client's 0x00AD3FF4 rows, name at +4)
};

/// Light.dbc — 715 records, 15 fields, 60 bytes/record.
struct Light {
    static constexpr const char* kDbcFile = "Light.dbc";
    static constexpr const char* kDbcName = "Light.dbc";
    static constexpr std::uint32_t kFieldCount = 15;
    static constexpr std::uint32_t kRecordSize = 60;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kContinentId = 4;
    static constexpr std::uint32_t kX = 8;             // float
    static constexpr std::uint32_t kY = 12;            // float
    static constexpr std::uint32_t kZ = 16;            // float
    static constexpr std::uint32_t kFalloffStart = 20; // float
    static constexpr std::uint32_t kFalloffEnd = 24;   // float
    static constexpr std::uint32_t kParamStandard0 = 28;
    static constexpr std::uint32_t kParamStandard1 = 32;
    static constexpr std::uint32_t kParamStandard2 = 36;
    static constexpr std::uint32_t kParamStandard3 = 40;
    static constexpr std::uint32_t kParamStandard4 = 44;
    static constexpr std::uint32_t kParamStandard5 = 48;
    static constexpr std::uint32_t kParamStandard6 = 52;
    static constexpr std::uint32_t kParamStandard7 = 56;
};

/// LightFloatBand.dbc — 5100 records, 34 fields, 136 bytes/record.
struct LightFloatBand {
    static constexpr const char* kDbcFile = "LightFloatBand.dbc";
    static constexpr const char* kDbcName = "LightFloatBand.dbc";
    static constexpr std::uint32_t kFieldCount = 34;
    static constexpr std::uint32_t kRecordSize = 136;

    static constexpr std::uint32_t kId = 0;
    // Band record (docs/re/lighting.md): key count, 16 half-minute times, 16 floats.
    static constexpr std::uint32_t kCount = 4;
    static constexpr std::uint32_t kTimes = 8;
    static constexpr std::uint32_t kValues = 72;
};

/// LightIntBand.dbc — 15300 records, 34 fields, 136 bytes/record.
struct LightIntBand {
    static constexpr const char* kDbcFile = "LightIntBand.dbc";
    static constexpr const char* kDbcName = "LightIntBand.dbc";
    static constexpr std::uint32_t kFieldCount = 34;
    static constexpr std::uint32_t kRecordSize = 136;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kCount = 4;   // number of key/value pairs, bounded by the client at 16
    static constexpr std::uint32_t kTimes = 8;   // 16 uint32 times (half-minutes)
    static constexpr std::uint32_t kValues = 72; // 16 uint32 colours 0xRRGGBB
};

/// LightParams.dbc — 850 records, 9 fields, 36 bytes/record.
struct LightParams {
    static constexpr const char* kDbcFile = "LightParams.dbc";
    static constexpr const char* kDbcName = "LightParams.dbc";
    static constexpr std::uint32_t kFieldCount = 9;
    static constexpr std::uint32_t kRecordSize = 36;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kHighlightSky = 4;
    static constexpr std::uint32_t kLightSkyboxId = 8;
    static constexpr std::uint32_t kCloudTypeId = 12;
    static constexpr std::uint32_t kGlow = 16;              // float
    static constexpr std::uint32_t kWaterShallowAlpha = 20; // float
    static constexpr std::uint32_t kWaterDeepAlpha = 24;    // float
    static constexpr std::uint32_t kOceanShallowAlpha = 28; // float
    static constexpr std::uint32_t kOceanDeepAlpha = 32;    // float
};

/// LightSkybox.dbc — 124 records, 3 fields, 12 bytes/record.
struct LightSkybox {
    static constexpr const char* kDbcFile = "LightSkybox.dbc";
    static constexpr const char* kDbcName = "LightSkybox.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kModelPath = 4; // string offset, byte offset in the record
    static constexpr std::uint32_t kFlags = 8;     // bit 0: animate the model's Stand sequence
};

/// LiquidMaterial.dbc — 3 records, 3 fields, 12 bytes/record.
struct LiquidMaterial {
    static constexpr const char* kDbcFile = "LiquidMaterial.dbc";
    static constexpr const char* kDbcName = "LiquidMaterial.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
};

/// LiquidType.dbc — 26 records, 45 fields, 180 bytes/record.
struct LiquidType {
    static constexpr const char* kDbcFile = "LiquidType.dbc";
    static constexpr const char* kDbcName = "LiquidType.dbc";
    static constexpr std::uint32_t kFieldCount = 45;
    static constexpr std::uint32_t kRecordSize = 180;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kName = 4; // string
    static constexpr std::uint32_t kFlags = 8;
    static constexpr std::uint32_t kKind = 12; // 0 water, 1 ocean, 2 magma, 3 slime
    static constexpr std::uint32_t kSoundId = 16;
    static constexpr std::uint32_t kSpellId = 20;
    static constexpr std::uint32_t kMaterialId = 56; // LiquidMaterial.dbc
    static constexpr std::uint32_t kTexture0 = 60;   // 6 x string, "%d" = animation frame (1-based)
    static constexpr std::uint32_t kFloat0 = 92;     // 18 x float; 0 texture scale, 1 texture rotation, 2 depth scale
    static constexpr std::uint32_t kInt0 = 164;      // 4 x int; 0 depth table (0x79B870), 1 animation period (ms)
};

/// LoadingScreenTaxiSplines.dbc — 27 records, 19 fields, 76 bytes/record.
struct LoadingScreenTaxiSplines {
    static constexpr const char* kDbcFile = "LoadingScreenTaxiSplines.dbc";
    static constexpr const char* kDbcName = "LoadingScreenTaxiSplines.dbc";
    static constexpr std::uint32_t kFieldCount = 19;
    static constexpr std::uint32_t kRecordSize = 76;

    static constexpr std::uint32_t kId = 0;
};

/// LoadingScreens.dbc — 91 records, 4 fields, 16 bytes/record.
struct LoadingScreens {
    static constexpr const char* kDbcFile = "LoadingScreens.dbc";
    static constexpr const char* kDbcName = "LoadingScreens.dbc";
    static constexpr std::uint32_t kFieldCount = 4;
    static constexpr std::uint32_t kRecordSize = 16;

    static constexpr std::uint32_t kId = 0;
};

/// Lock.dbc — 388 records, 33 fields, 132 bytes/record.
struct Lock {
    static constexpr const char* kDbcFile = "Lock.dbc";
    static constexpr const char* kDbcName = "Lock.dbc";
    static constexpr std::uint32_t kFieldCount = 33;
    static constexpr std::uint32_t kRecordSize = 132;

    static constexpr std::uint32_t kId = 0;
    // Eight skill keys (docs/re/minimap.md: the key's index is the PLAYER_TRACK_RESOURCES bit).
    static constexpr std::uint32_t kType0 = 4;
    static constexpr std::uint32_t kIndex0 = 36;
    static constexpr std::uint32_t kTypeCount = 8;
    static constexpr std::uint32_t kIndexCount = 8;
};

/// LockType.dbc — 21 records, 53 fields, 212 bytes/record.
struct LockType {
    static constexpr const char* kDbcFile = "LockType.dbc";
    static constexpr const char* kDbcName = "LockType.dbc";
    static constexpr std::uint32_t kFieldCount = 53;
    static constexpr std::uint32_t kRecordSize = 212;

    static constexpr std::uint32_t kId = 0;
};

/// MailTemplate.dbc — 207 records, 35 fields, 140 bytes/record.
struct MailTemplate {
    static constexpr const char* kDbcFile = "MailTemplate.dbc";
    static constexpr const char* kDbcName = "MailTemplate.dbc";
    static constexpr std::uint32_t kFieldCount = 35;
    static constexpr std::uint32_t kRecordSize = 140;

    static constexpr std::uint32_t kId = 0;
};

/// Map.dbc — 135 records, 66 fields, 264 bytes/record.
struct Map {
    static constexpr const char* kDbcFile = "Map.dbc";
    static constexpr const char* kDbcName = "Map.dbc";
    static constexpr std::uint32_t kFieldCount = 66;
    static constexpr std::uint32_t kRecordSize = 264;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kDirectory = 4; // string
    static constexpr std::uint32_t kInstanceType = 8;
    static constexpr std::uint32_t kFlags = 12;
    static constexpr std::uint32_t kPvp = 16;
    static constexpr std::uint32_t kMapName = 20; // locstring (17 uint32s = 68 bytes)
    static constexpr std::uint32_t kAreaTableId = 88;
    static constexpr std::uint32_t kMapDescription0 = 92;  // locstring
    static constexpr std::uint32_t kMapDescription1 = 160; // locstring
    static constexpr std::uint32_t kLoadingScreenId = 228;
    static constexpr std::uint32_t kMinimapIconScale = 232; // float
    static constexpr std::uint32_t kCorpseMapId = 236;
    static constexpr std::uint32_t kCorpseEntranceX = 240; // float
    static constexpr std::uint32_t kCorpseEntranceY = 244; // float
    static constexpr std::uint32_t kTimeOfDayOverride = 248;
    static constexpr std::uint32_t kExpansionId = 252;
    static constexpr std::uint32_t kRaidOffset = 256;
    static constexpr std::uint32_t kMaxPlayers = 260;
};

/// MapDifficulty.dbc — 187 records, 23 fields, 92 bytes/record.
struct MapDifficulty {
    static constexpr const char* kDbcFile = "MapDifficulty.dbc";
    static constexpr const char* kDbcName = "MapDifficulty.dbc";
    static constexpr std::uint32_t kFieldCount = 23;
    static constexpr std::uint32_t kRecordSize = 92;

    static constexpr std::uint32_t kId = 0;
};

/// Material.dbc — 8 records, 5 fields, 20 bytes/record.
struct Material {
    static constexpr const char* kDbcFile = "Material.dbc";
    static constexpr const char* kDbcName = "Material.dbc";
    static constexpr std::uint32_t kFieldCount = 5;
    static constexpr std::uint32_t kRecordSize = 20;

    static constexpr std::uint32_t kId = 0;
};

/// Movie.dbc — 4 records, 3 fields, 12 bytes/record.
struct Movie {
    static constexpr const char* kDbcFile = "Movie.dbc";
    static constexpr const char* kDbcName = "Movie.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
};

/// MovieFileData.dbc — 8 records, 2 fields, 8 bytes/record.
struct MovieFileData {
    static constexpr const char* kDbcFile = "MovieFileData.dbc";
    static constexpr const char* kDbcName = "MovieFileData.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// MovieVariation.dbc — 10 records, 3 fields, 12 bytes/record.
struct MovieVariation {
    static constexpr const char* kDbcFile = "MovieVariation.dbc";
    static constexpr const char* kDbcName = "MovieVariation.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
};

/// NPCSounds.dbc — 301 records, 5 fields, 20 bytes/record.
struct NpcSounds {
    static constexpr const char* kDbcFile = "NPCSounds.dbc";
    static constexpr const char* kDbcName = "NPCSounds.dbc";
    static constexpr std::uint32_t kFieldCount = 5;
    static constexpr std::uint32_t kRecordSize = 20;

    static constexpr std::uint32_t kId = 0;
};

/// NameGen.dbc — 6232 records, 4 fields, 16 bytes/record.
struct NameGen {
    static constexpr const char* kDbcFile = "NameGen.dbc";
    static constexpr const char* kDbcName = "NameGen.dbc";
    static constexpr std::uint32_t kFieldCount = 4;
    static constexpr std::uint32_t kRecordSize = 16;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kName = 4; // string
    static constexpr std::uint32_t kRace = 8;
    static constexpr std::uint32_t kSex = 12;
};

/// NamesProfanity.dbc — 8267 records, 3 fields, 12 bytes/record.
struct NamesProfanity {
    static constexpr const char* kDbcFile = "NamesProfanity.dbc";
    static constexpr const char* kDbcName = "NamesProfanity.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
};

/// NamesReserved.dbc — 16330 records, 3 fields, 12 bytes/record.
struct NamesReserved {
    static constexpr const char* kDbcFile = "NamesReserved.dbc";
    static constexpr const char* kDbcName = "NamesReserved.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
};

/// ObjectEffect.dbc — 145 records, 12 fields, 48 bytes/record.
struct ObjectEffect {
    static constexpr const char* kDbcFile = "ObjectEffect.dbc";
    static constexpr const char* kDbcName = "ObjectEffect.dbc";
    static constexpr std::uint32_t kFieldCount = 12;
    static constexpr std::uint32_t kRecordSize = 48;

    static constexpr std::uint32_t kId = 0;
};

/// ObjectEffectGroup.dbc — 104 records, 2 fields, 8 bytes/record.
struct ObjectEffectGroup {
    static constexpr const char* kDbcFile = "ObjectEffectGroup.dbc";
    static constexpr const char* kDbcName = "ObjectEffectGroup.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// ObjectEffectModifier.dbc — 11 records, 8 fields, 32 bytes/record.
struct ObjectEffectModifier {
    static constexpr const char* kDbcFile = "ObjectEffectModifier.dbc";
    static constexpr const char* kDbcName = "ObjectEffectModifier.dbc";
    static constexpr std::uint32_t kFieldCount = 8;
    static constexpr std::uint32_t kRecordSize = 32;

    static constexpr std::uint32_t kId = 0;
};

/// ObjectEffectPackage.dbc — 29 records, 2 fields, 8 bytes/record.
struct ObjectEffectPackage {
    static constexpr const char* kDbcFile = "ObjectEffectPackage.dbc";
    static constexpr const char* kDbcName = "ObjectEffectPackage.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// ObjectEffectPackageElem.dbc — 151 records, 4 fields, 16 bytes/record.
struct ObjectEffectPackageElem {
    static constexpr const char* kDbcFile = "ObjectEffectPackageElem.dbc";
    static constexpr const char* kDbcName = "ObjectEffectPackageElem.dbc";
    static constexpr std::uint32_t kFieldCount = 4;
    static constexpr std::uint32_t kRecordSize = 16;

    static constexpr std::uint32_t kId = 0;
};

/// OverrideSpellData.dbc — 8 records, 12 fields, 48 bytes/record.
struct OverrideSpellData {
    static constexpr const char* kDbcFile = "OverrideSpellData.dbc";
    static constexpr const char* kDbcName = "OverrideSpellData.dbc";
    static constexpr std::uint32_t kFieldCount = 12;
    static constexpr std::uint32_t kRecordSize = 48;

    static constexpr std::uint32_t kId = 0;
};

/// Package.dbc — 1 records, 20 fields, 80 bytes/record.
struct Package {
    static constexpr const char* kDbcFile = "Package.dbc";
    static constexpr const char* kDbcName = "Package.dbc";
    static constexpr std::uint32_t kFieldCount = 20;
    static constexpr std::uint32_t kRecordSize = 80;

    static constexpr std::uint32_t kId = 0;
};

/// PageTextMaterial.dbc — 7 records, 2 fields, 8 bytes/record.
struct PageTextMaterial {
    static constexpr const char* kDbcFile = "PageTextMaterial.dbc";
    static constexpr const char* kDbcName = "PageTextMaterial.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// PaperDollItemFrame.dbc — 36 records, 3 fields, 12 bytes/record.
struct PaperDollItemFrame {
    static constexpr const char* kDbcFile = "PaperDollItemFrame.dbc";
    static constexpr const char* kDbcName = "PaperDollItemFrame.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kName = 0;    // string: "HeadSlot", "NeckSlot", ...
    static constexpr std::uint32_t kTexture = 4; // string: interface\paperdoll\UI-PaperDoll-Slot-*.blp
    static constexpr std::uint32_t kSlot = 8;    // inventory slot index (1, 2, ...; 0 for AmmoSlot)
};

/// ParticleColor.dbc — 106 records, 10 fields, 40 bytes/record.
struct ParticleColor {
    static constexpr const char* kDbcFile = "ParticleColor.dbc";
    static constexpr const char* kDbcName = "ParticleColor.dbc";
    static constexpr std::uint32_t kFieldCount = 10;
    static constexpr std::uint32_t kRecordSize = 40;

    static constexpr std::uint32_t kId = 0;
};

/// PetPersonality.dbc — 2 records, 24 fields, 96 bytes/record.
struct PetPersonality {
    static constexpr const char* kDbcFile = "PetPersonality.dbc";
    static constexpr const char* kDbcName = "PetPersonality.dbc";
    static constexpr std::uint32_t kFieldCount = 24;
    static constexpr std::uint32_t kRecordSize = 96;

    static constexpr std::uint32_t kId = 0;
};

/// PetitionType.dbc — 2 records, 3 fields, 12 bytes/record.
struct PetitionType {
    static constexpr const char* kDbcFile = "PetitionType.dbc";
    static constexpr const char* kDbcName = "PetitionType.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
};

/// PowerDisplay.dbc — 7 records, 6 fields, 15 bytes/record.
struct PowerDisplay {
    static constexpr const char* kDbcFile = "PowerDisplay.dbc";
    static constexpr const char* kDbcName = "PowerDisplay.dbc";
    static constexpr std::uint32_t kFieldCount = 6;
    static constexpr std::uint32_t kRecordSize = 15;

    static constexpr std::uint32_t kId = 0;
};

/// PvpDifficulty.dbc — 108 records, 6 fields, 24 bytes/record.
struct PvpDifficulty {
    static constexpr const char* kDbcFile = "PvpDifficulty.dbc";
    static constexpr const char* kDbcName = "PvpDifficulty.dbc";
    static constexpr std::uint32_t kFieldCount = 6;
    static constexpr std::uint32_t kRecordSize = 24;

    static constexpr std::uint32_t kId = 0;
};

/// QuestFactionReward.dbc — 2 records, 11 fields, 44 bytes/record.
struct QuestFactionReward {
    static constexpr const char* kDbcFile = "QuestFactionReward.dbc";
    static constexpr const char* kDbcName = "QuestFactionReward.dbc";
    static constexpr std::uint32_t kFieldCount = 11;
    static constexpr std::uint32_t kRecordSize = 44;

    static constexpr std::uint32_t kId = 0;         // 1: positive value ids, 2: negative (0x0058D050)
    static constexpr std::uint32_t kDifficulty = 4; // i32[10], by the absolute value id
};

/// QuestInfo.dbc — 11 records, 18 fields, 72 bytes/record.
struct QuestInfo {
    static constexpr const char* kDbcFile = "QuestInfo.dbc";
    static constexpr const char* kDbcName = "QuestInfo.dbc";
    static constexpr std::uint32_t kFieldCount = 18;
    static constexpr std::uint32_t kRecordSize = 72;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kInfoName = 4; // locstring (68 bytes); GetQuestLogTitle's tag (0x005E0070 reads +4)
};

/// QuestSort.dbc — 41 records, 18 fields, 72 bytes/record.
struct QuestSort {
    static constexpr const char* kDbcFile = "QuestSort.dbc";
    static constexpr const char* kDbcName = "QuestSort.dbc";
    static constexpr std::uint32_t kFieldCount = 18;
    static constexpr std::uint32_t kRecordSize = 72;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kSortName = 4; // locstring (68 bytes); the quest log's header (0x005E0000 reads +4)
};

/// QuestXP.dbc — 100 records, 11 fields, 44 bytes/record.
struct QuestXP {
    static constexpr const char* kDbcFile = "QuestXP.dbc";
    static constexpr const char* kDbcName = "QuestXP.dbc";
    static constexpr std::uint32_t kFieldCount = 11;
    static constexpr std::uint32_t kRecordSize = 44;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kDifficulty0 = 4; // 10 xp values by quest level below the player's
    static constexpr std::uint32_t kDifficultyCount = 10;
};

/// RandPropPoints.dbc — 300 records, 16 fields, 64 bytes/record.
struct RandPropPoints {
    static constexpr const char* kDbcFile = "RandPropPoints.dbc";
    static constexpr const char* kDbcName = "RandPropPoints.dbc";
    static constexpr std::uint32_t kFieldCount = 16;
    static constexpr std::uint32_t kRecordSize = 64;

    static constexpr std::uint32_t kId = 0;
};

/// Resistances.dbc — 7 records, 20 fields, 80 bytes/record.
struct Resistances {
    static constexpr const char* kDbcFile = "Resistances.dbc";
    static constexpr const char* kDbcName = "Resistances.dbc";
    static constexpr std::uint32_t kFieldCount = 20;
    static constexpr std::uint32_t kRecordSize = 80;

    static constexpr std::uint32_t kId = 0;
};

/// ScalingStatDistribution.dbc — 57 records, 22 fields, 88 bytes/record.
struct ScalingStatDistribution {
    static constexpr const char* kDbcFile = "ScalingStatDistribution.dbc";
    static constexpr const char* kDbcName = "ScalingStatDistribution.dbc";
    static constexpr std::uint32_t kFieldCount = 22;
    static constexpr std::uint32_t kRecordSize = 88;

    static constexpr std::uint32_t kId = 0;
};

/// ScalingStatValues.dbc — 80 records, 24 fields, 96 bytes/record.
struct ScalingStatValues {
    static constexpr const char* kDbcFile = "ScalingStatValues.dbc";
    static constexpr const char* kDbcName = "ScalingStatValues.dbc";
    static constexpr std::uint32_t kFieldCount = 24;
    static constexpr std::uint32_t kRecordSize = 96;

    static constexpr std::uint32_t kId = 0;
};

/// ScreenEffect.dbc — 40 records, 10 fields, 40 bytes/record.
struct ScreenEffect {
    static constexpr const char* kDbcFile = "ScreenEffect.dbc";
    static constexpr const char* kDbcName = "ScreenEffect.dbc";
    static constexpr std::uint32_t kFieldCount = 10;
    static constexpr std::uint32_t kRecordSize = 40;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kName = 4;   // string
    static constexpr std::uint32_t kEffect = 8; // 0 glow, 1 death, 2 nether world, 3 special (0x004F7020)
    // Type 3's parameters, handed to its effect as SetParams(3, row + 0xC): a colour (ARGB) and three ints.
    static constexpr std::uint32_t kParam0 = 12;
    static constexpr std::uint32_t kParam1 = 16;
    static constexpr std::uint32_t kParam2 = 20;
    static constexpr std::uint32_t kParam3 = 24;
    static constexpr std::uint32_t kLightParamsSlot = 28; // int32: the Light row's LightParams slot, -1 none
    static constexpr std::uint32_t kSoundAmbienceId = 32;
    static constexpr std::uint32_t kZoneMusicId = 36;
};

/// ServerMessages.dbc — 9 records, 18 fields, 72 bytes/record.
struct ServerMessages {
    static constexpr const char* kDbcFile = "ServerMessages.dbc";
    static constexpr const char* kDbcName = "ServerMessages.dbc";
    static constexpr std::uint32_t kFieldCount = 18;
    static constexpr std::uint32_t kRecordSize = 72;

    static constexpr std::uint32_t kId = 0;
};

/// SheatheSoundLookups.dbc — 33 records, 7 fields, 28 bytes/record.
struct SheatheSoundLookups {
    static constexpr const char* kDbcFile = "SheatheSoundLookups.dbc";
    static constexpr const char* kDbcName = "SheatheSoundLookups.dbc";
    static constexpr std::uint32_t kFieldCount = 7;
    static constexpr std::uint32_t kRecordSize = 28;

    static constexpr std::uint32_t kId = 0;
};

/// SkillCostsData.dbc — 1500 records, 5 fields, 20 bytes/record.
struct SkillCostsData {
    static constexpr const char* kDbcFile = "SkillCostsData.dbc";
    static constexpr const char* kDbcName = "SkillCostsData.dbc";
    static constexpr std::uint32_t kFieldCount = 5;
    static constexpr std::uint32_t kRecordSize = 20;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kSkillCostsId = 4; // SkillLine.SkillCostsID
    static constexpr std::uint32_t kCost = 8;         // uint32[3], by SkillRaceClassInfo.SkillCostIndex
};

/// SkillLine.dbc — 150 records, 56 fields, 224 bytes/record.
struct SkillLine {
    static constexpr const char* kDbcFile = "SkillLine.dbc";
    static constexpr const char* kDbcName = "SkillLine.dbc";
    static constexpr std::uint32_t kFieldCount = 56;
    static constexpr std::uint32_t kRecordSize = 224;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kCategory = 4;     // 7: a class's own (Frost, Fire, ...)
    static constexpr std::uint32_t kDisplayName = 12; // enUS of 17 locale strings
    static constexpr std::uint32_t kSpellIcon = 148;  // SpellIcon.dbc (the spellbook tab's icon; 0x0053BE70)
    static constexpr std::uint32_t kCanLink = 220;    // a profession with a trade link (0x00812030 reads row +0x1C)
    static constexpr std::uint32_t kSkillCostsId = 8; // SkillCostsData.dbc group (0x00810F50 reads row +8)
    static constexpr std::uint32_t kDescription = 80; // enUS of 17 locale strings (GetSkillLineInfo, row +0x10)
};

/// SkillLineAbility.dbc — 10219 records, 14 fields, 56 bytes/record.
struct SkillLineAbility {
    static constexpr const char* kDbcFile = "SkillLineAbility.dbc";
    static constexpr const char* kDbcName = "SkillLineAbility.dbc";
    static constexpr std::uint32_t kFieldCount = 14;
    static constexpr std::uint32_t kRecordSize = 56;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kSkillLine = 4;
    static constexpr std::uint32_t kSpell = 8;
    static constexpr std::uint32_t kRaceMask = 12; // 0: every race
    static constexpr std::uint32_t kClassMask = 16;
    static constexpr std::uint32_t kExcludeRace = 20;
    static constexpr std::uint32_t kExcludeClass = 24;
    static constexpr std::uint32_t kSupercededBySpell = 32; // the next rank (0x0071A670 reads +0x20)
};

/// SkillLineCategory.dbc — 8 records, 19 fields, 76 bytes/record.
struct SkillLineCategory {
    static constexpr const char* kDbcFile = "SkillLineCategory.dbc";
    static constexpr const char* kDbcName = "SkillLineCategory.dbc";
    static constexpr std::uint32_t kFieldCount = 19;
    static constexpr std::uint32_t kRecordSize = 76;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kName = 4;       // enUS of 17 locale strings
    static constexpr std::uint32_t kSortIndex = 72; // the skill frame's header order (0x005CD430)
};

/// SkillRaceClassInfo.dbc — 241 records, 8 fields, 32 bytes/record.
struct SkillRaceClassInfo {
    static constexpr const char* kDbcFile = "SkillRaceClassInfo.dbc";
    static constexpr const char* kDbcName = "SkillRaceClassInfo.dbc";
    static constexpr std::uint32_t kFieldCount = 8;
    static constexpr std::uint32_t kRecordSize = 32;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kSkill = 4;
    static constexpr std::uint32_t kRaceMask = 8; // -1: every race
    static constexpr std::uint32_t kClassMask = 12;
    static constexpr std::uint32_t kFlags = 16;          // 0x80: its spells go to the General tab (0x00542030)
    static constexpr std::uint32_t kMinLevel = 20;       // the level a flags-4 skill shows from (0x005CD9B0)
    static constexpr std::uint32_t kSkillTierId = 24;    // SkillTiers.dbc (0x00810460)
    static constexpr std::uint32_t kSkillCostIndex = 28; // SkillCostsData cost column 0..2 (0x00810F50)
};

/// SkillTiers.dbc — 26 records, 33 fields, 132 bytes/record.
struct SkillTiers {
    static constexpr const char* kDbcFile = "SkillTiers.dbc";
    static constexpr const char* kDbcName = "SkillTiers.dbc";
    static constexpr std::uint32_t kFieldCount = 33;
    static constexpr std::uint32_t kRecordSize = 132;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kCost = 4;   // uint32[16], by step (0x00810460)
    static constexpr std::uint32_t kValue = 68; // uint32[16]
};

/// SoundAmbience.dbc — 206 records, 3 fields, 12 bytes/record.
struct SoundAmbience {
    static constexpr const char* kDbcFile = "SoundAmbience.dbc";
    static constexpr const char* kDbcName = "SoundAmbience.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kDay = 4; // SoundEntries id (0x004C8C90 reads +4 / +8)
    static constexpr std::uint32_t kNight = 8;
};

/// SoundEmitters.dbc — 632 records, 10 fields, 40 bytes/record.
struct SoundEmitters {
    static constexpr const char* kDbcFile = "SoundEmitters.dbc";
    static constexpr const char* kDbcName = "SoundEmitters.dbc";
    static constexpr std::uint32_t kFieldCount = 10;
    static constexpr std::uint32_t kRecordSize = 40;

    static constexpr std::uint32_t kId = 0;
};

/// SoundEntries.dbc — 12941 records, 30 fields, 120 bytes/record.
struct SoundEntries {
    static constexpr const char* kDbcFile = "SoundEntries.dbc";
    static constexpr const char* kDbcName = "SoundEntries.dbc";
    static constexpr std::uint32_t kFieldCount = 30;
    static constexpr std::uint32_t kRecordSize = 120;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kSoundType = 4;
    static constexpr std::uint32_t kName = 8;             // string: what PlaySound("name") finds (0x004CCAA0)
    static constexpr std::uint32_t kFile0 = 12;           // 10 strings: file names under kDirectory
    static constexpr std::uint32_t kFreq0 = 52;           // 10 ints: each file's weight in the pick (0x004CBAC0)
    static constexpr std::uint32_t kDirectory = 92;       // string
    static constexpr std::uint32_t kVolume = 96;          // float
    static constexpr std::uint32_t kFlags = 100;          // 0x200 loops (0x004C6A40)
    static constexpr std::uint32_t kMinDistance = 104;    // float
    static constexpr std::uint32_t kDistanceCutoff = 108; // float
    static constexpr std::uint32_t kEaxDef = 112;
    static constexpr std::uint32_t kSoundEntriesAdvanced = 116;
};

/// SoundEntriesAdvanced.dbc — 1641 records, 24 fields, 96 bytes/record.
struct SoundEntriesAdvanced {
    static constexpr const char* kDbcFile = "SoundEntriesAdvanced.dbc";
    static constexpr const char* kDbcName = "SoundEntriesAdvanced.dbc";
    static constexpr std::uint32_t kFieldCount = 24;
    static constexpr std::uint32_t kRecordSize = 96;

    static constexpr std::uint32_t kId = 0;
};

/// SoundFilter.dbc — 20 records, 2 fields, 8 bytes/record.
struct SoundFilter {
    static constexpr const char* kDbcFile = "SoundFilter.dbc";
    static constexpr const char* kDbcName = "SoundFilter.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// SoundFilterElem.dbc — 51 records, 13 fields, 52 bytes/record.
struct SoundFilterElem {
    static constexpr const char* kDbcFile = "SoundFilterElem.dbc";
    static constexpr const char* kDbcName = "SoundFilterElem.dbc";
    static constexpr std::uint32_t kFieldCount = 13;
    static constexpr std::uint32_t kRecordSize = 52;

    static constexpr std::uint32_t kId = 0;
};

/// SoundProviderPreferences.dbc — 32 records, 24 fields, 96 bytes/record.
struct SoundProviderPreferences {
    static constexpr const char* kDbcFile = "SoundProviderPreferences.dbc";
    static constexpr const char* kDbcName = "SoundProviderPreferences.dbc";
    static constexpr std::uint32_t kFieldCount = 24;
    static constexpr std::uint32_t kRecordSize = 96;

    static constexpr std::uint32_t kId = 0;
};

/// SoundSamplePreferences.dbc — 2 records, 17 fields, 68 bytes/record.
struct SoundSamplePreferences {
    static constexpr const char* kDbcFile = "SoundSamplePreferences.dbc";
    static constexpr const char* kDbcName = "SoundSamplePreferences.dbc";
    static constexpr std::uint32_t kFieldCount = 17;
    static constexpr std::uint32_t kRecordSize = 68;

    static constexpr std::uint32_t kId = 0;
};

/// SoundWaterType.dbc — 12 records, 4 fields, 16 bytes/record.
struct SoundWaterType {
    static constexpr const char* kDbcFile = "SoundWaterType.dbc";
    static constexpr const char* kDbcName = "SoundWaterType.dbc";
    static constexpr std::uint32_t kFieldCount = 4;
    static constexpr std::uint32_t kRecordSize = 16;

    static constexpr std::uint32_t kId = 0;
};

/// SpamMessages.dbc — 133 records, 2 fields, 8 bytes/record.
struct SpamMessages {
    static constexpr const char* kDbcFile = "SpamMessages.dbc";
    static constexpr const char* kDbcName = "SpamMessages.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// Spell.dbc — 49839 records, 234 fields, 936 bytes/record.
struct Spell {
    static constexpr const char* kDbcFile = "Spell.dbc";
    static constexpr const char* kDbcName = "Spell.dbc";
    static constexpr std::uint32_t kFieldCount = 234;
    static constexpr std::uint32_t kRecordSize = 936;

    // The layout of the client's generated reader, SpellRec_Read (orig: 0x008A65E0), which reads the
    // record in disk order with one SFile_Read per field or array - its read sizes give the arrays
    // below. Stances/StancesNot are 64-bit masks (one 8-byte read each). The four locstrings are 17
    // dwords on disk (16 locale slots + a flags word); read them with `RecordView::getLocString`.
    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kCategory = 4;
    static constexpr std::uint32_t kDispelType = 8;
    static constexpr std::uint32_t kMechanic = 12;
    static constexpr std::uint32_t kAttributes = 16;
    static constexpr std::uint32_t kAttributesEx = 20;
    static constexpr std::uint32_t kAttributesEx2 = 24;
    static constexpr std::uint32_t kAttributesEx3 = 28;
    static constexpr std::uint32_t kAttributesEx4 = 32;
    static constexpr std::uint32_t kAttributesEx5 = 36;
    static constexpr std::uint32_t kAttributesEx6 = 40;
    static constexpr std::uint32_t kAttributesEx7 = 44;
    static constexpr std::uint32_t kStances = 48;    // u64
    static constexpr std::uint32_t kStancesNot = 56; // u64
    static constexpr std::uint32_t kTargets = 64;
    static constexpr std::uint32_t kTargetCreatureType = 68;
    static constexpr std::uint32_t kRequiresSpellFocus = 72;
    static constexpr std::uint32_t kFacingCasterFlags = 76;
    static constexpr std::uint32_t kCasterAuraState = 80;
    static constexpr std::uint32_t kTargetAuraState = 84;
    static constexpr std::uint32_t kCasterAuraStateNot = 88;
    static constexpr std::uint32_t kTargetAuraStateNot = 92;
    static constexpr std::uint32_t kCasterAuraSpell = 96;
    static constexpr std::uint32_t kTargetAuraSpell = 100;
    static constexpr std::uint32_t kExcludeCasterAuraSpell = 104;
    static constexpr std::uint32_t kExcludeTargetAuraSpell = 108;
    static constexpr std::uint32_t kCastingTimeIndex = 112; // SpellCastTimes.dbc
    static constexpr std::uint32_t kRecoveryTime = 116;     // ms
    static constexpr std::uint32_t kCategoryRecoveryTime = 120;
    static constexpr std::uint32_t kInterruptFlags = 124;
    static constexpr std::uint32_t kAuraInterruptFlags = 128;
    static constexpr std::uint32_t kChannelInterruptFlags = 132;
    static constexpr std::uint32_t kProcFlags = 136;
    static constexpr std::uint32_t kProcChance = 140;
    static constexpr std::uint32_t kProcCharges = 144;
    static constexpr std::uint32_t kMaxLevel = 148;
    static constexpr std::uint32_t kBaseLevel = 152;
    static constexpr std::uint32_t kSpellLevel = 156;
    static constexpr std::uint32_t kDurationIndex = 160; // SpellDuration.dbc
    static constexpr std::uint32_t kPowerType = 164;
    static constexpr std::uint32_t kManaCost = 168;
    static constexpr std::uint32_t kManaCostPerLevel = 172;
    static constexpr std::uint32_t kManaPerSecond = 176;
    static constexpr std::uint32_t kManaPerSecondPerLevel = 180;
    static constexpr std::uint32_t kRangeIndex = 184; // SpellRange.dbc
    static constexpr std::uint32_t kSpeed = 188;      // float, yards/s (0 = instant)
    static constexpr std::uint32_t kModalNextSpell = 192;
    static constexpr std::uint32_t kStackAmount = 196;
    static constexpr std::uint32_t kTotem0 = 200;        // 2 x item id
    static constexpr std::uint32_t kReagent0 = 208;      // 8 x item id
    static constexpr std::uint32_t kReagentCount0 = 240; // 8 x count
    static constexpr std::uint32_t kEquippedItemClass = 272;
    static constexpr std::uint32_t kEquippedItemSubClassMask = 276;
    static constexpr std::uint32_t kEquippedItemInventoryTypeMask = 280;
    // Per-effect values: 3 x each, effect i at +4*i.
    static constexpr std::uint32_t kEffect0 = 284;
    static constexpr std::uint32_t kEffectDieSides0 = 296;
    static constexpr std::uint32_t kEffectRealPointsPerLevel0 = 308; // float
    static constexpr std::uint32_t kEffectBasePoints0 = 320;
    static constexpr std::uint32_t kEffectMechanic0 = 332;
    static constexpr std::uint32_t kEffectImplicitTargetA0 = 344;
    static constexpr std::uint32_t kEffectImplicitTargetB0 = 356;
    static constexpr std::uint32_t kEffectRadiusIndex0 = 368; // SpellRadius.dbc
    static constexpr std::uint32_t kEffectApplyAuraName0 = 380;
    static constexpr std::uint32_t kEffectAmplitude0 = 392;     // ms
    static constexpr std::uint32_t kEffectMultipleValue0 = 404; // float
    static constexpr std::uint32_t kEffectChainTarget0 = 416;
    static constexpr std::uint32_t kEffectItemType0 = 428;
    static constexpr std::uint32_t kEffectMiscValue0 = 440;
    static constexpr std::uint32_t kEffectMiscValueB0 = 452;
    static constexpr std::uint32_t kEffectTriggerSpell0 = 464;
    static constexpr std::uint32_t kEffectPointsPerComboPoint0 = 476; // float
    static constexpr std::uint32_t kEffectSpellClassMaskA0 = 488;
    static constexpr std::uint32_t kEffectSpellClassMaskB0 = 500;
    static constexpr std::uint32_t kEffectSpellClassMaskC0 = 512;
    static constexpr std::uint32_t kSpellVisual0 = 524; // 2 x SpellVisual.dbc
    static constexpr std::uint32_t kSpellIconId = 532;
    static constexpr std::uint32_t kActiveIconId = 536;
    static constexpr std::uint32_t kSpellPriority = 540;
    static constexpr std::uint32_t kSpellName = 544;   // locstring
    static constexpr std::uint32_t kRank = 612;        // locstring
    static constexpr std::uint32_t kDescription = 680; // locstring
    static constexpr std::uint32_t kToolTip = 748;     // locstring
    static constexpr std::uint32_t kManaCostPercentage = 816;
    static constexpr std::uint32_t kStartRecoveryCategory = 820; // 133 = the global cooldown
    static constexpr std::uint32_t kStartRecoveryTime = 824;     // ms
    static constexpr std::uint32_t kMaxTargetLevel = 828;
    static constexpr std::uint32_t kSpellFamilyName = 832;
    static constexpr std::uint32_t kSpellFamilyFlags0 = 836; // 3 x u32
    static constexpr std::uint32_t kMaxAffectedTargets = 848;
    static constexpr std::uint32_t kDmgClass = 852;
    static constexpr std::uint32_t kPreventionType = 856;
    static constexpr std::uint32_t kStanceBarOrder = 860;
    static constexpr std::uint32_t kEffectDamageMultiplier0 = 864; // 3 x float
    static constexpr std::uint32_t kMinFactionId = 876;
    static constexpr std::uint32_t kMinReputation = 880;
    static constexpr std::uint32_t kRequiredAuraVision = 884;
    static constexpr std::uint32_t kTotemCategory0 = 888; // 2 x TotemCategory.dbc
    static constexpr std::uint32_t kAreaGroupId = 896;
    static constexpr std::uint32_t kSchoolMask = 900;
    static constexpr std::uint32_t kRuneCostId = 904;
    static constexpr std::uint32_t kSpellMissileId = 908;
    static constexpr std::uint32_t kPowerDisplayId = 912;
    static constexpr std::uint32_t kEffectBonusMultiplier0 = 916; // 3 x float
    static constexpr std::uint32_t kSpellDescriptionVariableId = 928;
    static constexpr std::uint32_t kSpellDifficultyId = 932;
    static_assert(kSpellDifficultyId + 4 == kRecordSize, "the reader ends at the record's end");
};

/// SpellCastTimes.dbc — 70 records, 4 fields, 16 bytes/record.
struct SpellCastTimes {
    static constexpr const char* kDbcFile = "SpellCastTimes.dbc";
    static constexpr const char* kDbcName = "SpellCastTimes.dbc";
    static constexpr std::uint32_t kFieldCount = 4;
    static constexpr std::uint32_t kRecordSize = 16;

    static constexpr std::uint32_t kId = 0;
    // orig: the reader FUN_008B72B0 reads four u32s. Base + PerLevel x level, but not below Minimum.
    static constexpr std::uint32_t kBase = 4; // ms (i32)
    static constexpr std::uint32_t kPerLevel = 8;
    static constexpr std::uint32_t kMinimum = 12;
};

/// SpellCategory.dbc — 262 records, 2 fields, 8 bytes/record.
struct SpellCategory {
    static constexpr const char* kDbcFile = "SpellCategory.dbc";
    static constexpr const char* kDbcName = "SpellCategory.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kFlags = 4; // 1: the cooldown scales with the main hand's speed
};

/// SpellChainEffects.dbc — 935 records, 48 fields, 177 bytes/record.
struct SpellChainEffects {
    static constexpr const char* kDbcFile = "SpellChainEffects.dbc";
    static constexpr const char* kDbcName = "SpellChainEffects.dbc";
    static constexpr std::uint32_t kFieldCount = 48;
    static constexpr std::uint32_t kRecordSize = 177;

    static constexpr std::uint32_t kId = 0;
};

/// SpellDescriptionVariables.dbc — 30 records, 2 fields, 8 bytes/record.
struct SpellDescriptionVariables {
    static constexpr const char* kDbcFile = "SpellDescriptionVariables.dbc";
    static constexpr const char* kDbcName = "SpellDescriptionVariables.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kVariables = 4; // string: "$name=definition" lines
};

/// SpellDifficulty.dbc — 581 records, 5 fields, 20 bytes/record.
struct SpellDifficulty {
    static constexpr const char* kDbcFile = "SpellDifficulty.dbc";
    static constexpr const char* kDbcName = "SpellDifficulty.dbc";
    static constexpr std::uint32_t kFieldCount = 5;
    static constexpr std::uint32_t kRecordSize = 20;

    static constexpr std::uint32_t kId = 0;
};

/// SpellDispelType.dbc — 12 records, 21 fields, 84 bytes/record.
struct SpellDispelType {
    static constexpr const char* kDbcFile = "SpellDispelType.dbc";
    static constexpr const char* kDbcName = "SpellDispelType.dbc";
    static constexpr std::uint32_t kFieldCount = 21;
    static constexpr std::uint32_t kRecordSize = 84;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kName = 4; // locstring
    // The client's record: +8 mask, +0xC immunityPossible, +0x10 internalName (read by UnitAura, 0x006147C0).
    static constexpr std::uint32_t kMask = 72;             // the dispel types it stands for; 0: only itself
    static constexpr std::uint32_t kImmunityPossible = 76; // 1 for Magic, Curse, Disease, Poison
    static constexpr std::uint32_t kInternalName = 80;     // string: "Magic", "Curse", ...
};

/// SpellDuration.dbc — 130 records, 4 fields, 16 bytes/record.
struct SpellDuration {
    static constexpr const char* kDbcFile = "SpellDuration.dbc";
    static constexpr const char* kDbcName = "SpellDuration.dbc";
    static constexpr std::uint32_t kFieldCount = 4;
    static constexpr std::uint32_t kRecordSize = 16;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kDuration = 4; // ms (i32; -1 for none)
    static constexpr std::uint32_t kDurationPerLevel = 8;
    static constexpr std::uint32_t kMaxDuration = 12;
};

/// SpellEffectCameraShakes.dbc — 30 records, 4 fields, 16 bytes/record.
struct SpellEffectCameraShakes {
    static constexpr const char* kDbcFile = "SpellEffectCameraShakes.dbc";
    static constexpr const char* kDbcName = "SpellEffectCameraShakes.dbc";
    static constexpr std::uint32_t kFieldCount = 4;
    static constexpr std::uint32_t kRecordSize = 16;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kCameraShake0 = 4; // three CameraShakes ids (orig: 0x007FA620)
};

/// SpellFocusObject.dbc — 379 records, 18 fields, 72 bytes/record.
struct SpellFocusObject {
    static constexpr const char* kDbcFile = "SpellFocusObject.dbc";
    static constexpr const char* kDbcName = "SpellFocusObject.dbc";
    static constexpr std::uint32_t kFieldCount = 18;
    static constexpr std::uint32_t kRecordSize = 72;

    static constexpr std::uint32_t kId = 0;
};

/// SpellIcon.dbc — 3226 records, 2 fields, 8 bytes/record.
struct SpellIcon {
    static constexpr const char* kDbcFile = "SpellIcon.dbc";
    static constexpr const char* kDbcName = "SpellIcon.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kTextureFilename = 4; // "Interface\\Icons\\Spell_Fire_FlameBolt", no extension
};

/// SpellItemEnchantment.dbc — 2656 records, 38 fields, 152 bytes/record.
struct SpellItemEnchantment {
    static constexpr const char* kDbcFile = "SpellItemEnchantment.dbc";
    static constexpr const char* kDbcName = "SpellItemEnchantment.dbc";
    static constexpr std::uint32_t kFieldCount = 38;
    static constexpr std::uint32_t kRecordSize = 152;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kName = 56; ///< column 14: localised name (0x00751050's +0x38)
    // Flags, column 32 (the client's in-memory row +0x40, which keeps one name pointer at +0x38): 0x1 binds the item
    // (soulbound, 0x00708520; BIND_ENCHANT 0x005210D0), 0x2 keeps it out of the combat log (0x00751050).
    static constexpr std::uint32_t kFlags = 128;
    // DBCache_GetRecord's row starts after the ID (0x00706EC0/0x00707C60 read Effect at row+0 and EffectArg at
    // row+0x24); from a DbcRecordView, which includes the ID, those are +4 and +0x28.
    static constexpr std::uint32_t kEffect0 = 4;
    static constexpr std::uint32_t kEffectArg0 = 40;
};

/// SpellItemEnchantmentCondition.dbc — 49 records, 31 fields, 64 bytes/record.
struct SpellItemEnchantmentCondition {
    static constexpr const char* kDbcFile = "SpellItemEnchantmentCondition.dbc";
    static constexpr const char* kDbcName = "SpellItemEnchantmentCondition.dbc";
    static constexpr std::uint32_t kFieldCount = 31;
    static constexpr std::uint32_t kRecordSize = 64;

    static constexpr std::uint32_t kId = 0;
};

/// SpellMechanic.dbc — 31 records, 18 fields, 72 bytes/record.
struct SpellMechanic {
    static constexpr const char* kDbcFile = "SpellMechanic.dbc";
    static constexpr const char* kDbcName = "SpellMechanic.dbc";
    static constexpr std::uint32_t kFieldCount = 18;
    static constexpr std::uint32_t kRecordSize = 72;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kState = 4; // FUN_005D62A0 selects a mechanic whose word here is 3
};

/// SpellMissile.dbc — 105 records, 15 fields, 60 bytes/record.
struct SpellMissile {
    static constexpr const char* kDbcFile = "SpellMissile.dbc";
    static constexpr const char* kDbcName = "SpellMissile.dbc";
    static constexpr std::uint32_t kFieldCount = 15;
    static constexpr std::uint32_t kRecordSize = 60;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kFlags = 4;
    static constexpr std::uint32_t kPitchMin = 8;         // float, radians
    static constexpr std::uint32_t kPitchMax = 12;        // float, radians
    static constexpr std::uint32_t kSpeedMin = 16;        // float, yards/s
    static constexpr std::uint32_t kSpeedMax = 20;        // float, yards/s
    static constexpr std::uint32_t kFacingSpreadMin = 24; // float
    static constexpr std::uint32_t kFacingSpreadMax = 28; // float
    static constexpr std::uint32_t kPitchSpreadMin = 32;  // float
    static constexpr std::uint32_t kPitchSpreadMax = 36;  // float
    static constexpr std::uint32_t kSpeedSpreadMin = 40;  // float
    static constexpr std::uint32_t kSpeedSpreadMax = 44;  // float
    static constexpr std::uint32_t kGravity = 48;         // float, 19.29 in 104 rows
    static constexpr std::uint32_t kMaxDuration = 52;     // float, seconds
    static constexpr std::uint32_t kCollisionRadius = 56; // float, yards
};

/// SpellMissileMotion.dbc — 204 records, 5 fields, 20 bytes/record.
struct SpellMissileMotion {
    static constexpr const char* kDbcFile = "SpellMissileMotion.dbc";
    static constexpr const char* kDbcName = "SpellMissileMotion.dbc";
    static constexpr std::uint32_t kFieldCount = 5;
    static constexpr std::uint32_t kRecordSize = 20;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kName = 4;       // string
    static constexpr std::uint32_t kScriptBody = 8; // string: Lua (spell_visuals.md "Missiles")
    static constexpr std::uint32_t kFlags = 12;
    static constexpr std::uint32_t kMissileCount = 16; // copies of the missile (orig: 0x00733E20 reads +0x10)
};

/// SpellRadius.dbc — 58 records, 4 fields, 16 bytes/record.
struct SpellRadius {
    static constexpr const char* kDbcFile = "SpellRadius.dbc";
    static constexpr const char* kDbcName = "SpellRadius.dbc";
    static constexpr std::uint32_t kFieldCount = 4;
    static constexpr std::uint32_t kRecordSize = 16;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kRadius = 4; // yards (float)
    static constexpr std::uint32_t kRadiusPerLevel = 8;
    static constexpr std::uint32_t kRadiusMax = 12;
};

/// SpellRange.dbc — 64 records, 40 fields, 160 bytes/record.
struct SpellRange {
    static constexpr const char* kDbcFile = "SpellRange.dbc";
    static constexpr const char* kDbcName = "SpellRange.dbc";
    static constexpr std::uint32_t kFieldCount = 40;
    static constexpr std::uint32_t kRecordSize = 160;

    static constexpr std::uint32_t kId = 0;
    // 40 fields: id, 2 x min, 2 x max (yards; [0] hostile, [1] friendly), flags, two locstrings.
    static constexpr std::uint32_t kRangeMin0 = 4;  // 2 x float
    static constexpr std::uint32_t kRangeMax0 = 12; // 2 x float
    static constexpr std::uint32_t kFlags = 20;
    static constexpr std::uint32_t kDisplayName = 24;      // locstring
    static constexpr std::uint32_t kDisplayNameShort = 92; // locstring
    static_assert(kDisplayNameShort + 17 * 4 == kRecordSize, "the second locstring ends the record");
};

/// SpellRuneCost.dbc — 475 records, 5 fields, 20 bytes/record.
struct SpellRuneCost {
    static constexpr const char* kDbcFile = "SpellRuneCost.dbc";
    static constexpr const char* kDbcName = "SpellRuneCost.dbc";
    static constexpr std::uint32_t kFieldCount = 5;
    static constexpr std::uint32_t kRecordSize = 20;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kBlood = 4; // runes of each type the spell costs (0x005EE5B0 reads +4, +8, +0xC)
    static constexpr std::uint32_t kUnholy = 8;
    static constexpr std::uint32_t kFrost = 12;
    static constexpr std::uint32_t kRunicPower = 16; // runic power it gives
};

/// SpellShapeshiftForm.dbc — 32 records, 35 fields, 140 bytes/record.
struct SpellShapeshiftForm {
    static constexpr const char* kDbcFile = "SpellShapeshiftForm.dbc";
    static constexpr const char* kDbcName = "SpellShapeshiftForm.dbc";
    static constexpr std::uint32_t kFieldCount = 35;
    static constexpr std::uint32_t kRecordSize = 140;

    static constexpr std::uint32_t kId = 0;
    // The bonus action bar the form shows (1..4; 0 none). Read by 0x005A83C0 at the in-memory record's +4.
    // Checked 2026-10-28 (T-0229): Cat 1, Tree of Life 2, Bear 3, Moonkin 4, Stealth 1, the stances 1..3.
    static constexpr std::uint32_t kBonusActionBar = 4;
    static constexpr std::uint32_t kName = 8; // locstring ("Battle Stance")
    // After the name locstring (8..0x4C): 0x400 casts nothing but its own stance spells, 0x100 no auto-unshift.
    static constexpr std::uint32_t kFlags = 76;
    // The form's creature type (CreatureType.dbc; 0x0071F300 reads it in memory at +0x10): Cat Form 1, a beast.
    static constexpr std::uint32_t kCreatureType = 80;
    // The form's Auto Attack icon (SpellIcon.dbc; in memory at +0x14, read by 0x005A84D0): Cat Form 1534, Bear 496.
    static constexpr std::uint32_t kAttackIcon = 84;
    // 8 x u32 preset spells (a possess-style bar); after the name locstring (8..0x4C), flags, creature type,
    // attack icon, combat round time and 4 display ids. 0x005A7C50 tests them (in memory at +0x2C).
    static constexpr std::uint32_t kPresetSpell = 108;
    static constexpr std::uint32_t kPresetSpells = 8;
};

/// SpellVisual.dbc — 9406 records, 32 fields, 128 bytes/record.
struct SpellVisual {
    static constexpr const char* kDbcFile = "SpellVisual.dbc";
    static constexpr const char* kDbcName = "SpellVisual.dbc";
    static constexpr std::uint32_t kFieldCount = 32;
    static constexpr std::uint32_t kRecordSize = 128;

    static constexpr std::uint32_t kId = 0;
    // orig: the reader FUN_008B93F0 reads 32 u32s. Kits are SpellVisualKit ids; the missile model a
    // SpellVisualEffectName id. Names: wowdev, checked against what the client does with them
    // (docs/re/spell-visuals.md).
    static constexpr std::uint32_t kPrecastKit = 4;
    static constexpr std::uint32_t kCastKit = 8;
    static constexpr std::uint32_t kImpactKit = 12;
    static constexpr std::uint32_t kStateKit = 16;
    static constexpr std::uint32_t kStateDoneKit = 20;
    static constexpr std::uint32_t kChannelKit = 24;
    static constexpr std::uint32_t kHasMissile = 28;
    static constexpr std::uint32_t kMissileModel = 32; // SpellVisualEffectName
    static constexpr std::uint32_t kMissilePathType = 36;
    static constexpr std::uint32_t kMissileDestinationAttachment = 40;
    static constexpr std::uint32_t kMissileSound = 44;
    static constexpr std::uint32_t kAnimEventSoundId = 48;
    static constexpr std::uint32_t kFlags = 52;
    static constexpr std::uint32_t kCasterImpactKit = 56;
    static constexpr std::uint32_t kTargetImpactKit = 60;
    static constexpr std::uint32_t kMissileAttachment = 64;
    static constexpr std::uint32_t kMissileFollowGroundHeight = 68;
    static constexpr std::uint32_t kMissileFollowGroundDropSpeed = 72;
    static constexpr std::uint32_t kMissileFollowGroundApproach = 76;
    static constexpr std::uint32_t kMissileFollowGroundFlags = 80;
    static constexpr std::uint32_t kMissileMotion = 84;
    static constexpr std::uint32_t kMissileTargetingKit = 88;
    static constexpr std::uint32_t kInstantAreaKit = 92;
    static constexpr std::uint32_t kImpactAreaKit = 96;
    static constexpr std::uint32_t kPersistentAreaKit = 100;
    static constexpr std::uint32_t kMissileCastOffset = 104;   // 3 x float
    static constexpr std::uint32_t kMissileImpactOffset = 116; // 3 x float
    static_assert(kMissileImpactOffset + 12 == kRecordSize, "the reader ends at the record's end");
};

/// SpellVisualEffectName.dbc — 3965 records, 7 fields, 28 bytes/record.
struct SpellVisualEffectName {
    static constexpr const char* kDbcFile = "SpellVisualEffectName.dbc";
    static constexpr const char* kDbcName = "SpellVisualEffectName.dbc";
    static constexpr std::uint32_t kFieldCount = 7;
    static constexpr std::uint32_t kRecordSize = 28;

    static constexpr std::uint32_t kId = 0;
    // The loader checks 7 columns and 28-byte rows. Model is an .mdx path (read as the .m2).
    static constexpr std::uint32_t kName = 4;     // string
    static constexpr std::uint32_t kFileName = 8; // string
    static constexpr std::uint32_t kAreaEffectSize = 12;
    static constexpr std::uint32_t kScale = 16;
    static constexpr std::uint32_t kMinAllowedScale = 20;
    static constexpr std::uint32_t kMaxAllowedScale = 24;
};

/// SpellVisualKit.dbc — 8663 records, 38 fields, 152 bytes/record.
struct SpellVisualKit {
    static constexpr const char* kDbcFile = "SpellVisualKit.dbc";
    static constexpr const char* kDbcName = "SpellVisualKit.dbc";
    static constexpr std::uint32_t kFieldCount = 38;
    static constexpr std::uint32_t kRecordSize = 152;

    static constexpr std::uint32_t kId = 0;
    // orig: the reader FUN_008B9120 (21 reads: 11 u32, 3, 3 u32, then four arrays of four, a u32).
    // The effects are SpellVisualEffectName ids; the kit player FUN_00745230 hangs each on the M2
    // attachment point noted (docs/re/spell-visuals.md).
    static constexpr std::uint32_t kStartAnimId = 4;      // AnimationData: played once first
    static constexpr std::uint32_t kAnimId = 8;           // ... then this one
    static constexpr std::uint32_t kHeadEffect = 12;      // attachment 20 (Head)
    static constexpr std::uint32_t kChestEffect = 16;     // 34 (Chest)
    static constexpr std::uint32_t kBaseEffect = 20;      // 19 (Base)
    static constexpr std::uint32_t kLeftHandEffect = 24;  // 21 (SpellLeftHand)
    static constexpr std::uint32_t kRightHandEffect = 28; // 22 (SpellRightHand)
    static constexpr std::uint32_t kBreathEffect = 32;    // 17 (Breath)
    static constexpr std::uint32_t kLeftWeaponEffect = 36;
    static constexpr std::uint32_t kRightWeaponEffect = 40;
    static constexpr std::uint32_t kSpecialEffect0 = 44; // 3 x: attachments 23, 24, 25 (Special1..3)
    static constexpr std::uint32_t kWorldEffect = 56;    // placed in the world, not on the unit
    static constexpr std::uint32_t kSoundId = 60;
    static constexpr std::uint32_t kShakeId = 64;
    static constexpr std::uint32_t kCharProc0 = 68;        // 4 x
    static constexpr std::uint32_t kCharParamZero0 = 84;   // 4 x float
    static constexpr std::uint32_t kCharParamOne0 = 100;   // 4 x float
    static constexpr std::uint32_t kCharParamTwo0 = 116;   // 4 x float
    static constexpr std::uint32_t kCharParamThree0 = 132; // 4 x float
    static constexpr std::uint32_t kFlags = 148;
    static_assert(kFlags + 4 == kRecordSize, "the reader ends at the record's end");
};

/// SpellVisualKitAreaModel.dbc — 15 records, 3 fields, 12 bytes/record.
struct SpellVisualKitAreaModel {
    static constexpr const char* kDbcFile = "SpellVisualKitAreaModel.dbc";
    static constexpr const char* kDbcName = "SpellVisualKitAreaModel.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
};

/// SpellVisualKitModelAttach.dbc — 591 records, 10 fields, 40 bytes/record.
struct SpellVisualKitModelAttach {
    static constexpr const char* kDbcFile = "SpellVisualKitModelAttach.dbc";
    static constexpr const char* kDbcName = "SpellVisualKitModelAttach.dbc";
    static constexpr std::uint32_t kFieldCount = 10;
    static constexpr std::uint32_t kRecordSize = 40;

    static constexpr std::uint32_t kId = 0;
};

/// SpellVisualPrecastTransitions.dbc — 3 records, 3 fields, 12 bytes/record.
struct SpellVisualPrecastTransitions {
    static constexpr const char* kDbcFile = "SpellVisualPrecastTransitions.dbc";
    static constexpr const char* kDbcName = "SpellVisualPrecastTransitions.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
};

/// StableSlotPrices.dbc — 4 records, 2 fields, 8 bytes/record.
struct StableSlotPrices {
    static constexpr const char* kDbcFile = "StableSlotPrices.dbc";
    static constexpr const char* kDbcName = "StableSlotPrices.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// Startup_Strings.dbc — 9 records, 19 fields, 76 bytes/record.
struct StartupStrings {
    static constexpr const char* kDbcFile = "Startup_Strings.dbc";
    static constexpr const char* kDbcName = "Startup_Strings.dbc";
    static constexpr std::uint32_t kFieldCount = 19;
    static constexpr std::uint32_t kRecordSize = 76;

    static constexpr std::uint32_t kId = 0;
};

/// Stationery.dbc — 7 records, 4 fields, 16 bytes/record.
struct Stationery {
    static constexpr const char* kDbcFile = "Stationery.dbc";
    static constexpr const char* kDbcName = "Stationery.dbc";
    static constexpr std::uint32_t kFieldCount = 4;
    static constexpr std::uint32_t kRecordSize = 16;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kItemId = 4; // docs/re/mail.md: 8164, 9311, ... 46830
};

/// StringLookups.dbc — 9 records, 2 fields, 8 bytes/record.
struct StringLookups {
    static constexpr const char* kDbcFile = "StringLookups.dbc";
    static constexpr const char* kDbcName = "StringLookups.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// SummonProperties.dbc — 200 records, 6 fields, 24 bytes/record.
struct SummonProperties {
    static constexpr const char* kDbcFile = "SummonProperties.dbc";
    static constexpr const char* kDbcName = "SummonProperties.dbc";
    static constexpr std::uint32_t kFieldCount = 6;
    static constexpr std::uint32_t kRecordSize = 24;

    static constexpr std::uint32_t kId = 0;
    // The owned unit's name line, GlobalStrings UNITNAME_SUMMON_TITLE<n> (0x0061E830): 0 none, -1 the default.
    static constexpr std::uint32_t kTitle = 12;
    static constexpr std::uint32_t kSlot = 16; // 5: a companion (a critter; 0x008009B0)
};

/// Talent.dbc — 892 records, 23 fields, 92 bytes/record.
struct Talent {
    static constexpr const char* kDbcFile = "Talent.dbc";
    static constexpr const char* kDbcName = "Talent.dbc";
    static constexpr std::uint32_t kFieldCount = 23;
    static constexpr std::uint32_t kRecordSize = 92;

    static constexpr std::uint32_t kId = 0;
};

/// TalentTab.dbc — 33 records, 24 fields, 96 bytes/record.
struct TalentTab {
    static constexpr const char* kDbcFile = "TalentTab.dbc";
    static constexpr const char* kDbcName = "TalentTab.dbc";
    static constexpr std::uint32_t kFieldCount = 24;
    static constexpr std::uint32_t kRecordSize = 96;

    static constexpr std::uint32_t kId = 0;
};

/// TaxiNodes.dbc — 364 records, 24 fields, 96 bytes/record.
struct TaxiNodes {
    static constexpr const char* kDbcFile = "TaxiNodes.dbc";
    static constexpr const char* kDbcName = "TaxiNodes.dbc";
    static constexpr std::uint32_t kFieldCount = 24;
    static constexpr std::uint32_t kRecordSize = 96;

    static constexpr std::uint32_t kId = 0;
};

/// TaxiPath.dbc — 915 records, 4 fields, 16 bytes/record.
struct TaxiPath {
    static constexpr const char* kDbcFile = "TaxiPath.dbc";
    static constexpr const char* kDbcName = "TaxiPath.dbc";
    static constexpr std::uint32_t kFieldCount = 4;
    static constexpr std::uint32_t kRecordSize = 16;

    static constexpr std::uint32_t kId = 0;
};

/// TaxiPathNode.dbc — 22586 records, 11 fields, 44 bytes/record.
struct TaxiPathNode {
    static constexpr const char* kDbcFile = "TaxiPathNode.dbc";
    static constexpr const char* kDbcName = "TaxiPathNode.dbc";
    static constexpr std::uint32_t kFieldCount = 11;
    static constexpr std::uint32_t kRecordSize = 44;

    static constexpr std::uint32_t kId = 0;
    // Byte offsets as TransportPath_Build (0x007F90F0) reads them (docs/re/transports.md).
    static constexpr std::uint32_t kPath = 4;
    static constexpr std::uint32_t kNodeIndex = 8;
    static constexpr std::uint32_t kMap = 12;
    static constexpr std::uint32_t kX = 16;     // then y, z
    static constexpr std::uint32_t kFlags = 28; // 1 teleport (a new segment follows), 2 stop
    static constexpr std::uint32_t kDelay = 32; // seconds at a stop
    static constexpr std::uint32_t kArrivalEvent = 36;
    static constexpr std::uint32_t kDepartureEvent = 40;
};

/// TeamContributionPoints.dbc — 1400 records, 2 fields, 8 bytes/record.
struct TeamContributionPoints {
    static constexpr const char* kDbcFile = "TeamContributionPoints.dbc";
    static constexpr const char* kDbcName = "TeamContributionPoints.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// TerrainType.dbc — 12 records, 6 fields, 24 bytes/record.
struct TerrainType {
    static constexpr const char* kDbcFile = "TerrainType.dbc";
    static constexpr const char* kDbcName = "TerrainType.dbc";
    static constexpr std::uint32_t kFieldCount = 6;
    static constexpr std::uint32_t kRecordSize = 24;

    static constexpr std::uint32_t kId = 0;
};

/// TerrainTypeSounds.dbc — 10 records, 1 fields, 4 bytes/record.
struct TerrainTypeSounds {
    static constexpr const char* kDbcFile = "TerrainTypeSounds.dbc";
    static constexpr const char* kDbcName = "TerrainTypeSounds.dbc";
    static constexpr std::uint32_t kFieldCount = 1;
    static constexpr std::uint32_t kRecordSize = 4;

    static constexpr std::uint32_t kId = 0;
};

/// TotemCategory.dbc — 32 records, 20 fields, 80 bytes/record.
struct TotemCategory {
    static constexpr const char* kDbcFile = "TotemCategory.dbc";
    static constexpr const char* kDbcName = "TotemCategory.dbc";
    static constexpr std::uint32_t kFieldCount = 20;
    static constexpr std::uint32_t kRecordSize = 80;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kName = 4;          // locstring
    static constexpr std::uint32_t kCategoryType = 72; // categories of one type stand in for each other
    static constexpr std::uint32_t kCategoryMask = 76; // what this category covers within its type
};

/// TransportAnimation.dbc — 5262 records, 7 fields, 28 bytes/record.
struct TransportAnimation {
    static constexpr const char* kDbcFile = "TransportAnimation.dbc";
    static constexpr const char* kDbcName = "TransportAnimation.dbc";
    static constexpr std::uint32_t kFieldCount = 7;
    static constexpr std::uint32_t kRecordSize = 28;

    static constexpr std::uint32_t kId = 0;
    // Byte offsets as the type-11 handler reads them (0x00713820, 0x0070DAA0; docs/re/transports.md).
    static constexpr std::uint32_t kTransport = 4; // the gameobject entry
    static constexpr std::uint32_t kTime = 8;      // ms
    static constexpr std::uint32_t kPosition = 12; // x, y, z offset
    static constexpr std::uint32_t kSequence = 24; // the model's animation from this key on
};

/// TransportPhysics.dbc — 3 records, 11 fields, 44 bytes/record.
struct TransportPhysics {
    static constexpr const char* kDbcFile = "TransportPhysics.dbc";
    static constexpr const char* kDbcName = "TransportPhysics.dbc";
    static constexpr std::uint32_t kFieldCount = 11;
    static constexpr std::uint32_t kRecordSize = 44;

    static constexpr std::uint32_t kId = 0;
    // Byte offsets as 0x007F7B30 and 0x007F7DD0 read them (docs/re/transports.md "The rock").
    static constexpr std::uint32_t kWaveAmp = 4;
    static constexpr std::uint32_t kWaveTimeScale = 8;
    static constexpr std::uint32_t kRollAmp = 12;
    static constexpr std::uint32_t kRollTimeScale = 16;
    static constexpr std::uint32_t kPitchAmp = 20;
    static constexpr std::uint32_t kPitchTimeScale = 24;
    static constexpr std::uint32_t kMaxBank = 28;
    static constexpr std::uint32_t kMaxBankTurnSpeed = 32;
    static constexpr std::uint32_t kSpeedDampThreshold = 36;
    static constexpr std::uint32_t kSpeedDamp = 40;
};

/// TransportRotation.dbc — 227 records, 7 fields, 28 bytes/record.
struct TransportRotation {
    static constexpr const char* kDbcFile = "TransportRotation.dbc";
    static constexpr const char* kDbcName = "TransportRotation.dbc";
    static constexpr std::uint32_t kFieldCount = 7;
    static constexpr std::uint32_t kRecordSize = 28;

    static constexpr std::uint32_t kId = 0;
    // Byte offsets as 0x0070DC10 reads them (docs/re/transports.md).
    static constexpr std::uint32_t kTransport = 4;
    static constexpr std::uint32_t kTime = 8;
    static constexpr std::uint32_t kRotation = 12; // quaternion x, y, z, w
};

/// UISoundLookups.dbc — 129 records, 3 fields, 12 bytes/record.
struct UiSoundLookups {
    static constexpr const char* kDbcFile = "UISoundLookups.dbc";
    static constexpr const char* kDbcName = "UISoundLookups.dbc";
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;

    static constexpr std::uint32_t kId = 0;
};

/// UnitBlood.dbc — 4 records, 10 fields, 40 bytes/record.
struct UnitBlood {
    static constexpr const char* kDbcFile = "UnitBlood.dbc";
    static constexpr const char* kDbcName = "UnitBlood.dbc";
    static constexpr std::uint32_t kFieldCount = 10;
    static constexpr std::uint32_t kRecordSize = 40;

    static constexpr std::uint32_t kId = 0;
};

/// UnitBloodLevels.dbc — 4 records, 4 fields, 16 bytes/record.
struct UnitBloodLevels {
    static constexpr const char* kDbcFile = "UnitBloodLevels.dbc";
    static constexpr const char* kDbcName = "UnitBloodLevels.dbc";
    static constexpr std::uint32_t kFieldCount = 4;
    static constexpr std::uint32_t kRecordSize = 16;

    static constexpr std::uint32_t kId = 0;
};

/// Vehicle.dbc — 412 records, 40 fields, 160 bytes/record.
struct Vehicle {
    static constexpr const char* kDbcFile = "Vehicle.dbc";
    static constexpr const char* kDbcName = "Vehicle.dbc";
    static constexpr std::uint32_t kFieldCount = 40;
    static constexpr std::uint32_t kRecordSize = 160;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kFlags = 4;
    static constexpr std::uint32_t kSeatId = 24; // 8 VehicleSeat ids, by seat index
    static constexpr std::uint32_t kSeats = 8;
};

/// VehicleSeat.dbc — 720 records, 58 fields, 232 bytes/record.
struct VehicleSeat {
    static constexpr const char* kDbcFile = "VehicleSeat.dbc";
    static constexpr const char* kDbcName = "VehicleSeat.dbc";
    static constexpr std::uint32_t kFieldCount = 58;
    static constexpr std::uint32_t kRecordSize = 232;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kFlags = 4;
    static constexpr std::uint32_t kAttachmentId = 8;
    static constexpr std::uint32_t kAttachmentOffsetX = 0xC;
    static constexpr std::uint32_t kAttachmentOffsetY = 0x10;
    static constexpr std::uint32_t kAttachmentOffsetZ = 0x14;
    // Passenger and vehicle animation columns (FUN_00747B20 0x00747B20, FUN_00748560 0x00748560,
    // FUN_007485B0 0x007485B0). Byte offsets, not field indices.
    static constexpr std::uint32_t kEnterAnimStart = 0x34;
    static constexpr std::uint32_t kEnterAnimLoop = 0x38;
    static constexpr std::uint32_t kRideAnimStart = 0x3C;
    static constexpr std::uint32_t kRideAnimLoop = 0x40;
    static constexpr std::uint32_t kRideUpperAnimStart = 0x44;
    static constexpr std::uint32_t kRideUpperAnimLoop = 0x48;
    static constexpr std::uint32_t kExitAnimStart = 0x68;
    static constexpr std::uint32_t kExitAnimLoop = 0x6C;
    static constexpr std::uint32_t kExitAnimEnd = 0x70;
    static constexpr std::uint32_t kPassengerYaw = 0x74;
    static constexpr std::uint32_t kPassengerPitch = 0x78;
    static constexpr std::uint32_t kPassengerRoll = 0x7C;
    static constexpr std::uint32_t kPassengerAttachmentId = 0x80;
    static constexpr std::uint32_t kSeatName = 0xA8;  // byte offset 0xA8, read by the enter-event formatter
    static constexpr std::uint32_t kSkin = 0xB0;      // 0 "Natural", 1 "Mechanical" (Script_UnitVehicleSkin)
    static constexpr std::uint32_t kEjectable = 0xB4; // byte offset 0xB4, bit 0x20 (UnitVehicleSeatInfo)
};

/// VehicleUIIndSeat.dbc — 19 records, 5 fields, 20 bytes/record.
struct VehicleUIIndSeat {
    static constexpr const char* kDbcFile = "VehicleUIIndSeat.dbc";
    static constexpr const char* kDbcName = "VehicleUIIndSeat.dbc";
    static constexpr std::uint32_t kFieldCount = 5;
    static constexpr std::uint32_t kRecordSize = 20;

    static constexpr std::uint32_t kId = 0;
};

/// VehicleUIIndicator.dbc — 9 records, 2 fields, 8 bytes/record.
struct VehicleUIIndicator {
    static constexpr const char* kDbcFile = "VehicleUIIndicator.dbc";
    static constexpr const char* kDbcName = "VehicleUIIndicator.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// VideoHardware.dbc — 194 records, 23 fields, 92 bytes/record.
struct VideoHardware {
    static constexpr const char* kDbcFile = "VideoHardware.dbc";
    static constexpr const char* kDbcName = "VideoHardware.dbc";
    static constexpr std::uint32_t kFieldCount = 23;
    static constexpr std::uint32_t kRecordSize = 92;

    static constexpr std::uint32_t kId = 0;
};

/// VocalUISounds.dbc — 641 records, 7 fields, 28 bytes/record.
struct VocalUISounds {
    static constexpr const char* kDbcFile = "VocalUISounds.dbc";
    static constexpr const char* kDbcName = "VocalUISounds.dbc";
    static constexpr std::uint32_t kFieldCount = 7;
    static constexpr std::uint32_t kRecordSize = 28;

    static constexpr std::uint32_t kId = 0;
};

/// WMOAreaTable.dbc — 22550 records, 28 fields, 112 bytes/record.
struct WmoAreaTable {
    static constexpr const char* kDbcFile = "WMOAreaTable.dbc";
    static constexpr const char* kDbcName = "WMOAreaTable.dbc";
    static constexpr std::uint32_t kFieldCount = 28;
    static constexpr std::uint32_t kRecordSize = 112;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kWmoId = 4;       // field 1: root WMO's id
    static constexpr std::uint32_t kNameSet = 8;     // field 2: MODF's nameSet
    static constexpr std::uint32_t kGroupId = 12;    // field 3: the group's numeric suffix
    static constexpr std::uint32_t kAmbienceId = 24; // field 6: SoundAmbience (0x0078E9A0 reads row[6])
    static constexpr std::uint32_t kZoneMusic = 28;  // field 7: ZoneMusic
    static constexpr std::uint32_t kIntroSound = 32; // field 8: ZoneIntroMusicTable
    static constexpr std::uint32_t kFlags = 36;      // field 9: 0x1/0x18 on the WMO's own row: indoor minimap (T-0650)
    static constexpr std::uint32_t kAreaId = 40;     // field 10: AreaTable id (FUN_0077fa00's row + 0x28)
    static constexpr std::uint32_t kName = 44;       // field 11: the row's own localised name
};

/// WeaponImpactSounds.dbc — 30 records, 23 fields, 92 bytes/record.
struct WeaponImpactSounds {
    static constexpr const char* kDbcFile = "WeaponImpactSounds.dbc";
    static constexpr const char* kDbcName = "WeaponImpactSounds.dbc";
    static constexpr std::uint32_t kFieldCount = 23;
    static constexpr std::uint32_t kRecordSize = 92;

    static constexpr std::uint32_t kId = 0;
};

/// WeaponSwingSounds2.dbc — 6 records, 4 fields, 16 bytes/record.
struct WeaponSwingSounds2 {
    static constexpr const char* kDbcFile = "WeaponSwingSounds2.dbc";
    static constexpr const char* kDbcName = "WeaponSwingSounds2.dbc";
    static constexpr std::uint32_t kFieldCount = 4;
    static constexpr std::uint32_t kRecordSize = 16;

    static constexpr std::uint32_t kId = 0;
};

/// Weather.dbc — 32 records, 8 fields, 32 bytes/record.
struct Weather {
    static constexpr const char* kDbcFile = "Weather.dbc";
    static constexpr const char* kDbcName = "Weather.dbc";
    static constexpr std::uint32_t kFieldCount = 8;
    static constexpr std::uint32_t kRecordSize = 32;

    static constexpr std::uint32_t kId = 0;
};

/// WorldChunkSounds.dbc — 0 records, 9 fields, 36 bytes/record.
struct WorldChunkSounds {
    static constexpr const char* kDbcFile = "WorldChunkSounds.dbc";
    static constexpr const char* kDbcName = "WorldChunkSounds.dbc";
    static constexpr std::uint32_t kFieldCount = 9;
    static constexpr std::uint32_t kRecordSize = 36;

    static constexpr std::uint32_t kId = 0;
};

/// WorldMapArea.dbc — 108 records, 11 fields, 44 bytes/record.
struct WorldMapArea {
    static constexpr const char* kDbcFile = "WorldMapArea.dbc";
    static constexpr const char* kDbcName = "WorldMapArea.dbc";
    static constexpr std::uint32_t kFieldCount = 11;
    static constexpr std::uint32_t kRecordSize = 44;

    static constexpr std::uint32_t kId = 0;
};

/// WorldMapContinent.dbc — 4 records, 14 fields, 56 bytes/record.
struct WorldMapContinent {
    static constexpr const char* kDbcFile = "WorldMapContinent.dbc";
    static constexpr const char* kDbcName = "WorldMapContinent.dbc";
    static constexpr std::uint32_t kFieldCount = 14;
    static constexpr std::uint32_t kRecordSize = 56;

    static constexpr std::uint32_t kId = 0;
};

/// WorldMapOverlay.dbc — 988 records, 17 fields, 68 bytes/record.
struct WorldMapOverlay {
    static constexpr const char* kDbcFile = "WorldMapOverlay.dbc";
    static constexpr const char* kDbcName = "WorldMapOverlay.dbc";
    static constexpr std::uint32_t kFieldCount = 17;
    static constexpr std::uint32_t kRecordSize = 68;

    static constexpr std::uint32_t kId = 0;
};

/// WorldMapTransforms.dbc — 9 records, 10 fields, 40 bytes/record.
struct WorldMapTransforms {
    static constexpr const char* kDbcFile = "WorldMapTransforms.dbc";
    static constexpr const char* kDbcName = "WorldMapTransforms.dbc";
    static constexpr std::uint32_t kFieldCount = 10;
    static constexpr std::uint32_t kRecordSize = 40;

    static constexpr std::uint32_t kId = 0;
};

/// WorldSafeLocs.dbc — 685 records, 22 fields, 88 bytes/record.
struct WorldSafeLocs {
    static constexpr const char* kDbcFile = "WorldSafeLocs.dbc";
    static constexpr const char* kDbcName = "WorldSafeLocs.dbc";
    static constexpr std::uint32_t kFieldCount = 22;
    static constexpr std::uint32_t kRecordSize = 88;

    static constexpr std::uint32_t kId = 0;
};

/// WorldStateUI.dbc — 153 records, 63 fields, 252 bytes/record.
struct WorldStateUI {
    static constexpr const char* kDbcFile = "WorldStateUI.dbc";
    static constexpr const char* kDbcName = "WorldStateUI.dbc";
    static constexpr std::uint32_t kFieldCount = 63;
    static constexpr std::uint32_t kRecordSize = 252;

    static constexpr std::uint32_t kId = 0;
};

/// WorldStateZoneSounds.dbc — 42 records, 8 fields, 32 bytes/record.
struct WorldStateZoneSounds {
    static constexpr const char* kDbcFile = "WorldStateZoneSounds.dbc";
    static constexpr const char* kDbcName = "WorldStateZoneSounds.dbc";
    static constexpr std::uint32_t kFieldCount = 8;
    static constexpr std::uint32_t kRecordSize = 32;

    static constexpr std::uint32_t kId = 0;
};

/// WowError_Strings.dbc — 13 records, 19 fields, 76 bytes/record.
struct WowErrorStrings {
    static constexpr const char* kDbcFile = "WowError_Strings.dbc";
    static constexpr const char* kDbcName = "WowError_Strings.dbc";
    static constexpr std::uint32_t kFieldCount = 19;
    static constexpr std::uint32_t kRecordSize = 76;

    static constexpr std::uint32_t kId = 0;
};

/// ZoneIntroMusicTable.dbc — 168 records, 5 fields, 20 bytes/record.
struct ZoneIntroMusicTable {
    static constexpr const char* kDbcFile = "ZoneIntroMusicTable.dbc";
    static constexpr const char* kDbcName = "ZoneIntroMusicTable.dbc";
    static constexpr std::uint32_t kFieldCount = 5;
    static constexpr std::uint32_t kRecordSize = 20;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kSoundId = 8;          // 0x004C8CF0 reads +8
    static constexpr std::uint32_t kMinDelayMinutes = 16; // +0x10: before it plays again (0x004C9080)
};

/// ZoneMusic.dbc — 369 records, 8 fields, 32 bytes/record.
struct ZoneMusic {
    static constexpr const char* kDbcFile = "ZoneMusic.dbc";
    static constexpr const char* kDbcName = "ZoneMusic.dbc";
    static constexpr std::uint32_t kFieldCount = 8;
    static constexpr std::uint32_t kRecordSize = 32;

    static constexpr std::uint32_t kId = 0;
    static constexpr std::uint32_t kSilenceMinDay = 8; // ms between tracks (0x004C8D80 reads +8..+0x1C)
    static constexpr std::uint32_t kSilenceMinNight = 12;
    static constexpr std::uint32_t kSilenceMaxDay = 16;
    static constexpr std::uint32_t kSilenceMaxNight = 20;
    static constexpr std::uint32_t kSoundDay = 24; // SoundEntries id
    static constexpr std::uint32_t kSoundNight = 28;
};

/// gtBarberShopCostBase.dbc — 100 records, 1 fields, 4 bytes/record.
struct GtBarberShopCostBase {
    static constexpr const char* kDbcFile = "gtBarberShopCostBase.dbc";
    static constexpr const char* kDbcName = "gtBarberShopCostBase.dbc";
    static constexpr std::uint32_t kFieldCount = 1;
    static constexpr std::uint32_t kRecordSize = 4;

    static constexpr std::uint32_t kId = 0;
};

/// gtChanceToMeleeCrit.dbc — 1100 records, 1 fields, 4 bytes/record.
struct GtChanceToMeleeCrit {
    static constexpr const char* kDbcFile = "gtChanceToMeleeCrit.dbc";
    static constexpr const char* kDbcName = "gtChanceToMeleeCrit.dbc";
    static constexpr std::uint32_t kFieldCount = 1;
    static constexpr std::uint32_t kRecordSize = 4;

    static constexpr std::uint32_t kId = 0;
};

/// gtChanceToMeleeCritBase.dbc — 11 records, 1 fields, 4 bytes/record.
struct GtChanceToMeleeCritBase {
    static constexpr const char* kDbcFile = "gtChanceToMeleeCritBase.dbc";
    static constexpr const char* kDbcName = "gtChanceToMeleeCritBase.dbc";
    static constexpr std::uint32_t kFieldCount = 1;
    static constexpr std::uint32_t kRecordSize = 4;

    static constexpr std::uint32_t kId = 0;
};

/// gtChanceToSpellCrit.dbc — 1100 records, 1 fields, 4 bytes/record.
struct GtChanceToSpellCrit {
    static constexpr const char* kDbcFile = "gtChanceToSpellCrit.dbc";
    static constexpr const char* kDbcName = "gtChanceToSpellCrit.dbc";
    static constexpr std::uint32_t kFieldCount = 1;
    static constexpr std::uint32_t kRecordSize = 4;

    static constexpr std::uint32_t kId = 0;
};

/// gtChanceToSpellCritBase.dbc — 11 records, 1 fields, 4 bytes/record.
struct GtChanceToSpellCritBase {
    static constexpr const char* kDbcFile = "gtChanceToSpellCritBase.dbc";
    static constexpr const char* kDbcName = "gtChanceToSpellCritBase.dbc";
    static constexpr std::uint32_t kFieldCount = 1;
    static constexpr std::uint32_t kRecordSize = 4;

    static constexpr std::uint32_t kId = 0;
};

/// gtCombatRatings.dbc — 3200 records, 1 fields, 4 bytes/record.
struct GtCombatRatings {
    static constexpr const char* kDbcFile = "gtCombatRatings.dbc";
    static constexpr const char* kDbcName = "gtCombatRatings.dbc";
    static constexpr std::uint32_t kFieldCount = 1;
    static constexpr std::uint32_t kRecordSize = 4;

    static constexpr std::uint32_t kId = 0;
};

/// gtNPCManaCostScaler.dbc — 100 records, 1 fields, 4 bytes/record.
struct GtNPCManaCostScaler {
    static constexpr const char* kDbcFile = "gtNPCManaCostScaler.dbc";
    static constexpr const char* kDbcName = "gtNPCManaCostScaler.dbc";
    static constexpr std::uint32_t kFieldCount = 1;
    static constexpr std::uint32_t kRecordSize = 4;

    static constexpr std::uint32_t kId = 0;
};

/// gtOCTClassCombatRatingScalar.dbc — 352 records, 2 fields, 8 bytes/record.
struct GtOCTClassCombatRatingScalar {
    static constexpr const char* kDbcFile = "gtOCTClassCombatRatingScalar.dbc";
    static constexpr const char* kDbcName = "gtOCTClassCombatRatingScalar.dbc";
    static constexpr std::uint32_t kFieldCount = 2;
    static constexpr std::uint32_t kRecordSize = 8;

    static constexpr std::uint32_t kId = 0;
};

/// gtOCTRegenHP.dbc — 1100 records, 1 fields, 4 bytes/record.
struct GtOCTRegenHP {
    static constexpr const char* kDbcFile = "gtOCTRegenHP.dbc";
    static constexpr const char* kDbcName = "gtOCTRegenHP.dbc";
    static constexpr std::uint32_t kFieldCount = 1;
    static constexpr std::uint32_t kRecordSize = 4;

    static constexpr std::uint32_t kId = 0;
};

/// gtOCTRegenMP.dbc — 1100 records, 1 fields, 4 bytes/record.
struct GtOCTRegenMP {
    static constexpr const char* kDbcFile = "gtOCTRegenMP.dbc";
    static constexpr const char* kDbcName = "gtOCTRegenMP.dbc";
    static constexpr std::uint32_t kFieldCount = 1;
    static constexpr std::uint32_t kRecordSize = 4;

    static constexpr std::uint32_t kId = 0;
};

/// gtRegenHPPerSpt.dbc — 1100 records, 1 fields, 4 bytes/record.
struct GtRegenHPPerSpt {
    static constexpr const char* kDbcFile = "gtRegenHPPerSpt.dbc";
    static constexpr const char* kDbcName = "gtRegenHPPerSpt.dbc";
    static constexpr std::uint32_t kFieldCount = 1;
    static constexpr std::uint32_t kRecordSize = 4;

    static constexpr std::uint32_t kId = 0;
};

/// gtRegenMPPerSpt.dbc — 1100 records, 1 fields, 4 bytes/record.
struct GtRegenMPPerSpt {
    static constexpr const char* kDbcFile = "gtRegenMPPerSpt.dbc";
    static constexpr const char* kDbcName = "gtRegenMPPerSpt.dbc";
    static constexpr std::uint32_t kFieldCount = 1;
    static constexpr std::uint32_t kRecordSize = 4;

    static constexpr std::uint32_t kId = 0;
};

/// Catalog of all 246 DBC schemas in 3.3.5a build 12340.
inline constexpr DbcSchemaEntry kAllSchemas[246] = {
    {Achievement::kDbcFile, Achievement::kFieldCount, Achievement::kRecordSize},
    {AchievementCategory::kDbcFile, AchievementCategory::kFieldCount, AchievementCategory::kRecordSize},
    {AchievementCriteria::kDbcFile, AchievementCriteria::kFieldCount, AchievementCriteria::kRecordSize},
    {AnimationData::kDbcFile, AnimationData::kFieldCount, AnimationData::kRecordSize},
    {AreaGroup::kDbcFile, AreaGroup::kFieldCount, AreaGroup::kRecordSize},
    {AreaPOI::kDbcFile, AreaPOI::kFieldCount, AreaPOI::kRecordSize},
    {AreaTable::kDbcFile, AreaTable::kFieldCount, AreaTable::kRecordSize},
    {AreaTrigger::kDbcFile, AreaTrigger::kFieldCount, AreaTrigger::kRecordSize},
    {AttackAnimKits::kDbcFile, AttackAnimKits::kFieldCount, AttackAnimKits::kRecordSize},
    {AttackAnimTypes::kDbcFile, AttackAnimTypes::kFieldCount, AttackAnimTypes::kRecordSize},
    {AuctionHouse::kDbcFile, AuctionHouse::kFieldCount, AuctionHouse::kRecordSize},
    {BankBagSlotPrices::kDbcFile, BankBagSlotPrices::kFieldCount, BankBagSlotPrices::kRecordSize},
    {BannedAddOns::kDbcFile, BannedAddOns::kFieldCount, BannedAddOns::kRecordSize},
    {BarberShopStyle::kDbcFile, BarberShopStyle::kFieldCount, BarberShopStyle::kRecordSize},
    {BattlemasterList::kDbcFile, BattlemasterList::kFieldCount, BattlemasterList::kRecordSize},
    {CameraShakes::kDbcFile, CameraShakes::kFieldCount, CameraShakes::kRecordSize},
    {CfgCategories::kDbcFile, CfgCategories::kFieldCount, CfgCategories::kRecordSize},
    {CfgConfigs::kDbcFile, CfgConfigs::kFieldCount, CfgConfigs::kRecordSize},
    {CharBaseInfo::kDbcFile, CharBaseInfo::kFieldCount, CharBaseInfo::kRecordSize},
    {CharHairGeosets::kDbcFile, CharHairGeosets::kFieldCount, CharHairGeosets::kRecordSize},
    {CharHairTextures::kDbcFile, CharHairTextures::kFieldCount, CharHairTextures::kRecordSize},
    {CharSections::kDbcFile, CharSections::kFieldCount, CharSections::kRecordSize},
    {CharStartOutfit::kDbcFile, CharStartOutfit::kFieldCount, CharStartOutfit::kRecordSize},
    {CharTitles::kDbcFile, CharTitles::kFieldCount, CharTitles::kRecordSize},
    {CharVariations::kDbcFile, CharVariations::kFieldCount, CharVariations::kRecordSize},
    {CharacterFacialHairStyles::kDbcFile, CharacterFacialHairStyles::kFieldCount,
     CharacterFacialHairStyles::kRecordSize},
    {ChatChannels::kDbcFile, ChatChannels::kFieldCount, ChatChannels::kRecordSize},
    {ChatProfanity::kDbcFile, ChatProfanity::kFieldCount, ChatProfanity::kRecordSize},
    {ChrClasses::kDbcFile, ChrClasses::kFieldCount, ChrClasses::kRecordSize},
    {ChrRaces::kDbcFile, ChrRaces::kFieldCount, ChrRaces::kRecordSize},
    {CinematicCamera::kDbcFile, CinematicCamera::kFieldCount, CinematicCamera::kRecordSize},
    {CinematicSequences::kDbcFile, CinematicSequences::kFieldCount, CinematicSequences::kRecordSize},
    {CreatureDisplayInfo::kDbcFile, CreatureDisplayInfo::kFieldCount, CreatureDisplayInfo::kRecordSize},
    {CreatureDisplayInfoExtra::kDbcFile, CreatureDisplayInfoExtra::kFieldCount, CreatureDisplayInfoExtra::kRecordSize},
    {CreatureFamily::kDbcFile, CreatureFamily::kFieldCount, CreatureFamily::kRecordSize},
    {CreatureModelData::kDbcFile, CreatureModelData::kFieldCount, CreatureModelData::kRecordSize},
    {CreatureMovementInfo::kDbcFile, CreatureMovementInfo::kFieldCount, CreatureMovementInfo::kRecordSize},
    {CreatureSoundData::kDbcFile, CreatureSoundData::kFieldCount, CreatureSoundData::kRecordSize},
    {CreatureSpellData::kDbcFile, CreatureSpellData::kFieldCount, CreatureSpellData::kRecordSize},
    {CreatureType::kDbcFile, CreatureType::kFieldCount, CreatureType::kRecordSize},
    {CurrencyCategory::kDbcFile, CurrencyCategory::kFieldCount, CurrencyCategory::kRecordSize},
    {CurrencyTypes::kDbcFile, CurrencyTypes::kFieldCount, CurrencyTypes::kRecordSize},
    {DanceMoves::kDbcFile, DanceMoves::kFieldCount, DanceMoves::kRecordSize},
    {DeathThudLookups::kDbcFile, DeathThudLookups::kFieldCount, DeathThudLookups::kRecordSize},
    {DeclinedWord::kDbcFile, DeclinedWord::kFieldCount, DeclinedWord::kRecordSize},
    {DeclinedWordCases::kDbcFile, DeclinedWordCases::kFieldCount, DeclinedWordCases::kRecordSize},
    {DestructibleModelData::kDbcFile, DestructibleModelData::kFieldCount, DestructibleModelData::kRecordSize},
    {DungeonEncounter::kDbcFile, DungeonEncounter::kFieldCount, DungeonEncounter::kRecordSize},
    {DungeonMap::kDbcFile, DungeonMap::kFieldCount, DungeonMap::kRecordSize},
    {DungeonMapChunk::kDbcFile, DungeonMapChunk::kFieldCount, DungeonMapChunk::kRecordSize},
    {DurabilityCosts::kDbcFile, DurabilityCosts::kFieldCount, DurabilityCosts::kRecordSize},
    {DurabilityQuality::kDbcFile, DurabilityQuality::kFieldCount, DurabilityQuality::kRecordSize},
    {Emotes::kDbcFile, Emotes::kFieldCount, Emotes::kRecordSize},
    {EmotesText::kDbcFile, EmotesText::kFieldCount, EmotesText::kRecordSize},
    {EmotesTextData::kDbcFile, EmotesTextData::kFieldCount, EmotesTextData::kRecordSize},
    {EmotesTextSound::kDbcFile, EmotesTextSound::kFieldCount, EmotesTextSound::kRecordSize},
    {EnvironmentalDamage::kDbcFile, EnvironmentalDamage::kFieldCount, EnvironmentalDamage::kRecordSize},
    {Exhaustion::kDbcFile, Exhaustion::kFieldCount, Exhaustion::kRecordSize},
    {Faction::kDbcFile, Faction::kFieldCount, Faction::kRecordSize},
    {FactionGroup::kDbcFile, FactionGroup::kFieldCount, FactionGroup::kRecordSize},
    {FactionTemplate::kDbcFile, FactionTemplate::kFieldCount, FactionTemplate::kRecordSize},
    {FileData::kDbcFile, FileData::kFieldCount, FileData::kRecordSize},
    {FootprintTextures::kDbcFile, FootprintTextures::kFieldCount, FootprintTextures::kRecordSize},
    {FootstepTerrainLookup::kDbcFile, FootstepTerrainLookup::kFieldCount, FootstepTerrainLookup::kRecordSize},
    {GmSurveyAnswers::kDbcFile, GmSurveyAnswers::kFieldCount, GmSurveyAnswers::kRecordSize},
    {GmSurveyCurrentSurvey::kDbcFile, GmSurveyCurrentSurvey::kFieldCount, GmSurveyCurrentSurvey::kRecordSize},
    {GmSurveyQuestions::kDbcFile, GmSurveyQuestions::kFieldCount, GmSurveyQuestions::kRecordSize},
    {GmSurveySurveys::kDbcFile, GmSurveySurveys::kFieldCount, GmSurveySurveys::kRecordSize},
    {GmTicketCategory::kDbcFile, GmTicketCategory::kFieldCount, GmTicketCategory::kRecordSize},
    {GameObjectArtKit::kDbcFile, GameObjectArtKit::kFieldCount, GameObjectArtKit::kRecordSize},
    {GameObjectDisplayInfo::kDbcFile, GameObjectDisplayInfo::kFieldCount, GameObjectDisplayInfo::kRecordSize},
    {GameTables::kDbcFile, GameTables::kFieldCount, GameTables::kRecordSize},
    {GameTips::kDbcFile, GameTips::kFieldCount, GameTips::kRecordSize},
    {GemProperties::kDbcFile, GemProperties::kFieldCount, GemProperties::kRecordSize},
    {GlyphProperties::kDbcFile, GlyphProperties::kFieldCount, GlyphProperties::kRecordSize},
    {GlyphSlot::kDbcFile, GlyphSlot::kFieldCount, GlyphSlot::kRecordSize},
    {GroundEffectDoodad::kDbcFile, GroundEffectDoodad::kFieldCount, GroundEffectDoodad::kRecordSize},
    {GroundEffectTexture::kDbcFile, GroundEffectTexture::kFieldCount, GroundEffectTexture::kRecordSize},
    {HelmetGeosetVisData::kDbcFile, HelmetGeosetVisData::kFieldCount, HelmetGeosetVisData::kRecordSize},
    {HolidayDescriptions::kDbcFile, HolidayDescriptions::kFieldCount, HolidayDescriptions::kRecordSize},
    {HolidayNames::kDbcFile, HolidayNames::kFieldCount, HolidayNames::kRecordSize},
    {Holidays::kDbcFile, Holidays::kFieldCount, Holidays::kRecordSize},
    {Item::kDbcFile, Item::kFieldCount, Item::kRecordSize},
    {ItemBagFamily::kDbcFile, ItemBagFamily::kFieldCount, ItemBagFamily::kRecordSize},
    {ItemClass::kDbcFile, ItemClass::kFieldCount, ItemClass::kRecordSize},
    {ItemCondExtCosts::kDbcFile, ItemCondExtCosts::kFieldCount, ItemCondExtCosts::kRecordSize},
    {ItemDisplayInfo::kDbcFile, ItemDisplayInfo::kFieldCount, ItemDisplayInfo::kRecordSize},
    {ItemExtendedCost::kDbcFile, ItemExtendedCost::kFieldCount, ItemExtendedCost::kRecordSize},
    {ItemGroupSounds::kDbcFile, ItemGroupSounds::kFieldCount, ItemGroupSounds::kRecordSize},
    {ItemLimitCategory::kDbcFile, ItemLimitCategory::kFieldCount, ItemLimitCategory::kRecordSize},
    {ItemPetFood::kDbcFile, ItemPetFood::kFieldCount, ItemPetFood::kRecordSize},
    {ItemPurchaseGroup::kDbcFile, ItemPurchaseGroup::kFieldCount, ItemPurchaseGroup::kRecordSize},
    {ItemRandomProperties::kDbcFile, ItemRandomProperties::kFieldCount, ItemRandomProperties::kRecordSize},
    {ItemRandomSuffix::kDbcFile, ItemRandomSuffix::kFieldCount, ItemRandomSuffix::kRecordSize},
    {ItemSet::kDbcFile, ItemSet::kFieldCount, ItemSet::kRecordSize},
    {ItemSubClass::kDbcFile, ItemSubClass::kFieldCount, ItemSubClass::kRecordSize},
    {ItemSubClassMask::kDbcFile, ItemSubClassMask::kFieldCount, ItemSubClassMask::kRecordSize},
    {ItemVisualEffects::kDbcFile, ItemVisualEffects::kFieldCount, ItemVisualEffects::kRecordSize},
    {ItemVisuals::kDbcFile, ItemVisuals::kFieldCount, ItemVisuals::kRecordSize},
    {LfgDungeonExpansion::kDbcFile, LfgDungeonExpansion::kFieldCount, LfgDungeonExpansion::kRecordSize},
    {LfgDungeonGroup::kDbcFile, LfgDungeonGroup::kFieldCount, LfgDungeonGroup::kRecordSize},
    {LfgDungeons::kDbcFile, LfgDungeons::kFieldCount, LfgDungeons::kRecordSize},
    {LanguageWords::kDbcFile, LanguageWords::kFieldCount, LanguageWords::kRecordSize},
    {Languages::kDbcFile, Languages::kFieldCount, Languages::kRecordSize},
    {Light::kDbcFile, Light::kFieldCount, Light::kRecordSize},
    {LightFloatBand::kDbcFile, LightFloatBand::kFieldCount, LightFloatBand::kRecordSize},
    {LightIntBand::kDbcFile, LightIntBand::kFieldCount, LightIntBand::kRecordSize},
    {LightParams::kDbcFile, LightParams::kFieldCount, LightParams::kRecordSize},
    {LightSkybox::kDbcFile, LightSkybox::kFieldCount, LightSkybox::kRecordSize},
    {LiquidMaterial::kDbcFile, LiquidMaterial::kFieldCount, LiquidMaterial::kRecordSize},
    {LiquidType::kDbcFile, LiquidType::kFieldCount, LiquidType::kRecordSize},
    {LoadingScreenTaxiSplines::kDbcFile, LoadingScreenTaxiSplines::kFieldCount, LoadingScreenTaxiSplines::kRecordSize},
    {LoadingScreens::kDbcFile, LoadingScreens::kFieldCount, LoadingScreens::kRecordSize},
    {Lock::kDbcFile, Lock::kFieldCount, Lock::kRecordSize},
    {LockType::kDbcFile, LockType::kFieldCount, LockType::kRecordSize},
    {MailTemplate::kDbcFile, MailTemplate::kFieldCount, MailTemplate::kRecordSize},
    {Map::kDbcFile, Map::kFieldCount, Map::kRecordSize},
    {MapDifficulty::kDbcFile, MapDifficulty::kFieldCount, MapDifficulty::kRecordSize},
    {Material::kDbcFile, Material::kFieldCount, Material::kRecordSize},
    {Movie::kDbcFile, Movie::kFieldCount, Movie::kRecordSize},
    {MovieFileData::kDbcFile, MovieFileData::kFieldCount, MovieFileData::kRecordSize},
    {MovieVariation::kDbcFile, MovieVariation::kFieldCount, MovieVariation::kRecordSize},
    {NpcSounds::kDbcFile, NpcSounds::kFieldCount, NpcSounds::kRecordSize},
    {NameGen::kDbcFile, NameGen::kFieldCount, NameGen::kRecordSize},
    {NamesProfanity::kDbcFile, NamesProfanity::kFieldCount, NamesProfanity::kRecordSize},
    {NamesReserved::kDbcFile, NamesReserved::kFieldCount, NamesReserved::kRecordSize},
    {ObjectEffect::kDbcFile, ObjectEffect::kFieldCount, ObjectEffect::kRecordSize},
    {ObjectEffectGroup::kDbcFile, ObjectEffectGroup::kFieldCount, ObjectEffectGroup::kRecordSize},
    {ObjectEffectModifier::kDbcFile, ObjectEffectModifier::kFieldCount, ObjectEffectModifier::kRecordSize},
    {ObjectEffectPackage::kDbcFile, ObjectEffectPackage::kFieldCount, ObjectEffectPackage::kRecordSize},
    {ObjectEffectPackageElem::kDbcFile, ObjectEffectPackageElem::kFieldCount, ObjectEffectPackageElem::kRecordSize},
    {OverrideSpellData::kDbcFile, OverrideSpellData::kFieldCount, OverrideSpellData::kRecordSize},
    {Package::kDbcFile, Package::kFieldCount, Package::kRecordSize},
    {PageTextMaterial::kDbcFile, PageTextMaterial::kFieldCount, PageTextMaterial::kRecordSize},
    {PaperDollItemFrame::kDbcFile, PaperDollItemFrame::kFieldCount, PaperDollItemFrame::kRecordSize},
    {ParticleColor::kDbcFile, ParticleColor::kFieldCount, ParticleColor::kRecordSize},
    {PetPersonality::kDbcFile, PetPersonality::kFieldCount, PetPersonality::kRecordSize},
    {PetitionType::kDbcFile, PetitionType::kFieldCount, PetitionType::kRecordSize},
    {PowerDisplay::kDbcFile, PowerDisplay::kFieldCount, PowerDisplay::kRecordSize},
    {PvpDifficulty::kDbcFile, PvpDifficulty::kFieldCount, PvpDifficulty::kRecordSize},
    {QuestFactionReward::kDbcFile, QuestFactionReward::kFieldCount, QuestFactionReward::kRecordSize},
    {QuestInfo::kDbcFile, QuestInfo::kFieldCount, QuestInfo::kRecordSize},
    {QuestSort::kDbcFile, QuestSort::kFieldCount, QuestSort::kRecordSize},
    {QuestXP::kDbcFile, QuestXP::kFieldCount, QuestXP::kRecordSize},
    {RandPropPoints::kDbcFile, RandPropPoints::kFieldCount, RandPropPoints::kRecordSize},
    {Resistances::kDbcFile, Resistances::kFieldCount, Resistances::kRecordSize},
    {ScalingStatDistribution::kDbcFile, ScalingStatDistribution::kFieldCount, ScalingStatDistribution::kRecordSize},
    {ScalingStatValues::kDbcFile, ScalingStatValues::kFieldCount, ScalingStatValues::kRecordSize},
    {ScreenEffect::kDbcFile, ScreenEffect::kFieldCount, ScreenEffect::kRecordSize},
    {ServerMessages::kDbcFile, ServerMessages::kFieldCount, ServerMessages::kRecordSize},
    {SheatheSoundLookups::kDbcFile, SheatheSoundLookups::kFieldCount, SheatheSoundLookups::kRecordSize},
    {SkillCostsData::kDbcFile, SkillCostsData::kFieldCount, SkillCostsData::kRecordSize},
    {SkillLine::kDbcFile, SkillLine::kFieldCount, SkillLine::kRecordSize},
    {SkillLineAbility::kDbcFile, SkillLineAbility::kFieldCount, SkillLineAbility::kRecordSize},
    {SkillLineCategory::kDbcFile, SkillLineCategory::kFieldCount, SkillLineCategory::kRecordSize},
    {SkillRaceClassInfo::kDbcFile, SkillRaceClassInfo::kFieldCount, SkillRaceClassInfo::kRecordSize},
    {SkillTiers::kDbcFile, SkillTiers::kFieldCount, SkillTiers::kRecordSize},
    {SoundAmbience::kDbcFile, SoundAmbience::kFieldCount, SoundAmbience::kRecordSize},
    {SoundEmitters::kDbcFile, SoundEmitters::kFieldCount, SoundEmitters::kRecordSize},
    {SoundEntries::kDbcFile, SoundEntries::kFieldCount, SoundEntries::kRecordSize},
    {SoundEntriesAdvanced::kDbcFile, SoundEntriesAdvanced::kFieldCount, SoundEntriesAdvanced::kRecordSize},
    {SoundFilter::kDbcFile, SoundFilter::kFieldCount, SoundFilter::kRecordSize},
    {SoundFilterElem::kDbcFile, SoundFilterElem::kFieldCount, SoundFilterElem::kRecordSize},
    {SoundProviderPreferences::kDbcFile, SoundProviderPreferences::kFieldCount, SoundProviderPreferences::kRecordSize},
    {SoundSamplePreferences::kDbcFile, SoundSamplePreferences::kFieldCount, SoundSamplePreferences::kRecordSize},
    {SoundWaterType::kDbcFile, SoundWaterType::kFieldCount, SoundWaterType::kRecordSize},
    {SpamMessages::kDbcFile, SpamMessages::kFieldCount, SpamMessages::kRecordSize},
    {Spell::kDbcFile, Spell::kFieldCount, Spell::kRecordSize},
    {SpellCastTimes::kDbcFile, SpellCastTimes::kFieldCount, SpellCastTimes::kRecordSize},
    {SpellCategory::kDbcFile, SpellCategory::kFieldCount, SpellCategory::kRecordSize},
    {SpellChainEffects::kDbcFile, SpellChainEffects::kFieldCount, SpellChainEffects::kRecordSize},
    {SpellDescriptionVariables::kDbcFile, SpellDescriptionVariables::kFieldCount,
     SpellDescriptionVariables::kRecordSize},
    {SpellDifficulty::kDbcFile, SpellDifficulty::kFieldCount, SpellDifficulty::kRecordSize},
    {SpellDispelType::kDbcFile, SpellDispelType::kFieldCount, SpellDispelType::kRecordSize},
    {SpellDuration::kDbcFile, SpellDuration::kFieldCount, SpellDuration::kRecordSize},
    {SpellEffectCameraShakes::kDbcFile, SpellEffectCameraShakes::kFieldCount, SpellEffectCameraShakes::kRecordSize},
    {SpellFocusObject::kDbcFile, SpellFocusObject::kFieldCount, SpellFocusObject::kRecordSize},
    {SpellIcon::kDbcFile, SpellIcon::kFieldCount, SpellIcon::kRecordSize},
    {SpellItemEnchantment::kDbcFile, SpellItemEnchantment::kFieldCount, SpellItemEnchantment::kRecordSize},
    {SpellItemEnchantmentCondition::kDbcFile, SpellItemEnchantmentCondition::kFieldCount,
     SpellItemEnchantmentCondition::kRecordSize},
    {SpellMechanic::kDbcFile, SpellMechanic::kFieldCount, SpellMechanic::kRecordSize},
    {SpellMissile::kDbcFile, SpellMissile::kFieldCount, SpellMissile::kRecordSize},
    {SpellMissileMotion::kDbcFile, SpellMissileMotion::kFieldCount, SpellMissileMotion::kRecordSize},
    {SpellRadius::kDbcFile, SpellRadius::kFieldCount, SpellRadius::kRecordSize},
    {SpellRange::kDbcFile, SpellRange::kFieldCount, SpellRange::kRecordSize},
    {SpellRuneCost::kDbcFile, SpellRuneCost::kFieldCount, SpellRuneCost::kRecordSize},
    {SpellShapeshiftForm::kDbcFile, SpellShapeshiftForm::kFieldCount, SpellShapeshiftForm::kRecordSize},
    {SpellVisual::kDbcFile, SpellVisual::kFieldCount, SpellVisual::kRecordSize},
    {SpellVisualEffectName::kDbcFile, SpellVisualEffectName::kFieldCount, SpellVisualEffectName::kRecordSize},
    {SpellVisualKit::kDbcFile, SpellVisualKit::kFieldCount, SpellVisualKit::kRecordSize},
    {SpellVisualKitAreaModel::kDbcFile, SpellVisualKitAreaModel::kFieldCount, SpellVisualKitAreaModel::kRecordSize},
    {SpellVisualKitModelAttach::kDbcFile, SpellVisualKitModelAttach::kFieldCount,
     SpellVisualKitModelAttach::kRecordSize},
    {SpellVisualPrecastTransitions::kDbcFile, SpellVisualPrecastTransitions::kFieldCount,
     SpellVisualPrecastTransitions::kRecordSize},
    {StableSlotPrices::kDbcFile, StableSlotPrices::kFieldCount, StableSlotPrices::kRecordSize},
    {StartupStrings::kDbcFile, StartupStrings::kFieldCount, StartupStrings::kRecordSize},
    {Stationery::kDbcFile, Stationery::kFieldCount, Stationery::kRecordSize},
    {StringLookups::kDbcFile, StringLookups::kFieldCount, StringLookups::kRecordSize},
    {SummonProperties::kDbcFile, SummonProperties::kFieldCount, SummonProperties::kRecordSize},
    {Talent::kDbcFile, Talent::kFieldCount, Talent::kRecordSize},
    {TalentTab::kDbcFile, TalentTab::kFieldCount, TalentTab::kRecordSize},
    {TaxiNodes::kDbcFile, TaxiNodes::kFieldCount, TaxiNodes::kRecordSize},
    {TaxiPath::kDbcFile, TaxiPath::kFieldCount, TaxiPath::kRecordSize},
    {TaxiPathNode::kDbcFile, TaxiPathNode::kFieldCount, TaxiPathNode::kRecordSize},
    {TeamContributionPoints::kDbcFile, TeamContributionPoints::kFieldCount, TeamContributionPoints::kRecordSize},
    {TerrainType::kDbcFile, TerrainType::kFieldCount, TerrainType::kRecordSize},
    {TerrainTypeSounds::kDbcFile, TerrainTypeSounds::kFieldCount, TerrainTypeSounds::kRecordSize},
    {TotemCategory::kDbcFile, TotemCategory::kFieldCount, TotemCategory::kRecordSize},
    {TransportAnimation::kDbcFile, TransportAnimation::kFieldCount, TransportAnimation::kRecordSize},
    {TransportPhysics::kDbcFile, TransportPhysics::kFieldCount, TransportPhysics::kRecordSize},
    {TransportRotation::kDbcFile, TransportRotation::kFieldCount, TransportRotation::kRecordSize},
    {UiSoundLookups::kDbcFile, UiSoundLookups::kFieldCount, UiSoundLookups::kRecordSize},
    {UnitBlood::kDbcFile, UnitBlood::kFieldCount, UnitBlood::kRecordSize},
    {UnitBloodLevels::kDbcFile, UnitBloodLevels::kFieldCount, UnitBloodLevels::kRecordSize},
    {Vehicle::kDbcFile, Vehicle::kFieldCount, Vehicle::kRecordSize},
    {VehicleSeat::kDbcFile, VehicleSeat::kFieldCount, VehicleSeat::kRecordSize},
    {VehicleUIIndSeat::kDbcFile, VehicleUIIndSeat::kFieldCount, VehicleUIIndSeat::kRecordSize},
    {VehicleUIIndicator::kDbcFile, VehicleUIIndicator::kFieldCount, VehicleUIIndicator::kRecordSize},
    {VideoHardware::kDbcFile, VideoHardware::kFieldCount, VideoHardware::kRecordSize},
    {VocalUISounds::kDbcFile, VocalUISounds::kFieldCount, VocalUISounds::kRecordSize},
    {WmoAreaTable::kDbcFile, WmoAreaTable::kFieldCount, WmoAreaTable::kRecordSize},
    {WeaponImpactSounds::kDbcFile, WeaponImpactSounds::kFieldCount, WeaponImpactSounds::kRecordSize},
    {WeaponSwingSounds2::kDbcFile, WeaponSwingSounds2::kFieldCount, WeaponSwingSounds2::kRecordSize},
    {Weather::kDbcFile, Weather::kFieldCount, Weather::kRecordSize},
    {WorldChunkSounds::kDbcFile, WorldChunkSounds::kFieldCount, WorldChunkSounds::kRecordSize},
    {WorldMapArea::kDbcFile, WorldMapArea::kFieldCount, WorldMapArea::kRecordSize},
    {WorldMapContinent::kDbcFile, WorldMapContinent::kFieldCount, WorldMapContinent::kRecordSize},
    {WorldMapOverlay::kDbcFile, WorldMapOverlay::kFieldCount, WorldMapOverlay::kRecordSize},
    {WorldMapTransforms::kDbcFile, WorldMapTransforms::kFieldCount, WorldMapTransforms::kRecordSize},
    {WorldSafeLocs::kDbcFile, WorldSafeLocs::kFieldCount, WorldSafeLocs::kRecordSize},
    {WorldStateUI::kDbcFile, WorldStateUI::kFieldCount, WorldStateUI::kRecordSize},
    {WorldStateZoneSounds::kDbcFile, WorldStateZoneSounds::kFieldCount, WorldStateZoneSounds::kRecordSize},
    {WowErrorStrings::kDbcFile, WowErrorStrings::kFieldCount, WowErrorStrings::kRecordSize},
    {ZoneIntroMusicTable::kDbcFile, ZoneIntroMusicTable::kFieldCount, ZoneIntroMusicTable::kRecordSize},
    {ZoneMusic::kDbcFile, ZoneMusic::kFieldCount, ZoneMusic::kRecordSize},
    {GtBarberShopCostBase::kDbcFile, GtBarberShopCostBase::kFieldCount, GtBarberShopCostBase::kRecordSize},
    {GtChanceToMeleeCrit::kDbcFile, GtChanceToMeleeCrit::kFieldCount, GtChanceToMeleeCrit::kRecordSize},
    {GtChanceToMeleeCritBase::kDbcFile, GtChanceToMeleeCritBase::kFieldCount, GtChanceToMeleeCritBase::kRecordSize},
    {GtChanceToSpellCrit::kDbcFile, GtChanceToSpellCrit::kFieldCount, GtChanceToSpellCrit::kRecordSize},
    {GtChanceToSpellCritBase::kDbcFile, GtChanceToSpellCritBase::kFieldCount, GtChanceToSpellCritBase::kRecordSize},
    {GtCombatRatings::kDbcFile, GtCombatRatings::kFieldCount, GtCombatRatings::kRecordSize},
    {GtNPCManaCostScaler::kDbcFile, GtNPCManaCostScaler::kFieldCount, GtNPCManaCostScaler::kRecordSize},
    {GtOCTClassCombatRatingScalar::kDbcFile, GtOCTClassCombatRatingScalar::kFieldCount,
     GtOCTClassCombatRatingScalar::kRecordSize},
    {GtOCTRegenHP::kDbcFile, GtOCTRegenHP::kFieldCount, GtOCTRegenHP::kRecordSize},
    {GtOCTRegenMP::kDbcFile, GtOCTRegenMP::kFieldCount, GtOCTRegenMP::kRecordSize},
    {GtRegenHPPerSpt::kDbcFile, GtRegenHPPerSpt::kFieldCount, GtRegenHPPerSpt::kRecordSize},
    {GtRegenMPPerSpt::kDbcFile, GtRegenMPPerSpt::kFieldCount, GtRegenMPPerSpt::kRecordSize},
};

/// Look up schema metadata by filename (e.g. "Map.dbc" or "DBFilesClient\\Map.dbc").
inline const DbcSchemaEntry* findSchema(std::string_view filename) {
    if (filename.starts_with("DBFilesClient\\") || filename.starts_with("DBFilesClient/")) {
        filename = filename.substr(14);
    }
    for (const auto& entry : kAllSchemas) {
        if (entry.filename == filename) {
            return &entry;
        }
    }
    return nullptr;
}

} // namespace ow::db::schema
